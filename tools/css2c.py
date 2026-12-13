#!/usr/bin/env python3
"""css2c - AOT compiler turning a .css stylesheet into const C tables for eGUI.

Design contract (see docs/superpowers/specs/2026-12-12-egui-design.md):
  * colors  -> RGB565 (default) evaluated on the PC, zero text on the MCU.
  * classes -> unique bitmask macros emitted into the same header.
  * specificity = (#class + #pseudo) << 4 | (tag != '*'), then source order;
    both are packed into a uint16 escape so sorting happens once, at build time.
  * :root variables are expanded statically; a variable may reference another.

Usage:
    css2c.py [--hash-mode strict|relaxed] <in.css> [<out.h>]
"""

from __future__ import annotations

import argparse
import re
import sys

TAGS = {"*": 0, "box": 1, "btn": 2, "label": 3}
TAG_ANY = 0
STATES = {
    "pressed": 1 << 0,
    "focused": 1 << 1,
    "checked": 1 << 2,
    "disabled": 1 << 3,
}
PROP_ENUMS = {
    "flex-direction": {"row": 0, "column": 1},
    "justify-content": {"start": 0, "center": 1, "end": 2, "space-between": 3},
    "align-items": {"start": 0, "center": 1, "end": 2, "stretch": 4},
    "display": {"flex": 0, "none": 1},
    "position": {"static": 0, "absolute": 1},
    "text-align": {"auto": 0, "left": 1, "center": 2, "right": 3},
}
PROPS = {
    "background-color": ("PROP_BG_COLOR", "color"),
    "color": ("PROP_TEXT_COLOR", "color"),
    "border-color": ("PROP_BORDER_COLOR", "color"),
    "width": ("PROP_WIDTH", "dim"),
    "height": ("PROP_HEIGHT", "dim"),
    "padding": ("PROP_PAD", "px"),
    "margin": ("PROP_MARGIN", "px"),
    "gap": ("PROP_GAP", "px"),
    "border-radius": ("PROP_RADIUS", "px"),
    "border-width": ("PROP_BORDER_W", "px"),
    "flex-direction": ("PROP_FLEX_DIR", "enum"),
    "justify-content": ("PROP_JUSTIFY", "enum"),
    "align-items": ("PROP_ALIGN", "enum"),
    "display": ("PROP_DISPLAY", "enum"),
    "position": ("PROP_POSITION", "enum"),
    "left": ("PROP_LEFT", "px"),
    "top": ("PROP_TOP", "px"),
    "text-align": ("PROP_TEXT_ALIGN", "enum"),
    "flex-grow": ("PROP_FLEX_GROW", "u8"),
}
MAX_CLASS_BITS = 16
SPEC_TAG_BIT = 0x0001
ERRORS: list[str] = []


class CssError(Exception):
    pass


def hex_to_rgb565(h: str) -> int:
    h = h.strip().lstrip("#")
    if len(h) == 3:
        h = "".join(c * 2 for c in h)
    if len(h) != 6:
        raise CssError(f"bad hex color '#{h}'")
    r, g, b = int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def expand_stashes(text: str, vars_map: dict[str, str]) -> str:
    """Replace var(--x) using a worklist so variables may reference variables."""
    pending = [text]
    while pending:
        out = re.sub(
            r"var\(\s*(--[\w-]+)\s*\)",
            lambda m: vars_map.get(m.group(1), f"__UNDEF_{m.group(1)}__") if not m.group(1) == "" else "",
            pending.pop(),
        )
        if "__UNDEF_" in out:
            name = out.split("__UNDEF_", 1)[1].split("__", 1)[0]
            raise CssError(f"undefined variable '{name}'")
        pending.append(out)
        if not re.search(r"var\(", out):
            return out
    return text


def _i16(value: int, what: str) -> int:
    if not -32768 <= value <= 32767:
        raise CssError(f"{what} = {value} out of int16_t range")
    return value


def parse_length(v: str, what: str) -> tuple[int, int]:
    if v == "auto":
        return 0, 2  # UNIT_AUTO
    if v.endswith("%"):
        return _i16(int(v[:-1].strip()), what), 1  # UNIT_PCT
    txt = v[:-2] if v.endswith("px") else v
    try:
        return _i16(int(txt), what), 0  # UNIT_PX
    except ValueError:
        raise CssError(f"{what}: cannot parse length '{v}'") from None


def parse_selector(sel: str, order: int, classes: dict[str, int]) -> dict:
    """'btn.primary:pressed' -> masks + specificity. Mirrors egui_resolve_style matching."""
    tag, cls_mask, st_mask, spec_cls = TAG_ANY, 0, 0, 0
    for tok in re.findall(r"[.:]?[\w-]+|\*", sel):
        if tok.startswith("."):
            name = tok[1:]
            if name not in classes:
                if len(classes) >= MAX_CLASS_BITS:
                    raise CssError(f"more than {MAX_CLASS_BITS} distinct classes")
                classes[name] = len(classes)
            cls_mask |= 1 << classes[name]
            spec_cls += 1
        elif tok.startswith(":"):
            if tok[1:] not in STATES:
                raise CssError(f"selector ':{tok[1:]}' is not in the supported subset")
            st_mask |= STATES[tok[1:]]
            spec_cls += 1
        else:
            if tok not in TAGS:
                raise CssError(f"tag '{tok}' is not in the supported subset")
            tag = TAGS[tok]
    return {
        "tag": tag,
        "class_mask": cls_mask,
        "state_mask": st_mask,
        "specificity": ((spec_cls << 4) | (1 if tag else 0)),
        "order": order,
    }


def compile_css(css_text: str, strict_hash: bool = True, prefix: str = "g_ui") -> str:
    css_text = re.sub(r"/\*.*?\*/", "", css_text, flags=re.S)

    vars_map: dict[str, str] = {}
    for m in re.finditer(r":root\s*\{([^}]*)\}", css_text):
        for k, v in re.findall(r"(--[\w-]+)\s*:\s*([^;]+);", m.group(1)):
            vars_map[k.strip()] = v.strip()
    css_text = re.sub(r":root\s*\{[^}]*\}", "", css_text)

    classes: dict[str, int] = {}
    parsed_rules = []
    for order, (sel_group, body) in enumerate(re.findall(r"([^{]+)\{([^}]*)\}", css_text)):
        decls = []
        for k, v in re.findall(r"([\w-]+)\s*:\s*([^;]+);", body):
            k, v = k.strip(), v.strip()
            if k not in PROPS:
                if strict_hash:
                    raise CssError(f"property '{k}' is not in the supported subset")
                continue
            pid, kind = PROPS[k]
            v = expand_stashes(v, vars_map).strip()
            if kind == "color":
                # RGB565 is unsigned; validate as 16-bit rather than int16_t
                raw = hex_to_rgb565(v)
                if not 0 <= raw <= 0xFFFF:
                    raise CssError(f"{k} = {raw} out of uint16_t range")
                decls.append((pid, 3, raw, True))  # UNIT_RAW
            elif kind == "dim":
                val, unit = parse_length(v, k)
                decls.append((pid, unit, val, False))
            elif kind == "px":
                val, unit = parse_length(v, k)
                decls.append((pid, 0, val, False))
            elif kind == "u8":
                val = _i16(int(v[:-2] if v.endswith("px") else v), k)
                if not 0 <= val <= 255:
                    raise CssError(f"{k} = {val} out of uint8_t range")
                decls.append((pid, 0, val, False))
            else:  # enum
                enum_map = PROP_ENUMS[k]
                if v not in enum_map:
                    raise CssError(f"{k}: '{v}' is not in the supported subset")
                decls.append((pid, 3, enum_map[v], True))

        for sel in sel_group.split(","):
            sel = sel.strip()
            if not sel:
                continue
            parsed_rules.append((parse_selector(sel, order, classes), decls))

    # Sort once, at build time: specificity ascending, then source order.
    parsed_rules.sort(key=lambda r: (r[0]["specificity"], r[0]["order"]))

    out = [
        "/* Auto-generated by tools/css2c.py - do not edit. */",
        "#pragma once",
        "#include \"egui.h\"",
    ]
    for name, bit in classes.items():
        out.append(f"#define CLS_{name.upper().replace('-', '_')} (1u << {bit})")
    if not classes:
        out.append("/* (no classes used) */")

    props_c, rules_c, offset = [], [], 0
    for meta, decls in parsed_rules:
        spec, order = meta["specificity"], meta["order"]
        # 16-bit packed key: high byte = specificity (rules are sorted by it, so
        # the resolver can stop scanning once it can no longer be beaten), low
        # byte = source order (the tie-break inside one specificity level).
        if spec > 0xFF:
            raise CssError(f"selectors too specific for the 8-bit escape field (spec={spec})")
        if order > 0xFF:
            raise CssError(f"more than {0xFF} rules: source order no longer fits the escape")
        escape = (spec << 8) | order
        rules_c.append(
            "    {{ {}u, {}u, {}u, 0x{:04X}, {}, {} }}, /* spec={} order={} escape={:04X} */".format(
                escape, meta["tag"], meta["state_mask"], meta["class_mask"], offset, len(decls),
                spec, order, escape,
            )
        )
        for pid, unit, val, is_u16 in decls:
            field = f".u16 = 0x{val & 0xFFFF:04X}" if is_u16 else f".i16 = {val}"
            props_c.append(f"    {{ {pid}, {unit}, {{{field}}} }},")
        offset += len(decls)

    out.append("")
    out.append(f"static const CssProp {prefix}_props[] = {{")
    out.extend(props_c if props_c else ["    /* no properties */"])
    out.append("};")
    out.append("")
    out.append(f"static const CssRule {prefix}_rules[] = {{")
    out.extend(rules_c if rules_c else ["    /* no rules */"])
    out.append("};")
    out.append("")
    out.append(
        f"static const GuiStylesheet {prefix}_sheet = "
        f"{{ {prefix}_rules, {len(rules_c)}, {prefix}_props }};")
    out.append("")
    return "\n".join(out)


def main() -> int:
    ap = argparse.ArgumentParser(description="compile eGUI .css into const C tables")
    ap.add_argument("--hash-mode", choices=["strict", "relaxed"], default="strict",
                    help="strict: unknown property/selector is an error (default)")
    ap.add_argument("--prefix", default="g_ui", help="symbol prefix for the emitted tables")
    ap.add_argument("input")
    ap.add_argument("output", nargs="?", help="defaults to stdout")
    args = ap.parse_args()

    try:
        with open(args.input, "r", encoding="utf-8") as f:
            text = f.read()
    except OSError as exc:
        print(f"css2c: {exc}", file=sys.stderr)
        return 2

    try:
        out = compile_css(text, strict_hash=args.hash_mode == "strict", prefix=args.prefix)
    except CssError as exc:
        print(f"css2c: {args.input}: {exc}", file=sys.stderr)
        return 1

    if args.output:
        with open(args.output, "w", encoding="utf-8") as f:
            f.write(out)
    else:
        sys.stdout.write(out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
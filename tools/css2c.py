#!/usr/bin/env python3
"""css2c - AOT compiler turning a .css stylesheet into const C tables for eGUI.

Design contract (see README.md):
  * colors  -> RGB565 (default) evaluated on the PC, zero text on the MCU.
  * classes -> unique bitmask macros emitted into the same header.
  * specificity = (#class + #pseudo) << 4 | (tag != '*'), then source order;
    both are packed into a uint16 escape so sorting happens once, at build time.
  * :root variables are expanded statically; a variable may reference another.

Usage:
    css2c.py [--hash-mode strict|relaxed] [--prefix g_ui]
             [--classes-from base.css] [--no-class-macros]
             [--color-format rgb565|argb8888] [--class-bits 16|32]
             <in.css> [<out.h>]
"""

from __future__ import annotations

import argparse
import math
import re
import sys

_IDENT_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
_CLASS_NAME_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_-]*$")
_SELECTOR_RE = re.compile(
    r"^(?:(?:\*|[A-Za-z_][A-Za-z0-9_-]*)(?:\.[A-Za-z_][A-Za-z0-9_-]*|:[A-Za-z_][A-Za-z0-9_-]*)*"
    r"|(?:\.[A-Za-z_][A-Za-z0-9_-]*|:[A-Za-z_][A-Za-z0-9_-]*)+)$"
)

TAGS = {
    "*": 0,
    "box": 1,
    "btn": 2,
    "label": 3,
    "input": 4,
    "checkbox": 5,
    "switch": 6,
    "radio": 7,
    "progress": 8,
    "slider": 9,
    "select": 10,
    "divider": 11,
    "image": 12,
    "modal": 13,
    "tabs": 14,
    "spinbox": 15,
    "canvas": 16,
    "spinner": 17,
    "list": 18,
    "menubar": 19,
    "splitter": 20,
    "accordion": 21,
    "tree": 22,
    "textarea": 23,
    "keyboard": 24,
    "roller": 25,
    "pageview": 26,
    "arc": 27,
    "led": 28,
    "chart": 29,
    "gauge": 30,
    "combobox": 31,
    "datepicker": 32,
    "colorpicker": 33,
    "popover": 34,
    "drawer": 35,
    "segmented": 36,
    "chip": 37,
    "breadcrumb": 38,
    "pagination": 39,
    "gridview": 40,
    "richtext": 41,
    "docview": 42,
    "custom": 43,
}
TAG_ANY = 0
STATES = {
    "pressed": 1 << 0,
    "focused": 1 << 1,
    "checked": 1 << 2,
    "disabled": 1 << 3,
    "hover": 1 << 4,
}
PROP_ENUMS = {
    "flex-direction": {"row": 0, "column": 1},
    "justify-content": {"start": 0, "center": 1, "end": 2, "space-between": 3},
    "align-items": {"start": 0, "center": 1, "end": 2, "stretch": 4},
    "display": {"flex": 0, "none": 1},
    "position": {"static": 0, "absolute": 1},
    "text-align": {"auto": 0, "left": 1, "center": 2, "right": 3},
    "overflow": {"visible": 0, "hidden": 1, "scroll": 2, "auto": 3},
    "cursor": {
        "default": 0,
        "pointer": 1,
        "text": 2,
        "ew-resize": 3,
        "col-resize": 3,
        "ns-resize": 4,
        "row-resize": 4,
        "grab": 5,
        "not-allowed": 6,
    },
    "white-space": {"nowrap": 0, "normal": 1},
    "flex-wrap": {"nowrap": 0, "wrap": 1},
}
PROPS = {
    "background-color": ("PROP_BG_COLOR", "color"),
    "color": ("PROP_TEXT_COLOR", "color"),
    "border-color": ("PROP_BORDER_COLOR", "color"),
    "width": ("PROP_WIDTH", "dim"),
    "height": ("PROP_HEIGHT", "dim"),
    "padding": ("PROP_PAD", "box_pad"),
    "padding-x": ("PROP_PAD_X", "u8"),
    "padding-inline": ("PROP_PAD_X", "u8"),
    "padding-y": ("PROP_PAD_Y", "u8"),
    "padding-block": ("PROP_PAD_Y", "u8"),
    "margin": ("PROP_MARGIN", "box_margin"),
    "margin-x": ("PROP_MARGIN_X", "u8"),
    "margin-inline": ("PROP_MARGIN_X", "u8"),
    "margin-y": ("PROP_MARGIN_Y", "u8"),
    "margin-block": ("PROP_MARGIN_Y", "u8"),
    "transition": ("PROP_TRANSITION", "transition"),
    "gap": ("PROP_GAP", "u8"),
    "border-radius": ("PROP_RADIUS", "u8"),
    "border-width": ("PROP_BORDER_W", "u8"),
    "flex-direction": ("PROP_FLEX_DIR", "enum"),
    "justify-content": ("PROP_JUSTIFY", "enum"),
    "align-items": ("PROP_ALIGN", "enum"),
    "display": ("PROP_DISPLAY", "enum"),
    "position": ("PROP_POSITION", "enum"),
    "left": ("PROP_LEFT", "px"),
    "top": ("PROP_TOP", "px"),
    "text-align": ("PROP_TEXT_ALIGN", "enum"),
    "flex-grow": ("PROP_FLEX_GROW", "u8"),
    "overflow": ("PROP_OVERFLOW", "enum"),
    "font-size": ("PROP_FONT_SIZE", "u8"),
    "cursor": ("PROP_CURSOR", "enum"),
    "white-space": ("PROP_WHITE_SPACE", "enum"),
    "flex-wrap": ("PROP_FLEX_WRAP", "enum"),
    "max-width": ("PROP_MAX_WIDTH", "dim"),
    "min-width": ("PROP_MIN_WIDTH", "dim"),
    "elevation": ("PROP_ELEVATION", "u8"),
    "opacity": ("PROP_OPACITY", "opacity"),
    "font-weight": ("PROP_FONT_WEIGHT", "font_weight"),
}
MAX_CLASS_BITS = 16


class CssError(Exception):
    """Error raised when CSS syntax, selectors, or values fail AOT compilation."""

    pass


def hex_to_rgb565(h: str) -> int:
    """Convert a 3-digit or 6-digit hex color string into packed 16-bit RGB565."""
    raw = h.strip().lstrip("#")
    if len(raw) == 3:
        raw = "".join(c * 2 for c in raw)
    if len(raw) != 6:
        raise CssError(f"bad hex color '#{raw}'")
    try:
        r, g, b = int(raw[0:2], 16), int(raw[2:4], 16), int(raw[4:6], 16)
    except ValueError:
        raise CssError(f"bad hex color '#{raw}'") from None
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def _parse_rgb_channel(s: str, raw_expr: str) -> int:
    """Parse and validate a single 0..255 integer channel from an rgb/rgba expression."""
    try:
        v = int(s.strip())
    except ValueError:
        raise CssError(f"bad color channel '{s}' in '{raw_expr}'") from None
    if not 0 <= v <= 255:
        raise CssError(f"color channel {v} out of 0..255 in '{raw_expr}'")
    return v


def parse_color_argb8888(val: str) -> int:
    """Parse transparent, #rgb/#rgba/#rrggbb/#rrggbbaa, rgb(), or rgba() to ARGB8888."""
    s = val.strip().lower()
    if s == "transparent":
        return 0x00000000
    if s.startswith("#"):
        raw = s[1:]
        if len(raw) in (3, 4):
            raw = "".join(c * 2 for c in raw)
        if len(raw) == 6:
            raw += "ff"
        if len(raw) != 8:
            raise CssError(f"bad hex color '{val}'")
        try:
            r = int(raw[0:2], 16)
            g = int(raw[2:4], 16)
            b = int(raw[4:6], 16)
            a = int(raw[6:8], 16)
        except ValueError:
            raise CssError(f"bad hex color '{val}'") from None
        return (a << 24) | (r << 16) | (g << 8) | b
    m = re.match(r"^rgba?\(\s*([^)]+)\s*\)$", s)
    if m:
        parts = [p.strip() for p in m.group(1).split(",")]
        if s.startswith("rgb(") and len(parts) == 3:
            r = _parse_rgb_channel(parts[0], val)
            g = _parse_rgb_channel(parts[1], val)
            b = _parse_rgb_channel(parts[2], val)
            return (0xFF << 24) | (r << 16) | (g << 8) | b
        if s.startswith("rgba(") and len(parts) == 4:
            r = _parse_rgb_channel(parts[0], val)
            g = _parse_rgb_channel(parts[1], val)
            b = _parse_rgb_channel(parts[2], val)
            ap = parts[3]
            try:
                if ap.endswith("%"):
                    af = float(ap[:-1].strip()) / 100.0
                else:
                    af = float(ap)
            except ValueError:
                raise CssError(f"bad alpha '{ap}' in '{val}'") from None
            if not math.isfinite(af) or not 0.0 <= af <= 1.0:
                raise CssError(f"alpha '{ap}' out of 0..1 range in '{val}'")
            a = int(round(af * 255.0))
            return (a << 24) | (r << 16) | (g << 8) | b
    raise CssError(f"bad color '{val}'")


def expand_stashes(text: str, vars_map: dict[str, str]) -> str:
    """Replace var(--x) iteratively so variables may reference variables."""
    out = text
    limit = len(vars_map) + 2
    for _ in range(limit):
        if "var(" not in out:
            return out

        def _sub(m: re.Match[str]) -> str:
            name = m.group(1)
            if name not in vars_map:
                raise CssError(f"undefined variable '{name}'")
            return vars_map[name]

        nxt = re.sub(r"var\(\s*(--[\w-]+)\s*\)", _sub, out)
        if nxt == out:
            raise CssError(f"invalid variable expression in '{text}'")
        out = nxt
    if "var(" in out:
        raise CssError(f"cyclic variable reference in '{text}'")
    return out


def _i16(value: int, what: str) -> int:
    """Validate that an integer property value fits inside signed 16-bit range."""
    if not -32768 <= value <= 32767:
        raise CssError(f"{what} = {value} out of int16_t range")
    return value


def parse_length(v: str, what: str) -> tuple[int, int]:
    """Parse a CSS length ('auto', '<n>%', or '<n>px') into (value, UNIT_* code)."""
    if v == "auto":
        return 0, 2  # UNIT_AUTO
    if v.endswith("%"):
        try:
            return _i16(int(v[:-1].strip()), what), 1  # UNIT_PCT
        except ValueError:
            raise CssError(f"{what}: cannot parse percentage '{v}'") from None
    txt = v[:-2].strip() if v.endswith("px") else v
    try:
        return _i16(int(txt), what), 0  # UNIT_PX
    except ValueError:
        raise CssError(f"{what}: cannot parse length '{v}'") from None


def parse_u8_px(v: str, what: str) -> int:
    """Parse a fixed pixel/integer length constrained to 0..255."""
    val, unit = parse_length(v, what)
    if unit != 0:
        raise CssError(f"{what}: '{v}' must be a fixed pixel/integer value")
    if not 0 <= val <= 255:
        raise CssError(f"{what} = {val} out of uint8_t range")
    return val


def parse_selector(
    sel: str,
    order: int,
    classes: dict[str, int],
    max_class_bits: int = MAX_CLASS_BITS,
) -> dict:
    """'btn.primary:pressed' -> masks + specificity. Mirrors egui_resolve_style matching."""
    sel = sel.strip()
    if not sel or not sel.isascii() or not _SELECTOR_RE.fullmatch(sel):
        raise CssError(f"selector '{sel}' is not in the supported subset")
    tag, cls_mask, st_mask, spec_cls = TAG_ANY, 0, 0, 0
    seen_cls: set[str] = set()
    seen_st: set[str] = set()
    for tok in re.findall(r"[.:]?[A-Za-z0-9_-]+|\*", sel):
        if tok.startswith("."):
            name = tok[1:]
            if not name.isascii() or not _CLASS_NAME_RE.fullmatch(name):
                raise CssError(f"invalid class name '{name}'")
            if name not in classes:
                if len(classes) >= max_class_bits:
                    raise CssError(f"more than {max_class_bits} distinct classes")
                classes[name] = len(classes)
            if name not in seen_cls:
                seen_cls.add(name)
                cls_mask |= 1 << classes[name]
                spec_cls += 1
        elif tok.startswith(":"):
            sname = tok[1:]
            if sname not in STATES:
                raise CssError(f"selector ':{sname}' is not in the supported subset")
            if sname not in seen_st:
                seen_st.add(sname)
                st_mask |= STATES[sname]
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


def _strip_comments_and_roots(css_text: str) -> tuple[str, dict[str, str]]:
    """Strip CSS block comments and extract :root custom property declarations."""
    css_text = re.sub(r"/\*.*?\*/", "", css_text, flags=re.S)
    vars_map: dict[str, str] = {}
    for m in re.finditer(r":root\s*\{([^}]*)\}", css_text):
        for entry in m.group(1).split(";"):
            entry = entry.strip()
            if not entry:
                continue
            km = re.match(r"^(--[\w-]+)\s*:\s*(.+)$", entry, flags=re.S)
            if not km:
                raise CssError(f"malformed :root declaration '{entry}'")
            vars_map[km.group(1).strip()] = km.group(2).strip()
    css_text = re.sub(r":root\s*\{[^}]*\}", "", css_text)
    return css_text, vars_map


def extract_classes(
    css_text: str,
    classes: dict[str, int] | None = None,
    max_class_bits: int = MAX_CLASS_BITS,
) -> dict[str, int]:
    """Collect and index all `.class` selectors appearing in a stylesheet."""
    if classes is None:
        classes = {}
    body_text, _ = _strip_comments_and_roots(css_text)
    for sel_group, _ in re.findall(r"([^{]+)\{([^}]*)\}", body_text):
        for sel in sel_group.split(","):
            sel = sel.strip()
            if sel:
                parse_selector(sel, 0, classes, max_class_bits=max_class_bits)
    return classes


def compile_css(
    css_text: str,
    strict_hash: bool = True,
    prefix: str = "g_ui",
    seed_classes: dict[str, int] | None = None,
    emit_class_macros: bool = True,
    color_format: str = "rgb565",
    class_bits: int = 16,
) -> str:
    """Compile CSS source into specificity-sorted const C stylesheet tables."""
    if color_format not in ("rgb565", "argb8888"):
        raise CssError(f"unsupported color format '{color_format}'")
    if class_bits not in (16, 32):
        raise CssError(f"unsupported class_bits '{class_bits}'")
    if not _IDENT_RE.fullmatch(prefix):
        raise CssError(f"invalid --prefix C identifier '{prefix}'")

    css_text, vars_map = _strip_comments_and_roots(css_text)

    classes: dict[str, int] = dict(seed_classes) if seed_classes else {}
    parsed_rules = []
    for order, (sel_group, body) in enumerate(re.findall(r"([^{]+)\{([^}]*)\}", css_text)):
        decls = []
        for entry in body.split(";"):
            entry = entry.strip()
            if not entry:
                continue
            if ":" not in entry:
                if strict_hash:
                    raise CssError(f"malformed declaration '{entry}'")
                continue
            k, v = entry.split(":", 1)
            k, v = k.strip(), v.strip()
            if k not in PROPS:
                if strict_hash:
                    raise CssError(f"property '{k}' is not in the supported subset")
                continue
            pid, kind = PROPS[k]
            v = expand_stashes(v, vars_map).strip()
            if kind == "color":
                if color_format == "argb8888":
                    raw = parse_color_argb8888(v)
                    decls.append((pid, 3, raw, "u32"))  # UNIT_RAW
                else:
                    raw = hex_to_rgb565(v)
                    if not 0 <= raw <= 0xFFFF:
                        raise CssError(f"{k} = {raw} out of uint16_t range")
                    decls.append((pid, 3, raw, "u16"))  # UNIT_RAW
            elif kind == "dim":
                val, unit = parse_length(v, k)
                decls.append((pid, unit, val, "i16"))
            elif kind == "px":
                val, unit = parse_length(v, k)
                if unit != 0:
                    raise CssError(f"{k}: '{v}' must be a px value")
                decls.append((pid, 0, val, "i16"))
            elif kind in ("box_pad", "box_margin"):
                parts = v.split()
                if len(parts) == 1:
                    val = parse_u8_px(parts[0], k)
                    decls.append((pid, 0, val, "i16"))
                elif len(parts) == 2:
                    vy = parse_u8_px(parts[0], k)
                    vx = parse_u8_px(parts[1], k)
                    x_pid = "PROP_PAD_X" if kind == "box_pad" else "PROP_MARGIN_X"
                    decls.append((pid, 0, vy, "i16"))
                    decls.append((x_pid, 0, vx, "i16"))
                else:
                    raise CssError(f"{k}: '{v}' supports 1 or 2 length values")
            elif kind == "transition":
                vs = v.strip().lower()
                if vs == "none":
                    decls.append((pid, 3, 0, "u16"))
                else:
                    trans_mask = 0
                    trans_cs = 0
                    prop_bits = {
                        "all": 0x07,
                        "background": 0x01,
                        "background-color": 0x01,
                        "border-color": 0x01,
                        "color": 0x02,
                        "opacity": 0x04,
                    }
                    valid_eases = {"ease", "ease-out", "ease-in", "ease-in-out", "linear"}
                    clauses = [c.strip() for c in vs.split(",") if c.strip()]
                    if not clauses:
                        raise CssError(f"{k}: empty transition '{v}'")
                    for clause in clauses:
                        toks = clause.split()
                        if len(toks) < 2 or len(toks) > 3:
                            raise CssError(f"{k}: malformed clause '{clause}'")
                        tprop, tdur = toks[0], toks[1]
                        if tprop not in prop_bits:
                            raise CssError(f"{k}: unsupported property '{tprop}'")
                        if len(toks) == 3 and toks[2] not in valid_eases:
                            raise CssError(f"{k}: unsupported easing '{toks[2]}'")
                        try:
                            if tdur.endswith("ms"):
                                ms = float(tdur[:-2].strip())
                            elif tdur.endswith("s"):
                                ms = float(tdur[:-1].strip()) * 1000.0
                            else:
                                raise CssError(f"{k}: duration '{tdur}' must end with ms or s")
                        except ValueError:
                            raise CssError(f"{k}: invalid duration '{tdur}'") from None
                        if not math.isfinite(ms) or ms < 0.0:
                            raise CssError(f"{k}: invalid duration '{tdur}'")
                        cs = 0 if ms == 0.0 else max(1, min(255, int(round(ms / 10.0))))
                        trans_mask |= prop_bits[tprop]
                        if cs > trans_cs:
                            trans_cs = cs
                    if trans_cs == 0:
                        trans_mask = 0
                    decls.append((pid, 3, (trans_mask << 8) | trans_cs, "u16"))
            elif kind == "u8":
                val = parse_u8_px(v, k)
                decls.append((pid, 0, val, "i16"))
            elif kind == "opacity":
                vs = v.strip()
                try:
                    if vs.endswith("%"):
                        f = float(vs[:-1].strip()) / 100.0
                    else:
                        f = float(vs)
                except ValueError:
                    raise CssError(f"{k}: cannot parse opacity '{v}'") from None
                if not math.isfinite(f) or not 0.0 <= f <= 1.0:
                    raise CssError(f"{k}: opacity '{v}' out of 0..1 range")
                alpha = int(round(f * 255.0))
                decls.append((pid, 0, alpha, "i16"))
            elif kind == "font_weight":
                vw = v.strip().lower()
                if vw in ("bold", "600", "700", "800", "900"):
                    decls.append((pid, 3, 1, "u16"))
                elif vw in ("normal", "400", "500"):
                    decls.append((pid, 3, 0, "u16"))
                else:
                    raise CssError(f"{k}: '{v}' is not in the supported subset")
            else:  # enum
                enum_map = PROP_ENUMS[k]
                if v not in enum_map:
                    raise CssError(f"{k}: '{v}' is not in the supported subset")
                decls.append((pid, 3, enum_map[v], "u16"))

        for sel in sel_group.split(","):
            sel = sel.strip()
            if not sel:
                continue
            parsed_rules.append(
                (parse_selector(sel, order, classes, max_class_bits=class_bits), decls)
            )

    # Sort once, at build time: specificity ascending, then source order.
    parsed_rules.sort(key=lambda r: (r[0]["specificity"], r[0]["order"]))

    out = [
        "/* Auto-generated by tools/css2c.py - do not edit. */",
        "#pragma once",
        "#include \"egui.h\"",
    ]
    seen_macros: dict[str, str] = {}
    for name in classes:
        macro = f"CLS_{name.upper().replace('-', '_')}"
        prev = seen_macros.get(macro)
        if prev is not None and prev != name:
            raise CssError(f"class macro collision '{macro}' between '{prev}' and '{name}'")
        seen_macros[macro] = name

    if emit_class_macros:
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
        if len(decls) > 255:
            raise CssError(f"rule has {len(decls)} declarations (max 255)")
        if offset > 65535:
            raise CssError(f"property offset {offset} exceeds uint16_t range")
        if len(rules_c) >= 65535:
            raise CssError("more than 65535 compiled rules")
        escape = (spec << 8) | order
        cls_lit = (
            f"0x{meta['class_mask']:08X}u"
            if class_bits == 32
            else f"0x{meta['class_mask']:04X}"
        )
        rules_c.append(
            "    {{ {}u, {}u, {}u, {}, {}, {} }}, /* spec={} order={} escape={:04X} */".format(
                escape, meta["tag"], meta["state_mask"], cls_lit, offset, len(decls),
                spec, order, escape,
            )
        )
        for pid, unit, val, vkind in decls:
            if vkind == "u32":
                field = f".u32 = 0x{val & 0xFFFFFFFF:08X}u"
            elif vkind == "u16":
                field = f".u16 = 0x{val & 0xFFFF:04X}"
            else:
                field = f".i16 = {val}"
            props_c.append(f"    {{ {pid}, {unit}, {{{field}}} }},")
        offset += len(decls)

    rule_count = len(rules_c)
    out.append("")
    out.append(f"static const CssProp {prefix}_props[] = {{")
    out.extend(props_c if props_c else ["    { 0, 0, { .i16 = 0 } }, /* sentinel */"])
    out.append("};")
    out.append("")
    out.append(f"static const CssRule {prefix}_rules[] = {{")
    out.extend(rules_c if rules_c else ["    { 0u, 0u, 0u, 0u, 0u, 0u }, /* sentinel */"])
    out.append("};")
    out.append("")
    out.append(
        f"static const GuiStylesheet {prefix}_sheet = "
        f"{{ {prefix}_rules, {rule_count}, {prefix}_props }};")
    out.append("")
    return "\n".join(out)


def main() -> int:
    """CLI entrypoint compiling a CSS input file to a C header or stdout."""
    ap = argparse.ArgumentParser(description="compile eGUI .css into const C tables")
    ap.add_argument("--hash-mode", choices=["strict", "relaxed"], default="strict",
                    help="strict: unknown property/selector is an error (default)")
    ap.add_argument("--prefix", default="g_ui", help="symbol prefix for the emitted tables")
    ap.add_argument("--classes-from", default=None,
                    help="seed class bit positions from a base stylesheet")
    ap.add_argument("--no-class-macros", action="store_true",
                    help="omit #define CLS_* macros (use with --classes-from)")
    ap.add_argument("--color-format", choices=["rgb565", "argb8888"], default="rgb565",
                    help="packed color output format")
    ap.add_argument("--class-bits", type=int, choices=[16, 32], default=16,
                    help="width of class_mask bitfield")
    ap.add_argument("input")
    ap.add_argument("output", nargs="?", help="defaults to stdout")
    args = ap.parse_args()

    try:
        with open(args.input, "r", encoding="utf-8") as f:
            text = f.read()
        seed_classes = None
        if args.classes_from:
            with open(args.classes_from, "r", encoding="utf-8") as cf:
                seed_classes = extract_classes(cf.read(), max_class_bits=args.class_bits)
    except OSError as exc:
        print(f"css2c: {exc}", file=sys.stderr)
        return 2
    except CssError as exc:
        print(f"css2c: {args.classes_from}: {exc}", file=sys.stderr)
        return 1

    try:
        out = compile_css(
            text,
            strict_hash=args.hash_mode == "strict",
            prefix=args.prefix,
            seed_classes=seed_classes,
            emit_class_macros=not args.no_class_macros,
            color_format=args.color_format,
            class_bits=args.class_bits,
        )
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
#!/usr/bin/env python3
"""
tools/ui2c.py - Compile declarative .ui XML layouts into zero-malloc C headers.

Usage:
    ui2c.py [--prefix g_ui] [--css style.css ...] [--class-bits 16|32] [--desktop]
            [--out out.h] <in.ui> [<out.h>]
"""

from __future__ import annotations

import argparse
import os
import re
import sys
import xml.etree.ElementTree as ET

_TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)

from css2c import TAGS, CssError, extract_classes  # noqa: E402

VALID_WIDGET_TAGS = {k: v for k, v in TAGS.items() if k != "*"}

ALLOWED_ATTRS = frozenset(
    {
        "id",
        "class",
        "text",
        "width",
        "height",
        "checked",
        "disabled",
        "focused",
        "visible",
        "tooltip",
        "min",
        "max",
        "value",
        "step",
        "on-click",
        "on-change",
    }
)

_IDENT_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
_C11_KEYWORDS = frozenset(
    {
        "auto", "break", "case", "char", "const", "continue", "default", "do",
        "double", "else", "enum", "extern", "float", "for", "goto", "if",
        "inline", "int", "long", "register", "restrict", "return", "short",
        "signed", "sizeof", "static", "struct", "switch", "typedef", "union",
        "unsigned", "void", "volatile", "while",
        "_Alignas", "_Alignof", "_Atomic", "_Bool", "_Complex", "_Generic",
        "_Imaginary", "_Noreturn", "_Static_assert", "_Thread_local",
    }
)


class UiError(Exception):
    """Error raised when declarative XML widget attributes or structure are invalid."""

    pass


def _c_ident(raw: str, what: str) -> str:
    """Normalize hyphens to underscores and validate as a C identifier."""
    ident = raw.strip().replace("-", "_")
    if not _IDENT_RE.match(ident) or ident in _C11_KEYWORDS:
        raise UiError(f"{what}: '{raw}' is not a valid C identifier")
    return ident


def _c_escape(text: str) -> str:
    """Escape a Python string into a quoted C string literal (neutralizing trigraphs)."""
    out: list[str] = ['"']
    prev_q = False
    for ch in text:
        if ch == "\\":
            out.append("\\\\")
            prev_q = False
        elif ch == '"':
            out.append('\\"')
            prev_q = False
        elif ch == "\n":
            out.append("\\n")
            prev_q = False
        elif ch == "\r":
            out.append("\\r")
            prev_q = False
        elif ch == "\t":
            out.append("\\t")
            prev_q = False
        elif ch == "?":
            out.append("\\?" if prev_q else "?")
            prev_q = not prev_q
        elif ord(ch) < 0x20:
            out.append(f"\\{ord(ch):03o}")
            prev_q = False
        else:
            out.append(ch)
            prev_q = False
    out.append('"')
    return "".join(out)


def _parse_bool(raw: str, what: str) -> bool:
    """Parse boolean attribute literals ('true'/'1'/'yes' vs 'false'/'0'/'no')."""
    s = raw.strip().lower()
    if s in ("true", "1", "yes"):
        return True
    if s in ("false", "0", "no"):
        return False
    raise UiError(f"{what}: invalid boolean '{raw}'")


def _parse_i16(raw: str, what: str, non_negative: bool = False) -> int:
    """Parse an integer attribute (decimal or hex) constrained to signed 16-bit bounds."""
    try:
        val = int(raw.strip(), 0)
    except ValueError:
        raise UiError(f"{what}: invalid integer '{raw}'") from None
    lo = 0 if non_negative else -32768
    if not lo <= val <= 32767:
        raise UiError(f"{what}: value {val} out of range [{lo}, 32767]")
    return val


def compile_ui(
    xml_text: str,
    prefix: str = "g_ui",
    classes: dict[str, int] | None = None,
    class_bits: int = 16,
) -> str:
    """Compile a declarative `.ui` XML document into zero-malloc C node builders."""
    prefix_id = _c_ident(prefix, "--prefix")
    if class_bits not in (16, 32):
        raise UiError(f"unsupported class_bits '{class_bits}'")
    cls_map = classes if classes is not None else {}

    try:
        root_elem = ET.fromstring(xml_text)
    except ET.ParseError as exc:
        raise UiError(f"malformed XML: {exc}") from None

    if root_elem.tag == "ui":
        if root_elem.attrib:
            bad = ", ".join(sorted(root_elem.attrib.keys()))
            raise UiError(f"<ui> wrapper does not accept attributes ({bad})")
        top_elems = list(root_elem)
    else:
        top_elems = [root_elem]

    ids: list[str] = []
    seen_ids: set[str] = set()
    callbacks: dict[str, str] = {}  # cb_name -> "click" | "change"
    stmts: list[str] = []
    counter = [0]
    first_node_var: list[str | None] = [None]
    top_vars: list[str] = []

    def register_cb(name: str, kind: str) -> str:
        cb = _c_ident(name, f"on-{kind}")
        prev = callbacks.get(cb)
        if prev is not None and prev != kind:
            raise UiError(
                f"callback '{cb}' used as both on-{prev} and on-{kind}"
            )
        callbacks[cb] = kind
        return cb

    def visit(elem: ET.Element, parent_expr: str) -> None:
        tag_name = elem.tag
        if tag_name not in VALID_WIDGET_TAGS:
            raise UiError(f"unknown widget tag '<{tag_name}>'")

        for attr in elem.attrib:
            if attr not in ALLOWED_ATTRS:
                raise UiError(f"<{tag_name}>: unsupported attribute '{attr}'")

        idx = counter[0]
        counter[0] += 1
        var = f"n{idx}"
        if parent_expr == "parent":
            top_vars.append(var)

        cls_mask = 0
        if "class" in elem.attrib:
            for cname in elem.attrib["class"].split():
                if cname not in cls_map:
                    raise UiError(f"<{tag_name}>: unknown CSS class '{cname}'")
                cls_mask |= 1 << cls_map[cname]

        cls_lit = (
            f"0x{cls_mask:08X}u" if class_bits == 32 else f"0x{cls_mask:04X}u"
        )
        stmts.append(
            f"    {var} = egui_add_node(ctx, {parent_expr}, "
            f"(uint8_t)TAG_{tag_name.upper()}, (GuiClassMask){cls_lit});"
        )
        stmts.append(f"    if ({var} == EGUI_NULL_IDX) goto fail;")

        if first_node_var[0] is None:
            first_node_var[0] = var
            stmts.append(f"    if (out_ids) out_ids->root = {var};")

        if "id" in elem.attrib:
            ident = _c_ident(elem.attrib["id"], f"<{tag_name}> id")
            if ident in seen_ids:
                raise UiError(f"duplicate id '{ident}'")
            if ident == "root" and first_node_var[0] != var:
                raise UiError("id 'root' is reserved for the first node")
            seen_ids.add(ident)
            if ident != "root":
                ids.append(ident)
                stmts.append(f"    if (out_ids) out_ids->{ident} = {var};")

        text_val: str | None = None
        if "text" in elem.attrib:
            text_val = elem.attrib["text"]
        elif elem.text and elem.text.strip():
            text_val = elem.text.strip()
        if text_val is not None:
            stmts.append(f"    egui_set_text(ctx, {var}, {_c_escape(text_val)});")

        if "width" in elem.attrib or "height" in elem.attrib:
            if ("width" in elem.attrib) != ("height" in elem.attrib):
                raise UiError(
                    f"<{tag_name}>: specify both 'width' and 'height' together"
                )
            w = _parse_i16(elem.attrib["width"], f"<{tag_name}> width", True)
            h = _parse_i16(elem.attrib["height"], f"<{tag_name}> height", True)
            stmts.append(
                f"    egui_set_size(ctx, {var}, (int16_t){w}, (int16_t){h});"
            )

        for attr, st_macro in (
            ("checked", "ST_CHECKED"),
            ("disabled", "ST_DISABLED"),
            ("focused", "ST_FOCUSED"),
        ):
            if attr in elem.attrib and _parse_bool(
                elem.attrib[attr], f"<{tag_name}> {attr}"
            ):
                stmts.append(
                    f"    egui_set_state(ctx, {var}, (uint8_t){st_macro}, true);"
                )

        if "visible" in elem.attrib and not _parse_bool(
            elem.attrib["visible"], f"<{tag_name}> visible"
        ):
            stmts.append(f"    egui_set_visible(ctx, {var}, false);")

        if "tooltip" in elem.attrib:
            stmts.append(
                f"    (void)egui_set_tooltip(ctx, {var}, "
                f"{_c_escape(elem.attrib['tooltip'])});"
            )

        has_range_meta = any(k in elem.attrib for k in ("min", "max", "step"))
        if has_range_meta:
            min_v = (
                _parse_i16(elem.attrib["min"], f"<{tag_name}> min")
                if "min" in elem.attrib
                else 0
            )
            max_v = (
                _parse_i16(elem.attrib["max"], f"<{tag_name}> max")
                if "max" in elem.attrib
                else 100
            )
            val_v = (
                _parse_i16(elem.attrib["value"], f"<{tag_name}> value")
                if "value" in elem.attrib
                else min_v
            )
            step_v = (
                _parse_i16(elem.attrib["step"], f"<{tag_name}> step", True)
                if "step" in elem.attrib
                else 1
            )
            stmts.append(
                f"    (void)egui_set_range(ctx, {var}, (int16_t){min_v}, "
                f"(int16_t){max_v}, (int16_t){val_v}, (int16_t){step_v});"
            )
        elif "value" in elem.attrib:
            val_v = _parse_i16(elem.attrib["value"], f"<{tag_name}> value")
            stmts.append(f"    egui_set_value(ctx, {var}, (int16_t){val_v});")

        if "on-click" in elem.attrib:
            cb = register_cb(elem.attrib["on-click"], "click")
            stmts.append(
                f"    if (cbs && cbs->{cb}) egui_set_on_click(ctx, {var}, cbs->{cb});"
            )

        if "on-change" in elem.attrib:
            cb = register_cb(elem.attrib["on-change"], "change")
            stmts.append(
                f"    if (cbs && cbs->{cb}) "
                f"egui_set_on_value_change(ctx, {var}, cbs->{cb});"
            )

        for child in elem:
            visit(child, var)

    for top in top_elems:
        visit(top, "parent")

    guard = f"EGUI_UI_{prefix_id.upper()}_H"
    out: list[str] = [
        "/* Auto-generated by tools/ui2c.py - do not edit. */",
        f"#ifndef {guard}",
        f"#define {guard}",
        '#include "egui/egui.h"',
        "",
        f"typedef struct {prefix_id}_ids {{",
        "    GuiIdx root;",
    ]
    for ident in ids:
        out.append(f"    GuiIdx {ident};")
    out.append(f"}} {prefix_id}_ids;")
    out.append("")
    out.append(f"typedef struct {prefix_id}_cbs {{")
    if callbacks:
        for cb, kind in callbacks.items():
            if kind == "click":
                out.append(f"    void (*{cb})(GuiIdx node, void *user);")
            else:
                out.append(
                    f"    void (*{cb})(GuiIdx node, int16_t value, void *user);"
                )
    else:
        out.append("    uint8_t _unused;")
    out.append(f"}} {prefix_id}_cbs;")
    out.append("")
    out.append(
        f"static inline GuiIdx {prefix_id}_build(GuiCtx *ctx, GuiIdx parent, "
        f"{prefix_id}_ids *out_ids, const {prefix_id}_cbs *cbs)"
    )
    out.append("{")
    out.append("    if (out_ids) {")
    out.append("        out_ids->root = EGUI_NULL_IDX;")
    for ident in ids:
        out.append(f"        out_ids->{ident} = EGUI_NULL_IDX;")
    out.append("    }")
    if not top_elems:
        out.append("    (void)ctx;")
        out.append("    (void)parent;")
        out.append("    (void)cbs;")
        out.append("    return EGUI_NULL_IDX;")
    else:
        out.append("    if (!ctx) return EGUI_NULL_IDX;")
        if not callbacks:
            out.append("    (void)cbs;")
        for i in range(counter[0]):
            out.append(f"    GuiIdx n{i} = EGUI_NULL_IDX;")
        out.extend(stmts)
        out.append(f"    return {first_node_var[0]};")
        out.append("fail:")
        for tvar in top_vars:
            out.append(f"    if ({tvar} != EGUI_NULL_IDX) egui_remove_node(ctx, {tvar});")
        out.append("    if (out_ids) {")
        out.append("        out_ids->root = EGUI_NULL_IDX;")
        for ident in ids:
            out.append(f"        out_ids->{ident} = EGUI_NULL_IDX;")
        out.append("    }")
        out.append("    return EGUI_NULL_IDX;")
    out.append("}")
    out.append(f"#endif /* {guard} */")
    out.append("")
    return "\n".join(out)


def _load_classes(css_paths: list[str], class_bits: int) -> dict[str, int]:
    """Load class bit assignments across one or more CSS files via css2c.extract_classes."""
    classes: dict[str, int] = {}
    for path in css_paths:
        with open(path, "r", encoding="utf-8") as f:
            css_text = f.read()
        try:
            extract_classes(css_text, classes, max_class_bits=class_bits)
        except CssError as exc:
            raise UiError(f"{path}: {exc}") from None
    return classes


def main(argv: list[str] | None = None) -> int:
    """CLI entrypoint compiling a `.ui` XML file into a static C builder header."""
    ap = argparse.ArgumentParser(
        description="compile declarative eGUI .ui XML into a zero-malloc C header"
    )
    ap.add_argument("--prefix", default="g_ui", help="C symbol prefix (default: g_ui)")
    ap.add_argument(
        "--css",
        action="append",
        default=[],
        help="CSS file defining class bit positions (repeatable)",
    )
    ap.add_argument(
        "--class-bits",
        type=int,
        choices=[16, 32],
        default=16,
        help="width of GuiClassMask (16 for MCU, 32 for desktop)",
    )
    ap.add_argument(
        "--desktop",
        action="store_true",
        help="shortcut for --class-bits 32",
    )
    ap.add_argument("--out", default=None, help="output header path")
    ap.add_argument("input", help="input .ui XML file")
    ap.add_argument("output", nargs="?", help="output header path (defaults to stdout)")
    args = ap.parse_args(argv)

    class_bits = 32 if args.desktop else args.class_bits
    out_path = args.out if args.out is not None else args.output

    try:
        with open(args.input, "r", encoding="utf-8") as f:
            xml_text = f.read()
        classes = _load_classes(args.css, class_bits)
        hdr = compile_ui(
            xml_text, prefix=args.prefix, classes=classes, class_bits=class_bits
        )
    except OSError as exc:
        print(f"ui2c: error: {exc}", file=sys.stderr)
        return 1
    except UiError as exc:
        print(f"ui2c: error: {exc}", file=sys.stderr)
        return 1

    if out_path:
        parent_dir = os.path.dirname(os.path.abspath(out_path))
        if parent_dir:
            os.makedirs(parent_dir, exist_ok=True)
        with open(out_path, "w", encoding="utf-8") as f:
            f.write(hdr)
    else:
        sys.stdout.write(hdr)
    return 0


if __name__ == "__main__":
    sys.exit(main())

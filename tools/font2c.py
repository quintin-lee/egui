#!/usr/bin/env python3
"""font2c - bake a TTF into a 1bpp or 4bpp A4 bitmap font header for eGUI.

Glyphs default to printable ASCII 0x20-0x7E, or a compact sorted Unicode/CJK
subset via --range, --charset, or --charset-file.

Usage:
    font2c.py --ttf FONT.ttf --size 14 --out font.h [--name g_font]
               [--bpp 1|4] [--range 0x20-0x7E]
               [--charset "你好世界"] [--charset-file chars.txt]
"""

from __future__ import annotations

import argparse
import math
import re
import sys

_IDENT_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*\Z")


def parse_codepoint_spec(
    range_spec: str | None = None,
    charset: str | None = None,
    charset_file: str | None = None,
    first_code: int = 0x20,
    last_code: int = 0x7E,
) -> tuple[list[int], bool]:
    """Return (sorted_codepoints, is_sparse) from CLI options."""
    if not range_spec and charset is None and not charset_file:
        if not (0 <= first_code <= last_code <= 0x10FFFF):
            raise ValueError(f"invalid codepoint range 0x{first_code:X}..0x{last_code:X}")
        codes = list(range(first_code, last_code + 1))
        return codes, (last_code > 255)

    code_set: set[int] = set()
    contiguous_ascii_only = charset is None and not charset_file
    if range_spec:
        parts = [p.strip() for p in range_spec.split(",") if p.strip()]
        if len(parts) != 1:
            contiguous_ascii_only = False
        for part in parts:
            if "-" in part:
                a_s, b_s = part.split("-", 1)
                a, b = int(a_s.strip(), 0), int(b_s.strip(), 0)
                if not (0 <= a <= b <= 0x10FFFF):
                    raise ValueError(f"invalid codepoint range '{part}'")
                code_set.update(range(a, b + 1))
            else:
                contiguous_ascii_only = False
                cp = int(part, 0)
                if not (0 <= cp <= 0x10FFFF):
                    raise ValueError(f"invalid codepoint '{part}'")
                code_set.add(cp)
        if contiguous_ascii_only and parts:
            a_s, b_s = parts[0].split("-", 1)
            a, b = int(a_s.strip(), 0), int(b_s.strip(), 0)
            if 0 <= a <= b <= 255:
                return list(range(a, b + 1)), False

    if charset is not None:
        for ch in charset:
            cp = ord(ch)
            if cp >= 0x20:
                code_set.add(cp)

    if charset_file:
        with open(charset_file, "r", encoding="utf-8") as f:
            for ch in f.read():
                cp = ord(ch)
                if cp >= 0x20:
                    code_set.add(cp)

    if not code_set:
        raise ValueError("empty character set")
    code_set.add(ord("?"))
    return sorted(code_set), True


def build(
    tff_path: str,
    size: int,
    first: int,
    last: int,
    name: str,
    threshold: int,
    bpp: int = 1,
    codepoints: list[int] | None = None,
    sparse: bool = False,
) -> str:
    """Load a TrueType font via Pillow and bake it into a C GuiFont header."""
    from PIL import ImageFont

    font = ImageFont.truetype(tff_path, size)
    return bake(
        font,
        tff_path,
        size,
        first,
        last,
        name,
        threshold,
        bpp=bpp,
        codepoints=codepoints,
        sparse=sparse,
    )


def bake(
    font,
    tff_path: str,
    size: int,
    first: int,
    last: int,
    name: str,
    threshold: int,
    bpp: int = 1,
    codepoints: list[int] | None = None,
    sparse: bool = False,
) -> str:
    """Rasterize glyphs from an opened Pillow ImageFont into 1bpp/4bpp C font tables."""
    if bpp not in (1, 4):
        raise ValueError(f"unsupported bpp '{bpp}' (expected 1 or 4)")
    codes = list(codepoints) if codepoints is not None else list(range(first, last + 1))
    if not codes:
        raise ValueError("empty codepoint list")
    sample = [chr(c) for c in codes if chr(c).strip()]
    ascent, descent = font.getmetrics()
    fh = ascent + descent
    fw_f = 0.0
    for ch in sample:
        adv_w = float(font.getlength(ch))
        bbox = font.getbbox(ch)
        box_w = float(bbox[2]) if bbox else 0.0
        if adv_w > fw_f:
            fw_f = adv_w
        if box_w > fw_f:
            fw_f = box_w
    if fh <= 0 or fh > 255:
        raise SystemExit(f"font2c: unusable height {fh}")
    fw = int(math.ceil(fw_f)) + 1 if fw_f > 0.0 else 0
    if fw <= 0 or fw > 255:
        raise SystemExit(f"font2c: unusable advance width {fw}")

    from PIL import Image, ImageDraw

    glyphs: list[int] = []
    widths: list[int] = []
    rows: list[int] = []

    for code in codes:
        ch = chr(code)
        adv = max(0, min(65535, int(round(font.getlength(ch)))))
        widths.append(adv)
        rows.append(len(glyphs))
        cell = Image.new("L", (fw, fh), 0)
        if ch.strip():
            ImageDraw.Draw(cell).text((0, 0), ch, font=font, fill=255)
        if bpp == 4:
            wbytes = (fw + 1) // 2
            for y in range(fh):
                for bx in range(wbytes):
                    x0 = bx * 2
                    x1 = x0 + 1
                    a0 = cell.getpixel((x0, y)) if x0 < fw else 0
                    a1 = cell.getpixel((x1, y)) if x1 < fw else 0
                    n0 = min(15, (a0 + 8) // 17)
                    n1 = min(15, (a1 + 8) // 17)
                    glyphs.append((n0 << 4) | n1)
        else:
            wbytes = (fw + 7) // 8
            for y in range(fh):
                for bx in range(wbytes):
                    byte = 0
                    for bit in range(8):
                        x = bx * 8 + bit
                        on = x < fw and cell.getpixel((x, y)) >= threshold
                        byte = (byte << 1) | (1 if on else 0)
                    glyphs.append(byte)
    rows.append(len(glyphs))
    return _emit_font_header(
        tff_path,
        size,
        codes,
        fh,
        fw,
        name,
        glyphs,
        rows,
        widths,
        bpp=bpp,
        sparse=sparse,
    )


def _emit_font_header(
    source_desc: str,
    size: int,
    codes: list[int],
    fh: int,
    fw: int,
    name: str,
    glyphs: list[int],
    rows: list[int],
    widths: list[int],
    bpp: int = 1,
    sparse: bool = False,
) -> str:
    """Format glyph bitmaps, offsets, advance widths, and optional sparse tables as C."""
    if not _IDENT_RE.match(name):
        raise ValueError(f"invalid C identifier '{name}'")
    if not codes or len(codes) > 65535:
        raise ValueError(f"codepoint count {len(codes)} out of range 1..65535")
    safe_desc = source_desc.replace("*/", "* /").replace("\r", " ").replace("\n", " ")
    clamped_widths = [max(0, min(65535, int(w))) for w in widths]
    first = 0 if sparse else codes[0]
    last = 0 if sparse else codes[-1]
    use_rows32 = len(glyphs) > 65535

    def c_array(label: str, vals: list[int], width: int = 12) -> list[str]:
        out = [f"static const uint8_t {label}[] = {{"]
        for i in range(0, len(vals), width):
            out.append("    " + "".join(f"0x{v:02X}," for v in vals[i : i + width]))
        if not vals:
            out.append("    0x00,")
        out.append("};")
        return out

    def c_int_array(ctype: str, label: str, vals: list[int], fmt_hex: bool = False) -> list[str]:
        out = [f"static const {ctype} {label}[] = {{"]
        for i in range(0, len(vals), 10):
            if fmt_hex:
                out.append("    " + "".join(f"0x{v:X}u," for v in vals[i : i + 10]))
            else:
                out.append("    " + "".join(f"{v}," for v in vals[i : i + 10]))
        if not vals:
            out.append("    0,")
        out.append("};")
        return out

    out = [
        f"/* Auto-generated by tools/font2c.py from {safe_desc} (size {size}, {bpp}bpp) */",
        "#pragma once",
        '#include "egui.h"',
        "",
        f"#define {name.upper()}_FIRST 0x{first:02X}",
        f"#define {name.upper()}_LAST  0x{last:02X}",
        f"#define {name.upper()}_H     {fh}",
        f"#define {name.upper()}_W     {fw}",
        f"#define {name.upper()}_BPP   {bpp}",
        f"#define {name.upper()}_COUNT {len(codes)}",
        "",
    ]
    out += c_array(f"{name}_glyphs", glyphs)
    out.append("")
    if use_rows32:
        out += c_int_array("uint32_t", f"{name}_rows32", rows)
        rows_expr = "(const uint16_t *)0"
        rows32_expr = f"{name}_rows32"
    else:
        out += c_int_array("uint16_t", f"{name}_rows", rows)
        rows_expr = f"{name}_rows"
        rows32_expr = "(const uint32_t *)0"
    out.append("")
    out += c_int_array("uint16_t", f"{name}_adv", clamped_widths)
    out.append("")
    if sparse:
        out += c_int_array("uint32_t", f"{name}_codepoints", codes, fmt_hex=True)
        out.append("")
        cp_expr = f"{name}_codepoints"
    else:
        cp_expr = "(const uint32_t *)0"
    out.append(f"static const GuiFont {name} = {{")
    out.append(f"    {name}_glyphs, {rows_expr}, {name}_adv,")
    out.append(f"    {name.upper()}_FIRST, {name.upper()}_LAST, {fh}, {fw},")
    out.append(f"    {bpp}u, 0u, {len(codes)}u, {cp_expr}, {rows32_expr}")
    out.append("};")
    out.append("")
    return "\n".join(out)


# Stdlib-only 5x7 ASCII bitmap font (0x20..0x7E), 7 rows of 5-bit MSB-left rows.
BUILTIN_5X7: dict[int, tuple[int, int, int, int, int, int, int]] = {
    0x20: (0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00),  # ' '
    0x21: (0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04),  # '!'
    0x22: (0x0A, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00),  # '"'
    0x23: (0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A),  # '#'
    0x24: (0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04),  # '$'
    0x25: (0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03),  # '%'
    0x26: (0x08, 0x14, 0x14, 0x08, 0x15, 0x12, 0x0D),  # '&'
    0x27: (0x06, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00),  # '\''
    0x28: (0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02),  # '('
    0x29: (0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08),  # ')'
    0x2A: (0x00, 0x0A, 0x04, 0x1F, 0x04, 0x0A, 0x00),  # '*'
    0x2B: (0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00),  # '+'
    0x2C: (0x00, 0x00, 0x00, 0x00, 0x06, 0x04, 0x08),  # ','
    0x2D: (0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00),  # '-'
    0x2E: (0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06),  # '.'
    0x2F: (0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10),  # '/'
    0x30: (0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E),  # '0'
    0x31: (0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E),  # '1'
    0x32: (0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F),  # '2'
    0x33: (0x0E, 0x11, 0x01, 0x0E, 0x01, 0x11, 0x0E),  # '3'
    0x34: (0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02),  # '4'
    0x35: (0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E),  # '5'
    0x36: (0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E),  # '6'
    0x37: (0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08),  # '7'
    0x38: (0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E),  # '8'
    0x39: (0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C),  # '9'
    0x3A: (0x00, 0x06, 0x06, 0x00, 0x06, 0x06, 0x00),  # ':'
    0x3B: (0x00, 0x06, 0x06, 0x00, 0x06, 0x04, 0x08),  # ';'
    0x3C: (0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02),  # '<'
    0x3D: (0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00),  # '='
    0x3E: (0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08),  # '>'
    0x3F: (0x0E, 0x11, 0x01, 0x06, 0x04, 0x00, 0x04),  # '?'
    0x40: (0x0E, 0x11, 0x17, 0x15, 0x17, 0x10, 0x0E),  # '@'
    0x41: (0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11),  # 'A'
    0x42: (0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E),  # 'B'
    0x43: (0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E),  # 'C'
    0x44: (0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E),  # 'D'
    0x45: (0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F),  # 'E'
    0x46: (0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10),  # 'F'
    0x47: (0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F),  # 'G'
    0x48: (0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11),  # 'H'
    0x49: (0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E),  # 'I'
    0x4A: (0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C),  # 'J'
    0x4B: (0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11),  # 'K'
    0x4C: (0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F),  # 'L'
    0x4D: (0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11),  # 'M'
    0x4E: (0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11),  # 'N'
    0x4F: (0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E),  # 'O'
    0x50: (0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10),  # 'P'
    0x51: (0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D),  # 'Q'
    0x52: (0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11),  # 'R'
    0x53: (0x0E, 0x11, 0x10, 0x0E, 0x01, 0x11, 0x0E),  # 'S'
    0x54: (0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04),  # 'T'
    0x55: (0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E),  # 'U'
    0x56: (0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04),  # 'V'
    0x57: (0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11),  # 'W'
    0x58: (0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11),  # 'X'
    0x59: (0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04),  # 'Y'
    0x5A: (0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F),  # 'Z'
    0x5B: (0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E),  # '['
    0x5C: (0x10, 0x10, 0x08, 0x04, 0x02, 0x01, 0x01),  # '\\'
    0x5D: (0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E),  # ']'
    0x5E: (0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00),  # '^'
    0x5F: (0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F),  # '_'
    0x60: (0x08, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00),  # '`'
    0x61: (0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F),  # 'a'
    0x62: (0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E),  # 'b'
    0x63: (0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E),  # 'c'
    0x64: (0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F),  # 'd'
    0x65: (0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E),  # 'e'
    0x66: (0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08),  # 'f'
    0x67: (0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x0E),  # 'g'
    0x68: (0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11),  # 'h'
    0x69: (0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E),  # 'i'
    0x6A: (0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C),  # 'j'
    0x6B: (0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12),  # 'k'
    0x6C: (0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E),  # 'l'
    0x6D: (0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11),  # 'm'
    0x6E: (0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11),  # 'n'
    0x6F: (0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E),  # 'o'
    0x70: (0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10),  # 'p'
    0x71: (0x00, 0x00, 0x0D, 0x13, 0x0F, 0x01, 0x01),  # 'q'
    0x72: (0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10),  # 'r'
    0x73: (0x00, 0x00, 0x0E, 0x10, 0x0E, 0x01, 0x1E),  # 's'
    0x74: (0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06),  # 't'
    0x75: (0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D),  # 'u'
    0x76: (0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04),  # 'v'
    0x77: (0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A),  # 'w'
    0x78: (0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11),  # 'x'
    0x79: (0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E),  # 'y'
    0x7A: (0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F),  # 'z'
    0x7B: (0x02, 0x04, 0x04, 0x08, 0x04, 0x04, 0x02),  # '{'
    0x7C: (0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04),  # '|'
    0x7D: (0x08, 0x04, 0x04, 0x02, 0x04, 0x04, 0x08),  # '}'
    0x7E: (0x00, 0x00, 0x08, 0x15, 0x02, 0x00, 0x00),  # '~'
}


def _fallback_pattern(code: int) -> tuple[int, int, int, int, int, int, int]:
    """Return a 5x7 bitmask pattern from BUILTIN_5X7 or a deterministic hash glyph."""
    if code in BUILTIN_5X7:
        return BUILTIN_5X7[code]
    # Deterministic framed 5x7 synthetic glyph for non-ASCII / CJK fallback-mono testing.
    h0 = (code * 0x9E3779B1) & 0xFFFFFFFF
    return (
        0x1F,
        0x11 | (((h0 >> 0) & 0x07) << 1),
        0x11 | (((h0 >> 3) & 0x07) << 1),
        0x11 | (((h0 >> 6) & 0x07) << 1),
        0x11 | (((h0 >> 9) & 0x07) << 1),
        0x11 | (((h0 >> 12) & 0x07) << 1),
        0x1F,
    )


def bake_builtin_5x7(
    first: int,
    last: int,
    name: str,
    bpp: int = 1,
    codepoints: list[int] | None = None,
    sparse: bool = False,
) -> str:
    """Bake a stdlib-only 5x7 bitmap font (1bpp or 4bpp A4, no Pillow required)."""
    if bpp not in (1, 4):
        raise ValueError(f"unsupported bpp '{bpp}' (expected 1 or 4)")
    if codepoints is None:
        if not (0 <= first <= last <= 255):
            raise ValueError(f"invalid codepoint range 0x{first:02X}..0x{last:02X}")
        codes = list(range(first, last + 1))
    else:
        codes = list(codepoints)
        if not codes:
            raise ValueError("empty codepoint list")

    fw, fh = 6, 8
    glyphs: list[int] = []
    rows: list[int] = []
    widths: list[int] = []
    for code in codes:
        widths.append(fw)
        rows.append(len(glyphs))
        pat = _fallback_pattern(code)
        if bpp == 4:
            for y in range(7):
                row5 = pat[y] & 0x1F
                for bx in range(3):
                    x0 = bx * 2
                    x1 = x0 + 1
                    n0 = 0xF if (x0 < 5 and ((row5 >> (4 - x0)) & 1)) else 0
                    n1 = 0xF if (x1 < 5 and ((row5 >> (4 - x1)) & 1)) else 0
                    glyphs.append((n0 << 4) | n1)
            glyphs.extend([0x00, 0x00, 0x00])
        else:
            for y in range(7):
                glyphs.append((pat[y] & 0x1F) << 3)
            glyphs.append(0x00)
    rows.append(len(glyphs))
    return _emit_font_header(
        "<builtin-5x7>",
        8,
        codes,
        fh,
        fw,
        name,
        glyphs,
        rows,
        widths,
        bpp=bpp,
        sparse=sparse,
    )


def _have_pil() -> bool:
    """Return True when Pillow (PIL) can be imported for TTF rasterization."""
    try:
        import PIL  # noqa: F401
    except ImportError:
        return False
    return True


def main() -> int:
    """CLI entrypoint generating dense or sparse 1bpp/4bpp C font headers."""
    ap = argparse.ArgumentParser(description="bake a TTF into an eGUI 1bpp/4bpp font")
    ap.add_argument("--ttf", default=None, help="a TrueType font to bake")
    ap.add_argument("--size", type=int, default=14)
    ap.add_argument("--first-code", type=lambda s: int(s, 0), default=0x20)
    ap.add_argument("--last-code", type=lambda s: int(s, 0), default=0x7E)
    ap.add_argument("--range", dest="range_spec", default=None,
                    help="comma-separated codepoint ranges or hex values (e.g. 0x20-0x7E,0x4E00-0x4E20)")
    ap.add_argument("--charset", default=None,
                    help="string of Unicode characters to include (emits sparse codepoints[])")
    ap.add_argument("--charset-file", default=None,
                    help="UTF-8 file whose unique characters are included in a sparse subset")
    ap.add_argument("--bpp", type=int, choices=(1, 4), default=1,
                    help="bits per pixel: 1 = monochrome (default), 4 = 4bpp A4 anti-aliased")
    ap.add_argument("--name", default="g_font")
    ap.add_argument("--threshold", type=int, default=128)
    ap.add_argument("--out", required=True)
    ap.add_argument("--fallback-mono", action="store_true",
                    help="ignore --ttf and bake a built-in 5x7 bitmap font")
    args = ap.parse_args()

    try:
        codes, sparse = parse_codepoint_spec(
            range_spec=args.range_spec,
            charset=args.charset,
            charset_file=args.charset_file,
            first_code=args.first_code,
            last_code=args.last_code,
        )
        if args.fallback_mono or not args.ttf or not _have_pil():
            if not args.fallback_mono and args.ttf and not _have_pil():
                print("font2c: Pillow unavailable, using built-in 5x7 fallback font",
                      file=sys.stderr)
            text = bake_builtin_5x7(
                args.first_code,
                args.last_code,
                args.name,
                bpp=args.bpp,
                codepoints=codes if (sparse or args.range_spec) else None,
                sparse=sparse,
            )
        else:
            text = build(
                args.ttf,
                args.size,
                args.first_code,
                args.last_code,
                args.name,
                args.threshold,
                bpp=args.bpp,
                codepoints=codes,
                sparse=sparse,
            )
    except Exception as exc:  # noqa: BLE001 - CLI boundary
        print(f"font2c: {exc}", file=sys.stderr)
        return 1

    with open(args.out, "w", encoding="utf-8") as f:
        f.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
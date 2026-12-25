#!/usr/bin/env python3
"""img2c - AOT asset compiler turning images or built-in icons into C GuiImage headers.

Stdlib-first: supports binary PPM (P6) and procedural built-in icons with zero
third-party dependencies; uses Pillow automatically when installed to load PNG/JPG
and resize images cleanly.

Usage:
    img2c.py --name g_logo [--format rgb565|argb8888|a8] [--size 28x28]
             (--in path/to/img.png | --builtin-icon logo|info|warn|check)
             [--out generated/logo.h]
"""

from __future__ import annotations

import argparse
import math
import pathlib
import re
import sys
from typing import Iterable


def _parse_size(spec: str) -> tuple[int, int]:
    """Parse a 'WxH' dimension flag within valid 1..4096 bounds."""
    m = re.match(r"^\s*(\d+)\s*[xX]\s*(\d+)\s*\Z", spec)
    if not m:
        raise ValueError(f"bad --size '{spec}', expected WxH")
    w, h = int(m.group(1)), int(m.group(2))
    if w <= 0 or h <= 0 or w > 4096 or h > 4096:
        raise ValueError(f"size {w}x{h} out of valid range 1..4096")
    return w, h


def _clamp_u8(v: float) -> int:
    """Clamp and round a floating-point pixel component to 0..255."""
    if v <= 0.0:
        return 0
    if v >= 255.0:
        return 255
    return int(round(v))


def _dist_seg(px: float, py: float, ax: float, ay: float, bx: float, by: float) -> float:
    """Compute Euclidean distance from point (px, py) to segment [(ax, ay), (bx, by)]."""
    vx, vy = bx - ax, by - ay
    wx, wy = px - ax, py - ay
    denom = vx * vx + vy * vy
    t = 0.0 if denom <= 1e-9 else max(0.0, min(1.0, (wx * vx + wy * vy) / denom))
    dx, dy = px - (ax + t * vx), py - (ay + t * vy)
    return math.hypot(dx, dy)


def _sd_round_rect(px: float, py: float, x0: float, y0: float, x1: float, y1: float, r: float) -> float:
    """Evaluate signed distance to an axis-aligned rounded rectangle."""
    cx = (x0 + x1) * 0.5
    cy = (y0 + y1) * 0.5
    hx = (x1 - x0) * 0.5 - r
    hy = (y1 - y0) * 0.5 - r
    dx = abs(px - cx) - hx
    dy = abs(py - cy) - hy
    return math.hypot(max(dx, 0.0), max(dy, 0.0)) + min(max(dx, dy), 0.0) - r


def _blend_over(dst: tuple[int, int, int, int], src: tuple[int, int, int, int]) -> tuple[int, int, int, int]:
    """Porter-Duff alpha-composite RGBA tuple src over dst."""
    sa = src[3] / 255.0
    da = dst[3] / 255.0
    oa = sa + da * (1.0 - sa)
    if oa <= 1e-6:
        return (0, 0, 0, 0)
    r = (src[0] * sa + dst[0] * da * (1.0 - sa)) / oa
    g = (src[1] * sa + dst[1] * da * (1.0 - sa)) / oa
    b = (src[2] * sa + dst[2] * da * (1.0 - sa)) / oa
    return (_clamp_u8(r), _clamp_u8(g), _clamp_u8(b), _clamp_u8(oa * 255.0))


def builtin_icon_rgba(kind: str, w: int, h: int) -> list[tuple[int, int, int, int]]:
    """Render crisp procedural RGBA icons using signed-distance anti-aliasing."""
    pixels: list[tuple[int, int, int, int]] = []
    if kind == "logo":
        bg_c1 = (37, 99, 235)   # #2563eb
        bg_c2 = (14, 165, 233)  # #0ea5e9
        pad = 0.06
        rad = 0.24
        for y in range(h):
            ny = (y + 0.5) / h
            for x in range(w):
                nx = (x + 0.5) / w
                sd_bg = _sd_round_rect(nx, ny, pad, pad, 1.0 - pad, 1.0 - pad, rad)
                cov_bg = max(0.0, min(1.0, 0.5 - sd_bg * min(w, h)))
                if cov_bg <= 0.0:
                    pixels.append((0, 0, 0, 0))
                    continue
                t = max(0.0, min(1.0, (nx + ny) * 0.5))
                br = _clamp_u8(bg_c1[0] + (bg_c2[0] - bg_c1[0]) * t)
                bg = _clamp_u8(bg_c1[1] + (bg_c2[1] - bg_c1[1]) * t)
                bb = _clamp_u8(bg_c1[2] + (bg_c2[2] - bg_c1[2]) * t)
                px_col = (br, bg, bb, _clamp_u8(cov_bg * 255.0))

                # Stylized "e" / window glyph inside badge
                d1 = _sd_round_rect(nx, ny, 0.26, 0.26, 0.74, 0.42, 0.04)
                d2 = _sd_round_rect(nx, ny, 0.26, 0.49, 0.47, 0.74, 0.04)
                d3 = _sd_round_rect(nx, ny, 0.53, 0.49, 0.74, 0.74, 0.04)
                sd_fg = min(d1, d2, d3)
                cov_fg = max(0.0, min(1.0, 0.5 - sd_fg * min(w, h)))
                if cov_fg > 0.0:
                    px_col = _blend_over(px_col, (255, 255, 255, _clamp_u8(cov_fg * 245.0)))
                pixels.append(px_col)
        return pixels

    if kind == "info":
        fill = (37, 99, 235)
        for y in range(h):
            ny = (y + 0.5) / h
            for x in range(w):
                nx = (x + 0.5) / w
                sd = math.hypot(nx - 0.5, ny - 0.5) - 0.44
                cov = max(0.0, min(1.0, 0.5 - sd * min(w, h)))
                if cov <= 0.0:
                    pixels.append((0, 0, 0, 0))
                    continue
                px_col = (fill[0], fill[1], fill[2], _clamp_u8(cov * 255.0))
                d_dot = math.hypot(nx - 0.5, ny - 0.31) - 0.06
                d_bar = _dist_seg(nx, ny, 0.5, 0.46, 0.5, 0.71) - 0.055
                fg_cov = max(0.0, min(1.0, 0.5 - min(d_dot, d_bar) * min(w, h)))
                if fg_cov > 0.0:
                    px_col = _blend_over(px_col, (255, 255, 255, _clamp_u8(fg_cov * 255.0)))
                pixels.append(px_col)
        return pixels

    if kind == "warn":
        fill = (217, 119, 6)
        for y in range(h):
            ny = (y + 0.5) / h
            for x in range(w):
                nx = (x + 0.5) / w
                # Circle badge with exclamation mark
                sd = math.hypot(nx - 0.5, ny - 0.5) - 0.44
                cov = max(0.0, min(1.0, 0.5 - sd * min(w, h)))
                if cov <= 0.0:
                    pixels.append((0, 0, 0, 0))
                    continue
                px_col = (fill[0], fill[1], fill[2], _clamp_u8(cov * 255.0))
                d_bar = _dist_seg(nx, ny, 0.5, 0.27, 0.5, 0.54) - 0.055
                d_dot = math.hypot(nx - 0.5, ny - 0.70) - 0.058
                fg_cov = max(0.0, min(1.0, 0.5 - min(d_bar, d_dot) * min(w, h)))
                if fg_cov > 0.0:
                    px_col = _blend_over(px_col, (255, 255, 255, _clamp_u8(fg_cov * 255.0)))
                pixels.append(px_col)
        return pixels

    if kind == "check":
        fill = (22, 163, 74)
        for y in range(h):
            ny = (y + 0.5) / h
            for x in range(w):
                nx = (x + 0.5) / w
                sd = math.hypot(nx - 0.5, ny - 0.5) - 0.44
                cov = max(0.0, min(1.0, 0.5 - sd * min(w, h)))
                if cov <= 0.0:
                    pixels.append((0, 0, 0, 0))
                    continue
                px_col = (fill[0], fill[1], fill[2], _clamp_u8(cov * 255.0))
                d1 = _dist_seg(nx, ny, 0.29, 0.52, 0.44, 0.67) - 0.055
                d2 = _dist_seg(nx, ny, 0.44, 0.67, 0.72, 0.35) - 0.055
                fg_cov = max(0.0, min(1.0, 0.5 - min(d1, d2) * min(w, h)))
                if fg_cov > 0.0:
                    px_col = _blend_over(px_col, (255, 255, 255, _clamp_u8(fg_cov * 255.0)))
                pixels.append(px_col)
        return pixels

    raise ValueError(f"unknown builtin icon '{kind}'")


def parse_ppm(data: bytes) -> tuple[int, int, list[tuple[int, int, int, int]]]:
    """Parse binary P6 PPM without external libraries."""
    n = len(data)
    pos = 0

    def next_token() -> bytes:
        nonlocal pos
        while pos < n:
            b = data[pos]
            if b in (9, 10, 13, 32):
                pos += 1
            elif b == ord("#"):
                while pos < n and data[pos] not in (10, 13):
                    pos += 1
            else:
                break
        start = pos
        while pos < n and data[pos] not in (9, 10, 13, 32, ord("#")):
            pos += 1
        return data[start:pos]

    magic = next_token()
    if magic != b"P6":
        raise ValueError(f"unsupported PPM format '{magic.decode('ascii', 'replace')}', expected P6")
    w = int(next_token())
    h = int(next_token())
    maxval = int(next_token())
    if w <= 0 or h <= 0 or maxval != 255:
        raise ValueError(f"invalid PPM header {w}x{h} maxval={maxval}")
    if pos >= n or data[pos] not in (9, 10, 13, 32):
        raise ValueError("missing whitespace before PPM pixel data")
    pos += 1
    expected = w * h * 3
    if n - pos < expected:
        raise ValueError(f"truncated PPM pixel payload: got {n - pos}, expected {expected}")
    raw = data[pos : pos + expected]
    pixels = [(raw[i], raw[i + 1], raw[i + 2], 255) for i in range(0, expected, 3)]
    return w, h, pixels


def _resize_nn(
    src: list[tuple[int, int, int, int]], sw: int, sh: int, dw: int, dh: int
) -> list[tuple[int, int, int, int]]:
    """Nearest-neighbor resize for fallback RGBA buffers without Pillow."""
    if (sw, sh) == (dw, dh):
        return src
    out: list[tuple[int, int, int, int]] = []
    for y in range(dh):
        sy = min(sh - 1, (y * sh) // dh)
        row_off = sy * sw
        for x in range(dw):
            sx = min(sw - 1, (x * sw) // dw)
            out.append(src[row_off + sx])
    return out


def load_image_rgba(path: pathlib.Path, size: tuple[int, int] | None) -> tuple[int, int, list[tuple[int, int, int, int]]]:
    """Load an image file (via Pillow or built-in P6 PPM decoder) as RGBA tuples."""
    try:
        from PIL import Image  # type: ignore

        with Image.open(path) as im:
            rgba = im.convert("RGBA")
            if size is not None and rgba.size != size:
                resample = getattr(getattr(Image, "Resampling", Image), "BILINEAR")
                rgba = rgba.resize(size, resample)
            w, h = rgba.size
            pixels = (
                list(rgba.get_flattened_data())
                if hasattr(rgba, "get_flattened_data")
                else list(rgba.getdata())
            )
            return w, h, pixels
    except ImportError:
        raw = path.read_bytes()
        if raw.startswith(b"P6"):
            w, h, px = parse_ppm(raw)
            if size is not None:
                px = _resize_nn(px, w, h, size[0], size[1])
                w, h = size
            return w, h, px
        raise RuntimeError(f"Pillow is required to decode '{path.suffix}' (only P6 PPM is built-in)")


def encode_pixels(rgba: list[tuple[int, int, int, int]], fmt: str) -> tuple[str, str, list[str]]:
    """Encode RGBA tuples as formatted C literals for argb8888, rgb565, or a8."""
    if fmt == "argb8888":
        vals = [f"0x{(a << 24) | (r << 16) | (g << 8) | b:08X}u" for (r, g, b, a) in rgba]
        return "uint32_t", "EGUI_IMG_ARGB8888", vals
    if fmt == "rgb565":
        vals = []
        for (r, g, b, a) in rgba:
            if a < 255:
                # Composite over black background for opaque 16-bit surface
                r = (r * a + 127) // 255
                g = (g * a + 127) // 255
                b = (b * a + 127) // 255
            c565 = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
            vals.append(f"0x{c565:04X}u")
        return "uint16_t", "EGUI_IMG_RGB565", vals
    if fmt == "a8":
        vals = [f"0x{a:02X}u" for (_, _, _, a) in rgba]
        return "uint8_t", "EGUI_IMG_A8", vals
    raise ValueError(f"unsupported format '{fmt}'")


def _chunked(items: Iterable[str], per_line: int) -> list[str]:
    """Group serialized C initializer tokens into indented comma-separated lines."""
    buf: list[str] = []
    cur: list[str] = []
    for item in items:
        cur.append(item)
        if len(cur) >= per_line:
            buf.append("    " + ", ".join(cur) + ",")
            cur = []
    if cur:
        buf.append("    " + ", ".join(cur) + ",")
    return buf


def generate_header(
    name: str,
    fmt: str,
    w: int,
    h: int,
    rgba: list[tuple[int, int, int, int]],
) -> str:
    """Emit a complete C header defining `<name>_pixels[]` and `GuiImage <name>`."""
    if not re.match(r"^[A-Za-z_][A-Za-z0-9_]*\Z", name):
        raise ValueError(f"invalid C identifier '{name}'")
    if not (1 <= w <= 65535 and 1 <= h <= 65535):
        raise ValueError(f"image size {w}x{h} out of valid range 1..65535")
    ctype, enum_fmt, encoded = encode_pixels(rgba, fmt)
    guard = f"EGUI_ASSET_{name.upper()}_H"
    per_line = 12 if fmt == "a8" else (10 if fmt == "rgb565" else 6)
    lines = [
        f"/* Generated by tools/img2c.py ({w}x{h}, {enum_fmt}). */",
        f"#ifndef {guard}",
        f"#define {guard}",
        "",
        '#include "egui.h"',
        "",
        f"static const {ctype} {name}_pixels[{w * h}] = {{",
        *_chunked(encoded, per_line),
        "};",
        "",
        f"static const GuiImage {name} = {{",
        f"    {w}u, {h}u, {enum_fmt}, 0u, {name}_pixels",
        "};",
        "",
        f"#endif /* {guard} */",
        "",
    ]
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    """CLI entrypoint converting an image file or built-in icon into a GuiImage C header."""
    ap = argparse.ArgumentParser(description="Compile image or built-in icon to C GuiImage header")
    ap.add_argument("--name", required=True, help="C identifier for generated GuiImage")
    ap.add_argument("--format", choices=["rgb565", "argb8888", "a8"], default="argb8888")
    ap.add_argument("--size", help="Optional target WxH size (default 28x28 for --builtin-icon)")
    src_grp = ap.add_mutually_exclusive_group(required=True)
    src_grp.add_argument("--in", dest="in_path", help="Input image path (PPM built-in; PNG/JPG via Pillow)")
    src_grp.add_argument("--builtin-icon", choices=["logo", "info", "warn", "check"])
    ap.add_argument("--out", help="Output header path (defaults to stdout)")
    args = ap.parse_args(argv)

    size = _parse_size(args.size) if args.size else None
    if args.builtin_icon:
        w, h = size if size else (28, 28)
        rgba = builtin_icon_rgba(args.builtin_icon, w, h)
    else:
        w, h, rgba = load_image_rgba(pathlib.Path(args.in_path), size)

    hdr = generate_header(args.name, args.format, w, h, rgba)
    if args.out:
        out_path = pathlib.Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(hdr, encoding="utf-8")
    else:
        sys.stdout.write(hdr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""
scripts/check_abi.py - Audit eGUI public header ABI rules and shared library exports.

Checks:
  1. All EGUI_API declarations in public headers (egui.h, async.h, ft.h) carry
     the `egui_` prefix and never expose internal `egui__*` symbols.
  2. Public headers provide `extern "C"` C++ guards.
  3. MCU core headers contain zero `<stdio.h>` includes or dynamic heap APIs.
  4. Shared libraries (.so) only export symbols matching allowed prefixes and
     never leak internal `egui__*` symbols.
"""

from __future__ import annotations

import argparse
import pathlib
import re
import subprocess
import sys

PUBLIC_API_HEADERS = (
    pathlib.Path("include/egui/egui.h"),
    pathlib.Path("include/egui/async.h"),
    pathlib.Path("include/egui/ft.h"),
)

MCU_CORE_HEADERS = (
    pathlib.Path("include/egui/egui.h"),
    pathlib.Path("include/egui/egui_types.h"),
    pathlib.Path("include/egui/egui_config.h"),
    pathlib.Path("include/egui/egui_version.h"),
    pathlib.Path("include/egui/egui_widgets.h"),
    pathlib.Path("include/egui/async.h"),
)

_API_DECL_RE = re.compile(r"\bEGUI_API\b([^;]+);")
_FN_NAME_RE = re.compile(r"([A-Za-z_][A-Za-z0-9_]*)\s*\(")
_C_COMMENT_RE = re.compile(r"/\*.*?\*/", flags=re.S)
_LINE_COMMENT_RE = re.compile(r"//[^\n]*")


def extract_api_symbols(header_text: str) -> list[str]:
    clean = _C_COMMENT_RE.sub("", header_text)
    clean = _LINE_COMMENT_RE.sub("", clean)
    syms: list[str] = []
    for m in _API_DECL_RE.finditer(clean):
        decl = m.group(1)
        fn_m = _FN_NAME_RE.search(decl)
        if fn_m:
            syms.append(fn_m.group(1))
    return syms


def audit_headers(repo_root: pathlib.Path) -> list[str]:
    errors: list[str] = []
    for rel in PUBLIC_API_HEADERS:
        p = repo_root / rel
        if not p.is_file():
            errors.append(f"missing public header: {rel}")
            continue
        txt = p.read_text(encoding="utf-8")
        if 'extern "C"' not in txt:
            errors.append(f"{rel}: missing extern \"C\" C++ guard")
        syms = extract_api_symbols(txt)
        if not syms:
            errors.append(f"{rel}: no EGUI_API declarations found")
        for sym in syms:
            if sym.startswith("egui__"):
                errors.append(f"{rel}: internal symbol '{sym}' marked EGUI_API")
            elif not sym.startswith("egui_"):
                errors.append(f"{rel}: EGUI_API symbol '{sym}' missing egui_ prefix")

    for rel in MCU_CORE_HEADERS:
        p = repo_root / rel
        if not p.is_file():
            errors.append(f"missing MCU header: {rel}")
            continue
        txt = p.read_text(encoding="utf-8")
        clean = _C_COMMENT_RE.sub("", txt)
        if re.search(r"#\s*include\s*<stdio\.h>", clean):
            errors.append(f"{rel}: forbidden #include <stdio.h> in MCU header")
        if re.search(r"\b(malloc|calloc|realloc|free)\s*\(", clean):
            errors.append(f"{rel}: forbidden heap allocator call in MCU header")

    # Enforce zero-malloc / zero-stdio invariant across src/ (excl. egui_font_ft.c).
    src_dir = repo_root / "src"
    if src_dir.is_dir():
        ft_rel = pathlib.Path("src/font/egui_font_ft.c")
        stdio_desktop_allow = {pathlib.Path("src/core/egui_draw.c")}
        for p in sorted(src_dir.rglob("*")):
            if p.suffix not in (".c", ".h") or not p.is_file():
                continue
            rel = p.relative_to(repo_root)
            if rel == ft_rel:
                continue
            txt = p.read_text(encoding="utf-8")
            clean = _C_COMMENT_RE.sub("", txt)
            clean = _LINE_COMMENT_RE.sub("", clean)
            if rel not in stdio_desktop_allow and re.search(r"#\s*include\s*<stdio\.h>", clean):
                errors.append(f"{rel}: forbidden #include <stdio.h> in runtime src/")
            if re.search(r"\b(malloc|calloc|realloc|free)\s*\(", clean):
                errors.append(f"{rel}: forbidden heap allocator call in runtime src/")
    return errors


def parse_nm_symbols(nm_stdout: str) -> list[str]:
    syms: list[str] = []
    for line in nm_stdout.splitlines():
        parts = line.strip().split()
        if len(parts) < 2:
            continue
        if len(parts) >= 3:
            sym_type, name = parts[1], parts[2]
        else:
            sym_type, name = parts[0], parts[1]
        if sym_type not in ("T", "W", "D", "R", "B", "V", "C", "G", "S"):
            continue
        # Strip optional ELF version suffix (e.g. foo@@VER)
        name = name.split("@", 1)[0]
        if name.startswith("_"):
            continue
        syms.append(name)
    return syms


def audit_nm_symbols(
    symbols: list[str],
    allowed_prefixes: tuple[str, ...] = ("egui_",),
    forbidden_prefixes: tuple[str, ...] = ("egui__",),
) -> list[str]:
    errors: list[str] = []
    for sym in symbols:
        if any(sym.startswith(fp) for fp in forbidden_prefixes):
            errors.append(f"forbidden internal symbol exported: {sym}")
        elif not any(sym.startswith(ap) for ap in allowed_prefixes):
            errors.append(f"unexpected unprefixed exported symbol: {sym}")
    return errors


def audit_shared_lib(
    so_path: pathlib.Path,
    allowed_prefixes: tuple[str, ...] = ("egui_",),
    forbidden_prefixes: tuple[str, ...] = ("egui__",),
) -> list[str]:
    proc = subprocess.run(
        ["nm", "-D", "--defined-only", str(so_path)],
        check=True,
        text=True,
        capture_output=True,
    )
    syms = parse_nm_symbols(proc.stdout)
    if not syms:
        return [f"{so_path.name}: no exported symbols found (visibility/build error)"]
    errs = audit_nm_symbols(
        syms, allowed_prefixes=allowed_prefixes, forbidden_prefixes=forbidden_prefixes
    )
    return [f"{so_path.name}: {e}" for e in errs]


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Audit eGUI v1.0.0 ABI rules and .so exports")
    ap.add_argument(
        "--repo",
        default=str(pathlib.Path(__file__).resolve().parent.parent),
        help="Repository root path",
    )
    ap.add_argument("--check-headers", action="store_true", help="Audit public headers")
    ap.add_argument(
        "--check-so",
        action="append",
        default=[],
        help="Path to a shared library (.so) to audit via nm -D",
    )
    ap.add_argument(
        "--prefix",
        action="append",
        default=[],
        help="Allowed exported symbol prefix (default: egui_)",
    )
    args = ap.parse_args(argv)

    repo_root = pathlib.Path(args.repo).resolve()
    allowed = tuple(args.prefix) if args.prefix else ("egui_",)
    all_errors: list[str] = []

    if args.check_headers or not args.check_so:
        all_errors.extend(audit_headers(repo_root))

    for so in args.check_so:
        so_path = pathlib.Path(so)
        if not so_path.is_file():
            all_errors.append(f"shared library not found: {so}")
        else:
            all_errors.extend(audit_shared_lib(so_path, allowed_prefixes=allowed))

    if all_errors:
        for e in all_errors:
            print(f"ABI AUDIT FAIL: {e}", file=sys.stderr)
        return 1
    print(
        f"ABI audit passed (headers={'yes' if args.check_headers or not args.check_so else 'skip'}, "
        f"shared_libs={len(args.check_so)})."
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())

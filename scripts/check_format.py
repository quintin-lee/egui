#!/usr/bin/env python3
"""Local and CI clang-format / clang-tidy runner for eGUI.

Usage:
    python3 scripts/check_format.py                        # dry-run clang-format on src/ include/
    python3 scripts/check_format.py --fix                  # apply clang-format -i in-place
    python3 scripts/check_format.py --all                  # include port/, tests/, examples/, etc.
    python3 scripts/check_format.py --tidy --project build # run clang-tidy using compile_commands.json
"""

from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import os
import shutil
import subprocess
import sys

EXCLUDED_EXACT = {".git", "dist", "target", "generated", "third_party"}
FORMAT_EXTENSIONS = (".c", ".cpp", ".h", ".hpp")


def _is_excluded(path: str) -> bool:
    """Return True when any path component belongs to build/generated directories."""
    parts = path.replace("\\", "/").split("/")
    for part in parts:
        if not part or part == ".":
            continue
        if part in EXCLUDED_EXACT:
            return True
        if part.startswith("build") or part.startswith("cmake-build"):
            return True
    return False


def find_format_files(roots: list[str]) -> list[str]:
    """Collect sorted .c/.cpp/.h/.hpp files under the requested root directories."""
    found: set[str] = set()
    for root in roots:
        if os.path.isfile(root):
            if root.endswith(FORMAT_EXTENSIONS):
                found.add(os.path.normpath(root))
            continue
        if not os.path.isdir(root):
            continue
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = sorted(
                d for d in dirnames
                if not _is_excluded(os.path.relpath(os.path.join(dirpath, d), root))
            )
            for name in filenames:
                if name.endswith(FORMAT_EXTENSIONS):
                    full = os.path.normpath(os.path.join(dirpath, name))
                    rel = os.path.relpath(full, root)
                    if not _is_excluded(rel):
                        found.add(full)
    return sorted(found)


def _is_under_roots(file_path: str, roots: list[str]) -> bool:
    """Return True if resolved file_path falls inside any resolved root directory."""
    real_file = os.path.realpath(file_path)
    for root in roots:
        real_root = os.path.realpath(root)
        try:
            if os.path.commonpath([real_file, real_root]) == real_root:
                return True
        except ValueError:
            continue
    return False


def load_tidy_targets(project_dir: str, roots: list[str]) -> list[str]:
    """Extract unique compiled .c translation units matching roots from compile_commands.json."""
    db_path = os.path.join(project_dir, "compile_commands.json")
    with open(db_path, "r", encoding="utf-8") as fh:
        entries = json.load(fh)

    targets: set[str] = set()
    for entry in entries:
        src = entry.get("file", "")
        if not src.endswith(".c") or not _is_under_roots(src, roots):
            continue
        real_src = os.path.realpath(src)
        rel_src = src
        for root in roots:
            real_root = os.path.realpath(root)
            try:
                if os.path.commonpath([real_src, real_root]) == real_root:
                    rel_src = os.path.relpath(real_src, real_root)
                    break
            except ValueError:
                continue
        if _is_excluded(rel_src):
            continue
        targets.add(os.path.normpath(src))
    return sorted(targets)


def run_clang_format(files: list[str], fix: bool = False) -> int:
    """Run clang-format dry-run or in-place formatting. Returns process exit code."""
    if not shutil.which("clang-format"):
        print("clang-format not found on PATH.", file=sys.stderr)
        return 1
    if not files:
        print("No C/C++ source files found.", file=sys.stderr)
        return 1

    cmd = ["clang-format", "-i" if fix else "--dry-run"]
    if not fix:
        cmd.append("-Werror")
    cmd.extend(files)

    mode = "fix" if fix else "dry-run"
    print(f"Running clang-format ({mode}) on {len(files)} files...")
    result = subprocess.run(cmd)
    if result.returncode != 0 and not fix:
        print("\nFormatting issues found. Run with --fix to auto-correct.", file=sys.stderr)
    return result.returncode


def _run_tidy_one(file_path: str, project_dir: str) -> tuple[str, int, str]:
    """Run clang-tidy on a single translation unit and capture combined diagnostics."""
    cmd = ["clang-tidy", "-p", project_dir, "--quiet", file_path]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    output = proc.stdout.strip()
    if proc.returncode != 0 and proc.stderr.strip():
        err = proc.stderr.strip()
        output = f"{output}\n{err}".strip() if output else err
    return file_path, proc.returncode, output


def run_clang_tidy(roots: list[str], project_dir: str = "build", jobs: int = 0) -> int:
    """Run clang-tidy in parallel on compiled .c sources from compile_commands.json."""
    if not shutil.which("clang-tidy"):
        print("clang-tidy not found on PATH.", file=sys.stderr)
        return 1

    db_path = os.path.join(project_dir, "compile_commands.json")
    if not os.path.exists(db_path):
        print(f"compile_commands.json not found at {db_path}", file=sys.stderr)
        print("Run first: cmake -S . -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON", file=sys.stderr)
        return 1

    files = load_tidy_targets(project_dir, roots)
    if not files:
        print("No compiled C translation units matched in compile_commands.json.", file=sys.stderr)
        return 1

    workers = jobs if jobs > 0 else (os.cpu_count() or 4)
    print(f"Running clang-tidy on {len(files)} translation units ({workers} workers)...")

    rc = 0
    results: list[tuple[str, int, str]] = []
    with ThreadPoolExecutor(max_workers=workers) as pool:
        futs = [pool.submit(_run_tidy_one, path, project_dir) for path in files]
        for fut in as_completed(futs):
            results.append(fut.result())

    results.sort(key=lambda item: item[0])
    for path, code, output in results:
        if output:
            print(output)
        if code != 0:
            print(f"clang-tidy failed for {path} (exit {code})", file=sys.stderr)
            rc = code if rc == 0 else rc
    return rc


def main() -> int:
    """CLI entrypoint parsing options and dispatching clang-format or clang-tidy."""
    parser = argparse.ArgumentParser(description="eGUI clang-format / clang-tidy runner")
    parser.add_argument("--fix", action="store_true",
                        help="clang-format: apply fixes in place")
    parser.add_argument("--tidy", action="store_true",
                        help="run clang-tidy on compiled .c units instead of clang-format")
    parser.add_argument("--project", default="build",
                        help="CMake build directory containing compile_commands.json")
    parser.add_argument("--src", nargs="+", default=["src", "include"],
                        help="source directories to scan (default: src include)")
    parser.add_argument("--all", action="store_true",
                        help="scan the entire repository root instead of src/ and include/")
    parser.add_argument("-j", "--jobs", type=int, default=0,
                        help="parallel worker count for clang-tidy (0 = auto)")
    args = parser.parse_args()

    roots = ["."] if args.all else args.src

    if args.tidy:
        return run_clang_tidy(roots, args.project, jobs=args.jobs)
    files = find_format_files(roots)
    return run_clang_format(files, fix=args.fix)


if __name__ == "__main__":
    sys.exit(main())

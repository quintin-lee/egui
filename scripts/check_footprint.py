#!/usr/bin/env python3
"""check_footprint.py - summarize and gate static archive (.a) section sizes.

Parses Berkeley `size -B` output across all object members in one or more
static archives and enforces optional --max-text / --max-data / --max-bss /
--max-total budgets.
"""

from __future__ import annotations

import argparse
import dataclasses
import re
import subprocess
import sys
from typing import Iterable

_ROW_RE = re.compile(r"^\s*(\d+)\s+(\d+)\s+(\d+)\s+\d+\s+[0-9a-fA-F]+\s+(.+?)\s*$")


@dataclasses.dataclass(frozen=True)
class ArchiveSize:
    path: str
    text: int
    data: int
    bss: int
    members: int

    @property
    def total(self) -> int:
        return self.text + self.data + self.bss


def parse_size_output(archive_path: str, stdout: str) -> ArchiveSize:
    text = 0
    data = 0
    bss = 0
    members = 0
    for line in stdout.splitlines():
        m = _ROW_RE.match(line)
        if not m:
            continue
        text += int(m.group(1))
        data += int(m.group(2))
        bss += int(m.group(3))
        members += 1
    if members == 0:
        raise ValueError(f"no size entries parsed for {archive_path}")
    return ArchiveSize(path=archive_path, text=text, data=data, bss=bss, members=members)


def measure_archive(size_tool: str, archive_path: str) -> ArchiveSize:
    proc = subprocess.run(
        [size_tool, "-B", archive_path],
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    return parse_size_output(archive_path, proc.stdout)


def check_budgets(
    results: Iterable[ArchiveSize],
    max_text: int | None = None,
    max_data: int | None = None,
    max_bss: int | None = None,
    max_total: int | None = None,
) -> list[str]:
    violations: list[str] = []
    for r in results:
        checks = (
            ("text", r.text, max_text),
            ("data", r.data, max_data),
            ("bss", r.bss, max_bss),
            ("total", r.total, max_total),
        )
        for label, actual, limit in checks:
            if limit is not None and actual > limit:
                violations.append(
                    f"{r.path}: {label}={actual} bytes exceeds budget {limit} bytes"
                )
    return violations


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Check static archive section footprint")
    ap.add_argument("--size-tool", default="size", help="GNU/binutils size executable")
    ap.add_argument("--max-text", type=int, default=None, help="max .text bytes per archive")
    ap.add_argument("--max-data", type=int, default=None, help="max .data bytes per archive")
    ap.add_argument("--max-bss", type=int, default=None, help="max .bss bytes per archive")
    ap.add_argument("--max-total", type=int, default=None, help="max text+data+bss bytes")
    ap.add_argument("archives", nargs="+", help="paths to .a static libraries")
    args = ap.parse_args(argv)

    results: list[ArchiveSize] = []
    for path in args.archives:
        try:
            results.append(measure_archive(args.size_tool, path))
        except (OSError, subprocess.CalledProcessError, ValueError) as exc:
            print(f"check_footprint: {exc}", file=sys.stderr)
            return 2

    print(f"{'Archive':40s} {'text':>9s} {'data':>7s} {'bss':>7s} {'total':>9s} {'objs':>5s}")
    print("-" * 82)
    for r in results:
        print(
            f"{r.path:40s} {r.text:9d} {r.data:7d} {r.bss:7d} {r.total:9d} {r.members:5d}"
        )

    violations = check_budgets(
        results,
        max_text=args.max_text,
        max_data=args.max_data,
        max_bss=args.max_bss,
        max_total=args.max_total,
    )
    if violations:
        for v in violations:
            print(f"FAIL: {v}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

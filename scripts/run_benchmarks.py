#!/usr/bin/env python3
"""
scripts/run_benchmarks.py - Run MCU & Desktop eGUI benchmarks and summarize results.
"""

from __future__ import annotations

import argparse
import json
import pathlib
import subprocess
import sys

EXPECTED_BENCHMARKS = (
    "style_resolve",
    "flex_layout",
    "render_full",
    "render_dirty_partial",
    "transition_tick",
)


def run_target(bin_path: str, iters: int | None, smoke: bool) -> dict:
    cmd = [bin_path, "--json"]
    if smoke:
        cmd.append("--smoke")
    elif iters is not None:
        cmd.extend(["--iters", str(iters)])
    proc = subprocess.run(cmd, check=True, text=True, capture_output=True)
    data = json.loads(proc.stdout)
    names = [b["name"] for b in data["benchmarks"]]
    for expected in EXPECTED_BENCHMARKS:
        if expected not in names:
            raise RuntimeError(f"{bin_path}: missing benchmark '{expected}'")
    for b in data["benchmarks"]:
        if b["iters"] <= 0 or b["us_per_op"] <= 0.0:
            raise RuntimeError(f"{bin_path}: invalid timing for '{b['name']}'")
    return data


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Run cross-platform eGUI benchmarks")
    ap.add_argument("--mcu", default=None, help="Path to egui_bench_mcu binary")
    ap.add_argument("--desktop", default=None, help="Path to egui_bench_desktop binary")
    ap.add_argument("--iters", type=int, default=None, help="Iteration count")
    ap.add_argument("--smoke", action="store_true", help="Fast smoke run (20 iters)")
    ap.add_argument("--out-json", default=None, help="Optional combined JSON output file")
    args = ap.parse_args(argv)

    if not args.mcu and not args.desktop:
        ap.error("provide at least one of --mcu or --desktop")

    reports: list[dict] = []
    if args.mcu:
        reports.append(run_target(args.mcu, args.iters, args.smoke))
    if args.desktop:
        reports.append(run_target(args.desktop, args.iters, args.smoke))

    for rep in reports:
        print(
            f"[{rep['profile']}] {rep['screen_w']}x{rep['screen_h']} "
            f"nodes={rep['node_count']} GuiCtx={rep['sizeof_gui_ctx']}B "
            f"GuiNode={rep['sizeof_gui_node']}B CssComputed={rep['sizeof_css_computed']}B"
        )
        print("| Benchmark | iters | us/op | ops/s |")
        print("| --- | ---: | ---: | ---: |")
        for b in rep["benchmarks"]:
            print(
                f"| {b['name']} | {b['iters']} | {b['us_per_op']:.2f} | {b['ops_per_sec']:.1f} |"
            )
        print()

    if args.out_json:
        out_p = pathlib.Path(args.out_json)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        out_p.write_text(json.dumps(reports, indent=2) + "\n", encoding="utf-8")

    return 0


if __name__ == "__main__":
    sys.exit(main())

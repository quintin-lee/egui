#!/usr/bin/env python3
"""Headless visual regression checks for eGUI simulator and desktop apps."""

from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


def read_ppm(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    nl1 = data.find(b"\n")
    nl2 = data.find(b"\n", nl1 + 1)
    nl3 = data.find(b"\n", nl2 + 1)
    if nl1 < 0 or nl2 < 0 or nl3 < 0:
        raise AssertionError(f"Malformed PPM header in {path}")
    magic = data[:nl1].strip()
    if magic != b"P6":
        raise AssertionError(f"Expected P6 PPM in {path}, got {magic!r}")
    dims = data[nl1 + 1 : nl2].decode("ascii").split()
    maxv = data[nl2 + 1 : nl3].strip()
    if len(dims) != 2 or maxv != b"255":
        raise AssertionError(f"Bad PPM metadata in {path}: dims={dims} max={maxv!r}")
    w, h = int(dims[0]), int(dims[1])
    payload = data[nl3 + 1 :]
    expected = w * h * 3
    if len(payload) != expected:
        raise AssertionError(f"{path}: expected {expected} RGB bytes, got {len(payload)}")
    return w, h, payload


def verify_non_blank(payload: bytes, label: str) -> None:
    # Sample uniformly across the buffer to ensure rendered content is not a single solid color.
    step = max(3, (len(payload) // 3 // 2048) * 3)
    samples = {payload[i : i + 3] for i in range(0, len(payload) - 2, step)}
    if len(samples) < 4:
        raise AssertionError(f"{label}: image appears blank/flat (distinct samples={len(samples)})")


def verify_images_differ(rgb_a: bytes, rgb_b: bytes, label: str, min_diff_ratio: float = 0.05) -> None:
    if len(rgb_a) != len(rgb_b) or len(rgb_a) == 0:
        raise AssertionError(f"{label}: image buffer size mismatch ({len(rgb_a)} vs {len(rgb_b)})")
    total_px = len(rgb_a) // 3
    diff_px = sum(1 for i in range(0, len(rgb_a), 3) if rgb_a[i : i + 3] != rgb_b[i : i + 3])
    ratio = diff_px / total_px
    if ratio < min_diff_ratio:
        raise AssertionError(
            f"{label}: expected >= {min_diff_ratio:.1%} pixel diff, got {ratio:.2%} ({diff_px}/{total_px})"
        )


def run_determinism_check(cmd_builder, out_dir: Path, name: str, exp_w: int, exp_h: int) -> bytes:
    p1 = out_dir / f"{name}_run1.ppm"
    p2 = out_dir / f"{name}_run2.ppm"
    subprocess.check_call(cmd_builder(p1))
    subprocess.check_call(cmd_builder(p2))
    w1, h1, rgb1 = read_ppm(p1)
    w2, h2, rgb2 = read_ppm(p2)
    if (w1, h1) != (exp_w, exp_h) or (w2, h2) != (exp_w, exp_h):
        raise AssertionError(f"{name}: expected {exp_w}x{exp_h}, got {w1}x{h1} / {w2}x{h2}")
    verify_non_blank(rgb1, name)
    if hashlib.sha256(rgb1).digest() != hashlib.sha256(rgb2).digest():
        diff_pixels = 0
        first_diff: tuple[int, int] | None = None
        for idx in range(0, len(rgb1), 3):
            if rgb1[idx : idx + 3] != rgb2[idx : idx + 3]:
                diff_pixels += 1
                if first_diff is None:
                    px = idx // 3
                    first_diff = (px % exp_w, px // exp_w)
        raise AssertionError(
            f"{name}: non-deterministic render between consecutive headless runs "
            f"(diff_pixels={diff_pixels}, first_diff={first_diff})"
        )
    return rgb1


def run_suite(
    sim_bin: str | None,
    pc_demo_bin: str | None,
    agent_bin: str | None,
    phone_bin: str | None = None,
) -> int:
    ran = 0
    with tempfile.TemporaryDirectory(prefix="egui_vis_") as tmp:
        out = Path(tmp)
        if sim_bin and Path(sim_bin).is_file():
            run_determinism_check(
                lambda p: [
                    sim_bin, "--headless", "--key", "tab", "--key", "enter", "--key", "d",
                    "--dump", str(p),
                ],
                out, "egui_sim", 320, 240,
            )
            ran += 1
        if phone_bin and Path(phone_bin).is_file():
            run_determinism_check(
                lambda p: [
                    phone_bin, "--headless", "--app", "weather", "--tick", "400",
                    "--dump", str(p),
                ],
                out, "egui_phone", 320, 240,
            )
            ran += 1
        if pc_demo_bin and Path(pc_demo_bin).is_file():
            dark_rgb = run_determinism_check(
                lambda p: [
                    pc_demo_bin, "--headless", "--size", "800x520", "--tab", "7",
                    "--ai-prompt", "Visual check", "--wait-ai", "--tick", "400",
                    "--theme", "dark", "--dump", str(p),
                ],
                out, "egui_pc_demo_dark", 800, 520,
            )
            light_rgb = run_determinism_check(
                lambda p: [
                    pc_demo_bin, "--headless", "--size", "800x520", "--tab", "7",
                    "--ai-prompt", "Visual check", "--wait-ai", "--tick", "400",
                    "--theme", "light", "--dump", str(p),
                ],
                out, "egui_pc_demo_light", 800, 520,
            )
            verify_images_differ(light_rgb, dark_rgb, "egui_pc_demo light-vs-dark")
            run_determinism_check(
                lambda p: [
                    pc_demo_bin, "--headless", "--size", "800x520", "--resize", "640x480",
                    "--dump", str(p),
                ],
                out, "egui_pc_demo_resize", 640, 480,
            )
            ran += 1
        if agent_bin and Path(agent_bin).is_file():
            ws_dir = out / "agent_ws"
            ws_dir.mkdir(exist_ok=True)
            dark_rgb = run_determinism_check(
                lambda p: [
                    agent_bin, "--headless", "--size", "1040x720", "--cwd", str(ws_dir),
                    "--ai-prompt", "/diff", "--wait-ai", "--theme", "dark", "--dump", str(p),
                ],
                out, "egui_agent_dark", 1040, 720,
            )
            light_rgb = run_determinism_check(
                lambda p: [
                    agent_bin, "--headless", "--size", "1040x720", "--cwd", str(ws_dir),
                    "--ai-prompt", "/diff", "--wait-ai", "--theme", "light", "--dump", str(p),
                ],
                out, "egui_agent_light", 1040, 720,
            )
            verify_images_differ(light_rgb, dark_rgb, "egui_agent light-vs-dark")
            ran += 1
    if ran == 0:
        raise RuntimeError("No eGUI binaries found for visual regression verification")
    return ran


class VisualRegressionTests(unittest.TestCase):
    def test_deterministic_headless_renders(self) -> None:
        repo_root = Path(__file__).resolve().parents[2]
        build_dir = Path(os.environ.get("EGUI_BUILD_DIR", repo_root / "build"))
        sim = build_dir / "egui_sim"
        phone = build_dir / "egui_phone"
        pc_demo = build_dir / "egui_pc_demo"
        agent = build_dir / "egui_agent"
        if not (sim.is_file() or phone.is_file() or pc_demo.is_file() or agent.is_file()):
            self.skipTest(f"No built binaries in {build_dir}")
        run_suite(
            str(sim) if sim.is_file() else None,
            str(pc_demo) if pc_demo.is_file() else None,
            str(agent) if agent.is_file() else None,
            str(phone) if phone.is_file() else None,
        )


def main() -> int:
    ap = argparse.ArgumentParser(description="Verify deterministic non-blank headless PPM outputs.")
    ap.add_argument("--sim", help="Path to egui_sim binary")
    ap.add_argument("--phone", help="Path to egui_phone binary")
    ap.add_argument("--pc-demo", help="Path to egui_pc_demo binary")
    ap.add_argument("--agent", help="Path to egui_agent binary")
    args = ap.parse_args()
    n = run_suite(args.sim, args.pc_demo, args.agent, args.phone)
    print(f"visual regression passed ({n} target(s))")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Verify a synthetic between-draw clear through the frame-sequence CLI.

Builds a two-draw fixture from the live 2593-2602 capture:

  draw 0: the visible 2598 draw (captured output 0x31112d700f9cd55d)
  draw 1: the no-op 2594 draw, with a red clear event at at_draw=1
          and a red expected rtv_after

If the sequence applies the clear, draw 1 replays from red and the final image
is red (FNV-1a 64 0x8f9a2f6be8f79525). Without the clear, the final image is
the first draw's output and the red reference mismatches.

The fixture is synthetic (built from existing live captures), not a new live
capture. Requires a working Vulkan adapter, the external dxbc_compiler backend,
and a runnable vultra_bench.exe.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

RED_CHECKSUM = 0x8F9A2F6BE8F79525
FIRST_AFTER_CHECKSUM = 0x31112D700F9CD55D


def build_fixture(capture_root: Path, fixture: Path, with_clear: bool) -> None:
    if fixture.exists():
        shutil.rmtree(fixture)
    fixture.mkdir(parents=True)
    shutil.copytree(capture_root / "draw_2598", fixture / "draw_0")
    shutil.copytree(capture_root / "draw_2594", fixture / "draw_1")

    manifest0 = fixture / "draw_0" / "manifest.txt"
    manifest1 = fixture / "draw_1" / "manifest.txt"
    manifest0.write_text(
        manifest0.read_text(encoding="utf-8").replace(
            "draw_index=2598", "draw_index=0"
        ),
        encoding="utf-8",
    )
    manifest1.write_text(
        manifest1.read_text(encoding="utf-8").replace(
            "draw_index=2594", "draw_index=1"
        ),
        encoding="utf-8",
    )

    # The validator requires draw_1.before == draw_0.after.
    shutil.copyfile(
        fixture / "draw_0" / "rtv_after.bin",
        fixture / "draw_1" / "rtv_before.bin",
    )
    # The expected after-clear image is opaque red.
    (fixture / "draw_1" / "rtv_after.bin").write_bytes(
        bytes([255, 0, 0, 255]) * (1600 * 900)
    )
    (fixture / "frame.txt").write_text(
        "range=0-1\n"
        "draw=0 dir=draw_0\n"
        "draw=1 dir=draw_1\n",
        encoding="utf-8",
    )
    (fixture / "frame_events.txt").write_text(
        "at_draw=1 event=clear rtv_id=2 "
        "color=1.000000,0.000000,0.000000,1.000000\n"
        if with_clear
        else "",
        encoding="utf-8",
    )


def run_sequence(bench: Path, fixture: Path, shader_dir: Path, report: Path,
                 backend: Path | None) -> dict:
    env = os.environ.copy()
    if backend is not None:
        env["VULTRA_DXBC_SPIRV_BACKEND"] = str(backend)
    command = [
        str(bench),
        "--translation-frame-sequence",
        "--draw-capture-dir",
        str(fixture),
        "--draw-replay-external-backend",
        "--draw-replay-shader-dir",
        str(shader_dir),
        "--validation",
        "--json",
        str(report),
    ]
    process = None
    try:
        process = subprocess.run(command, env=env, text=True,
                                 capture_output=True, timeout=300)
    except OSError as error:
        raise RuntimeError(
            f"could not launch {bench}: {error}. Smart App Control may be "
            "blocking the freshly linked binary."
        ) from error
    if not report.exists():
        raise RuntimeError(
            f"report missing (exit {process.returncode})\n"
            f"stdout:\n{process.stdout}\nstderr:\n{process.stderr}"
        )
    return json.loads(report.read_text(encoding="utf-8"))


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--capture-root", type=Path,
                        default=Path(os.environ.get("TEMP", ".")) /
                        "vultra-20mtd-2593b")
    parser.add_argument("--bench", type=Path,
                        default=Path("build/bin/vultra_bench.exe"))
    parser.add_argument("--backend", type=Path,
                        default=Path(os.environ.get("TEMP", ".")) /
                        "dxbc-spirv-src/build/tools/dxbc_compiler.exe")
    parser.add_argument("--work-dir", type=Path,
                        default=Path(os.environ.get("TEMP", ".")) /
                        "vultra-synthetic-clear-check")
    parser.add_argument("--build-only", action="store_true",
                        help="build and inspect the fixtures without running Vulkan")
    args = parser.parse_args()

    capture_root = args.capture_root.resolve()
    bench = args.bench.resolve()
    shader_dir = capture_root / "shaders"
    backend = args.backend.resolve() if args.backend.exists() else None
    if not (capture_root / "draw_2598").is_dir() or \
       not (capture_root / "draw_2594").is_dir():
        print(f"capture root is missing draw_2598/draw_2594: {capture_root}",
              file=sys.stderr)
        return 2
    if not bench.exists():
        print(f"bench binary is missing: {bench}", file=sys.stderr)
        return 2
    if not shader_dir.is_dir():
        print(f"shader inventory is missing: {shader_dir}", file=sys.stderr)
        return 2

    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    positive = work / "with-clear"
    negative = work / "without-clear"
    build_fixture(capture_root, positive, with_clear=True)
    build_fixture(capture_root, negative, with_clear=False)

    if args.build_only:
        red = (positive / "draw_1" / "rtv_after.bin").read_bytes()
        fnv = 0xCBF29CE484222325
        for byte in red:
            fnv ^= byte
            fnv = (fnv * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
        checks = [
            ("positive clear events",
             (positive / "frame_events.txt").read_text(encoding="utf-8").count(
                 "event=clear"), 1),
            ("negative clear events",
             (negative / "frame_events.txt").read_text(encoding="utf-8").count(
                 "event=clear"), 0),
            ("red rtv_after bytes", len(red), 5760000),
            ("red rtv_after checksum", fnv, RED_CHECKSUM),
            ("draw_1 before matches draw_0 after",
             (positive / "draw_1" / "rtv_before.bin").read_bytes() ==
             (positive / "draw_0" / "rtv_after.bin").read_bytes(), True),
            ("draw_0 draw_index",
             "draw_index=0" in (positive / "draw_0" / "manifest.txt").read_text(
                 encoding="utf-8"), True),
            ("draw_1 draw_index",
             "draw_index=1" in (positive / "draw_1" / "manifest.txt").read_text(
                 encoding="utf-8"), True),
        ]
        failed = False
        for name, actual, expected in checks:
            status = "PASS" if actual == expected else "FAIL"
            if actual != expected:
                failed = True
            print(f"[{status}] {name}: {actual!r} (expected {expected!r})")
        print(f"fixtures: {positive}, {negative}")
        return 1 if failed else 0

    positive_report = run_sequence(
        bench, positive, shader_dir, work / "with-clear.json", backend
    )
    negative_report = run_sequence(
        bench, negative, shader_dir, work / "without-clear.json", backend
    )

    checks = [
        ("positive outcome", positive_report.get("outcome"),
         "frame-sequence-replayed"),
        ("positive success", positive_report.get("success"), True),
        ("positive applied_clears", positive_report.get("applied_clears"), 1),
        ("positive skipped_clears", positive_report.get("skipped_clears"), 0),
        ("positive matched_draws", positive_report.get("matched_draws"), 2),
        ("positive final_match", positive_report.get("final_match"), True),
        ("positive final_checksum",
         positive_report.get("final_rendered_checksum"),
         f"0x{RED_CHECKSUM:016x}"),
        ("positive validation_error_count",
         positive_report.get("validation_error_count"), 0),
        ("negative final_match", negative_report.get("final_match"), False),
        ("negative applied_clears", negative_report.get("applied_clears"), 0),
        ("negative final_checksum",
         negative_report.get("final_rendered_checksum"),
         f"0x{FIRST_AFTER_CHECKSUM:016x}"),
    ]
    failed = False
    for name, actual, expected in checks:
        status = "PASS" if actual == expected else "FAIL"
        if actual != expected:
            failed = True
        print(f"[{status}] {name}: {actual!r} (expected {expected!r})")
    print(f"reports: {work / 'with-clear.json'}, "
          f"{work / 'without-clear.json'}")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())

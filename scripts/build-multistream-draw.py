#!/usr/bin/env python3
"""Build a synthetic multi-stream / R32-index variant of a live draw.

Takes a captured draw directory, splits the interleaved vertex buffer into
two bindings (POSITION/COLOR in slot 0, TEXCOORD0/1 in a packed slot 1) and
converts the R16 index buffer to R32. Replaying it must reproduce the same
captured RTV checksum, proving the generic path handles multiple vertex input
streams and 32-bit indices.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path


def parse_tokens(text: str) -> dict[str, str]:
    tokens: dict[str, str] = {}
    for part in text.split():
        if "=" in part:
            key, value = part.split("=", 1)
            tokens[key] = value
    return tokens


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--capture", type=Path, required=True)
    parser.add_argument("--output", type=Path,
                        default=Path(os.environ.get("TEMP", ".")) /
                        "vultra-multistream")
    parser.add_argument("--bench", type=Path,
                        default=Path("build/bin/vultra_bench.exe"))
    parser.add_argument("--shader-dir", type=Path, required=True)
    parser.add_argument("--backend", type=Path,
                        default=Path(os.environ.get("TEMP", ".")) /
                        "dxbc-spirv-src/build/tools/dxbc_compiler.exe")
    args = parser.parse_args()

    source = args.capture.resolve()
    target = args.output.resolve()
    if target.exists():
        shutil.rmtree(target)
    shutil.copytree(source, target)

    manifest_path = target / "manifest.txt"
    manifest = manifest_path.read_text(encoding="utf-8")
    fields = parse_tokens(manifest)
    stride = int(fields["stride"])
    vb = (target / "vb.bin").read_bytes()
    vertex_count = len(vb) // stride

    # Slot 1: TEXCOORD0 (offset 44) and TEXCOORD1 (offset 52), 8 bytes each.
    packed = bytearray()
    for vertex in range(vertex_count):
        base = vertex * stride
        packed += vb[base + 44:base + 52]
    (target / "vb1.bin").write_bytes(bytes(packed))
    (target / "vb_slots.txt").write_text(
        f"slot=0 stride={stride} offset=0 bytes={len(vb)} file=vb0.bin\n"
        f"slot=1 stride=8 offset=0 bytes={len(packed)} file=vb1.bin\n",
        encoding="utf-8",
    )
    (target / "input_layout.txt").write_text(
        "semantic=POSITION semantic_index=0 format=6 slot=0 offset=0 "
        "classification=0 step=0\n"
        "semantic=COLOR semantic_index=0 format=28 slot=0 offset=40 "
        "classification=0 step=0\n"
        "semantic=TEXCOORD semantic_index=0 format=16 slot=1 offset=0 "
        "classification=0 step=0\n"
        "semantic=TEXCOORD semantic_index=1 format=16 slot=1 offset=4 "
        "classification=0 step=0\n",
        encoding="utf-8",
    )

    ib16 = (target / "ib.bin").read_bytes()
    ib32 = bytearray()
    for offset in range(0, len(ib16) - 1, 2):
        value = ib16[offset] | (ib16[offset + 1] << 8)
        ib32 += value.to_bytes(4, "little")
    (target / "ib.bin").write_bytes(bytes(ib32))
    manifest = manifest.replace("ib_format=57", "ib_format=42")
    manifest = manifest.replace(
        f"ib_bytes={fields['ib_bytes']}", f"ib_bytes={len(ib32)}"
    )
    manifest_path.write_text(manifest, encoding="utf-8")

    reference = None
    rtv_after = target / "rtv_after.bin"
    if rtv_after.exists():
        fnv = 0xCBF29CE484222325
        for byte in rtv_after.read_bytes():
            fnv ^= byte
            fnv = (fnv * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
        reference = fnv

    env = os.environ.copy()
    if args.backend.exists():
        env["VULTRA_DXBC_SPIRV_BACKEND"] = str(args.backend)
    report = target / "replay.json"
    process = subprocess.run(
        [str(args.bench), "--translation-draw-replay", "--draw-capture-dir",
         str(target), "--draw-replay-external-backend",
         "--draw-replay-shader-dir", str(args.shader_dir),
         "--validation", "--json", str(report)],
        env=env, text=True, capture_output=True, timeout=300,
    )
    if not report.exists():
        print(process.stdout, process.stderr, file=sys.stderr)
        return 2
    result = json.loads(report.read_text(encoding="utf-8"))
    print(f"outcome={result['outcome']} success={result['success']} "
          f"pixels_match={result['pixels_match']} "
          f"max_delta={result['max_delta']} "
          f"mismatched={result['mismatched_pixels']} "
          f"validation_errors={result['validation_error_count']}")
    print(f"rendered={result['rendered_checksum']} "
          f"reference={result['reference_checksum']}")
    ok = (result["success"] and result["pixels_match"] and
          result["validation_error_count"] == 0 and
          reference is not None and
          result["reference_checksum"] == f"0x{reference:016x}")
    print(f"vertex_slots=2 index_format=42 expected_reference="
          f"0x{reference:016x}" if reference is not None else
          "vertex_slots=2 index_format=42")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())

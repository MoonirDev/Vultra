# Real-game stencil capture and replay (T-118/T-120)

Status: experimental. The seeded stencil-state replay is accepted, but no
game-authored stencil-changing draw has been captured yet.

## Existing coverage

The immediate-context proxy captures the bound DSV's depth and stencil planes
before and after a full draw. T-118 captured a Lethal Company stencil-only
fullscreen `Draw` (draw 926): 3 vertices, no VB/IB, 1920x1200
`D32_FLOAT_S8X24`, no color RTV, depth ALWAYS/no write, stencil read/write mask
`0x12`, reference 16, front/back EQUAL, pass ZERO, fail/zfail KEEP. The captured
stencil-before and stencil-after planes are byte-identical and all zero, so the
exact replay loader rejects the capture:

```
stencil capture did not change the stencil buffer
```

T-118's `--stencil-replay-seed` path therefore validates the captured state on
a synthetic fullscreen triangle with 16/17/1 bands; T-120 records
`stencil_read_only` and the OM sample mask. This is state-translation evidence,
not a game-authored stencil change. See BENCHMARKS T-118/T-120 and K-053.

## 2026-12-08 pending-capture scan

Ten existing Lethal Company draw captures in `%TEMP%` were scanned by comparing
the stencil byte of every texel in `depth_before.bin` and `depth_after.bin`
(D32S8, byte offset 4, 8 bytes per texel):

| Capture | Draw | Stencil state | Changed bytes |
|---|---:|---|---:|
| `vultra-stencil-lc-d0` | 908 | ref 16, EQUAL, pass ZERO | 0 |
| `vultra-stencil-lc-d1` | 893 | ref 32, func 6, pass 1 | 0 |
| `vultra-stencil-lc-d2` | 950 | ref 16, EQUAL, pass ZERO | 0 |
| `vultra-stencil-lc-d3` | 890 | ref 32, func 6, pass 1 | 0 |
| `vultra-stencil-lc-d20` | 1243 | ref 16, EQUAL, pass ZERO | 0 |
| `vultra-stencil-lc-d50` | 1716 | ref 16, EQUAL, pass ZERO | 0 |
| `vultra-stencil-lc-t120` | 837 | ref 16, EQUAL, pass ZERO | 0 |
| `vultra-stencil-lc-t120b` | 926 | ref 16, EQUAL, pass ZERO | 0 |
| `vultra-stencil-lc-clear` | 926 | ref 16, EQUAL, pass ZERO | 0 |
| `vultra-stencil-lc-badref` | 926 | mutated copy | 1 |

The first nine are byte-identical (all-zero) stencil planes. The one-byte
`badref` difference is a disposable mutation used by the T-118/T-120 tests, not
a game-authored change. The captures for other games (Fallout Shelter,
Subnautica) were also all-zero in the earlier scan, and the 20MTD/atlas pairs
whose before planes differ were modified after capture for control tests.

Derived counts are archived in
`docs/benchmarks/2026-12-08-lethal-stencil-capture-scan.json`; raw game bytes
remain external.

A 2026-12-09 retry launched Lethal Company with
`REQUIRE_STENCIL_NONTRIVIAL=1` and `MATCH_SKIP=10` to capture another menu draw.
It selected draw 1298, still with 0 changed stencil bytes and all-zero
before/after planes. The game window could not be kept reliably on the
secondary display, so automated menu capture was stopped; the derived result is
archived as `docs/benchmarks/2026-12-09-lethal-stencil-menu-retry.json`.

## Screening a new capture

`scripts/scan-stencil-capture.ps1` reports whether a capture has a stencil
change without replaying it:

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\scan-stencil-capture.ps1 `
  -CaptureDir <dir> -JsonOut <report.json>
```

Exit codes: `0` = stencil planes differ, `3` = identical, `2` = unsupported or
invalid capture. `stencil_changed` is a screening result, not proof of game
authorship; a mutated capture also changes bytes. Check the manifest and the
capture provenance before treating it as a real-game draw.

## Required capture

A qualifying capture needs a draw where the captured stencil-before and
stencil-after planes differ. Ideally it also has a supported color RTV, so the
replay can compare color and stencil together. The current Lethal Company
captures came from the boot/terminal scene; a scene that writes stencil (for
example gameplay) is required.

Use the existing full-draw capture procedure with a fresh empty directory:

```powershell
$env:VULTRA_DRAW_FULL_DIR = "$env:TEMP\vultra-stencil-gameplay"
$env:VULTRA_DRAW_FULL_REQUIRE_STENCIL = "1"
$env:VULTRA_DRAW_FULL_REQUIRE_STENCIL_NONTRIVIAL = "1"
```

`REQUIRE_STENCIL_NONTRIVIAL` selects stencil-enabled states that are not
ALWAYS/KEEP; it does not guarantee that the buffer contents change. The first
matching draw captures by default. To scan another matching draw, increase
`VULTRA_DRAW_FULL_MATCH_SKIP`; to target a specific draw ordinal, use
`VULTRA_DRAW_FULL_INDEX` without the filters.

Run the scanner first. If it exits 3, try another draw. If it exits 0 and the
capture is game-authored, replay it:

```powershell
.\build\bin\vultra_bench.exe --translation-stencil-replay `
  --draw-capture-dir <dir> --gpus 0 --validation --json <report.json>
```

The loader pins the Lethal Company VS/PS hashes, full-target viewport,
triangle-list/no-scissor state, read/write masks, reference, writable stencil and
full sample mask for the current draw-926 shape. A different gameplay draw will
need its state captured and may require extending those pins; do not loosen them
silently.

## Blocker

The agent cannot create a game-authored stencil change from the existing
captures. Producing this evidence requires a manual Lethal Company gameplay
capture (or another game capture) where a draw actually writes the stencil
buffer. Once such a capture exists, the scanner and the replay/gate paths above
are ready to validate it.

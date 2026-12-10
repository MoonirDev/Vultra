# T-108 / T-107a: GPU flag and post-draw conditional overwrite

Date: 2026-12-10
Status: experimental first increment implemented. ABI 4 adds a GPU pass/fail
flag and the proxy can use it in an opt-in post-draw mode. Independent review
is requested. The pre-draw checksum gate remains the default; literal
zero-readback is not yet the default behavior.

Build: `2026-12-10T00:24:53Z 32fa0e1e5e01`.

## What changed

- `VultraLiveRenderAbiVersion()` is now 4.
- New export `VultraLiveRenderSharedFlagged`:
  `(capture, color_handle, flag_handle, width, height, format, luid,
  has_luid, keyed_mutex, expected[4], error, error_size)`.
- `image_flag.comp` compares the four GPU-reduction sums with the expected
  checksum and writes `1` (match) or `0` (mismatch) into a 1x1 `R8_UINT`
  shared texture. No checksum returns to the CPU.
- The helper imports both shared textures, runs the checksum reduction, runs
  the flag compare, copies the flag byte into the shared flag texture, and
  releases both keyed mutexes.
- The proxy has an opt-in `VULTRA_LIVE_RENDER_POSTDRAW=1` mode for the captured
  `DrawIndexed`: prepare the shared color/flag textures before the real draw,
  run the real D3D11 draw, then run a D3D11 fullscreen pass that samples the
  flag and either overwrites the RTV or discards. The pass saves/restores the
  D3D11 state it changes.
- `VULTRA_LIVE_RENDER_POSTDRAW_WRONG=1` flips the expected checksum for a
  control run.
- `VULTRA_LIVE_RENDER_POSTDRAW_CAPTURE=<file>` is a test-only diagnostic that
  reads the game RTV after the pass. It is not part of the production path.

## ABI 4 flag harness

Command:

```powershell
.\build\bin\vultra_bench.exe --translation-live-shared `
  --translation-live-shared-flag `
  --draw-capture-dir "$env:TEMP\vultra-20mtd-draw1-final" --gpus 0 --validation `
  --draw-replay-external-backend `
  --draw-replay-shader-dir "$env:TEMP\vultra-20mtd-draw1-final-shaders" `
  --json docs\benchmarks\2026-12-10-t108-postdraw-flag\live-shared-flag.json
```

Result (`live-shared-flag.json`):

| Field | Value |
|---|---|
| Outcome | `validated` |
| Helper ABI | 4 |
| Full reference match | true |
| Mismatched bytes | 0 |
| `max_delta` | 0 |
| Validation | clean, `validation_error_count=0` |
| External translator | verified |
| Correct-checksum flag | `1` |
| Wrong-checksum flag | `0` |

The harness renders three times: the correct-checksum flag call, the
wrong-checksum flag call, and the existing GPU-checksum call used for the
full-frame comparison.

## In-game post-draw run

Environment adds `VULTRA_LIVE_RENDER_POSTDRAW=1` and
`VULTRA_LIVE_RENDER_SHARED=0` to the normal external-shader setup. The proxy log
(`ingame-postdraw.txt`) contains:

```text
live-render-external=verified
postdraw-prepared
postdraw-captured
postdraw-applied
```

There is no `replace-skip` or `replace-shared-upload`: the real D3D11 draw ran
and the post-draw pass followed it. The test-only RTV capture was compared with
the capture's `rtv_after.bin` (`postdraw-target-hash.txt`):

```text
capture_size=8294400
reference_size=8294400
capture_sha256=17705F08385870D0BF6B251476E2948A08BE0223559858B43ECECE2BC93ED020
reference_sha256=17705F08385870D0BF6B251476E2948A08BE0223559858B43ECECE2BC93ED020
exact_match=True
mismatched_bytes=0
max_delta=0
```

The wrong-checksum control (`ingame-postdraw-wrong.txt`) logs
`postdraw-expected=wrong`. Its captured target also equals `rtv_after.bin`
because the captured snapshot is the real draw output, so the control cannot
distinguish "discard" from "overwrite with the same pixels". The flag-0 path is
proven directly by the harness reading `flag_mismatch_value=0`.

## Pre-draw regression

The existing ABI 3 pre-draw gate still passes under ABI 4:

- `live-shared-predraw.json`: `validated`, `mismatched_bytes=0`,
  `external_verified=true`, `translator=external-backend`.
- `ingame-predraw.txt`: `live-render-shared-status=ok`, GPU checksum
  `253801eb904e01153e44ac6396e10102`, `validation-errors=0`,
  `replace-shared-upload`/`replace-skip`.

## Limits

- Only the captured `DrawIndexed` path is wired; other draw hooks and deferred
  contexts are unchanged.
- The real draw always runs in post-draw mode, so the work is doubled by
  design until fallback semantics are reviewed.
- The post-draw mode is opt-in; the pre-draw checksum gate remains the default.
- The test-only RTV capture performs a readback; production post-draw mode does
  not read the checksum or flag back.
- Captured-resource host uploads remain (T-107b).
- One 1920x1080 RGBA8 draw, one game, external `dxbc-spirv` only.
- Independent review of the ABI 4/flag/post-draw path is requested.

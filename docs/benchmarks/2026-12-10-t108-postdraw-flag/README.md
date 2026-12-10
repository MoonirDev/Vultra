# T-108 / T-107a: GPU flag and post-draw conditional overwrite

Date: 2026-12-10
Status: experimental first increment implemented. ABI 4 adds a GPU pass/fail
flag and the proxy can use it in an opt-in post-draw mode. The one-draw fix set
was accepted; the sRGB expansion was conditionally accepted. The pre-draw
checksum gate remains the default; literal zero-readback is not yet the default
behavior.

Build: `2026-12-10T01:58:14Z aae24755cacb`.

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
- `VULTRA_LIVE_RENDER_POSTDRAW_POISON=1` is a test-only control that clears the
  game RTV to a known color before the conditional pass. With flag=1 the target
  is overwritten with the snapshot; with flag=0 every pixel remains poison.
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

A non-poison wrong-checksum target would still equal `rtv_after.bin` because the
captured snapshot is the real draw output, so it cannot distinguish discard from
overwrite. The poison control does:

| Run | Logged flag | Target result |
|---|---|---|
| Correct expected + poison | `postdraw-flag=1` | exact `rtv_after.bin` (same SHA-256) |
| Wrong expected + poison | `postdraw-flag=0` | all 2,073,600 pixels remain `(1,2,3,255)` |

This proves the D3D pass samples the flag and takes both the overwrite and
discard branches. The injected pass calls the saved original `Draw`, so it is
not logged as a game draw and does not shift the draw ordinal. The flag value is
read only because the test capture env is set; production post-draw mode does not
read it back.

## Pre-draw regression

The existing pre-draw checksum gate under ABI 4 still passes:

- `live-shared-predraw.json`: `validated`, `mismatched_bytes=0`,
  `external_verified=true`, `translator=external-backend`.
- `ingame-predraw.txt`: `live-render-shared-status=ok`, GPU checksum
  `253801eb904e01153e44ac6396e10102`, `validation-errors=0`,
  `replace-shared-upload`/`replace-skip`.

## Review fixes

- The post-draw target RTV format must equal the captured format. The helper and
  harness now support `R8G8B8A8_UNORM_SRGB`; a real sRGB/BC3/mip-chain proxy
  target remains untested.
- The post-draw shared color texture is created with
  `D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE`, matching the
  helper's Vulkan color-attachment usage.
- The helper now receives and enforces the D3D adapter LUID.
- The conditional pass saves/restores VS/PS class instances, GS/HS/DS,
  predication, viewport count (including zero) and scissor rects.
- The harness adds flagged-export negative cases: null flag handle, bad format,
  bad extent and wrong LUID.

## Broader coverage

### sRGB flag target

An sRGB-encoded copy of the 20MTD draw 1 capture (`rtv_format=29`, encoded
`rtv_before/after`) was run through the same ABI 4 flag harness. The live helper
now accepts `DXGI_FORMAT_R8G8B8A8_UNORM_SRGB` shared color and imports it as
`VK_FORMAT_R8G8B8A8_SRGB`.

```text
dxgi_format=29
reference_match=True mismatched_bytes=0 max_delta=0
validation_clean=True external_verified=True
flag_match_value=1 flag_mismatch_value=0
```

This validates one uniform opaque sRGB attachment encode. The ABI 3 CPU shared
export remains UNORM-only and now rejects a capture whose manifest format does
not match the requested format; the ABI 4 GPU/flag paths accept UNORM/SRGB. The
sRGB manifest is archived as `srgb-manifest.txt`; the fixture was produced by
changing `rtv_format` to 29 and applying the standard sRGB transfer function to
each R/G/B byte in `rtv_before/after` (alpha unchanged). It does not test sRGB
sampling, partial alpha or nonzero-before blending.

A real sRGB **proxy** target is still untested: Lethal Company has an sRGB
target but its Unity draw uses a BC3 texture plus a 12-mip chain, which the
generic live path does not support (`lethal-srgb-manifest.txt` archives the
manifest: `rtv_format=29`, `texture_format=77`, `texture_mips=12`).

### Second draw instance

Captured 20MTD draw 4 (`DrawIndexed`, start 18, base 2304, depth test and
alpha blend, different VB/IB range). Offline replay through the external pair
was exact (`max_delta=0`, `validation_error_count=0`; `rtv_changed=false`
because the menu fade is uniform). The in-game post-draw run logged
`postdraw-prepared`, `postdraw-flag=1`, `postdraw-captured`,
`postdraw-applied`; the captured target matched the draw-4 `rtv_after.bin`
exactly (same SHA-256, 0 mismatched bytes).

**Classification:** draw-ordinal/argument-matching and manifest-parsing
coverage only. Draw 4's before/after and draw 1's after share the same SHA, the
depth state is ALWAYS/no-write and the generic replay has no depth attachment,
and the blend state matches draw 1. It does not prove distinct visual/state
replay and must not satisfy ADR-061 criterion 2 or 4. The draw-4 manifest and
offline replay are archived as `draw4-manifest.txt` and `draw4-replay.json`.

### Coverage decision

Post-draw remains **opt-in**. The evidence now covers UNORM/sRGB helper targets
and two draw instances, but the proxy has no real sRGB target, second game,
non-`DrawIndexed` type or cross-vendor postdraw. The pre-draw checksum gate
remains the default; promotion criteria and the next T-107b work are recorded
in ADR-061.

## Limits

- Only the captured `DrawIndexed` path is wired; other draw hooks and deferred
  contexts are unchanged.
- The real draw always runs in post-draw mode, so the work is doubled by
  design until fallback semantics are reviewed.
- The post-draw mode is opt-in and requires `VULTRA_LIVE_RENDER=1` as well;
  the pre-draw checksum gate remains the default.
- Real sRGB proxy targets and non-UNORM/BC3/mip-chain captures remain
  untested; the 20MTD targets are UNORM. Other draw types, deferred contexts and
  non-NVIDIA postdraw are untested.
- The test-only RTV capture performs a readback; production post-draw mode does
  not read the checksum or flag back. The poison/flag control is also
  test-only.
- Captured-resource host uploads remain (T-107b).
- One game, one shader pair, two draw instances (one visually unchanged); one
  1920x1080 RGBA8 target, external `dxbc-spirv` only.
- Promotion of postdraw to default remains pending the ADR-061 criteria.

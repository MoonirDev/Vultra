# Frame-range draw capture and chain validation

Status: experimental, one title, one captured range, one adapter. This is the
first frame-level D3D11 capture increment: it captures several consecutive
draws into one frame directory and validates that consecutive draws on the same
render target chain (`draw N rtv_after == draw N+1 rtv_before`). It is capture
coverage and chain validation, **not** a Vulkan replay or composition of the
frame.

## Change

- `VULTRA_DRAW_FULL_RANGE=<start>-<end>` captures every draw in the inclusive
  range into `base\draw_<ordinal>` and appends `draw=<n> dir=draw_<n>` to
  `base\frame.txt` in draw order. The single-draw
  `VULTRA_DRAW_FULL_INDEX` path is unchanged when the range is absent.
- The one-shot capture guard and the `VULTRA_DRAW_FULL_MATCH_SKIP` filter are
  bypassed only in range mode so each ordinal can be captured.
- New `vultra_bench --translation-frame-validate --draw-capture-dir <dir>
  [--json <path>]` loads `frame.txt`, parses each draw manifest, groups draws
  by render-target format/extent/samples, and checks the before/after chain.
  It exits 2 and reports `draw chain mismatch` when a consecutive pair on the
  same target does not match.
- Unit test `frame_capture_validation_checks_rtv_chain` covers a valid
  two-draw chain and a mutated-before negative.

## Live run

Build: `Vultra 0.1.0 (Release, build 2026-12-10T20:10:46Z 75e7b15040df-dirty)`.
HEAD at link time was `75e7b15`; the validator/checksum fixes were committed
after the build, so the dirty id is expected. Source identity is timing-based.

Game: `G:\SteamLibrary\steamapps\common\20MinuteTillDawn\MinutesTillDawn.exe`
(20 Minutes Till Dawn), launched unmodified with no arguments.

Environment:

```text
VULTRA_DRAW_FULL_DIR=%TEMP%\vultra-20mtd-frame-chain
VULTRA_DRAW_FULL_RANGE=0-2
VULTRA_DRAW_CAPTURE=%TEMP%\vultra-20mtd-frame-chain\draw-log.txt
VULTRA_DRAW_CAPTURE_LIMIT=100000
```

The proxies were staged as `d3d11.dll`/`dxgi.dll` next to the game for the run
and removed afterwards. The game was terminated after 15 seconds.

Validation command:

```powershell
vultra_bench.exe --translation-frame-validate `
  --draw-capture-dir %TEMP%\vultra-20mtd-frame-chain `
  --json %TEMP%\vultra-20mtd-frame-chain\frame-report.json
```

## Result

`frame.txt`:

```text
range=0-2
draw=0 dir=draw_0
draw=1 dir=draw_1
draw=2 dir=draw_2
```

Validator report:

```json
"valid": true,
"range": "0-2",
"draw_count": 3,
"target_groups": 1,
"chained_pairs": 2,
"chain_mismatches": 0,
"first_before_checksum": "0x97d30483e5dd6325",
"last_after_checksum": "0x87a6eee41880fbd8"
```

All three draws are 1920x1080, `DXGI_FORMAT_R8G8B8A8_UNORM` (28), one sample,
one target group. Draw 0's before and after are identical
(`0x97d30483e5dd6325`), so the 0-1 pair is vacuous; the meaningful pair is 1-2:
draw 1's after (`0xd3bee66eb0f86325`) equals draw 2's before, and draw 2's
after is `0x87a6eee41880fbd8`. The validator also persists the expected range
and rejects duplicate, non-contiguous or missing ordinals and any draw with
`rtv_ok=0`.

A wider range `0-4` was also captured. It fails validation at the 2-3 pair
(`draw chain mismatch`): the cause may be an intervening clear/copy or a
same-format resource switch; the draw-only capture cannot distinguish them.
Recording clears/copies/state changes between draws is the next capture gap.
The `0-4` capture is not committed; the `0-2` chain is the recorded evidence.

## Limits

- One title, one 3-draw range, one adapter (RTX 5060; the capture report does
  not select a GPU, the game ran on the default adapter).
- Capture coverage and chain validation only. No Vulkan replay, composition or
  presentation of the frame; no frame-graph ordering beyond the draw order.
- Intervening clears, copies, resolves and target changes are not captured, so
  a full frame with those operations will fail the chain check. The `0-4` run
  shows a mismatch; its exact cause is not proven.
- The range is process-global draw ordinals; another immediate/deferred
  context or swapchain can interleave draws into the same range. When the range
  is present it takes precedence over `VULTRA_DRAW_FULL_INDEX`; the index path
  remains single-draw only. A range wider than 512 draws is rejected.
- The 162 MB binary capture (`draw_0..2` rtv/VB/IB/texture/depth files) is not
  committed. It is reproducible with the environment above; the committed
  `frame.txt`, manifests, validator report and hashes are the evidence.
- The manifest records target format/extent/samples but not a stable resource
  identity; the validator groups by those fields, so two different same-format
  targets in one frame are treated as one group. The chain check is therefore a
  necessary but not sufficient proof of a single target.
- The game's shader hashes are zero in this run because DXBC capture was not
  enabled; the validator does not require non-zero hashes.
- Tests: 154 tests; the final full rerun passed 154/0, the latest rebuild
  blocked four freshly linked proxy/CLI binaries under Smart App Control, and
  `frame_capture_validation_checks_rtv_chain` passes.
- Captured-state capture, not general translation.

## Files

- `frame.txt` - frame manifest produced by the proxy.
- `manifests/draw_0.txt`, `draw_1.txt`, `draw_2.txt` - the three draw manifests.
- `frame-report.json` - validator JSON.
- `validate-output.txt` - validator stdout/stderr.
- `draw-log-excerpt.txt` - first 20 proxy draw-log lines.
- `run-environment.txt` - exact command and environment.
- `verification.txt` - extracted lines and hashes.
- `run-summary.json` - machine-readable summary.

# T-097 review follow-up — implementing agent

Date: 2026-12-07
Review: `docs/reviews/2026-12-07-agent-10-game-draw-replacement.md`
Status: findings addressed; not a second independent review

## High H1 — normal Present comparison

The evidence now states explicitly that the normal Present comparison is
non-diagnostic: the game's own draw produces the same uniform `(35,31,32)` fade,
and run-to-run differences are confined to a centered post-draw spinner. The
normal byte counts are labelled phase measurements, not proof of substitution.

Diagnostic evidence:

- magenta wrong-output control: `replace-control`/`replace-skip`, all 2,073,600
  pixels differ (6,220,800 channel bytes, max delta 223);
- distinct-image normal-file probe: a temporary capture copy had `rtv_after.bin`
  top half `(0,255,255,255)` and bottom half `(255,0,255,255)`. A normal
  replacement (`replace-upload`/`replace-skip`, no control env) produced a
  Present whose top-left/top-right samples were cyan and bottom-left/bottom-right
  were magenta. 1,034,864 cyan + 1,029,363 magenta = 99.55% of pixels matched;
  the remaining 9,373 pixels are the spinner. This proves the normal file branch
  preserves row and color order and reaches the Present.

The archived JSON/text, BENCHMARKS, PROJECT_STATE, K-049 and ADR-041 were
rewritten accordingly. The earlier 32,484/78/378 and 25,713/24,933/780 normal
statistics are no longer presented as substitution proof.

## Medium

- **M1:** reject anything that is not a `D3D11_RTV_DIMENSION_TEXTURE2D` view with
  `MipSlice == 0` and a 1-mip/1-array texture. `CopyResource` is only used after
  these checks.
- **M2:** query all eight RTV slots; require exactly one non-null RTV. MRT is
  rejected with `replace-mrt-unsupported`.
- **M3:** parse the captured viewport, require it to equal the full 1920x1080
  target, and compare the currently bound viewport in `ReplacementMatchesDraw`
  (`replace-viewport-mismatch` on mismatch). Scissor is still assumed full-target
  and tracked in T-099.
- **M4:** `verify-cleanup.ps1` recursively scans Vultra-owned `*.bgra` paths,
  detects stale Vultra proxies by a binary marker in addition to the current
  hash, and `run-with-proxies.ps1` only skips the temp-BGRA check when the caller
  explicitly passes `-KeepRawCapture`.

## Low addressed

- `ReplacementConfigured` validates the index text and range; malformed values
  fail closed.
- `type=DrawIndexed` is matched with a trailing space, so
  `DrawIndexedInstanced` is not accepted.
- After `CopyResource`, `GetDeviceRemovedReason` is checked; failure logs
  `replace-copy-failed` and does not skip the real draw.
- Raw capture metadata (format, byte count, external paths, deletion) is recorded
  in the replacement JSON.
- Wording now distinguishes the first Present-call backbuffer from a confirmed
  presentation, and describes the uniform fade plus spinner.

## Remaining Low / follow-up

T-099 tracks: automated replacement-loader/fallback tests, a fuller draw
signature (topology/state/RTV identity), raw-format-aware comparison metadata,
shader-hash lifetime cleanup, preloading/off-thread file I/O and scissor capture.
T-098 tracks live in-game Vulkan/shared-texture replacement.

## Re-verification

Release build succeeds; 65/65 tests and CTest 1/1 pass. The offline T-091 replay
still matches exactly (`0xd3bee66eb0f86325`, max delta 0). The distinct-image
probe above was run on the hardened target checks; final cleanup reported
`staged-proxies=0`, `game-processes=0`, `tracked-dxbc=0`, `temp-bgra=0`.

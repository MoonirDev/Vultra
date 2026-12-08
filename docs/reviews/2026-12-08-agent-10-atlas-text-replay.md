# Agent 10 review — T-116 additional-SRV UI text replay

Reviewed implementation `803512f` (evidence `7c3e352`) and follow-up fixes
`612abf1`/`a74001a`. This note records the initial findings, the fixes and the
evidence that now backs the experimental claim.

## Initial verdict

The reviewer reproduced the exact color replay, both controls, the gate and the
fail-closed loader on RTX 5060, RTX 3050 and the AMD iGPU. The submission was
**rejected as-is** because the depth import was wrong: the D32_FLOAT_S8X24
capture was copied with `bufferRowLength = width*2` on the interleaved 8-byte
texel buffer, so the stencil/padding word was consumed as the next depth sample.
The captured depth was uniformly 0.0, so the old exact match did not exercise
the depth plane. Setting the stencil bytes to 0xFF changed 328 pixels in a
temporary copy, proving the leak.

Additional findings:

- **M1:** the loader required D3D address mode wrap, but the sampler was
  hard-coded to clamp; the docs called it point/clamp.
- **M2:** the gate did not require `rtv_changed`, so a no-op draw could pass an
  "exact" gate.
- **M3:** tests covered only a missing `texture_slots.txt` and an unsafe path,
  not missing/truncated slot 1, metadata disagreement, non-ALWAYS stencil
  rejection or the no-op gate.
- **L1:** the manifest stride was not required to be 60 and the lowest vertex
  index was unchecked.
- **L2:** the `chain=` file was ignored.
- **L3:** malformed/oversized capture-filter environment values could silently
  disable the filter.
- **L4:** slot 0 was read twice during capture.
- **L5:** validation errors were sampled before resource cleanup.

## Fixes

- **H1:** `PackDepthAspect` repacks D32_FLOAT_S8X24 8-byte texels to a tight
  4-byte depth plane for both the depth-background and atlas replays. The copy
  now uses a tight row length. Evidence:
  - atlas stencil/padding bytes set to 0xFF: exact
    `0x3a89b85613395525`, 0/1,440,000;
  - atlas depth plane set to 1.0: 656 pixels, max delta 214;
  - depth stencil/padding bytes set to 0xFF: gate pass, exact
    `0xf2c6d30f04050f96`;
  - depth plane forced to 1.0: gate fail, 9,901 pixels, max delta 2
    (the old 4,911 count came from the buggy interleaved copy).
- **M1:** atlas sampler uses `ToVkAddress` for the captured address modes and the
  captured filter bits; docs now say point/wrap.
- **M2:** `CheckCapturedDrawReplayGate` rejects `rtv_changed=false`; the gate
  policy test covers it.
- **M3:** added missing-slot-1, truncated-slot-1, unsafe-file and non-ALWAYS
  stencil rejection cases; the gate test covers the no-op rejection.
- **L1:** manifest stride must be 60; lowest and highest vertex indices are
  checked against the captured stream.
- **L2:** `chain=` is required and its size is validated; the base mip file is
  checked separately.
- **L3:** capture filters fail closed on oversized or malformed values.
- **L5:** validation error count is sampled after resource cleanup.

**L4** remains: slot 0 is still read a second time while writing
`texture_slots.txt`. This is a 1 MB capture-time staging copy, not a hot path,
and is left as a Low performance item.

## Current evidence

Build `2026-12-08T13:05:52Z a74001a40ffa`:

- Atlas exact on RTX 5060, RTX 3050 and AMD iGPU; `rtv_changed=true`;
  `validation_error_count=0`.
- Magenta control 2,008 pixels/max 216; zeroed t1 656 pixels/max 253;
  stencil/padding control exact; depth-plane control 656 pixels/max 214.
- Atlas gate pass exit 0; altered reference 1 pixel/exit 3.
- Depth replay exact; magenta control 91,592; stencil/padding control exact;
  depth-forced-fail 9,901 pixels/max 2; gate pass/fail as above.
- 80 unit tests pass; CTest 1/1.

Archived reports: `docs/benchmarks/2026-12-08-atlas-text-replay*.json`,
`...-atlas-replay-gate-*.json`, `...-depth-background-*.json`,
`...-depth-replay-gate-*.json`.

## Remaining limitations

- The captured depth planes are uniformly 0.0. The 1.0 controls validate the
  import and compare path, not varied nonzero game depth content.
- The captured stencil state is ALWAYS/KEEP; non-trivial stencil comparisons are
  still untested.
- This is one additional-SRV draw with a hand-written shader pair, not a general
  two-texture translator.
- The independent follow-up verification of the fixes is recorded below.

## Follow-up verification

**Accepted as experimental for the one-draw, hand-translated scope.** The
follow-up review at `a74001a` reproduced:

- 80/80 tests pass.
- Atlas exact on RTX 5060, RTX 3050 and AMD iGPU, 0 validation errors.
- Atlas stencil/padding control exact; depth-plane control 656 px/max 214.
- Atlas gate pass exit 0; a temporary no-op capture exits 3 with the
  unchanged-RTV reason.
- Depth gate pass exact; stencil/padding control exact; forced-fail 9,901
  px/max 2, exit 3.
- The pre-fix 328-pixel stencil leak is now 0, and the depth-plane 1.0 control
  now rejects all 656 draw pixels; the 4,911 -> 9,901 forced-fail change is
  consistent with the 4-byte repack.

The reviewer found no Critical/High/Medium code findings. Remaining items are
Low/process:

1. Commit the refreshed evidence JSONs and docs with the implementation build
   (done in `3a353dd`/`6120b4c`).
2. Fix the `GOAL_STATUS.md` list indentation (done).
3. `parse_env_u32` overflow guard on Windows' 32-bit `unsigned long` (fixed by
   parsing through `wcstoull` and rejecting values above `UINT32_MAX`).
4. `PackDepthAspect` cases 40/45/54 are not reachable while both loaders require
   format 20; documented as future-enablement code.
5. No unit test for the byte repack; covered by GPU stencil/depth controls.
   A 2x1 byte-layout test remains a cheap follow-up.
6. `validation_error_count` is not set on early submit/wait failure paths; the
   gate rejects those runs via `render_ok`.
7. Slot 0 is still read twice during capture (L4, capture-time only).

The accepted scope is the two-SRV color/gate replay and the repacked depth
import for this draw. Varied nonzero game depth, non-trivial stencil
comparisons, and general two-texture translation remain open.

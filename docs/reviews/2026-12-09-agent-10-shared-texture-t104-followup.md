# Agent 10 follow-up review — T-104 shared-texture probe hardening

- Date: 2026-12-09
- Reviewer: Agent 10 (independent security, compatibility and review)
- Reviewed state: HEAD `133f95c` ("Refresh T-104 evidence with verified poison");
  implementation `65df241` ("Verify poison readback and fix keyed-mutex clear").
- Build: `Vultra 0.1.0 (Release, build 2026-12-09T16:51:43Z 65df241a0701)`.
  `git diff 65df241..HEAD -- src tests CMakeLists.txt` is empty; `133f95c`
  changes only evidence and the benchmark table.
- Prior review: `docs/reviews/2026-12-09-agent-10-shared-texture-t104.md`
  (accepted the earlier implementation as experimental with five Low items).
- Scope: the poison acquire/readback changes in
  `src/benchmark/d3d11_texture_share.cpp`,
  `src/include/vultra/benchmark/d3d11_texture_share.hpp`, the padded-row and
  report tests in `tests/vultra_tests.cpp`, the updated documentation
  (`ARCHITECTURE.md`, `BENCHMARKS.md`, `CHANGELOG.md`, `DECISIONS.md`,
  `KNOWN_ISSUES.md`, `PROJECT_STATE.md`, `TASKS.md`) and the archived
  `docs/benchmarks/2026-12-09-d3d11-texture-share-t104-gpu{0,1,2}.json` /
  `...-t104.txt`.
- Verdict: **T-104 remains acceptable as an experimental hardening pass. No
  Critical, High or Medium findings.** Prior L1 (padding test) and L2 (poison
  verification/UNDEFINED wording) are closed. L3 (D3D11 info-queue capture) and
  L5 (code-inspected fallbacks) remain accepted residuals. L4 is substantially
  closed but two stale validation-wording lines plus a fallback wording/typo
  remain (Low). One new Low cleanup note applies to poison-acquire failure
  paths.

I did not modify any implementation, test, build or evidence file. This review
adds only this document. Temporary probe reports, logs and a live-shared
harness report were written under `%TEMP%`.

## Findings

No Critical, High or Medium findings.

| ID | Severity | Finding | Recommendation |
|----|----------|---------|----------------|
| L4 (remaining) | Low | The primary documentation now says the D3D11 debug layer is requested when the Vulkan instance reports validation enabled (normally `--validation`), but `TASKS.md:123` and `CHANGELOG.md:254` still say "only under `--validation`". `BENCHMARKS.md:619` and `DECISIONS.md:474` describe the fallback as a missing-layer case, while the code retries on any debug-device creation failure. `BENCHMARKS.md:623` says "a no-op measure" where it means "a no-op clear". | Update those lines to match `instance.validation_enabled()` and "if debug-device creation fails", and fix the wording typo. |
| L6 (new) | Low | After `AcquireSync(0)` for the D3D11 poison, the early-return paths for `CreateRenderTargetView`, `CreateQuery`, a failed poison wait, staging creation, map failure or a poison mismatch return without `ReleaseSync(0)` (`src/benchmark/d3d11_texture_share.cpp:363-458`). The local `shared_texture` is destroyed on return, so the one-shot probe does not deadlock or leave a named object, and the success path releases key 0 before Vulkan imports. A reusable or future multi-run path should not rely on texture destruction for this. | Use a small scope guard (or a single cleanup label) that releases the poison mutex if it was acquired but not released. Keep the current success-path release check. |

### Accepted residuals

- **L3 — D3D11 info-queue messages are not captured.** `d3d11_debug_enabled`
  proves the layer was created, not that the probe is debug-clean. The evidence
  `.txt` now states this honestly. The probe's logs contain no D3D11 messages;
  the earlier independent InfoQueue check covered only the D3D-side
  create/RTV/clear/query sequence, not the full Vulkan-import/staging path.
- **L5 — missing-debug-layer and non-keyed-mutex fallbacks are still
  code-inspected only.** All three GPUs expose the D3D11 debug layer and
  `VK_KHR_win32_keyed_mutex`. The `.txt` now states the limitation.
- The poison-readback failure branch is not exercised by a deliberately wrong
  color. The `CompareTextureBytes` mismatch path is unit-tested, and a real
  poison mismatch would return `setup-failed` with `poison_verified=false`.
- The keyed-mutex-less D3D11 texture path and hardware without
  `VK_KHR_win32_keyed_mutex` remain untested. This is already documented in
  K-051.
- The poison readback is a pre-Vulkan control. The first Vulkan transition is
  still `VK_IMAGE_LAYOUT_UNDEFINED`, so the documentation correctly does not
  claim that the magenta bytes survive that transition or guarantee detection
  of a stale Vulkan write.
- The live shared path remains the one-draw T-103/T-105 diagnostic with a
  16-byte GPU-checksum readback (T-107). T-104 does not change that scope.

## Verification

### Tree, build and evidence provenance

- `git status --short` was clean before this review. `cmake --build build`
  reported `ninja: no work to do`.
- The binary reports
  `Vultra 0.1.0 (Release, build 2026-12-09T16:51:43Z 65df241a0701)`, matching
  the source commit. `133f95c` only refreshes the evidence/table; no source,
  test or CMake change followed the build.
- `.\build\bin\vultra_tests.exe` reports **124 test(s), 0 failure(s)**.
  CTest reports **1/1 passed** in 0.97 s.
- The archived per-GPU JSONs all carry build `65df241a0701`, and all three have
  `poisoned=true`, `poison_verified=true`, `d3d11_debug_requested=true`,
  `d3d11_debug_enabled=true`, `d3d11_debug_error=""`, `keyed_mutex_used=true`,
  `mismatched_pixels=0`, `outcome=validated`, `success=true` and exit 0.
  Their timings are 155.08/1.97, 252.07/2.82 and 53.29/2.50 ms
  (setup/round-trip) for GPUs 0/1/2; the `.txt` table matches.
- Fresh runs used the same binary. They reported the same build string and the
  same pass fields, with normal timing variation: GPU 0 150.98/2.18 ms, GPU 1
  211.38/2.72 ms (a first run concurrent with GPU 2 showed 10.79 ms round-trip;
  a solo rerun returned 2.72 ms), GPU 2 55.02/2.60 ms. The typeless probe on
  GPU 0 also validated with `poison_verified=true`, `keyed_mutex_used=true` and
  0 mismatches.

### Keyed-mutex ordering and deadlock check

- The D3D11 side now acquires key 0 before the poison clear and releases key 0
  after the poison readback, before `CreateSharedHandle` and Vulkan import
  (`d3d11_texture_share.cpp:353-370`, `:450-458`).
- The resulting protocol is:
  1. D3D11 `AcquireSync(0)` -> magenta clear -> event wait -> staging readback
     -> `ReleaseSync(0)`.
  2. Vulkan submits the clear with keyed-mutex acquire key 0 and release key 1
     (`d3d11_texture_share.cpp:677-696`), then `vkDeviceWaitIdle`.
  3. D3D11 `AcquireSync(1)` -> staging readback -> `ReleaseSync(0)`
     (`:720-772`).
- The key sequence is consistent: D3D11 leaves key 0 available for Vulkan;
  Vulkan releases key 1 for D3D11; D3D11 returns key 0 at the end. The success
  path completes on all three GPUs, which is direct evidence against a
  deadlock. The commit reports that the first attempt without D3D11 ownership
  read back black; the new acquire is consistent with that failure and is a
  real synchronization fix, not a no-op.
- The shared live path still opts into `VK_KHR_win32_keyed_mutex` and still
  works: the ABI-3 harness returned exit 0, exact helper/CPU checksum
  `253801eb904e01153e44ac6396e10102`, 0 mismatched bytes, keyed mutex and
  release OK, validation enabled and 9/9 negative cases. A same-device bridge
  transfer still logged `VK_KHR_external_memory_win32` without the keyed-mutex
  extension, confirming the explicit opt-in is unchanged.
- Failure paths after the poison acquire are the L6 cleanup note. They do not
  deadlock in the one-shot probe because the texture is destroyed on return;
  the key is not persisted or named.

### Poison readback and the UNDEFINED limitation

- After the clear and event wait, the code copies the shared texture to a
  D3D11 staging texture, maps it with `RowPitch`, compares every pixel against
  `(255,0,255,255)`, unmaps, and only then sets `poison_verified=true`
  (`d3d11_texture_share.cpp:408-450`). A failure records a setup error and
  leaves `poison_verified=false`.
- `poisoned` is set after the clear completes; `poison_verified` is stricter
  and requires the full readback to match. The JSON includes both fields
  (`:406`, `:450`, `:821-822`), and the report test asserts
  `poison_verified=true` (`tests/vultra_tests.cpp:3930-3931`).
- The documentation is honest about the limit: the poison is a verified
  pre-Vulkan control, not a guarantee that the `UNDEFINED` transition preserves
  the bytes. This is stated in `BENCHMARKS.md:621-624`, `DECISIONS.md:476-481`,
  `KNOWN_ISSUES.md:495-500` and the evidence `.txt:38-43`. `ARCHITECTURE`,
  `PROJECT_STATE`, `TASKS` and `CHANGELOG` say the poison is verified before the
  Vulkan clear but do not claim stale-byte preservation.
- The fresh probe readback matched `(17,34,51,255)` with 0 mismatches on all
  three GPUs, including the typeless GPU 0 run. This confirms the Vulkan clear
  overwrote the verified magenta state in the tested path.

### Padded-row helper test and report

- `texture_share_helpers` now allocates two rows with a 16-byte pitch, fills
  the rows with `0xAA`, writes a tight 2-pixel row at each row start, and
  compares with `row_pitch=16`. The first call succeeds with 0 mismatches; the
  padding must be ignored. Changing pixel `(1,0)` to `18,34,51,255` then
  produces exactly one mismatch and the first-mismatch string
  `first mismatch at (1,0): 18,34,51,255`
  (`tests/vultra_tests.cpp:3871-3892`). This genuinely exercises padding, so
  prior L1 is closed.
- `d3d11_texture_share_report` includes `poison_verified=true` and asserts the
  serialized field (`tests/vultra_tests.cpp:3905-3931`). Prior L2's report
  visibility is therefore closed.
- The tests pass as part of the 124-test binary. The poison-readback failure
  branch has no forced-failure test; that is an accepted coverage residual, not
  a correctness defect.

### Probe runs, logs and documentation

- Fresh validation-enabled runs on GPUs 0, 1 and 2 all exited 0 with
  `outcome=validated`, `poison_verified=true`, debug enabled and 0 mismatches.
  The host still enumerates RTX 5060, RTX 3050 and the AMD Radeon iGPU. Probe
  logs contain only `[INFO]` loader/GPU/extension/device lines; no Vulkan
  validation, VUID, loader or error messages appeared.
- The probe's extension logs include `VK_KHR_win32_keyed_mutex` (explicit
  opt-in), while the same-device bridge transfer log omits it. This is
  consistent with the prior review and with ADR-055.
- The live-shared helper log contains no `[ERROR]`, `[WARN]` or `VUID` lines.
  The harness reports 9/9 negative cases passed.
- Documentation consistency is good in the primary files: ADR-055,
  ARCHITECTURE, BENCHMARKS, KNOWN_ISSUES, PROJECT_STATE and the evidence `.txt`
  all describe the verified pre-Vulkan poison; BENCHMARKS, DECISIONS,
  KNOWN_ISSUES and the evidence `.txt` also state the `UNDEFINED` limitation.
  The remaining stale shorthand is the L4 item above. No document claims
  cross-GPU, presentation, zero-copy or a guaranteed stale-content detector for
  this probe.

## Decision

**T-104 remains acceptable as an experimental hardening pass.** The keyed-mutex
poison protocol is correct on the success path and no longer relies on a
D3D11 clear without mutex ownership. The full magenta readback is meaningful,
`poison_verified` is reported and tested, the padded-row test now actually
covers padding, and all three GPUs reproduce the archived evidence on the
reviewed build. Prior L1 and L2 are closed. L3 and L5 remain accepted
residuals, and the new L6 cleanup note does not affect the one-shot probe.

No Critical, High or Medium finding blocks experimental acceptance. Before
promotion beyond the experimental label:

1. Update the remaining stale documentation lines (`TASKS.md:123`,
   `CHANGELOG.md:254`, the `BENCHMARKS.md:619` fallback wording and the
   `BENCHMARKS.md:623` "no-op measure" typo).
2. Use a scope guard or cleanup label so a failure after `AcquireSync(0)`
   releases key 0 explicitly, or document that one-shot texture destruction is
   the intended cleanup.
3. Optionally close L3 by recording D3D11 info-queue error/warning counts, and
   L5 by exercising the missing-debug-layer and non-keyed-mutex fallbacks on
   hardware that lacks them.
4. Add a forced poison-readback failure control if a negative GPU test is
   desired; the comparison mismatch path itself is already unit-tested.
5. For the live shared path rather than the probe: T-107 (literal zero-readback),
   broader formats/extents, frame-loop acquire/release and synchronization,
   and in-game validation beyond the RTX 5060 remain outstanding. T-104 does
   not change those scope limits.

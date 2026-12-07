# Independent review follow-up — T-106 live-shared harness

- Reviewer: Agent 10 (Security / Compatibility / Review)
- Date: 2026-12-07
- Reviewed: `5e01a62` (fault-injection fixes) and `6c092da` (evidence refresh)
- Prior review: `docs/reviews/2026-12-07-agent-10-live-shared-harness.md`
- Scope: `src/benchmark/live_shared_harness.cpp`,
  `src/include/vultra/benchmark/live_shared_harness.hpp`, the `--validation` /
  `--gpus` plumbing in `src/cli/main.cpp`, the helper progress/export changes in
  `src/translate/shader_probe.cpp` and `src/translate/live_render.cpp`,
  `tests/vultra_tests.cpp:2452-2489`, and the refreshed
  `docs/benchmarks/2026-12-07-live-shared-harness.{json,txt}`.

## Verdict

**Accepted as an experimental out-of-game harness.** No Critical or High finding
remains. H1 is closed: the harness now runs a real keyed-mutex timeout and a
valid cross-adapter LUID in addition to the invalid-input cases, and both fail
closed on all three GPUs. M2-M5 and L1/L2/L3/L6 are verified fixed.

M1 is only **partially** closed. The six input/LUID cases assert expected error
substrings, but the two new fault cases (`keyed-mutex-timeout`,
`cross-adapter-luid`) still pass on any helper failure, and the "case count"
check is tautological, so a skipped injection still yields `success=true`. That
is a test-strength residual (Medium), not a defect in the positive round trip;
it should be fixed before T-106 is described as complete runtime fault
injection.

Query-timeout and device-loss injection remain **out of scope** and are not
claimed. Literal zero-readback remains **T-107**; the harness still performs its
own test-only full-frame staging readback.

## Status of the prior findings

| ID | Status | Verification |
|----|--------|--------------|
| H1 (scope) | **Closed** | 8/8 cases on GPUs 0/1/2, including a held-key-0 timeout and a real other-adapter LUID. Docs state query/device-loss injection is out of scope and do not claim it. |
| M1 | **Partial (Medium residual)** | Specific errors asserted for null/missing capture, bad format, bad extent, null handle and wrong LUID. Timeout and cross-adapter pass `expected_error=nullptr`; `expected_cases` is derived from the same conditions as the pushes, so `case_count_ok` can never be false. |
| M2 | **Closed** | `--validation` reaches `RunLiveSharedHarness` and sets `VULTRA_LIVE_RENDER_VALIDATION=1`; JSON records `validation_requested`/`validation_enabled`. GPU 0 and GPU 2 validation runs: both true, exact checksum, 26 log lines, 0 VUID/ERROR. |
| M3 | **Closed for the requirement** | JSON `vulkan_gpu` matches the DXGI adapter on all three runs. The cross-adapter case uses a valid different adapter LUID: the GPU-0 log shows the helper selecting the RTX 3050, and the GPU-2 log shows it selecting the RTX 5060, then failing at import. The other LUID is not recorded in JSON (Low). |
| M4 | **Closed** | `LiveHelper::Load` requires `version() == 3`; the unit test still checks ABI 3. No fake ABI-4 DLL test was added (Low). |
| M5 | **Closed** | Observed `--help`: `--translation-live-shared uses one DXGI adapter index, default 0`. |
| L1 | **Closed** | `HandleGuard` closes the NT handle on every path; `ReleaseSync` is checked and included in `success`; `WAIT_ABANDONED` is treated as acquired. |
| L2 | **Closed** | The shared texture is cleared to (64,128,191,255) and the clear is completed before the helper call. The reference is a uniform (35,31,32,255) image, so a no-write helper cannot match the staging comparison. |
| L3 | **Closed for this follow-up** | The report unit test now covers `vulkan_gpu`, `validation_enabled` and `keyed_mutex_release_ok`; 70 tests pass. The test remains success-path-only (Low). |
| L6 | **Closed** | A relative `VULTRA_LIVE_RENDERER` now returns exit 2 with `VULTRA_LIVE_RENDERER must be an absolute path`. |

Unchanged Low findings from the prior review: L4 (only format 99 and width+1),
L5 (unchecked `width * height * 4`), L7 (no capture/reference hashes or timing in
the report), and the shallow success-only unit test.

## Evidence of runs

All commands were run from the repository root on 2026-12-07. The Release build
is at HEAD `6c092da` (which changes only the two evidence files) with build ID
`2026-12-07T23:51:06Z 6c092da7a1ba`; the implementation is the `5e01a62` code.

### Build, tests and CTest

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
.\build\bin\vultra_tests.exe
& "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" --test-dir .\build --output-on-failure
```

- Release build: 50 targets, warnings-as-errors, no warnings or errors.
- `vultra_tests`: **70 test(s), 0 failure(s)**.
- CTest: **1/1 passed**.

### Positive round trip

```powershell
foreach ($gpu in 0,1,2) {
  .\build\bin\vultra_bench.exe --translation-live-shared `
    --draw-capture-dir "$env:TEMP\vultra-20mtd-draw1-final" --gpus $gpu `
    --json "$env:TEMP\vultra-t106-followup-gpu$gpu.json"
}
```

| GPU | DXGI adapter | Helper-selected Vulkan GPU | LUID | Helper checksum | CPU checksum | Mismatched bytes / max delta | Cases | Exit |
|---:|---|---|---|---|---|---|---:|---:|
| 0 | NVIDIA GeForce RTX 5060 | NVIDIA GeForce RTX 5060 | `00000000000104DC` | `253801eb904e01153e44ac6396e10102` | same | 0 / 0 | 8/8 | 0 |
| 1 | NVIDIA GeForce RTX 3050 | NVIDIA GeForce RTX 3050 | `0000000000013D75` | `253801eb904e01153e44ac6396e10102` | same | 0 / 0 | 8/8 | 0 |
| 2 | AMD Radeon(TM) Graphics | AMD Radeon(TM) Graphics | `0000000000016617` | `253801eb904e01153e44ac6396e10102` | same | 0 / 0 | 8/8 | 0 |

Each run reported `outcome=validated`, `success=true`, `reference_match=true`,
`checksum_match=true`, `keyed_mutex_release_ok=true`, and the exact eight case
names: `null-capture`, `missing-capture`, `bad-format`, `bad-extent`,
`null-handle`, `wrong-luid`, `keyed-mutex-timeout`, `cross-adapter-luid`.

### Magenta mismatch control

The magenta capture returned helper checksum
`0a4179920aa445ddfc11de1171c3b61d` versus CPU
`253801eb904e01153e44ac6396e10102`, `mismatched_bytes=2073600`,
`max_delta=31`, `reference_match=false`, `success=false`, **exit 3**; all eight
negative/fault cases still passed. `rtv_after.bin` is byte-identical between the
normal and magenta captures (SHA-256
`17705F08385870D0BF6B251476E2948A08BE0223559858B43ECECE2BC93ED020`); only
`texture.bin` differs (`8667E718...` normal vs `708FC953...` magenta).

### Validation

GPU 0 and GPU 2 were run with `--validation` and a per-run
`VULTRA_LIVE_RENDER_LOG`. Both reported `validation_requested=true`,
`validation_enabled=true`, the exact checksum, and 8/8 cases. Each helper log
contained 26 lines and **0 VUID/ERROR** lines.

### Fault injection

- **Keyed-mutex timeout:** the harness acquires key 0 with a 0 ms timeout and
  holds it while the helper's Vulkan `vkQueueSubmit` uses a 5000 ms acquire
  timeout. The GPU-0 helper log shows the device created at 17:52:02.539 and the
  next helper call at 17:52:08.486 (about 5.95 s later); the JSON error is
  `Vulkan submit failed`, and the case is recorded as passed. The full run takes
  6.4-6.7 s, consistent with the 5 s acquire timeout inside the 6 s releaser
  window.
- **Cross-adapter LUID:** the GPU-0 log shows the helper selecting the RTX 3050
  for a handle created on the RTX 5060; GPU 2 selects the RTX 5060 for an AMD
  handle. Both fail at
  `vkGetMemoryWin32HandlePropertiesKHR failed (VkResult -3)` and are recorded as
  passed. This is a real different adapter, not an inverted/no-match LUID.
- **Other fail-closed paths:** a relative helper path returns exit 2 with the
  absolute-path error; `--gpus 3` (Microsoft Basic Render Driver) returns exit 3
  with `no usable Vulkan GPU matches the D3D11 adapter LUID`.

Query-timeout and device-loss injection were **not** exercised. They remain
documented as out of scope in `BENCHMARKS.md`, `TASKS.md`, `COMPATIBILITY.md`,
`HANDOFF.md`, `CHANGELOG.md`, the evidence txt, and the evidence JSON
(`query_timeout_injection=false`, `device_loss_injection=false`).

### Cleanup

`scripts/verify-cleanup.ps1` reported `cleanup-check=ok`
(`staged-proxies=0`, `game-processes=0`, `tracked-dxbc=0`, `temp-bgra=0`).
No new `.dxbc` or `.bgra` files were created under `%TEMP%` during these runs,
no game/benchmark processes remained, and `git status` was clean before this
review file was added. Pre-existing `%TEMP%` DXBC files from earlier work were
left untouched.

## Remaining findings

1. **M1 residual (Medium): fault cases still accept any failure and the count
   check is a tautology.** `RunNegativeCase` passes `expected_error=nullptr` for
   `keyed-mutex-timeout` and `cross-adapter-luid`
   (`live_shared_harness.cpp:511-513`, `:537-539`). `expected_cases` is computed
   from the same `luid != 0`, `timeout_case_ran` and `other_luid != 0`
   conditions that guard the pushes (`:546-549`), so `case_count_ok` is always
   true; if the key-0 acquisition or a second adapter is unavailable, the run
   can still report `success=true` with only 7 cases. Assert
   `"Vulkan submit failed"`/`"Vulkan fence wait failed"` and
   `"vkGetMemoryWin32HandlePropertiesKHR failed"`, require the timeout and
   cross-adapter cases to run (fail otherwise), and use a fixed expected count
   for a multi-adapter machine. The hard-coded `Z:\vultra-missing-capture` path
   is also still present.
2. **Low: cross-adapter provenance is not in JSON.** The report records the
   positive helper GPU and the generic error, but not the other adapter's
   name/LUID or the helper's selection for the negative call. Record
   `cross_adapter_luid`/`cross_adapter_gpu`, and skip software/remote adapters
   when choosing the other LUID.
3. **Low: validation environment is not restored.** `RunLiveSharedHarness` sets
   `VULTRA_LIVE_RENDER_VALIDATION=1` and never clears it; a subsequent
   in-process call with `validation=false` would inherit it. The one-shot CLI is
   unaffected. The D3D11 debug layer is still not enabled.
4. **Low (unchanged): L4/L5/L7.** Negative cases still use format 99 and
   width+1 only; the `width * height * 4` size is not overflow-checked; the
   report has no capture/reference hashes or timing. None block the experimental
   harness.
5. **Low (unchanged): test depth/ABI fake.** The JSON unit test remains
   success-only; add failure/default/round-trip cases and an ABI-4 fake-DLL
   rejection test.

## Scope and limitations

This is an out-of-game harness review. I did not run the in-game proxy or a game
process, and I did not inject query creation/timeout, shared-copy failure, or
device loss; those paths remain code-inspected only. The exact checksums and
timings are specific to this machine, the 20 Minutes Till Dawn capture, and the
current NVIDIA/AMD drivers. Literal zero-readback is not claimed; the 16-byte
gate readback and captured-resource host uploads remain T-107. No commit was
made; this review file is the only repository addition.

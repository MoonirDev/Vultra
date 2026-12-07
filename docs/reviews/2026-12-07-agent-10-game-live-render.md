# Agent 10 review — live in-process Vulkan draw replacement (T-098)

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Reviewed state: `bedd797` ("Clarify live renderer snapshot scope"). The
implementation is unchanged from `9c313bf` ("Render the captured draw live
in-process through Vulkan"); commits `20da010`/`bedd797` are documentation and
evidence-scope clarifications that landed while this review was running. I did
not modify any implementation file.

Verdict: **accept as experimental for the scoped one-draw live Vulkan snapshot
replay; no Critical or High finding.** The helper DLL is genuinely loaded into
the game process, its Vulkan replay output is used instead of the precomputed
file, the real `DrawIndexed` is skipped, and the magenta-texture control proves
the live pixels reach the next Present. This is **not** live D3D11 state
translation, not shared-texture/zero-copy interop, not a multi-frame path and
not a Vultra-presented frame. Medium findings M1–M3 should be fixed before this
is promoted beyond the experimental one-draw label.

## What I verified independently

### Build, tests and offline replay

```
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Configuration Release
  -> success (MSVC, /W4 /WX; vultra_live_render.dll rebuilt)

build\bin\vultra_tests.exe
  -> 65 test(s), 0 failure(s)

<VS>\...\CMake\bin\ctest.exe --test-dir build --output-on-failure -C Release
  -> 1/1 passed

build\bin\vultra_bench.exe --translation-draw-replay
  --draw-capture-dir %TEMP%\vultra-20mtd-draw1-final --validation --json ...
  -> outcome=game-draw-replayed
     rendered_checksum=0xd3bee66eb0f86325
     reference_checksum=0xd3bee66eb0f86325
     mismatched_pixels=0, max_delta=0
     validation_enabled=true, validation_note="validation layer enabled"
     vulkan_gpu="NVIDIA GeForce RTX 5060"
```

The offline checksum is exactly the archived `0xd3bee66eb0f86325`. A separate
`--draw-replay-perturb-texture` run produced `0x7da76a5755f46b25`, all 2,073,600
pixels different, max delta 31 — the same value claimed for the live magenta
control.

### Code path

- `src/translate/live_render.cpp:16-38` exports `VultraLiveRender`. It validates
  the three caller pointers, calls `RenderCapturedDrawPixels`, checks the
  caller-owned buffer size before `memcpy`, and writes `written` only after the
  render succeeds. The proxy passes an 8,294,400-byte `std::vector` buffer; no
  CRT object crosses the boundary.
- `src/translate/device_wrapper.hpp:1793-1887` loads the helper with
  `LoadLibraryW` from `VULTRA_LIVE_RENDERER` (or next to the proxy as a
  fallback), resolves `VultraLiveRender` once, calls it with the capture
  directory and the caller buffer, and logs
  `live-render-checksum=0x%016llx size=%llu`.
- `device_wrapper.hpp:1889-1991` accepts the live pixels only if the helper
  returns success and `written == width*height*4`; otherwise it leaves the
  precomputed `state.pixels` as the source and logs `live-render-fallback`.
  On success it maps a CPU-write staging texture, copies rows with
  `mapped.RowPitch`, unmaps, `CopyResource`s into the bound RTV, and logs
  `replace-upload`. `HookDrawIndexed` (`:1470-1484`) logs `replace-skip` and
  returns before the real `g_draw_indexed`.
- `src/translate/shader_probe.cpp:2324-2356` is the shared Vulkan path. It uses
  `LoadCapturedDraw` (`:755-984`), `RenderCapturedDrawVulkan` (`:986-1515`), the
  hand-written Unity sprite SPIR-V, and starts from the captured `rtv_before`.
  It does **not** read the game's current bound VB/IB/texture/UBOs/RTV; the
  snapshot wording added by `bedd797` is accurate.
- `CMakeLists.txt:247-253` builds `vultra_live_render` as a shared library with
  `/W4 /WX`, dynamic CRT, and the `vultra_core` static library. The proxy is
  static CRT; only bytes cross. `dumpbin /dependents` shows the dynamic CRT
  dependencies (see L6).

Lifecycle/threading: `RenderLiveDraw` is called synchronously from the D3D11
immediate-context thread while the staging texture is mapped; a process-global
`LiveRendererState` mutex serializes helper calls. The helper loads the DLL
once (`live.attempted`), keeps the module loaded for process lifetime, and
creates/destroys its Vulkan loader, instance, device and resources inside each
`RenderCapturedDrawPixels` call (local RAII objects; fence wait before readback
and destruction). There is no asynchronous/zero-copy path and no thread pool.

### Live normal run

I staged `vultra_d3d11_proxy.dll`/`vultra_dxgi_proxy.dll` as `d3d11.dll`/
`dxgi.dll` in the 20 Minutes Till Dawn directory, set
`VULTRA_LIVE_RENDER=1`, `VULTRA_LIVE_RENDERER=<build>\vultra_live_render.dll`,
`VULTRA_DRAW_REPLACE_DIR=%TEMP%\vultra-20mtd-draw1-final`,
`VULTRA_DRAW_REPLACE_INDEX=1`, `VULTRA_DXBC_CAPTURE_DIR=<temp>` and
`VULTRA_DRAW_CAPTURE=<draw log>`, then ran the game for 12 s. The draw log
contains:

```
index=1 type=DrawIndexed count=6 start=6 base=768 instances=1 \
  vs=0x6ac4a20eccdabf3f ps=0x376df559ebf1cde2 ... viewport=0,0,1920x1080
live-render-checksum=0xd3bee66eb0f86325 size=8294400
replace-upload
replace-skip
```

There is no `live-render-fallback` or `replace-load-failed` line in this run,
and the live checksum is present.
A `Get-Process MinutesTillDawn | Select-Object -Expand Modules` snapshot during
a live run showed `vultra_live_render.dll` loaded from
`build\bin\vultra_live_render.dll` (the Vulkan loader is transient because the
helper creates and destroys its loader/instance/device per call). I did not
retain a live `vulkan-1.dll` module snapshot; the in-process Vulkan
instance/device creation is established by the exported code path
(`VultraLiveRender` -> `RenderCapturedDrawPixels` -> `RenderCapturedDrawVulkan`)
and by the 323 ms direct call below, not by a persistent loader module.

### Direct helper ABI test

In a separate PowerShell process I loaded the DLL with `LoadLibraryW`,
resolved `VultraLiveRender` with `GetProcAddress`, and called it with an
8,294,400-byte caller-owned buffer:

```
ok=1 written=8294400 ms=323 error=''
fnv1a=0xd3bee66eb0f86325
bad_ok=0 written=0 error='manifest.txt is missing'
smallbuf_ok=0 error='live-render output buffer is too small'
```

This confirms the export, the caller-owned buffer contract, the size guard and
the error path independently of the proxy.

### Magenta-texture live control (the diagnostic test)

I copied the capture to a reviewer-only temp directory and overwrote the 4×4
`texture.bin` with RGBA magenta, leaving `rtv_after.bin` unchanged. The live run
logged:

```
live-render-checksum=0x7da76a5755f46b25 size=8294400
replace-upload
replace-skip
```

The next Present sampled:

| Sample | Normal live | Magenta-texture live |
|---|---|---|
| (10,10) | 35,31,32 | 35,0,32 |
| (100,500) | 35,31,32 | 35,0,32 |
| (10,1070) | 35,31,32 | 35,0,32 |
| (960,540) | 35,31,32 | 35,0,32 |

My normal/magenta raw Present pair differed in **2,086,010** channel bytes,
max channel delta **32**; the evidence's 2,074,176/max 31 is the same
diagnostic with a different spinner phase (the extra ~11.8k bytes and +1 max
are consistent with the spinner; the max-delta byte in my pair is at pixel
(835,461), in the spinner region, not the uniform live image). Because the precomputed
`rtv_after.bin` in the magenta copy is still the unmodified image, a fallback
would have produced normal samples; the magenta Present proves the live output,
not the precomputed file, reached the frame.

### Fallback and dependency tests

- Missing helper (`VULTRA_LIVE_RENDERER` pointing at a nonexistent path):
  `live-render-load-failed`, `live-render-fallback`, `replace-upload`,
  `replace-skip`; no `live-render-checksum`; normal Present. The fallback is
  safe but is not live (see M2).
- Capture copy without `rtv_after.bin`: `replace-load-failed`; the real draw
  ran; no live attempt. The live path is still gated on the precomputed
  reference file (see L1).

### Cleanup

The game directory after the runs contained only the game files (no
`d3d11.dll`, `dxgi.dll` or `vultra_live_render.dll`). `scripts/verify-cleanup.ps1`
reported `cleanup-check=ok`, `staged-proxies=0`, `game-processes=0`,
`tracked-dxbc=0`, `temp-bgra=0`. My reviewer raw Present files were in `%TEMP%`
and were deleted; no raw/DXBC was committed. See M3 for a false-negative path
in the cleanup script that I reproduced before deleting my files.

## Findings

### Critical

None.

### High

None. The core claim — helper loaded in the game process, Vulkan replay output
used, real draw skipped, live pixels reaching Present — is independently
reproduced.

### Medium

**M1 — No in-process correctness gate before the real draw is skipped.**
`ReplaceCurrentRenderTarget` (`device_wrapper.hpp:1951-1979`) switches to
`live_pixels` whenever `RenderLiveDraw` returns success and then sets `ok` from
the upload/`GetDeviceRemovedReason`; it never compares the live pixels with
`state.pixels` (`rtv_after.bin`) or with an expected checksum.
`RenderCapturedDrawPixels` (`shader_probe.cpp:2347-2355`) does not compare
either; only the offline `RunCapturedDrawReplay` does. The helper selects the
first usable Vulkan GPU (`shader_probe.cpp:1006-1018`), which is not tied to the
game's D3D11 adapter. On this RTX 5060 the checksum happens to match the offline
replay exactly, but on another GPU/driver a successful render with different
pixels would still be uploaded and the real draw skipped, with no fallback.
This violates the project's "measurable correctness check" rule for a
replacement path. Recommendation: compare the live FNV/pixel result to
`rtv_after` (or a captured expected checksum) before `replace-upload`; on
mismatch log `live-render-mismatch` and fall back to the real draw; also log the
Vulkan GPU name. Severity would be High if this were promoted beyond
experimental.

**M2 — Precomputed fallback can masquerade as a live replacement.**
On any helper load/render failure, `device_wrapper.hpp:1956` logs
`live-render-fallback` but then uploads `state.pixels` and logs
`replace-upload`/`replace-skip` (`:1979`). The normal Present is
non-diagnostic. I reproduced this with a missing helper path: the log contained
`live-render-load-failed`, `live-render-fallback`, `replace-upload`,
`replace-skip` and **no** `live-render-checksum`, while the Present was normal.
The archived evidence does include `live-render-checksum`, so its specific claim
is supported; however, the docs/JSON should state that `live-render-checksum` is
the mandatory live-success marker and that `live-render-fallback` (or a missing
checksum) means the run is **not** live. A future run that only checks
`replace-upload`/`replace-skip` could falsely claim live replacement.
Recommendation: emit one `live-render-status=ok|fallback` marker and make the
docs/evidence assert it; treat any fallback as a failed live test.

**M3 — Cleanup verification has a false-negative path and does not check the
helper DLL.**
`scripts/verify-cleanup.ps1:68-74` counts only `*.bgra` files whose name is
`vultra-*.bgra` or whose directory matches `\vultra-`. I left
`%TEMP%\agent10-live.bgra` (8,294,400 bytes) in place and the script still
printed `cleanup-check=ok`, `temp-bgra=0`. The script also checks only
`d3d11.dll`/`dxgi.dll` for staged proxies (`:30-51`), not
`vultra_live_render.dll`; I confirmed the helper was not in the game directory
manually, but the script would not catch it if it were. Recommendation: scan a
dedicated per-run temp directory (or every `*.bgra` created/modified during the
run), add `vultra_live_render.dll` to the staged check, and/or have
`run-with-proxies.ps1` normalize the raw path to a `vultra-*` name and pass it
to the checker.

### Low

**L1 — The live path is still coupled to the precomputed `rtv_after.bin`.**
`EnsureReplacementLoaded` requires `rtv_after.bin`
(`device_wrapper.hpp:1744`), and the shared `LoadCapturedDraw` also requires it
(`shader_probe.cpp:921`). Removing it from a capture copy made the live run log
`replace-load-failed` and execute the real draw. The successful run does not
upload the precomputed file, but the live helper cannot render from the live
inputs alone. Recommendation: allow a live-only load without `rtv_after.bin`,
or document that the full capture (including the offline reference) is
required. Low because the documented workflow uses the full capture.

**L2 — Helper error paths are not fully hardened at the C ABI / Vulkan cleanup.**
`VultraLiveRender` has no catch-all; `RenderCapturedDrawPixels` uses
`std::vector`, `std::filesystem` and `std::ifstream`, and its `ReadFile`
(`shader_probe.cpp:56-61`) has no size cap. A malformed or huge capture can
throw `bad_alloc`/`length_error` across the DLL boundary (the proxy's 64 MB cap
applies only to its own `rtv_after.bin` read). Several early returns in
`RenderCapturedDrawVulkan` after images/buffers/shader modules are created (for
example `vkCreateSampler` at `shader_probe.cpp:1129`, or the buffer-creation
check at `:1087`) do not run `cleanup()`, leaking Vulkan objects on the error
path. Recommendation: catch-all at the export, cap every capture file size, and
use one RAII cleanup for all Vulkan objects; test malformed captures. Low for
an experimental tool, but relevant because the helper runs inside a third-party
game process.

**L3 — Live-call latency is not recorded; measured ~323 ms.**
The direct ABI test's first call took 323 ms (Vulkan loader/instance/device,
file I/O, render, readback, teardown), and the helper creates/destroys the device
on every call. The proxy calls it synchronously while the D3D11 staging texture is
mapped, so the render thread blocks for that duration. The docs call this a
one-draw diagnostic, but BENCHMARKS does not record the latency or mark it
untested. Recommendation: record the diagnostic latency or explicitly mark it
untested; do not present this as frame-loop performance.

**L4 — Snapshot wording is not propagated to every doc; T-098 is duplicated in
the backlog.**
README, ARCHITECTURE, BENCHMARKS, K-050 and the live JSON/txt now explicitly say
"captured snapshot; does not read current game state" (commits `20da010`/
`bedd797`). `PROJECT_STATE.md:139`, `TASKS.md:88`, `DECISIONS.md` ADR-042,
`COMPATIBILITY.md:46`, `CHANGELOG.md:183-190` and `HANDOFF.md:257-267` still say
"renders the captured draw live" without the snapshot/current-state sentence;
they are not false, but they are inconsistent. `TASKS.md` also lists T-098 in
the completed table (`:88`) and again in the backlog (`:116`) as "live in-process
Vulkan replacement / shared-texture interop"; the shared-texture work is T-101
(`:118`). Recommendation: propagate the exact snapshot wording and remove or
rename the duplicate backlog row.

**L5 — Evidence provenance is manual; the timestamp is the build time and
exact hashes/counts are not reproducible from the repository.**
The live JSON is hand-authored (the `tool` string appears only in the JSON; no
generator exists in the repo), `timestamp` equals the build timestamp
`2026-12-07T20:19:18Z` rather than the actual run time, and the raw Present/log
files are not archived. The exact `present_sha256` values and the 2,074,176
count therefore cannot be re-derived from the tree. My re-run reproduced the
diagnostic facts (normal `0xd3bee66eb0f86325`, magenta `0x7da76a5755f46b25`,
samples `(35,31,32)`/`(35,0,32)`, 2,086,010 bytes/max 32). Recommendation:
archive the draw log and raw Presents externally or include a machine-generated
summary, and record the actual run time; label exact counts as run-specific.

**L6 — Helper deployment/security is dev-only but not self-contained.**
`dumpbin /dependents` shows `MSVCP140.dll`, `VCRUNTIME140.dll` and
`VCRUNTIME140_1.dll`; the helper uses the dynamic CRT while the proxy is static
(documented in K-050/ADR-042). If the game process lacks the VC++ runtime,
`LoadLibraryW` fails and the proxy falls back to the precomputed file (M2). The
helper is loaded from an environment path; a relative path or the auto-locate
next to the proxy (game directory) is accepted, and there is no signature or
allowlist check. The one-time load is sticky; the module is never
`FreeLibrary`d; a failed `GetProcAddress` leaves it loaded. Recommendation:
for promotion, require an absolute path, document the VC++ runtime dependency,
decide on module lifetime, and consider an allowlist/signature. Low because the
feature is opt-in, developer-only and falls back safely.

**L7 — No automated test covers the new export or the live load/fallback.**
The 65 tests cover the offline replay parser/report and the proxy exports, but
`tests/vultra_tests.cpp` has no test for `VultraLiveRender`, the caller-buffer
ABI, the live load, or the missing-helper fallback. T-099 already lists
automated replacement-loader/fallback tests. My direct ABI and fallback tests
were manual. Recommendation: add a direct helper test (valid capture, bad path,
small buffer) and a missing-helper fallback test; use a stub if CI has no GPU.

**L8 — Minor configuration/robustness issues.**
`LiveRenderEnabled` and `ReplacementControlEnabled` accept any value whose first
character is `1` (e.g. `"10"`); `live.attempted` prevents a retry after a
transient load failure; the proxy logs only `live-render-failed` and discards
the helper's error text; `RenderCapturedDrawPixels` hardcodes validation off and
does not report the GPU name. Recommendation: parse exactly `"1"`, log the
helper error text, and include GPU/validation in the live marker. Low.

## Honesty and scope assessment

The evidence supports exactly this claim: **one captured 20 Minutes Till Dawn
immediate-context `DrawIndexed` was re-rendered on a Vulkan device created
inside the game process; the resulting pixels were read back to the CPU,
uploaded through a D3D11 staging texture into the bound RTV, and the real draw
was skipped; a magenta-texture capture variant changed the next Present.**

It does **not** support: live D3D11 state translation; use of the game's
currently bound VB/IB/UBOs/texture/RTV; shared-texture/zero-copy interop;
multi-frame operation; or a Vultra-presented frame. The helper uses the captured
snapshot and hard-coded Unity SPIR-V. The magenta control changes the archived
`texture.bin`, not the game's current texture, so it proves the archived
snapshot is sampled live, not that current game state is translated. The normal
Present is non-diagnostic; the magenta control is the diagnostic. The updated
GOAL_STATUS (`docs/GOAL_STATUS.md`) explicitly says no Goal.md item is claimed
complete because of the experimental one-draw work; I found no overclaim of
Goal.md completion. The remaining doc inconsistency is L4.

The current evidence also contains an internal limitation worth stating
plainly: the live path still requires the precomputed `rtv_after.bin` to exist
and be loadable (L1), and it does not check its live output against that
reference before skipping the real draw (M1). Those are the two things that
most limit the "live replacement" claim beyond the already-documented
snapshot/one-draw scope.

## Acceptance recommendation

**Accept T-098 as experimental for the scoped one-draw live Vulkan snapshot
replay, no Critical/High.** The helper is genuinely live in the game process,
the precomputed pixels are not uploaded on the successful path, and the magenta
control proves the live output reaches Present.

Do not promote it to a general live replacement, shared-texture path or
multi-frame path. Before promotion, fix M1 (runtime correctness gate), M2
(explicit live/fallback status) and M3 (cleanup verification). L1–L8 can be
tracked as follow-ups; L1 and M1 are the most important architectural limits.
T-100 can record this as a conditional experimental acceptance.

## Commands run (summary)

```
scripts\build.ps1 -Configuration Release
build\bin\vultra_tests.exe
<VS>\...\CMake\bin\ctest.exe --test-dir build --output-on-failure -C Release
build\bin\vultra_bench.exe --translation-draw-replay --draw-capture-dir %TEMP%\vultra-20mtd-draw1-final --validation --json ...
build\bin\vultra_bench.exe --translation-draw-replay --draw-capture-dir %TEMP%\vultra-20mtd-draw1-final --draw-replay-perturb-texture --json ...
scripts\run-with-proxies.ps1 -GameDir G:\SteamLibrary\steamapps\common\20MinuteTillDawn -Exe MinutesTillDawn.exe -Seconds 12
  (normal, magenta-texture copy, missing-helper fallback, no-rtv_after copy)
scripts\verify-cleanup.ps1
```

My reviewer-created raw Presents, draw logs, temporary magenta/no-after capture
copies and DXBC capture directory were external under `%TEMP%` and were deleted
after the checks; the canonical `vultra-20mtd-draw1-final` capture remains
external and untracked. No raw/DXBC is tracked. The helper DLL was never copied
into the game directory.

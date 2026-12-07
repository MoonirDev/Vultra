# Agent 10 review — in-process D3D11 draw replacement and next-Present comparison (T-092)

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Reviewed state: final HEAD `c34f838` (docs/evidence) with code from `0151a02`;
the review started on `5962ae8` and the repository was updated underneath it
(see "Revision note").
Verdict: **accept as experimental for the scoped one-draw precomputed-output
substitution**, with one High evidence-interpretation finding and several
Medium robustness/cleanup findings. No Critical defect. The in-process upload,
skip and control are genuine; the normal next-Present comparison is
non-diagnostic by construction. This is not live in-game Vulkan, not D3D11
state translation and not general game compatibility.

## Revision note

When this review began, HEAD was `5962ae8` and the archived evidence reported
reference-vs-reference 32,484 bytes and replacement-vs-reference 78/378 bytes.
While I was inspecting the code, commits `8cc40e6`, `0151a02` and `c34f838`
landed: the replacement path gained an RTV-format check, a draw-signature check
(index count/start/base vertex plus VS/PS DXBC hashes), a `VULTRA_DXBC_CAPTURE_DIR`
requirement, and refreshed evidence (references 25,713 bytes; replacement
24,933/780 bytes; control 6,220,800 bytes). My early captures used the
pre-signature binary; the final captures and the findings below use the final
code. I did not modify any implementation file. The old 32,484/78/378 statistics
are superseded and are not robust (see H1).

## What I verified independently

### Code path

`src/translate/device_wrapper.hpp`:

- `HookDrawIndexed` (`:1469-1483`) logs the ordinal, then requires
  `ReplacementConfigured()` (both `VULTRA_DRAW_REPLACE_DIR` and
  `VULTRA_DRAW_REPLACE_INDEX`), ordinal equality,
  `ReplacementMatchesDraw(...)` and `ReplaceCurrentRenderTarget(...)`. Only if
  all succeed does it write `replace-skip` and return without calling the real
  `ID3D11DeviceContext::DrawIndexed`. On any false result it falls through to the
  full-capture path and the real draw. `HookDraw` (`:1485`) no longer replaces
  non-indexed draws.
- `EnsureReplacementLoaded` (`:1663-1716`) reads `manifest.txt`, parses
  `rtv_width`, `rtv_height`, `rtv_format`, `index_count`, `start_index`,
  `base_vertex`, `type=DrawIndexed` and the `vs`/`ps` hashes, accepts formats 28
  and 29, reads `rtv_after.bin`, and requires exactly `width*height*4` bytes.
- `ReplacementMatchesDraw` (`:1718-1747`) compares index count/start/base vertex,
  gets the currently bound VS/PS, requires their hashes to be recorded and equal
  to the manifest; it logs `replace-load-failed`, `replace-args-mismatch`,
  `replace-hash-missing` or `replace-hash-mismatch` and falls back.
- `ReplaceCurrentRenderTarget` (`:1749-1816`) reads the currently bound RTV 0,
  validates the RTV format against the manifest format, validates the texture is
  1920x1080, single-sample, `D3D11_USAGE_DEFAULT` and in the R8G8B8A8
  TYPELESS/UNORM/SRGB family, creates a CPU-write staging texture with the same
  description, maps it, copies each source row with `mapped.RowPitch` (or writes
  magenta in control mode), unmaps, `CopyResource`s into the bound texture, logs
  `replace-upload`/`replace-control`, and releases the RTV, resource, texture,
  device and staging references.
- `InstallDrawHooks` (`:1818-1836`) returns immediately for anything that is not
  `D3D11_DEVICE_CONTEXT_IMMEDIATE`; `VultraDevice::CreateDeferredContext`
  (`:2024-2029`) forwards without instrumentation; `GetImmediateContext`
  (`:2087-2089`) is the only place that installs draw hooks. The deferred
  capture/staging functions have no callers. H1 from the T-091 review remains
  fixed, and the replacement path does not reintroduce deferred/context-vtable
  handling.

I also confirmed the readback/`rtv_after.bin` layout: `PrepareTextureReadback`
and `ReadTextureReadback` copy raw resource bytes row-by-row using the recorded
format, so the replacement's byte copy for an RGBA8/TYPELESS target is the same
layout that was captured.

### Build and tests

```
scripts/build.ps1 -Configuration Release        -> success (/W4 /WX)
build\bin\vultra_tests.exe                      -> 65 test(s), 0 failure(s)
ctest --test-dir build -C Release               -> 1/1 passed
```

The 65 tests include the T-091 parser rejection test; there is no automated test
for the replacement upload (see L1).

### Markers and fallback

I ran the game through the staged proxies on the final binary. Draw-log excerpts:

- reference: `install immediate`, `index=1 ...`, no `replace-*`;
- replacement: `replace-upload`, `replace-skip` after `index=1`;
- control (`VULTRA_DRAW_REPLACE_CONTROL=1`): `replace-control`, `replace-skip`;
- deliberately truncated `rtv_after.bin` (100 bytes): `replace-load-failed`, no
  `replace-skip`, and the real draw ran.

The replacement run requires `VULTRA_DXBC_CAPTURE_DIR`; without it the signature
check fails closed with `replace-hash-missing` because shader hashes are only
recorded when that variable is set. The refreshed docs now state this. The
failure mode is safe (no skip), but the documentation requirement is essential;
see L2.

### Reviewer-only distinct-image probe (the strongest normal-path test)

The archived normal Present is degenerate: `rtv_after.bin` is a uniform
`(35,31,32,255)` image, and the game's own draw produces the same uniform image.
To test the normal branch rather than the hard-coded magenta control, I copied
the capture directory to a reviewer-only temp directory and replaced
`rtv_after.bin` with a valid 1920x1080 image whose top half is `(0,255,255)` and
bottom half is `(255,0,255)`, leaving the manifest unchanged. The run logged
`replace-upload`/`replace-skip`; the first Present reproduced the image in the
replaced region exactly: top-left and top-right samples `0,255,255`, bottom
samples `255,0,255`, with 99.5% of pixels matching those two values (the
remainder is the game's centered spinner). This proves the **normal** code branch reads the file bytes, preserves
row order and R/B order, copies into the bound RTV and reaches the Presented
frame. It also proves the replacement is not limited to the control branch.
This probe is not archived evidence; it is a review test in temp only.

### Offline replay provenance

`vultra_bench --translation-draw-replay --validation --draw-capture-dir
%TEMP%\vultra-20mtd-draw1-final` on the final build reported:

```
outcome=game-draw-replayed
reference_checksum=0xd3bee66eb0f86325
rendered_checksum =0xd3bee66eb0f86325
max_delta=0
mismatched_pixels=0
validation_enabled=true
```

This confirms the `rtv_after.bin` used by the replacement is the validated
Vulkan replay result, not an arbitrary game frame. It does not make the
in-process mode live Vulkan: the game process loads only D3D11/DXGI bytes from
disk; no Vulkan device or shared texture exists in the game process.

### Cleanup

Final `scripts/verify-cleanup.ps1` reported:

```
cleanup-check=ok
  staged-proxies=0
  game-processes=0
  tracked-dxbc=0
  temp-bgra=0
```

At one intermediate check (during a concurrent run by another session) the
script found the current proxy DLLs staged in the 20MTD directory and failed; the
files were removed by the time of my final check. The final state is clean. The
script's temp-BGRA check is weaker than its output implies; see M4.

### First-Present content analysis

I decoded the raw 1920x1080 RGBA8 frames. All reference and normal-replacement
frames are 99.55-99.62% the uniform `(35,31,32,255)` value from `rtv_after.bin`. The only non-base pixels are
a centered box approximately `(814,460)-(1105,619)` (about 290x158), the game's
loading/spinner overlay drawn after the replaced draw. For every comparison I
made (reference/reference, reference/replacement, replacement/replacement), all
differing pixels were confined to that box. The replaced full-screen fade region
was byte-identical across all runs. This is the central evidence point: the
reported byte-difference statistics measure the spinner phase, not the replaced
draw.

My final-binary captures:

| Comparison | Bytes differing | Max channel delta |
|---|---:|---:|
| ref2 vs ref3 | 1,221 | 1 |
| ref3 vs repl3 | 28,677 | 1 |
| ref3 vs control2 | 6,220,800 | 223 |
| ref2 vs repl1 (pre-signature binary) | 1,356 | 1 |
| ref2 vs repl2 (pre-signature binary) | 2,991 | 1 |
| repl1 vs repl2 (pre-signature binary) | 4,347 | 1 |
| ref1 vs ref2 (pre-signature binary) | 1,101 | 1 |

The control reproduces the archived 6,220,800 bytes/223 delta exactly, which is
strong evidence the upload and Present path are deterministic. The normal-run
numbers are not stable: 1,101 to 28,677 bytes depending on spinner phase. The
refreshed evidence's 25,713/24,933/780 is honest as "phase variation", but it is
not a replacement proof.

## Findings

### High

**H1 — the normal next-Present comparison does not distinguish replacement from
the game drawing normally.** `rtv_after.bin` is the byte-exact replay of the same
draw (T-091 `max_delta=0`, zero mismatched pixels), and the game's own draw
produces the same uniform `(35,31,32)` background. All run-to-run differences in
every comparison I ran are confined to the centered post-draw spinner, not the
replaced draw. Therefore:

- the archived/refreshed normal-run byte counts (78/378 or 780/24,933) are
  spinner-phase measurements; they would look the same if the draw ran normally;
- the earlier "two replacements are closer than two references" statement was an
  artifact of phase matching and is not reproducible (I measured ref-ref 1,101
  and repl-ref 28,677);
- the only archived next-Present evidence that proves the upload reaches the
  Present is the magenta control, which changes all 2,073,600 pixels (3 channels
  = 6,220,800 bytes). My distinct-image probe confirms the normal file path.

The returned evidence now says "within the observed phase variation" and no
longer claims the normal replacement is closer than references, which is a real
improvement. It still does not say explicitly that the normal comparison is
non-diagnostic, and a reader can still read the 780-byte result as proof. Required
change: state in the `.txt`, `BENCHMARKS.md` and K-049 that the replaced draw is
byte-identical to the game's own draw, that residual differences are the
post-draw spinner, and that the control (plus a distinct-file probe such as the
one above) is the actual in-process evidence. Do not use the normal-run byte
count as proof of substitution. This is an evidence-claim severity, not a code
defect: the markers, control and probe do prove the mechanism.

### Medium

**M1 — `CopyResource` copies the entire resource, but only the bound RTV's view
is validated.** `ReplaceCurrentRenderTarget` checks the view format and texture
width/height/sample count, but not `rtv_desc.ViewDimension ==
D3D11_RTV_DIMENSION_TEXTURE2D`, `rtv_desc.Texture2D.MipSlice == 0`,
`desc.ArraySize == 1` or `desc.MipLevels == 1` (`device_wrapper.hpp:1755-1773`,
`:1806`). If a game binds an array slice or a mip view, or the target has mips,
`CopyResource` writes every slice/mip from a staging texture whose only mip 0 is
initialized, then the draw is skipped. That is a silent wrong-target/corruption
path. The 20MTD target is 1 mip/1 array/full Texture2D, so the archived result is
unaffected. Required: validate the view/subresource and use
`CopySubresourceRegion` with the RTV's mip/slice, or reject anything that is not
a single-mip, single-array full Texture2D view.

**M2 — multiple render targets are not rejected.** `OMGetRenderTargets(1, ...)`
(`:1753`) retrieves only slot 0. If the draw has more than one RTV, the
replacement writes slot 0, skips the draw and leaves the other targets stale.
The capture also records only one RTV. Required: query the RTV count and require
exactly one, or capture/replace every target; document the limitation until then.

**M3 — the full-target write is not tied to the captured viewport/scissor.**
The code always writes the whole 1920x1080 texture, but `ReplacementMatchesDraw`
compares only index args and shader hashes; the manifest's viewport/scissor are
not parsed or compared. A draw with the same shaders/args but a sub-rect viewport
would have the entire target overwritten. The captured draw is full-target
(viewport 0,0,1920x1080), so the evidence is safe, but the code does not enforce
the "full-target" scope it claims. Required: parse and require the captured
full-target viewport/scissor, or restrict the upload to the captured viewport.

**M4 — cleanup verification is weaker than the reported `temp-bgra=0`.**
`scripts/verify-cleanup.ps1:57-62` checks only `Get-ChildItem $env:TEMP -Filter
'*.bgra'` (non-recursive, top level), and
`scripts/run-with-proxies.ps1:75-77` automatically passes `-SkipTempBgra`
whenever `VULTRA_PROXY_CAPTURE_RAW` is set, i.e. on exactly the runs that create
a raw. My reviewer raws in `%TEMP%\agent10-t092` were invisible to the script.
A raw in a subdirectory, or any second `.bgra`, would also be missed. Required:
check recursively and exclude only the explicitly expected raw path (or verify
its hash), rather than disabling the whole check. Also verify staged proxies by
origin/hash even when they come from an older build.

### Low

- **L1 — no automated test for the replacement path.** The 65 tests cover the
  offline replay and parser, not `EnsureReplacementLoaded`/signature matching or
  the fallback. Add a unit test for the manifest/arg/hash rejection paths and,
  where practical, a fake-context staging test.
- **L2 — invalid `VULTRA_DRAW_REPLACE_INDEX` silently becomes ordinal 0.**
  `ReplacementConfigured` only checks presence and `ReplacementIndex` uses
  `wcstoul` without an end-pointer check (`:1644-1655`). A typo targets the wrong
  draw; the signature check usually saves it, but it should fail loudly.
- **L3 — the draw signature is partial.** Index count/start/base and VS/PS hashes
  are checked; topology, input layout, viewport, blend, depth and RTV content are
  not. Two draws with the same shaders/args in different state could be
  substituted. Extend the signature or document the assumption.
- **L4 — `type=DrawIndexed` is a substring match** (`:1693`); it would also accept
  a manifest containing `type=DrawIndexedInstanced`. Use an exact line/token
  match.
- **L5 — `CopyResource` has no HRESULT and no device-removed check.** If the copy
  fails (e.g. device removal), `ok` remains true, `replace-upload` is logged and
  the draw is skipped. Check `GetDeviceRemovedReason` or use a query/event after
  the copy; otherwise the "upload succeeded" marker is not a guarantee.
- **L6 — a failed load is sticky.** `EnsureReplacementLoaded` sets
  `attempted = true` before parsing (`:1665-1666`), so a transient file error
  disables replacement for the process. Retry on the next matching ordinal or set
  `attempted` only on success.
- **L7 — raw capture extension/metadata.** The gate accepts RGBA8 and BGRA8
  (`swapchain_wrapper.hpp:302-303`), but the raw is still named `.bgra` and the
  comparison script compares raw bytes without a format field. The RGBA8
  addition does not invalidate existing BGRA8 behavior (the condition is a pure
  OR; the 4-byte row size and raw length are unchanged), but record the format
  in the filename/JSON and reject cross-format comparisons.
- **L8 — "first Presented backbuffer" is captured before `Present`.** The raw is
  read from the current backbuffer before `real_->Present` (`swapchain_wrapper.hpp:107-124`,
  `:247-348`). If Present fails or occludes, the frame was not actually
  presented. Say "first Present-call backbuffer" or only retain the raw after a
  successful Present.
- **L9 — the docs call the frame a "menu" / "startup fade".** The first Present
  is a uniform fade `(35,31,32)` plus a centered spinner; the fade is static, and
  the spinner is the only animated element. This matters for interpreting the
  byte counts. Refine the wording in the `.txt`, BENCHMARKS and K-049.
- **L10 — archived raw SHA-256 values are not re-verifiable from the repo.** The
  raw files are external and were deleted; the JSON records output hashes but not
  the raw paths/format. The control delta reproduces exactly, but the normal
  hashes cannot be checked. Add a small manifest with raw path, format, size and
  SHA-256, or archive the comparison inputs outside git and document their
  location.
- **L11 — shader-hash map entries are never erased.** `LookupShaderHash` keys by
  shader pointer; if a shader is released and a new one is allocated at the same
  address, the old hash could be returned. Low risk for a one-shot menu draw;
  erase on release or key by a stable identity.
- **L12 — blocking file I/O and an 8.3 MB allocation on the render thread.** The
  first matching draw loads the manifest and `rtv_after.bin` and writes log lines
  with open/close per call. This is a diagnostic path, but it can hitch a frame;
  document it or preload before the first draw.
- **L13 — the cleanup script's staged-proxy check is build-specific.** It hashes
  only the current `build\bin` proxies; a stale proxy from a previous build
  staged in the game directory would not be flagged. Scan by name/size/signature
  or record the staged hashes.

## Alternative explanations considered

- **"The game silently drew normally."** The markers `replace-upload` and
  `replace-skip` show the draw hook returned before the real `DrawIndexed`; the
  bad-capture run shows the fallback marker and the real draw. The control and my
  distinct-image probe show the uploaded pixels at the Present. This alternative
  is ruled out for the tested run.
- **"The upload wrote somewhere else."** The distinct-image probe shows the
  pixels in the Presented backbuffer, so the copy reached the target that is
  presented. The full-resource/mip/array gap remains for untested targets (M1).
- **"The normal replacement was never visible because it matched the game."**
  Correct: the background matches by construction. That is why the normal
  comparison cannot prove the substitution (H1), not evidence that it failed.
- **"The control is a different code path."** The control shares the manifest
  load, target validation, staging creation, Map/Unmap, CopyResource, marker and
  skip with the normal branch; only the row contents differ. The distinct-image
  probe exercises the normal `memcpy` branch. This alternative does not explain
  the control result.
- **"The first-Present variance invalidates the run."** It invalidates the
  byte-count comparison (H1), not the control or the markers. The spinner is
  drawn after the replaced draw; the replaced region is stable.

## Commands run

```powershell
# Build and tests on final HEAD
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
.\build\bin\vultra_tests.exe
& 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe' --test-dir build --output-on-failure -C Release

# Offline replay provenance
.\build\bin\vultra_bench.exe --translation-draw-replay --validation `
  --draw-capture-dir "$env:TEMP\vultra-20mtd-draw1-final" `
  --json "$env:TEMP\agent10-t092\replay-check.json"

# Game captures (staged proxies, 12 s, kill tree, remove proxies)
# reference: no VULTRA_DRAW_REPLACE_*; replacement: DIR=capture, INDEX=1,
# DXBC_CAPTURE_DIR=<temp>; control: + REPLACE_CONTROL=1
powershell -NoProfile -ExecutionPolicy Bypass -File "$env:TEMP\opencode\agent10-capture.ps1" -Mode ref -Name ref1
powershell -NoProfile -ExecutionPolicy Bypass -File "$env:TEMP\opencode\agent10-capture.ps1" -Mode repl -Name repl1
powershell -NoProfile -ExecutionPolicy Bypass -File "$env:TEMP\opencode\agent10-capture.ps1" -Mode control -Name control
# final-binary repeats: ref3, repl3, control2; reviewer-only distinct-image
# probe: -Mode repl -ReplaceDir "$env:TEMP\agent10-t092\custom"
# fallback probe: -Mode repl -ReplaceDir "$env:TEMP\agent10-t092\bad"

# Byte comparisons (all pairs)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\compare-raw.ps1 `
  -Reference "$env:TEMP\agent10-t092\ref3.bgra" -Candidate "$env:TEMP\agent10-t092\repl3.bgra"

# Cleanup
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\verify-cleanup.ps1
git ls-files '*.dxbc'
```

All reviewer raw frames, shader-capture directories and comparison artifacts are
in `%TEMP%`; nothing was added to the repository except this review file.

## Recommendation

Accept T-092 as an **experimental one-draw precomputed-output substitution**:
the code reads the validated Vulkan replay result, uploads it to the currently
bound single-sample RGBA8 RTV, skips only the matching immediate-context
`DrawIndexed` after a successful copy, and falls back to the real draw on
load/signature/Map failure. H1 from the T-091 review is still fixed; the
replacement mode does not install deferred-context or device hooks. Build,
65/65 tests and CTest pass. The control and my distinct-image probe prove the
upload reaches the Present.

Do not accept it as evidence that the normal next-Present byte comparison proves
the substitution (H1), and do not describe it as live in-game Vulkan, D3D11
state translation, GPU interop or general game compatibility. Track M1-M3
(subresource/MRT/viewport hardening) for T-098 or a follow-up, fix the cleanup
check (M4), and make the docs' normal-comparison wording explicit.

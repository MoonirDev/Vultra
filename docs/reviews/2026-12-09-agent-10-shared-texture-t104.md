# Agent 10 review — T-104 shared-texture probe Low items

- Date: 2026-12-09
- Reviewer: Agent 10 (independent security, compatibility and review)
- Reviewed state: HEAD `4fbb696` ("Archive T-104 per-GPU probe evidence");
  implementation `6b1b620` ("Harden shared-texture probe and keyed-mutex opt-in"),
  opt-in test `413057a`, evidence table `ac75d43`, archived raw evidence
  `4fbb696`.
- Build: `Vultra 0.1.0 (Release, build 2026-12-09T16:35:27Z ac75d43f1792)`.
  `git diff ac75d43..HEAD -- src tests CMakeLists.txt` is empty; the two later
  commits are documentation/evidence only.
- Scope: `src/vulkan/device.cpp`, `src/vulkan/instance.cpp`,
  `src/include/vultra/vulkan/{device,instance}.hpp`,
  `src/benchmark/d3d11_texture_share.cpp`,
  `src/include/vultra/benchmark/d3d11_texture_share.hpp`,
  `src/include/vultra/benchmark/texture_share_helpers.hpp`,
  `src/translate/shader_probe.cpp` (shared-device opt-in),
  `tests/vultra_tests.cpp`, and the T-104 documentation/evidence in
  `ARCHITECTURE.md`, `BENCHMARKS.md`, `CHANGELOG.md`, `DECISIONS.md`
  (ADR-055), `KNOWN_ISSUES.md` (K-051), `PROJECT_STATE.md`, `TASKS.md`, and
  `docs/benchmarks/2026-12-09-d3d11-texture-share-t104-gpu{0,1,2}.json` /
  `...-t104.txt`.
- Verdict: **Accept as an experimental hardening pass. No Critical, High or
  Medium findings.** Five Low findings concern test/evidence quality and
  documentation precision, not correctness of the reviewed paths.

I did not modify any implementation, test, build or evidence file. This review
adds only this document. Temporary probe reports, helper logs and a standalone
D3D11 InfoQueue check were written under `%TEMP%`.

## Scope and claim boundary

The reviewed probe remains same-adapter/same-driver interop: D3D11 creates a
1024x1024 RGBA8 `Texture2D` with an NT shared handle and keyed mutex, Vulkan
imports it as `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT`, clears it,
and D3D11 reads the same allocation back through staging. T-104 does not make
this cross-GPU, zero-copy, a presentation path or a live game frame, and the
documentation says so. The live shared path is still the one-draw T-103/T-105
diagnostic with a 16-byte GPU-checksum readback (T-107 remains).

## Findings

No Critical, High or Medium findings.

| ID | Severity | Finding | Recommendation |
|----|----------|---------|----------------|
| L1 | Low | The new helper test does not actually exercise a padded row. `CompareTextureBytes` is called with width 2, a pitch of 8, and a 16-byte buffer, which is a tight 2x2 layout; the comment claiming it preserves "the padded row layout" is wrong (`tests/vultra_tests.cpp:3872-3889`). | Use a pitch larger than `width * 4` (for example 12 or 16), fill the padding with a different byte, and verify the mismatch count/first-mismatch coordinates still refer to pixels rather than padding. |
| L2 | Low | `poisoned=true` records that a magenta D3D11 clear completed, not that magenta was read back. The poison is not verified before Vulkan writes; the first Vulkan barrier uses `VK_IMAGE_LAYOUT_UNDEFINED`, which is allowed to discard the imported contents. The no-op-clear control is strong in practice but is not a formally verified poison (`src/benchmark/d3d11_texture_share.cpp:350-387`, `:576-596`). | Read back a small staging footprint (or a checksum) after the poison query and before the Vulkan submit; or run a deliberately wrong expected color as a forced-failure control. Consider `poison_verified` vs. `poison_issued` in the report. |
| L3 | Low | The probe enables the D3D11 debug layer but does not capture `ID3D11InfoQueue` messages. `d3d11_debug_enabled=true` proves the layer was created, not that the probe is debug-clean. The app log contains no D3D11 debug output. | Record D3D11 error/warning counts in the report, or state explicitly that only layer availability is asserted. My independent InfoQueue check of the create/RTV/clear/query sequence on all three adapters stored zero messages, but it did not cover the full Vulkan-import/staging sequence. |
| L4 | Low | Several documents say the D3D11 debug layer is requested "under/only when `--validation` is active", while the code uses `instance.validation_enabled()`. If `--validation` is passed but `VK_LAYER_KHRONOS_validation` is not actually loaded, the D3D11 debug layer is not requested. The fallback also retries on any debug-device creation failure, not specifically a missing layer. ADR-055 states the precise condition; `BENCHMARKS.md`, `ARCHITECTURE.md`, `KNOWN_ISSUES.md`, `PROJECT_STATE.md` and `TASKS.md` use the shorthand (`src/benchmark/d3d11_texture_share.cpp:286-310`; ADR-055 at `DECISIONS.md:463-481`). | Use "when the Vulkan instance has validation enabled" consistently, and say "if debug-device creation fails" rather than "if the layer is missing". |
| L5 | Low | The missing-D3D11-debug-layer branch and the non-keyed-mutex fallback are not exercised. All three GPUs have the D3D11 debug layer and `VK_KHR_win32_keyed_mutex`. The new unit test checks `DeviceExtensionsFor` directly, but not `Device::Create` propagation, the keyed-mutex-without-external-memory case, or the D3D11 texture retry path. | Add a `Device::Create` wiring assertion where a device can be created, and test the fallback paths on a host/driver that lacks the optional layers/extensions. Treat the current branches as code-inspected only. |

### Accepted residuals

- The keyed-mutex-less D3D11 texture path and hardware without
  `VK_KHR_win32_keyed_mutex` remain untested. All three reviewed GPUs expose
  both. This is already documented in K-051.
- The in-game shared live path is still validated on the RTX 5060 only; the
  out-of-game harness covers all three GPUs. The live path remains one draw,
  one 1920x1080 RGBA8/typeless format, with a 16-byte GPU-checksum readback and
  captured-resource host uploads (K-052, T-107).
- The probe does not test D3D11-write -> Vulkan-read visibility, repeated
  per-frame acquire/release, resize/RTV recreation, presentation, or formats
  other than RGBA8 UNORM/typeless. These are outside T-104 and are already
  stated in the documentation.
- The poison clear is not wrapped in an explicit initial
  `IDXGIKeyedMutex::AcquireSync(0)`/`ReleaseSync(0)`. The initial key is 0 and
  the D3D11 event query waits for completion; an independent D3D11 InfoQueue
  check of that exact clear sequence on all three adapters produced zero
  messages. This is a protocol detail, not a demonstrated defect.

## Verification

### Tree, build and provenance

- `git status --short` was clean before this review; no implementation file was
  modified. `cmake --build build` reported `ninja: no work to do`.
- The binary build string is
  `Vultra 0.1.0 (Release, build 2026-12-09T16:35:27Z ac75d43f1792)`.
  `ac75d43` contains the T-104 source changes (`6b1b620`) and the opt-in test
  (`413057a`); `4fbb696` only archives evidence and updates the table. Source,
  tests and CMake are unchanged between the reviewed build and HEAD.
- The archived per-GPU JSONs all carry the same build string, and their
  timestamps (`2026-12-09T16:35:51Z`/`16:35:52Z`) are after the build timestamp
  `16:35:27Z`.

### Keyed-mutex opt-in

- `Device::Create` and `Instance::DeviceExtensionsFor` take
  `enable_keyed_mutex` with a default of `false`
  (`src/include/vultra/vulkan/device.hpp:35-38`,
  `src/include/vultra/vulkan/instance.hpp:37-41`). The extension is added only
  inside the `enable_external_memory && supports_external_memory_win32` block
  and only when the extension is supported
  (`src/vulkan/instance.cpp:189-198`).
- A repository-wide search found only two production call sites that pass
  `enable_keyed_mutex=true`: the D3D11 probe
  (`src/benchmark/d3d11_texture_share.cpp:408-410`) and the shared live replay
  (`src/translate/shader_probe.cpp:3158-3160`). There is no direct
  `vkCreateDevice` or other extension-list construction outside
  `DeviceExtensionsFor`.
- Runtime confirmation:
  - `--bridge-transfer --bridge-same-device --gpus 0 --validation` logged
    `VK_EXT_pci_bus_info, VK_KHR_external_memory, VK_KHR_external_memory_win32`
    and **no** `VK_KHR_win32_keyed_mutex`; exit 0.
  - The probe and the live-shared helper logged the same list **with**
    `VK_KHR_win32_keyed_mutex`; both exit 0.
- `device_extensions_keyed_mutex_opt_in` asserts that the extension is absent
  by default and present when explicitly requested
  (`tests/vultra_tests.cpp:3844-3863`). The test is meaningful for the helper;
  it does not exercise `Device::Create` itself (L5).
- The probe also retries the D3D11 texture without the keyed-mutex flag if
  creation fails and sets `keyed_mutex=false` on success
  (`d3d11_texture_share.cpp:330-343`). `keyed_mutex_used` is a separate result
  and is set only after `AcquireSync(1)` succeeds.

### D3D11 debug request and fallback

- `d3d11_debug_requested` is set from `instance.validation_enabled()`, and
  `D3D11_CREATE_DEVICE_DEBUG` is added only in that case
  (`d3d11_texture_share.cpp:286-293`). A successful creation reports
  `d3d11_debug_enabled=true`; a failed debug creation records the HRESULT,
  resets the partially created objects, retries without the flag and continues
  (`:294-315`). The second failure still goes through the normal `Check` and
  setup-failure path.
- Fresh runs with `--validation` on all three GPUs reported
  `d3d11_debug_requested=true`, `d3d11_debug_enabled=true`,
  `d3d11_debug_error=""`, exit 0. A fresh run without `--validation` reported
  `d3d11_debug_requested=false`, `d3d11_debug_enabled=false` and still
  validated. This confirms the request is conditional, not unconditional.
- The missing-layer branch was code-inspected only; every adapter on this host
  has the SDK debug layer, so it could not be exercised without changing the
  machine. The branch is logically correct: it does not fail the probe solely
  because the optional layer is absent, and the requested/enabled/error fields
  are all reported (L5, L3).
- The fresh runs and the archived evidence both report debug enabled; no
  document claims the probe is "D3D11 debug-clean". The independent InfoQueue
  sequence check stored zero messages for create/RTV/clear/query on adapters
  0, 1 and 2, with and without an explicit acquire. That supports the D3D11
  poison sequence, but it is not a full probe run and should not be cited as
  probe evidence.

### Poison ordering, final layout and cross-API visibility

- The D3D11 texture is created and poisoned before `CreateSharedHandle` and
  before the Vulkan device/image import. The order in
  `d3d11_texture_share.cpp` is: create shared texture (`:317-348`) -> create
  magenta RTV, `ClearRenderTargetView`, `Flush`, `End(EVENT)`, poll `GetData`
  to `S_OK` (`:350-387`) -> create handle (`:389-406`) -> Vulkan device/import
  (`:408-555`) -> barrier and Vulkan clear (`:560-596`) -> submit and
  `vkDeviceWaitIdle` (`:622-647`) -> D3D11 `AcquireSync(1)` and staging readback
  (`:649-689`).
- The event query is after the clear and its `S_OK` means the D3D11 clear
  completed before Vulkan can write. The Vulkan submit includes the keyed-mutex
  acquire key 0/release key 1 and is followed by a checked
  `vkDeviceWaitIdle`; D3D11 then acquires key 1. This is the correct protocol
  for the tested path.
- The first barrier transitions `UNDEFINED -> TRANSFER_DST_OPTIMAL` with
  `TOP_OF_PIPE -> TRANSFER` and no source access, then clears the full image.
  The second barrier was removed. The final layout is
  `TRANSFER_DST_OPTIMAL`; D3D11 has no Vulkan layout state, and the device-idle
  wait plus keyed-mutex release make the write visible for the external
  handoff. There is no subsequent Vulkan access that would require a further
  barrier.
- The fresh readback matched `(17,34,51,255)` on every pixel
  (`mismatched_pixels=0`) on all three GPUs. The typeless variant
  (`--bridge-d3d11-texture-typeless`, GPU 0) also validated with
  `mismatched_pixels=0`, `poisoned=true`, keyed mutex used and debug enabled;
  this is a useful regression check because the poison RTV is explicitly
  RGBA8 UNORM while the D3D texture is typeless.
- The poison is not read back and `VK_IMAGE_LAYOUT_UNDEFINED` is allowed to
  discard imported contents; see L2. The observed result still rules out a
  no-op Vulkan clear for the tested runs because the expected color is
  distinctive and covers every pixel.

### Helper extraction and tests

- `FormatLuid` and `CompareTextureBytes` are direct extractions of the previous
  probe-local logic. `FormatLuid` preserves the `%016llX` behavior;
  `CompareTextureBytes` preserves row-pitch addressing, mismatch counting,
  first-mismatch text and optional output pointers
  (`src/include/vultra/benchmark/texture_share_helpers.hpp:10-44`). The probe's
  `CompareRows` now supplies the same expected RGBA bytes
  (`d3d11_texture_share.cpp:186-194`), so behavior is preserved.
- `texture_share_helpers` checks LUID formatting including the all-ones value,
  an all-matching image, one changed channel, the mismatch count and the exact
  first-mismatch string (`tests/vultra_tests.cpp:3865-3890`). It does not test
  padded rows despite the comment (L1), and it does not test multiple
  mismatches or null optional outputs.
- `d3d11_texture_share_report` checks the new `d3d11_debug_requested`,
  `d3d11_debug_enabled` and `poisoned` JSON fields
  (`tests/vultra_tests.cpp:3892-3931`). It does not assert
  `d3d11_debug_error` or a failed-debug report (L3/L5).
- `.\build\bin\vultra_tests.exe` reports **124 test(s), 0 failure(s)**.
  CTest reports **1/1 passed**. These match `PROJECT_STATE.md`, `TASKS.md`,
  `CHANGELOG.md` and the evidence `.txt`.

### Probe runs

Fresh validation-enabled probe runs, using the reviewed binary:

| GPU | Vulkan/DXGI LUID | Debug | Poisoned | Keyed used | Mismatches | Setup ms | Round-trip ms | Exit |
|---|---|---|---:|---:|---:|---:|---:|---:|
| 0 — NVIDIA RTX 5060 | `00000000000104DD` | enabled | true | true | 0 | 165.44 | 2.27 | 0 |
| 1 — NVIDIA RTX 3050 | `0000000000013D47` | enabled | true | true | 0 | 240.31 | 2.87 | 0 |
| 2 — AMD Radeon(TM) Graphics | `00000000000165E9` | enabled | true | true | 0 | 54.69 | 2.95 | 0 |

All three reported `outcome=validated`, `success=true`,
`content_match=true`, `external_memory_importable=true`,
`dedicated_only=true`, `d3d11_debug_error=""`, and the same build string.
The archived evidence JSON has the same fields and LUIDs with the recorded
timings (148.38/2.54, 281.77/2.90, 56.11/2.79); the fresh timings differ by
normal run-to-run variation. The `.txt` table matches the archived JSON.

### Shared live path

I ran the out-of-game ABI-3 harness on GPU 0 with validation enabled:

```text
vultra_bench.exe --translation-live-shared \
  --draw-capture-dir %TEMP%\vultra-20mtd-draw1-final \
  --gpus 0 --validation --json %TEMP%\t104-review-live-shared.json
```

Result: exit 0, `outcome=validated`, `success=true`,
`checksum_match=true`, helper and CPU checksum both
`253801eb904e01153e44ac6396e10102`, `mismatched_bytes=0`,
`keyed_mutex=true`, `keyed_mutex_release_ok=true`,
`validation_enabled=true`, and 9/9 negative cases passed. The helper log
recorded `VK_KHR_win32_keyed_mutex` for the shared devices and contained no
`[ERROR]`, `[WARN]` or `VUID` lines. This verifies that the shared live path
still opts in and works after the default was changed to `false`.

### Logs and error checks

- The probe's benchmark log contains only `[INFO]` lines: loader, instance,
  GPU enumeration, the opt-in extension list, and logical-device creation. No
  Vulkan validation/VUID, loader or error messages appeared on stdout/stderr or
  in the log.
- The live-shared helper log likewise contains only `[INFO]` lines and no
  validation messages.
- The probe does not capture D3D11 debug-layer output; see L3. The independent
  D3D11 InfoQueue check is the only D3D11 debug-message evidence in this
  review, and it is limited to the D3D-only create/RTV/clear/query sequence.

### Documentation consistency

- ADR-055, K-051, ARCHITECTURE, BENCHMARKS, CHANGELOG, PROJECT_STATE and TASKS
  all describe T-104 as a keyed-mutex opt-in, a poison-before-clear, a minimal
  `TRANSFER_DST_OPTIMAL` final layout, and an optional D3D11 debug layer with a
  normal-device fallback. The evidence table and `.txt` agree with the archived
  JSONs.
- The documentation continues to label the probe as same-adapter/same-driver,
  not cross-GPU, not presentation and not zero-copy, and keeps the live path's
  16-byte readback/T-107 limitation visible. I found no promotion or
  compatibility overclaim.
- The only wording inconsistency is the `--validation` shorthand described in
  L4. ADR-055 is the precise statement; the other documents should match it.
- The evidence `.txt` says 124 tests and CTest 1/1, matching the fresh run.

## Decision

**T-104 is acceptable as an experimental hardening pass.** The reviewed
changes close the targeted prior Low items: external-memory devices no longer
inherit the keyed-mutex extension, the probe and live shared path opt in
explicitly, the D3D11 debug request is conditional with a non-fatal fallback,
the shared allocation is poisoned before Vulkan writes, the final layout is
minimal, and the LUID/row-comparison logic is extracted and partly tested. The
fresh probe runs reproduce the archived evidence on all three GPUs, and the
live shared harness still validates exactly with 9/9 negative cases.

No Critical, High or Medium finding blocks experimental acceptance. The five
Low findings are test/evidence quality and documentation precision items.

Before promotion beyond the experimental label:

1. Make the poison a verified negative control: read back the magenta sentinel
   (or add a wrong-expected-color forced-failure case), and fix the padding
   test to use a genuinely padded pitch.
2. Capture and report D3D11 debug-layer error/warning counts, or explicitly
   limit the claim to "debug layer enabled"; exercise the missing-layer
   fallback on a host without the Graphics Tools SDK layer.
3. Align the `--validation` wording with `instance.validation_enabled()` and
   document that `enable_keyed_mutex` is a request gated by external-memory
   support and extension availability.
4. Exercise the non-keyed-mutex D3D11 fallback and a GPU without
   `VK_KHR_win32_keyed_mutex`.
5. For the live shared path rather than the probe itself: T-107 (literal
   zero-readback), broader formats/extents, frame-loop acquire/release and
   synchronization, and in-game validation beyond the RTX 5060 remain
   outstanding. T-104 does not change those scope limits.

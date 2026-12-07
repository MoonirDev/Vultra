# Agent 10 review — real-game shader extraction and translated-frame presentation

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Scope: `4b306e9` (T-079/T-080), `22186aa` (report clarity), `4bd68b3`
(evidence), `5118f64`/`3f7ff9a`/`db36ead` (review fixes and multi-game run).
Verdict: **conditional acceptance (experimental)** on the first pass, then
**accepted (experimental)** after the follow-up verified M1/M2 and L1–L12.
Remaining items are Low capture-scope/cleanup-heuristic notes.

## First-pass verification

- `--translation-shader --validation` produced `translated-render-validated`,
  `present_requested=false`, `presented=false`, `max_delta=0`, reference
  `0x3e909f32e8ba2325`.
- `--translation-render-present --validation` produced
  `translated-render-presented`, `presented=true`, readback match,
  `present_checksum=0x3e909f32e8ba2325`, BGRA/mailbox, `max_delta=0`.
- R.E.P.O. produced `110` calls / `55` VS / `55` PS / `77` distinct blobs /
  `164108` call-summed bytes / inventory `0x8ac3bf566e8afe07`; a manual
  manifest check found 110 well-formed lines, 0 missing files, 0 size
  mismatches, 77 unique hashes and the same inventory checksum.
- 59/59 tests, CTest 1/1, `/W4 /WX`, quick validation benchmark passed.
- Cleanup left no game process, staged proxies, shader directory or capture
  file. Working tree clean.

## Findings and fixes

- **M1 — inventory completeness could silently degrade.** The manifest append
  result was unchecked, entries were not verified against files, and a
  truncated manifest or 4096-call cap could still pass. Fixed in
  `device_wrapper.hpp` (write/length checks and `capture_error.txt` /
  `capture_truncated.txt` markers) and
  `src/include/vultra/translate/shader_manifest.hpp` (every entry requires
  stage/file/size/non-zero hash, a safe filename, exact file size and recomputed
  FNV-1a hash; completeness is gated on no invalid entries/markers). Shader mode
  now fails on an incomplete inventory and distinguishes the cause.
- **M2 — no parser/inventory coverage.** Added `shader_inventory_manifest`
  covering duplicate hashes, call-summed versus unique bytes, checksum
  arithmetic, missing files and wrong sizes. 60/60 tests.
- **L1 — BGRA checksum claim was unconditional.** Added
  `present_reference_checksum_match`; docs now state it holds only for a
  `B8G8R8A8_UNORM` swapchain. It is not a success gate for RGBA.
- **L2 — “headless” was inaccurate.** Docs now say `--translation-shader` opens
  no presenter window, but the captured standalone app still shows its own
  window.
- **L3 — bypass scope incomplete.** Documented `IDXGISwapChain::GetDevice` and
  the real immediate context's `GetDevice` in addition to `ID3D11Device1`+.
- **L4 — misleading presenter title.** `PresentOptions::window_title`; the
  translated mode uses “Vultra translated frame”.
- **L5 — DXBC capture always active.** The shader directory/environment is now
  set only in shader mode.
- **L6 — shader extraction required frame animation.** Success now requires a
  validated shader inventory; `frame_capture_ok` is reported separately. This
  was reproduced by Subnautica (static loading) and DELTARUNE (no wrapped
  presentation).
- **L7 — byte count was call-summed only.** Added `distinct_shader_bytes`
  (R.E.P.O. 164108 call-summed / 135496 unique).
- **L8 — CLI text.** Help/error now name both capture and shader modes.
- **L9 — presentation tool name.** `vultra_translation_render_present` when
  presentation is requested.
- **L10 — D3D11On12 wrap-failure feature level.** Now zeroed.
- **L11 — presentation diagnostics.** Readback-supported, validation-attempted
  and validated flags are copied and serialized; unsupported readback reports
  the actual cause.
- **L12 — docs/process nits.** BENCHMARKS command is one line; ADR order follows
  the existing descending convention.

## Multi-game evidence

Eight titles produced complete hash-validated inventories: R.E.P.O., 20 Minutes
Till Dawn, ENA: Dream BBQ, Schedule I, Subnautica, Subnautica: Below Zero,
DELTARUNE and Aperture Desk Job. Fallout 4 and Dying Light exited 53 under
direct launch, Generation Zero exited without capture, and Turbo Overkill
crashed with the staged proxies; none produced shader inventory.

The run exposed a cleanup race: Steam/launcher processes could outlive the
tracked process. The harness now sweeps same-directory executables created
after launch, for up to five seconds when no capture/shader output appears.
Verified with the blocked titles: no game process remained.

## Follow-up verification

The same reviewer re-ran the current build and accepted the fixes:

- M1 closed: file/manifest write checks and `capture_error.txt` /
  `capture_truncated.txt` markers; every manifest entry is checked against its
  file size and recomputed hash; marker/wrong-size/missing-file/unsafe-name
  cases were exercised.
- M2 closed: 60/60 tests, CTest 1/1; the manifest test covers duplicates,
  call-summed versus unique bytes, checksum arithmetic, missing files and wrong
  sizes.
- Multi-game reports reproduced (R.E.P.O., Subnautica, DELTARUNE, Fallout 4
  blocked) with clean cleanup and no leftover processes.
- Presentation reproduced twice with `vultra_translation_render_present`,
  readback/validation flags, BGRA checksum match and `max_delta=0`.
- L1–L12 closed; remaining Low items are capture-window scope (the inventory is
  every validated entry captured before the frame threshold, not necessarily
  every shader the game creates), the best-effort nature of post-run process
  sweeping for inaccessible processes, and presenter instance API-validation
  reporting being separate from readback validation. These are documented in
  `KNOWN_ISSUES.md` K-044/K-045 and `BENCHMARKS.md`.

## Assessment

The original evidence was genuine and reproducible; the fixes close the two
Medium gaps and the user-visible honesty issues. No game DXBC is translated or
rendered, no game compatibility is claimed, and the presented frame is still the
standalone synthetic scene. Accepted as experimental.

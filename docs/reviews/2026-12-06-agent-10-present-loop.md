# Independent review — continuous presentation loop

- Date: 2026-12-06
- Reviewer role: Agent 10 (Security / Compatibility / Review)
- Reviewed commits: `8d1e3d2` (implementation), `4fdecfb` (report)
- Verdict: **Conditional acceptance** as an experimental continuous-presentation
  probe. No Critical/High correctness, leak or double-destroy defect. Four
  Medium reporting/measurement issues and Low residuals were fixed; follow-up
  verification is T-062.

## Verified

- Release build `2026-12-06T23:12:57Z 8d1e3d21bd5a`; 43/43 tests, CTest 1/1,
  `/W4 /WX`.
- Persistent window/surface/device/swapchain lifecycle; cleanup on success and
  failure; no leak/double-destroy found on the normal path.
- Pacing uses `steady_clock`, absolute deadlines and `sleep_until`; overruns
  reset the deadline rather than bursting.
- Explicit recreation works (`--recreate-every 1` → 19 recreations for 20
  frames, 20/20 validated; `--recreate-every 20` → 2 for 60).
- Readback compares against the animated frame, including BGRA swizzle;
  mismatches are counted; success requires all presented frames validated.
- Forced single-GPU fallback presents and validates 10/10 frames with
  `distributed_validated=false`, `fallback_used=true`.
- CLI exclusivity, invalid options, `--json`, prefix and exit codes verified.
- No game process, injection, hooking or system modification.

## Findings and disposition

| ID | Severity | Finding | Disposition |
|----|----------|---------|-------------|
| M1 | Medium | `resized_frames` stayed 0 for a scripted resize; recreation reasons were aggregated. | **Fixed.** Resize events are counted independently; recreation reasons are split into explicit/out-of-date/suboptimal/resize. A deterministic `--resize-at`/`--resize-back-at` diagnostic and a scripted resize report exercise the path (2 resize events, 2 recreations, 20 unvalidated frames, validation resumes). |
| M2 | Medium | The report lacked width/height/extent/format/present mode/readback/recreate provenance. | **Fixed.** `LoopResult` and JSON now record all of these; the JSON test checks them. |
| M3 | Medium | Frame-time/p95 conflated pacing sleep with work. | **Fixed.** Work time (upload/blit/readback/present submission) and paced period are measured and reported separately. A 60 fps 640x360 run is archived as throughput evidence; precise sleep uses a 2 ms spin window. |
| M4 | Medium | `LoopOptions::enable_validation` was a no-op and `--validation` was ambiguous. | **Fixed.** The dead loop option was removed; `--validation` controls Vulkan API layers, while readback validation is always attempted when supported and reported separately. |
| L1 | Low | No archived fallback loop report. | **Fixed.** `docs/benchmarks/2026-12-06-present-loop-fallback.json` archived. |
| L2 | Low | HANDOFF still listed continuous presentation as a next step. | **Fixed.** HANDOFF now describes T-060/T-061 and the next steps. |
| L3 | Low | Fence resets were unchecked; `vkResetFences` after a failed wait. | **Fixed.** Acquire/submit waits and resets are checked; failures abort the frame. |
| L4 | Low | No blit format-feature guard; unused COLOR_ATTACHMENT usage. | **Fixed.** `VK_FORMAT_FEATURE_BLIT_SRC/DST` are checked; unused color-attachment usage removed. |
| L5 | Low | Per-frame upload allocation and base-frame copy. | **Fixed.** Upload scratch is reused; the base frame is copied into a preallocated buffer. |
| L6 | Low | Minimize aborted; close/DPI behavior; p95 index. | **Improved/documented.** Minimized windows pause instead of aborting; p95 uses nearest-rank; DPI/close residuals documented. |

## Remaining gaps

- Synthetic moving-bar animation only; not game content.
- Per-frame readback synchronization limits throughput (60 fps target at
  640x360 measured ~52 fps; work p95 includes readback spikes).
- Resized frames are not readback-validated when the extent differs from the
  base; the loop reports them as unvalidated and exits 3.
- No game process, translation, VGIR, production multi-GPU modes, overlay, SDK
  or game compatibility.

## Follow-up

T-062 verifies the M1-M4 and Low fixes, the regenerated reports and the resize/
fallback evidence. This record will be updated with the follow-up verdict.

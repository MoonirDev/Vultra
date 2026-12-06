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
- Average work is ~0.9-6.3 ms; the paced period, scheduling and occasional
  readback spikes dominate, so a 60 fps target at 640x360 measured 52.5 fps in
  the archived sample (about 52-60 fps across runs). Reports are single samples;
  stable fields reproduce, timings vary.
- Resized frames are not readback-validated when the extent differs from the
  base; the loop reports them as unvalidated and exits 3.
- No game process, translation, VGIR, production multi-GPU modes, overlay, SDK
  or game compatibility.

## Follow-up

T-062 verified M1, M2, M4, the resize/fallback evidence and most Low fixes, then
raised additional residuals:

- M3 documentation said “about 52 fps” while an earlier report said 57.5;
  corrected to the archived sample (52.5 fps) with 52-60 run-to-run variance and
  pacing/scheduling/spike-limited throughput. `average_paced_ms` now uses the
  same per-frame sample set as p95;
  `average_fps` remains wall-clock and includes recreation stalls.
- Minimize pause was unreliable; `minimized()` now also checks `IsIconic`, and
  out-of-date acquire/present returns a paused status instead of recreating.
- Recreation counters now increment only after a successful recreate; resize
  events are reported separately as `resize_events`; `resized_frames` is kept
  as a compatibility alias.
- `--resize-width`/`--resize-height` default to the base dimension, so a
  width-only diagnostic works.
- Reports are explicitly single samples; stable fields reproduce, timings vary.
- Added a nonzero resize JSON test (44 tests).

**Verdict: Accepted as an experimental continuous-presentation probe.** No
Critical/High/Medium findings remain. The final Low residuals (throughput
wording, 44-test count, observed 52-60 fps / 0.9-6.3 ms ranges and
`paused_frames` semantics) are documented and fixed.

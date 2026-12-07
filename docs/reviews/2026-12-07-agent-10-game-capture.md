# Agent 10 review — real-game capture (T-073)

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Scope: `1bcc7cf` real-game capture and the archived R.E.P.O. evidence.
Verdict: **accepted (experimental)** — initially conditional with one Medium
safety issue and several Low reporting/documentation items; all were fixed and
re-verified, with no Critical/High defects.

## What was verified

- The harness stages `vultra_d3d11_proxy.dll`/`vultra_dxgi_proxy.dll` as
  `d3d11.dll`/`dxgi.dll`, launches the unmodified game, captures frames,
  terminates it and removes the proxies.
- Fresh R.E.P.O. runs reproduce success with 1280x720 format 28, no capture
  errors, proxies removed, no remaining game process; the first checksum
  matches the archive exactly.
- The archived report matches the documented 39-frame run; build/tests pass
  (57/57, CTest 1/1), and all existing probes plus the quick validation
  benchmark pass.
- The game binary is unmodified; no DRM/anti-cheat bypass; validation is
  structural and no game compatibility is claimed.

## Findings and fixes

### M1 — Termination and crash cleanup were not fail-safe
`TerminateProcess`/wait/exit-code results were ignored, `terminated` was set
unconditionally, and a harness crash could leave the game running and proxies
in the game directory. Fixed: the child is created suspended and assigned to a
kill-on-close Job Object; termination and exit are confirmed before success; a
kill-on-close backstop is used if termination stalls. Stale proxies left by an
interrupted run are removed on the next run only when they byte-match the
current proxy binaries; non-matching files are never overwritten or deleted.

### Low findings

- **L1** Early-exit cleanup reporting was incorrect. Fixed: a single cleanup
  path removes the capture file and staged proxies, records the actual result,
  and is called before every early return after staging.
- **L2** Zero-extent/format captures were misclassified as cleanup failures.
  Fixed with an explicit extent/format validation branch.
- **L3** Staging was check-then-copy with overwrite and cleanup by path. Fixed:
  copies use no-overwrite semantics, stale files are byte-compared, and
  cleanup only removes files that still match the staged sources.
- **L4** Parser/diagnostics gaps. Fixed: `capture_file_found`, capture-read
  errors, non-increasing frame indices and early capture-error polling are
  reported; JSON tests cover the new fields.
- **L5** CLI/docs gaps. Fixed: orphan `--game-*` flags are rejected; help warns
  about staging into the game directory, force-termination/unsaved progress,
  and interrupted-run recovery; thresholds are documented.
- **L6** Documentation contradictions. Fixed: README/PROJECT_STATE no longer
  say no game has run; TASKS/T-073 bookkeeping, the review link, Games-section
  scope, and no-DRM/anti-cheat statements were reconciled.

## Assessment

After the fixes, the real-game capture is a genuine, reproducible experimental
probe: one unmodified game executable ran with app-local proxies, frames were
captured and structurally validated, and normal/early/interrupted cleanup paths
are guarded. It is not a translation or compatibility result.

Follow-up verification confirmed M1 and L1-L6, including a real harness-kill
test: the game was terminated by the Job Object, the next run recovered the
stale proxies, and no game process or proxy remained. Thresholds are fixed at
10 captured frames and a 30-second timeout. Remaining nits were fixed:
`terminated` is set only after the wait confirms exit, a failed
`TerminateProcess` followed by a confirmed exit no longer reports a
termination failure, job assignment/resume failure paths check termination, and
file matching is byte-wise rather than hash-based. Accepted as experimental.

# Agent 10 final review — T-014 Steam library discovery and import

## Scope

Final closure check for the Steam-only library discovery/import work. Reviewed
HEAD `65003eed46797638ec6fbf60d838ca7b4860a993`, implementation commit
`f85eee525b2334348ed2d7bea53dd6a869ad897b`, and the binary built from it
(`2026-12-08T22:43:48Z f85eee525b23`). The worktree was clean before this
review. Reviewed the utility-veto and 64-bit scoring changes, required
StateFlags handling, the launcher warning-count status, the Satisfactory-style
test fixture, the docs, and the regenerated summary. Out of scope: GOG/Epic
discovery and UI automation (T-014a). No source code was modified.

## Verification

1. `git status --porcelain` was empty and `git rev-parse HEAD` matched
   `65003ee`; `git show f85eee5` contained the expected source, test, app and
   documentation changes.
2. `build\bin\vultra_tests.exe`: **105 test(s), 0 failure(s)**. The expanded
   test includes the 28 MB `CrashReportClient.exe` fixture and asserts
   `FactoryGameSteam.exe`, plus a missing-StateFlags manifest.
3. `build\bin\vultra_bench.exe --scan-steam --json <temp>`: exit 0, **435 ms**.
   Counts: **3 libraries, 66 manifests, 61 apps with executables, 56 unique
   executable candidates, 5 shared, 10 warnings**. Warnings are the three
   missing install directories, the five shared executables, and the two
   no-executable installs (Steamworks redistributable, tModLoader).
4. Verified the corrected picks in the fresh JSON:
   - Satisfactory → `FactoryGameSteam.exe` (not `CrashReportClient.exe`);
   - Wallpaper Engine → `wallpaper64.exe`;
   - Team Fortress 2 → `tf_win64.exe` (the 64-bit companion);
   - Black Mesa → `bms.exe`, Portal 2: Community Edition → `p2ce.exe`,
     Subnautica: Below Zero → `SubnauticaZero.exe`, SteamVR → `vrmonitor.exe`.
   No crash/report/installer/helper executable remained among the 56 picks.
5. Rebuilt the independent idempotency harness from the exact current sources:
   real registry discovery imported **56 then 0/56**, with 56 profiles;
   Unicode and forward-slash roots imported **1 then 0**; case-varied paths
   matched. Missing executables, unsafe/empty install dirs, invalid and missing
   StateFlags, shared executables and the depth boundary behaved as documented.
6. CLI checks: `--scan-steam --validation`, `--game-exe` and the replay-gate
   flags exit 2 as intended. Generic `--gpus`/`--width`/`--iterations` are still
   accepted and ignored (residual Low, unchanged from the previous review).
7. The archived summary
   (`docs/benchmarks/2026-12-08-steam-library-scan-summary.json`) reports build
   `f85eee525b23`, `manifest_count=66`, `apps_with_executable=61`,
   `unique_executable_candidates=56`, `shared_executable_count=5`,
   `warning_count=10`, and `raw_paths_omitted=true`. Its 56 game IDs and names
   match the CLI exactly; `satisfactory_shipping` and `wallpaper_64bit` are
   true. The file is UTF-8 with a BOM and preserves `®`/`™` correctly
   (`C2 AE`, `E2 84 A2`); a path search found no drive letters, user names,
   `SteamLibrary`, `program files` or `AppData` strings.
8. Code inspection confirms the utility veto (`score = min(score, -10)`),
   crash-report vocabulary, 64-bit preference, required StateFlags and launcher
   warning count (`app.cpp:820-822`). Discovery remains read-only, import only
   writes profiles, and no game file, DRM or anti-cheat component is touched.

## Decision

**Accepted as experimental; T-014 can be closed for the Steam-only scope.**
The original Mediums are closed: canonical idempotency, executable selection
(including Satisfactory and 64-bit companions), and shared-executable
accounting/warnings all verify. The targeted Lows are also addressed:
StateFlags now require a present, valid installed bit; utilities cannot be
rescued by name/product/size; 64-bit variants win; and the launcher reports the
warning count.

Remaining Low, non-blocking items:

- `BENCHMARKS.md:2380` still says "56 unique launchable games", while the other
  docs and the summary now say "unique executable candidates"; correct that one
  sentence for consistency.
- `CHANGELOG.md:821` still says synthetic VDF/ACF tests cover malformed input;
  the test has malformed VDF but only valid ACF. Correct the wording or add a
  malformed-ACF case.
- The summary archives only `warning_count`, not the warning reasons, and the
  launcher status shows the warning count rather than details. Both are
  acceptable for the current UI/testing scope but remain evidence-usability
  nits.
- Generic options such as `--gpus`/`--width`/`--iterations` are silently
  ignored with `--scan-steam`; the targeted mode flags are correctly rejected.
- Older parser permissiveness remains (empty `appid`/`name`, duplicate keys,
  truncated ACF, old numeric `libraryfolders.vdf`), unchanged and outside the
  Steam-only experimental scope.

No Critical or High defect was found. The feature remains experimental; it
should not be promoted beyond that status or described as general storefront
integration until T-014a is implemented.

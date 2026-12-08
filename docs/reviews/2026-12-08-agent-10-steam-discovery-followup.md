# Agent 10 follow-up review — T-014 Steam library discovery and import

## Scope

Follow-up to the independent review in
`docs/reviews/2026-12-08-agent-10-steam-discovery.md`. Reviewed HEAD
`ea083fbcfb6a0d1aed18a32b6dbb50df1748e4a9` (summary refresh), implementation
commit `d7301a0b582a73955dda5ef997c80d256044ea77`, and the binary built from
`c7652fc37f6a858502b2e94d4ae8d8ee98417ade` (build
`2026-12-08T22:31:01Z c7652fc37f6a`). The worktree was clean before this review.

The review covers the follow-up changes to:

- `src/launcher/library_discovery.hpp/.cpp` — canonical executable identity,
  unsafe install-directory rejection, StateFlags handling, shared-executable
  accounting and warnings, and the new executable scoring.
- `src/launcher/library.cpp` — canonical path storage in `AddProfileFromGame`.
- `src/cli/main.cpp` — new JSON counters and the expanded `--scan-steam`
  conflict list.
- `tests/vultra_tests.cpp` — expanded discovery/import test.
- `BENCHMARKS.md`, `KNOWN_ISSUES.md`, `TASKS.md`, `PROJECT_STATE.md`,
  `CHANGELOG.md` and `docs/benchmarks/2026-12-08-steam-library-scan-summary.json`.

Out of scope: GOG/Epic discovery, storefront launch URIs and UI automation
(T-014a). No source code was modified. The independent harness used for the
idempotency/parser checks was rebuilt under `%TEMP%` from the exact reviewed
sources; it lives outside the repository.

## Verification

1. `git rev-parse HEAD` matched
   `ea083fbcfb6a0d1aed18a32b6dbb50df1748e4a9`; `git status --porcelain` was
   empty before this review. `git show d7301a0 --stat` showed the expected
   10-file implementation/docs/test change. The summary build string and the
   CLI report both report `c7652fc37f6a`, confirming the binaries correspond to
   the source under review.
2. Ran `build\bin\vultra_tests.exe`: **105 test(s), 0 failure(s)**.
3. Ran `build\bin\vultra_bench.exe --scan-steam --json %TEMP%\...`: exit 0,
   **420 ms**. Output: **3 libraries, 66 manifests, 61 apps with an executable,
   56 unique games, 5 shared executables, 10 warnings**. The ten warnings are:
   - 3 missing install directories (Cyberpunk 2077 Bonus Content, Portal 2
     Soundtrack, DELTARUNE Soundtrack);
   - 5 shared-executable warnings (Half-Life 2: Lost Coast, Episode One and
     Episode Two share `hl2.exe` with Half-Life 2; Half-Life 2: VR Mod and
     Episode Two share `ep1vr.exe` with Episode One);
   - 2 "no launchable executable" warnings (Steamworks Common Redistributables,
     tModLoader).
4. Verified the claimed corrected picks from the JSON: Black Mesa `bms.exe`,
   Portal 2: Community Edition `bin\win64\p2ce.exe`, Subnautica: Below Zero
   `SubnauticaZero.exe`, Wallpaper Engine `wallpaper32.exe`, SteamVR
   `bin\win64\vrmonitor.exe`. 20MTD, ATLYSS and Aperture
   (`game/bin/win64/deskjob.exe`) still resolve correctly. **One unlisted
   regression was found: Satisfactory resolves to
   `Engine\Binaries\Win64\CrashReportClient.exe`** (see Medium 1).
5. Inspected the archived summary with a UTF-8 parser and byte dump. It has
   56 game entries matching the CLI list exactly, with `library_count=3`,
   `manifest_count=66`, `apps_with_executable=61`, `unique_game_count=56`,
   `shared_executable_count=5`, `warning_count=10`, `raw_paths_omitted=true`,
   and the build string `2026-12-08T22:31:01Z c7652fc37f6a`. The six check
   booleans are true. The non-ASCII names are now correct UTF-8: for example
   `Generation Zero` ends in `C2 AE` and `HELLDIVERS` contains `E2 84 A2`,
   matching the CLI report rather than the old double-encoded `C3 82 C2 AE`.
   A regex/manual search found no drive letters, `Users`, `SteamLibrary`,
   `program files` or `AppData` strings; the path-free claim holds.
6. Re-ran the independent harness against the new sources:
   - real registry discovery imported twice: **56 imported, then 0 imported /
     56 skipped, 56 profiles**;
   - a Unicode `Pokémon-é` install imported twice: **1 → 0, one profile**;
   - a forward-slash root imported twice: **1 → 0, one profile**;
   - an uppercase/case-varied ASCII profile and an uppercase accented profile
     were recognized as the same executable (the latter resolves through
     `weakly_canonical`); no duplicates were created.
   - empty installdir and `..` traversal now yield **0 games with warnings**;
   - invalid StateFlags now yields **0 games with a warning**;
   - a missing executable still yields the `no launchable executable found`
     warning and 0 games;
   - two apps sharing one executable yield 1 game, `shared=1` and a warning;
   - the depth boundary remains depth 3 accepted / depth 4 rejected.
7. Checked `--scan-steam` conflicts: `--validation`, `--game-exe`,
   `--game-args`, and all five `--translation-*-gate` flags now exit 2 with
   `--scan-steam cannot be combined with other modes`. `--scan-steam --gpus 0`,
   `--width`, and `--iterations` still exit 0 and are ignored (Low 3).
   `--scan-steam --json` without a value and an unwritable JSON path both exit
   2; a valid scan remains GPU-independent (the scan dispatches before GPU
   enumeration in `main.cpp:2338`).
8. Code inspection for safety: discovery remains read-only; the import path
   only writes `ConfigStore` profiles; `AddProfileFromGame` now canonicalizes
   the executable before storing it (`library.cpp:84-95`); launching remains an
   unmodified `CreateProcessW` of the selected executable. No game files, DRM
   components or anti-cheat components are touched.

## Findings by severity

### Critical

None.

### High

None.

### Medium 1 — Original Medium 2 remains open: Satisfactory imports a crash reporter

The corrected Black Mesa/P2CE/Subnautica/Wallpaper/SteamVR picks are real, but
the new scoring still selects an unrelated utility for Satisfactory. The fresh
scan's JSON contains:

```
526870  Satisfactory  ...\Satisfactory\Engine\Binaries\Win64\CrashReportClient.exe
```

The install also contains `FactoryGameSteam.exe` at the root (217,112 bytes) and
`Engine\Binaries\Win64\FactoryGameSteam-Win64-Shipping.exe` (268,288 bytes,
ProductName `FactoryGameSteam`). `CrashReportClient.exe` is 27,844,608 bytes,
ProductName `CrashReportClient`. The scoring gives the crash reporter base
`50 - 3*5 = 35` at depth 3 plus `+30` for size, i.e. 65; the root bootstrap gets
50 and the shipping binary gets 40. `CrashReportClient` is not penalised:
`IsUtilityToken` does not match the single token `crashreportclient`, and the
substring list (`library_discovery.cpp:247-256`) contains neither
`crashreport` nor `report`. The exact-token `crashreport` entry at `:149` is
ineffective for CamelCase names.

This is the same class of defect as the original Medium 2, now on a major game.
The docs therefore overstate the result: `BENCHMARKS.md:2380` calls the 56
profiles "56 unique launchable games", and `:2377` says unrelated helpers are
rejected when no plausible game binary remains. Neither is true for
Satisfactory, and `docs/benchmarks/2026-12-08-steam-library-scan-summary.json`
has no Satisfactory check.

Fix: add `crashreport`/`report` (and preferably CamelCase token splitting) to
the utility penalty, or make the size preference unable to override an
unmatched/helper binary; add a synthetic Satisfactory layout asserting that
`FactoryGameSteam*.exe` is chosen and `CrashReportClient.exe` is not. Until
then, Medium 2 remains open.

### Low 1 — Launcher warnings are still hidden after a successful scan

The discovery API/CLI now reports the five shared-executable warnings and the
two no-executable warnings, but `App::ScanSteamLibrary` did not change
(`app.cpp:804-836`). It appends a warning to the status only when
`discovery.games.empty()` or an import error exists. On the real scan all ten
warnings are in the JSON/console, but the launcher status shows only the 56
game/import counts and no shared/no-executable warning. The synchronous scan is
now documented in `KNOWN_ISSUES.md:573-575` and measured at 420 ms, which is
acceptable for the current scope; a worker thread/progress state remains a
future improvement. The warning visibility residual is still worth a follow-up
because M3's "warn instead of silently dropping" is only fully visible in the
CLI.

### Low 2 — Manifest/parser residuals from the previous Low 1

The unsafe/empty installdir and invalid-StateFlags fixes are verified. Remaining
permissive cases:

- A **missing** `StateFlags` key is still treated as installed: the code only
  checks the flags when `values.find("stateflags") != values.end()`
  (`library_discovery.cpp:428-438`). `KNOWN_ISSUES.md:570` says StateFlags
  "must parse and include installed (4)", and `BENCHMARKS.md:2372-2373` says
  entries that do not include installed are skipped; both overstate the
  missing-key case.
- Empty `appid` or `name` values are accepted; only absence is checked
  (`:421-427`). An empty name becomes "Game" in `AddProfileFromGame`.
- The VDF/ACF parsers remain regex-based: duplicate keys are last-wins with no
  warning, a truncated ACF containing the required pairs is accepted, the old
  `libraryfolders.vdf` numeric format is unsupported, `.acf` extension matching
  is case-sensitive (`:409-410`), `ReadText` has no size cap, and directory
  iteration errors can `break` silently (`:404-406`).
- `installdir` is now safely relative, but a junction/symlink inside
  `common` can still lead outside the lexical install directory; this is a
  low-risk read-only boundary issue, not a write path.

These are Low for the local-manifest, read-only scope, but the missing
StateFlags contract and the ACF/old-VDF cases should either be fixed or
documented accurately.

### Low 3 — `--scan-steam` still accepts generic option flags

The targeted mode flags are fixed (validation, game-exe/game-args and the five
gate flags exit 2). Generic options are still silently ignored: `--scan-steam
--gpus 0`, `--width 1920` and `--iterations 2` all ran the scan and exited 0.
The JSON `success` field and exit 0 still mean only "a Steam root directory
exists" (`main.cpp:657,715`); a root with no usable libraries/games reports
success, and console warnings are not printed when `steam_found` is false.
This is a usability/CLI-contract residual, not a scan correctness problem.

### Low 4 — Docs, tests and summary still have residual overstatements

- `BENCHMARKS.md:2380` "56 unique launchable games", `:2377` "unrelated helpers
  ... rejected" and the same 56-game count in `TASKS.md:131`,
  `PROJECT_STATE.md:78` and `CHANGELOG.md:820` are contradicted by the
  Satisfactory crash-reporter profile; the count is 56 unique executables, not
  56 confirmed game binaries.
- `CHANGELOG.md:821` still says "Synthetic VDF/ACF tests cover malformed
  input"; the expanded test has malformed VDF input but valid ACF inputs.
- `KNOWN_ISSUES.md:570` "StateFlags must parse and include installed (4)" vs
  the missing-key behaviour above.
- The unit test exercises the missing-exe/traversal/empty/invalid/shared/
  Unicode paths but asserts only `warnings.size() >= 5` (`tests:851`); it
  does not assert the specific warning text. The comment at `tests:884` says
  "different case", but the test only replaces backslashes with slashes
  (`tests:889-892`); the external harness verified case-insensitive matching,
  so this is a misleading test comment/test gap, not a code failure.
- The scoring changes have no synthetic regression fixture for the real
  tool-heavy layouts (Black Mesa/P2CE/Satisfactory), which is how the
  Satisfactory crash-reporter pick escaped.
- The summary is UTF-8/path-free/count-correct, but still records only
  `warning_count` and no warning reasons, and its checks cover Black Mesa,
  P2CE and Subnautica but not Wallpaper, SteamVR or Satisfactory. The archived
  evidence therefore cannot by itself verify all claimed corrected picks.
- The "four path components" wording remains ambiguous: the code accepts a file
  three nested directories below the install root (four components including the
  file name) and rejects the next level. This is unchanged from the previous
  review's Low 4.

### Low 5 — 32-bit variant preference

Wallpaper Engine resolves to `wallpaper32.exe` even though `wallpaper64.exe`
exists. Both are plausible game binaries; the 32-bit choice is deterministic
because both suffer the same `-15` suffix penalty and the lexical tie-break
prefers `wallpaper32`. The profile is launchable, but a mild 64-bit preference
would be preferable for a 64-bit Windows launcher. This is a Low quality
residual, not a blocker.

## Closure status

- **Original Medium 1 (idempotency): closed.** The unit test's
  Unicode/forward-slash second import is 0/3 with four profiles, and the
  independent real-registry harness imports 56 then 0/56, with no duplicate
  executables. Canonical path storage and the case-insensitive wide key are
  verified.
- **Original Medium 2 (executable selection): not closed.** The named corrected
  picks are verified, but Satisfactory still imports `CrashReportClient.exe`;
  the scoring regression and the "56 launchable games" docs claim remain open.
- **Original Medium 3 (shared executables): closed at discovery/CLI/data
  level.** The scan reports 66 manifests, 61 apps with executables, 56 unique
  games, 5 shared and 10 warnings; five shared warnings are emitted, and the
  docs and summary use the new counts. The launcher still hides those warnings
  after a successful import (Low 1).
- **Original Low 1 (manifest validation): partially closed.** Unsafe/empty
  installdirs and invalid StateFlags are fixed; missing StateFlags, empty
  appid/name, malformed ACF/duplicate keys/old VDF and the other parser cases
  remain.
- **Original Low 2 (UI/sync): partially closed.** The synchronous ~0.4 s
  behaviour is documented and measured; warning visibility in the launcher is
  unchanged.
- **Original Low 3 (CLI): partially closed.** The explicitly requested mode
  flags are rejected; generic options and root-only success semantics remain.
- **Original Low 4/Low 5 (docs/evidence): partially closed.** Counts, UTF-8
  names and path-free evidence are fixed; the 56-launchable wording, stale ACF
  test claim, StateFlags wording, warning reasons/check coverage and the test
  comment remain.

## Decision

**Follow-up accepted as an experimental improvement, but T-014 is not closed.**
The original Medium 1 and Medium 3 are verified closed (Medium 3 with a
launcher-warning residual). The original Medium 2 remains open because a major
installed game, Satisfactory, is still given a crash-reporter profile; the same
class of wrong-binary defect the original review raised. The docs and summary
must not describe the 56 profiles as 56 confirmed launchable games until that is
fixed and tested.

No Critical or High defect was found: discovery is read-only, import only adds
profiles, no game files are modified, and no DRM/anti-cheat behaviour changed.
The remaining work is the Satisfactory/utility scoring fix, launcher warning
visibility, the parser/documentation residuals, and a regression fixture for
tool-heavy game layouts. Keep the feature experimental and T-014 open until
those are addressed.

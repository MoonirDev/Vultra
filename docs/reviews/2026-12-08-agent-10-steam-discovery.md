# Agent 10 review — T-014 Steam library discovery and import

## Scope

Independently reviewed HEAD `7cefdc2` (evidence archive) and implementation
commit `906d77d846e1` ("Add Steam library discovery and import (T-014)"). The
review covers:

- `src/launcher/library_discovery.hpp/.cpp` — registry root, `libraryfolders.vdf`
  and `appmanifest_*.acf` parsing, installed-state filtering, executable
  resolution, warnings, idempotent import.
- `src/launcher/library.cpp/.hpp` — `AddProfileFromGame` and the
  `AddProfileFromExecutable` refactor.
- `src/launcher/app.cpp/.hpp`, `src/launcher/ui.cpp/.hpp` — the launcher
  "Scan Steam library" action and button.
- `src/cli/main.cpp` — `--scan-steam`, JSON report, mode exclusivity, exit
  codes, GPU independence.
- `tests/vultra_tests.cpp`, `tests/CMakeLists.txt`, `CMakeLists.txt`.
- T-014/T-014a docs and `docs/benchmarks/2026-12-08-steam-library-scan-summary.json`.

Out of scope: GOG/Epic discovery, storefront launch URIs, UI automation
(T-014a), and launching games through the translation path. Steam-only
heuristics are expected for this task. No source code was modified. An
independent diagnostic harness was compiled under `%TEMP%` from the exact
reviewed sources to exercise edge cases that the unit test does not cover; it
lives outside the repository and the worktree remains clean apart from this
review file.

## Evidence checked

### Discovery and parsing

- `DiscoverSteamLibrary` reads `steamapps/libraryfolders.vdf` with a regex for
  `"path"` pairs and every `appmanifest_*.acf` with a second regex for quoted
  key/value pairs (`library_discovery.cpp:65-100`). `UnescapeVdf` handles `\\`
  and `\"` (`:44-55`). Nested braces are not parsed; all matching pairs are
  flattened, so nested duplicate keys are last-wins.
- The Steam root comes from HKCU `SteamPath`, then
  `HKLM\Software\WOW6432Node\Valve\Steam\InstallPath`
  (`library_discovery.cpp:270-295`). The reported root on this machine is a
  forward-slash path (`c:/.../steam`), which matters for import idempotency
  (Medium 1).
- Installed filtering checks `StateFlags & 4` (`library_discovery.cpp:225-235`).
  A missing `StateFlags` is treated as installed; an invalid value produces a
  warning and is still imported (both confirmed with the harness).
- Missing/empty manifest fields: absent `appid`/`name`/`installdir` is a warning
  (`:218-224`), but empty values are accepted. Empty `installdir` makes the
  install directory `steamapps/common` itself; an absolute or `..` installdir
  escapes `common` because the path is never normalised or validated
  (`:236-243`). The harness imported `common\stray.exe` and
  `common\..\..\outside\escaped.exe` in these cases.
- The VDF parser only understands the modern `"path"` form. The older
  `libraryfolders.vdf` format with `"1" "D:\\SteamLibrary"` pairs would produce
  "contains no usable library paths" and fall back to the default library.
  Iterator errors and an unreadable per-library directory are only partly
  surfaced (`:202-211`).

### Executable selection

- Search is bounded to three nested directories below the install root: a file
  at depth 3 is accepted, depth 4 is skipped (`library_discovery.cpp:129-135`).
  The harness confirmed exactly this boundary. The docs' "four path components"
  wording is accurate only if the file name is counted as the fourth component;
  "depth 4" in TASKS/commit text is ambiguous.
- Scoring is `100 - 10*depth` plus `+25` for a substring name match in either
  direction, `+3` for `shipping`, `+2` for `win64`; ties keep the first
  directory entry encountered (`:142-154`). Directory iteration order is
  unspecified and the code does not sort candidates, so equal-score ties are
  filesystem-order dependent.
- Exclusions are broad substring matches: `unins`, `uninstall`, `crash`,
  `unitycrashhandler`, `dxsetup`, `vc_redist`, `vcredist`, `setup`, `launcher`,
  `activation` (`:102-111`). `installer` is missing, while any game executable
  containing `crash` (for example a Crash Bandicoot binary) would be rejected.
- A per-executable path set suppresses duplicate executables across manifests
  (`:252-254`) without a warning. On this machine this silently collapsed five
  distinct installed apps (see Medium 3).
- Discovery is read-only. It calls `is_directory`, `directory_iterator` and
  `recursive_directory_iterator` with `skip_permission_denied`, and does not
  follow directory symlinks. Symlink/junction and denied-access behaviour is
  not covered by a test, but the three-directory depth cap bounds recursion.

### Import

- `ImportDiscoveredGames` builds an "already present" set from
  `ToLower(profile.executable)` and compares it with
  `ToLower(game.executable.lexically_normal().string())`
  (`library_discovery.cpp:301-313`). `AddProfileFromGame` stores
  `platform::Utf8FromWide(executable.wstring())` (`library.cpp:81-101`).
  The two spellings are not equivalent on Windows for forward-slash roots or
  non-ASCII paths; this is the root cause of Medium 1.
- Profile IDs are generated by `MakeProfileId`, which suffixes existing IDs
  (`library.cpp:36-60`). Repeated import therefore creates `-2` profiles rather
  than overwriting; no ID collision was observed.
- Each imported profile gets source text "Imported from Steam app <id>. Games
  launch unmodified." and `api`/`strategy` `auto` (`library_discovery.cpp:315-327`).
  Save failures are collected in `ImportSummary::errors` and import continues.
  The unit test checks the notes and a second import, but not a save failure or
  an error display.
- The `AddProfileFromExecutable` / `AddProfileFromGame` refactor is
  behaviour-preserving: the file-existence check, default name, notes and
  `profile_name` output are unchanged, and the new function reuses the same
  `MakeProfileId` and `SaveProfile` path (`library.cpp:64-101`). No regression
  was found in the manual-add flow.
- Import writes only the profile store under the Vultra data directory. No game
  file, Steam file, DRM component or anti-cheat component is touched, and the
  existing `LaunchProfile` path is unchanged (plain `CreateProcessW`).

### Launcher and CLI

- The library page adds a secondary "Scan Steam library" button, disabled while
  `vm.busy` (`ui.cpp:823-830`). `App::ScanSteamLibrary` runs
  `DiscoverSteamLibraryFromRegistry` and `ImportDiscoveredGames` directly on the
  UI thread (`app.cpp:804-836`). It neither sets `vm_.busy` nor checks
  `client_.busy()`. Measured end-to-end scan time on this machine was 359 ms for
  66 manifests, so the current block is short; a cold or network library could
  be much slower.
- On success the status reports discovered/imported/skipped counts. Warnings are
  shown only when no game was discovered; the real scan's three warnings are not
  visible after a successful import (`app.cpp:816-832`).
- `RunSteamScan` writes schema-1 JSON with tool, build, timestamp, Steam root,
  library roots, games (app ID, name, executable, install directory) and
  warnings (`main.cpp:650-716`). The report is a diagnostic and intentionally
  contains local paths.
- `--scan-steam` dispatch occurs before Vulkan/GpuInfo initialisation
  (`main.cpp:1267-1290`; GPU enumeration is at `:2338`), so the scan has no GPU
  requirement. Exit codes are 0 for "Steam root found", 3 for "not found" and 2
  for write failure/mode conflict (`:715`, `:710`). The "success" JSON field is
  simply `steam_found` (`:657`); a root without `steamapps` or a scan with zero
  games still reports success/exit 0.
- Mode exclusivity rejects the enumerated primary modes, including
  `--list-gpus` and `--benchmark` (tested, exit 2), but `--scan-steam
  --validation` and `--scan-steam --game-exe foo.exe` are accepted and silently
  ignore those options (tested, exit 0). The later `--game-exe` validation at
  `:1293-1298` is never reached because the scan returns first.

### Tests and docs

- The only new test is `steam_library_discovery_and_import`
  (`tests/vultra_tests.cpp:756-852`). It covers two library roots (via the VDF),
  one installed and one uninstalled manifest, a nested executable
  (`bin/win64`), import notes, a second identical import, and a VDF truncated in
  the middle of a `"path"` value. It does not contain an installed manifest with
  no executable; the "missing executable warning" claim in `TASKS.md:131` and
  `BENCHMARKS.md:2389-2390` is not exercised. No malformed ACF is tested
  (`CHANGELOG.md:821` overstates "malformed VDF/ACF"). There is no test for
  forward-slash roots, non-ASCII paths, empty/absolute/`..` installdirs, invalid
  or missing `StateFlags`, duplicate keys, the depth boundary, exclusions,
  shared executables, or partial save failures.
- The archived summary
  (`docs/benchmarks/2026-12-08-steam-library-scan-summary.json`) is valid JSON
  with 58 game entries, three check booleans and `raw_paths_omitted: true`. A
  regex/manual search found no drive letters, user names, `SteamLibrary` or
  `program files` strings; the path-free claim holds.
- The summary's build string matches the reviewed build
  (`Vultra 0.1.0 (Release, build 2026-12-08T22:04:07Z 906d77d846e1)`), and a
  fresh scan three minutes later reproduced 3 libraries, 58 games and 3
  warnings. The summary does not archive warning texts, so the warning
  description in `BENCHMARKS.md:2381` cannot be checked from the evidence.
- The summary's non-ASCII game names are double-encoded: bytes for
  `Generation Zero®` are `C3 82 C2 AE` (UTF-8 for `Â®`) and `HELLDIVERS™ 2`
  contains `C3 A2 E2 80 9E C2 A2` (UTF-8 for `â„¢`). The CLI's own report is
  correct UTF-8 (`C2 AE`, `E2 84 A2`), so the damage happened when the summary
  was generated, most likely by reading the report with the ANSI code page and
  re-encoding it.
- Docs are honest about Steam-only scope, non-game imports (Blender), no launch
  URIs/UI automation and the four-component search limit (with the wording
  caveat above). `KNOWN_ISSUES.md:562-568` is a reasonable summary, but it
  repeats the inaccurate "shallowest name-matching executable" rule and the
  "58 installed apps" count.

## Findings by severity

### Critical

None.

### High

None.

### Medium 1 — Import is not idempotent for forward-slash roots or non-ASCII paths

This is the most important finding because idempotent import is an explicit
T-014 deliverable.

`ImportDiscoveredGames` compares two different path encodings
(`library_discovery.cpp:301-313`): the stored profile is UTF-8 produced by
`Utf8FromWide` (`library.cpp:91`), while the lookup key is
`game.executable.lexically_normal().string()`, which is the native ANSI narrow
form on Windows. `lexically_normal` also changes separator spelling. Equality
therefore fails whenever the executable path contains a non-ASCII character or
the Steam root uses forward slashes.

The real registry `SteamPath` on this machine uses forward slashes. Two C:-root
games consequently produce mixed paths of the form
`c:/.../steam\steamapps\common\...` in the scan report. The independent harness
linked the exact reviewed sources and imported the real registry discovery twice
into a scratch `ConfigStore`:

```
[real-twice] steam_found=1 games=58 first(imported=58,skipped=0)
             second(imported=2,skipped=56) profiles=60
  duplicate exe x2: .../SteamVR/.../steamvr_media_player.exe
  duplicate exe x2: .../Steamworks Shared/.../NDP452-...exe
```

A synthetic executable path containing `é` reproduced the same result:
`discovered=1 first(imported=1) second(imported=1) profiles=2`, with both
profiles storing identical UTF-8 executable strings. The unit test passes only
because `fs::temp_directory_path()` is ASCII and backslash-separated.

Impact: the launcher's "Scan Steam library" button creates two duplicate
profiles (SteamVR and Steamworks Common Redistributables) on every second scan
on this machine, and any game under an accented/non-ASCII install path duplicates
on every scan. This directly contradicts "imports profiles idempotently"
(`BENCHMARKS.md:2384-2385`), `ARCHITECTURE.md:465-467` and `TASKS.md:131`.
The duplicate IDs are suffixed (`steamvr-2`), so no profile is overwritten, but
the library accumulates noise.

Required fix: compute one canonical comparison key from the wide path (or a
UTF-8 `u8string`), normalise separators and case, and use it for both the stored
representation and the existing-profile set. Prefer `weakly_canonical`/file
identity where available to also cover `..`, symlinks and short names. Add
regression tests with a forward-slash root and a non-ASCII path; both currently
fail.

### Medium 2 — Executable selection picks wrong binaries and ties are filesystem-order dependent

The re-run on the same build/machine found several incorrect selections:

- Black Mesa → `bin\blackmesa_publish.exe` instead of the root `bms.exe`. The
  publish tool's normalized stem contains the game name and earns `+25`, enough
  to beat the shallower real executable (`library_discovery.cpp:142-154`).
- Portal 2: Community Edition → `bin\win64\bspzip.exe` instead of
  `bin\win64\p2ce.exe`. Both have equal scores; the first directory entry wins
  (`:151`), which is unspecified filesystem order.
- Subnautica: Below Zero → `Subnautica32.exe` instead of the 64-bit
  `SubnauticaZero.exe`; equal score, first entry wins.
- tModLoader → `dotnet\dotnet.exe`; this install has no `tModLoader.exe`, so the
  heuristic falls back to the .NET runtime.
- Wallpaper Engine → `installer.exe`; `installer` is not in the exclusion list
  and ties with `wallpaper32.exe`/`wallpaper64.exe`.
- SteamVR → `tools\steamvr_media_player\win64\steamvr_media_player.exe`
  (name-match bonus) rather than `bin\win64\vrstartup.exe`.
- Steamworks Common Redistributables → a .NET redistributable installer under
  `_CommonRedist\DotNet\4.5.2\`.

Only the three games named in the task (20MTD, ATLYSS, Aperture) were verified
by the implementation author, and those did resolve correctly. The broader
library shows that the heuristic cannot be described as "shallowest
name-matching executable wins" (`BENCHMARKS.md:2376`, `KNOWN_ISSUES.md:563-564`):
the score is a weighted depth/name/substring rule, and a deeper helper with the
game name in it can outrank the real binary. `crash` as a substring exclusion is
also broad enough to reject a legitimate game binary.

Impact: an imported profile can launch a level editor, packaging tool, 32-bit
variant, runtime or installer instead of the game. Launching is still an
explicit user action and no game file is modified automatically, but the
profile's executable is wrong. Fix candidates: deterministic candidate sort
(exact name, depth, 64-bit preference, lexical path), exact/whole-token name
matching instead of arbitrary substring, a narrower helper-exclusion list that
includes `installer`, and either a candidate choice or a "review executable"
surface. At minimum the heuristic result must be documented as unverified per
game.

### Medium 3 — "58 installed apps" is 58 unique executables; five installed apps are silently dropped

Manual audit of the three libraries found 66 `appmanifest_*.acf` files. All 66
have StateFlags with bit 4 set; three are reported as missing install
directories; 63 therefore have an executable. The scan imports 58 because the
per-executable set (`library_discovery.cpp:252-254`) collapses five distinct
apps that share a binary:

- Half-Life 2: Lost Coast, Episode One and Episode Two share `hl2.exe` with
  Half-Life 2.
- Half-Life 2: VR Mod - Episode Two shares `ep1vr.exe` with Episode One.

These are separate Steam apps with separate launch options (the HL2 episodes use
`-game episodic`), but T-014 stores no launch arguments and emits no warning when
it skips a manifest for a shared executable. `TASKS.md:131`, `BENCHMARKS.md:2378`
and `PROJECT_STATE.md:78` therefore report "58 installed apps" when 63 installed
apps have an executable. The count of unique profiles is 58, but the wording
inflates the completeness of the import and hides a real limitation.

Recommendation: report both counts (apps with an executable vs unique
executables/profiles), warn for each collapsed app, and defer shared-binary
launch options (or use Steam launch IDs) to T-014a. Add a two-manifests-one-exe
test.

### Low 1 — Manifest and install-directory validation is permissive

Confirmed with the harness:

- An empty `installdir` is accepted; the scanner treats `steamapps/common` as
  the install directory and imported a stray `common\stray.exe`.
- `installdir` is joined without validation (`library_discovery.cpp:236-243`),
  so an absolute path or `..` escapes `common`; the harness imported
  `common\..\..\outside\escaped.exe`.
- An invalid `StateFlags` value warns but still imports; a missing StateFlags
  imports as installed.
- Duplicate keys are last-wins with no warning, and a truncated ACF that still
  contains `appid`/`name`/`installdir` is accepted.
- The older `libraryfolders.vdf` numeric format is unsupported, `.acf` extension
  matching is case-sensitive, `ReadText` has no size cap, and some directory
  iteration errors `break` silently.

These are malformed-local-input cases and the scan is read-only, so this is a
Low rather than a security blocker. Recommended hardening: require a non-empty,
single-component relative `installdir`, normalise and verify it stays under
`library/common`, treat malformed state flags as "skip + warning", reject empty
required values, and add negative tests. The path-traversal case should also be
documented in K-058 if it is not fixed.

### Low 2 — The UI scan is synchronous and warnings are hidden after a successful import

`App::ScanSteamLibrary` runs discovery and import on the UI thread
(`app.cpp:804-836`); the button is disabled only while a benchmark is busy
(`ui.cpp:826-827`). Measured time was 359 ms for 66 manifests, which is
acceptable for now, but a cold/network library or a large library can block the
message loop for much longer. The action does not set `vm_.busy`, does not offer
progress/cancel, and a second click simply repeats the whole scan (which exposes
Medium 1). Warnings from a successful scan are not shown at all: the real scan
has three missing-install-directory warnings, yet the status only shows
"58 installed game(s) discovered; ... imported". If import errors occur, only
the first is shown (`app.cpp:820-829`).

This can be a follow-up rather than a T-014 blocker. A worker thread plus
`vm_.busy`, a short warning summary and a duplicate-scan guard would be the
natural next step.

### Low 3 — `--scan-steam` option validation and success semantics are loose

`--scan-steam` rejects the main mode flags, but accepting `--validation` or
`--game-exe` with it silently ignores those options because the scan dispatches
before their validation (`main.cpp:1267-1298`; tested exit 0 for both). Several
validation-gate modes are also absent from the conflict list:
`--translation-depth-replay-gate`, `--translation-atlas-replay-gate`,
`--translation-stencil-replay-gate`, `--translation-mrt-replay-gate` and
`--translation-atlyss-preview-gate` all run the scan and exit 0 when combined
with `--scan-steam` (tested), even though their own `--draw-capture-dir`
validation would normally run later. Options such as `--gpus` and `--width` are
likewise ignored. The JSON `success` field and exit 0 mean only that a Steam
root directory exists (`main.cpp:657,715`), not that libraries/games were
resolved; a missing `steamapps` directory still returns success. When
`steam_found` is false, console warnings are not printed (only the JSON contains
them). Document the exit codes and either reject mode-specific options with
`--scan-steam` or explicitly allow them.

### Low 4 — Documentation and test claims overstate coverage; warning description is inconsistent

- `TASKS.md:131` and `BENCHMARKS.md:2389-2390` say the synthetic tests cover a
  missing-executable warning. The test has no such case; it covers a malformed
  VDF, and the missing-executable path works (verified by the harness) but is
  untested.
- `CHANGELOG.md:821` says "VDF/ACF tests cover malformed input"; only the VDF is
  malformed, ACF inputs are valid.
- `BENCHMARKS.md:2381` says the warnings were "the Steamworks redistributable, a
  bonus-content directory and a soundtrack". The archived summary itself lists
  Steamworks Common Redistributables as an imported game, and the fresh rerun's
  three warnings are Cyberpunk 2077 Bonus Content, Portal 2 Soundtrack and
  DELTARUNE Soundtrack. Warning texts are not archived, so the BENCHMARKS
  sentence is unverifiable and contradicted by the rerun.
- The "58 installed apps" wording is addressed in Medium 3; "four path
  components" / "depth 4" is ambiguous; "shallowest name-matching executable"
  does not describe the scoring and is wrong in the Black Mesa/Portal 2 CE cases.
- The Steam-only scope, heuristic non-game imports, and absence of UI automation
  are stated honestly.

Correct the claims and add tests for the paths that are currently only
code-inspected. This is Low in terms of runtime risk but should be fixed before
the task text is treated as acceptance evidence.

### Low 5 — Archived summary encoding and warning detail

The path-free claim is verified, but the archived game names are double-encoded
(see Evidence checked), and the summary records only `warning_count`, not the
warning reasons. The build string and counts match the reviewed build, and the
20MTD/ATLYSS/Aperture check booleans are true, but those booleans do not prove
which executable each app resolved to. Generate the summary with an explicit
UTF-8 read/write (or a BOM) and archive warning reasons without local paths
(e.g. "missing install directory for app 323180") so the warning claim can be
audited. This is an evidence-hygiene issue, not a discovery-code defect.

## Verification performed

1. Checked out `7cefdc2`; `git rev-parse HEAD` matched
   `7cefdc244afb975097e327855c84f34533b11117`; the worktree was clean before the
   review. The binaries in `build/bin` were built after `906d77d` and report
   build `2026-12-08T22:04:07Z 906d77d846e1`, matching the archived summary.
2. Ran `build\bin\vultra_tests.exe`: **105 test(s), 0 failure(s)**. The Steam
   test passes, but its idempotency assertion uses an ASCII backslash temp path.
3. Ran `build\bin\vultra_bench.exe --scan-steam --json
   %TEMP%\vultra-review-steam-scan.json`: exit 0, 359 ms. Output was 3
   libraries, 58 games, 3 warnings. Re-parsed the JSON: `steam_found=true`,
   `success=true`, 58 games, three warnings (Cyberpunk 2077 Bonus Content,
   Portal 2 Soundtrack, DELTARUNE Soundtrack). Confirmed
   `MinutesTillDawn.exe`, `ATLYSS.exe` and
   `game/bin/win64/deskjob.exe` for the three claimed games. The report contains
   full local paths by design; its names are correct UTF-8.
4. Checked CLI exclusivity/errors: `--scan-steam --list-gpus` and
   `--scan-steam --benchmark all` exit 2; `--json` without a value exits 2; an
   unwritable JSON path exits 2 after printing the scan. `--scan-steam
   --validation`, `--scan-steam --game-exe foo.exe` and the five
   `--translation-*-gate` replay flags exit 0 and ignore the extra option
   (Low 3). `--scan-steam` runs before GPU enumeration (`main.cpp:2338`), so no
   Vulkan device is required.
5. Inspected the archived summary with a UTF-8 parser and byte dump: 58 entries,
   3 checks true, no path patterns, `raw_paths_omitted: true`, build matches.
   The non-ASCII names are double-encoded; the CLI report is not.
6. Manually cross-checked the three libraries: 66 manifests, all with
   `StateFlags & 4`; three missing install directories; five additional apps
   share an executable with an already-imported app. This explains 58 profiles
   from 63 installed apps with executables (Medium 3).
7. Compiled a temporary harness from the exact reviewed `library_discovery.cpp`
   and `library.cpp` plus `vultra_core.lib` under `%TEMP%` (no repository
   changes). Results:

   | Case | Result |
   |---|---|
   | Installed manifest, no `.exe` | warning `no launchable executable found`, 0 games |
   | Empty `installdir` | imported `common\stray.exe` |
   | `installdir` = `..\..\outside` | imported an executable outside `common` |
   | Two apps sharing one exe | 2 manifests → 1 game, no collapse warning |
   | Executable at depth 3 / depth 4 | depth 3 imported, depth 4 skipped |
   | Invalid `StateFlags` | warning, game still imported |
   | Non-ASCII executable path imported twice | 1 → 2 profiles (idempotency failure) |
   | Forward-slash root imported twice | 1 → 2 profiles (idempotency failure) |
   | Real registry discovery imported twice | 58 → 60 profiles; SteamVR and Steamworks duplicated |

8. Code inspection for safety: discovery performs no writes; import only writes
   `ConfigStore` profiles; `LaunchProfile` is unchanged and launches the
   executable unmodified with `CreateProcessW`. No DRM, anti-cheat, injection or
   game-file modification was introduced. No unsigned drivers or system changes
   are involved.

## Decision

**Decision: accepted as experimental** for the Steam-only discovery, scanning
and profile-creation scope. It must not be described as "idempotent" or as a
complete "58 installed apps" import until Medium 1–3 are addressed, and it
should not be promoted out of experimental status in its current state.

- Medium 1 is a direct violation of the claimed idempotency guarantee and
  reproduces on this machine (58 → 60 profiles on the second scan); it must be
  fixed, with forward-slash and non-ASCII regression tests, before the feature
  text can use "idempotent".
- Medium 2 and Medium 3 mean the imported profiles are not reliably the intended
  game binaries, and five installed apps are silently omitted. Either fix the
  ranking/determinism and surface collapsed apps, or mark per-game executable
  choice as unverified and require user review; docs must stop implying the
  heuristic picked the correct executable by default.
- Low 1 (path validation), Low 2 (synchronous UI/warnings), Low 3 (CLI option
  handling) and Low 4/Low 5 (docs and evidence) can be follow-ups, but the
  false test-coverage claim and the warning description should be corrected as
  part of closing this task.

No Critical or High defect was found: the scan is read-only, import is
additive, no game files are modified, and no DRM/anti-cheat behaviour changed.
The Steam-only scope and the heuristic nature of the feature are documented;
promotion out of experimental status should wait for Medium 1–3.

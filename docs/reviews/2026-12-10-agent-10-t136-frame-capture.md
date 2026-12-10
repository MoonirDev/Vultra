# Independent review - T-136 frame-range draw capture and chain validation

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: code commit `e95a151` ("Add frame-range draw capture and chain
validation": `CMakeLists.txt`, `src/cli/main.cpp`,
`src/translate/device_wrapper.hpp`,
`src/include/vultra/translate/frame_capture.hpp`,
`src/translate/frame_capture.cpp`, `tests/vultra_tests.cpp`) and evidence/docs
commit `020a50d` ("Record frame-range draw capture and chain validation":
`TASKS.md` T-136, `PROJECT_STATE.md`, `BENCHMARKS.md`, `COMPATIBILITY.md`,
`KNOWN_ISSUES.md`, `CHANGELOG.md`, `docs/GOAL_STATUS.md`,
`docs/benchmarks/2026-12-10-frame-range-capture/`).

Follow-up commits `195d0a3` ("Reset frame manifest per range run and document
target grouping"), `7e6332f` ("Clarify frame-capture test status after
truncation follow-up") and `75e7b15` ("Note frame-capture test status in T-136
row") landed while this review was in progress. They are noted where they
change a finding; they are not independently re-reviewed except for the
specific hunks cited.

## Verdict: accept with required fixes

The normal immediate-context capture path is coherent, the single-draw path is
unchanged when `VULTRA_DRAW_FULL_RANGE` is absent, and the live 0-2 evidence is
genuine: I reproduced the committed report from the still-present capture and
verified both chained pairs byte-for-byte with SHA-256. The validator also
fails closed for the tested missing-manifest, missing-pixel and mismatch cases,
and the CLI exits 2 on an invalid capture.

It is not ready to be treated as a complete frame-coverage validator. Two new
Medium findings affect the core claim and its evidence:

- **M1:** the validator can report `valid=true`, `draw_count=3`,
  `chained_pairs=1` for a three-draw range in which the middle draw was not
  captured (`rtv_ok=0`), and duplicate `frame.txt` entries can fabricate a
  chained pair. It has no expected range/count, so a partial prefix also
  passes.
- **M2:** the report's checksums use a nonstandard FNV-1a offset basis and are
  then stored as JSON doubles. The values in the committed report are rounded
  and do not equal either the code's own hash or the project's
  `vultra::checksum::Fnv1a64` hash of the same files.

M3 (reviewed commit's append-only `frame.txt`) is fixed for the simple reuse
case by `195d0a3`, but its reset placement and stale-subdirectory handling leave
gaps that M1 cannot detect. M4 (metadata-only target grouping) is a real
soundness limitation; it is disclosed at HEAD but is not represented in the
report itself. L1/L2 are small but should be fixed.

Required fixes before T-136 is accepted as complete:

1. Make the range validator fail closed on any uncaptured draw in the requested
   range, duplicate/non-monotonic entries, and prefixes. Persist the requested
   range/expected ordinals; reject `rtv_ok=0` draws inside the range or count
   them as unvalidated and block `valid=true`; break the chain on any gap.
2. Use the shared standard `vultra::checksum::Fnv1a64` and serialize all
   checksums as hex strings via `json::HexU64`; add per-draw `before_checksum`;
   add a known-vector unit test; regenerate or annotate the evidence report.
3. Finish reused-directory handling: reset the manifest only after the first
   draw is actually captured (or write to a new run directory), and remove or
   isolate stale `draw_<ordinal>` content.
4. Either add a stable RTV resource identity to the group key, or label the
   report/grouping as heuristic so `valid=true` is not read as proof of a
   single target.
5. Low fixes: add `translation_frame_validate` to the `translation_mode`
   conflict guard, renumber the duplicate K-062, cap/validate validator input,
   align the `PROJECT_STATE.md` test row, hedge the 0-4 cause wording, and
   state that the range is process-global draw ordinals.

No High finding.

## Method

Line references are to `e95a151` for source and `020a50d` for documentation
unless a later commit or "HEAD" is named; the follow-ups shifted a few lines in
the reset/status area only.

- Static review of `git show e95a151`, `git show 020a50d`, the current source
  and tests, and the follow-up diffs.
- Targeted execution of the existing `build\bin\vultra_bench.exe` (build
  `Vultra 0.1.0 (Release, build 2026-12-10T19:45:42Z
  020a50df57a9-dirty)`) and `build\bin\vultra_tests.exe`; no rebuild.
- Synthetic captures in `%TEMP%` for the validator's `rtv_ok=0` gap and
  duplicate-entry paths, plus the empty-directory error path. The single-draw
  and malformed-manifest conclusions are from code inspection. These review
  artifacts were removed afterward.
- Independent verification of the live 0-2 capture, which was still present at
  `%TEMP%\vultra-20mtd-frame-chain`: SHA-256 equality of
  `draw_0\rtv_after.bin` with `draw_1\rtv_before.bin`, and
  `draw_1\rtv_after.bin` with `draw_2\rtv_before.bin`; recomputation of the
  hashes with the standard and the code's FNV-1a variants.
- Independent reproduction of the 0-4 control, still present at
  `%TEMP%\vultra-20mtd-frame-capture`: `valid=false`,
  `chain_mismatches=1` at the 2-3 pair.
- Recomputation of the committed SHA-256 values in `verification.txt`.
- The only file created or modified is this review file. No source, test or
  tracked documentation file was edited.

## Findings

### M1 (new, Medium) - the validator can validate across uncaptured, duplicate or missing draws

`src/translate/frame_capture.cpp:148` (in `e95a151`) does:

```cpp
if (rtv_ok == 0) continue;
```

The group chain is kept in `groups` (`frame_capture.cpp:156-170`), so the
previous captured draw's `last_after` survives the skipped draw. A later draw
on the same metadata group is compared with the *last captured* draw, not with
the immediately preceding draw. I reproduced the consequence with a synthetic
three-draw capture: draw 0 `rtv_ok=1`, draw 1 `rtv_ok=0` with no pixels, draw 2
`rtv_ok=1` with `draw0.after == draw2.before`. The validator returned:

```text
draw_count=3, target_groups=1, chained_pairs=1, chain_mismatches=0, valid=true
```

That is a normal, not merely malicious, case: a draw with no RTV, a readback
failure, a `DrawAuto` call, a deferred-context draw or a live-replacement skip
all leave a gap. `DrawAuto` consumes an ordinal but never calls
`BeginFullDrawCapture` (`src/translate/device_wrapper.hpp:3216-3226`), deferred
draws use `BeginDeferredDrawCapture`, and `ReplaceCurrentRenderTarget` returns
before `BeginFullDrawCapture` (`device_wrapper.hpp:3115-3117`). In range mode a
replacement skip therefore removes a draw from `frame.txt` entirely, which the
validator cannot detect.

Duplicate entries are also accepted. `frame_capture.cpp:95-105` records every
`draw=`/`dir=` line without checking uniqueness, and `frame_capture.cpp:107-110`
only requires two entries. I listed the same no-op draw twice in `frame.txt`
(before == after). The validator returned `draw_count=2`, `chained_pairs=1`,
`valid=true`. At `e95a151` duplicate lines are reachable through the
append-only `frame.txt` described in M3; whether a given duplicate sequence
passes or fails depends on the order and pixel contents, but the validator
should reject duplicates rather than count them as draws.

There is no expected range/count anywhere in the manifest. A process killed
after two of three draws leaves a two-line `frame.txt` that can pass. A prefix
of the requested range is indistinguishable from a complete capture.

Required fix: persist `range_start`/`range_end` (or the expected ordinal set) in
`frame.txt` or a sidecar; reject duplicate ordinals, duplicate directories and
non-monotonic ordinals; require every expected ordinal to be present; treat any
`rtv_ok=0` or missing-pixel draw inside the range as invalid, or count it as an
explicit `unvalidated_draws` field that prevents `valid=true`; reset/break the
chain on any gap. Add tests for all of these; the existing test only covers the
contiguous happy path and a single mutated-before negative
(`tests/vultra_tests.cpp:7219-7273`).

### M2 (new, Medium) - checksums are nonstandard and the JSON report rounds them

`src/translate/frame_capture.cpp:31-38` defines a local `Fnv1a64` with the
offset basis:

```cpp
uint64_t hash = 1469598103934665603ull;
```

The standard FNV-1a 64-bit offset basis, used by the project's shared utility
(`src/include/vultra/core/checksum.hpp:10-13`) and by nearly every other
capture/checksum implementation in the tree, is `14695981039346656037ull`.
The new code therefore produces a different hash despite the name. (The same
19-digit value exists in `src/core/config.cpp:130`; the new code copied the
nonstandard variant rather than the shared utility.)

The report then passes `uint64_t` values directly to `json::Value`
(`frame_capture.cpp:205-206,219`). `json::Value` stores all numbers as `double`
(`src/include/vultra/core/json.hpp:15-16,67`); serialization prints a double for
values outside its integer window (`src/core/json.cpp:333-342`). The header
itself says "64-bit checksums are serialized as hex strings to avoid precision
loss." The new report violates that convention.

The effect is visible in the committed report. Recomputing the code's own
(custom-basis) hash from the still-present capture gives:

| File | Code's actual hash | Committed report |
|---|---:|---:|
| `draw_0\rtv_before.bin` | 1114450105632277379 | 1114450105632277376 |
| `draw_1\rtv_after.bin` | 8259445772911166339 | 8259445772911166464 |
| `draw_2\rtv_after.bin` | 13212781779363665820 | 13212781779363665920 |

The report values are the nearest representable doubles. With the project's
standard `vultra::checksum::Fnv1a64`, the same files hash to different values
again (e.g. draw 0: `10940092884356784933`). The chain comparison itself uses
`memcmp` on raw bytes, so `valid=true` is not affected; the published checksum
fields are simply not file hashes and cannot be cross-checked with the project
checksum utility.

Required fix: use `vultra::checksum::Fnv1a64` and `json::HexU64` for
`first_before_checksum`, `last_after_checksum` and every per-draw checksum; add
a per-draw `before_checksum` (the report currently has only `after_checksum`,
so the chain cannot be audited from the report alone); add a known-vector test
so a future offset-basis regression fails; regenerate the report or annotate
the existing one as containing rounded values.

### M3 (reviewed commit; Medium, simple case fixed in 195d0a3) - frame.txt is append-only across runs

At `e95a151`, `AppendFrameCaptureLine`
(`src/translate/device_wrapper.hpp:1044-1060`) opens `frame.txt` with
`OPEN_ALWAYS` and `FILE_APPEND_DATA`; nothing truncates it. Reusing the base
directory therefore accumulates `draw=N` lines from every run. Combined with
M1's duplicate handling, a reused directory can produce duplicate entries,
mixed manifests from different runs, and a validator result that is either a
false mismatch or a false pass. The `draw_<ordinal>` subdirectories are also
reused; `CreateDirectoryW` is called without clearing them
(`device_wrapper.hpp:1082-1086` in `e95a151`; `:1087-1089` at HEAD). Files are
overwritten with `CREATE_ALWAYS`
when a capture reaches the write step, but a failed or aborted capture can
leave stale manifests or rtv images behind.

`195d0a3` added, at `src/translate/device_wrapper.hpp:1082-1086`:

```cpp
if (ordinal == range_start) {
    DeleteFileW((std::wstring(directory) + L"\\frame.txt").c_str());
}
```

This closes the simple "rerun 0-2 in the same directory" case. Residual issues
at HEAD:

- The deletion happens before the context check, trigger check and all other
  filters (`device_wrapper.hpp:1084-1086` versus `:1093-1432`). If a draw
  reaches `BeginFullDrawCapture` with ordinal `range_start` but is then rejected
  (for example a deferred indirect draw failing the immediate-context check, an
  env filter, a missing trigger, or a failed directory creation), `frame.txt`
  is cleared but that draw is never appended. If `range_start` is a draw that
  never calls `BeginFullDrawCapture` at all (`DrawAuto`, a deferred normal draw,
  or a live-replacement skip), the manifest is not cleared and stale lines from
  a previous run can remain. Either way, a later pair can still validate as a
  complete range.
- `draw_<ordinal>` contents are not cleared. A capture that fails before
  rewriting `manifest.txt` or the rtv files can leave stale data readable by a
  later validation.
- `CreateDirectoryW(subdirectory, nullptr)` at HEAD
  (`device_wrapper.hpp:1089`; `:1084` in `e95a151`) ignores failure. If a
  *file* named `draw_<n>` exists, both this call and the later
  `CreateDirectoryW(directory)` can return `ERROR_ALREADY_EXISTS`, which the
  code accepts; writes then fail and a `frame.txt` line may still be appended.
  The validator eventually fails on the missing manifest, but the capture
  reports success.

Required fix: reset the manifest only after the first draw is actually
committed (or use a fresh run directory/run token), and clear or isolate the
per-ordinal subdirectories. M1's expected-ordinal check would also catch the
first-draw-skipped case.

### M4 (reviewed docs; Medium at 020a50d, documented at HEAD) - target grouping is metadata-only

`frame_capture.cpp:156-159` builds the group key from
`rtv_format|width|height|samples`. Two different resources with the same RTV
format/extent/samples are one group. This can both hide a target change (two
resources with equal boundary bytes) and manufacture a false mismatch (two
resources whose boundary bytes differ). The 0-4 control is an example of the
latter: its own `rtv_probe.txt` files show draw 2 with
`texture_format=27` and draw 3 with `texture_format=28`, while all five RTVs
are format 28/1920x1080/1 sample. The validator groups them together and
reports a 2-3 mismatch; the byte evidence is at least as consistent with a
same-format resource switch as with a clear/copy.

The 0-2 capture is stronger: all three `rtv_probe.txt` files report
`texture_format=27`, so the three draws are probably one typeless texture with
a UNORM RTV. That supports the 0-2 result, but the report only says
"one target group"; it does not prove resource identity.

`195d0a3` added the necessary caveat to
`docs/benchmarks/2026-12-10-frame-range-capture/README.md:100-104` and
`KNOWN_ISSUES.md:971-983`: the manifest records format/extent/samples but not a
stable resource identity, so the chain check is necessary but not sufficient.
That documentation is honest at HEAD. The JSON report itself has no grouping
caveat, and the schema still exposes only `target_groups`. A consumer reading
`"valid": true` can overread it.

Fix or explicitly accept: add a stable per-draw RTV resource identity (a
capture-local resource ID, or the resource pointer within the capture process)
and include `texture_format` in the key; or add
`"grouping": "rtv_format|width|height|samples"` and
`"resource_identity": false` to the report so the heuristic is visible at the
point of use. If accepted as a documented limitation for this increment, do not
describe `valid=true` as proof of a single target.

### L1 (new, Low) - the CLI mode-conflict guard omits --translation-frame-validate

`src/cli/main.cpp:1600-1619` builds `translation_mode` without
`translation_frame_validate`, while `main.cpp:1655-1656` includes it in
`translation_mode_count`. I ran:

```text
vultra_bench.exe --translation-frame-validate --draw-capture-dir <empty-temp> --list-gpus
```

The binary ran the frame validator (and exited 2 because the empty directory has
no `frame.txt`) instead of rejecting the combination as it does for the other
translation modes. With a valid capture it would exit 0 and silently ignore
`--list-gpus`; the same gap applies to the bridge/present/benchmark conflicts
guarded at `main.cpp:1620-1627`. Add the flag to `translation_mode` and add a
CLI test. The help text for `--draw-capture-dir` (`main.cpp:163`) also mentions
only `VULTRA_DRAW_FULL_DIR`/`VULTRA_DRAW_FULL_INDEX`, not the new
`VULTRA_DRAW_FULL_RANGE` producer.

### L2 (new, Low) - duplicate K-062 ID in KNOWN_ISSUES.md

`020a50d` inserted the new T-136 entry as **K-062** immediately before the
existing T-095 entry, which is also **K-062** (`KNOWN_ISSUES.md:971` and
`:981` in `020a50d`; `:971` and `:984` at HEAD). Existing references at
`KNOWN_ISSUES.md:388,417,924`, `BENCHMARKS.md:3156`, `CHANGELOG.md:1031`,
`DECISIONS.md:950` and `PROJECT_STATE.md:362` mean the T-095 issue. Renumber
the T-136 entry to the next free ID (K-063) and update any T-136 references
that intend it.

### L3 (new, Low) - the validator reads unbounded files and trusts frame.txt paths

`frame_capture.cpp:16-29` reads the entire `frame.txt`, each manifest and each
rtv file into memory with no size cap. `frame_capture.cpp:119` resolves
`base / entry.second`, so a `dir=` value containing `..` or an absolute path
escapes the capture directory. A malicious or oversized capture can force an
unbounded allocation or an uncaught `std::bad_alloc`, and can make the tool read
arbitrary local files (read-only; the validator does not write through those
paths). The CLI is local, so this is Low, but it should fail closed: cap
`frame.txt`/manifest sizes, require `dir` to be exactly `draw_<ordinal>` as a
single relative component, reject absolute/`..` paths, bound the rtv files to a
sane expected size, and catch allocation/parse exceptions to return exit 2.

### L4 (new, Low) - test coverage misses the fail-open cases

`tests/vultra_tests.cpp:7219-7273` covers a valid two-draw chain and a mutated
`rtv_before.bin` negative. It does not cover an `rtv_ok=0` middle draw,
duplicate ordinals/directories, missing manifest, missing pixels with
`rtv_ok=1`, a single-draw range, a stale/reused directory, a malformed
`frame.txt`, the range/count mismatch, or checksum serialization. The
`rtv_ok=0` gap and duplicate cases are exactly where M1 is fail-open, and a
known-vector checksum test would have caught M2. These should be added with the
M1/M2 fixes.

### L5 (new, Low) - the committed evidence cannot recompute the chain by itself, and one chained pair is vacuous

The committed `frame.txt`, manifests, `frame-report.json`,
`validate-output.txt`, `run-environment.txt`, `run-summary.json` and
`verification.txt` are internally consistent; every SHA-256 in
`verification.txt` matches the committed file. The 162 MB binary capture is
explicitly not committed. The report records only `after_checksum` per draw, so
the committed text cannot prove `draw0.after == draw1.before` or
`draw1.after == draw2.before`; the `chained_pairs=2` count comes from the same
code under review. I could verify it because the original capture was still in
TEMP at review time, but that is not durable evidence. Add per-draw
`before_checksum` (as hex) and/or SHA-256 values for the rtv files to the
report/evidence so the chain is auditable without the 162 MB directory.

A second evidence nuance: draw 0 has `viewport=0,0,304x0`
(`manifests/draw_0.txt`) and its `rtv_before.bin` and `rtv_after.bin` are
byte-identical (SHA-256
`788AE0147BDF979A6575938CA2D7D4403788588F7BE2010F03776C968FD1AB49`). The 0-1
pair is therefore a vacuous equality: draw 0 writes no pixels. The 1-2 pair is
the meaningful one (draw 1 after, SHA-256
`17705F08385870D0BF6B251476E2948A08BE0223559858B43ECECE2BC93ED020`, equals
draw 2 before). The README's "two chained pairs pass" is technically correct,
but it should note that draw 0 is a zero-height no-op and that only one pair
exercises a rendered change.

The 0-4 control is honestly marked as not committed in the README and the run
environment (the 0-2 binary omission is also stated in the summary). I found the
still-present capture and reproduced
`draw_count=5`, `target_groups=1`, `chained_pairs=0`, `chain_mismatches=1`,
`error="draw chain mismatch"`, exit 2, so the control claim is true. However,
the cause is stated too specifically in some docs: `COMPATIBILITY.md:46` and
`docs/GOAL_STATUS.md:121` say the 0-4 run fails "because clears/copies are not
captured", and `KNOWN_ISSUES.md:971-979` says it fails "for this reason", while
the README says "an intervening operation or target change". The rtv probe data
points to a same-format resource switch (draw 2 `texture_format=27`, draw 3
`texture_format=28`), and the validator cannot distinguish a clear from a
target change. Use the hedged "intervening operation or target change" wording
everywhere, or instrument the gap.

Finally, `PROJECT_STATE.md:72` still says "Unit tests | 154/154 pass" while the
same file's frame row (`PROJECT_STATE.md:93`) correctly says the truncation
rebuild had four Smart App Control blocks (`150/154`). The rows should agree or
the unit-test row should say "154/154 on the pre-truncation build".

### L6 (new, Low) - "frame-range" is a process-global draw ordinal range, not a detected frame

`VULTRA_DRAW_FULL_RANGE=start-end` filters on the global `NextDrawOrdinal`
counter (`src/translate/device_wrapper.hpp:2878-2880`), not on
`NextFrameDrawOrdinal`. The 0-2 run is the first three draw calls after process
start; the draw-log excerpt shows indices 0-16 with no frame-reset marker. The
docs call this "frame-level" and a "frame directory" without stating the
semantics. State "global draw ordinal range (not a detected frame boundary)" in
the README/TASKS/K-062. This also qualifies "each draw in the inclusive range":
`DrawAuto` consumes an ordinal without capture, deferred draws use a different
path (and a deferred indirect draw reaches `BeginFullDrawCapture` only to fail
the immediate-context check after the range subdirectory handling), and live
replacement can skip a draw before `BeginFullDrawCapture`.

### L7 (new, Low) - no range-width/disk cap and no precedence rule for VULTRA_DRAW_FULL_INDEX

Range mode bypasses the one-shot guard (`device_wrapper.hpp:1429-1432`),
so it does not stop after one capture; absent the filter/entry-point gaps noted
in M1/L6, it captures every draw in the range. There is no cap or warning; the
0-2 evidence is 162 MB for three 1080p draws (about 54 MB per draw), so a large
ordinal range can fill the disk and perturb the game for a long time. The
environment variable is opt-in, but a documented cap (for example 4096 draws)
or a startup warning and a disk estimate would prevent accidents. Also, when
both `VULTRA_DRAW_FULL_RANGE` and `VULTRA_DRAW_FULL_INDEX` are set, range mode
wins because `range_capture` is included in `filtered`
(`device_wrapper.hpp:1219-1224`) and the index target check is bypassed; the
README only says the single-draw path is unchanged when the range is absent.
Document the precedence or reject the combination.

### L8 (new, Low) - invalid-report counts and empty-image checksums are inconsistent

`ValidateCapturedFrame` fills `result.draws` before it returns early on a
missing manifest or `rtv_ok=1` missing pixels (`frame_capture.cpp:121-153`),
but `draw_count` and `target_groups` are only assigned after the loop
(`frame_capture.cpp:172-173`). The CLI serializes and writes the result even
when `valid=false` (`src/cli/main.cpp:2008-2025`), so an invalid report can show
`draw_count=0`, `target_groups=0` next to a non-empty `draws` array and a
nonzero `chain_mismatches`. The test does not exercise an early-return report.

Similarly, a missing `rtv_after.bin` with `rtv_ok=1` gets
`summary.after_checksum = Fnv1a64(empty)` (`frame_capture.cpp:142`), which is
the FNV offset basis (nonzero) even though `has_after=false`
(`frame_capture.cpp:140-142,149-152`). Set the checksum to 0 for an empty image
or omit the field. These are report-consistency issues, not `valid`-decision
issues.

### Nits

- `CMakeLists.txt:448` is not indented like its neighbours.
- `src/translate/frame_capture.cpp:3` includes `<algorithm>` but uses no
  algorithm; remove it.
- `frame_capture.hpp` has no before-checksum field; add one with the M2 fix.
- `--draw-capture-dir` help (`src/cli/main.cpp:163`) should mention
  `VULTRA_DRAW_FULL_RANGE`.

## Verified-correct points

- **Single-draw path when RANGE is absent.** `range_capture` is false, so
  `filtered` is unchanged (`device_wrapper.hpp:1219-1224`), the
  `VULTRA_DRAW_FULL_MATCH_SKIP` block runs only in `if (!range_capture)`
  (`:1400-1412`), the one-shot `captured` guard is
  `if (!range_capture && captured.exchange(true))` (`:1429-1432`), the
  directory is not rewritten, and `EndFullDrawCapture` appends a frame line
  only when `ParseFullDrawRange` succeeds (`:1810-1815`). I found no
  behavioural regression on the single-draw path. The proxy tests could not be
  executed in this review because Smart App Control blocks the freshly linked
  proxy binaries; the evidence docs record a 154/0 pre-truncation run that
  covered them.
- **Range inclusion and gating.** Start/end are inclusive; draws outside the
  range return false before any capture; malformed ranges fail closed (no
  captures) because `ParseFullDrawRange` returns `start=1,end=0`. The latter is
  silent; see L7.
- **Capture ordering.** `BeginFullDrawCapture` captures the before RTV at the
  end of Begin (`device_wrapper.hpp:1642-1644`), the real draw executes, and
  `EndFullDrawCapture` captures the after RTV (`:1650-1652`), writes
  `manifest.txt` (`:1783`) and only then appends `frame.txt` (`:1810-1815`).
  The subdirectory is named `draw_<ordinal>` and the appended line matches it.
- **One-shot and skip semantics.** The `captured` guard and the match-skip
  filter are bypassed only in range mode; the `filtered` boolean includes
  `range_capture` so the index target check does not reject range draws. The
  other filters (stencil, MRT, VB, CB, SRV, shader hash, trigger, min
  instances) still apply and can create unrecorded gaps; this is part of M1/L6.
- **Validator happy path and exit codes.** Missing/empty `frame.txt`, an entry
  without `dir=`, a missing manifest, `rtv_ok=1` with missing before/after
  pixels, a chain mismatch and a capture with no chained pair all return
  `valid=false`; the CLI prints the JSON, writes it, and returns 2 on
  `!result.valid` (`src/cli/main.cpp:2005-2031`). A valid capture returns 0.
  Mismatches are checked before the "no chained pairs" error
  (`frame_capture.cpp:178-185`), so a mismatching capture reports
  `draw chain mismatch`.
- **JSON scalar types.** `valid` is a bool, `error` a string, the counts are
  numbers, `vs`/`ps` are strings. Only the 64-bit checksum fields are wrong
  (M2).
- **Evidence integrity.** The committed `frame.txt`, three manifests,
  `frame-report.json` and `validate-output.txt` match the files the live
  0.1.0 build produced (I compared hashes; all seven listed SHA-256 values in
  `verification.txt` match). The report is `valid=true`, `draw_count=3`,
  `target_groups=1`, `chained_pairs=2`, `chain_mismatches=0`. I independently
  confirmed the two pixel equalities with SHA-256:
  `draw_0.after == draw_1.before` and `draw_1.after == draw_2.before`. The
  target is 1920x1080 format 28, one sample, in all three manifests. The
  captured range is the first three global draw ordinals.
- **Test status.** `build\bin\vultra_tests.exe` registered 154 tests and
  `frame_capture_validation_checks_rtv_chain` passed. The current binary
  reports 4 failures: `staged_proxy_stages_and_cleans_up`,
  `d3d11_proxy_exports`, `live_renderer_abi_errors` and
  `live_renderer_rejects_malformed_capture`. The CodeIntegrity operational log
  has event 3077 entries at the same time, and the failure sites are
  `module != nullptr` (`tests/vultra_tests.cpp:7330,7761`), consistent with
  Smart App Control blocking freshly linked proxy/live-renderer binaries.
  These are environment blocks, not assertion failures. The reviewed
  `020a50d` docs' unqualified "154 tests, 0 failures" is recorded as the
  pre-truncation build result; `7e6332f` and `75e7b15` now record the truncation
  rebuild as 150/154 with the four SAC blocks, which matches what I observed.
- **Scope honesty.** The README correctly says this is capture coverage and
  chain validation, not Vulkan replay/composition; it discloses the 162 MB
  uncommitted capture, zero shader hashes (DXBC capture disabled), one
  title/range/adapter, and the intervening-operation gap. TASKS,
  PROJECT_STATE, BENCHMARKS, COMPATIBILITY and CHANGELOG repeat the no-replay
  and no-composition limitation. The overclaims are the specific points in
  M4/L5/L6/L2, not a general claim that the frame was translated.

## Evidence assessment

- **Does the evidence support 3 draws, 2 chained pairs, 0 mismatches,
  `valid=true`?** Yes. The committed `frame.txt` and the three per-draw
  manifests are exact copies of the live ones, the report is exact, and the
  live capture was still available for independent SHA-256 verification. The
  two pairs are byte-identical. The caveat is that the 0-1 pair is vacuous
  because draw 0 has a zero-height viewport and does not change the target; the
  1-2 pair is the meaningful one.
- **Are the hashes correct?** The SHA-256 values in `verification.txt` match
  the committed text artifacts. The checksum values in `frame-report.json` are
  not reliable file hashes: M2 shows they use a nonstandard FNV basis and are
  rounded by JSON double storage. Do not use them for provenance or compare
  them with `vultra::checksum::Fnv1a64`.
- **Is the 0-4 control honest?** Yes, the README, run environment and summary
  explicitly say the 0-4 capture is not committed. I found the capture still in
  TEMP and reproduced the failure at 2-3. The stated cause is less certain than
  some docs imply; the probe data suggests a same-format resource switch, and
  the validator's metadata grouping cannot distinguish that from a clear/copy.
- **Is the 162 MB omission acceptable?** For a repository, yes; the README
  discloses it and gives the reproduction environment. For auditable evidence,
  the report should carry per-draw before/after checksums (hex) and/or small
  rtv file hashes so the chain can be checked without the 162 MB directory.
- **Docs overclaims.** Mostly scoped honestly. The specific overclaims are:
  "each draw in the inclusive range" (DrawAuto/deferred/replacement gaps),
  "frame-range/frame-level" (global ordinal range), "one target group" /
  `valid=true` as single-target proof (metadata grouping), "because
  clears/copies are not captured" for the 0-4 control (cause not proven), and
  the stale "154/154 pass" row. The duplicate K-062 ID is a registry defect.

## Answers to the six review questions

1. **Range capture and single-draw regressions.** The normal immediate-context
   path is correct and the single-draw path is untouched when RANGE is absent.
   The `captured` guard, match-skip filter, `filtered` boolean, subdirectory
   creation and frame.txt append ordering all work as described for the happy
   path. Reusing a base directory at `e95a151` duplicates frame.txt lines;
   `195d0a3` fixes the simple case. Stale subdirectories, a reset before the
   draw is known to be capturable, partial prefixes, DrawAuto/deferred/
   replacement gaps, and an unlimited range are the remaining issues (M1, M3,
   L6, L7).
2. **Validator correctness/fail-closed.** It is fail-closed for missing
   manifests, missing pixels with `rtv_ok=1`, and mismatches, and the CLI
   returns 2 on invalid. Error priority is deterministic and fail-closed:
   structural errors (missing `frame.txt`, missing `dir`, missing manifest,
   missing pixels) return before the chain summary, and `draw chain mismatch`
   is checked before "no consecutive draws chain". It is fail-open for
   `rtv_ok=0` gaps, duplicate entries, missing expected ordinals and partial
   prefixes (M1). Grouping is metadata-only and can hide or manufacture target
   changes (M4). File reads are unbounded and `dir=` paths are not confined
   (L3). Checksums are nonstandard/rounded (M2). The mode-conflict guard has a
   gap (L1).
3. **Evidence.** Supported, with the checksum and vacuous-pair caveats. 3
   draws, 1 group, 2 chained pairs, 0 mismatches, `valid=true` confirmed; the
   two pairs confirmed byte-for-byte from the still-present capture. The 0-4
   control is not committed but is honestly disclosed and was reproducible
   from TEMP; the failure is real, the exact cause is not proven. The 162 MB
   binary capture is not committed as stated.
4. **Docs honesty.** Generally honest about capture coverage vs Vulkan
   replay/composition, the uncommitted capture, zero shader hashes and one
   title/range/adapter. The overclaims are the specific points in M4/L5/L6 and
   the stale test status; the duplicate K-062 is a registry error.
5. **Test status.** 154 tests, `frame_capture_validation_checks_rtv_chain`
   passes. The current binary is 154/4, all four Smart App Control environment
   blocks; the reviewed docs' 154/0 refers to the pre-truncation build, and the
   follow-up commits now disclose the truncation rebuild. The count is
   accurate; "0 failures" is accurate only for the recorded pre-truncation
   build.
6. **New High/Medium findings.** M1 (fail-open validation of gaps/duplicates/
   incomplete ranges) and M2 (nonstandard/rounded checksums) are new Medium
   findings. M3 is a Medium in the reviewed commit whose simple append case is
   fixed; M4 is a Medium docs/soundness gap at `020a50d` that is documented at
   HEAD. No High finding.

## Review limits

- This review covers `e95a151` and `020a50d` and the specific follow-up hunks
  in `195d0a3`, `7e6332f` and `75e7b15`. It does not re-review the T-135,
  T-109, T-133 or other unrelated work.
- I used the existing `build\bin\vultra_bench.exe` and
  `build\bin\vultra_tests.exe`; I did not rebuild. The build string was
  `2026-12-10T19:45:42Z 020a50df57a9-dirty` for the bench binary and the test
  binary was the freshly linked 13:46 build; both are close to the reviewed
  source, and the validator's output matched the committed report exactly.
- The independent evidence verification relies on the original capture still
  being present in `%TEMP%`. It is not part of the repository and may be
  deleted; the committed text alone cannot reproduce the pixel chain. I did
  not copy the 162 MB capture into the repository.
- I did not run the game, recapture, or test another title, adapter, range,
  MRT layout, deferred context, DrawAuto path or live-replacement interaction.
  The DrawAuto/deferred/replacement gaps are from code inspection, not from an
  executed capture.
- I did not execute the oversized/malicious-file cases; L3 is from code
  inspection plus small synthetic captures.
- I did not run CTest; the addon-host CTest is known to be Smart App Control
  blocked in this environment.
- The 0-4 cause cannot be proven from the committed metadata; the
  `texture_format` observation comes from the uncommitted `rtv_probe.txt`
  files in TEMP. The docs should keep the hedged wording.
- No source, test or tracked documentation file was modified; this review file
  is the only new file.

## Implementer response

The implementer accepts the verdict and applied the required fixes. The live
20MTD capture was re-run with the hardened proxy/validator; the committed
evidence now uses the `range=0-2` header, project checksums and hex JSON.

| Finding | Response |
|---|---|
| M1 | **Fixed.** `frame.txt` now starts with `range=start-end`; the validator requires that header, the exact draw count, strictly contiguous ordinals from `range_start`, no duplicates, and `rtv_ok=1` for every draw. Missing middle/prefix/suffix draws, duplicate entries and uncaptured targets fail closed. The unit test covers a missing middle draw, duplicate ordinals and `rtv_ok=0`. |
| M2 | **Fixed.** The validator uses `vultra::checksum::Fnv1a64` and emits hex strings via `json::HexU64`; each draw carries `before_checksum` and `after_checksum`. The unit test checks the known values. The re-run report has `first_before_checksum=0x97d30483e5dd6325`, `last_after_checksum=0x87a6eee41880fbd8`; per-draw values and binary SHA-256 are in `verification.txt`. |
| M3 | **Fixed.** The range header/truncation is written only when the first draw is actually captured, after the context/filter checks, not at the top of the function. The `frame.txt` reset is per process; the base directory should still be fresh, and the README says so. |
| M4 | **Fixed.** The JSON report carries `grouping_caveat`: targets are grouped by format/extent/samples, same-shape resources are conflated, and the chain check is necessary but not sufficient. The 0-4 wording is hedged in the README, TASKS, PROJECT_STATE, BENCHMARKS, COMPATIBILITY, CHANGELOG and K-063. |
| L1 | **Fixed.** `translation_frame_validate` is included in the translation-mode conflict count, so `--list-gpus`/other modes cannot be silently combined. |
| L2 | **Fixed.** The T-136 entry is now K-063; the T-095 entry keeps K-062. |
| L3 | **Fixed.** Frame text is capped at 1 MiB and pixel files at 512 MiB; `dir=` entries containing `..`, `:`, or an absolute prefix are rejected. |
| L4 | **Fixed.** The unit test covers the gap, duplicate and `rtv_ok=0` fail-open cases. |
| L5 | **Fixed.** The report has per-draw before/after checksums and the evidence lists the six binary SHA-256 values; the 0-1 pair is documented as vacuous and the meaningful 1-2 pair is called out. |
| L6 | **Fixed.** The README, run-environment and K-063 state that the range is process-global draw ordinals. |
| L7 | **Fixed.** Ranges wider than 512 draws are rejected; the README/run-environment state that the range takes precedence over `VULTRA_DRAW_FULL_INDEX`. |
| L8 | **Fixed.** `draw_count` is set from the parsed frame entries before later errors, and missing/oversized pixel files get explicit errors. |

The 0-4 control remains uncommitted and its exact cause is not proven; the docs
keep the clear/copy-or-resource-switch hedge. The 162 MB binary capture is not
committed; the committed text and hashes are the evidence, with the original
capture reproducible from the recorded environment. Test status: 154 tests,
0 failures on the final full rerun; the latest post-build rerun was 150/154
because Smart App Control blocked four freshly linked proxy/CLI binaries, and
`frame_capture_validation_checks_rtv_chain` passed.

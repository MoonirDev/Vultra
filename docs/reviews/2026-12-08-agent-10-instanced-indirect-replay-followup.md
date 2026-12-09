# Agent 10 follow-up review — T-124 indexed indirect replay hardening

## Scope

Follow-up review of `0d500e2` ("Harden indirect capture and replay follow-ups")
and its evidence refresh `2bc9fb1` at HEAD `2bc9fb1`. The tree is clean and the
binaries report
`Vultra 0.1.0 (Release, build 2026-12-09T00:30:22Z 0d500e26307e)`; the suite
reports 108 tests. This follows
`docs/reviews/2026-12-08-agent-10-instanced-indirect-replay.md`, which accepted
the synthetic indexed-indirect replay with eight Lows.

The delta under review:

- `src/translate/device_wrapper.hpp`: reset the capture latch on
  `CreateDirectoryW` failure and on `indirect_args.bin` write failure; abort
  the capture before any manifest is written when the arguments cannot be
  saved.
- `src/translate/shader_probe.cpp`: reject nonzero `indirect_bytes` on direct
  captures, report non-indexed `DrawInstancedIndirect` explicitly, and make
  `ParseU32`/`ParseI32` reject trailing characters and out-of-range values.
- `src/cli/main.cpp`: describe the three `--instanced-replay-*` overrides.
- `tests/vultra_tests.cpp`: new rejection assertions for non-indexed indirect,
  direct `indirect_bytes`, and trailing-junk numeric fields.
- `docs/INSTANCED_REPLAY.md`: require a fresh empty `VULTRA_DRAW_FULL_DIR`.
- `TASKS.md`, `PROJECT_STATE.md`: record the accepted indirect review and say
  real-game instancing/indirect draws remain open.
- `docs/benchmarks/2026-12-08-instanced-replay-*`: refresh all 16 instanced
  reports on build `0d500e26307e`.

The reviewed feature scope is unchanged: the synthetic immediate-context probe
with six vertices, six `R16_UINT` indices, one 20-byte indexed-indirect record,
three instances and a 640x360 RGBA8 target. No source code was modified by this
review.

## Verification

### Build, tests and provenance

- `git status --short` is empty at HEAD `2bc9fb1`; `ninja -C build -n` reports
  **no work to do**.
- `build\bin\vultra_tests.exe` → **108 test(s), 0 failure(s)**, exit 0;
  CTest → **1/1 passed**.
- `vultra_bench --list-gpus` prints build `0d500e26307e`; GPUs 0/1/2 enumerate
  as RTX 5060, RTX 3050 and AMD Radeon(TM) Graphics, all benchmark-usable.
- `--help` now lists the three `--instanced-replay-*` override descriptions
  (`main.cpp:148-152`).

### Source delta

- `BeginFullDrawCapture` resets the one-shot `captured` latch on directory
  failure (`device_wrapper.hpp:1318-1322`) and on `indirect_args.bin` write
  failure (`:1372-1379`), returning before `g_full_draw.active` is set and
  before any manifest is written.
- The direct-capture branch rejects a parsed nonzero `indirect_bytes`
  (`shader_probe.cpp:9499-9512`); a non-indexed `DrawInstancedIndirect` manifest
  gets the explicit error "non-indexed DrawInstancedIndirect replay is not
  supported" (`:9438-9443`).
- `ParseU32` checks `consumed == value.size()` and the 32-bit bound; `ParseI32`
  checks consumption (`:978-1016`). Both functions are file-local to the
  manifest/line parsers in `shader_probe.cpp`; the CLI has its own parser and
  is unchanged.
- The new tests are assertions inside the existing
  `instanced_replay_rejects_unsupported_capture` test; the suite count remains
  108.

I forced both capture failure paths through the staged proxy:

- With `indirect_args.bin` pre-created as a directory, the app exited 0, wrote
  its direct `instanced.bin`, and the capture directory contained only that
  directory: **no manifest and no partial capture**. The write-failure branch
  is confirmed by the source diff and the runtime result; the single-draw probe
  cannot observe a second capture attempt, so the latch reset itself is
  code-inspected.
- With `VULTRA_DRAW_FULL_DIR` under a missing parent, the app exited 0 and
  wrote its direct output; **no capture directory was created**. The latch
  reset is present in the diff and is code-inspected for the same reason.

### Fresh capture

Fresh staged-proxy captures with the hardened build are byte-identical to the
archived manifests and to the prior review's captures:

| Mode | Manifest SHA-256 | Notes |
|---|---|---|
| DrawInstanced | `7A866757F162A4D3CF58CD981479DC0ABE9F87F6783233452BD2D2CA39A2A195` | 1409 bytes |
| DrawIndexedInstanced | `73F7FBC0FFEC1A434CBDA0B26DEB0C1EC9AA454AE738CC0E57B3376BFECFBE55` | 1418 bytes |
| DrawIndexedInstancedIndirect | `50221EF778A165C8EFFF48CE34E25ACC97D6CC38224F297AC1CEA922DCD2B61B` | 1427 bytes, `indirect=1 indirect_bytes=20` |

The indirect `indirect_args.bin` is 20 bytes, SHA-256
`D0966A809E2BBCBAFBBFF55F1F8A4B9AA32DE4CF294ED94341AC82EC1749B9B7`,
values `{6,3,0,0,0}`; `ib.bin` is 12 bytes of R16 `0..5`; each `rtv_after.bin`
is 921,600 bytes with FNV-1a `0xb4475d7c25a9e625` and matches the app's direct
readback. `rtv_before.bin` remains uniformly black.

`VULTRA_DRAW_FULL_MIN_INSTANCES=3` captured the three-instance indirect draw
with the same manifest and args; `=4` produced no manifest and no capture files
in a fresh directory while the app still wrote its direct output.

### Replay and controls

All runs used `--translation-instanced-replay --validation`. The base matrix is
unchanged:

| Mode | GPUs | Exit | Outcome | Mismatch | Max delta | Checksum | Validation errors |
|---|---|---:|---|---:|---:|---|---:|
| DrawInstanced | 5060 / 3050 / AMD | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 |
| DrawIndexedInstanced | 5060 / 3050 / AMD | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 |
| DrawIndexedInstancedIndirect | 5060 / 3050 / AMD | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 |

Controls reproduce the prior results:

| Control | Mode / GPU | Exit | Result |
|---|---|---:|---|
| instances=2 | direct / indexed / indirect, GPU 0 | 3 | 43,200 px, max 255, rendered `0x03d27ef23d6d19a5` |
| indirect index-count=3 | indirect, GPU 0 | 3 | 64,800 px, max 255, rendered `0x7d324d5de2603b15` |
| start=1 | direct / indexed, GPU 0 | 0 | exact, 0 mismatches |
| start=1 | indirect, GPUs 0/1/2 | 0 | exact on all three |
| index-count=3 on indexed (non-indirect) | indexed, GPU 0 | 3 | `instanced-replay-failed`, override requires an indirect capture |

All control reruns in this review used validation and reported zero validation
errors.

### Parser and loader behavior

Required numeric fields are now strict. Mutants rejected with exit 2:

| Mutation | Error |
|---|---|
| `type=DrawInstancedIndirect` | explicit "non-indexed DrawInstancedIndirect replay is not supported" |
| direct capture with `indirect_bytes=20` | "indirect_bytes is nonzero for a direct capture" |
| `instances=3junk` | "instanced capture is missing required fields" |
| `index_count=6junk` | "indexed instanced capture is missing index fields" |
| `base_vertex=0junk` | "indexed instanced capture is missing index fields" |
| indirect `indirect_bytes=20junk` | "indirect capture requires indirect=1 and a 20-byte argument buffer" |
| `sample_mask=4294967296` | "instanced capture is missing state fields" |
| `sample_mask=4294967295junk` | "instanced capture is missing state fields" |

Boundary/valid cases: `sample_mask=4294967295` is accepted (all base replays);
`instances=+3` is accepted; old-style direct/indexed manifests without
`indirect`/`indirect_bytes` are still accepted and replay exactly. The strict
parser is therefore backward-compatible with the valid instanced manifests and
the archived MRT manifest.

A valid archived **MRT** manifest (`2026-12-08-mrt-capture-manifest.txt`, which
predates the new indirect fields) was copied over a fresh MRT capture and
replayed with the hardened build: exit 0, `mrt-replayed`, 0 mismatches on both
targets, validation enabled with zero errors. No archived `.txt` manifest
contains a decimal field with a trailing suffix; hex checksums/hashes are separate.

Residual permissiveness remains for optional direct fields and shader hashes:
`indirect_bytes=20junk` and `indirect=0junk` on a direct capture are treated as
absent and the direct replay validates; `vs=0junk`, `vs=00junk` and
`vs=0x0junk` also pass the instanced loader's zero-hash check because
`zero_hash` still calls `std::stoull` without checking the consumed suffix.
These do not cause a wrong indirect replay, but they mean the "no trailing
junk" guarantee is not uniform.

### Evidence refresh

All 16 refreshed reports carry build
`Vultra 0.1.0 (Release, build 2026-12-09T00:30:22Z 0d500e26307e)`. The nine
base reports (three modes on three GPUs) now have
`validation_requested=true`, `validation_enabled=true` and
`validation_error_count=0`, including the RTX 3050 and AMD reports that were
unvalidated before. Checksums remain `0xb4475d7c25a9e625` with 0/230,400
mismatches on every base run; the control reports remain 43,200 px (instances=2)
and 64,800 px (index-count=3), max 255. The seven control reports still have
`validation_requested=false`/`validation_enabled=false`; my independent control
reruns with `--validation` were clean, so this is an evidence-hygiene residual,
not a replay failure.

### Prior Low disposition

| Prior Low | Status |
|---|---|
| 1. Capture latch not reset on directory failure | **Fixed.** `captured.store(false)` added; forced directory failure left no capture and the app continued. |
| 2. Stale reused directory / ignored `indirect_args.bin` write | **Fixed as documented.** Fresh-empty-directory requirement is in `INSTANCED_REPLAY.md`; a forced arguments write failure aborts before any manifest. The proxy still does not clear an existing directory. |
| 3. Permissive manifest integers / direct `indirect_bytes` | **Partially fixed.** Required fields, indirect `indirect_bytes`, and well-formed direct nonzero `indirect_bytes` are strict; optional direct fields and `zero_hash` still accept suffixes (residual Low 1 below). |
| 4. 3050/AMD evidence lacked validation | **Partially fixed.** The RTX 3050 and AMD base reports (three modes each) now have validation enabled with zero errors; the seven control reports still do not request validation (residual Low 2 below). |
| 5. Dummy vertex buffer / latent indirect args without an index buffer / `rtv_before.bin` size-only | **Remains documented residual risk.** Not changed; the probe shader fetches no vertex attributes, the loader rejects non-indexed indirect replay, and the probe before-image is black. |
| 6. Nonzero indirect offset and 16-byte non-indexed capture untested; generic rejection message | **Message fixed; test gap remains documented.** The explicit non-indexed error is tested; offset 0/indexed is still the only exercised capture. |
| 7. `PROJECT_STATE` underclaimed offline coverage | **Fixed.** It now says "real-game instancing and indirect draws". |
| 8. New flag missing from option descriptions | **Fixed.** `--instanced-replay-instances`, `--instanced-replay-start` and `--instanced-replay-index-count` are described in `--help`. |

## Findings

### Critical

None.

### High

None.

### Medium

None. The hardening changes are correct, the direct/indexed paths remain
byte-identical, the strict parser accepts valid archived manifests, and the
evidence refresh is consistent with the build and the independent reruns.

### Low

1. **Strictness is not uniform for optional fields and `zero_hash`.**
   `indirect_bytes=20junk` and `indirect=0junk` on a direct capture are
   normalized to absent and the replay validates; `vs=0junk`/`00junk`/`0x0junk`
   pass the synthetic zero-hash check because `zero_hash`
   (`shader_probe.cpp:9563-9572`) does not check the consumed suffix. Required
   numeric fields are correct and fail closed. Distinguish "field present but
   unparsable" from "field absent" for the optional direct fields and apply the
   same consumed-suffix check to `zero_hash`. Low; no wrong replay is produced.

2. **The archived control reports still do not request validation.** The base
   3050/AMD reports are fixed, but the seven control reports have
   `validation_requested=false`/`validation_enabled=false`. Independent control
   reruns with `--validation` were exact/expected-mismatch with zero validation
   errors. Refresh the controls with `--validation` or state the asymmetry.
   Evidence-hygiene Low.

3. **Prior residual `RenderSpirv` state remains.** The indexed/instanced path
   still binds the default 36-byte three-vertex buffer while drawing six
   vertices/indices; `indirect_args` is ignored if no index buffer is present;
   and `rtv_before.bin` is only size-checked while the replay clears black.
   The probe shader has no vertex inputs, the loader rejects non-indexed
   indirect replay, and the probe clears black, so this is safe for the current
   synthetic scope. Accepted residual Low from the prior review.

4. **Nonzero indirect capture offset and 16-byte non-indexed indirect capture
   remain untested.** The explicit non-indexed rejection message is now fixed
   and tested; the capture-side offset path and `DrawInstancedIndirect` capture
   still have no app mode or GPU test. Accepted test-coverage Low.

## Decision

**The follow-up is clean for acceptance.** The capture latch reset, arguments
write-failure abort, direct `indirect_bytes` rejection, explicit non-indexed
error, strict required-field parsing, fresh-directory note, help text, review
record and evidence refresh are implemented correctly. Fresh captures are
byte-identical to the archived manifests, direct/indexed replay is unchanged,
all nine base replays are exact with validation clean on RTX 5060, RTX 3050 and
the AMD iGPU, and the controls reproduce 43,200/64,800-pixel mismatches and the
start=1 equivalence.

The prior eight Lows are closed or accepted as documented residual risk:
Lows 1, 2, 7 and 8 are closed (Low 2 as documented); Low 3 is fixed for required fields with a
residual optional-field/`zero_hash` strictness gap; Low 4 is fixed for the base
3050/AMD evidence with a residual control-validation gap; Lows 5 and 6 remain
the previously documented synthetic-scope/test-coverage residuals. There are
no new Critical, High or Medium findings. The indexed-indirect extension
remains **accepted as experimental** within the same synthetic six-vertex,
six-R16-index, one-20-byte-record scope. Non-indexed indirect replay, multiple
records, arbitrary indices/args, per-instance data, real-game draws and
deferred-context capture remain open. TASKS should record this follow-up
review; no source code was modified.


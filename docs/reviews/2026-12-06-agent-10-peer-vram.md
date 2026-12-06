# Independent review — CUDA peer-VRAM probe

- Date: 2026-12-06
- Reviewer role: Agent 10 (Security / Compatibility / Review)
- Reviewed commits: `54dfe27` (probe), `c8c76f0` (docs/report)
- Verdict: **Accept as an evaluated negative capability result.** No Critical or
  High findings. The negative result is reproducible and honestly encoded. The
  conditional `cuMemcpyPeer` positive path is not validated and remains
  conditional on peer-capable hardware.

## Verified

- Independent CUDA check: `cuInit=0`, two CUDA devices; CUDA 0 = RTX 5060,
  CUDA 1 = RTX 3050; `cuDeviceCanAccessPeer` returns 0 for both directions.
- `nvidia-smi topo -m`: `PHB`, no NVLink. AMD integrated has no CUDA device.
- Fresh probe: `unsupported`, exit 2; `attempted=false`, `success=false`,
  both peer bits false, `completed_iterations=0`. Archived report matches.
- CUDA/Vulkan UUID mapping matches exactly; Vulkan groups are separate.
- Release `/W4 /WX` build, 26/26 tests, CTest 1/1; build ID
  `2026-12-06T20:50:49Z 54dfe278982e` matches `54dfe27`. After the M1
  hardening, the negative report was regenerated from build
  `2026-12-06T21:10:21Z 9a72af0fc4a2`; the outcome is unchanged.
- CLI mode exclusivity and unsupported paths exit 2; success/failure paths are
  code-correct but unreachable without peer-capable hardware.
- Docs make no peer-VRAM transfer/measurement claim; D3D12 cross-adapter is
  described as system-memory-backed; the CUDA copy path is marked untested.

## Findings and disposition

| ID | Severity | Finding | Disposition |
|----|----------|---------|-------------|
| M1 | Medium | The conditional positive path could be falsely validated: one pattern uploaded once, warm-up data could mask a no-op measured copy, and only the final destination was checked. | **Fixed before any positive claim.** The path now uses a distinct pattern per measured iteration, refreshes the source outside the timed region, poisons and verifies the destination before timing, verifies every timed readback, and records `poison_verified`/`verified_iterations`. Still untested on peer-capable hardware. |
| L1 | Low | Current docs still said true peer VRAM “remains open (T-045)” while T-045 is completed. | **Fixed.** Docs now say T-045 evaluated CUDA peer VRAM and found no peer access on this hardware; true peer VRAM requires a different configuration. |
| L2 | Low | Automated coverage is JSON-only; no CLI/CUDA-unavailable/no-match/exit-code tests. | **Documented.** Added to K-031; JSON shape/failure tests exist. |
| L3 | Low | Diagnostics/robustness gaps: `cuda_available` set before `cuInit`, generic count failure, missing peer-query error detail, name fallback null check, no same-device guard, ignored `cuCtxSetCurrent` returns. | **Partially fixed.** `cuda_available` is set after `cuInit`; count/peer-query errors include CUresult/direction; name fallback checks the entry point; same CUDA device is rejected. `cuCtxSetCurrent` return checks remain future hardening. |

## Remaining gaps

- The `cuMemcpyPeer` positive path is untested; no peer-capable hardware is
  available.
- A positive CUDA result would still need a CUDA↔Vulkan interop path before the
  Vulkan runtime could use it; `cuMemcpyPeer` success alone would not prove a
  direct physical path or a Vultra transfer path.
- Launcher integration is absent; the probe is CLI-only.
- CUDA-unavailable/no-match/CLI exit-code paths are not automated.
- AMD HIP/ROCm peer paths were not evaluated; there is no discrete AMD GPU and
  cross-vendor peer access is not available.
- Translation/interception is planning-only; no game has been run through
  Vultra.

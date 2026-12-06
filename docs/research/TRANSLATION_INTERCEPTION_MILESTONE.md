# Translation/interception milestone plan

Status: planning only. No interception, DLL replacement, shader translation or
game execution is implemented yet.

## Objective

Move from the validated Vulkan benchmark/transfer foundation to a safe,
observable Direct3D/OpenGL interception path that can eventually translate
non-protected applications to Vulkan and feed Vultra's multi-GPU runtime.

## Safety and policy constraints

- No anti-cheat bypass, injection, hooking of protected processes, or silent
  system modification.
- Games launch unmodified by default. Protected titles stay on their native
  graphics stack.
- Interception, when implemented, is opt-in per profile and reversible.
- No third-party translation DLL is shipped before a licensing ADR is accepted.
- Every stage must have a pass-through/fallback path and exact correctness
  checks before any rendering change.

## Phase A - Capability probe (T-047)

- Detect `d3d11.dll`, `dxgi.dll`, `d3d12.dll` and `opengl32.dll` availability
  and file versions.
- Resolve `D3D11CreateDevice`, `CreateDXGIFactory1`, `D3D12CreateDevice` and
  `wglCreateContext` entry points without hooking.
- Report API availability, file versions and entry-point resolution as JSON.
- Do not enumerate DXGI adapters or query D3D12/OpenGL feature levels in this
  probe: feature levels require device/context creation, which is outside the
  read-only scope. Adapter enumeration is a separate read-only follow-up
  (T-051); device/feature-level probing is a separate opt-in probe (T-052).
- No DLL replacement, no injection, no game process changes.

Progress: the read-only probe is implemented (T-047), and DXGI adapter
enumeration is now a separate read-only mode (T-051). It reports four adapters
on this machine, including the Microsoft Basic Render Driver. Feature levels are
implemented as the separate opt-in `--translation-features` mode (T-052):
D3D11 11_1, D3D12 12_2 and OpenGL 4.6.0 on the RTX 5060. It creates
devices/contexts deliberately, reports per-API results, and does not render.

Acceptance: report generated on this machine, no hooking, tests for JSON shape
and failure shape, and explicit deferral of adapter/feature-level queries.

## Phase B - Pass-through proxy skeleton

- Build opt-in proxy DLLs that forward every export to the system DLL.
- Verify byte-identical pass-through for a small D3D11 sample and a windowed
  swapchain.
- Add activation/rollback through the launcher profile.
- Licensing ADR required before any third-party binary is added.

Progress (T-048/T-050, hardened after T-049/T-055): `vultra_d3d11_proxy.dll`
forwards `D3D11CreateDevice`, `D3D11CreateDeviceAndSwapChain` and
`D3D11On12CreateDevice` to System32. It uses `InitOnceExecuteOnce` for
thread-safe loading and is statically linked. The `--translation-passthrough`
probe stages it as `d3d11.dll` in an exclusively created temp directory, loads
it explicitly and validates device creation against the direct path. The
`--translation-present` probe adds a fixed-size 256x256 windowed swapchain,
clears and reads back the backbuffer, and presents once (`S_OK` required);
direct and proxy checksums match. Cleanup is checked. This does not yet cover a
DXGI proxy, shader-driven content or launcher activation.

Acceptance: pass-through sample renders identically; disabling the profile
restores the system DLL; no protected process is touched.

## Phase C - D3D11/DXGI observation

- Intercept device, swapchain, shader and resource creation.
- Record API call traces, shader bytecode and resource formats.
- Do not alter rendering yet.
- Validate trace completeness against a reference sample.

Acceptance: trace captures device/swapchain/shader creation; rendering output
is unchanged.

## Phase D - Shader extraction and translation

- Extract DXBC shader blobs and translate to SPIR-V with a reviewed,
  license-compatible translator.
- Build a pipeline cache and correctness harness.
- Compare translated pipeline output against a native reference for controlled
  samples.

Acceptance: byte/pixel-exact output for the controlled shader corpus; fallback
to native on unsupported shaders.

## Phase E - Vulkan translation path

- Decide DXVK/VKD3D-Proton integration and distribution policy (ADR).
- Run non-protected samples through the translated Vulkan path.
- Add per-title activation and rollback.

Acceptance: sample compatibility matrix with explicit pass/fail, no
anti-cheat/protected titles, no silent changes.

## Phase F - Vultra runtime integration

- Route translated workloads through the scheduler and transfer paths.
- Keep the single-GPU/native fallback.
- Validate distributed output against the translated single-GPU reference.

Acceptance: exact output and documented performance; fallback on any
validation failure.

## Immediate next step

T-049: independent review of the pass-through proxy. After that, add a DXGI
proxy and a windowed D3D11 pass-through sample that creates a swapchain and
presents a clear frame, still opt-in and still without touching another
process. Shader extraction and any third-party translation DLL require the
licensing ADR and independent review before integration.

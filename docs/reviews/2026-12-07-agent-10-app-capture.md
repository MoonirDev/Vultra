# Agent 10 review — standalone app capture (T-071)

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Scope: `a92affc` standalone app capture and `f082057` archived evidence.
Verdict: **conditional acceptance (experimental)** — two Medium defects and
several Low items; no Critical/High findings.

## What was verified

- `vultra_d3d11_app.exe` contains no Vultra headers or libraries; imports are
  `d3d11.dll!D3D11CreateDevice` and `dxgi.dll!CreateDXGIFactory1`.
- The harness stages the app alone and with `d3d11.dll`/`dxgi.dll` proxies,
  runs both with their own working directories, sets/clears
  `VULTRA_PROXY_CAPTURE`, waits with a timeout, reads and validates the capture
  file, and cleans up.
- Capture is env-gated; uses `IDXGISwapChain3::GetCurrentBackBufferIndex` when
  available, stages/copies/maps the current backbuffer, hashes `width*4` bytes
  per row and writes one line per `Present1`.
- Validation requires 5 frames, 256x256, format 87, checksum
  `0x3e909f32e8ba2325`, clean direct/proxy exits, no capture errors and
  cleanup.
- Build/tests: 55/55, CTest 1/1, `/W4 /WX`; all existing probes and the quick
  validation benchmark pass; the archived report replays.
- Docs call the app synthetic and do not claim game compatibility.

## Findings and fixes

### M1 — A failed final `Present1` was reported as success
The app printed the failure and broke the loop but returned 0, and capture runs
before Present, so a failed fifth Present still produced a fifth capture line.
Fixed: the app returns 1 on any `Present1` failure, so both direct and proxy
runs fail and the harness rejects them.

### M2 — Non-ASCII paths could crash the harness and leak temp directories
`std::filesystem::path::string()` used the native code page, and throwing
filesystem overloads were used for existence checks. Fixed: report paths use
`platform::Utf8FromWide`, existence checks use `std::error_code`, a cleanup
guard removes temp dirs on early exits/exceptions, and the environment variable
is saved/restored. The CLI's own `path.string()` output was also converted to
UTF-8; CJK `TEMP` and `--json` paths now work.

### Low findings

- Reparse-point check added to `MakeTempDir`.
- `ReadCapture` failure now sets a specific error.
- Timeout path waits for the terminated child before closing handles.
- App target uses the static CRT.
- Docs distinguish D3D11/DXGI/Win32 APIs and dynamically loaded D3DCompiler,
  report `capture_errors`, and say `Present1` rather than `Present`.
- K-041 notes that only `Present1` capture is exercised and that
  `IDXGISwapChain3` is used only for the current-backbuffer index.
- Parser/staging unit tests remain an integration-probe responsibility; the
  JSON tests stay GPU-free.

## Assessment

The standalone app and harness satisfy the T-071 scope after the fixes: a
separate process loads the staged proxies, presents five frames, and the proxy
captures and validates them. The app remains synthetic; no game is involved.

Follow-up verification confirmed M1/M2 and the Low fixes, 55/55 tests, CTest
1/1, all translation probes, both quick benchmarks, the CJK path case and the
archived report. Remaining nits were fixed: docs say `Present1` rather than
`Present`, DECISIONS names the Win32/D3DCompiler dependencies, and launch
failures keep the `setup-failed` outcome/exit 2 instead of being overwritten by
the generic failure outcome.

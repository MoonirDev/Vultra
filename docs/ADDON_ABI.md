# Versioned addon ABI and out-of-process host

Status: experimental. This is the first executable addon milestone. Native
addon code is loaded only by `vultra_addon_host.exe`, never by the launcher or a
game process. It is **not** a security sandbox; see the limits below.

## ABI v1

Header: `src/include/vultra/addon/abi.h`.

Required exports:

```c
const VultraAddonInfo* VultraAddonQuery(void);
int VultraAddonInitialize(const VultraHostApiV1* api, void** state);
int VultraAddonRun(void* state, const char* request_json,
                   char* response_json, size_t response_size);
void VultraAddonShutdown(void* state);
```

`VultraAddonInfo` carries `struct_size`, `abi_version`, `id`, `name` and
`version`. `VultraHostApiV1` carries `struct_size`, `abi_version`, `user` and
three callbacks:

- `has_permission(user, permission_id)` - 1 only when the manifest requests the
  permission and the host invocation explicitly granted it.
- `read_telemetry(user, buffer, size)` - `telemetry.read`-gated; returns `-2` if
  unavailable and `-3` if the buffer is too small.
- `log(user, level, message)` - diagnostic logging to host stderr.

`struct_size` allows additive future fields. `abi_version` must be exactly 1 in
this build; incompatible ABI versions are rejected before initialization.

The example addon is `examples/addons/example-telemetry/addon.cpp`. Its manifest
entry point is `vultra_example_addon.dll`.

## Host command

```powershell
vultra_addon_host.exe --manifest <addon.json> `
  --grant telemetry.read --request "{}"
```

The host writes one JSON object to stdout. Exit code 0 means the host completed
the protocol, including a controlled rejection (`passed=false`, `error=...`).
Exit code 2 means invalid command-line arguments.

Response fields include `process_isolation`, `host_pid`, `addon_loaded`,
`initialized`, `loaded`, `passed`, `abi_version`, `addon_id`,
`permissions`, `granted_permissions`, `warnings`, `result`, `response` and
`error`.

## Enforcement order

1. Load and validate the manifest with fail-closed permissions.
2. Resolve `entry_point` under the addon directory; reject absolute paths,
   traversal, reparse points and non-regular files.
3. `LoadLibraryExW` with `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
   LOAD_LIBRARY_SEARCH_SYSTEM32`.
4. Resolve all four exports.
5. Query `VultraAddonInfo`; reject missing/old/new ABI, id mismatch and version
   mismatch.
6. Initialize with a capability-limited host API.
7. Run the addon, parse its JSON response, shut down and unload.

An addon whose manifest requests an ungranted permission is rejected before
`LoadLibrary`. The example addon also proves `process.spawn` is false when only
`telemetry.read` is granted.

## Isolation and security limits

- The launcher and game processes never load the addon DLL. Only the separate
  host process does.
- Process isolation contains addon crashes and keeps native code out of the
  launcher; the smoke script kills a hung host after 15 seconds.
- **Permissions are API-level capability declarations, not an OS sandbox.**
  The host runs as the current user. Malicious native code can still open files,
  use the network or call Win32 APIs directly. A future boundary would need a
  restricted token/job object, filesystem/network policy, signed manifests and
  IPC rather than direct function calls.
- The host trusts its `--grant` arguments; the launcher passes only the grants
  persisted in config and enables the run only when every requested permission
  is granted.
- DLL dependencies use the addon directory plus System32 search paths; no
  arbitrary search-path injection is accepted by this command.
- The host and example DLL are built under `build/bin`; they are not yet included
  in the portable package/installer.
- The launcher uses `platform::RunProcess` with a 10 s timeout and a
  kill-on-close job. The CTest harness independently kills a hung host after
  15 seconds.
- No game process is touched or injected.

## Tests

CTest `vultra_addon_host_smoke` runs the real `vultra_addon_host.exe`:

- granted `telemetry.read`: addon loads, initializes, runs, returns telemetry,
  reports `process_granted=false`, and runs in a different PID;
- missing grant: rejected before `LoadLibrary` (`addon_loaded=false`);
- ABI v2 fixture: DLL loads, then `abi-version-mismatch` is reported;
- `..\outside.dll` manifest: rejected before `LoadLibrary`;
- host output is checked field-by-field and archived under
  `docs/benchmarks/2026-12-09-t127-addon-host/`.

Unit tests remain 133/133; CTest is 3/3 (unit, launcher smoke, addon host).

# Addon manifest schema and validated loader

Status: metadata validation, a launcher management page, and an experimental
versioned binary ABI executed only by a separate host process. The launcher and
game processes never load addon DLLs. Third-party native code remains untrusted
and is **not** OS-sandboxed. There is no installation flow or launcher "Run
addon" button yet.

## Layout

Each addon is a directory under `%LOCALAPPDATA%\Vultra\addons` (or the
`VULTRA_DATA_DIR` test root):

```text
addons/
  example-telemetry/
    addon.json
```

The loader scans immediate subdirectories only. Symlinks/reparse points are
skipped; a directory without `addon.json` is ignored. Manifest files are limited
to 256 KiB.

## Schema version 1

```json
{
  "schema_version": 1,
  "sdk_api_version": 1,
  "id": "com.example.telemetry",
  "name": "Example Telemetry",
  "version": "1.0.0",
  "kind": "performance-monitor",
  "min_host_version": "0.1.0",
  "max_host_version": "2.0.0",
  "entry_point": "vultra_example_addon.dll",
  "permissions": ["telemetry.read"],
  "capabilities": ["overlay.widgets"],
  "description": "Example native addon; loaded only by the isolated host.",
  "compatibility": "Windows 11 x64"
}
```

Required fields: `schema_version`, `sdk_api_version`, `id`, `name`, `version`,
`kind`.

- `schema_version` must be `1`.
- `sdk_api_version` must equal the host SDK API (`1`). It is not a range; a
  future incompatible API increments it.
- `id` is lowercase-alphanumeric with `.`, `_`, `-`, 3-64 characters, and must
  start/end alphanumeric. Reverse-DNS style is recommended.
- `version` and the optional `min_host_version`/`max_host_version` are dotted
  numeric (1-4 components, each 0-999999). Prerelease labels such as
  `1.0.0-beta` are rejected.
- `kind` is one of: `rendering-backend`, `scheduler`, `shader-pass`,
  `compression`, `upscaler`, `frame-generation`, `neural-rendering`,
  `performance-monitor`, `compatibility-profiles`, `launcher-integration`,
  `post-process`.
- `entry_point` is optional metadata. It must be a relative path inside the
  addon directory, with no drive/UNC prefix, no empty/`.`/`..` segments. Only
  `vultra_addon_host.exe` may load it, and only after manifest validation,
  path-containment checks and ABI/ID/version checks.
- `capabilities` is an optional array of up to 64 short non-empty strings.
- Unknown top-level fields are ignored for forward compatibility.

## Permissions

The loader fails closed: a manifest permission is accepted only when the host
passes it in `LoadOptions::granted_permissions`. The default grants nothing.

| ID | Risk | Meaning |
|----|------|---------|
| `telemetry.read` | low | Read benchmark and overlay telemetry |
| `profiles.read` | low | Read local game profiles |
| `settings.write` | low | Write launcher preferences |
| `filesystem.read` | risky | Read arbitrary local files |
| `filesystem.write` | risky | Write arbitrary local files |
| `process.spawn` | risky | Start external processes |
| `network.access` | risky | Open network connections |
| `graphics.runtime` | risky | Access the graphics runtime or captured resources |
| `frame.capture` | risky | Read rendered frames or swapchain contents |

Unknown permissions reject the manifest. Duplicate permission IDs are ignored
with a warning. Granted risky permissions add a warning. A full permission UI
and persistence are future work.

## API

`src/include/vultra/addon/manifest.hpp`:

- `LoadManifest(text, options)` validates an in-memory manifest.
- `LoadManifestFile(path, options)` checks regular-file/size limits and parses.
- `ScanAddonDirectory(directory, options)` returns valid and invalid entries,
  rejects duplicate IDs and skips non-addon directories/symlinks.
- `ParsePermission`, `ParseAddonKind`, `ParseVersion`, `CompareVersions`.

No function calls `LoadLibrary`, `CreateProcess`, a graphics API, or any
game/process API. Only `addon.json` is read.

## Version behavior

The host version comes from `LoadOptions::host_version`; an empty value uses
`VersionString()` (`0.1.0` in this build). The loader rejects:

- unsupported `schema_version`;
- unsupported `sdk_api_version`;
- malformed addon/min/max versions;
- `min_host_version > max_host_version`;
- host older than `min_host_version` or newer than `max_host_version`.

## Security statement

This is not a sandbox. The loader prevents malformed metadata, path-like
`entry_point` strings and ungranted permissions from being accepted. Native
addons are untrusted executable code. They are loaded only by the separate
`vultra_addon_host.exe`, never by the launcher or a game, but the host runs as
the current user and arbitrary native code can still access files, network and
Win32 APIs directly. Permissions are API-level capability declarations, not OS
restrictions. No game is injected, modified or intercepted.

## Binary ABI and host boundary

`docs/ADDON_ABI.md` defines ABI v1, the four DLL exports, the host API callbacks,
the host command line, and the enforcement order. The host validates the
manifest and entry-point containment, loads the DLL in its own process, rejects
ABI/ID/version mismatches, and gates `has_permission`/`read_telemetry` by the
granted manifest permissions. The example addon proves `process.spawn` is
unavailable when only `telemetry.read` is granted.

The launcher can start the host for a valid addon only when every requested
permission is granted. Runs use a background `RunProcess` call with a 10 s
timeout and a kill-on-close job; the launcher never loads the DLL. Process
isolation contains crashes but is not a security boundary.

## Launcher Addons page (T-126)

The launcher scans the addons directory with permission enforcement disabled so
it can display requested permissions instead of rejecting every manifest that
is not yet granted. Cards show:

- valid/invalid status and the loader error;
- addon ID, kind, version, path, capabilities and warnings;
- each requested permission with its description and a `RISKY` badge;
- Grant/Revoke buttons.

Grants are stored as `addon_permissions` in the launcher config and saved
immediately. Grant/Revoke is only accepted for a permission the manifest
actually requests. Invalid manifests cannot be granted.

`Run isolated` is enabled only when the entry point exists, the host binary is
present and every requested permission is granted. The run executes in
`vultra_addon_host.exe` with a 10 s job-object timeout; the page displays the
host exit/duration/job fields and the pretty JSON response. The launcher never
loads the DLL.

UI evidence: `docs/evidence/launcher-addons-2026-12-09.png` shows manifests and
grants; `docs/evidence/launcher-addon-isolated-gate-2026-12-09.png` shows the
disabled run before a grant; `docs/evidence/launcher-addon-isolated-run-2026-12-09.png`
shows a granted example, job attached and the JSON result with
`process_granted=false`.

## Tests

`vultra_tests` covers:

- `addon_manifest_permissions_and_validation` - valid manifest, ungranted and
  unknown permissions, risky warning, duplicate permissions, zero permissions.
- `addon_manifest_version_and_path_rejections` - schema/API mismatch, host
  min/max mismatch, inverted range, malformed versions/kind, absolute/traversal
  entry points, invalid IDs and malformed JSON.
- `addon_manifest_directory_scan` - valid/invalid addons, ignored folders,
  duplicate IDs, root manifest not treated as an addon and missing directory.
- `addon_reference_manifest_is_valid` - the shipped example manifest.
- `addon_metadata_inspection_and_permission_grants` - metadata mode, risky
  warnings, view construction, grant/revoke persistence and action encoding.
- CTest `vultra_addon_host_smoke` - granted run, pre-load permission refusal,
  ABI v2 rejection and traversal rejection through the real host process.

Reference manifest/example code:
`examples/addons/example-telemetry/addon.json` and `addon.cpp`.

Current suite: 133 unit tests and CTest 3/3.

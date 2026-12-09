# Addon manifest schema and validated loader

Status: metadata validation and a launcher management page. It does **not**
load native addon code, execute addons, attach to games or provide a sandbox.
Third-party native code remains untrusted. There is no installation flow,
binary ABI or permission prompt beyond the launcher page.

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
  "entry_point": "bin/addon.dll",
  "permissions": ["telemetry.read"],
  "capabilities": ["overlay.widgets"],
  "description": "Reads benchmark and overlay telemetry.",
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
  addon directory, with no drive/UNC prefix, no empty/`.`/`..` segments. It is
  never loaded by this milestone; a warning records that.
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

This is not a sandbox. The loader only prevents malformed metadata, path-like
`entry_point` strings and ungranted permissions from being accepted. When addon
execution is added, native code must be treated as untrusted executable code;
the project must disclose that arbitrary native code cannot be fully sandboxed
without an implemented security boundary and should prefer process isolation.
No game is injected, modified or intercepted by this module.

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
actually requests. Invalid manifests cannot be granted. The page never executes
addon code.

UI evidence: `docs/evidence/launcher-addons-2026-12-09.png` shows a rejected
manifest, the valid example, risky permissions and a persisted
`telemetry.read` grant rendered as Revoke.

## Tests

`vultra_tests` covers:

- `addon_manifest_permissions_and_validation` - valid manifest, ungranted and
  unknown permissions, risky warning, duplicate permissions, zero permissions.
- `addon_manifest_version_and_path_rejections` - schema/API mismatch, host
  min/max mismatch, inverted range, malformed versions/kind, absolute/traversal
  entry points, invalid IDs and malformed JSON.
- `addon_manifest_directory_scan` - valid/invalid addons, ignored folders,
  duplicate IDs, root manifest not treated as an addon and missing directory.

Reference manifest: `examples/addons/example-telemetry/addon.json`.

Current suite: 133 unit tests and CTest 2/2.

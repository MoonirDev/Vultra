# Continuous Integration

`.github/workflows/ci.yml` defines two jobs.

## Hosted build and tests

`build-test` runs on `windows-latest` for pushes, pull requests and manual
dispatches. It installs the Vulkan SDK with Chocolatey, runs
`scripts/build.ps1 -Configuration Release -RunTests`, executes
`vultra_tests.exe` directly, and rejects tracked raw `.bgra` frames. CTest also
contains `vultra_launcher_smoke`; on a non-interactive hosted session that
script reports `ui-smoke=skipped` and exits 0, so it does not create a window or
fail the job.

The hosted runner has no Vulkan-capable GPU, so it validates compilation and CPU
tests only. It does not exercise GPU enumeration, Vulkan validation layers,
replay, multi-GPU scheduling or presentation.

## Self-hosted GPU validation

`gpu-validation` runs only on manual dispatch on a runner labelled
`self-hosted`, `windows`, `x64`, `vultra-gpu`. It builds Release, runs
`vultra_bench --benchmark all --quick --validation`, and uploads
`ci-validation.json`.

This job remains queued until such a runner is registered. It requires a
Windows machine with the Vulkan SDK, a Vulkan-capable GPU and the normal build
toolchain. It does not run game captures, proxy staging or DRM-protected titles.

## Limitations

- No CI run has been executed from this repository yet; the workflow is
  configuration only until a GitHub runner is attached.
- The GPU job's validation-layer output is in the report/logs, not a separate
  VUID-count field.
- CI does not sign binaries, publish installers or run the packaging script.

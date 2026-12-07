# Shader negative controls

These synthetic HLSL controls are not built by CMake. Compile them with the
Windows SDK `fxc` when reproducing the archived negative-control reports:

```powershell
fxc /nologo /T vs_4_0 /E main /Fo "$env:TEMP\vultra-negative-vs.dxbc" .\tests\shaders\game_vs_negative.hlsl
fxc /nologo /T ps_4_0 /E main /Fo "$env:TEMP\vultra-red-ps.dxbc" .\tests\shaders\game_ps_red.hlsl
```

Then run:

```powershell
vultra_bench.exe --translation-game-shader --game-vs-dxbc "$env:TEMP\vultra-negative-vs.dxbc" --game-ps-dxbc <captured_ps.dxbc> --json <vs-negative.json>
vultra_bench.exe --translation-game-shader --game-ps-dxbc "$env:TEMP\vultra-red-ps.dxbc" --json <ps-negative.json>
```

The captured game DXBC itself is intentionally external and is not part of the
repository.

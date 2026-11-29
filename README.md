# wowatmos

Height fog, volumetric fog and sun shadows for the WoW 1.12.1 (5875) client,
loaded like nampower / UnitXP_SP3 through the VanillaFixes `dlls.txt`.
Design: `docs/superpowers/specs/2026-11-29-wowatmos-design.md`.

Status: **stage 1** (injection, depth, camera, sun, exponential height fog).

## Build

Needs Visual Studio 2022 (C++ workload, x86) and the Windows 10 SDK (for `fxc`).

    build.bat            -> build\wowatmos.dll
    deploy.bat [gamedir] -> copies the dll and adds it to dlls.txt (default D:\tw\twmoa_1172_new2)

## In game

The first start writes `wowatmos.ini` next to WoW.exe; everything is logged to `wowatmos.log`.

| Key | Action |
|---|---|
| F11 | reload wowatmos.ini |
| Ctrl+F11 | all effects on/off |
| Shift+F11 | next debug view (0 off, 1 depth, 2 world grid, 3 fog opacity, 4 sun glow) |
| Ctrl+F12 | log every draw call of the next frame to wowatmos.log |

## How it hooks

- MinHook on `CGWorldFrame::RenderWorld` (0x482D70): our pass runs right after the world is drawn, before the UI.
- MinHook on `CGxDeviceD3d::ReleaseResources` (0x599900, flag 1 = device destroy).
- The game's D3D9 device (`*(0xC0ED38) + 0x38A8`) gets its vtable patched for
  Reset, SetTransform, SetViewport, SetLight, SetRenderState (state capture) and the draw calls (frame log only).
- Depth: the game's (MSAA) depth buffer is resolved every frame into an INTZ texture with the RESZ trick.
- Game memory is only read, never written.

Addresses are from UnitXP_SP3 (`D:\tw\src\UnitXP_SP3\Vanilla1121_functions.cpp`), checked against the WoW.exe bytes.

## Stage 1 checklist (in game)

1. `wowatmos.log` shows `hooks installed`, then `hooks: device ... hooked` and `renderer: first frame drawn`.
2. Shift+F11 to view 1 (depth): near things dark, far things light, sky white. All black = the depth resolve (RESZ) failed.
3. View 2 (world grid): the 10-yard grid lines must stay glued to the ground when you turn and move the camera.
4. View 0: fog thick in valleys/low ground, thin up hills, a glow toward the sun; UI and nameplates not fogged.
5. `timing:` lines in the log: target <= 0.3 ms GPU at 3440x1440.

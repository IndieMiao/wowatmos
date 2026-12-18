# wowatmos

A rendering add-on for the WoW 1.12.1 (build 5875) client: height fog, aerial perspective, god rays, water,
unit sun shadows and ambient occlusion, drawn between the 3D world and the UI. It is a DLL loaded like
nampower / UnitXP_SP3 through the VanillaFixes `dlls.txt`, plus a settings addon (`WowAtmos`, `/watmos`).
The client must run on DXVK (`d3d9.dll`). Personal project for one client; not tested elsewhere.

## Features

- **Height fog** (after UE5's Exponential Height Fog): two analytic layers (ground fog + distance haze), a
  floor under the base so valleys don't turn into walls, base following the ground under the player, 3D noise
  patches drifting with the wind, a sun glow (Henyey-Greenstein) looking toward the sun.
- **Atmosphere / aerial perspective** (UE Sky Atmosphere / CryEngine time-of-day style): haze brightens and
  greys with distance, and the sky gets a bright band at the horizon that matches the farthest haze. Colours
  come from the game's own fog colour, so zones and time of day keep their tint.
- **God rays**: screen-space light shafts from the sun or moon, also when the sun is off screen.
- **Water**: screen-space reflections with Fresnel, scrolling normal-map ripples, sun / moon glints, and a
  depth tint from the river or lake bed.
- **Unit shadows**: sun shadows of players, NPCs, creatures and mounts by default; `shadow.allModels = 1` makes every
  opaque model cast (fences, crates, trees) at a noticeable cost where there are many of them.
  Unit models are recognised at draw time by their skeleton and replayed from the light into a shadow map;
  `shadow.range` yards around you (default 20; larger reaches farther but is softer), an experimental sharper
  near map (`shadow.cascade`, off by default),
  soft Poisson filtering, fade with distance, a height limit so a unit on a roof does not also shadow the
  ground below. The game's round blob shadows fade out where these are drawn and stay beyond their range.
- **Ambient occlusion (GTAO)**: ground-truth AO at half resolution, depth-aware blur and upsampling, applied
  right after the opaque world so particles, spell effects and water are not darkened.
- **Cheap global illumination** on top of the AO: multi-bounce occlusion (creases keep the surface colour) and
  a hemisphere ambient from the AO's open direction (sky light on open surfaces, warm bounce from the sunlit
  ground underneath), coloured by the game's own ambient and sun light.
- **Glow (bloom)**: bright parts of the frame glow into their surroundings - soft-knee threshold, 13-tap
  downsample chain to 1/64 and tent upsamples (Call of Duty / UE style), with threshold, intensity, radius, a separate sky
  weight, and optionally taken from the frame before the fog.
- **Colour grading** of the world (the UI stays as is): exposure, filmic highlight roll-off against blown-out
  whites, contrast, saturation, white balance; the glow is added inside it before the roll-off. The game's frame
  is 8 bits per channel (no HDR), so clipped highlights get softer but do not regain detail.
- **Indoors**: no sky in the frame means indoors; the effects fade out there.

GPU cost at 3440x1440 on an RTX 4070 Ti: roughly 0.4-0.9 ms for fog, rays, water and shadows. Every 10 seconds
the log has a `timing:` line with the GPU time split into the end-of-frame passes and the mid-frame AO pass.

## Build

Needs Visual Studio 2022 (C++ workload, x86) and the Windows 10 SDK (for `fxc`).

    build.bat                       -> build\wowatmos.dll (RelWithDebInfo; HLSL compiled into headers at build time)
    build.bat release               -> build-release\wowatmos.dll (Release)
    deploy.bat [gamedir] [builddir] -> copies the dll and the addon, adds the dll to dlls.txt
                                       (defaults D:\tw\twmoa_1172_new2, build)
    package.ps1                     -> Release build + dist\wowatmos-v<version>.zip (dll, addon, README, INSTALL.txt)

Prebuilt zips are on the GitHub Releases page. The version is set in `CMakeLists.txt` and is the first line of
`wowatmos.log`.

The DLL can only be replaced while WoW is closed. Addon-only changes can be copied while it runs (`/reload`).

## Setup

- `gxMultisample "1"` in `WTF\Config.wtf` (MSAA off): DXVK supports neither RESZ nor StretchRect for MSAA depth,
  so wowatmos swaps the game's depth buffer for a readable INTZ texture.
- The first start writes `wowatmos.ini` next to WoW.exe (every key commented); the log goes to `wowatmos.log`
  (the previous run's to `wowatmos.old.log`).

## In game

| Key | Action |
|---|---|
| F11 | reload wowatmos.ini |
| Ctrl+F11 | all effects on/off |
| Shift+F11 | next debug view: 0 off, 1 depth, 2 world grid, 3 fog opacity, 4 sun glow, 5 god rays, 6 water reflection, 7 ambient occlusion, 8 GI gain, 9 glow |
| Ctrl+F12 | frame log: every draw of the next frame with its state, matrices, units and shadow-caster decisions, to wowatmos.log |
| /watmos (or /wowatmos) | settings window: one page per feature, sliders apply at once, Save writes the ini |

The addon talks to the DLL through the global table `WowAtmos` (`Get`, `Set`, `Save`, `Reload`, `Defaults`)
registered in the UI Lua state. Like UnitXP_SP3 and SuperWoW, the DLL turns off the client's
"Lua C function must be inside WoW.exe" check (0x42A320) so Lua can call it. With pfUI loaded, the settings
window uses pfUI's skin.

## How it works

- MinHook on `CGWorldFrame::RenderWorld` (0x482D70): the end-of-frame passes run right after the world is drawn,
  before the UI. MinHook on `CGxDeviceD3d::ReleaseResources` (0x599900, flag 1 = device destroy).
- The game's D3D9 device (`*(0xC0ED38) + 0x38A8`) gets its vtable patched (Reset, render targets, transforms,
  viewport, lights, render states, vertex shader constants, all draw calls). Some work happens mid-frame inside
  those hooks: unit shadow casters, the water mask, the river bed depth, blob shadow fading and the AO pass.
- The client draws in depth bands: world (viewport z 0-0.94), far terrain (0.95-0.96, its own projection,
  ~744-2100 yards), sky dome (0.975-0.98). The shaders decode each band with its projection.
- The client renders camera-relative: the rotation comes from the VIEW matrices used by most world draws, the
  position from the game camera (0x4818F0, +0x8).
- Character and creature models (M2, vs_2_0) output view space with the projection in c2..c5 and bones from c31;
  the shadow pass swaps c2..c5 for a light projection and replays the draw.
- Game memory is only read, never written (apart from the Lua check above).

Client addresses come from the UnitXP_SP3 sources, checked against the WoW.exe bytes.

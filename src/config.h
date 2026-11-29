#pragma once

#include <cstdint>

namespace wa {

// All tunables. Loaded from wowatmos.ini (next to WoW.exe); F11 reloads.
// Defaults here are used for anything missing from the file.
struct Config {
  // [general]
  bool enabled = true;
  bool hotkeys = true;

  // [depth]
  int depthMode = 0;  // 0 auto (MSAA: resolve, else swap), 1 resolve (RESZ), 2 swap the game's depth buffer for INTZ

  // [fog]  exponential height fog (UE5 style, analytic integral)
  bool fogEnabled = true;
  float fogDensity = 0.004f;     // extinction per yard at the base height (0.004: 200 yd lets 45% through)
  float fogFalloff = 0.05f;      // 1/yards: density divides by e every 1/falloff yards up (0.05 = 20 yd)
  float fogHeightOffset = -5.0f; // yards: base height relative to the (smoothed) player feet
  float fogStartDistance = 5.0f; // yards from the camera before fog starts to accumulate
  float fogMaxOpacity = 0.95f;   // 0..1 cap so far terrain never vanishes completely
  float fogMaxDistance = 2000.0f; // yards; beyond this the game's own fog is the far wall
  float fogSkyDistance = 300.0f; // yards a view ray to the sky gathers fog over (0 = sky unfogged)
  float fogBrightness = 1.0f;    // the game's fog colour times this
  float fogSunScatter = 0.15f;   // strength of the glow looking toward the sun
  float fogSunG = 0.5f;          // Henyey-Greenstein anisotropy of that glow, 0..0.95
  float fogHeightSmooth = 2.0f;  // seconds to follow the player's height (jumps don't pump the fog)
  uint32_t fogColorOverride = 0; // 0xRRGGBB, 0 = use the game's fog colour
  float fogSkyHorizon = 4.0f;    // degrees: the sky colour is read at least this high above the horizon
                                 // (below it the sky dome turns into a flat fog band with a hard edge)
  float fogSkyColor = 1.0f;      // 0..1: how much the fog takes the colour of the sky behind it
                                 // (1 = far mountains melt into the sky), against the game's fog colour

  // [fog2] a second exponential layer (UE5 "second fog data"). With a small
  // falloff it barely thins with height, so it builds up with distance: haze
  // that makes far terrain and mountains denser.
  float fog2Density = 0.0012f;
  float fog2Falloff = 0.004f;
  float fog2HeightOffset = 0.0f;

  // [sun]
  int sunSource = 0;          // 0 = the game's directional light, 1 = fixed below
  float sunAzimuth = 135.0f;  // degrees, for sunSource = 1
  float sunElevation = 35.0f; // degrees, for sunSource = 1
  float sunSmooth = 1.0f;     // seconds the sun direction takes to follow a change

  // [debug]
  int debugView = 0;          // 0 off, 1 linear depth, 2 world grid, 3 fog opacity, 4 sun glow only
  bool timing = true;         // log GPU time of our passes every 10 seconds
};

extern Config g_cfg;

// Reads the ini (creating it with the defaults when missing). Returns false
// when the file could not be read or written.
bool loadConfig(const char* path);
// Writes the current values (the file is rewritten with comments).
bool saveConfig(const char* path);
// Back to the built-in defaults (not saved).
void resetConfig();
// By name, "section.key" (e.g. "fog.density"); false for an unknown name.
bool configGet(const char* name, double& out);
bool configSet(const char* name, double value);

}  // namespace wa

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

  bool waterDepth = true;  // water surfaces write depth (fog measures to the surface, not the river bed)

  // [fog]  exponential height fog (UE5 style, analytic integral)
  bool fogEnabled = true;
  float fogDensity = 0.004f;     // extinction per yard at the base height (0.004: 200 yd lets 45% through)
  float fogFalloff = 0.05f;      // 1/yards: density divides by e every 1/falloff yards up (0.05 = 20 yd)
  float fogHeightOffset = -5.0f; // yards: base height relative to the (smoothed) player feet
  float fogStartDistance = 5.0f; // yards from the camera before fog starts to accumulate
  float fogBelowBase = 10.0f;
  // 3D noise in the ground fog: patches of thicker and thinner fog drifting on the wind
  float fogNoiseAmount = 0.5f;    // 0 = even fog .. 1 = clear air between the patches
  float fogNoiseScale = 60.0f;    // yards: size of a patch (the noise frequency)
  float fogNoiseFlatten = 2.5f;   // patches are this many times wider than tall
  float fogNoiseDetail = 0.4f;    // 0..1: weight of the smaller second octave
  float fogNoiseWindDir = 45.0f;  // degrees the wind blows toward: 0 north, 90 east
  float fogNoiseContrast = 0.5f;  // 0..1: soft blobs .. patches with defined edges
  float fogNoiseHeight = 10.0f;   // yards the fog top rises and sinks over large banks
  float fogNoiseDistance = 400.0f; // yards over which the patches are resolved (farther they average out)
  float fogNoiseHaze = 0.0f;      // 0..1: share of the noise also given to the distance haze ([fog2])
  float fogNoiseWindSpeed = 1.5f; // yards per second    // yards under the base height where the fog stops getting thicker
  float fogMaxOpacity = 0.95f;   // 0..1 cap so far terrain never vanishes completely
  float fogMaxDistance = 2000.0f; // yards; beyond this the game's own fog is the far wall
  float fogSkyAmount = 1.0f;     // 0..1: the sky gathers fog over this share of maxDistance. 1 = the
                                 // horizon gets exactly the fog of the farthest terrain, so mountains
                                 // melt into it; looking up the height falloff keeps the sky clear
  float fogBrightness = 1.0f;    // the game's fog colour times this
  float fogSunScatter = 0.15f;   // strength of the glow looking toward the sun
  float fogSunG = 0.5f;          // Henyey-Greenstein anisotropy of that glow, 0..0.95
  float fogHeightSmooth = 2.0f;  // seconds to follow the player's height (jumps don't pump the fog)
  uint32_t fogColorOverride = 0; // 0xRRGGBB, 0 = use the game's fog colour

  // [fog2] a second exponential layer (UE5 "second fog data"). With a small
  // falloff it barely thins with height, so it builds up with distance: haze
  // that makes far terrain and mountains denser.
  float fog2Density = 0.0012f;
  float fog2Falloff = 0.004f;
  float fog2HeightOffset = 0.0f;

  float indoorAmount = 0.0f;   // 0..1: share of the effects kept indoors (where the client draws no sky)
  float indoorFade = 1.0f;     // seconds to fade between outdoors and indoors

  // [water] sun highlight and screen-space reflection on water surfaces
  bool waterEnabled = true;
  bool waterHighlightEnabled = true;  // the sun / moon glints on the water
  int waterGlintSource = 0;           // 0 = the game's light direction (lower), 1 = the sun / moon in the sky
  float waterHighlight = 0.8f;   // strength of the sun / moon highlight
  float waterShininess = 300.f;  // highlight tightness (higher = smaller, sharper glints)
  float waterReflection = 0.7f;  // 0..1 strength of the screen-space reflection (times Fresnel)
  float waterRipple = 0.35f;     // ripple strength (tilts the surface normal)
  float waterRippleSize = 1.5f; // yards
  float waterRippleSpeed = 0.4f;
  float waterSsrDistance = 120.f; // yards a reflected ray travels
  float waterHighlightFresnel = 0.7f;    // 0..1: how much the highlight grows at grazing angles
  float waterHighlightFresnelPower = 4.f; // curve: higher = only very flat views get brighter
  float waterHighlightGrazingBoost = 3.f; // highlight multiplier looking along the water
  float waterHighlightRipple = 0.3f; // 0..1 share of the ripples the highlight sees: smaller = narrower sun path
  float waterDepthDensity = 0.12f;   // per yard of water: deep water turns to deepColor (0 = off)
  uint32_t waterDeepColor = 0x0B3A44; // 0xRRGGBB colour of deep water
  float waterReflectivity = 0.05f;   // reflection looking straight down (Fresnel F0; real water 0.02)
  float waterReflectionBrightness = 1.f; // colour of the reflection: 0 black .. 1 the scene as rendered (.. 2 brighter)
  float waterDeepFade = 0.5f;        // 0..1 how far deep water takes the haze colour with distance

  // [shadow] sun shadows of units only (players, NPCs, creatures, mounts)
  bool shadowEnabled = true;
  bool shadowAllModels = false;  // every opaque model casts (fences, barrels, trees too); off = units only (much cheaper in dense places)
  float shadowStrength = 0.5f;   // 0..1 how dark the shadow gets
  float shadowRange = 60.f;      // yards: half the shadow map's width; it sits half a range ahead of you (the near map is sharp close by)
  int shadowMaxUnits = 100;      // in a crowd, only this many units nearest the camera cast
  int shadowSize = 2048;         // shadow map texels per side
  float shadowSoftness = 1.5f;   // filter radius in texels
  bool shadowCascade = false;    // experimental: a second, sharper map (2048) around you inside the main one
                                 // (in crowds ~+0.5 ms a frame: the near pass walks every caster record again)
  float shadowNearRange = 20.f;  // yards: half the near map's width, centred on you (at most half the range)
  float shadowBias = 0.05f;      // yards of slack against self-shadowing speckle
  bool shadowBlobHide = true;    // never draw the game's round blob shadows (AO and unit shadows replace them)
  bool shadowBlobFade = true;    // hide the game's round blob shadows where ours are drawn, keep them beyond
  float shadowReach = 5.f;       // yards (height) below a unit its shadow can fall; deeper surfaces stay lit
  float shadowSceneryReach = 30.f; // yards: the longest a scenery shadow gets (all models), along the light; fades out from 40%
  float shadowMinElevation = 30.f; // degrees: shadows never fall flatter than this (shorter shadows at dawn / dusk)
  int shadowSource = 0;          // 0 = the game's light direction, 1 = the sun / moon in the sky

  // [haze] aerial perspective (UE Sky Atmosphere / CryEngine TOD style): the
  // fog brightens and greys with distance, and the sky gets a bright band at
  // the horizon that matches the farthest haze
  float hazeHorizonBrightness = 1.25f; // game fog colour times this at the haze distance (near: fog.brightness)
  float hazeDistance = 0.f;            // yards where the haze reaches that brightness; 0 = fog.maxDistance
  float hazeDesaturate = 0.25f;        // 0..1 how far the far haze turns grey
  float hazeHorizonSky = 1.f;          // 0..1 strength of the horizon band in the sky
  float hazeHorizonWidth = 8.f;        // degrees above the horizon where the band has faded to 1/e
  float hazeHorizonGround = 1.f;       // 0..1 the horizon band also on far water (no hard line where it ends)
  float hazeGroundDistance = 800.f;    // yards where far water near the horizon has fully joined the band

  // [ao] ground-truth ambient occlusion (GTAO), half resolution
  bool aoEnabled = true;
  float aoStrength = 0.8f;      // 0..1 how much of the occlusion darkens the scene
  float aoRadius = 1.5f;        // yards: how far around a point occluders count
  float aoPower = 1.5f;         // contrast of the result (1 = physical)
  float aoDistance = 150.f;     // yards: AO fades out toward this view depth
  float aoMaxPixels = 300.f;    // cap on the screen radius (full-size pixels) close to the camera
  float aoBlurDepth = 0.05f;    // blur / upsample depth tolerance, as a fraction of the depth

  // [gi] cheap global illumination on top of the AO
  bool giMultiBounce = true;    // A: bright surfaces lose less light in creases, occlusion takes their colour
  float giAmbient = 0.6f;       // B: strength of the hemisphere ambient (sky above, sunlit ground bounce below)
  float giSky = 1.3f;           // sky light = the game's ambient colour times this
  float giGroundAlbedo = 0.3f;  // ground bounce = sunlight x sun height x this (+ a little ambient)

  // [glow] bloom: bright parts of the frame glow into their surroundings
  bool glowEnabled = true;
  float glowThreshold = 0.75f;  // 0..1 brightness where the glow starts (soft knee around it)
  float glowIntensity = 0.5f;   // how strong the glow is added
  float glowRadius = 0.6f;      // 0..1 how far it spreads (share of the wide, soft levels)
  float glowSky = 0.3f;         // 0..1 how much the sky (and sun / moon) may glow
  bool glowBeforeFog = false;   // take the bright parts from the frame before our fog and haze

  // [grade] colour grading of the world (not the UI), last pass
  bool gradeEnabled = true;
  float gradeExposure = 0.f;      // EV: +1 doubles, -1 halves the brightness
  float gradeHighlights = 0.6f;   // 0..1 filmic roll-off of the highlights (against blown-out whites)
  float gradeShoulder = 0.65f;    // brightness where the roll-off starts
  float gradeContrast = 1.0f;     // around mid grey
  float gradeSaturation = 1.0f;   // 0 = grey, 1 = as is
  float gradeTemperature = 0.f;   // -1 cool .. +1 warm white balance

  // [rays] screen-space god rays from the sun
  bool raysEnabled = true;
  float raysIntensity = 0.6f;  // brightness of the shafts
  float raysLength = 0.9f;     // 0..1: how far toward the sun each pixel looks
  float raysDecay = 0.965f;    // 0.9..0.999: how fast a shaft fades with distance from the sun
  float raysMaxBrightness = 0.5f; // cap on the light god rays + sun glow add to a pixel (no white-out looking into the light)
  float raysAngle = 35.0f;     // degrees around the sun whose sky emits rays (also when the sun is off screen)

  // [sun]
  int sunSource = 0;          // 0 = the sun/moon drawn in the sky (else the light), 1 = fixed below, 2 = the light
  float sunAzimuth = 135.0f;  // degrees, for sunSource = 1
  float sunElevation = 35.0f; // degrees, for sunSource = 1
  float sunNightAmount = 0.25f; // share of god rays and sun glow left at night (moonlight)
  float sunSmooth = 1.0f;     // seconds the sun direction takes to follow a change

  // [debug]
  int debugView = 0;          // 0 off, 1 linear depth, 2 world grid, 3 fog opacity, 4 sun glow, 5 god rays only, 6 water, 7 AO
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

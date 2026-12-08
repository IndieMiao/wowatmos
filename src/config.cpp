#include "config.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>

#include "log.h"

namespace wa {

Config g_cfg;

namespace {

enum class Kind { Bool, Int, Float, Hex };

struct Entry {
  const char* section;
  const char* key;
  Kind kind;
  void* ptr;
  const char* comment;
};

// The single list of ini keys: used both to read the file and to write the
// default one, so the two can't drift apart.
#define E(sec, key, kind, field, comment) {sec, key, Kind::kind, &g_cfg.field, comment}
static const Entry kEntries[] = {
  E("general", "enabled", Bool, enabled, "1 = all effects on. Ctrl+F11 toggles it in game"),
  E("general", "hotkeys", Bool, hotkeys, "1 = F11 reload ini, Ctrl+F11 toggle all, Shift+F11 next debug view, Ctrl+F12 frame log"),

  E("depth", "mode", Int, depthMode, "0 auto, 1 = resolve the MSAA depth with RESZ (needs driver support), 2 = swap the depth buffer for a readable INTZ one (needs gxMultisample 1)"),

  E("depth", "water", Bool, waterDepth, "1 = water surfaces write depth, so the fog stops at the surface instead of the river bed"),

  E("fog", "enabled", Bool, fogEnabled, "exponential height fog"),
  E("fog", "density", Float, fogDensity, "extinction per yard at the base height. 0.004 lets 45% through over 200 yards"),
  E("fog", "falloff", Float, fogFalloff, "1/yards: thins by e every 1/falloff yards up (0.05 = every 20 yards)"),
  E("fog", "heightOffset", Float, fogHeightOffset, "yards: base height relative to your character's (smoothed) feet"),
  E("fog", "belowBase", Float, fogBelowBase, "yards under the base height where the fog stops getting thicker (valleys stay foggy, not walls)"),
  E("fog", "noiseAmount", Float, fogNoiseAmount, "0..1: 3D noise in the ground fog; 0 = even, 1 = clear air between patches"),
  E("fog", "noiseScale", Float, fogNoiseScale, "yards: size of a fog patch"),
  E("fog", "noiseFlatten", Float, fogNoiseFlatten, "fog patches are this many times wider than tall"),
  E("fog", "noiseDetail", Float, fogNoiseDetail, "0..1: weight of the smaller detail octave"),
  E("fog", "noiseContrast", Float, fogNoiseContrast, "0..1: soft blobs .. patches with defined edges"),
  E("fog", "noiseHeight", Float, fogNoiseHeight, "yards the fog top rises and sinks over large banks (rolling fog)"),
  E("fog", "noiseDistance", Float, fogNoiseDistance, "yards over which the patches show; farther they average out"),
  E("fog", "noiseHaze", Float, fogNoiseHaze, "0..1: share of the noise also given to the distance haze ([fog2])"),
  E("fog", "noiseWindDir", Float, fogNoiseWindDir, "degrees the wind blows toward: 0 north, 90 east"),
  E("fog", "noiseWindSpeed", Float, fogNoiseWindSpeed, "yards per second the patches drift"),
  E("fog", "startDistance", Float, fogStartDistance, "yards from the camera before fog accumulates"),
  E("fog", "maxOpacity", Float, fogMaxOpacity, "0..1: the fog never hides more than this"),
  E("fog", "maxDistance", Float, fogMaxDistance, "yards; past this the game's own fog is the far wall"),
  E("fog", "skyAmount", Float, fogSkyAmount, "0..1: the sky gathers the fog of this share of maxDistance; 1 = the horizon matches the farthest mountains, 0 = sky unfogged"),
  E("fog", "brightness", Float, fogBrightness, "the game's fog colour times this"),
  E("fog", "sunScatter", Float, fogSunScatter, "glow of the fog looking toward the sun"),
  E("fog", "sunG", Float, fogSunG, "0..0.95: how tight that glow is around the sun"),
  E("fog", "heightSmooth", Float, fogHeightSmooth, "seconds the fog base takes to follow your height"),
  E("fog", "colorOverride", Hex, fogColorOverride, "0xRRGGBB; 0 = the game's fog colour for the zone and time"),

  E("fog2", "density", Float, fog2Density, "second layer: extinction per yard at its base height (distance haze)"),
  E("fog2", "falloff", Float, fog2Falloff, "second layer: 1/yards; small = barely thins with height, so it grows with distance"),
  E("fog2", "heightOffset", Float, fog2HeightOffset, "second layer: base height relative to your feet"),

  E("general", "indoorAmount", Float, indoorAmount, "0..1: how much of the effects stays indoors (caves, buildings: the client draws no sky there)"),
  E("general", "indoorFade", Float, indoorFade, "seconds to fade between outdoors and indoors"),

  E("water", "enabled", Bool, waterEnabled, "sun highlight and screen-space reflections on water (needs [depth] water = 1)"),
  E("water", "highlightEnabled", Bool, waterHighlightEnabled, "1 = sun / moon glints on the water"),
  E("water", "glintSource", Int, waterGlintSource, "0 = glints from the game's light direction (lower in the sky), 1 = from the sun / moon drawn in the sky"),
  E("water", "highlight", Float, waterHighlight, "strength of the sun / moon highlight"),
  E("water", "shininess", Float, waterShininess, "highlight tightness: higher = smaller, sharper glints"),
  E("water", "reflection", Float, waterReflection, "0..1: strength of the reflections (times the Fresnel term)"),
  E("water", "ripple", Float, waterRipple, "ripple strength (breaks up the highlight and reflections)"),
  E("water", "rippleSize", Float, waterRippleSize, "yards"),
  E("water", "rippleSpeed", Float, waterRippleSpeed, "how fast the ripples change"),
  E("water", "ssrDistance", Float, waterSsrDistance, "yards a reflected ray travels"),
  E("water", "highlightFresnel", Float, waterHighlightFresnel, "0..1: how much the sun highlight follows the view angle (flat views brighter)"),
  E("water", "highlightFresnelPower", Float, waterHighlightFresnelPower, "curve of that: higher = only very flat views get brighter"),
  E("water", "highlightGrazingBoost", Float, waterHighlightGrazingBoost, "highlight multiplier looking along the water surface"),
  E("water", "highlightRipple", Float, waterHighlightRipple, "0..1: how much the ripples spread the sun highlight; smaller = narrower sun path"),
  E("water", "depthDensity", Float, waterDepthDensity, "per yard of water depth: deep water turns to deepColor, shallow stays clear (0 = off)"),
  E("water", "deepColor", Hex, waterDeepColor, "0xRRGGBB colour of deep water"),
  E("water", "reflectivity", Float, waterReflectivity, "0..0.5: reflection looking straight down (Fresnel F0; real water 0.02); grazing views reflect more"),
  E("water", "reflectionBrightness", Float, waterReflectionBrightness, "colour of what the water reflects: 0 = black, 1 = the scene as rendered, >1 brighter (not the reflection strength)"),
  E("water", "deepFade", Float, waterDeepFade, "0..1: how far deep water turns to the haze colour with distance (no dark sea under a bright horizon)"),

  E("shadow", "enabled", Bool, shadowEnabled, "sun shadows of players, NPCs, creatures and mounts (no scenery)"),
  E("shadow", "allModels", Bool, shadowAllModels, "1 = every opaque model casts (units, fences, crates, trees...); 0 = only players, NPCs, creatures and mounts"),
  E("shadow", "strength", Float, shadowStrength, "0..1: how dark the shadows are"),
  E("shadow", "range", Float, shadowRange, "yards: how far unit shadows reach (half the shadow map's width; the map sits half a range ahead of you, where the camera looks). Larger = softer: raise size too"),
  E("shadow", "maxUnits", Int, shadowMaxUnits, "in a crowd only this many units nearest the camera cast shadows (8..256): keeps cities cheap"),
  E("shadow", "size", Int, shadowSize, "shadow map texels per side (1024 / 2048 / 4096)"),
  E("shadow", "softness", Float, shadowSoftness, "edge softness, in shadow map texels"),
  E("shadow", "cascade", Bool, shadowCascade, "experimental: 1 = a second, sharper shadow map (2048) for the ground around you; the main map covers the rest of the range. Costs frame rate in crowds"),
  E("shadow", "nearRange", Float, shadowNearRange, "yards: half the width of that near map, centred on you (smaller = sharper close up; at most half the range)"),
  E("shadow", "bias", Float, shadowBias, "yards of slack against speckle on lit surfaces"),
  E("shadow", "hideBlobs", Bool, shadowBlobHide, "1 = never draw the game's round blob shadows under units (AO and unit shadows replace them); 0 = see blobFade"),
  E("shadow", "blobFade", Bool, shadowBlobFade, "fade out the game's round blob shadows where unit shadows are drawn (they stay beyond the range, indoors and at night without light)"),
  E("shadow", "sceneryReach", Float, shadowSceneryReach, "yards: the longest a scenery shadow gets with allModels (trees, fences...), measured along the light from what casts it; it fades out from 40% of that"),
  E("shadow", "reach", Float, shadowReach, "yards (in height) a unit's shadow falls below it; keeps a unit on a roof or bridge from also shadowing the ground under it"),
  E("shadow", "minElevation", Float, shadowMinElevation, "degrees: the shadow light is never lower than this, so shadows stay short when the sun is low (0 = follow the sun)"),
  E("shadow", "source", Int, shadowSource, "0 = the game's light direction (matches the lighting), 1 = the sun / moon drawn in the sky"),

  E("haze", "horizonBrightness", Float, hazeHorizonBrightness, "the game's fog colour times this far away (near it is fog.brightness): distant haze is brighter"),
  E("haze", "distance", Float, hazeDistance, "yards where the haze reaches horizonBrightness; 0 = fog.maxDistance"),
  E("haze", "desaturate", Float, hazeDesaturate, "0..1: how far the distant haze turns grey"),
  E("haze", "horizonSky", Float, hazeHorizonSky, "0..1: bright band in the sky at the horizon, matching the farthest haze"),
  E("haze", "horizonWidth", Float, hazeHorizonWidth, "degrees above the horizon where that band has faded to 1/e"),

  E("haze", "horizonGround", Float, hazeHorizonGround, "0..1: the horizon band also on far water, so the sea meets the sky without a hard line (never on land: it made a level stripe at eye height)"),
  E("haze", "groundDistance", Float, hazeGroundDistance, "yards where far water near the horizon has fully joined the band"),

  E("ao", "enabled", Bool, aoEnabled, "ambient occlusion (GTAO): contact darkening in corners, under eaves, around feet"),
  E("ao", "strength", Float, aoStrength, "0..1: how much the occlusion darkens the scene"),
  E("ao", "radius", Float, aoRadius, "yards around a point within which surfaces occlude it"),
  E("ao", "power", Float, aoPower, "contrast of the occlusion (1 = physical, higher = darker creases)"),
  E("ao", "distance", Float, aoDistance, "view distance in yards where the AO has faded out"),
  E("ao", "maxPixels", Float, aoMaxPixels, "cap on the screen radius in pixels close to the camera (cost)"),
  E("ao", "blurDepth", Float, aoBlurDepth, "depth tolerance of the blur and upsampling, as a fraction of the depth"),

  E("gi", "multiBounce", Bool, giMultiBounce, "multi-bounce AO: bright surfaces lose less light in creases and the occlusion takes their colour"),
  E("gi", "ambient", Float, giAmbient, "0..2: hemisphere ambient from the AO's open direction - sky light on open, up-facing surfaces, warm ground bounce under overhangs (0 = off)"),
  E("gi", "sky", Float, giSky, "sky light = the game's ambient colour times this"),
  E("gi", "groundAlbedo", Float, giGroundAlbedo, "brightness of the ground the sun bounces from (warm light from below)"),

  E("glow", "enabled", Bool, glowEnabled, "bloom: bright parts of the frame (sun, sky, spell effects, lights) glow into their surroundings"),
  E("glow", "threshold", Float, glowThreshold, "0..1: brightness where the glow starts (soft knee around it); lower = more of the frame glows"),
  E("glow", "intensity", Float, glowIntensity, "how strongly the glow is added (0 = off)"),
  E("glow", "radius", Float, glowRadius, "0..1: how far the glow spreads; high = wide and soft, low = tight halo"),

  E("glow", "sky", Float, glowSky, "0..1: how much the sky and the sun / moon may glow (1 = like everything else)"),
  E("glow", "beforeFog", Bool, glowBeforeFog, "1 = bright parts come from the frame before our fog and haze (the fog does not glow)"),

  E("grade", "enabled", Bool, gradeEnabled, "colour grading of the world (the UI stays as is): exposure, highlights, contrast, saturation, white balance"),
  E("grade", "exposure", Float, gradeExposure, "EV: +1 doubles, -1 halves the brightness"),
  E("grade", "highlights", Float, gradeHighlights, "0..1: filmic roll-off of the highlights; higher = softer, less blown-out whites"),
  E("grade", "shoulder", Float, gradeShoulder, "0.3..0.95: brightness where the roll-off starts"),
  E("grade", "contrast", Float, gradeContrast, "contrast around mid grey (1 = as is)"),
  E("grade", "saturation", Float, gradeSaturation, "0 = grey, 1 = as is, >1 = more colourful"),
  E("grade", "temperature", Float, gradeTemperature, "-1 cool .. +1 warm white balance"),

  E("rays", "enabled", Bool, raysEnabled, "god rays: light shafts from the sun past mountains, trees and buildings"),
  E("rays", "intensity", Float, raysIntensity, "brightness of the shafts"),
  E("rays", "length", Float, raysLength, "0..1: how far toward the sun each pixel looks (longer shafts)"),
  E("rays", "decay", Float, raysDecay, "0.9..0.999: how fast a shaft fades away from the sun"),
  E("rays", "maxBrightness", Float, raysMaxBrightness, "cap on the light the god rays and the sun glow in the fog add to a pixel (looking straight into the sun / moon)"),
  E("rays", "angle", Float, raysAngle, "degrees around the sun whose sky emits rays; wide = shafts even with the sun off screen"),

  E("sun", "source", Int, sunSource, "0 = the sun or moon drawn in the sky (the game's light when none), 1 = fixed azimuth/elevation below, 2 = the game's light direction"),
  E("sun", "azimuth", Float, sunAzimuth, "degrees, for source = 1"),
  E("sun", "elevation", Float, sunElevation, "degrees, for source = 1"),
  E("sun", "nightAmount", Float, sunNightAmount, "0..1: share of god rays and the sun glow in the fog left at night (moonlight); dims looking straight at a low moon"),
  E("sun", "smooth", Float, sunSmooth, "seconds the sun direction takes to follow a change"),

  E("debug", "view", Int, debugView, "0 off, 1 linear depth, 2 world grid (must stay fixed to the world), 3 fog opacity, 4 sun glow, 5 god rays (with the sun marked), 6 water reflection (red = no hit), 7 ambient occlusion only, 8 GI gain (grey = none, lighter = added light), 9 glow only"),
  E("debug", "timing", Bool, timing, "1 = log the GPU time of the passes every 10 seconds"),
};
#undef E

std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}

void assign(const Entry& e, const std::string& v) {
  switch (e.kind) {
    case Kind::Bool: *static_cast<bool*>(e.ptr) = std::atoi(v.c_str()) != 0; break;
    case Kind::Int: *static_cast<int*>(e.ptr) = std::atoi(v.c_str()); break;
    case Kind::Float: *static_cast<float*>(e.ptr) = static_cast<float>(std::atof(v.c_str())); break;
    case Kind::Hex: *static_cast<uint32_t*>(e.ptr) = static_cast<uint32_t>(std::strtoul(v.c_str(), nullptr, 0)); break;
  }
}

void formatValue(const Entry& e, char* buf, size_t n) {
  switch (e.kind) {
    case Kind::Bool: std::snprintf(buf, n, "%d", *static_cast<bool*>(e.ptr) ? 1 : 0); break;
    case Kind::Int: std::snprintf(buf, n, "%d", *static_cast<int*>(e.ptr)); break;
    case Kind::Float: std::snprintf(buf, n, "%g", *static_cast<float*>(e.ptr)); break;
    case Kind::Hex: std::snprintf(buf, n, "0x%06X", *static_cast<uint32_t*>(e.ptr)); break;
  }
}

double getAsDouble(const Entry& e) {
  switch (e.kind) {
    case Kind::Bool: return *static_cast<bool*>(e.ptr) ? 1.0 : 0.0;
    case Kind::Int: return *static_cast<int*>(e.ptr);
    case Kind::Float: return *static_cast<float*>(e.ptr);
    case Kind::Hex: return double(*static_cast<uint32_t*>(e.ptr));
  }
  return 0.0;
}

void setFromDouble(const Entry& e, double v) {
  switch (e.kind) {
    case Kind::Bool: *static_cast<bool*>(e.ptr) = v != 0.0; break;
    case Kind::Int: *static_cast<int*>(e.ptr) = int(v); break;
    case Kind::Float: *static_cast<float*>(e.ptr) = float(v); break;
    case Kind::Hex: *static_cast<uint32_t*>(e.ptr) = uint32_t(v); break;
  }
}

const Entry* findEntry(const char* name) {
  for (const Entry& e : kEntries) {
    size_t sl = std::strlen(e.section);
    if (std::strncmp(name, e.section, sl) == 0 && name[sl] == '.' && std::strcmp(name + sl + 1, e.key) == 0) return &e;
  }
  return nullptr;
}

bool writeFile(const char* path) {
  FILE* f = std::fopen(path, "w");
  if (!f) return false;
  std::fprintf(f, "; wowatmos: height fog, volumetric fog and sun shadows for the 1.12.1 client.\n");
  std::fprintf(f, "; Lives next to WoW.exe. F11 reloads this file in game (with hotkeys = 1); /watmos opens the settings window.\n");
  const char* section = "";
  for (const Entry& e : kEntries) {
    if (std::strcmp(section, e.section) != 0) {
      section = e.section;
      std::fprintf(f, "\n[%s]\n", section);
    }
    char val[32];
    formatValue(e, val, sizeof val);
    std::fprintf(f, "%-14s = %-10s ; %s\n", e.key, val, e.comment);
  }
  std::fclose(f);
  return true;
}

}  // namespace

bool saveConfig(const char* path) {
  bool ok = writeFile(path);
  WA_LOG("config: %s %s", ok ? "saved" : "could not save", path);
  return ok;
}

void resetConfig() { g_cfg = Config{}; }

bool configGet(const char* name, double& out) {
  const Entry* e = findEntry(name);
  if (!e) return false;
  out = getAsDouble(*e);
  return true;
}

bool configSet(const char* name, double value) {
  const Entry* e = findEntry(name);
  if (!e) return false;
  setFromDouble(*e, value);
  return true;
}

bool loadConfig(const char* path) {
  g_cfg = Config{};  // start from defaults so removed keys fall back

  FILE* f = std::fopen(path, "r");
  if (!f) {
    WA_LOG("config: %s not found, writing defaults", path);
    return writeFile(path);
  }

  std::unordered_map<std::string, const Entry*> lookup;
  for (const Entry& e : kEntries) lookup[std::string(e.section) + "." + e.key] = &e;

  char line[512];
  std::string section;
  int lineNo = 0;
  while (std::fgets(line, sizeof line, f)) {
    ++lineNo;
    std::string s = line;
    size_t semi = s.find(';');
    if (semi != std::string::npos) s.resize(semi);
    s = trim(s);
    if (s.empty()) continue;
    if (s.front() == '[' && s.back() == ']') {
      section = trim(s.substr(1, s.size() - 2));
      continue;
    }
    size_t eq = s.find('=');
    if (eq == std::string::npos) continue;
    std::string key = trim(s.substr(0, eq));
    std::string val = trim(s.substr(eq + 1));
    auto it = lookup.find(section + "." + key);
    if (it == lookup.end()) {
      WA_LOG("config: line %d: unknown key [%s] %s", lineNo, section.c_str(), key.c_str());
      continue;
    }
    assign(*it->second, val);
  }
  std::fclose(f);
  WA_LOG("config: loaded %s", path);
  return true;
}

}  // namespace wa

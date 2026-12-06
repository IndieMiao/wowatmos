#pragma once

#include <cstdint>

struct IDirect3DDevice9;

// Everything that touches WoW.exe 1.12.1 (build 5875) memory or functions.
// Addresses come from UnitXP_SP3 (D:\tw\src\UnitXP_SP3\Vanilla1121_functions.cpp),
// where they are in daily use. This DLL only READS game memory.
namespace wa::game {

struct Vec3 {
  float x, y, z;
};

// CGWorldFrame::RenderWorld: draws the whole 3D world (sky, terrain, buildings,
// models, particles). The UI is drawn after it returns.
constexpr uintptr_t kRenderWorld = 0x482D70;

// The game's D3D9 device, or null before the device exists / after it is destroyed.
IDirect3DDevice9* d3dDevice();

// The active camera's position (yards, world space); false when there is none.
bool cameraPosition(Vec3& out);

// The player character's position (yards, z up); false when not in world.
bool playerPosition(Vec3& out);

// Height of the ground (terrain, buildings) under a point, by the client's own
// collision ray (CWorld::Intersect). Searches up to ~560 yards down in 140-yard
// steps (UnitXP_SP3 notes rays over 150 yards can crash the client).
bool groundBelow(const Vec3& p, float& groundZ);

// A unit (player, NPC, creature) in the object manager.
struct UnitInfo {
  Vec3 pos;       // feet position, world yards
  float radius;   // bounding radius (yards), 0 when unknown
  int type;       // 3 = unit (NPC / creature), 4 = player
  uintptr_t obj;  // the object's address: the same unit from one frame to the next
};

// Visible units, up to maxCount; returns how many were written.
int listUnits(UnitInfo* out, int maxCount);
// Same walk, but only units within `radius` yards (horizontally) of (cx, cy).
// With `nearTo`, a full list keeps the maxCount units nearest to that point
// (walk order is arbitrary: in a crowd the units next to you must not be the
// ones dropped); without it the walk stops when the list is full.
int listUnitsNear(float cx, float cy, float radius, const Vec3* nearTo, UnitInfo* out, int maxCount);

// The game window is the foreground window (hotkeys only then).
bool inForeground();

// Checks the build of the running WoW.exe; everything above assumes 5875.
bool isSupportedClient();

}  // namespace wa::game

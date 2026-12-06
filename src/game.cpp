#include "game.h"

#include <windows.h>

#include <algorithm>

#include "log.h"

namespace wa::game {

namespace {

// Pointers stored by the game are aligned; odd values are tagged/invalid
// (the same check UnitXP_SP3 uses).
inline bool valid(uintptr_t p) { return p != 0 && (p & 1) == 0; }

typedef uint64_t(__fastcall* UnitGuidFn)(const char* unitId);
typedef uintptr_t(__fastcall* ObjectByGuidFn)(uint64_t guid);
typedef Vec3*(__thiscall* UnitGetPositionFn)(uintptr_t unit, Vec3* out);

const auto pUnitGuid = reinterpret_cast<UnitGuidFn>(0x515970);
const auto pObjectByGuid = reinterpret_cast<ObjectByGuidFn>(0x464870);
constexpr uintptr_t kGxDevicePtr = 0xC0ED38;  // CGxDevice*
constexpr uintptr_t kGxD3dDeviceOff = 0x38A8;  // CGxDeviceD3d::m_d3dDevice

}  // namespace

IDirect3DDevice9* d3dDevice() {
  uintptr_t gx = *reinterpret_cast<uintptr_t*>(kGxDevicePtr);
  if (!valid(gx)) return nullptr;
  uintptr_t dev = *reinterpret_cast<uintptr_t*>(gx + kGxD3dDeviceOff);
  if (!valid(dev)) return nullptr;
  return reinterpret_cast<IDirect3DDevice9*>(dev);
}

bool cameraPosition(Vec3& out) {
  typedef uintptr_t(__fastcall* GetActiveCameraFn)();
  const auto pGetActiveCamera = reinterpret_cast<GetActiveCameraFn>(0x4818F0);  // CGWorldFrame::GetActiveCamera
  uintptr_t cam = pGetActiveCamera();
  if (!valid(cam)) return false;
  const float* p = reinterpret_cast<const float*>(cam + 0x8);  // CGCamera position
  out = Vec3{p[0], p[1], p[2]};
  return true;
}

bool playerPosition(Vec3& out) {
  uint64_t guid = pUnitGuid("player");
  if (guid == 0) return false;
  uintptr_t unit = pObjectByGuid(guid);
  if (!valid(unit)) return false;
  uintptr_t vtbl = *reinterpret_cast<uintptr_t*>(unit);
  if (!valid(vtbl)) return false;
  uintptr_t fn = *reinterpret_cast<uintptr_t*>(vtbl + 0x14);  // CGUnit::GetPosition
  if (!valid(fn)) return false;
  Vec3 p{};
  reinterpret_cast<UnitGetPositionFn>(fn)(unit, &p);
  out = p;
  return true;
}

bool groundBelow(const Vec3& p, float& groundZ) {
  typedef bool(__fastcall* IntersectFn)(const Vec3* p1, const Vec3* p2, int ignored, Vec3* hit, float* distance,
                                        uint32_t flags);
  const auto pIntersect = reinterpret_cast<IntersectFn>(0x672170);  // CWorld::Intersect
  constexpr uint32_t kFlags = 0x100111;  // terrain + objects; 0x100171 can crash in some dungeons (UnitXP_SP3)
  Vec3 from{p.x, p.y, p.z + 1.f};
  for (int step = 0; step < 4; ++step) {
    Vec3 to{from.x, from.y, from.z - 140.f};
    Vec3 hit{};
    float distance = 1.f;
    if (pIntersect(&from, &to, 0, &hit, &distance, kFlags) && distance >= 0.f && distance <= 1.f) {
      groundZ = from.z + (to.z - from.z) * distance;
      return true;
    }
    from = to;
  }
  return false;
}

int listUnits(UnitInfo* out, int maxCount) { return listUnitsNear(0.f, 0.f, -1.f, nullptr, out, maxCount); }

int listUnitsNear(float cx, float cy, float radius, const Vec3* nearTo, UnitInfo* out, int maxCount) {
  // object manager walk, as in UnitXP_SP3 targeting.cpp
  uintptr_t objects = *reinterpret_cast<uintptr_t*>(0xB41414);
  if (!valid(objects) || maxCount <= 0) return 0;
  uintptr_t i = *reinterpret_cast<uintptr_t*>(objects + 0xAC);
  int n = 0;
  int guard = 0;
  // full list with nearTo: a max-heap on the distance to it (top = farthest)
  auto dist2 = [&](const Vec3& p) {
    const float dx = p.x - nearTo->x, dy = p.y - nearTo->y, dz = p.z - nearTo->z;
    return dx * dx + dy * dy + dz * dz;
  };
  auto nearer = [&](const UnitInfo& a, const UnitInfo& b) { return dist2(a.pos) < dist2(b.pos); };
  while (valid(i) && (nearTo || n < maxCount) && ++guard < 5000) {
    int type = *reinterpret_cast<int*>(i + 0x14);
    if (type == 3 || type == 4) {
      uintptr_t vtbl = *reinterpret_cast<uintptr_t*>(i);
      uintptr_t fn = valid(vtbl) ? *reinterpret_cast<uintptr_t*>(vtbl + 0x14) : 0;
      if (valid(fn)) {
        Vec3 p{};
        reinterpret_cast<UnitGetPositionFn>(fn)(i, &p);
        const float dx = p.x - cx, dy = p.y - cy;
        if (radius >= 0.f && dx * dx + dy * dy > radius * radius) {
          i = *reinterpret_cast<uintptr_t*>(*reinterpret_cast<intptr_t*>(objects + 0xA4) + i + 4);
          continue;
        }
        float r = 0.f;
        uintptr_t attr = *reinterpret_cast<uintptr_t*>(i + 0x110);
        if (valid(attr)) r = *reinterpret_cast<float*>(attr + 0x1EC);
        const UnitInfo u{p, r, type, i};
        if (n < maxCount) {
          out[n++] = u;
          if (nearTo && n == maxCount) std::make_heap(out, out + n, nearer);
        } else if (dist2(p) < dist2(out[0].pos)) {  // (only reached with nearTo)
          std::pop_heap(out, out + n, nearer);
          out[n - 1] = u;
          std::push_heap(out, out + n, nearer);
        }
      }
    }
    i = *reinterpret_cast<uintptr_t*>(*reinterpret_cast<intptr_t*>(objects + 0xA4) + i + 4);
  }
  return n;
}

bool inForeground() {
  HWND fg = GetForegroundWindow();
  if (!fg) return false;
  DWORD pid = 0;
  GetWindowThreadProcessId(fg, &pid);
  return pid == GetCurrentProcessId();
}

bool isSupportedClient() {
  // RenderWorld must start with a normal prologue (push ebp) or with the jump
  // another hook DLL (UnitXP_SP3 hooks the same function) put there. Anything
  // else means a different WoW.exe build, where none of our addresses hold.
  uint8_t b = *reinterpret_cast<uint8_t*>(kRenderWorld);
  bool ok = b == 0x55 || b == 0xE9;
  WA_LOG("game: RenderWorld first byte 0x%02X -> %s", b, ok ? "ok" : "unknown client build");
  return ok;
}

}  // namespace wa::game

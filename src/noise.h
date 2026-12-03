#pragma once

#include <cstdint>
#include <vector>

namespace wa {

// Tileable 3D value noise, size^3 bytes (0..255), smooth (quintic) interpolation
// between a random lattice of `cells` points per axis. Deterministic.
std::vector<uint8_t> makeNoise3D(int size, int cells, uint32_t seed);

// Four independent tileable noise volumes in one A8R8G8B8 texture (B,G,R,A
// bytes per texel), for the fog: R = patches (8 cells per repeat), G = detail
// (16 cells), B = large banks (4 cells), A = domain warp (8 cells).
std::vector<uint8_t> makeFogNoise3D(int size, uint32_t seed);

// Tileable water normal map, size x size, packed as A8R8G8B8 (B,G,R,A bytes):
// x in R, y in G (0.5 = flat), z in B. Height = 4 octaves of tileable value
// noise; normals from central differences, so they are smooth (no 8-bit steps).
std::vector<uint8_t> makeWaterNormals(int size, uint32_t seed);

}  // namespace wa

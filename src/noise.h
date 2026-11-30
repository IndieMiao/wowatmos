#pragma once

#include <cstdint>
#include <vector>

namespace wa {

// Tileable 3D value noise, size^3 bytes (0..255), smooth (quintic) interpolation
// between a random lattice of `cells` points per axis. Deterministic.
std::vector<uint8_t> makeNoise3D(int size, int cells, uint32_t seed);

}  // namespace wa

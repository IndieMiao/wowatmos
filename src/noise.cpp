#include "noise.h"

#include <cmath>

namespace wa {

namespace {

uint32_t hash(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

float fade(float t) { return t * t * t * (t * (t * 6.f - 15.f) + 10.f); }

}  // namespace

std::vector<uint8_t> makeNoise3D(int size, int cells, uint32_t seed) {
  std::vector<float> lattice(size_t(cells) * cells * cells);
  for (size_t i = 0; i < lattice.size(); ++i) lattice[i] = float(hash(uint32_t(i) * 2654435761U ^ seed) & 0xFFFF) / 65535.f;
  auto at = [&](int x, int y, int z) {
    x = (x % cells + cells) % cells;
    y = (y % cells + cells) % cells;
    z = (z % cells + cells) % cells;
    return lattice[(size_t(z) * cells + y) * cells + x];
  };

  std::vector<float> v(size_t(size) * size * size);
  float lo = 1e9f, hi = -1e9f;
  const float step = float(cells) / float(size);
  for (int z = 0; z < size; ++z)
    for (int y = 0; y < size; ++y)
      for (int x = 0; x < size; ++x) {
        float fx = x * step, fy = y * step, fz = z * step;
        int ix = int(std::floor(fx)), iy = int(std::floor(fy)), iz = int(std::floor(fz));
        float tx = fade(fx - ix), ty = fade(fy - iy), tz = fade(fz - iz);
        float c00 = at(ix, iy, iz) + (at(ix + 1, iy, iz) - at(ix, iy, iz)) * tx;
        float c10 = at(ix, iy + 1, iz) + (at(ix + 1, iy + 1, iz) - at(ix, iy + 1, iz)) * tx;
        float c01 = at(ix, iy, iz + 1) + (at(ix + 1, iy, iz + 1) - at(ix, iy, iz + 1)) * tx;
        float c11 = at(ix, iy + 1, iz + 1) + (at(ix + 1, iy + 1, iz + 1) - at(ix, iy + 1, iz + 1)) * tx;
        float c0 = c00 + (c10 - c00) * ty;
        float c1 = c01 + (c11 - c01) * ty;
        float val = c0 + (c1 - c0) * tz;
        v[(size_t(z) * size + y) * size + x] = val;
        if (val < lo) lo = val;
        if (val > hi) hi = val;
      }

  // stretch to the full 0..255 range so "amount" means the same for any seed
  std::vector<uint8_t> out(v.size());
  float scale = hi > lo ? 255.f / (hi - lo) : 0.f;
  for (size_t i = 0; i < v.size(); ++i) out[i] = uint8_t((v[i] - lo) * scale + 0.5f);
  return out;
}

std::vector<uint8_t> makeFogNoise3D(int size, uint32_t seed) {
  const std::vector<uint8_t> r = makeNoise3D(size, 8, seed);
  const std::vector<uint8_t> g = makeNoise3D(size, 16, seed ^ 0x9e3779b9u);
  const std::vector<uint8_t> b = makeNoise3D(size, 4, seed ^ 0x85ebca6bu);
  const std::vector<uint8_t> a = makeNoise3D(size, 8, seed ^ 0xc2b2ae35u);
  std::vector<uint8_t> out(r.size() * 4);
  for (size_t i = 0; i < r.size(); ++i) {
    out[i * 4 + 0] = b[i];
    out[i * 4 + 1] = g[i];
    out[i * 4 + 2] = r[i];
    out[i * 4 + 3] = a[i];
  }
  return out;
}

namespace {

// tileable 2D value noise in float, `cells` lattice points per repeat
void addOctave2D(std::vector<float>& h, int size, int cells, float amp, uint32_t seed) {
  std::vector<float> lat(size_t(cells) * cells);
  for (size_t i = 0; i < lat.size(); ++i) lat[i] = float(hash(uint32_t(i) * 2246822519U ^ seed) & 0xFFFF) / 65535.f;
  auto at = [&](int x, int y) {
    x = (x % cells + cells) % cells;
    y = (y % cells + cells) % cells;
    return lat[size_t(y) * cells + x];
  };
  const float step = float(cells) / float(size);
  for (int y = 0; y < size; ++y)
    for (int x = 0; x < size; ++x) {
      float fx = x * step, fy = y * step;
      int ix = int(std::floor(fx)), iy = int(std::floor(fy));
      float tx = fade(fx - ix), ty = fade(fy - iy);
      float a = at(ix, iy) + (at(ix + 1, iy) - at(ix, iy)) * tx;
      float b = at(ix, iy + 1) + (at(ix + 1, iy + 1) - at(ix, iy + 1)) * tx;
      h[size_t(y) * size + x] += (a + (b - a) * ty) * amp;
    }
}

}  // namespace

std::vector<uint8_t> makeWaterNormals(int size, uint32_t seed) {
  std::vector<float> h(size_t(size) * size, 0.f);
  addOctave2D(h, size, 8, 1.0f, seed);
  addOctave2D(h, size, 16, 0.5f, seed * 3 + 1);
  addOctave2D(h, size, 32, 0.25f, seed * 5 + 2);
  addOctave2D(h, size, 64, 0.125f, seed * 7 + 3);
  auto H = [&](int x, int y) {
    x = (x % size + size) % size;
    y = (y % size + size) % size;
    return h[size_t(y) * size + x];
  };
  std::vector<uint8_t> out(size_t(size) * size * 4);
  const float k = float(size) / 8.f;  // slope scale: one lattice cell of the first octave = 1 unit
  for (int y = 0; y < size; ++y)
    for (int x = 0; x < size; ++x) {
      float dx = (H(x + 1, y) - H(x - 1, y)) * 0.5f * k;
      float dy = (H(x, y + 1) - H(x, y - 1)) * 0.5f * k;
      float nx = -dx, ny = -dy, nz = 1.f;
      float l = std::sqrt(nx * nx + ny * ny + nz * nz);
      nx /= l;
      ny /= l;
      nz /= l;
      uint8_t* p = &out[(size_t(y) * size + x) * 4];
      p[0] = uint8_t((nz * 0.5f + 0.5f) * 255.f + 0.5f);  // B
      p[1] = uint8_t((ny * 0.5f + 0.5f) * 255.f + 0.5f);  // G
      p[2] = uint8_t((nx * 0.5f + 0.5f) * 255.f + 0.5f);  // R
      p[3] = 255;
    }
  return out;
}

}  // namespace wa

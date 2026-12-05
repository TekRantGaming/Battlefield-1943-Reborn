// Terrain shaping, the game's heightfield and its strokes (map_file.h Stroke): no game, no archives here, so a test
// can run it alone (bf/tests/terrain_shape_tests.cpp). custom_maps.cpp builds a map's terrain with it; the editor's
// ground follows the same strokes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "map_file.h"

namespace bf1943::maps {

// Heightfield-000.res's heights: 2048 x 2048 big endian u16 from byte 49 (each row's cells in x, rows in z). (Read
// as little endian from byte 48 they look right but pair each cell's high byte with its neighbour's low byte.)
constexpr size_t kHeightsAt = 49;
inline uint16_t HeightAt(const std::vector<uint8_t>& b, size_t i) {
  return uint16_t(b[kHeightsAt + i * 2] << 8 | b[kHeightsAt + i * 2 + 1]);
}
inline void SetHeightAt(std::vector<uint8_t>& b, size_t i, uint16_t v) {
  b[kHeightsAt + i * 2] = uint8_t(v >> 8), b[kHeightsAt + i * 2 + 1] = uint8_t(v);
}

// A map's strokes applied in order to a heightfield of n x n heights (u16, height = y0 + v (y1 - y0) / 65535) over the
// box x0..x1, z0..z1. The same on every PC (the editor's ground and the built level's).
void ApplyStrokes(std::vector<uint16_t>& h, int n, double x0, double z0, double x1, double z1, double y0, double y1,
                  const std::vector<Stroke>& strokes);

// A map's imported heightmap (map_file.h Heightmap) laid over a heightfield of n x n heights by its blend, sampled
// between its cells (its corners on the heightfield's). Before the strokes; the same on every PC.
void ApplyHeightmap(std::vector<uint16_t>& h, int n, const Heightmap& hm);
// What a map does to the ground: its heightmap, then its strokes.
inline void ShapeGround(std::vector<uint16_t>& h, int n, double x0, double z0, double x1, double z1, double y0, double y1,
                        const Heightmap& hm, const std::vector<Stroke>& strokes) {
  ApplyHeightmap(h, n, hm);
  ApplyStrokes(h, n, x0, z0, x1, z1, y0, y1, strokes);
}

// The heightfield file's coarse heights and patch bounds made to follow a change of its heights (before -> after,
// side x side): see terrain_shape.cpp. False when the file does not end as the game's do.
bool ShapeSummaries(std::vector<uint8_t>& b, const std::vector<uint16_t>& before, const std::vector<uint16_t>& after,
                    int side);

}  // namespace bf1943::maps

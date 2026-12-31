// The made up scene of the sky's tests: an island in a sea with boxes and a roof on posts, seen by a camera, traced on
// the CPU. Our test and the reference program (reference.cpp) compile the same file, so both get the same pictures.
#pragma once

#include <cstdint>
#include <vector>

namespace weather_test {

struct Camera {
  float eye[3] = {0.0f, 22.0f, -260.0f};
  float yaw = 0.0f, pitch = 0.0f;  // degrees, from the world's +z toward +x, up
  float fov = 60.0f;               // across, degrees
  float to_ndc[4] = {2.0f, -2.0f, -1.0f, 1.0f};
  // Clip x, y and w from the world: forward * (world - eye). inverse and inverse_t as Sky::Inputs has them.
  float forward[3][3] = {}, inverse[3][3] = {}, inverse_t[3] = {};
  void look(uint32_t width, uint32_t height);
};

constexpr uint32_t kTerrainSize = 512;
struct Terrain {
  float scale[4] = {2.0f, 100.0f, 2.0f, 0.0f}, offset[4] = {-512.0f, -20.0f, -512.0f, 0.0f};
  float uv[4] = {1.0f / kTerrainSize, 1.0f / kTerrainSize, 0.5f / kTerrainSize, 0.5f / kTerrainSize};
  std::vector<float> heights;  // kTerrainSize squared, 0 to 1
};
const Terrain& terrain();
float ground(float x, float z);  // the island's height, metres; the sea is at 0
constexpr float kSea = 0.0f;

struct View {
  uint32_t width = 0, height = 0;
  std::vector<uint16_t> color;       // RGBA16F
  std::vector<float> depth;          // 0.1 over the distance along the view, 0 for the sky; the weapon in it
  std::vector<float> world_depth;    // the same without the weapon
  std::vector<uint32_t> finished;    // RGBA8, the picture a night's frame ends with
  std::vector<uint32_t> mask;        // RGBA8, the surface weather's mask: r foliage, g road, b white grass, a the kind
};
View render(const Camera& camera, uint32_t width, uint32_t height, bool weapon, bool sea = true);
// Window glass before the camera under the slab, its depth where it is the nearest pane and 0 elsewhere: one straight
// ahead, one at a slant, one behind the building.
std::vector<float> glass(const Camera& camera, uint32_t width, uint32_t height);

// The game's shadow map: three cascades along the light, each with its transform from the world to its texture less a
// half and to its depth.
constexpr uint32_t kShadowSize = 512;
struct Shadow {
  std::vector<float> depth[3];
  float cascades[3][3][4] = {};
};
Shadow shadow(const float to_light[3], const float middle[3]);

// The boxes as triangles, x, y, z and 1 a corner, 36 corners a box: what stands between the ground and the rain.
const std::vector<float>& blocker_corners();
constexpr uint32_t kSlab = 2, kSlabParts = 5;  // which of them are the slab and its posts

// The roads seen from above over the heightmap's square (D668): a byte a texel, 255 a road, then its smaller sizes.
constexpr uint32_t kRoadSize = 2048;
const std::vector<std::vector<uint8_t>>& road_map();

uint16_t to_half(float value);

// A texture read back: four floats a texel, whatever its format is.
struct Field {
  uint32_t width = 0, height = 0;
  std::vector<float> texels;
};

}  // namespace weather_test

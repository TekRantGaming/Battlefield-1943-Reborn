// What the test sees of NativeXRenderer's own rules (nxr_classes.cc, built from its text by run.py; task T-0209).
#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace ref {

bool looks_like_perspective(const uint8_t* constants, bool transposed);
bool find_matrix(const uint8_t* constants, const uint8_t* registers, uint32_t count, uint32_t& index, bool& transposed);
bool find_camera(uint64_t vertex_hash, const uint8_t* constants, const uint8_t* registers, uint32_t count,
                 uint32_t& index, bool& transposed);
bool listed(uint64_t vertex_hash, uint8_t (&row)[4]);  // camera, kind, world, bones
uint32_t table_size();
uint64_t table_hash(uint32_t i);
std::array<double, 16> multiply(const std::array<double, 16>& a, const std::array<double, 16>& b);
bool invert(const std::array<double, 16>& m, std::array<double, 16>& out);
std::array<double, 16> matrix_at(const uint8_t* constants, uint32_t index, bool transposed);
// px, py, cx, cy, a, b.
bool from_matrix(const std::array<double, 16>& m, float out[6]);
bool is_scope_mask(uint64_t vs, uint64_t ps);
bool is_sea_shader(uint64_t ps);

struct WeaponResult {
  bool weapon = false;  // weapon_draw_ after the call
  bool world = false;   // the call set the world's py (world_py_frame_ changed)
};
// DrawPath::ClassifyWeapon with its state, `first` 0: `vertex_registers` is the vertex stage's 256 vec4.
class Weapon {
 public:
  Weapon();
  ~Weapon();
  Weapon(const Weapon&) = delete;
  Weapon& operator=(const Weapon&) = delete;
  void present();  // the device's frames_presented goes up
  WeaponResult classify(uint64_t vertex_hash, const uint32_t* vertex_registers, const uint64_t (&float_bitmap)[4],
                        float z_min, float z_max);

 private:
  struct Impl;
  Impl* impl_;
};

// The moments of a frame (nxr_moments.cc, task r2d/core): ExecuteDraw's rules before a draw and FogBeforeDepthClear,
// with ApplyFog and ApplyLateSky reduced to their flags. Each call appends what NativeXRenderer would have drawn.
enum class Moment : uint8_t { kEffects, kLateSky, kFog, kFogAtDome };
struct MomentDraw {
  bool pixel_shader = false;
  uint64_t pixel_hash = 0;
  uint32_t initiator = 0, color_info = 0, depth_info = 0, depth_control = 0;
  uint32_t first_width = 0, first_height = 0;
};
class Moments {
 public:
  std::vector<Moment> said;
  void begin(uint64_t frame);  // a Present: the flags cleared
  void view(bool on, bool color, bool depth);  // g_scene_view, g_scene_color and g_scene_depth
  void dome_camera(uint64_t frame);  // the dome's vertex shader drew (DomeCamera)
  void opaque_end(bool terrain);  // the end of ApplyOpaqueEffects' sky part
  void draw(const MomentDraw& d);
  void clear(bool scene_depth);
  void upscale();
};

}  // namespace ref

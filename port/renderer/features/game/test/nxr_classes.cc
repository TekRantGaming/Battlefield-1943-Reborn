// The reference side of the features' frame test (task T-0209). Built only by run.py: it includes files run.py takes
// from NativeXRenderer in local/reborn-0814 into the ignored build folder (never committed):
//   nxr_looks_like.inc    LooksLikePerspective (camera_vote.cpp), as it is
//   nxr_matrix_table.inc  the table of matrices (its rows bf_matrices.inc), MatrixRow and NamedMatrixAt, as they are
//   nxr_camera_vote.inc   CameraVote::MatrixAt, FindMatrix, ListedMatrices and FindCameraMatrix, Mat4dMultiply and
//                         Mat4dInvert (camera_vote.cpp), as they are
//   nxr_gtao.inc          Planes, GtaoProjection's near_plane, far_plane, valid and FromMatrix (gtao.cpp), as they are
//   nxr_scope_mask.inc    IsScopeMask (draw.cpp), as it is
//   nxr_sea.inc           DrawPath::IsSeaShader (draw.h), as it is
//   nxr_weapon.inc        DrawPath::ClassifyWeapon (draw.cpp), its class renamed WeaponRef
// The stand ins below give what they use. A .cc file, not a .cpp, so that the compile check leaves it alone.
#include "reference_classes.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#define REXLOG_INFO(...) ((void)0)

namespace nxr_ref {

using Mat4d = std::array<double, 16>;

struct CameraVote {
  static bool FindMatrix(const uint8_t* constants, const uint8_t* registers, uint32_t count, uint32_t& index,
                         bool& layout_transposed);
  static Mat4d MatrixAt(const uint8_t* constants, uint32_t index, bool layout_transposed);
  static bool ListedMatrices(uint64_t vertex_shader, uint8_t& camera, uint8_t& kind, uint8_t& world, uint8_t& bones);
  static bool FindCameraMatrix(uint64_t vertex_shader, const uint8_t* constants, const uint8_t* registers,
                               uint32_t count, uint32_t& index, bool& layout_transposed);
};

namespace {
#include "nxr_looks_like.inc"
#include "nxr_matrix_table.inc"
int MatrixTableMode() { return 1; }  // on, as by default
void CheckMatrix(uint64_t, const MatrixRegisters*, bool, uint32_t, const uint8_t*, const uint8_t*, uint32_t) {}
}  // namespace

#include "nxr_camera_vote.inc"

struct GtaoProjection {
  float px = 0.0f, py = 0.0f, cx = 0.0f, cy = 0.0f, a = 0.0f, b = 0.0f;
  float near_plane() const;
  float far_plane() const;
  bool valid() const;
  static bool FromMatrix(const Mat4d& clip_from_position, GtaoProjection& out);
};

#include "nxr_gtao.inc"

#include "nxr_scope_mask.inc"

struct SeaRef {
#include "nxr_sea.inc"
};

struct DeviceStandIn {
  uint64_t frames = 0;
  uint64_t frames_presented() const { return frames; }
};
double WeaponDumpAt() { return -1.0; }
bool WeaponSkinNow() { return false; }
// Since Reborn 0.4.8.7 (task T-0249): the weapon export, the aim's blend for the NXR_SKIN_AIM_LOG lines, and the note
// to the sea's splashes. None of them changes what ClassifyWeapon decides; the aim at 0 keeps the log lines off.
bool WeaponExportOn() { return false; }
float AdsBlendNow() { return 0.0f; }
void NoteFirstPersonWeaponDrawn() {}

struct WeaponRef {
  void ClassifyWeapon(const uint32_t* regs, uint32_t first, const uint64_t* float_bitmap, float z_min, float z_max);
  bool weapon_draw_ = false;
  float wet_tint_ = 1.0f;  // a wet tint: ClassifyWeapon never returns before its tests
  float wet_count_ = 0.0f, wet_show_ = 0.0f;
  float world_py_ = 0.0f;
  uint64_t world_py_frame_ = ~uint64_t(0);
  uint32_t weapon_constants_ = 0;
  // Since Reborn 0.4.8.7 (task T-0249): the skin's texture and third person hit, the export's list (cleared at each
  // call), and the weapon's projection, set on a weapon's draw.
  const void* skin_tex_now_ = nullptr;
  bool skin_3p_hit_ = false;
  std::vector<int> export_textures_;
  float weapon_px_ = 0.0f, weapon_py_ = 0.0f;
  // Since 0.4.8.12: a flag held (D551), the weapon's depth range, and the draw's vertex shader for the table (D310).
  bool held_on_ = false;
  float weapon_z_[2] = {};
  uint64_t draw_vertex_shader_ = 0;
  DeviceStandIn device_value;
  DeviceStandIn* device_ = &device_value;
};

#include "nxr_weapon.inc"

}  // namespace nxr_ref

namespace ref {

bool looks_like_perspective(const uint8_t* constants, bool transposed) {
  return nxr_ref::LooksLikePerspective(constants, transposed);
}
bool find_matrix(const uint8_t* constants, const uint8_t* registers, uint32_t count, uint32_t& index, bool& transposed) {
  return nxr_ref::CameraVote::FindMatrix(constants, registers, count, index, transposed);
}
bool find_camera(uint64_t vertex_hash, const uint8_t* constants, const uint8_t* registers, uint32_t count,
                 uint32_t& index, bool& transposed) {
  return nxr_ref::CameraVote::FindCameraMatrix(vertex_hash, constants, registers, count, index, transposed);
}
bool listed(uint64_t vertex_hash, uint8_t (&row)[4]) {
  return nxr_ref::CameraVote::ListedMatrices(vertex_hash, row[0], row[1], row[2], row[3]);
}
uint32_t table_size() { return uint32_t(std::size(nxr_ref::kMatrixRegisters)); }
uint64_t table_hash(uint32_t i) { return nxr_ref::kMatrixRegisters[i].hash; }
std::array<double, 16> multiply(const std::array<double, 16>& a, const std::array<double, 16>& b) {
  return nxr_ref::Mat4dMultiply(a, b);
}
bool invert(const std::array<double, 16>& m, std::array<double, 16>& out) { return nxr_ref::Mat4dInvert(m, out); }
std::array<double, 16> matrix_at(const uint8_t* constants, uint32_t index, bool transposed) {
  return nxr_ref::CameraVote::MatrixAt(constants, index, transposed);
}
bool from_matrix(const std::array<double, 16>& m, float out[6]) {
  nxr_ref::GtaoProjection p;
  if (!nxr_ref::GtaoProjection::FromMatrix(m, p)) return false;
  out[0] = p.px, out[1] = p.py, out[2] = p.cx, out[3] = p.cy, out[4] = p.a, out[5] = p.b;
  return true;
}
bool is_scope_mask(uint64_t vs, uint64_t ps) { return nxr_ref::IsScopeMask(vs, ps); }
bool is_sea_shader(uint64_t ps) { return nxr_ref::SeaRef::IsSeaShader(ps); }

struct Weapon::Impl {
  nxr_ref::WeaponRef w;
};
Weapon::Weapon() : impl_(new Impl()) {}
Weapon::~Weapon() { delete impl_; }
void Weapon::present() { ++impl_->w.device_value.frames; }
WeaponResult Weapon::classify(uint64_t vertex_hash, const uint32_t* vertex_registers,
                              const uint64_t (&float_bitmap)[4], float z_min, float z_max) {
  impl_->w.draw_vertex_shader_ = vertex_hash;
  const uint64_t before = impl_->w.world_py_frame_;
  impl_->w.ClassifyWeapon(vertex_registers, 0, float_bitmap, z_min, z_max);
  WeaponResult out;
  out.weapon = impl_->w.weapon_draw_;
  out.world = impl_->w.world_py_frame_ != before;
  return out;
}

}  // namespace ref

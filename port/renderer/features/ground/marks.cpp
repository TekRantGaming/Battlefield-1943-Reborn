// See marks.h.
#include "marks.h"

#include <algorithm>
#include <cmath>

namespace bf::render::features::ground {

float light_channel(float value) { return std::isfinite(value) ? std::clamp(value, 0.0f, 4.0f) : 1.0f; }

gfx::RefCntAutoPtr<gfx::IShader> make_shader(gfx::IRenderDevice& device, gfx::SHADER_TYPE type, const char* name,
                                             std::span<const uint32_t> words) {
  gfx::ShaderCreateInfo info;
  info.Desc.Name = name;
  info.Desc.ShaderType = type;
  info.ByteCode = words.data();
  info.ByteCodeSize = words.size_bytes();
  gfx::RefCntAutoPtr<gfx::IShader> out;
  device.CreateShader(info, &out);
  return out;
}

bool eye_of(const float (&m)[4][4], float (&eye)[3]) {
  const double rows[3][3] = {{m[0][0], m[0][1], m[0][2]}, {m[1][0], m[1][1], m[1][2]}, {m[3][0], m[3][1], m[3][2]}};
  const double right[3] = {-m[0][3], -m[1][3], -m[3][3]};
  const auto determinant = [](const double (&a)[3][3]) {
    return a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
           a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  };
  const double whole = determinant(rows);
  if (!(std::abs(whole) > 1e-18)) return false;
  for (int k = 0; k < 3; ++k) {
    double with[3][3];
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 3; ++c) with[r][c] = c == k ? right[r] : rows[r][c];
    }
    eye[k] = float(determinant(with) / whole);
  }
  return std::isfinite(eye[0]) && std::isfinite(eye[1]) && std::isfinite(eye[2]);
}

}  // namespace bf::render::features::ground

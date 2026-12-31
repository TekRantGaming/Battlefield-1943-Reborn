// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS(TM)). See LICENSE-WeatherSphere and its NOTICE.
//
// WeatherSphere's host (ws::Host, weathersphere/host.h) for this renderer: the adapter between WeatherSphere's
// questions, which know no engine, and our GPU layer and the game. The sky sets the frame it fills (SetFrame); a
// texture's handle is its view (TextureView turns one back). 0.4.8.14's, changed to our own GPU layer (gfx/).
#pragma once

#include <cstdint>
#include <mutex>

#include "weathersphere/host.h"

namespace bf::render::gfx {
class ITextureView;
}

namespace bf::render::weather {

class Sky;

class WeatherSphereHost final : public ws::Host {
 public:
  double Seconds() const override;
  double WallSeconds() const override;
  uint64_t Frame() const override;
  bool GetCamera(ws::Camera* out) const override;
  bool SeaLevel(float* metres) const override;
  uint64_t Texture(ws::TextureKind kind) const override;
  void Log(ws::LogLevel level, const char* message) const override;
  const char* Env(const char* name) const override;
  void SectionBegin(int part) const override;
  void SectionEnd(int part) const override;

  // The frame the sky fills now (its Sky::Inputs, valid until the next) and the sea's height it takes.
  template <typename Inputs>
  void SetFrame(const Inputs& in, float sea) {
    std::lock_guard lock(mutex_);
    seconds_ = in.seconds, sea_ = sea, ++frame_;
    for (int i = 0; i < 3; ++i) {
      camera_.eye[i] = in.eye[i], camera_.inverse_t[i] = in.inverse_t[i];
      for (int j = 0; j < 3; ++j) camera_.inverse[i][j] = in.inverse[i][j], camera_.forward[i][j] = in.forward[i][j];
    }
    for (int i = 0; i < 4; ++i) camera_.to_ndc[i] = in.to_ndc[i];
    camera_.width = in.width, camera_.height = in.height;
    textures_[int(ws::TextureKind::kDepth)] = Handle(in.depth_srv);
    textures_[int(ws::TextureKind::kWorldDepth)] = Handle(in.world_depth);
    textures_[int(ws::TextureKind::kSceneColor)] = 0;  // (a texture, not a view: Sky::Inputs::color)
    textures_[int(ws::TextureKind::kCover)] = Handle(in.cover);
    textures_[int(ws::TextureKind::kTerrain)] = Handle(in.terrain);
  }
  static uint64_t Handle(gfx::ITextureView* view) { return uint64_t(reinterpret_cast<uintptr_t>(view)); }
  static gfx::ITextureView* TextureView(uint64_t handle) {
    return reinterpret_cast<gfx::ITextureView*>(uintptr_t(handle));
  }

 private:
  mutable std::mutex mutex_;
  double seconds_ = 0.0;
  float sea_ = 0.0f;
  uint64_t frame_ = 0;
  ws::Camera camera_{};
  uint64_t textures_[WS_HOST_TEXTURE_COUNT] = {};
};

// The renderer's one host (sky.cpp sets it as WeatherSphere's, ws::SetHost).
WeatherSphereHost& TheWeatherSphereHost();

}  // namespace bf::render::weather

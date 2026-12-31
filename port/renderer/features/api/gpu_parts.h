// The parts of a frame whose time on the graphics card is taken, and what a feature is given to say where its part
// begins and ends (FeatureHost::timer). gpu_sections.h does it; a test may leave it out.
//
// The parts are the sections of NativeXRenderer's SectionTimers (renderer.cpp of 0.4.8.12; MIT, Copyright (c) 2026
// Gustavo Garcia) in its order and with its names, so that Reborn's benchmark report reads the same with either
// renderer. A name in brackets is a part of another one.
#pragma once
#include <cstdint>

#include "../../backend/backend.h"

namespace bf::render::features {

enum class GpuPart : uint8_t {
  kSky, kCloudsOver, kFog, kLens, kWet, kGroundProbe, kOcclusion, kLight, kAntialiasing, kUpscale, kMotionBlur,
  kDepthOfField, kSkyMarch, kSkyResolve, kSkyDraw, kLightDepth, kOcclusionDepth, kLightGather, kLightBlur,
  kOcclusionMain, kLightComposite, kOcclusionRest, kSkin, kSkinBloom, kMainView, kWholeFrame, kSkyCube,
  kCloudLight, kBlocker, kChristmas, kChristmasPalms, kChristmasModels, kChristmasRecolours, kChristmasBoss,
  kChristmasBossEffects, kIce, kParticles, kSurfaceMask, kFogReference, kSkyMarchReference, kCloudShadow,
  kCloudSteps, kNight, kCount
};

inline const char* gpu_part_name(GpuPart part) {
  static constexpr const char* kNames[size_t(GpuPart::kCount)] = {
      "sky", "clouds over", "fog and rain", "lens", "wet copies", "ground probe", "GTAO", "SSGI", "AA", "upscaler",
      "motion blur", "DOF", "(sky: the clouds' march", "the clouds' blend", "the sky drawn)",
      "(SSGI's depth and normals)", "(GTAO's depth and normals)", "(SSGI's light and gather)",
      "(SSGI's history and blur)", "(GTAO's occlusion and blur)", "(SSGI's composite)",
      "(GTAO's history and apply)", "weapon skin", "weapon skin bloom", "the game's 3D view", "the whole frame",
      "(sky: the sky-light cube)", "(sky: the clouds' light cache)", "(rain: the blocker map)", "Christmas decorations",
      "Christmas palm lights", "Christmas models", "Christmas recolours", "Christmas boss", "Christmas boss effects",
      "Wake Island Frozen's ice", "weather particles", "surface weather mask", "fog and rain (reference)",
      "(sky: the clouds' march, reference)", "(sky: the clouds' shadow map)", "clouds' simulation",
      "the night's lights"};
  return part < GpuPart::kCount ? kNames[size_t(part)] : "?";
}

class PartTimer {
 public:
  virtual ~PartTimer() = default;
  // Around a part's commands, inside a render pass or not; the two may go into different command buffers of the frame.
  // A part may come more than once a frame (its times are added), but not within itself.
  virtual void begin(VkCommandBuffer cmd, GpuPart part) = 0;
  virtual void end(VkCommandBuffer cmd, GpuPart part) = 0;
};

// A part from here to the end of the scope, all in one command buffer. Nothing without a timer.
class TimedPart {
 public:
  TimedPart(PartTimer* timer, VkCommandBuffer cmd, GpuPart part) : timer_(timer), cmd_(cmd), part_(part) {
    if (timer_) timer_->begin(cmd_, part_);
  }
  ~TimedPart() {
    if (timer_) timer_->end(cmd_, part_);
  }
  TimedPart(const TimedPart&) = delete;
  TimedPart& operator=(const TimedPart&) = delete;

 private:
  PartTimer* timer_;
  VkCommandBuffer cmd_;
  GpuPart part_;
};

}  // namespace bf::render::features

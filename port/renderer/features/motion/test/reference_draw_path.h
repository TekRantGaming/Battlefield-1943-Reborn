// NativeXRenderer's DrawPath as far as its ProcessMotion and TakeCameraVote need it (draw.h): run.py takes the two
// functions' text from its draw.cpp and draw.h into the build folder, and nxr_process.cc builds them on this.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include <camera_vote.h>
#include <motion.h>

namespace native_x_renderer {

struct GtaoProjection {
  float px = 0.0f, py = 0.0f, cx = 0.0f, cy = 0.0f, a = 0.0f, b = 0.0f;
  float near_plane() const;
  float far_plane() const;
  bool valid() const;
  static bool FromMatrix(const Mat4d& clip_from_position, GtaoProjection& out);
};

class DrawPath {
 public:
  struct MotionJob {
    uint64_t key = 0, shader_hash = 0;
    uint32_t count = 0;
    size_t at = 0;
    bool no_textures = false, crowded = false, crowded_check = false;
    float z_min = 0, z_max = 1;
    uint32_t jitter_size[2] = {1280, 720};
  };
  struct MotionBatch {
    std::vector<MotionJob> jobs;
    std::vector<uint8_t> data;
  };
  struct MotionKept {
    const MotionBatch* batch;
    uint32_t job;
    const uint8_t* previous;
    bool has_reprojection;
    Mat4d reprojection;
  };
  struct MotionCounts {
    uint64_t camera = 0, no_matrix = 0, other_registers = 0, not_camera = 0, small_change = 0;
  };
  void ProcessMotion(const MotionBatch& batch, uint32_t index);
  bool TakeCameraVote(Mat4d& reprojection, uint32_t& votes, uint32_t& offers);
  void DrainMotion() {}

  ObjectMotion object_motion_;
  CameraVote camera_vote_;
  bool object_motion_on_ = true, camera_vote_on_ = true;
  std::vector<MotionKept> motion_kept_;
  MotionCounts motion_counts_;
  uint64_t motion_register_counts_[256] = {};
  uint64_t vote_views_ = 0, crowded_checked_ = 0, crowded_wrong_ = 0;
  float vote_z_[2] = {0.0f, 1.0f}, weapon_vote_z_[2] = {0.0f, 1.0f};
  float vote_projection_[4] = {}, weapon_projection_[4] = {};
  bool camera_winner_valid_ = false;
  Mat4d camera_winner_{};
};

}  // namespace native_x_renderer

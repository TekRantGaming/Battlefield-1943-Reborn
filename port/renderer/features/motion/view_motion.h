// What the draws of the main view say of the camera's motion and of their own: the camera vote and the matching of
// draws put together as NativeXRenderer 0.4.8.12 does it for each draw (draw.cpp ProcessMotion, draw.h TakeCameraVote,
// and the test of DrawObjectMotion; its D118, D120, D810 to D816, D827). NOTICE has the licences.
//
// Host C++20, nothing of the game and no Vulkan. One thread at a time.
#pragma once
#include <cstdint>

#include "camera_vote.h"
#include "object_motion.h"

namespace bf::render::features::motion {

class ViewMotion {
 public:
  // A draw of the main view that writes depth.
  struct Draw {
    uint64_t key = 0;          // the same object's in every frame (object_motion.h)
    uint64_t vertex_hash = 0;  // of its vertex shader's microcode
    const uint8_t* constants = nullptr;  // the vertex shader's float constants, packed
    const uint8_t* registers = nullptr;  // and their numbers, ascending
    uint32_t count = 0;
    bool textures = false;  // its vertex shader samples textures: its own motion is never drawn
    float z_min = 0.0f, z_max = 1.0f;  // its viewport's depth range
  };
  // A draw that moved on its own.
  struct Moved {
    const uint8_t* previous = nullptr;  // its constants of the last frame, `Draw::count` of them, until end_frame
    bool has_move = false;              // it moved only as its matrix says: `move` is the whole of it
    Mat4d move{};
  };

  // The size of the picture that "a tenth of a pixel" is measured in: the game's own, 1280 x 720.
  void set_size(uint32_t width, uint32_t height) { width_ = width, height_ = height; }

  // Matches the draw with the last frame's and lets it vote. True when it moved on its own and is worth a draw into the
  // motion vectors; only with `objects`.
  bool draw(const Draw& d, bool objects, Moved& moved);
  // The camera's motion by the vote since the last call (last clip = camera x this clip), and a new vote begins. False:
  // no draw offered any.
  bool take(Mat4d& camera, uint32_t& votes, uint32_t& offers);
  // Whether a draw kept as moved went only with the camera that the last `take` gave.
  bool with_camera(const Moved& moved) const;
  void end_frame() { objects_.end_frame(); }

  // The depth range and the projection (clip z = a x view z + b; px, py) of the last draw that offered: of the world,
  // and of a nearer partition (the held weapon). They stay until another draw offers.
  struct Partition {
    float z_min = 0.0f, z_max = 1.0f;
    float a = 0.0f, b = 0.0f, px = 0.0f, py = 0.0f;
  };
  const Partition& world() const { return world_; }
  const Partition& weapon() const { return weapon_; }

  ObjectMotion& objects() { return objects_; }
  const ObjectMotion& objects() const { return objects_; }

  // Draws that went with the camera, that have no camera matrix, whose other constants changed, and that moved apart
  // from it.
  struct Counts {
    uint64_t with_camera = 0, no_matrix = 0, others_changed = 0, apart = 0, small_change = 0;
  };
  const Counts& counts() const { return counts_; }

  static constexpr double kCameraPixels = 0.1;  // a move this near the camera's is the camera's
  static constexpr uint32_t kLeaderVotes = 8;   // so many votes make a candidate the camera while the view is drawn

 private:
  CameraVote vote_;
  ObjectMotion objects_;
  uint32_t width_ = 1280, height_ = 720;
  bool camera_known_ = false;
  Mat4d camera_{};
  Partition world_, weapon_;
  Counts counts_;
};

}  // namespace bf::render::features::motion

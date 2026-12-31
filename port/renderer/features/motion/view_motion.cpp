// What the draws of the main view say of the camera's motion and of their own (view_motion.h).
#include "view_motion.h"

namespace bf::render::features::motion {

bool ViewMotion::draw(const Draw& d, bool objects, Moved& moved) {
  const uint8_t* last = nullptr;  // the same object's constants in the last frame
  const uint8_t* const previous = objects_.match(d.key, d.constants, d.registers, d.count, &last);
  const Mat4d* move = nullptr;
  uint32_t matrix = 0;
  bool transposed = false;
  if (last && find_camera_among(d.vertex_hash, d.constants, d.registers, d.count, matrix, transposed)) {
    const Mat4d current = matrix_at(d.constants, matrix, transposed);
    move = vote_.offer(current, matrix_at(last, matrix, transposed));
    Projection p;
    if (projection_from_matrix(current, p)) {
      (p.far_plane() > 20.0f ? world_ : weapon_) = {d.z_min, d.z_max, p.a, p.b, p.px, p.py};
    }
  }
  if (!objects || !previous || d.textures) return false;
  // An object that stands still has a new world, view and projection matrix whenever the camera moves (D120). When it
  // changed nowhere else, and its move is the camera's, it needs no draw of its own.
  if (!move) {
    if (objects_.changed_like_a_camera_value(d.constants, previous)) {
      ++counts_.small_change;
      ++counts_.with_camera;
      return false;
    }
    ++counts_.no_matrix;
  } else if (objects_.first_changed_outside(d.constants, previous, matrix, matrix + 4) >= 0) {
    move = nullptr;
    ++counts_.others_changed;
  } else {
    Mat4d leader;
    uint32_t votes = 0, offers = 0;
    if (vote_.result(leader, votes, offers) && votes >= kLeaderVotes && votes * 2 >= offers &&
        CameraVote::within_px(*move, leader, width_, height_, kCameraPixels)) {
      ++counts_.with_camera;
      return false;
    }
    ++counts_.apart;
  }
  moved.previous = previous;
  moved.has_move = move != nullptr;
  moved.move = move ? *move : Mat4d{};
  return true;
}

bool ViewMotion::take(Mat4d& camera, uint32_t& votes, uint32_t& offers) {
  camera_known_ = vote_.result(camera, votes, offers);
  vote_.begin();
  if (camera_known_) camera_ = camera;
  return camera_known_;
}

bool ViewMotion::with_camera(const Moved& moved) const {
  return moved.has_move && camera_known_ &&
         CameraVote::within_px(moved.move, camera_, width_, height_, kCameraPixels);
}

}  // namespace bf::render::features::motion

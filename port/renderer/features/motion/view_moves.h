// What is moved in the view after the game has placed it (docs/r2d/temporal.md), in the constants of its draws:
//
//   the held weapon's picture, while the player aims with Reborn's Iron Sight (../api/api.h SetWeaponLayerMove): its
//     sights come to the eye. The move lies between the weapon's view and its projection.
//   a model at the eye of a vehicle's camera, such as the slit a tank's driver looks through (SetAttachedCameraMove).
//     The game places it from the camera of its last step, 30 of them a second, and Reborn gives each frame a camera
//     between two steps, so the model would tremble against the frame. It is moved from the one camera to the other.
//
// A draw is known by its matrices alone: the weapon's by its field of view, so the weapon moves in every pass that draws
// it in that view; a model at the eye by its world matrix, which puts the eye where a recorded camera is and has the
// camera it was placed from at its origin. The rules and the sums are NativeXRenderer 0.4.8.12's (draw.cpp
// MoveWeaponLayer and MoveAttached), in their order, so the answers are the same to the bit. NOTICE has the licences.
//
// Host C++20, nothing of the game and no Vulkan. One thread at a time. test/ compares it with NativeXRenderer's code.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

#include "../game/matrices.h"

namespace bf::render::features::motion {

// What the vertex constants of a moved draw are to hold in place of the game's, as it lies in the registers.
struct MovedDraw {
  uint8_t camera = kNoRegister;  // the first of its camera matrix's four registers; kNoRegister: the draw is not moved
  uint8_t world = kNoRegister;   // the first of its world matrix's three, when that is moved too
  float camera_rows[16] = {};
  float world_rows[12] = {};

  bool moved() const { return camera != kNoRegister; }
};

class ViewMoves {
 public:
  // The weapon's move, a 4 x 4 in its view's space with the place in the fourth column, and py, 1 / tan(half the
  // vertical field of view) of that view. Null: the weapon stays where the game has it.
  void set_weapon(const double* move, float py);
  // The cameras of the last frames in a vehicle's view, 16 at most: the place of the frame's camera, that of the camera
  // its models were placed from, and the move from the second to the first, a 4 x 4 in the world's space with the place
  // in the fourth column. Of two that fit a draw as well, the one added later is taken.
  void clear_cameras() { cameras_ = 0; }
  void add_camera(const float (&position)[3], const float (&placed)[3], const double (&move)[16]);
  bool any() const { return weapon_on_ || cameras_; }

  // Whether a draw is moved, and what its constants hold then. `file` is its vertex shader's 256 vec4 as the game set
  // them, `float_bitmap` those the shader reads.
  bool look(uint64_t vertex_hash, const float* file, const uint64_t (&float_bitmap)[4], MovedDraw& out);

 private:
  struct Camera {
    float position[3], placed[3];
    Mat4d move;
  };

  bool move_weapon(const MatrixRegisters* row, const float* file, const uint64_t (&float_bitmap)[4], MovedDraw& out);
  bool move_at_eye(const MatrixRegisters* row, const float* file, const uint64_t (&float_bitmap)[4], MovedDraw& out);
  bool move_model(const Mat4d& camera, const double (&eye)[3], const float* rows, Mat4d& new_camera,
                  Mat4d& new_world) const;
  bool may_hold_camera(const float* rows) const;
  const MatrixRegisters* row_of(uint64_t vertex_hash);

  bool weapon_on_ = false;
  Mat4d weapon_{};
  float weapon_py_ = 0.0f;
  std::array<Camera, 16> records_{};
  uint32_t cameras_ = 0;
  float low_[3] = {}, high_[3] = {};  // the box of the records' `placed`
  VertexConstants scratch_;
  // The last shader seen at each place: its row in the table of matrices, null when it has none.
  struct Known {
    uint64_t hash = 0;
    const MatrixRegisters* row = nullptr;
  };
  std::array<Known, 512> known_{};
};

}  // namespace bf::render::features::motion

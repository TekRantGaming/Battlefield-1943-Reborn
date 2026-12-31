// The camera's motion from the draws of the view: the vote of NativeXRenderer 0.4.8.12 (camera_vote.cpp, its D118 to
// D123 and D833), written again. NOTICE has the licences.
//
// Each draw of the main view that carries a camera matrix offers the move from this frame's clip space to the last
// frame's, `previous x inverse(current)`. Whatever stands still offers the camera's own move. Offers that agree are one
// candidate, and the mean of the candidate with the most of them is the camera's motion.
//
// Host C++20, nothing of the game and no Vulkan. One thread at a time. test/ compares it with NativeXRenderer's code.
#pragma once
#include <cstdint>
#include <vector>

#include "../game/frame.h"

namespace bf::render::features::motion {

// The camera matrix of a draw among its packed float constants (CameraVote::FindCameraMatrix): the position of the
// first of its four registers, and whether they hold its columns. `registers` are the numbers of the `count` constants,
// 16 bytes each, in order. A shader of the matrix table (../game/matrices.h) is not guessed.
bool find_camera_among(uint64_t vertex_hash, const uint8_t* constants, const uint8_t* registers, uint32_t count,
                       uint32_t& index, bool& transposed);

class CameraVote {
 public:
  // A new vote: the draws of one view.
  void begin();
  // A draw's camera matrices of this frame and of the last (frame.h matrix_at). Its own move, valid until the next
  // offer; null when this frame's matrix has no inverse. A draw of a nearer depth partition (the held weapon) offers in
  // the world's clip space once a draw of the world was seen (D833).
  const Mat4d* offer(const Mat4d& current, const Mat4d& previous);
  // The camera's move so far (last clip = m x this clip), how many offers agreed and how many there were. False: none.
  bool result(Mat4d& m, uint32_t& votes, uint32_t& offers) const;

  // How far apart two moves put points over the screen and the depth range: the largest distance in pixels of a picture
  // of `width` x `height` (45 points, those behind a camera left out).
  static double distance_px(const Mat4d& a, const Mat4d& b, double width, double height);
  // Whether that is within `limit` pixels at 15 of them; the first beyond it ends the look (D122).
  static bool within_px(const Mat4d& a, const Mat4d& b, double width, double height, double limit);

  static constexpr double kTolerance = 2e-3;  // two offers agree within this share of their largest value

 private:
  struct Candidate {
    Mat4d first;  // what the next offers are compared with
    Mat4d sum;
    uint32_t votes = 0;
  };
  static constexpr size_t kCandidates = 16;
  std::vector<Candidate> candidates_;
  uint32_t offers_ = 0;
  // The last offer: draws one after another with the same matrices join its candidate without a new inverse.
  bool last_valid_ = false, last_counted_ = false;
  int last_candidate_ = -1;
  Mat4d last_current_{}, last_previous_{}, last_move_{};
  // The world's projection (clip z = a x view z + b), from the last draw whose far plane is beyond 20 m. Kept between
  // the frames.
  bool world_known_ = false;
  double world_a_ = 0.0, world_b_ = 0.0;
};

}  // namespace bf::render::features::motion

// What moves by itself in the main view, for the motion vectors of a temporal upscaler (docs/r2d/temporal.md, "Motion
// vectors that cost next to nothing").
//
// NativeXRenderer matches every draw of the view with last frame's by all its constants and draws each again whose
// constants changed otherwise than the camera (../motion/object_motion.h). The game names its matrices in its shaders'
// constant tables (../game/matrices.h), so here nothing is guessed: a draw stands at its world matrix and its bones,
// and it moved when these are not the ones that the same mesh had in the last frame. What waves in place, such as
// plants in the wind, keeps the camera's motion. The camera is read from the draws' matrices too.
//
// A draw is held against the one that followed the draw before in the last frame, then against those of its mesh that
// stood in the same quarter of a metre. Only what is not there moved or is new, and is looked for among all of its
// mesh.
//
// Host C++20, no Vulkan and nothing of the game. One thread at a time.
#pragma once
#include <cstdint>
#include <vector>

#include "../game/matrices.h"

namespace bf::render::features::temporal {

class Moving {
 public:
  struct Draw {
    uint64_t mesh = 0;                       // the same mesh's in every frame: its vertices, its indices, their count
    uint64_t vertex_hash = 0;                // of its vertex shader's microcode
    const float* file = nullptr;             // the 256 vec4 of its vertex shader's float constants
    const uint64_t* float_bitmap = nullptr;  // those it reads (four words)
    float z_min = 0.0f, z_max = 1.0f;        // its viewport's depth range
  };
  enum class Found : uint8_t {
    kNothing,  // its shader names no matrix of its own: it goes with the camera
    kStill,    // where it was
    kNew,      // it was not there in the last frame, or too far away to be the same
    kMoved,
  };
  // Before every draw of the view: the groups of four vertex constants that were written since the last call (bit 63
  // the first), all with `known` false. A shader with bones reads any of 200 constants, and what lies behind the bones
  // of its mesh is another mesh's: so the bones are those that were written for the draw.
  void constants_written(uint64_t vertex_hash, const float* file, uint64_t groups, bool known);
  // A draw of the main view that writes depth. For kMoved `previous` holds the constants it had in the last frame as
  // the shader reads them, packed in the order of their registers, until end_frame.
  Found look(const Draw& draw, const float*& previous);
  // For a draw that look() found moved, right behind it: which one of the last frame it was held to be. When all draws
  // of the frame were looked at, `stands` says that this one is where it was, and the draw is another of the same mesh
  // that came into the view, such as the next post of a fence. It did not move.
  uint32_t was() const { return next_ - 1; }
  bool stands(uint32_t was) const { return was < stands_.size() && stands_[was]; }

  // From here on the draws are the held weapon's, which has a camera of its own.
  void begin_weapon() { weapon_ = true; }

  // The world's camera: last frame's clip space from this frame's, clip = m x position. False: there is none, at the
  // first frame of a view or behind a cut.
  bool camera(Mat4d& reprojection) const;
  // A camera of this frame, and the depth range of the draws that it is read from. The game draws the world in slices
  // of depth, each with a depth range and planes of its own: together they are one depth, so any of them says it all,
  // and they differ in clip z alone. The world's is the one that reaches farthest, since the weapon's comes among them.
  struct View {
    bool known = false;
    bool transposed = false;  // its registers hold the columns
    float z_min = 0.0f, z_max = 1.0f;
    Projection projection;
    Mat4d camera{};
  };
  const View& world() const { return now().views[0]; }
  const View& weapon() const { return now().views[1]; }

  // The camera jumped since the last frame: another place, or another way to look, than a moving camera gets to.
  bool cut() const;

  // For a test: the cameras of all of the world's draws of this frame, to hold them against each other.
  struct Seen {
    View view;
    uint64_t vertex_hash = 0;
    float place[3] = {};  // where the draw stands, when it says so
  };
  void watch_cameras() { watched_ = true; }
  const std::vector<Seen>& cameras() const { return seen_; }

  void end_frame();
  void forget();  // no last frame: the view was closed

  struct Stats {
    uint64_t due = 0;  // of the draws that stood, those that came in last frame's order
    uint64_t draws = 0, nothing = 0, still = 0, fresh = 0, moved = 0;
    uint64_t trembled = 0;   // of the still ones, those whose matrices differ by a rounding alone
    uint64_t compared = 0;   // draws of the last frame that a moved one was compared with
    uint64_t no_camera = 0;  // moved, but the view of the draw is not known in both frames
  };
  const Stats& stats() const { return stats_; }

  // A place, in metres, or a row of a matrix that differs by less stood: a rounding far away. Near the eye that much is a
  // motion that is seen: 0.0001 m at 0.5 m is a third of a pixel of a 4K screen, in each frame, and at 150 frames a second
  // much of what moves is as slow. So it is a share of the distance as well, a hundredth of a pixel, and nothing for the
  // held weapon. What is told as moved without need costs its draw and no more.
  static constexpr float kTremble = 1e-4f, kTrembleShare = 5e-6f;
  static constexpr double kFarthest = 8.0;  // metres that a thing may move from one frame to the next
  // The same for one that stood in the frame before. When the camera turns, what comes into view found another of its mesh
  // that had just left it, and got the way between the two as its motion: up to 490 draws in a frame.
  static constexpr double kFromRest = 0.5;

 private:
  static constexpr uint32_t kCells = 4096;
  // The world is drawn in slices of the depth, and not all draws of a slice have the same planes: on Guadalcanal 349 draws
  // of the farthest one say 0.1005 / w and 2013 say 0.1000 / w, as all nearer slices do.
  struct Slice {
    View view;
    uint32_t draws = 0;
    bool derived = false;  // worked out of a matrix with the model's place in it: a rounding of its own
  };
  static constexpr uint32_t kSlices = 16;
  struct Entry {
    uint64_t mesh = 0;
    uint32_t own = 0, count = 0;  // its own constants in Frame::own, in vec4
    float place[3] = {};
    bool stood = false;
    uint32_t next = 0;  // the one before it in the same slot of `cells`, + 1
  };
  struct Frame {
    std::vector<Entry> entries;
    std::vector<uint32_t> meshes;  // of each entry the half of its mesh's number, to look through them fast
    std::vector<float> own;
    std::vector<uint32_t> cells = std::vector<uint32_t>(kCells);  // by mesh and place: the last entry there, + 1
    View views[2];  // the world's, and the held weapon's
    Slice slices[kSlices];
    uint32_t slice_count = 0, slice = 0;  // the one that is the world's
  };
  struct Known {
    uint64_t hash = 0;
    const MatrixRegisters* row = nullptr;
  };

  Frame& now() { return frames_[current_]; }
  const Frame& now() const { return frames_[current_]; }
  const Frame& last() const { return frames_[current_ ^ 1]; }
  Frame& last() { return frames_[current_ ^ 1]; }
  const MatrixRegisters* row_of(uint64_t vertex_hash);
  void read_camera(const Draw& draw, const MatrixRegisters& row, View& out) const;
  static void settle(Frame& f);
  void see_slice(const Draw& draw, const MatrixRegisters& row);
  const Entry* nearest(const Entry& e);  // the last frame's draw of the mesh that stands nearest
  float tremble(const Entry& e) const;
  bool trembles(const Entry& was, const Entry& e, const float* own) const;
  void put_previous(const Draw& draw, const MatrixRegisters& row, const Entry& was, uint32_t count, int view);

  Frame frames_[2];
  uint32_t current_ = 0;
  double eye_[3] = {};  // of the last frame
  bool has_eye_ = false;
  std::vector<uint8_t> stands_;  // of the last frame's entries, those that a draw of this frame found where they were
  uint32_t next_ = 0;  // in the last frame: the entry behind the one that the last draw was
  bool weapon_ = false;
  std::vector<Known> known_ = std::vector<Known>(4096);
  std::vector<float> before_ = std::vector<float>(1024);  // the constants of the draw before, as far as bones lie there
  uint64_t bone_groups_ = 0;                              // the groups from the first bone's on, of all shaders seen
  uint32_t bones_ = 0;                                    // vec4 that the bones of the last draw with bones have
  std::vector<std::vector<float>> packed_;  // of the moved draws of this frame
  uint32_t packed_used_ = 0;
  Stats stats_;
  bool watched_ = false;
  std::vector<Seen> seen_;
};

}  // namespace bf::render::features::temporal

// The view's camera as the sky's passes take it, and where the eye is and goes. NativeXRenderer 0.4.8.12's: the opaque
// moment, ApplyLateSky, TrackSkyEye, NoteListener and RoomDepth (renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia:
// LICENSE-NativeXRenderer).
#pragma once

#include <chrono>
#include <cstdint>

#include "../../sky/sky.h"
#include "scene_view.h"

namespace bf::render::weather {

// The inverse of a view projection's rows x, y and w; false when it has none.
bool inverse_xyw(const float m[4][4], double inverse[3][3]);

// The camera's part of the inputs, for a view of width x height pixels: to_ndc, inverse, inverse_t, eye and forward.
// False when it is no camera.
bool sky_camera(const SceneCamera& camera, uint32_t width, uint32_t height, Sky::Inputs& in);
// The same with the sky dome's matrix, which has no place: the eye stays as it was given, and so do to_ndc, width and
// height.
bool dome_camera(const float m[4][4], Sky::Inputs& in);

// How the world's farthest depth partition stores its depth (room_depth), all 0 when it is not the game's plain way.
void room_depth(const SceneTerrain& terrain, Sky::Inputs& in);

// Where the eye is and how fast it goes: a view without terrain (a plane's) has no camera of its own for a while.
class EyeTrack {
 public:
  // `fresh`: this frame's eye, noted. Else it is moved on from the last one known, for up to 20 seconds.
  void track(float eye[3], bool fresh);

 private:
  float last_[3] = {}, speed_[3] = {};
  std::chrono::steady_clock::time_point at_{};
  bool known_ = false;
};

// The listener of the weather's sounds stands where the camera does.
void note_listener(const float eye[3], const float forward_rows[3][3]);

}  // namespace bf::render::weather

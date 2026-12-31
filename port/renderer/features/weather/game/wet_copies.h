// The player's gun and the vehicles wet with rain: the draws of them sample copies of their textures with drops, runs
// and a wet film on them, made anew as the water moves (Sky::WetCopy), and their highlights are brighter. What lies on
// a colour texture keeps to the mesh, by the places its triangles have (wet_bake.h).
//
// The rules are NativeXRenderer 0.4.8.14's (D217, D302, D458, D470, D482, D486, D2203 in its draw.cpp and renderer.cpp;
// MIT, Copyright (c) 2026 Gustavo Garcia: LICENSE-NativeXRenderer). The pass is WeatherSphere's (NOTICE).
//
// A copy is made of what the draw samples, as there: of the HD pack's picture and of the weapon skin's copy too. What
// another feature draws in the place of a texture stays dry (the event's candy canes).
//
// One thread at a time, the one that draws.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "../../../draw/src/host_draw.h"
#include "wet_copy_set.h"

namespace bf::render::draw {
class HostSession;
}

namespace bf::render::weather {

class WetCopies final : public draw::DrawHook, public draw::TextureLoadHook {
 public:
  using Switches = WetCopySet::Switches;
  // A big endian word at a guest address, as a host value.
  using ReadGuest = uint32_t (*)(uint32_t address);

  // `pictures`: what is behind a view that a feature draws in place of a game's texture (null: such a texture stays dry).
  WetCopies(draw::HostSession& session, ReadGuest read, PictureOf pictures)
      : session_(session), read_(read), pictures_(pictures), copies_(pictures) {}

  // Once a frame, at its end. `count`: how many of the drops there can be, `show`: how strongly they show, both 0 to 1
  // (Sky::weapon_wet_count and weapon_wet_show; 0: dry). `in_world`: the game's world has been seen.
  void present(float count, float show, bool in_world, const Switches& switches);
  // The main view's eye, and how many pixels a metre is at one metre from it (0: not known).
  void set_eye(const float (&eye)[3], float pixels) { std::copy(eye, eye + 3, eye_), pixels_ = pixels; }
  // The main view is open: vehicles are wet in it alone.
  void set_in_view(bool in_view) { in_view_ = in_view; }
  bool on() const { return on_; }
  // Whether make has work: what the draws of the frame that ended asked for.
  bool due() const { return copies_.due(); }
  // Makes the copies asked for. `context` records, outside the draws.
  void make(Sky& sky, gfx::IRenderDevice& device, gfx::IDeviceContext& context) { copies_.make(sky, device, context); }
  // The GPU must be done with it.
  void release();

  // draw::TextureLoadHook
  void load(draw::GuestTextureLoad& load) override;
  // draw::DrawHook. The hook of the outdoor light must come before it: the highlights are of the lit colour. So must the
  // hook that gives a gun its skin: the drops lie on that.
  uint32_t calls() const override { return on_ ? uint32_t(draw::kHookConstants) | uint32_t(draw::kHookBefore) : 0u; }
  bool changes_constants(const draw::DrawHookInfo& draw, uint32_t stage, uint64_t hash) override;
  void constants(const draw::DrawHookInfo& draw, draw::DrawConstants& constants) override;
  void before(const draw::DrawHookInfo& draw, draw::DrawEdit& edit) override;

  struct Counts {
    uint64_t given = 0, shone = 0, fed = 0, replaced = 0, no_layout = 0;
    uint64_t others = 0;  // copies given that were made of a feature's picture
  };
  const Counts& counts() const { return counts_; }
  const WetCopySet& copies() const { return copies_; }

 private:
  struct Model {
    uint32_t vertices = 0, matrix_register = ~0u;
    WetBake::Clear clear;
  };
  // Where a vertex has what the bake reads, from the vertex shader's fetches: of its first vertex buffer.
  struct Layout {
    uint32_t fetch = ~0u, stride = 0;
    int position = -1, uv = -1, bone = -1;
    bool position_half = false, uv_32 = false;
  };
  const Model* vehicle(const draw::DrawHookInfo& draw) const;
  bool wet(const draw::DrawHookInfo& draw, const Model** model) const;
  // Null: its microcode is not where its object says (now).
  const Layout* layout(const draw::DrawHookInfo& draw, bool weapon);
  void feed(const draw::DrawHookInfo& draw, uint64_t id, const Model* model);
  double seconds() const;

  draw::HostSession& session_;
  ReadGuest read_;
  PictureOf pictures_;
  float count_ = 0.0f, show_ = 0.0f;
  bool on_ = false, in_view_ = false;
  float eye_[3] = {}, pixels_ = 0.0f;
  std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
  std::vector<Model> models_;  // by their vertices
  uint32_t models_version_ = ~0u;
  bool unlit_ = false;
  WetCopySet copies_;
  std::unordered_map<uint64_t, Layout> layouts_[2];  // by the vertex shader; a vehicle's, a weapon's
  Counts counts_;
};

}  // namespace bf::render::weather

// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
//
// Extensions (layout plan step 7): an engine's own features drawn inside WeatherSphere's passes, kept out of
// WeatherSphere itself. An extension reaches WeatherSphere four ways:
//   1. its constant slots: the blocks' ext_N fields (spec/blocks/*.toml), which it fills, at their fixed places; with
//      none filling a slot, the slot's WeatherSphere default (ws_spec.py's `default`) is there;
//   2. its GLSL pieces at the shaders' //@ext points, given at build time (weathersphere_embed_glsl's INSERTS files,
//      cmake/embed_glsl.cmake) and, for code a program composes at run time, Glsl(point) below;
//   3. its CPU fill of the blocks at the fill points (Fill), and the few questions the passes ask (Bolt, SeaGrey,
//      WantsPass);
//   4. its own passes or draws, which it makes itself from what the host gives (weathersphere/host.h).
// The engine registers its extensions (Extensions()) before WeatherSphere fills a block; WeatherSphere calls them in
// the order registered. Header-only, no graphics API's types: a block is its bytes, the engine's frame an opaque
// pointer (what the engine passes, for its own extensions).
#ifndef WEATHERSPHERE_EXTENSION_H
#define WEATHERSPHERE_EXTENSION_H

#include <stddef.h>
#include <stdint.h>

#include <algorithm>
#include <vector>

#include "weathersphere/host.h"

namespace ws {

// Where in the sky's fill an extension is called (each after WeatherSphere's own values at that point).
enum class FillPoint : int {
  kPalette = 0,    // the sky's palette set (horizon, mid, zenith, fog, moon): an extension may tint it
  kLightning = 1,  // the lightning's flash set: an extension may light the clouds itself and fill its slots
  kFogPass = 2,    // the fog pass's own values (its flags, the clouds over the view) set
};

// A pass that WeatherSphere may leave out when it has nothing to draw.
enum class Pass : int { kFog = 0 };

// What the fill knows when it calls an extension.
struct FillContext {
  const Host* host = nullptr;    // the program's host (GetHost()): may be null
  const void* frame = nullptr;   // the engine's frame (BF1943: native_x_renderer::Sky::Inputs)
  float sea = 0.0f;              // the sea's height in the world, as the sky takes it this frame
  float ground_fog = 0.0f;       // the ground fog's amount, 0 to 1
  bool lightning = true;         // the player's lightning on
  uint64_t pass = 0;             // how many of this fill point's calls came before (a pass counter)
};

class Extension {
 public:
  virtual ~Extension() = default;
  virtual const char* Name() const = 0;
  // Its authors and licence, for the log and the credits (WeatherSphere's licence never covers an extension).
  virtual const char* Credit() const { return ""; }
  // The constant slots it fills, a bit each: bit 0 a block's ext_1, bit 1 ext_2 and so on.
  virtual uint32_t Slots() const { return 0; }
  // GLSL for a point a program composes at run time (e.g. "sky.fog_ps.functions"), or null: none.
  virtual const char* Glsl(const char* point) const { (void)point; return nullptr; }
  // Its part of a block (the sky's: WsSkyConstants, `size` bytes) at a fill point.
  virtual void Fill(FillPoint point, const FillContext& ctx, void* block, size_t size) {
    (void)point, (void)ctx, (void)block, (void)size;
  }
  // A lightning bolt of its own for the fog pass's bolt, when no developer's held one is: true and where (the world's
  // x and z), how bright (0 to 1) and its shape's seed. Asked before the storm's own lightning.
  virtual bool Bolt(const FillContext& ctx, float* x, float* z, float* light, uint64_t* seed) {
    (void)ctx, (void)x, (void)z, (void)light, (void)seed;
    return false;
  }
  // How much of the storm's greying the sea's far band keeps under its colours (1: all, as WeatherSphere's own).
  virtual float SeaGrey(const void* block, size_t size) const { (void)block, (void)size; return 1.0f; }
  // True: the pass is drawn even when WeatherSphere has nothing of its own to draw in it.
  virtual bool WantsPass(Pass pass, const void* block, size_t size) const { (void)pass, (void)block, (void)size; return false; }
};

// The registered extensions, in order.
class ExtensionList {
 public:
  void Add(Extension* e) {
    if (e && std::find(list_.begin(), list_.end(), e) == list_.end()) list_.push_back(e);
  }
  void Remove(Extension* e) { list_.erase(std::remove(list_.begin(), list_.end(), e), list_.end()); }
  const std::vector<Extension*>& All() const { return list_; }
  bool Empty() const { return list_.empty(); }
  // The slots taken, a bit each (each slot is one extension's: Clash() says when two claim one).
  bool Clash() const {
    uint32_t s = 0;
    for (const Extension* e : list_) {
      if (s & e->Slots()) return true;
      s |= e->Slots();
    }
    return false;
  }
  uint32_t Slots() const {
    uint32_t s = 0;
    for (const Extension* e : list_) s |= e->Slots();
    return s;
  }
  void Fill(FillPoint point, const FillContext& ctx, void* block, size_t size) const {
    for (Extension* e : list_) e->Fill(point, ctx, block, size);
  }
  bool Bolt(const FillContext& ctx, float* x, float* z, float* light, uint64_t* seed) const {
    for (Extension* e : list_)
      if (e->Bolt(ctx, x, z, light, seed)) return true;
    return false;
  }
  float SeaGrey(const void* block, size_t size) const {
    float g = 1.0f;
    for (const Extension* e : list_) g *= e->SeaGrey(block, size);
    return g;
  }
  bool WantsPass(Pass pass, const void* block, size_t size) const {
    for (const Extension* e : list_)
      if (e->WantsPass(pass, block, size)) return true;
    return false;
  }

 private:
  std::vector<Extension*> list_;
};

inline ExtensionList& Extensions() {
  static ExtensionList list;
  return list;
}

}  // namespace ws

#endif  // WEATHERSPHERE_EXTENSION_H

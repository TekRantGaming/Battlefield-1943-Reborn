// The Christmas event's photo textures: a set of pictures as two arrays with mips, the colours (sRGB) with the roughness
// in alpha, and the normals (rg) with the height in blue.
//
// A thread reads them, gives them their mips and puts them into the card's memory, so that no frame waits for them. It
// is begun when the event is switched on, while the level loads (game/event_game.cpp).
#pragma once
#include "common.h"

#include <atomic>
#include <vector>

#include "mips.h"

namespace bf::render::event {

struct PhotoFiles {
  const char* folder;        // in event_folder()
  const char* const* names;  // each layer's: <name>_c.jpg its colours, <name>_n.jpg normals and height, <name>_r.jpg roughness
  int count;
  int needed;     // so many first layers must be there; one after them that is not is a plain one
  uint32_t size;  // the width and height of every picture
  const char* what;     // for the log
  const char* without;  // ... what is drawn when they are not there
  const char *colours, *normals;  // the arrays' names
};

class Photos {
 public:
  explicit Photos(const PhotoFiles& files) : files_(files) {}
  // Begins to read them, the first time. The device lives to the program's end.
  void start(gfx::IRenderDevice* device);
  bool there() const { return there_.load(std::memory_order_acquire); }
  // Once they are there:
  gfx::ITexture* colours() const { return colours_; }
  gfx::ITexture* normals() const { return normals_; }

 private:
  void read(gfx::IRenderDevice* device);

  const PhotoFiles files_;
  std::atomic<bool> started_{false}, there_{false};
  gfx::RefCntAutoPtr<gfx::ITexture> colours_, normals_;
};

// Square pictures of one size with their mips, as an array.
gfx::RefCntAutoPtr<gfx::ITexture> make_array(gfx::IRenderDevice* device, uint32_t size, const std::vector<Mips>& layers,
                                             bool srgb, const char* name);

}  // namespace bf::render::event

// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer christmas_textures.cpp of 1943 Reborn 0.4.8.12 (MIT, LICENSE-NativeXRenderer beside
// this file), moved to our own GPU layer. The files are read in photos.cpp.
// NativeXRenderer - see christmas_textures.h (D601).
#include "textures.h"

#include <chrono>
#include <cstdlib>
#include <string>

#include "photos.h"

using namespace bf::render::gfx;

namespace bf::render::event {

namespace {

constexpr const char* kNames[kPhotoCount] = {"bark",  "needles", "ice",     "snow",  "paper", "satin",
                                             "felt",  "fur",     "leather", "wood",  "brushed", "iron",
                                             "foil",  "biscuit", "sugar",   "rubber", "coal"};
constexpr PhotoFiles kFiles{"textures", kNames, kPhotoCount, kPhotoCoal, 512, "Christmas photo textures (D601)",
                            "the event's own patterns kept", "Christmas photos", "Christmas photo normals"};

Photos& xmas_photos() {
  static Photos all(kFiles);
  return all;
}

}  // namespace

void XmasPhotosAhead(IRenderDevice* device) { xmas_photos().start(device); }

XmasPhotoViews XmasPhotos(IRenderDevice* device) {
  XmasPhotoViews v;
  if (!device) return v;
  Photos& read = xmas_photos();
  read.start(device);
  // One layer of one texel: colour a middle grey (0.5 in linear light: a grey layer's mean), roughness 0.63; a flat
  // normal, a middle height.
  static const RefCntAutoPtr<ITexture> neutral_colour =
      make_array(device, 1, {{{188, 188, 188, 160}}}, true, "Christmas photos (none yet)");
  static const RefCntAutoPtr<ITexture> neutral_normal =
      make_array(device, 1, {{{128, 128, 128, 255}}}, false, "Christmas photo normals (none yet)");
  // Tests: NXR_XMAS_PHOTOS=0 the photos left out (the neutral layer: the materials' own patterns), =ab on and off by
  // turns, 5 s each (on first), for pictures and GPU times old and new in the same views.
  static const int mode = [] {
    const char* e = std::getenv("NXR_XMAS_PHOTOS");
    if (!e) return 1;
    return std::string(e) == "0" ? 0 : std::string(e) == "ab" ? 2 : 1;
  }();
  static const auto since = std::chrono::steady_clock::now();
  const double age = std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count();
  const bool off = mode == 0 || (mode == 2 && int(age / 5.0) % 2 == 1);
  const bool ready = read.there() && !off;
  ITexture* const c = ready ? read.colours() : neutral_colour.RawPtr();
  ITexture* const n = ready ? read.normals() : neutral_normal.RawPtr();
  if (!c || !n) return v;
  v.colour = c->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  v.normal = n->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  v.ready = ready;
  return v;
}

// The shader side. XmasPhoto samples a layer on a thing from three sides of its own frame: q the place in that frame
// (any units: a thing's frame may be its metres or its size taken as 1), w the world place, n the world normal (bent
// here by the layer's normal map, `bend` its strength), `tiles` the repeats a metre. It returns false where the
// screen gives no frame to work from (a pixel edge on), else the colour (linear) with the roughness in alpha, and
// the height (0 to 1). Everything it needs of the thing's frame comes from the screen's derivatives (Mikkelsen's
// surface gradients, "Surface Gradient Based Bump Mapping", 2020): the metres in a unit of q, how far each of q's
// axes leans out of the surface (the three sides' weights) and q's directions along it (the bumps), whichever way
// round the frame's axes are and however it is turned or scaled. A frame scaled the same along its three axes only.

}  // namespace bf::render::event

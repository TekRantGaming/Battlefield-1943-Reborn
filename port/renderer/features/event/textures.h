// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer christmas_textures.h of 1943 Reborn 0.4.8.12 (MIT, LICENSE-NativeXRenderer beside
// this file), moved to our own GPU layer.
// NativeXRenderer - D601: the Christmas event's photo textures (TekRantGaming, 12 Dec 2026: "Can everything be textured
// now?", and CC0 photo textures chosen over our own).
//
// Sixteen texture sets from ambientCG (CC0), packed by tools/xmas_textures.py into the game's data/christmas/textures
// folder: for each layer its colour (_c.jpg), its normal and height (_n.jpg) and its roughness (_r.jpg), 512 x 512.
// Read on a thread of their own (photos.h) into two texture arrays with mips: the colours (sRGB) with the roughness in
// alpha, and the normals (rg, OpenGL's: green up the picture) with the height in blue. Until then, or without the files,
// two arrays of one neutral layer: a shader tells them apart by their layer count (XmasPhotoReady in shaders/) and keeps
// its own patterns.
//
// Sampled by the boss mode's things (xmas_boss.cpp: the tree, its minions and thrown things, Santa's Air Raid's targets)
// and the decorations (christmas.cpp: the firs, snowmen and tinsel), each from three sides in its own frame (no UVs).
#pragma once
#include "common.h"

#include <cstdint>


namespace bf::render::event {

// The layers, in tools/xmas_textures.py's LAYERS order. "Grey" ones are colourless (their brightness about a mean of
// 0.5 in linear light) for the shader to tint.
enum XmasPhoto : int {
  kPhotoBark = 0,  // Bark014
  kPhotoNeedles,   // Moss002 (a dense moss reads as a fir's needles)
  kPhotoIce,       // Ice003, grey
  kPhotoSnow,      // Snow010A
  kPhotoPaper,     // Paper006, grey
  kPhotoSatin,     // Fabric019, grey
  kPhotoFelt,      // Fabric034, grey
  kPhotoFur,       // Fabric084, grey
  kPhotoLeather,   // Leather026
  kPhotoWood,      // Wood049
  kPhotoBrushed,   // Metal032, grey
  kPhotoIron,      // Metal038
  kPhotoFoil,      // Foil002, grey
  kPhotoBiscuit,   // Cork002 (gingerbread)
  kPhotoSugar,     // Plaster003, grey
  kPhotoRubber,    // Rubber004, grey
  kPhotoCoal,      // Rock031, grey (13 Dec 2026: Krampus's coal; a dark layered rock reads as coal once tinted)
  kPhotoCount
};

struct XmasPhotoViews {
  gfx::ITextureView* colour = nullptr;  // Texture2DArray: rgb colour (sRGB), a roughness
  gfx::ITextureView* normal = nullptr;  // Texture2DArray: rg normal, b height
  bool ready = false;                        // the photos (else the neutral layer)
};

// Begins to read them, before anything is drawn with them.
void XmasPhotosAhead(gfx::IRenderDevice* device);
// The arrays to bind (never null once the device could make the neutral ones). Begins to read them, too.
// Bind them with an anisotropic, wrapping sampler.
XmasPhotoViews XmasPhotos(gfx::IRenderDevice* device);

}  // namespace bf::render::event

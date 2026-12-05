// Ground paint: the map editor's Dirt and Grass brushes, laid into a level's terrain archive when the map's level is
// built (custom_maps.cpp BuildTerrain).
//
// Decoded for Coral Sea on 19 Nov 2026 (branch claude/coral-sea-conquest), for all four levels on 25 Nov:
// - Visual.res, after the big endian words (66, 1, 15, R, 128): 21845 records of 8 bytes, the first 128 x 128 one per
//   16 m patch of the heightfield's ground (rows in z; the rest hold flags, not tiles). A patch's record is four u16
//   mask tiles, one for each of its masked layers in order. Later, after 21848 bytes and the word 128, a 128 x 128 byte
//   map gives each patch's shader mix: the n-th of the file's PatchMaskShaders names (Wake_Grey_Wake_Grass_Wake_Destr
//   ...), whose words name its layers (grey, grass, cliffs, sand, dirtyard, conc, destr, seafloor). The first layer is
//   the base; some layers need no mask (Wake and Guadalcanal: grass, cliffs, destr, seafloor; Iwo Jima and Coral Sea
//   mask their grass), found from which slots the patches fill.
// - Tiles 0 and 1 both draw as none of a layer (tile 1 is all 255 in the atlas but drawn as none: Iwo Jima).
// - MaskTileAtlas.res: one channel DXT5 alpha blocks from 0x5C, 1024 wide (1024 or 512 high), Xbox 360 tiled, 16 bit
//   words swapped; 15 x R tiles of 66 pixels (64 + a border), R 7 (Wake, Iwo Jima) or 15. A tile covers a 64 m block
//   (32 x 32 blocks); each of the block's 16 patches draws its own quarter of its own tile (0: none of the layer).
// - The masks are drawn only near the camera (about 110 m); far off, roads are decals (AddTrailDecals).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "map_file.h"

namespace bf1943::ground_paint {

struct Result {
  bool ok = false;      // false: the files are not as decoded (left as they were)
  std::string why;      // when not ok
  int blocks = 0;       // blocks of the ground repainted
  int skipped = 0;      // blocks left alone for want of a free tile in the atlas
  int merged = 0;       // near identical tiles merged to free slots
  int grown = 0;         // the half height atlas made full height for room
  int patches_without = 0;  // 16 m patches the paint reached whose mix has no slot for its layer (left as they are)
  int dabs_without_layer = 0;  // dabs naming a layer this level does not mask (left out)  // patches the level has no such mix for (left without the paint)
  std::string layers;   // the layers dirt and grass work on this level
};

// Paints `paint` into a terrain archive's mask atlas and Visual.res, in place; the ground box is the heightfield's
// (x0, z0) to (x1, z1). On a false ok both are left as they were.
// Dirt lays the level's dirt yard layer (sand where it has none) and takes masked grass away; grass the other way. A
// 16 m patch whose shader mix lacks the layer takes the level's mix with it added. Coral Sea: dirt takes its grass away.
Result Paint(std::vector<uint8_t>& atlas, std::vector<uint8_t>& visual, const std::vector<maps::GroundPaint>& paint,
             double x0, double z0, double x1, double z1);

// Trails as road decals: the masks are drawn only near the camera (about 110 m); the levels' own roads seen from
// afar are decals. Visual.res starts with them: a word, the record count, then records (shader, its Z only shader, ug
// mask: three names ending in 0, then first index, triangle count, box min x y z, max x y z, a word), the vertex
// count, the vertex bytes (28 each: x y z, across 0 to 1, along in metres, four halves), the index count, the
// vertices, the indices (u32, a triangle list). Consecutive dirt dabs become a trail of the level's DirtRoad decal,
// 2 x radius wide, laid on `ground` (y at x, z); one new record. False (visual unchanged): the level has no road decal
// (Coral Sea) or the list is not as decoded. `added`: the triangles added.
// flip: -1 the road's own winding (from its first triangle), 0 or 1 given (a seeded road has no triangles of its own).
bool AddTrailDecals(std::vector<uint8_t>& visual, const std::vector<maps::GroundPaint>& paint,
                    const std::function<double(double, double)>& ground, int& added, std::string& why, int flip = -1);
// A level with no decals (Coral Sea) given another level's DirtRoad record (`from`: that level's Visual.res, Wake
// Island's): the record with no triangles of its own, so AddTrailDecals can lay trails with it; `flip` its winding.
// The decal's shader and textures belong to that level: the level build brings them (custom_maps.cpp). False (visual
// unchanged): this level has decals already, or `from` has no DirtRoad record.
bool SeedRoadDecal(std::vector<uint8_t>& visual, const std::vector<uint8_t>& from, int& flip, std::string& why);

// The atlas's mask at pixel (x, y), 0 to 255; -1 when the atlas is not as decoded or the pixel is outside it.
int MaskPixel(std::vector<uint8_t>& atlas, int x, int y);
// Patch (px, pz)'s tile for a layer ("dirtyard", "grass", "sand" ...; 0: none) and its mix; false: not as decoded.
bool PatchTile(const std::vector<uint8_t>& visual, int px, int pz, const std::string& layer, int& tile, int& mix);

// A dab's strength at distance d from its centre (1 inside the hard core, 0 at the radius and beyond).
double Strength(const maps::GroundPaint& p, double d);

}  // namespace bf1943::ground_paint

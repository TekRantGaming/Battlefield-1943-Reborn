// NativeXRenderer - the Christmas event's look on the game's own models (D416 on; christmas.h has the switch, the
// weather, the trees, the snowmen and the tinsel).
//
// The pieces here change or add to what the game draws, only while ChristmasOn() (christmas.h): with the event off
// nothing here is looked at past that switch, and the game draws exactly as before.
//
// How the game's models are told apart: by the textures their draws sample. Each texture is known by its content key
// (as the HD pack's, D149: XXH3 of its first level's data in guest memory, up to 64 KB, xor its guest format << 56,
// width << 32 and height << 16), worked out when it loads, only for the few sizes and formats in the table
// (ChristmasTextureKind); a texture so found keeps its kind (GuestTextures::ChristmasKind) and every draw that samples
// it is then known (DrawPath: the palm's bark, a bomber's body, a soldier's head...).
#pragma once

#include <cstdint>

#include "RefCntAutoPtr.hpp"
#include "Shader.h"

namespace Diligent {
struct IRenderDevice;
struct IDeviceContext;
struct IDeviceObject;
struct Viewport;
struct Rect;
}

namespace native_x_renderer {

// The game's textures the event knows (the names are the game's own, from its archives).
enum XmasTexture : uint8_t {
  kXmasNone = 0,
  kXmasPalmBark,     // Textures/Trees/PalmTreeBark_01: the palms' trunks (D416)
  kXmasPalmTop,      // Textures/Trees/PalmTreeBarkTop_01: the palms' crowns, where the fronds grow (D416)
  kXmasBomberUS,     // the air raid's US bomber's body (mithchell_d, the B-25) (D418)
  kXmasBomberJP,     // the air raid's Japanese bomber's body (T_jap_Sally_bomber_D, the Ki-21) (D418)
  kXmasEmitters,     // the level's particle atlas (Levels/<level>/emittertexturealpha): explosions, smoke, dust (D419)
  kXmasBazookaUS,    // the Infantry's M18, both armies' (US_M18_CM): a candy cane (D420)
  // D667: the infantry's rifles, only their wood painted (D420 took the Type 5, Jap_Type5_D, for a bazooka and
  // painted all of it):
  kXmasRifleJP,      // the Type 5 rifle (Jap_Type5_D): red and white
  kXmasRifleUS,      // the M1 Garand: green and white
  // D671: the grenades, thrown and launched alike (each army's hand and rifle grenades share one colour texture):
  kXmasGrenadeUS,    // the Americans': red
  kXmasGrenadeJP,    // the Japanese: green
  kXmasUniformUS,    // the Americans' uniform (US_Body_Color): Santa's red (D420)
  kXmasUniformJP,    // the Japanese uniform (Jap_Body_Color): the elves' green (D420)
  kXmasUniform1pUS,  // the American's own sleeves in first person (US_1pBody_Color) (D420)
  kXmasTnt,          // the Scout's charge (US_Explosive_tnt_D): a wrapped present (D420)
  kXmasGingerbread,  // the beach houses far off (beachhouse_t01, t02, their baked colour): gingerbread (D422)
  kXmasHutWall,      // near: the walls' colour (Colors_Architecture/Fasade_t03_C): gingerbread (D422)
  kXmasHutTrim,      // near: the frames' colour (the shared Grey_t01_C under a wood detail): icing (D422)
  kXmasHutRoof,      // near: the roof's colour (the same grey under the roof's tiles): gingerbread, sweets on (D422)
  kXmasHutWoodDf,    // near: the frames' wood grain (Wood_t09_Df, Wood_t31_Df): faint, for the icing (D422)
  kXmasHutGrey,      // (Colors_Generic Grey_t01_C: made the frames' or the roof's by the draw's detail texture, D422)
  kXmasHutRoofDf,    // (the roof's tiles: RoofTiles_t06_Df, t06v02_Df; D422)
  kXmasHeadUS,       // the Americans' heads (US_Head_Color): a Santa hat on top (D421)
  kXmasHeadJP,       // the Japanese heads (Jap_Head_Color): an elf's green hat on top (D421)
  kXmasKitUS,        // the Americans' kit (US_Items_Color: helmet, pack, belts): a helmet lifts the hat (D421)
  kXmasKitJP,        // the Japanese scouts' cap (jap_hat_diffuse): the same (D421)
  kXmasBomb,         // the air raid's bombs: presents (D423)
  // D428: not the event's: the grass drawn white while it snows (any snow, the event's or the weather's).
  kSnowGrassGround,  // the terrain's grass layers (grass_leaf_01_C, the sand grass)
  kSnowGrassPlant,   // the grass drawn as plants (Beach_Grass_01_C)
  // D449: the ferns, weeds and scrub (UG_Set_01, MEBushLeaves_01): white as the grass (kSnowGrassPlant) unless the
  // foliage's dusting is on (SetSnowFoliageDust), which lays its snow on their upper parts instead.
  kSnowFoliagePlant,
  // D542: the undergrowth's own atlas of grass tufts, weeds and ferns (UG_Set_01, the undergrowth's Smallplant_01, its
  // pixel shader FCA2AAACEE8BA471): a foliage plant (D449's dusting) unless SetSnowUndergrowthWhite, then white as the
  // grass (kSnowGrassPlant), with D533's tint swap.
  kSnowUndergrowth,
  kXmasTextureCount
};

// The kind of a texture being loaded (kXmasNone for nearly all): its guest format (xenos::TextureFormat), size, its
// first level's data in guest memory and that level's size there.
uint8_t ChristmasTextureKind(uint32_t guest_format, uint32_t width, uint32_t height, const uint8_t* guest,
                             uint64_t guest_base_size);
const char* ChristmasTextureName(uint8_t kind);
// NXR_XMAS_HUT_LOG=1 (tests, D422): every texture's content key kept at its load (0 otherwise), for the log of the
// textures drawn at the buildings with rooms.
bool ChristmasHutLog();
uint64_t ChristmasTextureKey(uint32_t guest_format, uint32_t width, uint32_t height, const uint8_t* guest,
                             uint64_t guest_base_size);

// D416: the palms' lights. The palm's draws (its trunk's and its crown's, by their bark textures) are drawn again
// after the opaque world (DrawPath::DrawXmasPalms) with the game's own vertex shader and this pixel shader, adding
// small glowing bulbs to the picture where their strings run: wound round the trunk as a helix in the bark texture's
// own place (u round the trunk, v along it), and two rings round the crown. `location`: the interpolator the game's
// pixel shader reads the bark's texture place from (one shader for each, made on first use).
Diligent::RefCntAutoPtr<Diligent::IShader> CreateChristmasPalmShader(Diligent::IRenderDevice* device, uint32_t location);
// Its constants (12 floats, after the motion pass's own four in XeMotionConstants): for a draw of this kind, the
// texture place's two components in the interpolator (0 x to 3 w).
void ChristmasPalmConstants(float out[12], uint8_t kind, uint32_t u_component, uint32_t v_component);

// D418: a draw of the air raid's bombers was seen now (DrawPath, while the event is on); the seconds since the last
// (native_x_renderer.h ChristmasBombersSeconds, for the event's sounds).
void ChristmasNoteBomber();

// D419: whether a texture of this kind makes its draw snow (DrawPath: the draw's pixel shader made snow).
inline bool ChristmasSnowKind(uint8_t kind) { return kind == kXmasEmitters; }

// D420: the recoloured copies (christmas_recolour.cpp). Whether this kind of texture is drawn with one while the event
// is on; in a draw, the copy's view for this texture's (asked for if there is none yet; `view` until it is made); and
// between draws, once a frame, the copies asked for made (true if it drew: render targets changed).
inline bool ChristmasRecolourKind(uint8_t kind) { return kind >= kXmasBazookaUS && kind <= kXmasHutWoodDf; }
// D422: a texture shared with other models (fences, piers): recoloured only in the draws at a building with rooms
// (DrawPath::XmasAtHut). The grey: by the other textures of its draw (DrawPath::XmasHutGrey), the frames' or the
// roof's, or left as it is.
inline bool ChristmasHutKind(uint8_t kind) { return kind >= kXmasHutWall && kind <= kXmasHutWoodDf; }
// D604: `loads`, how many times the game's texture has been loaded (GuestTextures::ChristmasKind): a copy made from an
// earlier load is made again from this one.
Diligent::IDeviceObject* ChristmasRecolourView(Diligent::IDeviceObject* view, uint8_t kind, uint64_t frame,
                                               uint32_t loads);
void SetSnowGrassSpeckle(bool on);  // D669: the grass's plants keep their own colour (the fog pass speckles them)
bool ChristmasRecolourWaiting();
bool ChristmasRecolourMake(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context, uint64_t frame);

// D428 (ThatZaliaSGuy, 12 Dec 2026: "Instead of build-up, we're going to simplify it by changing any grass texture color
// to a snow white color"): while it snows on the map, whether the event is on or not, the game's grass textures (the
// terrain's grass layers and the grass and scrub drawn as plants, by their content keys) are drawn with copies made
// white (ChristmasRecolourView, the same copies as D420's): the texture's own light and shade kept about its average, a
// slightly blue white, its alpha as it was. SnowGrassStep, once a frame: the sky's "snowing on the map" (0 to 1,
// Sky::SnowGrassTarget; none when it is older than 3 s, the fog pass not running) followed at a quarter a second, so
// the white comes in and goes over 4 s; the copies made again at each 16th of it. SnowGrassOn: any white now (the
// draws look for the grass's textures only then); with no snow the game's own textures, exactly as before.
inline bool SnowGrassKind(uint8_t kind) {
  return kind == kSnowGrassGround || kind == kSnowGrassPlant || kind == kSnowFoliagePlant || kind == kSnowUndergrowth;
}
// D542: native_x_renderer_snow_undergrowth_white, once a frame.
void SetSnowUndergrowthWhite(bool on);
bool SnowUndergrowthWhite();
void SetSnowFoliageDust(bool on);  // D449: native_x_renderer_snow_foliage, once a frame
// D536: whether the terrain's grass layers are drawn white (D428's kSnowGrassGround): off with
// native_x_renderer_snow_ground_colour_map (the terrain multiplies them by its colour map, so white glowed yellow).
void SetSnowGroundWhite(bool on);
void SnowGrassStep(float target, bool fresh);
bool SnowGrassOn();
float SnowGrassWhite();  // D447, D448: the white now (0 to 1), followed as SnowGrassStep has it

// D423: Santa's sleigh (christmas_sleigh.cpp). The bombers' draw (while the event is on): its vertex shader's
// constants (the planes' matrices from c17), kept for this frame; whether the sleigh's models are loaded (the
// bombers' draw is left out only then); and in the Christmas models' pass, a sleigh and its team for each plane.
void ChristmasBomberPlanes(const float* constants, uint64_t frame);
bool ChristmasSleighReady();
// A draw with its matrix (c17) in a plane's room (its propellers, its glass, its shadows), left out too. A bomb's draw:
// its place kept for a present (true: the bomb is not drawn). The bombers' draw's camera (its view-projection, viewport
// and depth test), for the sleighs where no terrain is drawn (the raid's camera over the sea, christmas_sleigh.cpp).
// D427: only a model's draw (its vertex shader's world matrix at `world` or its bones from `bones`, 255 none, as the
// matrix table lists them: the planes' parts and shadows have theirs at c17 on): a matrix that happens to be in a
// plane's room in any other draw's constants (a full screen pass's camera, the bomb sight's camera being in the plane)
// had the whole pass left out, the picture frozen until the camera moved off (TekRantGaming's playtest of 10 Dec
// 2026). `any`: every draw, as before (NXR_XMAS_BOMBER_PART_OLD=1, to compare).
bool ChristmasBomberPart(const float* constants, uint32_t index_count, uint64_t frame, uint64_t vertex_shader,
                         uint8_t world, uint8_t bones, bool any);
void ChristmasRaidCamera(const float* constants, const Diligent::Viewport& viewport, const Diligent::Rect& scissor,
                         const float ndc_scale[3], const float ndc_offset[3], uint8_t depth_func, uint32_t world,
                         uint64_t frame);
struct TerrainFrame;
bool ChristmasRaidCameraNow(TerrainFrame* out, uint64_t frame);
bool ChristmasBombPlace(const float* constants, uint64_t frame);
class ChristmasModels;
void ChristmasSleighsAdd(ChristmasModels& models, uint64_t frame);

// D421: Santa's hats (christmas_hats.cpp). A draw of a head or a kit (kXmasHeadUS to kXmasKitJP): its vertex shader's
// constants (c0 to c255, its bones from c17), its vertices in the game's memory (big endian; the position at
// `position`, three floats or, `position_half`, four half floats; its four bones bytes at `bone`, their weights at
// `weight` (none: the first bone's alone), the first the last byte, as the weapon export reads it) and its indices
// (null: none).
struct XmasHeadDraw {
  const float* constants = nullptr;
  const uint8_t* vertices = nullptr;
  uint32_t vertex_count = 0, stride = 0;
  int position = -1, bone = -1, weight = -1;
  bool position_half = false;
  const uint8_t* indices = nullptr;
  uint32_t index_count = 0;
  bool index_32 = false;
  // Its camera (the hats' draw takes the depth partition it is drawn in, where the terrain's do not reach: xl65).
  const Diligent::Viewport* viewport = nullptr;
  const Diligent::Rect* scissor = nullptr;
  const float* ndc_scale = nullptr;
  const float* ndc_offset = nullptr;
  uint8_t depth_func = 0;
};
inline bool ChristmasHeadKind(uint8_t kind) { return kind == kXmasHeadUS || kind == kXmasHeadJP; }
inline bool ChristmasHatKind(uint8_t kind) { return kind >= kXmasHeadUS && kind <= kXmasKitJP; }
// D427: the hats' one switch (native_x_renderer_christmas_hats, off by default since TekRantGaming's playtest of 10 Dec
// 2026: "the hats ... seem problematic. Disable them for now"). Off: no head or kit draw is read and no hat is drawn.
bool ChristmasHatsOn();
// Present Run (the game's docs/CHRISTMAS-PRESENTS.md): the heads' draws read while the hats are on or the mode has
// asked for them in the last 1.5 s (ChristmasWantHeads: a carried present to put on a soldier's back), and the head
// drawn nearest `at` (level, within `reach` metres): its top and the way its face looks (x, z). Render thread only.
bool ChristmasHeadsWanted();
void ChristmasWantHeads();
bool ChristmasHeadNear(const float at[3], float reach, float top[3], float front[2]);
// A draw of a head or a kit (ChristmasHatKind): where a hat would sit on it, kept for the frame's hats.
void ChristmasHatOnHead(const XmasHeadDraw& draw, uint8_t kind, uint64_t frame);
// The hats into the Christmas models' draw (renderer.cpp, before it): one on each head of the frame (its heads drawn
// before now, else the last frame's), on its helmet or cap when a kit's top is just over it.
void ChristmasHatsAdd(uint64_t frame);
// The depth partitions the heads were drawn in (this frame's or the last) that `frame`'s partitions lack (by their
// viewport's depth range), added to it: Battlefield 1943 draws each distance band with its own projection and depth
// range, and the terrain's draws (the models' camera) may cover only the far ones (on a carrier: xl65, a hat at 9 m
// came out at depth -1.3, in front of the terrain's band).
void ChristmasHatCameras(TerrainFrame* frame, uint64_t now);

}  // namespace native_x_renderer

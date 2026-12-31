// The weapon skins on the player's own first person weapon on our layer (task T-0214, rows 22 and 33 of
// docs/renderer-parity.md), as NativeXRenderer's weapon skin does it (Reborn 0.4.8.12, 11530c90: weapon_skin.h,
// weapon_skin.cpp, DrawPath::SkinView in draw.cpp, the calls in renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia),
// on our Vulkan backend.
//
// Reborn says each frame which skin the held weapon wears (SetWeaponSkin; the API's weapon_skin() keeps it a quarter
// second). In the first person weapon's draws (kClassWeapon) the gun's colour texture is drawn with a skinned copy of
// itself (choose and view), made again 60 times a second between draws (make): a storm of dark clouds over the metal
// with lightning in it, stirred up by the player's shots, by a strike every few seconds and by a new magazine
// (SkinStorm). Its smoke and bolts over the picture are SkinOverlay (overlay.h), the lightning on the gun's own draws
// SkinMesh (mesh.h).
//
// NativeXRenderer draws the copy by one program (kPSHead, kStorm and kPS): some 140 hashes for each of a million
// texels, 60 times a second, whatever the size of the picture. They are the corners of some 11,000 cells, so here a
// table of them is drawn first (SkinCells, shaders/skin_cells.frag), and the copy reads it (shaders/skin_copy.frag).
// The same picture, to the rounding of a half float. NXR_SKIN_WHOLE=1 (set_whole) draws it as NativeXRenderer does.
//
// The programs are compiled by shaders.py into skin_spirv.inc. They read the gun's texture through the draw's own
// view, a 2D array of one layer on our layer, where NativeXRenderer makes a 2D view of the same texture; shaders.py
// makes srcTex a sampler2DArray read at layer 0, which reads the same texels with the same filter. A pass is drawn as
// DiligentCore draws it: one triangle over a viewport flipped in y (D19), the mips made by linear blits
// (DiligentCore's GenerateMips).
//
// Host C++20 with the Vulkan headers. Nothing of the game, ReXGlue, NativeXRenderer or DiligentCore. One thread at a
// time.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../../backend/backend.h"

namespace bf::render::features::extras {

// A texture binding of a weapon draw's pixel shader as SkinView reads it: the binding's fetch constant, and from that
// fetch constant the raw format (dword 1 bits 0 to 5) and the raw 2D size fields (dword 2: the width less one in bits 0
// to 12, the height less one in bits 13 to 25), as the SDK's GetTextureFetch gives them whatever the dimension.
struct SkinBinding {
  uint32_t fetch_constant = 0;
  uint32_t format = 0;
  uint32_t width_minus_1 = 0, height_minus_1 = 0;
};
SkinBinding skin_binding(uint32_t fetch_constant, const uint32_t (&words)[6]);

// DrawPath::SkinView's choice over the bindings of the draw's pixel shader, in binding order: the colour texture is
// the largest k_DXT1 one of 256 texels or more across, the highest numbered fetch constant of equals (-1: none). The
// draw is the hands' when a binding is 512 x 256, or three or more are k_DXT1 512 x 512.
struct SkinChoice {
  int colour = -1;
  bool hands = false;
};
SkinChoice choose_skin_texture(const SkinBinding* bindings, size_t count);

constexpr uint32_t kSkinFormatDxt1 = 18, kSkinFormatDxt45 = 20;  // xenos k_DXT1, k_DXT4_5

// What WeaponSkinView checks of the texture it is given: a 2D texture, or a 2D array of one layer, 256 x 256 or more,
// in BC1 or BC3 (on our layer: a guest texture of k_DXT1 or k_DXT4_5, whose host formats these are).
struct SkinTexture {
  VkImageView view = VK_NULL_HANDLE;  // the draw's view: a 2D array, every level, in SHADER_READ_ONLY_OPTIMAL
  uint32_t width = 0, height = 0;
  uint32_t layers = 1;
  bool two_d = true;   // 1D, 3D and cube textures are not taken
  uint32_t format = 0;  // the guest format of its key
};
bool skin_takes(const SkinTexture& t);

// The most any channel of the copy may be (WeaponSkinMake): 2.5 dry, down to white (1) as the weapon gets wet
// (`wet`: the wetness's count times how much it shows; full at 0.08).
float skin_most(float wet);

// The lightning's brightness in the copies (WeaponSkinMake). NXR_SKIN_BRIGHT, a developer's check, steps it (set_bright).
constexpr float kSkinBright = 0.35f;

// Strikes: the bolts from the clock alone (`now`, the skin's clock in seconds). Each of six has slots of its
// own length; in three of four slots of the first five, and in nine of ten of the sixth (the strike down the magazine),
// a bolt at a moment of its own. `age`: the seconds since its last began (-1: none in this slot or the last); `seed`:
// that bolt's own number. Eight of each, six used. `held` (NXR_SKIN_STRIKE_AGE, a developer's check; below 0: off):
// every bolt held at that age, begun anew for the first 0.02 s of each second.
void skin_strikes(double now, float held, float (&age)[8], float (&seed)[8]);

// The two guns the skin knows by their models (weapon_skin.cpp kGuns): the bone of the gun's body and of its
// magazine, and in the body bone's space (metres) the back of the receiver, the muzzle, the magazine's top and end, and
// the magazine bone's place against the body's when it is in. 0 the Thompson, 1 the Type 100 (SetWeaponSkinMagazine).
struct SkinGunModel {
  int body_bone, mag_bone;
  float back[3], muzzle[3], mag_top[3], mag_end[3];
  float mag_rest[3];
};
extern const SkinGunModel kSkinGuns[2];

// The host rules of the storm (weapon_skin.cpp: g_heat, g_charge_at, GunFrameNow, g_magazine and their
// functions). Two clocks, as there: `clock` is the skin's clock in seconds (Clock(), the one the copies are made by),
// `micros` the steady clock in microseconds (Micros(); the shots' heat and when the gun was last drawn).
class SkinStorm {
 public:
  // WeaponSkinShot: a shot adds 0.06 to the heat as it is now, at most 1.
  void shot(double micros);
  // ShotHeat: the last heat, easing off over 2.5 s from its shot.
  float shot_heat(double micros) const;
  // SetWeaponSkinMagazine (0 under the gun, 1 out to its left); WeaponSkinBodyBone, WeaponSkinMagazineBone.
  void set_magazine(int where) { magazine_ = where; }
  int magazine() const { return magazine_; }  // as set, unclamped (the overlay's mg.x)
  int gun() const { return magazine_ < 0 ? 0 : magazine_ > 1 ? 1 : magazine_; }
  int body_bone() const { return kSkinGuns[gun()].body_bone; }
  int magazine_bone() const { return kSkinGuns[gun()].mag_bone; }
  // WeaponSkinGunFrame: the body bone's and the magazine bone's three rows of four as the vertex shader has them, the
  // weapon's view projection's four rows, its two scales (nothing when either is under 0.01), and the Iron Sight's
  // move of the weapon's view (null: none). Tells a new magazine (out 4 cm or more from its rest, then back within
  // 8 mm: the charge starts at `clock`), keeps the magazine's well in the world and the body's frame in the weapon's
  // view space, drawn at `micros`.
  void gun_frame(const float (&bone)[12], const float (&magazine)[12], const float (&view_projection)[16], float px,
                 float py, const double* view_move, double clock, double micros);
  // ChargeAge: the seconds since a new magazine went in, below 2 s (else -1).
  float charge_age(double clock) const;
  // StormHeat: the shots' heat, 0.7 of a strike's (easing off at twice its age) and a new magazine's charge (at 1.5
  // times its age), at most 1.
  float heat(double clock, double micros, float held = -1.0f) const;
  // GunDrawnLately: the gun's frame told within the last tenth of a second.
  bool drawn_lately(double micros) const;
  // GunPoints: the back of the receiver (w 1), the muzzle, the model's up, the magazine's top and end, in the weapon's
  // view space, when drawn lately and the muzzle is 3 cm or more in front of the eye.
  bool gun_points(double micros, float (&out)[20]) const;
  // WeaponSkinOverConstants: the mesh pass's sk, sk2 and sk3 for a copy of `width` x `height`. `light` is
  // NXR_SKIN_LIGHT (1).
  void over_constants(float (&out)[12], float width, float height, double clock, double micros, float light = 1.0f,
                      float held = -1.0f) const;
  bool magazine_out() const { return mag_out_; }
  const float* well_world() const { return well_world_; }

 private:
  float heat_ = 0.0f;
  int64_t heat_at_ = 0;  // microseconds
  int magazine_ = 0;
  double charge_at_ = -1.0;
  float at_[3] = {}, col_[3][3] = {};
  float well_world_[3] = {};
  int64_t when_ = 0;  // microseconds; 0 never
  bool mag_out_ = false;
  int frame_gun_ = -1;
};

// Where the storm's cells stand in the table of a copy of this size at this clock: a window for each octave of the four
// noises (the two that bend the storm, its deck, the billows over it), and one for the flashes, nine places for each of
// their cells.
struct SkinCells {
  static constexpr uint32_t kWindows = 17, kFlashes = 16, kSize = 256;  // the table is kSize texels each way
  int32_t at[kWindows][4] = {};    // a window's first texel less its first cell
  int32_t rect[kWindows][4] = {};  // its first texel, its end
  uint32_t width = 0, height = 0;  // what they take of the table
};
bool skin_cells(float clock, uint32_t width, uint32_t height, SkinCells& out);  // false: they do not fit

class WeaponSkin {
 public:
  WeaponSkin() = default;
  WeaponSkin(const WeaponSkin&) = delete;
  WeaponSkin& operator=(const WeaponSkin&) = delete;
  ~WeaponSkin() { destroy(); }

  // The device must have dynamic rendering. Pipelines are made at their first use.
  bool create(backend::Device& device, backend::Allocator& allocator, std::string* error);
  // Asks for every pipeline, for the workers to make before (backend/pool.h).
  static void rehearse(backend::Device& device, backend::Allocator& allocator);
  // Frees everything. The GPU must be done with every pass.
  void destroy();

  // WeaponSkinView: in a first person weapon's draw, the binding of the colour texture (choose_skin_texture) asks for
  // its skinned copy. Returns the copy's view (a 2D array, every level, in SHADER_READ_ONLY_OPTIMAL until the next make)
  // or VK_NULL_HANDLE to draw `t` as it is. `skin` is the skin worn now (0: none), `frame` the frame it is drawn in.
  VkImageView view(const SkinTexture& t, bool hands, int skin, uint64_t frame);
  // WeaponSkinMake, once a frame before its draws: lets go of the copies not drawn with for 300 frames, then makes the
  // copies drawn with in the last 2 frames whose time has come (60 a second) or whose skin changed. `now` is the clock
  // in seconds; `heat` how stirred up the storm is (SkinStorm::heat). Records outside any render pass. Returns whether
  // it drew.
  bool make(VkCommandBuffer cmd, uint64_t frame, int skin, double now, float wet, float heat = 0.0f);

  // Once a frame after its submit: what was let go is freed when the GPU is past it.
  void end_frame();
  // The lightning's brightness (kSkinBright). NativeXRenderer's developer's check NXR_SKIN_BRIGHT steps it; the test
  // sets 0 to see the surface alone.
  void set_bright(float bright) { bright_ = bright; }
  // The copy drawn by one program, as NativeXRenderer draws it (above).
  void set_whole(bool whole) { whole_ = whole; }

  struct Stats {
    uint64_t asked = 0, given = 0, full = 0, refused = 0;  // view: copies asked for, views given, the list full,
                                                           // textures it does not take
    uint64_t made = 0, created = 0, released = 0, failed = 0;  // make: passes drawn, copies created, let go, failed
    uint64_t whole = 0;  // of those made, drawn by one program
  };
  const Stats& stats() const { return stats_; }
  size_t copies() const { return copies_.size(); }
  // The image of a copy by the view `view` gave, and its levels (VK_NULL_HANDLE: none): for the test's read back.
  VkImage image_of(VkImageView copy, uint32_t& mips) const;
  // WeaponSkinPlainView: the copy `view` gave as a plain 2D view of every level (the mesh pass's skinTex,
  // mesh.h), with the copy's size. VK_NULL_HANDLE when `copy` is none of the copies now.
  VkImageView plain_view(VkImageView copy, uint32_t& width, uint32_t& height) const;

 private:
  struct Copy {
    VkImageView original = VK_NULL_HANDLE;
    uint32_t width = 0, height = 0, layers = 1;
    backend::Image image;
    VkImageView view = VK_NULL_HANDLE;    // every level, a 2D array, for the draws
    VkImageView level0 = VK_NULL_HANDLE;  // level 0, to draw into
    VkImageView plain = VK_NULL_HANDLE;   // every level, a plain 2D view (WeaponSkinPlainView)
    uint32_t mips = 1;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint64_t used = 0;
    double made = -1.0;
    int skin = 0;
  };
  struct Retired {
    backend::Image image;
    VkImageView views[3] = {};
    VkDescriptorPool pool = VK_NULL_HANDLE;
    uint32_t frames = 0;
    uint64_t point = 0;
  };
  bool make_one(VkCommandBuffer cmd, Copy& c, double now, float bright, float most, float heat);
  bool create_copy(Copy& c);
  bool create_cells();
  void retire_copy(Copy& c);
  enum Pass { kWhole, kCells, kCopy, kPasses };  // kPS; skin_cells.frag; skin_copy.frag
  VkPipeline pipeline(Pass pass);  // made at its first use
  VkDescriptorSet descriptor_set();
  void draw(VkCommandBuffer cmd, VkPipeline pipeline, VkDescriptorSet set, VkImageView target, uint32_t width,
            uint32_t height);
  struct Constants;
  void update_constants(VkCommandBuffer cmd, const Constants& k);
  void generate_mips(VkCommandBuffer cmd, VkImage image, uint32_t width, uint32_t height, uint32_t mips);

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  VkSampler linear_ = VK_NULL_HANDLE;
  VkShaderModule vs_ = VK_NULL_HANDLE, ps_[kPasses] = {};
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkPipeline pipelines_[kPasses] = {};
  bool pipeline_failed_[kPasses] = {};
  backend::Buffer constants_;
  backend::Image cells_;  // the table, made with the first copy drawn from it; each copy has it drawn anew
  VkImageView cells_view_ = VK_NULL_HANDLE;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  std::vector<Copy> copies_;
  std::vector<Retired> retired_;
  uint64_t made_frame_ = ~0ull;
  float bright_ = kSkinBright;
  bool whole_ = false;
  Stats stats_;
};

}  // namespace bf::render::features::extras

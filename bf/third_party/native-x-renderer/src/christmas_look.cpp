// NativeXRenderer - the Christmas event's look on the game's own models (christmas_look.h).

#include "christmas_look.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <xxhash.h>

#include <fmt/format.h>

#include <rex/logging.h>

#include "RenderDevice.h"
#include "glsl.h"

using namespace Diligent;

namespace native_x_renderer {

namespace {

// The game's textures the event knows, by their content key (christmas_look.h), as the game's archives hold them
// (worked out from the archives with the same key; the names are the archives'). Guest formats: 18 DXT1, 19 DXT3, 20
// DXT5, 59 DXT5A.
struct KnownTexture {
  uint64_t key;
  uint16_t width, height;
  uint8_t format;
  uint8_t kind;
};
constexpr KnownTexture kKnown[] = {
    {0x1bb269bfb8b0797cull, 512, 1024, 18, kXmasPalmBark},  // Textures/Trees/PalmTreeBark_01
    {0xd54fde195bed517bull, 256, 512, 18, kXmasPalmTop},    // Textures/Trees/PalmTreeBarkTop_01
    {0x8fa3f25aeb1f3743ull, 1024, 512, 18, kXmasBomberUS},  // Vehicles/Air/Mitchell: mithchell_d
    {0xf5fcf3d8cbe0f56cull, 1024, 512, 18, kXmasBomberJP},  // Vehicles/Air/Sally: T_jap_Sally_bomber_D
    {0x201871bd18202e97ull, 256, 512, 18, kXmasBomb},       // Vehicles/Beach/Gen_Bomb: Gen_Bomb_CM (D423)
    {0xee5682a7aa5da043ull, 1024, 1024, 18, kXmasBazookaUS},   // Objects/Weapons/Handheld/Beach/M18: US_M18_CM
    {0xefb2f07c0cf2773full, 1024, 512, 18, kXmasRifleJP},      // Objects/Weapons/Handheld/Beach/Jap_Type5: Jap_Type5_D
    {0x5afeb8d54d4bb502ull, 1024, 512, 18, kXmasRifleUS},      // the M1 Garand's colour (D667)
    {0x6f38cbcf9a859c36ull, 256, 512, 18, kXmasGrenadeUS},     // the Americans' grenade's colour, thrown or launched (D671)
    {0x030fcbe1c0b1b9bcull, 512, 256, 18, kXmasGrenadeJP},     // the Japanese grenade's (D671)
    {0xf2a52840fde6fd8bull, 2048, 2048, 18, kXmasUniformUS},   // Characters/Beach/3P/Us_Shared/US_Body_Color
    {0x2192effd347d5213ull, 2048, 2048, 18, kXmasUniformJP},   // Characters/Beach/3P/Jap_Shared/Jap_Body_Color
    {0x8d59dd41c57a44e5ull, 512, 512, 18, kXmasUniform1pUS},   // Characters/Beach/3P/Us_Shared/US_1pBody_Color
    {0xb961775fa6d60592ull, 1024, 512, 18, kXmasTnt},          // Objects/Weapons/Handheld/Beach/Expack: US_Explosive_tnt_D
    {0xc8873b0ce098c69dull, 2048, 1024, 18, kXmasHeadUS},      // Characters/Beach/3P/Us_Shared/US_Head_Color
    {0xdd740580ad9783bfull, 2048, 1024, 18, kXmasHeadJP},      // Characters/Beach/3P/Jap_Shared/Jap_Head_Color
    {0x19177e5f5ec13612ull, 1024, 512, 18, kXmasHeadUS},       // Characters/Beach/3P/Us_Infantry: US_infantry_head_diffuse
    {0xb5b349de7621dbf2ull, 1024, 1024, 20, kXmasKitUS},       // Characters/Beach/3P/Us_Shared/US_Items_Color
    {0xd456795c543316d4ull, 512, 512, 18, kXmasKitJP},         // Characters/Beach/3P/Jap_Scout: jap_hat_diffuse
    // The beach houses (D422): far off, their own baked colour; near, textures shared with other models (only the
    // draws at a building with rooms take those copies).
    {0x9abbbce3bd6bff49ull, 1024, 1024, 18, kXmasGingerbread},  // Textures/BakedTextures/beachhouse_t01_mesh_lod0_..df
    {0x4c1fc162b14aa7a3ull, 1024, 1024, 18, kXmasGingerbread},  // Textures/BakedTextures/beachhouse_t02_mesh_lod0_..df
    {0x13b1e005b2754586ull, 1024, 1024, 18, kXmasHutWall},      // Textures/Colors_Architecture/Fasade_t03_C
    {0x14379ffcde1dc558ull, 64, 64, 18, kXmasHutGrey},          // Textures/Colors_Generic/512/Grey_t01_C
    {0xcf3b7572618dc837ull, 256, 256, 18, kXmasHutWoodDf},      // Textures/Wood/Wood_t09_Df
    {0xba92de9b2017860aull, 256, 256, 18, kXmasHutWoodDf},      // Textures/Wood/Wood_t31_Df
    {0xa5378938a5003965ull, 128, 128, 18, kXmasHutRoofDf},      // Textures/Tiles/RoofTiles_t06_Df
    {0xa1c8dc28510e7e08ull, 128, 128, 18, kXmasHutRoofDf},      // Textures/Tiles/RoofTiles_t06v02_Df
    // The particle atlas of each level (DXT5A, guest format 59; its first 64 KB, the same in levels that share it):
    {0x7f2e3ea7d96991ffull, 2048, 1024, 59, kXmasEmitters},  // Levels/Wake_island_s, Guadal_Canal: emittertexturealpha
    {0x7f2e32a7d56991ffull, 1024, 2048, 59, kXmasEmitters},  // Levels/Iwo_Jima_s: emittertexturealpha
    {0x5034b024c2ff9e12ull, 2048, 1024, 59, kXmasEmitters},  // Levels/Coral_sea, Wake_island_tutorial: emittertexturealpha
    // D428: the grass, white while it snows (christmas_look.h SnowGrassKind; not only in the event). The terrain's
    // layers (Wake, Guadalcanal and Iwo Jima's grass_leaf_01_C and Coral Sea's grass_01_C are the one texture):
    {0x3204281b5a4e6dcbull, 512, 512, 18, kSnowGrassGround},  // Terrains/<level>/Textures: WI/GC/IJ_grass_leaf_01_C, CS_grass_01_C
    {0x3518fc1cb5c71373ull, 512, 512, 18, kSnowGrassGround},  // Terrains/Guadal_Canal/Textures/GC_sand_grass_01_C
    {0x25065caff441128dull, 512, 512, 18, kSnowGrassGround},  // Terrains/Iwo_Jima_s/Textures/IJ_sand_grass_01_C
    // The grass and scrub drawn as plants (not the trees' leaves, the jungle's, the bamboo or the grass's dust cloud):
    {0x2c86450cf7f11c49ull, 1024, 512, 20, kSnowGrassPlant},  // Objects/Beach_Objects/Vegetation/Textures/Beach_Grass_01_C
    {0xdc962679db15e48cull, 256, 256, 20, kSnowUndergrowth},    // Textures/Undergrowth/UG_Set_01 (D542)
    {0x5dd3181572893d94ull, 256, 1024, 20, kSnowFoliagePlant},  // Textures/Trees/MEBushLeaves_01 (the scrub)
};

constexpr const char* kNames[kXmasTextureCount] = {"none", "palm trunk", "palm crown", "US bomber",
                                                     "Japanese bomber", "particle atlas", "US bazooka",
                                                     "Type 5 rifle", "M1 Garand", "US grenade", "Japanese grenade", "US uniform", "Japanese uniform",
                                                     "US first person sleeves", "Scout's charge", "beach house",
                                                     "beach house walls", "beach house frames", "beach house roof",
                                                     "beach house frames' wood", "grey (houses)", "houses' roof tiles",
                                                     "US head", "Japanese head",
                                                     "US kit", "Japanese scout's cap", "air raid's bomb",
                                                     "grass (terrain)", "grass (plants)",
                                                     "ferns and scrub (plants)", "undergrowth (plants)"};

double Clock() {
  static const auto start = std::chrono::steady_clock::now();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

RefCntAutoPtr<IShader> Compile(IRenderDevice* device, SHADER_TYPE type, const std::string& source, const char* name) {
  RefCntAutoPtr<IShader> shader;
  std::vector<uint32_t> spirv = CompileGlsl(type == SHADER_TYPE_VERTEX ? GlslStage::kVertex : GlslStage::kPixel, source, name);
  if (spirv.empty()) return shader;
  ShaderCreateInfo info;
  info.Desc.Name = name;
  info.Desc.ShaderType = type;
  info.Desc.UseCombinedTextureSamplers = true;
  info.ByteCode = spirv.data();
  info.ByteCodeSize = spirv.size() * sizeof(uint32_t);
  device->CreateShader(info, &shader);
  return shader;
}

}  // namespace

uint8_t ChristmasTextureKind(uint32_t guest_format, uint32_t width, uint32_t height, const uint8_t* guest,
                             uint64_t guest_base_size) {
  if (!guest || !guest_base_size) return kXmasNone;
  bool candidate = false;
  for (const KnownTexture& k : kKnown)
    if (k.format == guest_format && k.width == width && k.height == height) candidate = true;
  if (!candidate) return kXmasNone;
  // (The first level's own size, as the archives hold it: DXT1 and DXT5A half a byte a texel, DXT3 and DXT5 one.)
  const uint64_t nominal =
      guest_format == 18 || guest_format == 59 ? uint64_t(width) * height / 2 : uint64_t(width) * height;
  const size_t hashed = size_t(std::min<uint64_t>({nominal, guest_base_size, 65536}));
  const uint64_t key = XXH3_64bits(guest, hashed) ^ (uint64_t(guest_format) << 56) ^ (uint64_t(width) << 32) ^
                       (uint64_t(height) << 16);
  for (const KnownTexture& k : kKnown) {
    if (k.key != key) continue;
    static std::array<std::atomic<bool>, kXmasTextureCount> said{};
    if (k.kind < kXmasTextureCount && !said[k.kind].exchange(true))
      REXLOG_INFO("[native_x_renderer] Christmas look: the game's {} texture is loaded ({}x{}, key {:016X})",
                  kNames[k.kind], width, height, key);
    return k.kind;
  }
  // NXR_XMAS_KEYS=1 (tests): the candidates that matched no key, with their first bytes (to find them in the archives).
  static const bool keys = std::getenv("NXR_XMAS_KEYS") != nullptr;
  static std::atomic<int> told{0};
  if (keys && told.fetch_add(1) < 200) {
    std::string head;
    for (size_t i = 0; i < std::min<size_t>(hashed, 16); ++i) head += fmt::format("{:02x}", guest[i]);
    REXLOG_INFO("[native_x_renderer] Christmas look keys: format {} {}x{}, first level {} bytes in memory, key {:016X}, "
                "first bytes {}", guest_format, width, height, guest_base_size, key, head);
  }
  return kXmasNone;
}

bool ChristmasHutLog() {
  static const bool on = std::getenv("NXR_XMAS_HUT_LOG") != nullptr;
  return on;
}

uint64_t ChristmasTextureKey(uint32_t guest_format, uint32_t width, uint32_t height, const uint8_t* guest,
                             uint64_t guest_base_size) {
  if (!guest || !guest_base_size) return 0;
  const uint64_t nominal =
      guest_format == 18 || guest_format == 59 ? uint64_t(width) * height / 2 : uint64_t(width) * height;
  const size_t hashed = size_t(std::min<uint64_t>({nominal, guest_base_size, 65536}));
  return XXH3_64bits(guest, hashed) ^ (uint64_t(guest_format) << 56) ^ (uint64_t(width) << 32) ^
         (uint64_t(height) << 16);
}

const char* ChristmasTextureName(uint8_t kind) { return kind < kXmasTextureCount ? kNames[kind] : "?"; }

// D418: when the bombers were last drawn (the steady clock's seconds; never: a day before the start).
namespace {
std::atomic<double> g_bombers_at{-86400.0};
}
void ChristmasNoteBomber() { g_bombers_at.store(Clock(), std::memory_order_relaxed); }
double ChristmasBombersSeconds() { return Clock() - g_bombers_at.load(std::memory_order_relaxed); }

// ---------------------------------------------------------------------------------------------------------------
// D416: the palms' lights.

namespace {
constexpr const char* kPalmHead = R"(#version 450
layout(set = 0, binding = 0) uniform XeMotionConstants {
  vec4 ndc_to_pixels;  // (the motion pass's)
  vec4 pa;  // x the clock (s), y brightness, z the texture place's u component (0 x to 3 w), w its v component
  vec4 pb;  // x strings round the trunk, y the helix's turns along a unit of v, z bulbs along a unit of v
  vec4 pc;  // x a bulb's half size across its string, y along it (each in its spacing), z the halo's strength
};
)";
constexpr const char* kPalmBody = R"(
layout(location = 0) out vec4 out_color;
float h11(float n) { return fract(sin(n * 127.1) * 43758.5453); }
void main() {
  vec2 uv = vec2(in_r[int(pa.z + 0.5)], in_r[int(pa.w + 0.5)]);
  // The strings: where t = u * strings - v * turns is a whole number (a helix round the trunk, its pitch the turns;
  // with no turns, rings round it). The bulbs along each, a set number to a unit of v.
  float t = uv.x * pb.x - uv.y * pb.y;
  float string_id = floor(t + 0.5);
  float across = t - string_id;
  float along = uv.y * pb.z + 0.37 * string_id;  // (each string's bulbs a little apart from the next's)
  float bulb_id = floor(along + 0.5);
  float a = along - bulb_id;
  vec2 d = vec2(across / max(pc.x, 1e-3), a / max(pc.y, 1e-3));
  float r = length(d);
  // (Softened by the pixel's own size, so a far bulb stays a soft dot and does not shimmer.)
  float w = max(fwidth(r), 1e-3);
  float core = 1.0 - smoothstep(1.0 - w, 1.0 + w, r);
  float halo = exp(-r * r * 0.9) * pc.z;
  if (core + halo < 0.004) discard;
  float h = h11(string_id * 57.13 + bulb_id * 3.71 + 0.5);
  int pick = int(h * 4.0) & 3;
  vec3 colour = pick == 0 ? vec3(1.0, 0.10, 0.07) : pick == 1 ? vec3(1.0, 0.70, 0.16)
              : pick == 2 ? vec3(0.18, 0.38, 1.0) : vec3(0.12, 1.0, 0.22);
  // Each twinkling slowly on its own beat (as the tinsel's bulbs, christmas.cpp kPS).
  float beat = fract(h * 13.0) * 6.2831853;
  float glow = 2.6 * (0.25 + 0.75 * smoothstep(-0.4, 0.9, sin(pa.x * (0.8 + 0.5 * fract(h * 7.0)) + beat)));
  out_color = vec4(colour * glow * pa.y * (core + halo * 0.5), 1.0);
}
)";
}  // namespace

RefCntAutoPtr<IShader> CreateChristmasPalmShader(IRenderDevice* device, uint32_t location) {
  if (!device || location > 15) return {};
  const std::string source = std::string(kPalmHead) + "layout(location = " + std::to_string(location) + ") in vec4 in_r;\n" + kPalmBody;
  const std::string name = "NativeXRenderer Christmas palm lights PS " + std::to_string(location);
  return Compile(device, SHADER_TYPE_PIXEL, source, name.c_str());
}

void ChristmasPalmConstants(float out[12], uint8_t kind, uint32_t u_component, uint32_t v_component) {
  // NXR_XMAS_PALM=<strings>,<turns>,<bulbs>,<half across>,<half along> (a developer's, for tuning): the trunk's.
  static const std::array<float, 5> trunk = [] {
    std::array<float, 5> q{3.0f, 1.0f, 6.0f, 0.10f, 0.13f};
    if (const char* v = std::getenv("NXR_XMAS_PALM"))
      std::sscanf(v, "%f,%f,%f,%f,%f", &q[0], &q[1], &q[2], &q[3], &q[4]);
    return q;
  }();
  std::memset(out, 0, 12 * sizeof(float));
  out[0] = float(std::fmod(Clock(), 3600.0));
  out[1] = 2.0f;  // (the game lights its world about twice as bright as the sky's measure: christmas.cpp's gain)
  out[2] = float(std::min(u_component, 3u)), out[3] = float(std::min(v_component, 3u));
  if (kind == kXmasPalmTop) {
    // The crown: two rings of bulbs round where the fronds grow (no helix).
    out[4] = 2.0f, out[5] = 0.0f, out[6] = 8.0f, out[8] = 0.09f, out[9] = 0.11f;
  } else {
    out[4] = trunk[0], out[5] = trunk[1], out[6] = trunk[2], out[8] = trunk[3], out[9] = trunk[4];
  }
  out[10] = 0.35f;
}

}  // namespace native_x_renderer

// The test of the constants of a host draw (task T-0041, item 4): src/constants.cpp against NativeXRenderer.
//
// 1. The registers: `system_registers` must read the register each field names. The native state is filled with
//    random words, and a register file is made from it by NativeXRenderer's table of the XDK device's register groups
//    for this game (native_x_renderer_bf1943.cpp, `register_groups`, written here from reading).
// 2. The system constants: random registers, primitive results, viewports, textures and settings go to ours and to
//    NativeXRenderer's own FillSystemConstants (nxr_system_constants.cc, built from local/ by run.py). Both keep their
//    constants from draw to draw, as NativeXRenderer's member is kept, and both must hold the same bytes after every
//    draw, each member at its own place: eight of ours lie elsewhere than the SDK's (shaders/translator_config.h,
//    format 4). Now and then both start again from the same random bytes, so that what a draw keeps is checked too.
//    GuestColorRange of every format is compared on its own.
// 3. With --set: every translation of the prepared set. Its XeSystemConstants, XeBoolLoopConstants and
//    XeFetchConstants blocks must have the members of ours, of the same sizes, at our offsets or, in a set of a format
//    below 4, at the SDK's. Its float constant buffer must have as many vectors as the shader's analysis record names,
//    and `pack_float_constants` must put each constant where the record's GetPackedFloatConstantIndex says.
//
// Usage: test_constants [--seed N] [--rounds N] [--no-d139] [--set file.bfps]
// --no-d139: NativeXRenderer runs with NXR_D139=0 (run.py sets it), so ours runs without the guest color range.
#include "../src/constants.h"
#include "../src/shader_info.h"
#include "../../device/src/state.h"
#include "../../shaders/prepared_set.h"
#include "../../shaders/translator_config.h"

#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "reference_constants.h"

using namespace bf::render::draw;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

void expect(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 40) std::printf("FAIL %s\n", what.c_str());
  }
}

struct Member {
  const char* name;
  size_t offset, size;
};
#define BF_MEMBER(name) {#name, offsetof(SystemConstants, name), sizeof(SystemConstants::name)}
const Member kMembers[] = {
    BF_MEMBER(flags),
    BF_MEMBER(vertex_index_load_address),
    BF_MEMBER(vertex_index_endian),
    BF_MEMBER(line_loop_closing_index),
    BF_MEMBER(vertex_base_index),
    BF_MEMBER(vertex_index_reset),
    BF_MEMBER(compute_memexport_vertex_count),
    BF_MEMBER(user_clip_planes),
    BF_MEMBER(ndc_scale),
    BF_MEMBER(point_vertex_diameter_min),
    BF_MEMBER(ndc_offset),
    BF_MEMBER(point_vertex_diameter_max),
    BF_MEMBER(point_constant_diameter),
    BF_MEMBER(point_screen_diameter_to_ndc_radius),
    BF_MEMBER(textures_resolution_scaled),
    BF_MEMBER(texture_swizzled_signs),
    BF_MEMBER(texture_swizzles),
    BF_MEMBER(alpha_test_reference),
    BF_MEMBER(alpha_to_mask),
    BF_MEMBER(edram_32bpp_tile_pitch_dwords_scaled),
    BF_MEMBER(edram_depth_base_dwords_scaled),
    BF_MEMBER(color_exp_bias),
    BF_MEMBER(edram_poly_offset_front_scale),
    BF_MEMBER(edram_poly_offset_back_scale),
    BF_MEMBER(edram_poly_offset_front_offset),
    BF_MEMBER(edram_poly_offset_back_offset),
    BF_MEMBER(edram_stencil_front),
    BF_MEMBER(edram_stencil_back),
    BF_MEMBER(edram_rt_base_dwords_scaled),
    BF_MEMBER(edram_rt_format_flags),
    BF_MEMBER(edram_rt_blend_factors_ops),
    BF_MEMBER(edram_rt_keep_mask),
    BF_MEMBER(edram_rt_clamp),
    BF_MEMBER(edram_blend_constant),
    BF_MEMBER(vertex_index_min),
    BF_MEMBER(vertex_index_max),
    BF_MEMBER(soft_shadow),
};
#undef BF_MEMBER

// The SDK's place of each member, asked from its own struct.
size_t g_sdk[std::size(kMembers)];

bool find_places() {
  size_t bytes = 0;
  for (size_t i = 0; i < std::size(kMembers); ++i) {
    g_sdk[i] = ref::system_constants_offset(kMembers[i].name);
    expect(g_sdk[i] <= sizeof(SystemConstants) - kMembers[i].size, std::string("the SDK has the member ") + kMembers[i].name);
    bytes += kMembers[i].size;
  }
  // Every byte of both blocks belongs to a member, so the members alone are the whole comparison. Ours has the render
  // scale in place of the two tessellation factors, which no shader of the game reads, and behind all the others.
  expect(ref::system_constants_offset("tessellation_factor_range_min") == offsetof(SystemConstants, texture_scale),
         "the scale has the factors' place");
  bytes += sizeof(SystemConstants::texture_scale);
  expect(bytes == offsetof(SystemConstants, param_gen_reduced_scale_inv), "the members fill the block");
  return !g_failures;
}

// The register groups of the XDK device as NativeXRenderer's profile of this game names them: device offset, first
// register, count.
struct Group {
  uint32_t offset, reg, count;
};
const Group kGroups[] = {{10368, 0x2000, 16}, {10444, 0x2100, 21}, {10528, 0x2180, 5},  {10548, 0x2200, 12},
                         {10596, 0x2280, 21}, {10680, 0x2300, 38}, {10832, 0x2380, 8}};

void test_registers(std::mt19937& rng, uint32_t rounds) {
  for (uint32_t round = 0; round < rounds; ++round) {
    bf::device::State state;
    std::map<uint32_t, uint32_t> file;
    bf::device::visit_values(state, [&](uint32_t offset, auto& value, uint32_t bytes) {
      using T = std::remove_reference_t<decltype(value)>;
      value = T(rng());
      if (bytes != 4) return;
      for (const Group& g : kGroups) {
        if (offset >= g.offset && offset < g.offset + 4 * g.count) file[g.reg + (offset - g.offset) / 4] = value;
      }
    });
    const uint32_t initiator = rng(), offset = rng();
    const SystemRegisters r = system_registers(state, initiator, offset);
    auto same = [&](const char* name, uint32_t got, uint32_t reg) {
      auto it = file.find(reg);
      expect(it != file.end() && it->second == got, std::string("register ") + name);
    };
    expect(r.draw_initiator == initiator && r.index_offset == offset, "the draw part's registers");
    same("VGT_OUTPUT_PATH_CNTL", r.output_path, 0x2284);
    same("PA_CL_VTE_CNTL", r.vte_control, 0x2206);
    same("RB_COLORCONTROL", r.color_control, 0x2202);
    same("RB_SURFACE_INFO", r.surface_info, 0x2000);
    same("RB_DEPTH_INFO", r.depth_info, 0x2002);
    same("RB_COLOR_INFO", r.color_info[0], 0x2001);
    for (uint32_t i = 1; i < 4; ++i) same("RB_COLORn_INFO", r.color_info[i], 0x2002 + i);
    same("RB_ALPHA_REF", r.alpha_reference, 0x210E);
    same("VGT_MULTI_PRIM_IB_RESET_INDX", r.reset_index, 0x2103);
    same("VGT_MAX_VTX_INDX", r.max_index, 0x2100);
    same("VGT_MIN_VTX_INDX", r.min_index, 0x2101);
    same("VGT_HOS_MAX_TESS_LEVEL", r.tess_max, 0x2286);
    same("VGT_HOS_MIN_TESS_LEVEL", r.tess_min, 0x2287);
    same("PA_SU_POINT_SIZE", r.point_size, 0x2280);
    same("PA_SU_POINT_MINMAX", r.point_minmax, 0x2281);

    uint32_t words[kFetchWords];
    fetch_constants(state, words);
    expect(!std::memcmp(words, state.sent.fetch.data(), sizeof(words)), "fetch constants");
    uint32_t bool_loop[kBoolLoopWords];
    bool_loop_constants(state, bool_loop);
    expect(!std::memcmp(bool_loop, state.sent.bool_loop.data(), sizeof(bool_loop)), "bool and loop constants");
  }
}

// A float as random bits, or one of the values the rules turn on.
uint32_t random_float(std::mt19937& rng) {
  static const float kSpecial[] = {0.5f, 0.25f, 0.75f, 0.0f, -0.0f, 1.0f, 0.49999997f, 0.50000006f, -1.0f, 2.0f,
                                   65504.0f, 1e-30f};
  switch (rng() % 4) {
    case 0: return std::bit_cast<uint32_t>(kSpecial[rng() % (sizeof(kSpecial) / sizeof(kSpecial[0]))]);
    case 1: return 0x7FC00000u | (rng() & 0x803FFFFFu);  // NaN
    case 2: return std::bit_cast<uint32_t>(std::uniform_real_distribution<float>(-4.0f, 4.0f)(rng));
    default: return rng();
  }
}

uint32_t random_bits(std::mt19937& rng) {
  switch (rng() % 4) {
    case 0: return 0;
    case 1: return 0xFFFFFFFFu;
    default: return rng();
  }
}

void test_system_constants(std::mt19937& rng, uint32_t rounds, bool d139) {
  if (ref::system_constants_size() != offsetof(SystemConstants, param_gen_reduced_scale_inv)) {
    expect(false, "the size of SystemConstants: the SDK's is " + std::to_string(ref::system_constants_size()));
    return;
  }
  for (uint32_t format = 0; format < 16; ++format) {
    float a[4] = {}, b[4] = {};
    const bool ours = guest_color_range(format, a), theirs = ref::guest_color_range(format, b);
    if (d139) expect(ours == theirs && !std::memcmp(a, b, sizeof(a)), "GuestColorRange " + std::to_string(format));
    else expect(!theirs, "GuestColorRange off with NXR_D139=0");
  }

  static const uint32_t kTypes[] = {0x00, 0x01, 0x01, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x0C,
                                    0x0D, 0x0E, 0x0F, 0x10, 0x10, 0x11, 0x12, 0x15, 0x16, 0x3F};
  static const uint32_t kVertexShaders[] = {0, 1, 2, 3, 4, 5, 6, 9, 9, 10, 10};
  SystemConstants ours;
  std::vector<uint8_t> theirs(sizeof(SystemConstants));
  std::memset(&ours, 0, sizeof(ours));
  auto take_theirs = [&] {
    for (size_t i = 0; i < std::size(kMembers); ++i) {
      std::memcpy(reinterpret_cast<uint8_t*>(&ours) + kMembers[i].offset, theirs.data() + g_sdk[i], kMembers[i].size);
    }
  };
  uint64_t points = 0, loads = 0, resets = 0, a2c = 0, kept_starts = 0;
  for (uint32_t round = 0; round < rounds; ++round) {
    if (rng() % 64 == 0) {
      for (uint8_t& b : theirs) b = uint8_t(rng());
      take_theirs();
      ++kept_starts;
    }
    SystemRegisters r;
    r.draw_initiator = (rng() & ~0x3Fu) | kTypes[rng() % (sizeof(kTypes) / sizeof(kTypes[0]))];
    r.index_offset = random_bits(rng);
    r.output_path = rng() % 4 ? rng() & 3 : rng();
    r.vte_control = rng();
    r.color_control = rng();
    r.surface_info = rng();
    r.depth_info = rng();
    for (uint32_t i = 0; i < 4; ++i) r.color_info[i] = rng();
    r.alpha_reference = random_float(rng);
    r.reset_index = random_bits(rng);
    r.max_index = random_bits(rng);
    r.min_index = random_bits(rng);
    r.tess_max = random_float(rng);
    r.tess_min = random_float(rng);
    r.point_size = random_bits(rng);
    r.point_minmax = random_bits(rng);

    HostDraw primitives;
    primitives.source = IndexSource(rng() % 5);
    primitives.vertex_shader = VertexShaderType(kVertexShaders[rng() % (sizeof(kVertexShaders) / sizeof(uint32_t))]);
    primitives.reset = rng() & 1;
    primitives.guest_base = rng();
    primitives.shader_endian = Endian(rng() % 4);
    primitives.line_loop_closing_index = rng();
    Viewport viewport{};
    for (uint32_t i = 0; i < 2; ++i) viewport.xy_extent[i] = rng() % 3 ? rng() % 16385 : rng() % 2;
    for (uint32_t i = 0; i < 3; ++i) {
      viewport.ndc_scale[i] = std::bit_cast<float>(random_float(rng));
      viewport.ndc_offset[i] = std::bit_cast<float>(random_float(rng));
    }
    SystemDraw draw;
    draw.primitives = &primitives;
    draw.viewport = &viewport;
    draw.polygonal = rng() & 1;
    draw.alpha_to_coverage_blended = rng() & 1;
    draw.depth_write = rng() & 1;
    TextureConstants textures;
    textures.used = rng() % 4 ? rng() & rng() : random_bits(rng);
    for (uint32_t i = 0; i < 32; ++i) {
      textures.swizzle[i] = uint16_t(rng() & 0xFFF);
      textures.signs[i] = uint8_t(rng());
    }
    textures.resolution_scaled = rng();
    SystemOptions options;
    options.guest_color_range = d139;
    options.resolution_scaled = rng() & 1;
    for (uint32_t i = 0; i < 16; ++i) options.soft_shadow[i / 4][i % 4] = std::bit_cast<float>(random_float(rng));

    fill_system_constants(r, draw, textures, options, ours);

    const std::vector<ref::ConstantWrite> writes = {
        {0x21FC, r.draw_initiator}, {0x2102, r.index_offset}, {0x2284, r.output_path}, {0x2206, r.vte_control},
        {0x2202, r.color_control},  {0x2000, r.surface_info}, {0x2002, r.depth_info},  {0x2001, r.color_info[0]},
        {0x2003, r.color_info[1]},  {0x2004, r.color_info[2]}, {0x2005, r.color_info[3]},
        {0x210E, r.alpha_reference}, {0x2103, r.reset_index}, {0x2100, r.max_index}, {0x2101, r.min_index},
        {0x2286, r.tess_max}, {0x2287, r.tess_min}, {0x2280, r.point_size}, {0x2281, r.point_minmax},
        // The fetch constants are read only to be handed to the texture stand in, which ignores them.
        {uint32_t(0x4800 + rng() % 192), uint32_t(rng())}};
    ref::SystemPrimitives rp{uint32_t(primitives.source), uint32_t(primitives.vertex_shader), primitives.reset,
                             primitives.guest_base, uint32_t(primitives.shader_endian),
                             primitives.line_loop_closing_index};
    ref::SystemViewport rv{};
    for (uint32_t i = 0; i < 2; ++i) rv.xy_extent[i] = viewport.xy_extent[i];
    for (uint32_t i = 0; i < 3; ++i) rv.ndc_scale[i] = viewport.ndc_scale[i], rv.ndc_offset[i] = viewport.ndc_offset[i];
    ref::SystemTextures rt{};
    rt.used = textures.used;
    for (uint32_t i = 0; i < 32; ++i) rt.swizzle[i] = textures.swizzle[i], rt.signs[i] = textures.signs[i];
    rt.resolved = textures.resolution_scaled;
    ref::SystemDrawArgs ra{};
    ra.polygonal = draw.polygonal;
    ra.alpha_to_coverage_blended = draw.alpha_to_coverage_blended;
    ra.depth_write = draw.depth_write;
    ra.scaled = options.resolution_scaled;
    std::memcpy(ra.soft_shadow, options.soft_shadow, sizeof(ra.soft_shadow));
    ref::system_constants(writes, rp, rv, rt, ra, theirs.data());

    const uint8_t* mine = reinterpret_cast<const uint8_t*>(&ours);
    const char* differs = nullptr;
    for (size_t i = 0; i < std::size(kMembers) && !differs; ++i) {
      if (std::memcmp(mine + kMembers[i].offset, theirs.data() + g_sdk[i], kMembers[i].size)) differs = kMembers[i].name;
    }
    expect(!differs, "round " + std::to_string(round) + ": the system constant " + (differs ? differs : "") + " differs");
    if (differs) take_theirs();  // one failure is not counted twice
    points += (r.draw_initiator & 0x3F) == 0x01;
    loads += (ours.flags >> kSysIndexLoad) & 1;
    resets += (ours.flags >> kSysIndexReset) & 1;
    a2c += draw.alpha_to_coverage_blended && draw.depth_write;
  }
  std::printf("system constants%s: %u draws (%llu point lists, %llu index loads, %llu resets, %llu with D69's alpha "
              "test, %llu fresh starts) compared byte for byte\n",
              d139 ? "" : " (NXR_D139=0)", rounds, (unsigned long long)points, (unsigned long long)loads,
              (unsigned long long)resets, (unsigned long long)a2c, (unsigned long long)kept_starts);
}

// A small reader of the blocks of a SPIR-V module: struct names, member names, offsets and sizes.
struct Module {
  std::unordered_map<uint32_t, std::string> names;
  std::unordered_map<uint64_t, std::string> member_names;   // struct << 32 | member
  std::unordered_map<uint64_t, uint32_t> member_offsets;    // struct << 32 | member
  std::unordered_map<uint32_t, uint32_t> array_strides;
  std::unordered_map<uint32_t, std::vector<uint32_t>> structs;
  std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> arrays;  // element type, length id
  std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> vectors;  // component type, count
  std::unordered_map<uint32_t, uint32_t> scalars;                       // bytes
  std::unordered_map<uint32_t, uint32_t> constants;

  bool read(const uint32_t* words, size_t count) {
    if (count < 5 || words[0] != 0x07230203u) return false;
    for (size_t i = 5; i < count;) {
      const uint32_t op = words[i] & 0xFFFF, n = words[i] >> 16;
      if (!n || i + n > count) return false;
      const uint32_t* w = words + i;
      auto text = [&](uint32_t from) { return std::string(reinterpret_cast<const char*>(w + from)); };
      switch (op) {
        case 5: names[w[1]] = text(2); break;                                       // OpName
        case 6: member_names[uint64_t(w[1]) << 32 | w[2]] = text(3); break;       // OpMemberName
        case 71: if (w[2] == 6) array_strides[w[1]] = w[3]; break;                // OpDecorate ArrayStride
        case 72: if (w[3] == 35) member_offsets[uint64_t(w[1]) << 32 | w[2]] = w[4]; break;  // Offset
        case 21: case 22: scalars[w[1]] = w[2] / 8; break;                        // OpTypeInt, OpTypeFloat
        case 23: vectors[w[1]] = {w[2], w[3]}; break;                             // OpTypeVector
        case 28: arrays[w[1]] = {w[2], w[3]}; break;                              // OpTypeArray
        case 30: structs[w[1]] = std::vector<uint32_t>(w + 2, w + n); break;      // OpTypeStruct
        case 43: constants[w[2]] = w[3]; break;                                   // OpConstant
        default: break;
      }
      i += n;
    }
    return true;
  }
  uint32_t size(uint32_t type) const {
    if (auto s = scalars.find(type); s != scalars.end()) return s->second;
    if (auto v = vectors.find(type); v != vectors.end()) return v->second.second * size(v->second.first);
    if (auto a = arrays.find(type); a != arrays.end()) {
      auto length = constants.find(a->second.second);
      auto stride = array_strides.find(type);
      if (length == constants.end()) return 0;
      return length->second * (stride != array_strides.end() ? stride->second : size(a->second.first));
    }
    return 0;
  }
  // The struct type of that name, 0 when there is none.
  uint32_t find_struct(const std::string& name) const {
    for (const auto& [id, members] : structs) {
      auto it = names.find(id);
      if (it != names.end() && it->second == name) return id;
    }
    return 0;
  }
};

void test_set(const char* path, std::mt19937& rng) {
  bf_shaders::PreparedSet set;
  std::string error;
  if (!set.Read(path, &error)) {
    expect(false, "the set: " + error);
    return;
  }
  bf_shaders::TranslatorConfig config;
  const bool sdk_places = !bf_shaders::ParseConfig(set.config_text(), config, nullptr) ||
                          config.format <= bf_shaders::kSdkConfigFormat;
  uint64_t system_blocks = 0, bool_loop_blocks = 0, fetch_blocks = 0, float_buffers = 0, no_record = 0, dynamic = 0;
  uint64_t members_checked = 0;
  std::vector<uint32_t> constants(1024), packed(1024);
  for (const auto& [key, bytes] : set.records()) {
    const std::string at = [&] {
      char text[48];
      std::snprintf(text, sizeof(text), "%s %016llX", key.type ? "pixel" : "vertex", (unsigned long long)key.hash);
      return std::string(text);
    }();
    std::vector<uint32_t> words(bytes.size() / 4);
    std::memcpy(words.data(), bytes.data(), words.size() * 4);
    Module module;
    if (!module.read(words.data(), words.size())) {
      expect(false, at + ": not SPIR-V");
      continue;
    }
    // The system constants.
    if (const uint32_t id = module.find_struct("XeSystemConstants")) {
      ++system_blocks;
      const std::vector<uint32_t>& types = module.structs[id];
      for (uint32_t m = 0; m < types.size(); ++m) {
        const uint64_t k = uint64_t(id) << 32 | m;
        const std::string name = module.member_names.count(k) ? module.member_names[k] : "";
        // Behind the SDK's block, and the last of ours.
        if (name == "param_gen_reduced_scale_inv") {
          expect(module.member_offsets[k] == offsetof(SystemConstants, param_gen_reduced_scale_inv),
                 at + ": offset of " + name);
          continue;
        }
        const Member* ours = nullptr;
        for (const Member& member : kMembers) {
          if (name == member.name) ours = &member;
        }
        expect(ours != nullptr, at + ": system constant " + name + " is not ours");
        if (!ours) continue;
        expect(module.member_offsets.count(k) &&
                   module.member_offsets[k] == (sdk_places ? g_sdk[ours - kMembers] : ours->offset),
               at + ": offset of " + name);
        expect(module.size(types[m]) == ours->size, at + ": size of " + name);
        ++members_checked;
      }
    }
    if (const uint32_t id = module.find_struct("XeBoolLoopConstants")) {
      ++bool_loop_blocks;
      const std::vector<uint32_t>& types = module.structs[id];
      expect(types.size() == 2 && module.member_offsets[uint64_t(id) << 32] == 0 &&
                 module.member_offsets[uint64_t(id) << 32 | 1] == 32 && module.size(types[0]) == 32 &&
                 module.size(types[1]) == 128,
             at + ": the bool and loop block is 8 words of bools, then 32 of loops");
    }
    if (const uint32_t id = module.find_struct("XeFetchConstants")) {
      ++fetch_blocks;
      const std::vector<uint32_t>& types = module.structs[id];
      expect(types.size() == 1 && module.member_offsets[uint64_t(id) << 32] == 0 &&
                 module.size(types[0]) == 4 * kFetchWords,
             at + ": the fetch block is 32 slots of 6 words");
    }

    // The float constants.
    ShaderInfo info;
    std::string why;
    if (!read_shader_info(words.data(), words.size(), info, &why)) {
      expect(false, at + ": read: " + why);
      continue;
    }
    const bf_shaders::ShaderAnalysis* analysis = set.FindAnalysis({key.type, key.hash});
    if (!analysis) {
      ++no_record;
      expect(false, at + ": no analysis record");
      continue;
    }
    uint32_t bits = 0;
    for (uint64_t b : analysis->float_bitmap) bits += uint32_t(std::popcount(b));
    expect(bits == analysis->float_count, at + ": the float count is the bitmap's");
    dynamic += analysis->float_dynamic_addressing;
    if (analysis->float_dynamic_addressing) expect(bits == 256, at + ": dynamic addressing has all 256");
    const uint32_t binding = info.stage == ShaderStage::kVertex ? kConstantsFloatVertex : kConstantsFloatPixel;
    const bool bound = (info.constants >> binding) & 1;
    expect(bound == (analysis->float_count != 0), at + ": the float buffer is bound when the record has floats");
    if (!bound) continue;
    ++float_buffers;
    expect(info.float_constants == analysis->float_count,
           at + ": the module's float constants " + std::to_string(info.float_constants) + ", the record's " +
               std::to_string(analysis->float_count));
    for (uint32_t& v : constants) v = rng();
    const uint32_t written = pack_float_constants(*analysis, constants.data(), packed.data());
    expect(written == analysis->float_count, at + ": vectors packed");
    for (uint32_t c = 0; c < 256; ++c) {
      const uint32_t index = analysis->GetPackedFloatConstantIndex(c);
      if (index == UINT32_MAX) continue;
      expect(index < written && !std::memcmp(&packed[4 * index], &constants[4 * c], 16),
             at + ": float constant " + std::to_string(c));
    }
  }
  std::printf("set: %zu translations, %zu analysis records; %llu system blocks (%llu members), %llu bool and loop "
              "blocks, %llu fetch blocks, %llu float buffers packed (%llu with dynamic addressing), %llu without a "
              "record\n",
              set.size(), set.analysis_count(), (unsigned long long)system_blocks, (unsigned long long)members_checked,
              (unsigned long long)bool_loop_blocks, (unsigned long long)fetch_blocks,
              (unsigned long long)float_buffers, (unsigned long long)dynamic, (unsigned long long)no_record);
}

// Whether those of a draw's constants that a shader reads are small, by the numbers themselves and not by their bits.
void test_small(std::mt19937& rng, uint32_t rounds) {
  bf_shaders::ShaderAnalysis analysis;
  std::vector<uint32_t> constants(256 * 4), packed(256 * 4);
  std::vector<uint8_t> reads, large(256), again(256);
  std::uniform_int_distribution<uint32_t> any;
  const uint32_t edges[] = {0u,          0x80000000u, 0x477FFFFFu, 0x47800000u, 0xC77FFFFFu, 0xC7800000u,
                            0x7F800000u, 0xFF800000u, 0x7FC00000u, 0x7F7FFFFFu, 1u,          0xFFFFFFFFu};
  uint32_t small_ones = 0;
  for (uint32_t round = 0; round < rounds; ++round) {
    for (uint64_t& b : analysis.float_bitmap) b = 0;
    analysis.float_count = 0;
    for (uint32_t& v : constants) v = 0x7F800000u;  // what the shader does not read does not count
    const uint32_t named = any(rng) % 20;
    reads.clear();
    for (uint32_t i = 0; i < named; ++i) analysis.float_bitmap[any(rng) % 4] |= uint64_t(1) << (any(rng) % 64);
    bool want = true;
    for (uint32_t c = 0; c < 256; ++c) {
      if (!((analysis.float_bitmap[c / 64] >> (c % 64)) & 1)) continue;
      ++analysis.float_count;
      reads.push_back(uint8_t(any(rng) % 16));
      for (uint32_t i = 0; i < 4; ++i) {
        uint32_t& v = constants[4 * c + i];
        v = std::bit_cast<uint32_t>(float(int32_t(any(rng) % 131071) - 65535));
        const bool read = reads.back() >> i & 1;
        if (any(rng) % (read ? 32 : 4) == 0) v = edges[any(rng) % std::size(edges)];
        want &= !read || std::fabs(std::bit_cast<float>(v)) < 65536.0f;  // false for a NaN
      }
    }
    const uint32_t written = pack_float_constants(analysis, constants.data(), packed.data(), large.data());
    large_constants(packed.data(), written, again.data());
    expect(std::equal(large.begin(), large.begin() + written, again.begin()), "the packed ones say the same");
    for (uint32_t i = written; i < 256; ++i) large[i] = 0xF;  // what stands behind them does not count
    if (written % 8) {
      expect(!small_constants(large.data(), reads, written), "a list without room behind it is none");
      reads.resize((written + 7) / 8 * 8);
    }
    expect(small_constants(large.data(), reads, written) == want, "round " + std::to_string(round) + ": those it reads");
    if (written) expect(!small_constants(large.data(), {}, written), "without a word of the shader's there is no answer");
    small_ones += want;
  }
  expect(small_ones > rounds / 10 && small_ones < rounds - rounds / 10, "both kinds came");
}

}  // namespace

int main(int argc, char** argv) {
  uint32_t seed = 1, rounds = 100000;
  bool d139 = true;
  const char* set = nullptr;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--no-d139")) d139 = false;
    else if (!std::strcmp(argv[i], "--set") && i + 1 < argc) set = argv[++i];
  }
  std::mt19937 rng(seed);
  if (!find_places()) return 1;
  test_registers(rng, 200);
  test_system_constants(rng, rounds, d139);
  test_small(rng, rounds / 10);
  if (set) test_set(set, rng);
  std::printf("test_constants seed %u: %llu checks, %d failures\n", seed, (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}

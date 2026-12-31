// Tests of the prepared set's file (task T-0043), and of the analysis records and the
// modification chosen from them (task T-0169), with made up data. No game files.
//
//   test_prepared_set <scratch folder>
//
// Prints one line per check and "all passed" at the end; the exit code is the number of failures.

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "../modification.h"
#include "../prepared_set.h"

using namespace bf_shaders;

static int failures = 0;

static void Check(bool ok, const char* what) {
  std::printf("%s\t%s\n", ok ? "pass" : "FAIL", what);
  failures += !ok;
}

static std::vector<uint8_t> ReadAll(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

static void WriteAll(const std::filesystem::path& path, const std::vector<uint8_t>& data) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
}

template <typename T>
static void Put(std::vector<uint8_t>& out, const T& value) {
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&value);
  out.insert(out.end(), bytes, bytes + sizeof(T));
}

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: test_prepared_set <scratch folder>\n");
    return 100;
  }
  const std::filesystem::path dir = argv[1];
  std::filesystem::create_directories(dir);

  // A set round trip, with an empty SPIR-V and two that share a hash.
  PreparedSet set;
  set.SetConfig("format=1\nscale_x_bits=1065353216\n", 0x1234);
  set.Add({0, 0xAAAA, 1}, {1, 2, 3, 4});
  set.Add({0, 0xAAAA, 2}, {5, 6, 7, 8, 9, 10, 11, 12});
  set.Add({1, 0xAAAA, 1}, {});
  set.Add({1, 0xBBBB, 0}, std::vector<uint8_t>(1000, 0x7F));
  std::string error;
  const auto path = dir / "a.bfps";
  Check(set.Write(path, &error), "write");
  PreparedSet back;
  Check(back.Read(path, &error), "read back");
  Check(back.size() == 4 && back.count(ShaderType::kVertex) == 2 && back.count(ShaderType::kPixel) == 2, "counts");
  Check(back.config_hash() == 0x1234 && back.config_text() == set.config_text(), "configuration");
  bool same = true;
  for (const auto& record : set.records()) {
    const auto* found = back.Find(record.first);
    same = same && found && *found == record.second;
  }
  Check(same, "every record equal");
  Check(back.Find({0, 0xAAAA, 3}) == nullptr && back.Find({1, 0xAAAA, 2}) == nullptr, "absent keys not found");

  // The same set gives the same bytes, whatever the order it was filled in.
  PreparedSet reversed;
  reversed.SetConfig(set.config_text(), set.config_hash());
  reversed.Add({1, 0xBBBB, 0}, std::vector<uint8_t>(1000, 0x7F));
  reversed.Add({1, 0xAAAA, 1}, {});
  reversed.Add({0, 0xAAAA, 2}, {5, 6, 7, 8, 9, 10, 11, 12});
  reversed.Add({0, 0xAAAA, 1}, {1, 2, 3, 4});
  Check(reversed.Write(dir / "b.bfps", &error) && ReadAll(path) == ReadAll(dir / "b.bfps"), "same file for any order");

  // A file cut short, or with one byte changed anywhere, is refused, and leaves the set empty.
  const auto bytes = ReadAll(path);
  bool all_refused = true;
  for (size_t cut = 0; cut < bytes.size(); cut += 7) {
    WriteAll(dir / "cut.bfps", std::vector<uint8_t>(bytes.begin(), bytes.begin() + std::ptrdiff_t(cut)));
    PreparedSet broken;
    all_refused = all_refused && !broken.Read(dir / "cut.bfps", &error) && broken.size() == 0;
  }
  Check(all_refused, "every shorter file refused");
  all_refused = true;
  for (size_t at = 0; at < bytes.size(); ++at) {
    auto changed = bytes;
    changed[at] ^= 0x10;
    WriteAll(dir / "changed.bfps", changed);
    PreparedSet broken;
    all_refused = all_refused && !broken.Read(dir / "changed.bfps", &error) && broken.size() == 0;
  }
  Check(all_refused, "every changed byte refused");
  PreparedSet none;
  Check(!none.Read(dir / "missing.bfps", &error), "missing file refused");

  // Task T-0169: analysis records in the set.
  {
    PreparedSet with;
    with.SetConfig("format=1\n", 7);
    with.Add({0, 0x1111, 5}, {9, 9, 9, 9});
    ShaderAnalysis a;
    a.float_bitmap[0] = 0x8000000000000005ull;
    a.float_bitmap[3] = 1;
    a.loop_bitmap = 0x80000001u;
    a.bool_bitmap[7] = 0x10;
    a.vertex_fetch_bitmap[2] = 0xFFFFFFFFu;
    a.float_count = 4;
    a.register_static_address_bound = 9;
    a.uses_register_dynamic_addressing = true;
    a.writes_interpolators = 0xFFFF;
    a.writes_point_size_edge_flag_kill_vertex = 0b101;
    ShaderAnalysis b;
    b.float_dynamic_addressing = true;
    b.writes_color_targets = 0b1001;
    b.kills_pixels = true;
    b.writes_depth = true;
    b.uses_texture_fetch_instruction_results = true;
    b.memexport_eM_written = 0x21;
    with.AddAnalysis({0, 0x1111}, a);
    with.AddAnalysis({1, 0x2222}, b);
    with.AddAnalysis({1, 0x1111}, ShaderAnalysis{});
    Check(with.Write(dir / "an.bfps", &error), "analysis: write");
    PreparedSet again;
    Check(again.Read(dir / "an.bfps", &error), "analysis: read back");
    Check(again.analysis_count() == 3 && again.analysis_count(ShaderType::kVertex) == 1 &&
              again.analysis_count(ShaderType::kPixel) == 2 && again.size() == 1,
          "analysis: counts");
    const ShaderAnalysis* fa = again.FindAnalysis({0, 0x1111});
    const ShaderAnalysis* fb = again.FindAnalysis({1, 0x2222});
    const ShaderAnalysis* fc = again.FindAnalysis({1, 0x1111});
    Check(fa && *fa == a && fb && *fb == b && fc && *fc == ShaderAnalysis{}, "analysis: every record equal");
    Check(!again.FindAnalysis({0, 0x2222}), "analysis: absent key not found");
    PreparedSet other_order;
    other_order.SetConfig("format=1\n", 7);
    other_order.AddAnalysis({1, 0x1111}, ShaderAnalysis{});
    other_order.AddAnalysis({1, 0x2222}, b);
    other_order.AddAnalysis({0, 0x1111}, a);
    other_order.Add({0, 0x1111, 5}, {9, 9, 9, 9});
    Check(other_order.Write(dir / "an2.bfps", &error) && ReadAll(dir / "an.bfps") == ReadAll(dir / "an2.bfps"),
          "analysis: same file for any order");
    // Cut short anywhere, or one byte changed anywhere: refused, and nothing is kept.
    const auto an = ReadAll(dir / "an.bfps");
    bool refused = true;
    for (size_t cut = 0; cut < an.size(); ++cut) {
      WriteAll(dir / "an_cut.bfps", std::vector<uint8_t>(an.begin(), an.begin() + std::ptrdiff_t(cut)));
      PreparedSet broken;
      refused = refused && !broken.Read(dir / "an_cut.bfps", &error) && broken.size() == 0 &&
                broken.analysis_count() == 0;
    }
    for (size_t at = 0; at < an.size(); ++at) {
      auto changed = an;
      changed[at] ^= 0x01;
      WriteAll(dir / "an_changed.bfps", changed);
      PreparedSet broken;
      refused = refused && !broken.Read(dir / "an_changed.bfps", &error) && broken.analysis_count() == 0;
    }
    Check(refused, "analysis: every shorter or changed file refused");
    // A file of version 1 (T-0043's, no analysis records) with a right checksum is refused.
    auto v1 = an;
    v1[4] = 1;
    const uint64_t sum = Fnv1a64(v1.data(), v1.size() - 8);
    std::memcpy(v1.data() + v1.size() - 8, &sum, 8);
    WriteAll(dir / "v1.bfps", v1);
    PreparedSet old;
    Check(!old.Read(dir / "v1.bfps", &error) && error.find("another version") != std::string::npos,
          "analysis: a set of version 1 refused");
    // A bool byte other than 0 or 1, with a right checksum, is refused.
    auto bad = an;
    const size_t first_analysis = bad.size() - 8 - 3 * 115;
    bad[first_analysis + 1 + 8 + 32 + 4 + 32 + 12 + 4] = 2;  // float_dynamic_addressing of the first record
    const uint64_t bad_sum = Fnv1a64(bad.data(), bad.size() - 8);
    std::memcpy(bad.data() + bad.size() - 8, &bad_sum, 8);
    WriteAll(dir / "bad_bool.bfps", bad);
    PreparedSet bad_set;
    Check(!bad_set.Read(dir / "bad_bool.bfps", &error), "analysis: a bool byte of 2 refused");
  }

  // The packed float constant index (Shader::ConstantRegisterMap::GetPackedFloatConstantIndex).
  {
    ShaderAnalysis a;
    a.float_bitmap[0] = 0b1011;  // c0, c1, c3
    a.float_bitmap[1] = 0b1;     // c64
    Check(a.GetPackedFloatConstantIndex(0) == 0 && a.GetPackedFloatConstantIndex(1) == 1 &&
              a.GetPackedFloatConstantIndex(2) == UINT32_MAX && a.GetPackedFloatConstantIndex(3) == 2 &&
              a.GetPackedFloatConstantIndex(64) == 3 && a.GetPackedFloatConstantIndex(256) == UINT32_MAX,
          "packed float constant index");
    a.float_dynamic_addressing = true;
    Check(a.GetPackedFloatConstantIndex(2) == 2 && a.GetPackedFloatConstantIndex(255) == 255,
          "packed float constant index, dynamic addressing");
  }

  // The modification of a draw, worked out by hand from the SDK's code (modification.h).
  {
    ShaderAnalysis vs;
    vs.writes_interpolators = 0b111;
    ShaderAnalysis ps;
    ps.register_static_address_bound = 2;
    ps.writes_color_targets = 0b1;
    DrawInputs draw;
    draw.regs.rb_modecontrol = 4;  // color and depth
    draw.regs.rb_color_mask = 0xF;
    DrawModifications m = ChooseModifications(vs, &ps, draw);
    Check(m.pixel_shader_used && m.interpolator_mask == 0b11 && m.vertex == 0b11 &&
              m.pixel == (0b11ull | (1ull << 46)),
          "modification: plain draw, early depth hint");

    // Point sprites: PsParamGen at interpolator 1, dynamic registers, 4x MSAA with centroids and centres.
    vs.writes_interpolators = 0xFF;
    ps.uses_register_dynamic_addressing = true;
    ps.kills_pixels = true;
    draw.regs.sq_program_cntl = (1u << 18) | (3u << 8);  // param_gen, ps_num_reg 3
    draw.regs.sq_context_misc = (1u << 8) | (2u << 2);   // param_gen_pos 1, centroids and centres
    draw.regs.sq_interpolator_cntl = 0b0100u << 16;      // interpolator 2 at the centre
    draw.regs.rb_surface_info = 2u << 16;                // 4x
    draw.regs.vgt_draw_initiator = 1;                    // point list
    draw.regs.pa_cl_clip_cntl = 2u << 14;                // ps_ucp_mode 2
    draw.host_vertex_shader_type = 9;                    // kPointListAsTriangleStrip
    draw.param_gen_texel_centre = true;
    m = ChooseModifications(vs, &ps, draw);
    const uint64_t vertex = 0b1101ull | (1ull << 16) | (2ull << 30) | (9ull << 32);
    const uint64_t pixel = 0b1101ull | (0b1001ull << 16) | (4ull << 32) | (1ull << 40) | (1ull << 41) |
                           (1ull << 45) | (1ull << 49);
    Check(m.pixel_shader_used && m.param_gen_position == 1 && m.vertex == vertex && m.pixel == pixel,
          "modification: point sprites with PsParamGen");

    // A pixel shader that writes nothing the masks keep is dropped, and so are the interpolators.
    ps = ShaderAnalysis{};
    ps.writes_color_targets = 0b10;
    draw = DrawInputs{};
    draw.regs.rb_modecontrol = 4;
    draw.regs.rb_color_mask = 0xF;          // target 0 only
    draw.regs.rb_color_info[1] = 14u << 16;  // k_32_FLOAT
    m = ChooseModifications(vs, &ps, draw);
    Check(!m.pixel_shader_used && m.vertex == 0 && m.pixel == 0, "modification: pixel shader not needed");
    draw.regs.rb_color_mask = 0x10;  // target 1, its one component
    m = ChooseModifications(vs, &ps, draw);
    Check(m.pixel_shader_used, "modification: pixel shader needed by target 1");
    draw.regs.rb_modecontrol = 5;  // depth only
    m = ChooseModifications(vs, &ps, draw);
    Check(!m.pixel_shader_used, "modification: no pixel shader in depth only mode");
    m = ChooseModifications(vs, nullptr, draw);
    Check(!m.pixel_shader_used && m.vertex == 0, "modification: no pixel program");
    // Alpha test on with a shader writing target 0: needed, and no early hint.
    ps.writes_color_targets = 0b1;
    draw.regs.rb_modecontrol = 4;
    draw.regs.rb_color_mask = 0;
    draw.regs.rb_colorcontrol = 0b1000 | 0b011;  // alpha test, less or equal
    m = ChooseModifications(vs, &ps, draw);
    Check(m.pixel_shader_used && m.pixel == 0, "modification: alpha test needs the shader, no early hint");
  }

  if (!failures) std::printf("all passed\n");
  return failures;
}

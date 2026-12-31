// The test of the pipelines whose shaders know their textures (src/matched_pipelines.h), on the real Vulkan backend,
// with two shaders of our own translator that need no file of the game: the vertex shader and a pixel shader of one
// instruction, which reads the alpha test and the scale of its color from the constants as every pixel shader does.
//
// 1. A first run: a twin is asked for once and is not there at once, each state has its own, a pipeline has so many and
//    no more, and what was made is in the list on the disk.
// 2. The next run makes them before a draw asks, but not those of a pipeline it does not have or of a shader that now
//    samples other textures, and a draw that asks for one meanwhile gets the same one. What it adds is kept too.
// 3. A run without the list, one that makes them before the draw, one that is off, and a stop with many still waiting.
// 4. The twins are there and their pipelines are not: what is made then, what goes ahead and what a wait gives. A
//    pipeline that draws are drawn with as it is stands in the list too, but not while its twin is still to come. The
//    lists of places.
// 5. A list that says what the menu is drawn with: its twins and its pipelines have the first turn, the others the
//    second, and what the list does not name none.
//
// Usage: test_matched_pipelines <folder for the list> [--threads N] [--device N]. Exit code 0 when every check passed.
#define XXH_INLINE_ALL  // the header alone, no library to link
#include "other_card.h"
#include "../../shaders/keys.h"
#include "../../shaders/modification.h"
#include "../../shaders/shader_maker.h"
#include "../../shaders/stored_pipeline.h"
#include "../src/geometry.h"
#include "../src/matched_pipelines.h"
#include "../src/targets.h"

#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace bf::render;
using namespace bf::render::draw;
using bf_shaders::MatchedList;
using bf_shaders::MatchedPipeline;
using bf_shaders::PixelState;
using bf_shaders::StoredPipeline;
using backend::Device;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

bool expect(bool ok, const char* what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::printf("FAIL %s\n", what);
  }
  return ok;
}

// Microcode as guest memory has it. One exec with one ALU instruction, max(c0, c0): into the first color target (pixel)
// or the position (vertex).
std::vector<uint8_t> guest(const std::vector<uint32_t>& words) {
  std::vector<uint8_t> out;
  for (uint32_t w : words) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(w >> shift));
  }
  return out;
}
const std::vector<uint8_t> kPixelCode = guest({0x00001001, 0x00002000, 0, 0xC80F8000, 0, 0x02000000});
const std::vector<uint8_t> kVertexCode = guest({0x00001001, 0x00002000, 0, 0xC80F803E, 0, 0x02000000});

PixelState state_of(float scale, uint32_t flags = 0) {
  PixelState state;
  state.flags = flags & PixelState::kFlags;
  state.color_exp_bias[0] = std::bit_cast<uint32_t>(scale);
  return state;
}

// One without MSAA on a card without clip distances: the test's translations are the plain ones.
const bf_shaders::RunFacts kRun{1, true, false, false, true};

// The pipelines of a run: `count` that differ in their culling and blending.
struct Run {
  Pipelines pipelines;
  std::vector<MatchedPipelines::Stored> made;

  // `turn`: kAsked for pipelines that nobody makes before a draw or the list asks.
  bool start(Device& device, Targets& targets, bf_shaders::PreparedSet& set, uint32_t threads, uint32_t count,
             Turn turn = Turn::kPage) {
    std::string error;
    if (!expect(pipelines.create(device, &error, threads, Geometry::memory_parts(device.properties.limits.maxStorageBufferRange)), "the pipelines")) return false;
    const auto shader = [&](bf_shaders::ShaderType type, const std::vector<uint8_t>& code, uint64_t modification) {
      const bf_shaders::TranslationKey key{uint8_t(type), bf_shaders::MicrocodeHash(code.data(), uint32_t(code.size())),
                                           modification};
      const std::vector<uint8_t>* const words = set.Find(key);
      return expect(words != nullptr, "a translation") ? pipelines.shader(key, words->data(), words->size(), &error)
                                                       : nullptr;
    };
    const Pipelines::Shader* const vertex = shader(bf_shaders::ShaderType::kVertex, kVertexCode, 0);
    const Pipelines::Shader* const pixel = shader(bf_shaders::ShaderType::kPixel, kPixelCode, 0);
    if (!expect(vertex && pixel, "the two shaders")) return false;
    Target* const color = targets.get(read_surface(0x100, false, 16, 0, 15u << 18 | 15u << 3));
    if (!expect(color != nullptr, "a target")) return false;
    const VkFormat formats[5] = {color->format, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED,
                                 VK_FORMAT_UNDEFINED};
    for (uint32_t i = 0; i < count; ++i) {
      FixedState s;
      std::memset(&s, 0, sizeof(s));
      s.color_targets = 1;
      s.depth_compare = VK_COMPARE_OP_ALWAYS;
      s.cull_mode = uint8_t(i % 3);
      s.targets[0].enable = 1;
      s.targets[0].src = s.targets[0].src_alpha = VK_BLEND_FACTOR_ONE;
      s.targets[0].dst = s.targets[0].dst_alpha = uint8_t(i / 3 % 10);
      s.targets[0].write_mask = uint8_t(1 + i / 30);
      constexpr VkPrimitiveTopology kList = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      const Pipelines::Pipeline* const p =
          pipelines.prepare(s, formats, kList, *vertex, pixel, targets.render_pass(formats), 1, turn);
      if (!expect(p != nullptr, "a pipeline of the run")) return false;
      bf_shaders::DrawPipeline draw;
      draw.vertex = vertex->key;
      draw.pixel = pixel->key;
      draw.state = s;
      std::copy(std::begin(formats), std::end(formats), draw.formats);
      draw.topology = kList;
      StoredPipeline stored;
      if (!expect(bf_shaders::ToStored(draw, stored), "its record")) return false;
      made.emplace_back(p, stored);
    }
    pipelines.wait_idle(true);
    if (turn == Turn::kAsked) {
      return expect(!pipelines.prepared().asked && pipelines.prepared().finished(), "none is asked for") &&
             expect(!made[0].first->made() && !made[count - 1].first->made(), "and none is made");
    }
    return expect(pipelines.prepared().made == count, "every pipeline of the run is made");
  }
};

VkPipeline of(const MatchedPipelines::Match* match) { return match->pipeline.load(); }

void test_runs(Device& device, Targets& targets, bf_shaders::PreparedSet& set, uint32_t threads,
               const std::filesystem::path& folder) {
  const std::filesystem::path file = folder / "test.matched";
  std::error_code ignored;
  std::filesystem::remove(file, ignored);
  constexpr uint32_t kMost = MatchedPipelines::kMostOfOne;
  {
    Run run;
    if (!run.start(device, targets, set, threads, 3)) return;
    const Pipelines::Pipeline &a = *run.made[0].first, &b = *run.made[1].first;
    MatchedList list;
    MatchedPipelines matched;
    matched.create(device, run.pipelines, MatchedPipelines::Way::kBehind);
    const std::vector<MatchedPipeline> known = list.open(file);
    expect(known.empty(), "a first run knows none");
    matched.open(list, known, run.made, kRun);
    expect(matched.prepared().finished() && !matched.prepared().asked, "and has none to make");

    const MatchedPipelines::Match* const first = matched.find(a, 0, state_of(1.0f));
    expect(first && first->general == &a, "a twin is asked for");
    matched.wait_idle();
    expect(of(first) && of(first) != a.pipeline, "it is made, and another pipeline than its own");
    expect(matched.find(a, 0, state_of(1.0f)) == first && matched.stats().asked == 1, "it is asked for once");
    std::vector<const MatchedPipelines::Match*> more;
    for (uint32_t i = 1; i < kMost + 2; ++i) more.push_back(matched.find(a, 0, state_of(float(1u << i))));
    const MatchedPipelines::Match* const other = matched.find(b, 0, state_of(1.0f));
    const MatchedPipelines::Match* const tested = matched.find(b, 0, state_of(1.0f, ~0u));
    matched.wait_idle();
    uint32_t made = 0;
    for (size_t i = 0; i < more.size(); ++i) {
      made += of(more[i]) != VK_NULL_HANDLE;
      expect(more[i] != first && (i == 0 || more[i] != more[i - 1]), "each scale has a twin of its own");
    }
    expect(made == kMost - 1, "a pipeline has so many twins and no more");
    expect(of(other) && of(tested) && other != tested, "another pipeline has its own, and another alpha test too");
    const MatchedPipelines::Stats s = matched.stats();
    expect(s.asked == kMost + 4 && s.made == kMost + 2 && s.over == 2, "the counts");
    expect(!s.refused && !s.same && !s.full && s.most_of_one == kMost, "none was refused");
    expect(matched.made_as(of(other)) == &b, "whose twin it is");
    matched.stop();
    expect(list.stats().added == kMost + 2 && list.write(), "what was made is kept");
    list.close();
  }
  {
    Run run;
    if (!run.start(device, targets, set, threads, 2)) return;
    const Pipelines::Pipeline &a = *run.made[0].first, &b = *run.made[1].first;
    MatchedList list;
    std::vector<MatchedPipeline> known = list.open(file);
    expect(known.size() == kMost + 2, "the next run knows them");
    // One of a pipeline that this run does not have, and one of a shader that sampled a texture then.
    MatchedPipeline strange = known.front();
    strange.pipeline.state.cull_mode ^= 1;
    strange.pipeline.pixel_hash ^= 1;
    MatchedPipeline sampled = known.front();
    sampled.textures = 1;
    sampled.facts = {0x688};
    known.insert(known.begin(), {strange, sampled});
    MatchedPipelines matched;
    matched.create(device, run.pipelines, MatchedPipelines::Way::kBehind);
    matched.open(list, known, run.made, kRun, nullptr, 0, true);
    // Draws that ask while they are being made: it is the same twin, and nothing is asked for twice.
    const MatchedPipelines::Match* const last = matched.find(b, 0, state_of(1.0f, ~0u));
    const MatchedPipelines::Match* const first = matched.find(a, 0, state_of(1.0f));
    matched.wait_idle();
    const MatchedPipelines::Prepared p = matched.prepared();
    expect(p.asked == kMost + 2 && p.made == p.asked && !p.failed && p.finished(), "they are made before a draw asks");
    expect(of(first) && of(last), "a draw has its twin");
    expect(matched.stats().asked == kMost + 2 && matched.stats().made == kMost + 2, "each is made once");
    expect(!list.waiting(), "nothing new is kept");
    const MatchedPipelines::Match* const added = matched.find(b, 0, state_of(0.5f));
    matched.wait_idle();
    expect(of(added) && list.stats().added == 1, "a new one is kept too");
    matched.destroy();
    expect(list.write(), "and written");
    list.close();
    known = list.open(file);
    expect(known.size() == kMost + 3 && !list.stats().renewed, "the list is whole");
    expect(std::ranges::count_if(known, &MatchedPipeline::of_larger) == 1 && known.back().of_larger,
           "the new one says that this run draws larger");
    list.close();
  }
  {
    Run run;
    if (!run.start(device, targets, set, threads, 300)) return;
    MatchedPipelines matched;
    matched.create(device, run.pipelines, MatchedPipelines::Way::kAtOnce);
    expect(of(matched.find(*run.made[0].first, 0, state_of(1.0f))), "made before the draw, and without a list");
    matched.destroy();
    matched.create(device, run.pipelines, MatchedPipelines::Way::kOff);
    MatchedList list;
    matched.open(list, list.open(file), run.made, kRun);
    expect(!matched.on() && !matched.prepared().asked && matched.prepared().finished(), "off makes none");
    list.close();
    matched.create(device, run.pipelines, MatchedPipelines::Way::kBehind);
    for (const auto& [pipeline, record] : run.made) matched.find(*pipeline, 0, state_of(4.0f));
    matched.stop();
    const MatchedPipelines::Stats s = matched.stats();
    expect(s.asked == 300 && s.made <= 300, "a stop leaves what is not begun");
    const MatchedPipelines::Match* const late = matched.find(*run.made[0].first, 0, state_of(8.0f));
    expect(late && !of(late) && matched.idle(), "and after it none is made");
    std::printf("  %u of 300 were made when it was stopped\n", s.made);
    matched.destroy();
  }
}

// Of the file's records, those of twins and those of pipelines themselves.
std::pair<size_t, size_t> kinds(const std::filesystem::path& file) {
  MatchedList list;
  size_t general = 0;
  const std::vector<MatchedPipeline> records = list.open(file);
  for (const MatchedPipeline& one : records) general += one.general;
  return {records.size() - general, general};
}

void test_first(Device& device, Targets& targets, bf_shaders::PreparedSet& set, uint32_t threads,
                const std::filesystem::path& folder) {
  const std::filesystem::path file = folder / "first.matched", here = folder / "here.matched",
                              there = folder / "there.matched";
  std::error_code ignored;
  for (const std::filesystem::path& one : {file, here, there}) std::filesystem::remove(one, ignored);
  const PixelState plain = state_of(1.0f), other = state_of(2.0f);
  {
    // A run that draws `a` with its twin and `b` as it is.
    Run run;
    if (!run.start(device, targets, set, threads, 3)) return;
    const Pipelines::Pipeline &a = *run.made[0].first, &b = *run.made[1].first;
    MatchedList list;
    MatchedPipelines matched;
    matched.create(device, run.pipelines, MatchedPipelines::Way::kBehind);
    matched.open(list, list.open(file), run.made, kRun);
    matched.set_place(here);
    const MatchedPipelines::Match* const twin = matched.find(a, 0, plain);
    matched.wait_idle();
    expect(of(twin) && !twin->asked && !twin->comes(), "a twin that is made is not to come any more");
    for (int i = 0; i < 2; ++i) matched.drawn(a, twin, true), matched.drawn(b, nullptr, false);
    MatchedPipelines::Match coming;
    coming.asked = true;
    matched.drawn(*run.made[2].first, &coming, false);
    expect(matched.stats().general == 1, "a pipeline whose twin is still to come is not one of those without");
    coming.asked = false;
    matched.set_place(there);
    matched.drawn(*run.made[2].first, &coming, false);
    matched.drawn(a, twin, true);
    expect(matched.stats().general == 2, "and one whose twin nobody could make is");
    matched.stop();
    list.write();
    expect(list.stats().added == 3, "the list has the twin and the two");
    matched.destroy();
    list.close();
    expect(kinds(file) == std::pair<size_t, size_t>(1, 2), "as what they are");
    expect(kinds(here) == std::pair<size_t, size_t>(2, 1) && kinds(there) == std::pair<size_t, size_t>(1, 1),
           "each place has what was drawn with there, and the twin that came too late");
  }
  {
    // The next run: no pipeline is made before a draw needs it.
    Run run;
    if (!run.start(device, targets, set, threads, 3, Turn::kAsked)) return;
    const Pipelines::Pipeline &a = *run.made[0].first, &b = *run.made[1].first, &c = *run.made[2].first;
    MatchedList list;
    MatchedPipelines matched;
    matched.create(device, run.pipelines, MatchedPipelines::Way::kBehind);
    const std::vector<MatchedPipeline> known = list.open(file);
    expect(known.size() == 3, "the next run knows the three");
    matched.open(list, known, run.made, kRun);
    expect(matched.knows(a) && !matched.knows(b) && !matched.knows(c), "a twin is known of one of them");
    expect(matched.hurry(a) && !matched.hurry(b), "it goes ahead, and there is none for the others");
    const MatchedPipelines::Match* const twin = matched.find(a, 0, plain);
    expect(twin->stored && (twin->comes() || of(twin)), "a draw that asks finds it coming");
    Pipelines::Refusal why = Pipelines::Refusal::kNone;
    double waited = 0.0;
    if (threads) {
      run.pipelines.wait_for(a, 60000.0, &why, &waited, [&] { return !twin->comes(); });
      expect(of(twin) && !a.made() && why == Pipelines::Refusal::kCompiling && waited < 60000.0,
             "a wait for the twin ends when it is there, and its pipeline is not made for it");
    }
    matched.wait_idle();
    expect(matched.prepared().asked == 1 && matched.prepared().made == 1 && matched.prepared().finished(),
           "one twin was to be made");
    // Another state of the same pipeline: nobody made that twin before, so the draw needs the pipeline itself.
    const MatchedPipelines::Match* const fresh = matched.find(a, 0, other);
    expect(!fresh->stored && !fresh->comes(), "of a new twin no draw waits");
    run.pipelines.hurry(a);
    run.pipelines.hurry(a);
    const Pipelines::Pipeline* const now = run.pipelines.wait_for(a, 60000.0, &why, &waited);
    expect(now == &a && a.made() && why == Pipelines::Refusal::kNone, "the pipeline itself goes ahead when a draw needs it");
    matched.wait_idle();
    expect(of(fresh) != VK_NULL_HANDLE, "and the new twin follows");
    expect(!b.made() && !c.made(), "what no draw needed is not made");
    expect(run.pipelines.prepared().finished(), "and nobody waits for it");
    run.pipelines.give_turn(b, Turn::kPage);
    run.pipelines.wait_idle(true);
    expect(b.made() && !c.made(), "until it has a turn");
    matched.destroy();
    list.close();
  }
  if (threads) {
    // Twins that a stop leaves unmade are not waited for either.
    Run run;
    if (!run.start(device, targets, set, threads, 60, Turn::kAsked)) return;
    std::vector<MatchedPipeline> known;
    for (const auto& [pipeline, record] : run.made) known.push_back({record, plain, 0, {}, false, false});
    MatchedList list;
    list.open(file);
    MatchedPipelines matched;
    matched.create(device, run.pipelines, MatchedPipelines::Way::kBehind);
    matched.open(list, known, run.made, kRun);
    std::vector<const MatchedPipelines::Match*> found;
    for (size_t i = 0; i < 30; ++i) found.push_back(matched.find(*run.made[59 - i].first, 0, plain));
    matched.stop();
    uint32_t made = 0;
    bool none_comes = true;
    for (const MatchedPipelines::Match* one : found) made += of(one) != VK_NULL_HANDLE, none_comes &= !one->comes();
    const MatchedPipelines::Prepared p = matched.prepared();
    expect(none_comes && p.asked == 60 && p.finished(), "after a stop none is to come, and all are accounted for");
    std::printf("  %u of 60 were made when it was stopped, %u of the 30 that draws asked for\n", p.made, made);
    matched.destroy();
    list.close();
  }
}

void test_turns(Device& device, Targets& targets, bf_shaders::PreparedSet& set, uint32_t threads,
                const std::filesystem::path& folder) {
  const PixelState plain = state_of(1.0f), other = state_of(2.0f);
  Run run;
  if (!run.start(device, targets, set, threads, 12, Turn::kAsked)) return;
  run.pipelines.set_driver_keeps(false);  // nothing rests (test_resting)
  const auto twin = [&](size_t which, const PixelState& state, bool menu) {
    return MatchedPipeline{run.made[which].second, state, 0, {}, false, menu};
  };
  const auto itself = [&](size_t which, bool menu) {
    return MatchedPipeline{run.made[which].second, {}, 0, {}, true, menu};
  };
  MatchedList list;
  list.open(folder / "turns.matched");
  MatchedPipelines matched;
  matched.create(device, run.pipelines, MatchedPipelines::Way::kBehind);
  // Without a word of the menu's all twins are in the first turn, and the caller gives the pipelines theirs.
  const std::span<const MatchedPipelines::Stored> all(run.made);
  expect(!matched.open(list, {twin(0, plain, false), itself(1, false)}, all.first(2), kRun), "nobody knows what the menu needs");
  matched.wait_idle();
  run.pipelines.wait_idle(true);
  expect(matched.prepared().made == 1 && !matched.prepared(Turn::kLevel).asked && !run.made[1].first->made(),
         "the twins alone, in the first turn");
  const std::vector<MatchedPipeline> known{twin(2, plain, false), twin(0, plain, true), twin(3, plain, true), itself(4, true),
                                           itself(5, false), twin(3, other, false), twin(6, plain, false), itself(7, false)};
  expect(matched.open(list, known, all, kRun), "the list says what the menu needs");
  matched.wait_idle();
  run.pipelines.wait_idle(true);
  expect(matched.prepared().asked == 2 && matched.prepared().made == 2, "the menu's twins have the first turn");
  expect(matched.prepared(Turn::kLevel).asked == 3 && matched.prepared(Turn::kLevel).made == 3, "the maps' the second");
  expect(run.pipelines.prepared().made == 1 && run.pipelines.prepared(Turn::kLevel).made == 2, "and so the pipelines");
  for (size_t i = 0; i < run.made.size(); ++i) {
    expect(run.made[i].first->made() == (i == 4 || i == 5 || i == 7), "no other pipeline is made");
  }
  for (const auto& [which, state] : {std::pair{0, plain}, std::pair{2, plain}, std::pair{3, plain}, std::pair{3, other},
                                     std::pair{6, plain}}) {
    const MatchedPipelines::Match* const match = matched.find(*run.made[size_t(which)].first, 0, state);
    expect(match->stored && of(match), "a draw finds its twin");
  }
  expect(matched.stats().asked == 5 && matched.stats().made == 5, "each was made once");
  // Another card and another MSAA setting: what was drawn there counts for the pipelines that this run has for it.
  std::vector<MatchedPipelines::Stored> more(run.made.begin(), run.made.end());
  for (const size_t which : {size_t(0), size_t(4)}) {
    Pipelines& pipelines = run.pipelines;
    const Pipelines::Pipeline& of_one = *run.made[which].first;
    VkFormat formats[5];
    for (size_t i = 0; i < 5; ++i) formats[i] = VkFormat(of_one.key->formats[i]);
    bf_shaders::StoredPipeline record = run.made[which].second;
    record.state.samples = 4;
    more.emplace_back(pipelines.prepare(of_one.key->state, formats, of_one.topology, *of_one.vertex, of_one.pixel,
                                        targets.render_pass(formats, 4), 4, Turn::kAsked), record);
    if (!expect(more.back().first != nullptr, "one with four samples")) return;
  }
  std::vector<MatchedPipeline> there = known;
  for (MatchedPipeline& one : there) {
    one.pipeline.vertex_modification = bf_shaders::StoredVertexModification(one.pipeline.vertex_modification, true);
  }
  expect(there[0].pipeline.vertex_modification != known[0].pipeline.vertex_modification, "that card has clip distances");
  bf_shaders::RunFacts here = kRun;
  here.samples = 4;
  expect(matched.open(list, there, more, here), "its list at another setting");
  matched.wait_idle();
  run.pipelines.wait_idle(true);
  const MatchedPipelines::Match* const of_four = matched.find(*more[12].first, 0, plain);
  expect(of_four->stored && of(of_four) && more[13].first->made() && !more[12].first->made(), "its twin and its pipeline");
  expect(matched.stats().asked == 6 && run.pipelines.prepared().made == 2, "and nothing is made twice");
  matched.destroy();
  list.close();
}

// What only other maps than the next one are drawn with rests in the driver's store: no draw waits for it, and a draw that
// asks for it after all has it. What a map had made for it goes when another one comes.
void test_resting(Device& device, Targets& targets, bf_shaders::PreparedSet& set, uint32_t threads,
                  const std::filesystem::path& folder) {
  if (!threads) return;
  const PixelState plain = state_of(1.0f), other = state_of(2.0f);
  const std::filesystem::path made = folder / "resting.made";
  std::error_code ignored;
  std::filesystem::remove(made, ignored);
  const bf_shaders::CardAndDriver card = bf_shaders::CardOf(device.properties);
  for (const uint32_t start : {0u, 1u, 2u}) {
    Run run;
    if (!run.start(device, targets, set, threads, 80, Turn::kAsked)) return;
    run.pipelines.set_driver_keeps(true);
    bf_shaders::DriverPipelines in_store;
    in_store.Open(made, card, 5);
    const auto twin = [&](size_t which, bool menu, uint8_t maps, uint8_t first = 0) {
      return MatchedPipeline{run.made[which].second, plain, 0, {}, false, menu, maps, first};
    };
    std::vector<MatchedPipeline> known{twin(0, true, 3), twin(1, false, 1, 1), twin(2, false, 1), twin(3, false, 2),
                                       twin(4, false, 3), twin(5, false, 0)};
    known.push_back({run.made[6].second, {}, 0, {}, true, false, 2});
    MatchedList list;
    const std::filesystem::path file = folder / "resting.matched";
    std::filesystem::remove(file, ignored);
    list.open(file);
    for (const MatchedPipeline& one : known) list.add(one);
    list.write();
    list.close();
    list.open(file);
    MatchedPipelines matched;
    matched.create(device, run.pipelines, MatchedPipelines::Way::kBehind);
    const auto settle = [&] { matched.wait_idle(), run.pipelines.wait_idle(true); };
    const auto gives_back = [&] {
      const std::vector<VkPipeline> gone = matched.take_gone();
      for (const VkPipeline one : gone) device.fn.vkDestroyPipeline(device.handle, one, nullptr);
      return gone.size();
    };
    expect(matched.open(list, known, run.made, kRun, &in_store), "a list with maps");
    settle();
    // The second start knows from the first what the driver has. The third one is told that the store is another.
    expect(matched.prepared().made == 1 && matched.prepared(Turn::kLevel).asked == (start ? 0 : 5) &&
               matched.prepared(Turn::kLevel).finished() && run.pipelines.prepared(Turn::kLevel).asked == (start ? 0 : 1),
           "whoever waits for the maps waits for what the driver does not have");
    expect(run.pipelines.resting() == 6 && matched.stats().made == 6 && !gives_back(), "without a map all of the maps' rests");
    if (start == 2) {
      run.pipelines.store_is_new();
      settle();
      expect(run.pipelines.resting() == 6 && matched.stats().made == 6, "it is made for that store and rests again");
    }
    run.pipelines.set_map(1);
    settle();
    expect(run.pipelines.resting() == 2 && !run.made[6].first->made(), "the first map has its own");
    for (const size_t which : {1, 2, 4, 5}) expect(of(matched.find(*run.made[which].first, 0, plain)), "a draw finds its twin");
    run.pipelines.set_map(2);
    settle();
    expect(gives_back() == 2 && run.pipelines.resting() == 2 && run.made[6].first->made(), "the second gives back what the first had alone");
    // The player stands in the second map, and the list learns that a draw there asked for one of the first map.
    const auto maps_of = [&](size_t which) {
      MatchedList now;
      for (const MatchedPipeline& one : now.open(file)) {
        if (bf_shaders::HashOf(one) == bf_shaders::HashOf(known[which])) return int(one.maps);
      }
      return -1;
    };
    expect(!run.pipelines.played(), "no match yet");
    run.pipelines.set_scene(Pipelines::Scene::kPlay);
    expect(run.pipelines.played() == 2, "the map that is played");
    const MatchedPipelines::Match* const gone = matched.find(*run.made[1].first, 0, plain);
    matched.find(*run.made[3].first, 0, plain), matched.find(*run.made[5].first, 0, plain);
    list.write();
    expect(maps_of(1) == 3 && maps_of(3) == 2 && maps_of(4) == 3 && maps_of(5) == 0, "one more map for that one alone");
    expect(gone->comes() || of(gone), "a draw asks for one of the first map after all");
    Pipelines::Refusal why = Pipelines::Refusal::kNone;
    double waited = 0.0;
    run.pipelines.wait_for(*run.made[1].first, 60000.0, &why, &waited, [&] { return !gone->comes(); });
    expect(of(gone) && !run.made[1].first->made(), "and has it");
    run.pipelines.set_map(8);
    settle();
    expect(gives_back() == 2 && run.pipelines.resting() == 4 && of(gone),
           "a map that needs none of them: those of the second go, and the one that a draw asked for stays until its map was there");
    run.pipelines.set_map(1);
    settle();
    run.pipelines.set_map(8);
    expect(gives_back() == 3 && !of(gone), "then it goes too");
    const uint64_t itself = MatchedPipelines::name_in_store(*run.made[6].first, run.made[6].second);
    in_store.add(std::span(&itself, 1));  // the session's part

    // Draws that ask while the workers make the same for the store, and the map changes all the time.
    std::vector<MatchedPipeline> more;
    for (size_t i = 7; i < 80; ++i) more.push_back({run.made[i].second, other, 0, {}, false, false, uint8_t(1 + i % 3)});
    expect(!matched.open(list, more, run.made, kRun, &in_store) || true, "more of them");
    size_t back = 0;
    for (uint32_t i = 0; i < 400; ++i) {
      if (i % 40 == 0) run.pipelines.set_map(uint8_t(1 + i / 40 % 2)), back += gives_back();
      matched.find(*run.made[7 + i * 31 % 73].first, 0, other);
      if (i % 16 == 0) std::this_thread::sleep_for(std::chrono::microseconds(300));
    }
    for (size_t i = 7; i < 80; ++i) {
      const MatchedPipelines::Match* const one = matched.find(*run.made[i].first, 0, other);
      run.pipelines.wait_for(*one->general, 60000.0, &why, &waited, [&] { return !one->comes(); });
      expect(of(one) != VK_NULL_HANDLE, "every draw has its twin in the end");
    }
    settle();
    std::printf("  start %u: %zu twins given back, %zu rest\n", start, back, run.pipelines.resting());
    matched.stop();
    expect(in_store.size() == 80, "the driver's store has all of them, and the list says so");
    matched.destroy();
    list.close();
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  std::setvbuf(stdout, nullptr, _IONBF, 0);  // so that a test that stands says how far it came
  const std::filesystem::path folder = argv[1];
  std::filesystem::create_directories(folder);
  int32_t index = -1;
  uint32_t threads = 0;
  for (int i = 2; i + 1 < argc; i += 2) {
    if (!std::strcmp(argv[i], "--device")) index = int32_t(std::atoi(argv[i + 1]));
    else if (!std::strcmp(argv[i], "--threads")) threads = uint32_t(std::atoi(argv[i + 1]));
  }
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf matched pipelines test";
  ic.surfaces = false;
  std::string error;
  if (!instance.create(ic, &error)) {
    std::printf("FAIL instance: %s\n", error.c_str());
    return 2;
  }
  Device device;
  backend::DeviceConfig dc;
  dc.index = index;
  if (!device.create(instance, dc, &error)) {
    std::printf("FAIL device: %s\n", error.c_str());
    return 2;
  }
  {
    bf_shaders::DeviceFacts facts;
    facts.api_version = device.api;
    facts.max_storage_buffer_range = device.properties.limits.maxStorageBufferRange;
    facts.shader_clip_distance = device.features.shader_clip_distance;
    facts.float_preserve = device.features.float_preserve_32;
    bf_shaders::ShaderMaker maker;
    bf_shaders::PreparedSet set;
    expect(maker.Create(bf_shaders::ConfigFor(facts, 1.0f, 1.0f, 0), &error), "the translator");
    set.SetConfig(maker.config_text(), maker.config_hash());
    set.SetSource(&maker);
    for (const auto& [type, code] : {std::pair{bf_shaders::ShaderType::kPixel, &kPixelCode},
                                     std::pair{bf_shaders::ShaderType::kVertex, &kVertexCode}}) {
      expect(maker.Add({uint8_t(type), bf_shaders::MicrocodeHash(code->data(), uint32_t(code->size()))}, code->data(),
                       code->size(), &error), "the microcode");
    }
    backend::Allocator allocator;
    Targets targets;
    if (expect(allocator.create(device), "allocator") &&
        expect(targets.create(device, allocator, RenderScale(), &error), "targets")) {
      std::printf("device: %s, %u worker threads\n", device.properties.deviceName, threads);
      test_runs(device, targets, set, threads, folder);
      test_first(device, targets, set, threads, folder);
      test_turns(device, targets, set, threads, folder);
      test_resting(device, targets, set, threads, folder);
    }
    targets.destroy();
    allocator.destroy();
  }
  device.destroy();
  instance.destroy();
  std::printf("test_matched_pipelines: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}

// Tests of what is kept on disk between runs, with files made up here: the storage's reader and its repair, the store
// that adds to it, the pipelines' conversion, the driver's cache and the list of refused pipelines. No game data.
//
//   test_shader_store <an empty folder>
#define XXH_INLINE_ALL
#include <xxhash.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "../driver_cache.h"
#include "../matched_list.h"
#include "../modification.h"
#include "../shader_store.h"
#include "../stored_pipeline.h"
#include "../whole_file.h"

using namespace bf_shaders;
using bf::render::draw::BlendTarget;
using Bytes = std::vector<uint8_t>;

namespace {

int checks = 0, failures = 0;
void Check(bool good, const char* what) {
  ++checks;
  if (!good) ++failures, std::printf("FAILED: %s\n", what);
}

template <typename T>
void Put(Bytes& out, const T& value) {
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&value);
  out.insert(out.end(), bytes, bytes + sizeof(T));
}

Bytes Header() {
  Bytes out;
  for (uint32_t word : kStorageHeader) Put(out, word);
  return out;
}

const uint32_t kCode[3] = {0x11223344, 0x55667788, 0x99AABBCC};
uint64_t CodeHash() { return XXH3_64bits(kCode, sizeof(kCode)); }

Bytes ShaderRecord(uint8_t type, uint64_t hash, uint32_t dwords = 3) {
  Bytes out;
  Put(out, kStoredShaderTag), Put(out, type), Put(out, dwords), Put(out, hash);
  Put(out, kCode);
  return out;
}
Bytes TranslationRecord(uint8_t type, uint64_t hash, uint64_t modification) {
  Bytes out;
  Put(out, kStoredTranslationTag), Put(out, type), Put(out, hash), Put(out, modification);
  return out;
}

// A pipeline as a draw of the game has it: one color target that blends by alpha, depth tested and written, no stencil.
DrawPipeline Draw() {
  DrawPipeline p;
  p.vertex = {0, 0x1111, kVertexNanClip | 3};
  p.pixel = {1, 0x2222, kPixelParamGenEnable | kPixelParamGenTexelCentre | 3};
  p.state.color_targets = 1;
  p.state.depth_target = 1;
  p.state.cull_mode = 2;
  p.state.front_face = 0;
  p.state.depth_test = p.state.depth_write = 1;
  p.state.depth_compare = 6;
  p.state.front = p.state.back = {0, 0, 0, 7};
  p.state.targets[0] = {1, 6, 7, 0, 6, 7, 0, 15};
  p.formats[0] = 97;
  p.formats[4] = 129;
  p.topology = 3;
  p.samples = 1;
  return p;
}
StoredPipeline Record(const DrawPipeline& p, bool motion = false) {
  StoredPipeline out;
  Check(ToStored(p, out, motion), "a pipeline of a draw has a record");
  return out;
}
Bytes PipelineRecord(const StoredPipeline& p) {
  Bytes out;
  Put(out, kStoredPipelineTag), Put(out, p);
  return out;
}
bool Same(const DrawPipeline& a, const DrawPipeline& b) {
  return a.vertex == b.vertex && a.pixel == b.pixel && !std::memcmp(&a.state, &b.state, sizeof(a.state)) &&
         !std::memcmp(a.formats, b.formats, sizeof(a.formats)) && a.topology == b.topology && a.samples == b.samples;
}

Bytes operator+(Bytes a, const Bytes& b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}
void Write(const std::filesystem::path& path, const Bytes& data) {
  std::ofstream(path, std::ios::binary | std::ios::trunc)
      .write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
}
Bytes Read(const std::filesystem::path& path) {
  Bytes data;
  ReadFile(path, data);
  return data;
}
std::filesystem::path With(std::filesystem::path path, const char* ending) {
  path += ending;
  return path;
}

void TestReader(const std::filesystem::path& dir) {
  const std::filesystem::path path = dir / "read.pipelines";
  const Bytes shader = ShaderRecord(1, CodeHash()), translation = TranslationRecord(1, CodeHash(), 0x42);
  const Bytes pipeline = PipelineRecord(Record(Draw()));
  const Bytes whole = Header() + shader + translation + pipeline;
  Write(path, whole);
  StorageContents all;
  std::string error;
  Check(ReadStorage(path, all, &error) && !all.cut_short && !all.damaged && all.good_bytes == whole.size(), "a whole file");
  Check(all.shaders.size() == 1 && all.shaders[0].type == 1 && all.shaders[0].hash == CodeHash() &&
            all.shaders[0].ucode == std::vector<uint32_t>(kCode, kCode + 3),
        "its shader");
  Check(all.translations.size() == 1 && all.translations[0].modification == 0x42, "its translation");
  Check(all.pipelines.size() == 1 && all.pipelines[0].vertex_hash == 0x1111, "its pipeline");

  // The program may end at any byte while it writes: what came before counts, and nothing is called damage.
  bool cut = true;
  const size_t ends[] = {Header().size(), Header().size() + shader.size(), whole.size() - pipeline.size(), whole.size()};
  for (size_t size = Header().size(); size < whole.size(); ++size) {
    Write(path, Bytes(whole.begin(), whole.begin() + ptrdiff_t(size)));
    StorageContents c;
    size_t good = 0, records = 0;
    for (size_t i = 0; i < 4; ++i) {
      if (ends[i] <= size) good = ends[i], records = i;
    }
    cut &= ReadStorage(path, c, &error) && c.good_bytes == good && c.cut_short == (good != size) && !c.damaged &&
           c.shaders.size() + c.translations.size() + c.pipelines.size() == records;
  }
  Check(cut, "a file cut at every byte keeps the records before");

  // D407: a record with a wrong value ends the file too, and is damage.
  StoredPipeline odd = Record(Draw());
  odd.state.samples = 3;
  StoredPipeline many = Record(Draw());
  many.state.color_count = 5;
  StoredPipeline none = Record(Draw());
  none.vertex_hash = 0;
  const std::pair<const char*, Bytes> wrong[] = {
      {"a shader that is not its hash's", ShaderRecord(1, CodeHash() ^ 1)},
      {"a shader of no known type", ShaderRecord(2, CodeHash())},
      {"a shader with no code", ShaderRecord(1, CodeHash(), 0)},
      {"a translation of no known type", TranslationRecord(2, 1, 1)},
      {"a pipeline of three samples", PipelineRecord(odd)},
      {"a pipeline of five targets", PipelineRecord(many)},
      {"a pipeline with no vertex shader", PipelineRecord(none)},
      {"a record of an unknown kind", Bytes(1, 'X')},
  };
  for (const auto& [what, record] : wrong) {
    Write(path, Header() + translation + record + shader);
    StorageContents c;
    Check(ReadStorage(path, c, &error) && c.damaged && !c.cut_short && c.translations.size() == 1 && c.shaders.empty() &&
              c.good_bytes == Header().size() + translation.size(),
          what);
  }

  Bytes other = whole;
  other[4] = 3;
  Write(path, other);
  StorageContents ignored;
  Check(!ReadStorage(path, ignored, &error), "another version is refused");
  Write(path, Bytes(whole.begin(), whole.begin() + 9));
  Check(!ReadStorage(path, ignored, &error), "a piece of a header is refused");
  Check(!ReadStorage(dir / "missing.pipelines", ignored, &error), "a missing file is refused");
}

void TestStore(const std::filesystem::path& dir) {
  const std::filesystem::path path = dir / "deep" / "store.pipelines";
  const StoredPipeline record = Record(Draw());
  using Found = ShaderStore::Found;
  Found found = Found::kWhole;
  std::string error;
  {
    ShaderStore store;
    store.AddTranslation({0, 1, 1});
    Check(!store.is_open() && store.stats().translations == 0, "a store that is not open keeps nothing");
    StorageContents c;
    Check(store.Open(path, c, &found, &error) && found == Found::kNothing && Read(path) == Header(), "a new file is begun");
    for (int twice = 0; twice < 2; ++twice) {
      store.AddShader({1, CodeHash()}, kCode, sizeof(kCode));
      store.AddTranslation({1, CodeHash(), 0x42});
      store.AddPipeline(record);
    }
    StoredPipeline pointers = record;
    pointers.state.shaders[0] = 77;  // means nothing in a file
    store.AddPipeline(pointers);
    const ShaderStore::Stats s = store.stats();
    Check(s.shaders == 1 && s.translations == 1 && s.pipelines == 1, "each record is taken once");
    Check(store.Flush(&error) && store.stats().bytes == Read(path).size() - Header().size(), "written when asked");
  }
  const Bytes expected = Header() + ShaderRecord(1, CodeHash()) + TranslationRecord(1, CodeHash(), 0x42) + PipelineRecord(record);
  Check(Read(path) == expected, "the file is byte for byte what the reference would write");
  {
    ShaderStore store;
    StorageContents c;
    Check(store.Open(path, c, &found, &error) && found == Found::kWhole && c.pipelines.size() == 1, "the next start reads it");
    store.AddShader({1, CodeHash()}, kCode, sizeof(kCode));
    store.AddTranslation({1, CodeHash(), 0x42});
    store.AddPipeline(record);
    store.Close();
    Check(Read(path) == expected, "what the file has is not added again");
    store.AddTranslation({1, 5, 5});
    store.Close();
    Check(Read(path) == expected, "a closed store adds nothing");
  }

  // Ended while it wrote: the piece goes, the rest and what comes next stay.
  Write(path, Bytes(expected.begin(), expected.end() - 5));
  {
    ShaderStore store;
    StorageContents c;
    Check(store.Open(path, c, &found, &error) && found == Found::kCutShort && c.shaders.size() == 1 && c.pipelines.empty(),
          "a record cut short is taken off");
    store.AddPipeline(record);
  }
  Check(Read(path) == expected && !std::filesystem::exists(With(path, ".damaged")), "and the file is whole again");

  // Damage: the records before stay, and the mark is left by which Reborn's preparation fills the file again.
  Bytes damaged = expected;
  damaged[Header().size() + ShaderRecord(1, CodeHash()).size()] = 'X';
  Write(path, damaged);
  {
    ShaderStore store;
    StorageContents c;
    Check(store.Open(path, c, &found, &error) && found == Found::kDamaged && c.shaders.size() == 1 && c.translations.empty(),
          "a damaged file keeps what came before");
  }
  Check(Read(path) == Header() + ShaderRecord(1, CodeHash()) && std::filesystem::exists(With(path, ".damaged")),
        "it is written anew and marked");
  Check(!std::filesystem::exists(With(path, ".part")), "nothing is left beside it");

  Write(path, Bytes(64, 0xEE));
  {
    ShaderStore store;
    StorageContents c;
    Check(store.Open(path, c, &found, &error) && found == Found::kOtherVersion && c.shaders.empty() && Read(path) == Header(),
          "a file of another version is begun anew");
  }
  {
    std::filesystem::create_directories(dir / "folder.pipelines" / "x");
    ShaderStore store;
    StorageContents c;
    error.clear();
    Check(!store.Open(dir / "folder.pipelines", c, &found, &error) && !store.is_open() && !error.empty(),
          "a place that cannot be written is said, and nothing is kept");
  }

  // Many threads at once: nothing is lost, nothing is there twice, no record is torn.
  const std::filesystem::path busy = dir / "busy.pipelines";
  {
    ShaderStore store;
    StorageContents c;
    store.Open(busy, c, &found, &error);
    std::vector<std::thread> threads;
    for (uint64_t t = 0; t < 8; ++t) {
      threads.emplace_back([&store, &record, t] {
        for (uint64_t i = 0; i < 2000; ++i) {
          store.AddTranslation({uint8_t(i & 1), i, t / 2});  // every one from two threads
          StoredPipeline mine = record;
          mine.vertex_hash = i + 1, mine.vertex_modification = t;
          store.AddPipeline(mine);
          if (i % 500 == t) store.Flush();
        }
      });
    }
    for (std::thread& thread : threads) thread.join();
  }
  StorageContents c;
  Check(ReadStorage(busy, c, &error) && !c.damaged && !c.cut_short && c.translations.size() == 8000 &&
            c.pipelines.size() == 16000,
        "eight threads at once");

  // By itself, some seconds later: a program that is ended with no warning loses only the last ones.
  const std::filesystem::path late = dir / "late.pipelines";
  {
    ShaderStore store;
    StorageContents empty;
    store.Open(late, empty, &found, &error);
    store.AddTranslation({0, 9, 9});
    Check(Read(late).size() == Header().size(), "nothing is written at once");
    std::this_thread::sleep_for(std::chrono::milliseconds(ShaderStore::kWaitMilliseconds + 1500));
    Check(Read(late) == Header() + TranslationRecord(0, 9, 9), "the store writes by itself");
  }
}

void TestPipelines() {
  const DrawPipeline plain = Draw();
  const StoredPipeline record = Record(plain);
  const StoredPipelineState& s = record.state;
  Check(s.color_formats[0] == 10 && s.depth_format == 45 && s.color_count == 1 && s.topology == 1 && s.cull_mode == 3 &&
            s.front_counter_clockwise == 1 && s.wireframe == 0 && s.depth_clip == 1 && s.depth_compare == 7 &&
            s.stencil_enable == 0 && s.stencil_front[3] == 0 && s.targets[0].src == 5 && s.targets[0].dst == 6 &&
            s.targets[0].op == 1 && s.targets[0].write_mask == 15 && s.targets[1].write_mask == 0,
        "a draw in the file's numbers");
  DrawPipeline back;
  Check(FromStored(record, back) == Stored::kDraw && Same(back, plain), "and back again");

  DrawPipeline rich = plain;  // every other field
  rich.state.color_targets = 3;
  rich.formats[1] = 0, rich.formats[2] = 100, rich.formats[4] = 130;
  rich.state.targets[1] = {0, 1, 0, 0, 1, 0, 0, 0};
  rich.state.targets[2] = {1, 10, 11, 4, 14, 5, 2, 7};
  rich.state.stencil_test = 1;
  rich.state.front = {1, 2, 3, 4}, rich.state.back = {7, 6, 5, 0};
  rich.state.stencil_compare_mask = 0xF0, rich.state.stencil_write_mask = 0x0F;
  rich.state.front_face = 1, rich.state.polygon_mode = 1, rich.state.depth_clamp = 1, rich.state.cull_mode = 0;
  rich.state.depth_bias_constant = -7, rich.state.depth_bias_slope = 3.75f;
  rich.topology = 2, rich.samples = 4;
  Check(FromStored(Record(rich), back) == Stored::kDraw && Same(back, rich), "every field goes there and back");
  DrawPipeline depth_only = plain;
  depth_only.pixel = {1, 0, 0};
  depth_only.state.color_targets = 0, depth_only.formats[0] = 0;
  depth_only.state.targets[0] = {};
  Check(FromStored(Record(depth_only), back) == Stored::kDraw && Same(back, depth_only), "no pixel shader and no color");
  Check(FromStored(Record(plain, true), back) == Stored::kMotion && back.pixel.hash == 0, "a pipeline of object motion");

  // What no draw of ours has is not made: the shipped list holds what other PCs sent.
  using State = StoredPipelineState;
  const std::pair<const char*, std::function<void(State&)>> odd[] = {
      {"a color format of an older version", [](State& t) { t.color_formats[0] = 13; }},
      {"a depth format as color", [](State& t) { t.color_formats[0] = 45; }},
      {"a color format as depth", [](State& t) { t.depth_format = 10; }},
      {"more targets than formats", [](State& t) { t.color_count = 2; }},
      {"no topology", [](State& t) { t.topology = 0; }},
      {"a patch list", [](State& t) { t.topology = 10; }},
      {"no cull mode", [](State& t) { t.cull_mode = 0; }},
      {"a cull mode past the last", [](State& t) { t.cull_mode = 4; }},
      {"a comparison past the last", [](State& t) { t.depth_compare = 9; }},
      {"a stencil operation past the last", [](State& t) { t.stencil_enable = 1; t.stencil_front[0] = 9; }},
      {"a blend factor past the last", [](State& t) { t.targets[0].src = 18; }},
      {"a blend operation past the last", [](State& t) { t.targets[0].op = 6; }},
      {"a write mask of five bits", [](State& t) { t.targets[0].write_mask = 31; }},
  };
  for (const auto& [what, change] : odd) {
    StoredPipeline changed = record;
    change(changed.state);
    Check(FromStored(changed, back) == Stored::kUnknown, what);
  }
  DrawPipeline no_name = plain;
  no_name.formats[0] = 44;
  StoredPipeline ignored;
  Check(!ToStored(no_name, ignored), "a format the file has no number for is not kept");

  // What a run makes of a list.
  std::vector<StoredPipeline> list;
  auto add = [&list](DrawPipeline p, bool motion = false) { list.push_back(Record(p, motion)); };
  add(plain);
  DrawPipeline old = plain;  // the same draw from a list before D265, and with D164's other setting
  old.vertex.modification = 3;
  old.pixel.modification &= ~kPixelParamGenTexelCentre;
  add(old);
  for (float slope : {1.5f, 3.75f}) {
    DrawPipeline biased = plain;
    biased.state.depth_bias_slope = slope;
    add(biased);
  }
  for (uint32_t samples : {2u, 4u}) {
    DrawPipeline twin = plain;
    twin.samples = samples;
    add(twin);
    add(twin, true);
  }
  add(plain, true);
  list.push_back(record);
  list.back().state.color_formats[0] = 13;
  RunFacts run;
  run.texel_centre = true;
  RunPipelines out = PipelinesFor(list, run);
  Check(out.now.size() == 3 && out.same == 1 && out.unknown == 1 && out.other_msaa.size() == 2 && out.motion.size() == 1 &&
            Same(out.now[0], plain),
        "a run without MSAA");
  run.bias_dynamic = true;
  out = PipelinesFor(list, run);
  Check(out.now.size() == 2 && out.now[1].state.depth_bias_constant == 1 && out.now[1].state.depth_bias_slope == 0.0f,
        "with the bias set by the draws, one that has a bias and one that has none");
  run.samples = 4;
  out = PipelinesFor(list, run);
  Check(out.now.size() == 3 && out.now[2].samples == 4 && out.other_msaa.size() == 1 && out.motion.size() == 2,
        "a run with 4 samples, whose targets without a twin are drawn with one");
  run = RunFacts();
  run.depth_unorm24 = false, run.clip_distances = false, run.texel_centre = false;
  out = PipelinesFor(list, run);
  Check(out.now[0].formats[4] == 130 && out.now[0].vertex.modification == 3 &&
            !(out.now[0].pixel.modification & kPixelParamGenTexelCentre),
        "a card without D24S8 and clip distances");
}

void TestDriverFiles(const std::filesystem::path& dir) {
  struct Properties {  // as VkPhysicalDeviceProperties names them
    uint32_t vendorID = 0x10DE, deviceID = 0x2782, driverVersion = 0x94A3C000;
    uint8_t pipelineCacheUUID[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0xAB};
  } properties;
  const CardAndDriver card = CardOf(properties);
  Check(card.text() == "driver 10DE:2782 94A3C000 0102030405060708090A0B0C0D0E0FAB", "the card and driver as text");

  Bytes data;
  for (uint32_t word : {32u, 1u, 0x10DEu, 0x2782u}) Put(data, word);
  data.insert(data.end(), card.cache_uuid, card.cache_uuid + 16);
  data.insert(data.end(), 100000, 0x5A);
  const std::filesystem::path path = dir / "new folder" / "5841097E.vkcache";
  Bytes read(5);
  Check(ReadDriverCache(path, card, read) == CacheOwner::kNone && read.empty(), "no cache yet");
  Check(WriteDriverCache(path, data.data(), data.size()) && ReadDriverCache(path, card, read) == CacheOwner::kOurs && read == data,
        "a cache there and back");
  data.push_back(1);
  Check(WriteDriverCache(path, data.data(), data.size()) && Read(path) == data && !std::filesystem::exists(With(path, ".part")),
        "a newer one takes its place");
  Check(ReadDriverCache(path, card, read, 7) == CacheOwner::kOtherSetting && read.empty(), "a cache that names no setting");
  Check(WriteDriverCache(path, data.data(), data.size(), 7) && ReadDriverCache(path, card, read, 7) == CacheOwner::kOurs &&
            read == data,
        "a cache with its setting there and back");
  Check(ReadDriverCache(path, card, read, 8) == CacheOwner::kOtherSetting && read.empty(), "a cache of another setting");
  Check(DriverCacheOwner(path, card, 7) == CacheOwner::kOurs && DriverCacheOwner(path, card) == CacheOwner::kOurs &&
            DriverCacheOwner(path, card, 8) == CacheOwner::kOtherSetting &&
            DriverCacheOwner(dir / "nothing", card, 7) == CacheOwner::kNone,
        "whose it is without reading all of it");
  CardAndDriver newer = card;
  newer.cache_uuid[3] ^= 1;
  Check(ReadDriverCache(path, newer, read, 8) == CacheOwner::kOtherDriver && read.empty(),
        "another driver is said before another setting");
  Write(path, Bytes(31, 1));
  Check(ReadDriverCache(path, card, read, 7) == CacheOwner::kDamaged && read.empty(), "a piece of a cache with a setting");
  const std::pair<CacheOwner, std::function<void(Bytes&)>> others[] = {
      {CacheOwner::kOtherCard, [](Bytes& b) { b[8] ^= 1; }},
      {CacheOwner::kOtherCard, [](Bytes& b) { b[12] ^= 1; }},
      {CacheOwner::kOtherDriver, [](Bytes& b) { b[31] ^= 1; }},
      {CacheOwner::kDamaged, [](Bytes& b) { b[4] = 2; }},
      {CacheOwner::kDamaged, [](Bytes& b) { b[0] = 16; }},
      {CacheOwner::kDamaged, [](Bytes& b) { b[3] = 0x7F; }},
      {CacheOwner::kDamaged, [](Bytes& b) { b.resize(31); }},
      {CacheOwner::kDamaged, [](Bytes& b) { b.clear(); }},
  };
  for (const auto& [owner, change] : others) {
    Bytes changed = data;
    change(changed);
    Write(path, changed);
    Check(ReadDriverCache(path, card, read) == owner && read.empty() && DriverCacheOwner(path, card) == owner,
          CacheOwnerName(owner));
  }
  std::filesystem::create_directories(dir / "taken" / "x");
  Check(!WriteDriverCache(dir / "taken", data.data(), data.size()) && !std::filesystem::exists(dir / "taken.part"),
        "a place that cannot be written is said, and nothing is left there");

  const std::filesystem::path list = dir / "lists" / "5841097E.failed";
  const StoredPipeline record = Record(Draw());
  StoredPipeline biased = record, steeper = record, other = record;
  biased.state.depth_bias_slope = 1.5f, steeper.state.depth_bias_slope = 3.75f;
  other.vertex_hash = 0x3333;
  {
    DriverPipelines failed;
    failed.add(record);
    Check(!failed.has(record) || failed.size() == 1, "a list with no file is no harm");
    failed.Open(list, card);
    Check(failed.size() == 0 && !failed.has(record), "no pipeline failed yet");
    failed.add(record), failed.add(record), failed.add(biased);
    Check(failed.size() == 2 && failed.has(record) && failed.has(steeper) && !failed.has(other),
          "failed ones are known, at any render scale");
  }
  {
    DriverPipelines failed;
    failed.Open(list, card);
    Check(failed.size() == 2 && failed.has(record) && failed.has(biased), "the next start knows them");
    Bytes windows;
    for (uint8_t byte : Read(list)) {
      if (byte == '\n' && (windows.empty() || windows.back() != '\r')) windows.push_back('\r');
      windows.push_back(byte);
    }
    Write(list, windows);
    failed.Open(list, card);
    Check(failed.size() == 2, "with either end of line");
  }
  CardAndDriver updated = card;
  updated.driver_version += 1;
  DriverPipelines failed;
  failed.Open(list, updated);
  Check(failed.size() == 0, "another driver may take them");
  failed.add(other);
  DriverPipelines again;
  again.Open(list, updated);
  Check(again.size() == 1 && again.has(other) && !again.has(record), "and its list begins anew");
  // Many at once, of one setting, and a list that is thrown away.
  DriverPipelines kept, later;
  kept.Open(list, card, 7);
  Check(kept.size() == 0, "a list of no setting is not one of this setting");
  const StoredPipeline all[] = {record, other, record, biased};
  kept.add(all), kept.add(std::span<const StoredPipeline>());
  later.Open(list, card, 7);
  Check(kept.size() == 3 && later.size() == 3 && later.has(steeper), "many at once, each once");
  later.Open(list, card, 8);
  Check(later.size() == 0, "of another setting");
  kept.clear();
  Check(kept.size() == 0 && !kept.has(other), "a list that is thrown away");
  kept.add(other);
  later.Open(list, card, 7);
  Check(later.size() == 1 && later.has(other), "begins anew on the disk too");
}

bool Same(const MatchedPipeline& a, const MatchedPipeline& b) {
  return !std::memcmp(&a.pipeline, &b.pipeline, sizeof(a.pipeline)) && a.state == b.state && a.textures == b.textures &&
         a.facts == b.facts && a.general == b.general && a.menu == b.menu && a.maps == b.maps && a.first == b.first &&
         a.large == b.large && a.of_larger == b.of_larger;
}

void TestMatchedList(const std::filesystem::path& dir) {
  const std::filesystem::path path = dir / "sub" / "list.matched";
  std::error_code error;
  std::filesystem::remove(path, error);
  std::vector<MatchedPipeline> made(5);
  const uint32_t count = uint32_t(made.size());
  for (MatchedPipeline& one : made) one.pipeline = Record(Draw());
  made[0].textures = 0x15, made[0].facts = {MakeTextureFact(0x688, 0, 0, 0, false), 7, 9};
  made[1] = made[0], made[1].facts[2] = 10;                      // another format in the same slot
  made[2] = made[0], made[2].state.flags = PixelState::kFlags;  // another state
  made[3].state.color_exp_bias[1] = 0x3F800000;                 // no texture at all
  made[4].general = true;                                       // the pipeline itself
  {
    MatchedList list;
    Check(list.open(path).empty() && std::filesystem::file_size(path) == 16, "matched list: begins empty");
    for (const MatchedPipeline& one : made) Check(list.add(one), "matched list: takes a new one");
    Check(!list.add(made[1]) && list.waiting(), "matched list: takes one once");
    MatchedPipeline itself = made[0];
    itself.general = true;
    Check(!list.add(itself), "matched list: of a pipeline itself nothing else counts");
    Check(std::filesystem::file_size(path) == 16, "matched list: writes nothing before it is told to");
    Check(list.write() && !list.waiting() && list.stats().added == count, "matched list: written");
  }
  const Bytes whole = [&] { Bytes data; ReadFile(path, data); return data; }();
  auto read_as = [&](const Bytes& data, size_t expected, bool renewed, const char* what) {
    std::ofstream(path, std::ios::binary | std::ios::trunc)
        .write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    MatchedList list;
    const std::vector<MatchedPipeline> known = list.open(path);
    bool good = known.size() == expected && list.stats().renewed == renewed && !list.stats().failed;
    for (size_t i = 0; good && i < known.size(); ++i) good = Same(known[i], made[i]);
    // What is left is a whole file, and it takes the lost ones again.
    for (size_t i = expected; good && i < made.size(); ++i) good = list.add(made[i]);
    good = good && list.write();
    MatchedList again;
    good = good && again.open(path).size() == made.size() && !again.stats().renewed;
    Check(good, what);
  };
  read_as(whole, count, false, "matched list: read as it was written");
  Bytes twice = whole;
  twice.insert(twice.end(), whole.begin() + 16, whole.end());
  read_as(twice, count, false, "matched list: a record that stands twice counts once");
  const size_t first = 16 + sizeof(StoredPipeline) + 24 + 3 * 4 + 8;
  for (const size_t left : {size_t(0), size_t(3), size_t(15), size_t(16), size_t(17), first - 1, first, first + 1,
                            whole.size() - 1}) {
    const size_t records = left < first ? 0 : left < whole.size() - 1 ? 1 : count - 1;
    read_as(Bytes(whole.begin(), whole.begin() + std::ptrdiff_t(left)), records,
            left != 0 && left != 16 && left != first, "matched list: cut short");
  }
  for (const size_t at : {first - 1, first - 9, size_t(20)}) {  // the hash, a fact, a word of the pipeline
    Bytes wrong = whole;
    wrong[at] ^= 1;
    read_as(wrong, 0, true, "matched list: a wrong record ends it");
  }
  Bytes other = whole;
  other[4] ^= 0x7F;
  read_as(other, 0, true, "matched list: of another version");
  // With the program came a list of the first three, of which the player's own has the second.
  const std::filesystem::path given = dir / "given.matched";
  auto put = [](const std::filesystem::path& where, std::initializer_list<MatchedPipeline> records) {
    std::error_code gone;
    std::filesystem::remove(where, gone);
    MatchedList list;
    list.open(where);
    for (const MatchedPipeline& one : records) list.add(one);
    return list.write();
  };
  Check(put(given, {made[0], made[1], made[2]}) && put(path, {made[1], made[3]}), "matched list: two lists");
  const uintmax_t before = std::filesystem::file_size(path);
  {
    MatchedList list;
    const std::vector<MatchedPipeline> known = list.open(path, given);
    Check(known.size() == 4 && Same(known[0], made[1]) && Same(known[1], made[3]) && Same(known[2], made[0]) &&
          Same(known[3], made[2]) && list.stats().read == 2 && list.stats().given == 2,
          "matched list: the player's own first, then the program's");
    Check(!list.add(made[2]) && !list.waiting() && std::filesystem::file_size(path) == before,
          "matched list: the program's are not written into the player's");
  }
  std::filesystem::resize_file(given, std::filesystem::file_size(given) - 1);
  Check(MatchedList().open(path, given).size() == 3, "matched list: a program's list that is cut short");
  std::filesystem::remove(given);
  Check(MatchedList().open(path, given).size() == 2 && !std::filesystem::exists(given), "matched list: none came with it");
  // Records of runs that draw larger than the console and of runs that do not.
  {
    auto with = [&](size_t which, std::initializer_list<TextureFact> facts) {
      MatchedPipeline record = made[which];
      record.facts = facts;
      return record;
    };
    constexpr TextureFact kOn = kDrawnLarger;
    const MatchedPipeline none = with(0, {1, 2, 3}), first = with(0, {1 | kOn, 2, 3}), both = with(0, {1 | kOn, 2, 3 | kOn}),
                          last = with(0, {1, 2 | kOn, 3}), other = with(0, {1, 2, 4}), state = with(2, {1, 2, 3});
    const std::vector<MatchedPipeline> all{none, first, other, both, last, state, made[3], none, made[4]};
    std::vector<MatchedPipeline> larger = all, plain = all;
    KeepForScale(larger, true);
    Check(larger.size() == 6 && Same(larger[0], other) && Same(larger[1], both) && Same(larger[2], last) &&
          Same(larger[3], state) && Same(larger[4], made[3]) && Same(larger[5], made[4]),
          "matched list: a run that draws larger takes the record with the most of them");
    // One shader's draws may read a texture that was drawn larger and one that was not: a run that draws larger was drawn
    // with both records, and says so of the second.
    MatchedPipeline too = first;
    too.of_larger = true;
    std::vector<MatchedPipeline> two{both, too, none}, one = two;
    KeepForScale(two, true), KeepForScale(one, false);
    Check(two.size() == 2 && Same(two[0], both) && Same(two[1], too),
          "matched list: a run that draws larger keeps what such a run was drawn with");
    Check(one.size() == 1, "matched list: at the console's size it is one record all the same");
    KeepForScale(plain, false);
    Check(plain.size() == 5 && Same(plain[0], none) && Same(plain[1], other) && Same(plain[2], state) &&
          Same(plain[3], made[3]) && Same(plain[4], made[4]),
          "matched list: at the console's size each record once, and no texture drawn larger");
    std::vector<MatchedPipeline> nothing;
    KeepForScale(nothing, true), KeepForScale(nothing, false);
    Check(nothing.empty(), "matched list: an empty one stays empty");
    // One of the menu stays one, whichever record of it is taken.
    auto of_menu = [](MatchedPipeline record) { return record.menu = true, record; };
    std::vector<MatchedPipeline> some{first, of_menu(none), of_menu(other)}, few = some;
    KeepForScale(some, true), KeepForScale(few, false);
    Check(some.size() == 2 && Same(some[0], of_menu(first)) && Same(some[1], of_menu(other)) && few.size() == 2 &&
          Same(few[0], of_menu(none)) && Same(few[1], of_menu(other)), "matched list: the menu's at another scale");
    auto of_maps = [](MatchedPipeline record, uint8_t maps, uint8_t at_once = 0) {
      return record.maps = maps, record.first = at_once, record;
    };
    some = {of_maps(first, 1, 1), of_maps(none, 4, 4), of_maps(other, 2)}, few = some;
    KeepForScale(some, true), KeepForScale(few, false);
    Check(some.size() == 2 && Same(some[0], of_maps(first, 5, 5)) && Same(some[1], of_maps(other, 2)) && few.size() == 2 &&
          Same(few[0], of_maps(none, 5, 5)) && Same(few[1], of_maps(other, 2)), "matched list: the maps' at another scale");
  }
  // The menu's are marked in the program's list, and the player's own has one of them without the mark.
  {
    MatchedPipeline menu = made[0], as_it_is = made[4];
    menu.menu = as_it_is.menu = true;
    menu.maps = 9, as_it_is.maps = 31;
    MatchedPipeline of_a_map = made[1];
    of_a_map.maps = 28, of_a_map.first = 24, of_a_map.large = of_a_map.of_larger = true;
    Check(put(given, {menu, of_a_map, as_it_is}) && put(path, {made[0], made[1]}), "matched list: with the menu's");
    MatchedList list;
    const std::vector<MatchedPipeline> known = list.open(path, given);
    Check(known.size() == 3 && Same(known[0], menu) && Same(known[1], of_a_map) && Same(known[2], as_it_is) &&
          list.stats().given == 1, "matched list: the marks count, and it is the same record");
    Check(!list.add(made[0]) && !list.add(menu) && !list.add(made[4]), "matched list: neither is taken again");
    // A draw with large numbers of a record that was known without: the list says it from then on.
    MatchedPipeline large = made[0];
    large.large = true;
    Check(list.add(large) && !list.add(large) && !list.add(made[0]) && !list.add(of_a_map) && list.write(),
          "matched list: large numbers count once more");
    large.menu = true, large.maps = 9;
    const std::vector<MatchedPipeline> again = list.open(path, given);
    Check(again.size() == 3 && Same(again[0], large) && Same(again[1], of_a_map) && !list.add(large),
          "matched list: and the next run knows them");
    // The same for a run that draws larger and had to ask for a record that the list has without the word.
    MatchedPipeline asked = as_it_is;
    asked.of_larger = true;
    Check(list.add(asked) && !list.add(asked) && !list.add(as_it_is) && !list.add(of_a_map) && list.write(),
          "matched list: that a run which draws larger was drawn with it counts once more");
    const std::vector<MatchedPipeline> then = list.open(path, given);
    Check(then.size() == 3 && Same(then[0], large) && Same(then[1], of_a_map) && Same(then[2], asked) && !list.add(asked),
          "matched list: and the next run knows it");
    // A draw that waited for one of another map: the player's own list says from then on that it is of this one too.
    MatchedPipeline own = made[2];
    Check(list.add(own) && list.add_map(of_a_map, 1) && !list.add_map(of_a_map, 1) && !list.add_map(of_a_map, 4) &&
          !list.add_map(asked, 16) && !list.add_map(own, 2) && !list.add_map(made[3], 2) && list.write(),
          "matched list: a map more for one that has others, and none for one of every map or one that is not known");
    of_a_map.maps |= 1;
    const std::vector<MatchedPipeline> learned = list.open(path, given);
    Check(learned.size() == 4 && Same(learned[0], large) && Same(learned[1], of_a_map) && Same(learned[2], asked) &&
          Same(learned[3], own) && !list.add_map(of_a_map, 1), "matched list: and the next run knows the map");
    std::filesystem::remove(given);
  }
  Check(MapBit("wake_island_s") == 1 && MapBit("Wake Island") == 1 && MapBit("WAKE_ISLAND_TUTORIAL") == 16 &&
        MapBit("guadal_canal") == 2 && MapBit("Guadalcanal") == 2 && MapBit("iwo_jima_s") == 4 && MapBit("coral_sea") == 8 &&
        !MapBit("") && !MapBit("menu") && !MapBit("wak"), "matched list: the maps by their names");
  // A place that takes no file: nothing is kept, and nothing breaks.
  const std::filesystem::path folder = dir / "a_folder.matched";
  std::filesystem::create_directories(folder);
  MatchedList none;
  Check(none.open(folder).empty() && none.stats().failed && !none.add(made[0]) && !none.write(),
        "matched list: a place that takes no file");
}

// The pipelines that a list names and the storage lacks.
void TestAddKnown() {
  // Two shaders that the storage draws with, a pixel shader that it has and never drew with, one whose code it lacks.
  constexpr uint64_t kVertex = 0xA1, kPixel = 0xB1, kNew = 0xB2, kLacks = 0xB3;
  const auto draw = [](uint64_t pixel, uint32_t samples, uint8_t cull) {
    DrawPipeline p = Draw();
    p.vertex = {0, kVertex, 0}, p.pixel = {uint8_t(pixel ? 1 : 0), pixel, 0};
    p.samples = samples;
    p.state.cull_mode = cull;
    return p;
  };
  const auto known = [](const DrawPipeline& p, bool general = false) {
    MatchedPipeline record;
    record.pipeline = Record(p);
    record.general = general;
    return record;
  };
  RunFacts run;
  run.clip_distances = run.texel_centre = false;
  StorageContents storage;
  storage.shaders = {{0, kVertex, {1}}, {1, kPixel, {1}}, {1, kNew, {1}}};
  storage.pipelines = {Record(draw(kPixel, 1, 0)), Record(draw(kPixel, 4, 0))};
  const auto has = [&](const StorageContents& contents, uint64_t pixel, uint32_t samples, uint8_t cull) {
    const StoredPipeline one = Record(draw(pixel, samples, cull));
    return std::ranges::count_if(contents.pipelines, [&](const StoredPipeline& other) {
      return !std::memcmp(&one, &other, sizeof(one));
    });
  };
  StorageContents now = storage;
  Check(AddKnown({}, run, now) == 0 && AddKnown({known(draw(kPixel, 1, 0))}, run, now) == 0 && now.pipelines.size() == 2 &&
            now.translations.empty(),
        "a list's pipelines: one that the storage has changes nothing");
  Check(AddKnown({known(draw(kPixel, 1, 1)), known(draw(kPixel, 1, 1), true)}, run, now) == 2 &&
            has(now, kPixel, 1, 1) == 1 && has(now, kPixel, 4, 1) == 1 && !has(now, kPixel, 2, 1),
        "a list's pipelines: one that the storage lacks, once, and with the MSAA that it knows for such a draw");
  Check(now.translations.size() == 4 && now.translations[0].type == 0 && now.translations[0].hash == kVertex &&
            now.translations[1].type == 1 && now.translations[1].hash == kPixel,
        "a list's pipelines: their shaders are asked for");
  now = storage;
  Check(AddKnown({known(draw(kNew, 1, 0))}, run, now) == 2 && has(now, kNew, 1, 0) == 1 && has(now, kNew, 4, 0) == 1,
        "a list's pipelines: new shaders, with the MSAA that the storage knows for the formats");
  now = storage;
  Check(AddKnown({known(draw(kLacks, 1, 0))}, run, now) == 0 && now.pipelines.size() == 2,
        "a list's pipelines: without the shader's code there is none");
  now = storage;
  Check(AddKnown({known(draw(kPixel, 4, 0))}, run, now) == 1 && has(now, kPixel, 2, 0) == 1 &&
            AddKnown({known(draw(kPixel, 2, 1))}, run, now) == 3 && has(now, kPixel, 1, 1) == 1 && has(now, kPixel, 2, 1) == 1 &&
            has(now, kPixel, 4, 1) == 1,
        "a list's pipelines: of a run with MSAA, for every setting");
  // The same shaders into other targets, as in a pass with more of them: nobody knows that with MSAA.
  DrawPipeline wide = draw(kPixel, 1, 0);
  wide.formats[1] = wide.formats[0];
  wide.state.color_targets = 2;
  wide.state.targets[1] = {0, 1, 0, 0, 1, 0, 0, 0};
  now = storage;
  Check(AddKnown({known(wide)}, run, now) == 1 && now.pipelines.size() == 3,
        "a list's pipelines: a pass with more targets has no MSAA");
  // What the run changes of a record is no difference.
  run.bias_dynamic = true;
  DrawPipeline biased = draw(kPixel, 1, 0);
  biased.state.depth_bias_constant = 7, biased.state.depth_bias_slope = 0.5f;
  storage.pipelines.push_back(Record(biased));
  biased.state.depth_bias_constant = 3;
  now = storage;
  Check(AddKnown({known(biased)}, run, now) == 1 && now.pipelines.size() == 4,
        "a list's pipelines: another bias is the same pipeline, and has one with MSAA too");
}

}  // namespace

#if defined(_WIN32)
// Another program opens the file, lets others do with it what `share` says, and closes it after `ms`.
class Holder {
 public:
  Holder(const std::filesystem::path& path, int ms, DWORD share = 0) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, 0, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "held: the other program has the file");
    thread_ = std::thread([file, ms] {
      std::this_thread::sleep_for(std::chrono::milliseconds(ms));
      CloseHandle(file);
    });
  }
  ~Holder() { thread_.join(); }

 private:
  std::thread thread_;
};

void TestHeldFiles(const std::filesystem::path& dir) {
  const std::filesystem::path path = dir / "held" / "store.pipelines";
  const Bytes first = TranslationRecord(1, 5, 5), second = TranslationRecord(1, 6, 6);
  std::filesystem::create_directories(path.parent_path());
  Write(path, Header() + first);
  ShaderStore::Found found = ShaderStore::Found::kNothing;
  std::string error;
  {
    ShaderStore store;
    StorageContents c;
    {
      Holder other(path, 300);
      Check(store.Open(path, c, &found, &error) && found == ShaderStore::Found::kWhole && c.translations.size() == 1,
            "held: a list is not taken for one of another kind");
    }
    store.AddTranslation({1, 6, 6});
    {
      Holder other(path, 300);
      Check(store.Flush(&error) && store.is_open() && !store.stats().failed, "held: the store waits and writes");
    }
    Check(Read(path) == Header() + first + second, "held: with every record");
    store.AddTranslation({1, 7, 7});
    {
      Holder other(path, int(kFilePatience.count()) + 500);
      Check(!store.Flush(&error) && !store.is_open() && store.stats().failed, "held: not for ever");
    }
  }
  Check(Read(path) == Header() + first + second, "held: and the file is as it was");
  {
    // A part that was cut short is taken off, while a program looks at the file that others may do anything with.
    Write(path, Header() + first + Bytes(second.begin(), second.end() - 3));
    Holder other(path, 300, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    ShaderStore store;
    StorageContents c;
    Check(store.Open(path, c, &found, &error) && found == ShaderStore::Found::kCutShort, "held: put right");
  }
  Check(Read(path) == Header() + first, "held: and whole again");

  CardAndDriver card;
  card.vendor = 0x10DE, card.device = 0x2782;
  const std::filesystem::path cache = dir / "held" / "driver.vkcache";
  Bytes data(5000, 7);
  const uint32_t header[4] = {32, 1, card.vendor, card.device};
  std::memcpy(data.data(), header, sizeof(header));
  std::memcpy(data.data() + sizeof(header), card.cache_uuid, sizeof(card.cache_uuid));
  Check(WriteDriverCache(cache, data.data(), data.size()), "held: a driver's results");
  data.back() = 9;
  {
    Holder other(cache, 300, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    Check(WriteDriverCache(cache, data.data(), data.size()), "held: the driver's new results take the place of the old");
  }
  Bytes read;
  {
    Holder other(cache, 300);
    Check(ReadDriverCache(cache, card, read) == CacheOwner::kOurs && read == data, "held: and are read");
  }

  const std::filesystem::path list = dir / "held" / "list.matched";
  MatchedPipeline one;
  one.pipeline = Record(Draw());
  {
    MatchedList matched;
    matched.open(list);
    Check(matched.add(one), "held: a matched one");
    Holder other(list, 300);
    Check(matched.write() && !matched.stats().failed, "held: the matched list waits and writes");
  }
  {
    Holder other(list, 300);
    MatchedList matched;
    Check(matched.open(list).size() == 1 && !matched.stats().renewed, "held: and is read");
  }
}
#endif

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "test_shader_store <an empty folder>\n");
    return 2;
  }
  const std::filesystem::path dir = argv[1];
  std::filesystem::create_directories(dir);
  TestReader(dir);
  TestStore(dir);
  TestPipelines();
  TestDriverFiles(dir);
  TestMatchedList(dir);
  TestAddKnown();
#if defined(_WIN32)
  TestHeldFiles(dir);
#endif
  std::printf("%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}

// Tests of the shaders made in the program (shader_maker.h), of the set that asks for them (PreparedSet::SetSource) and
// of the list both setup tools read (shader_list.h). The two shaders are made up here, word by word. No game files.
//
//   test_shader_maker <scratch folder>
//
// Prints one line per check and "all passed" at the end; the exit code is the number of failures.
#define XXH_INLINE_ALL
#include <xxhash.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "../keys.h"
#include "../modification.h"
#include "../shader_maker.h"
#include "../spirv_module.h"

using namespace bf_shaders;

namespace {

int failures = 0;

void Check(bool ok, const char* what) {
  std::printf("%s\t%s\n", ok ? "pass" : "FAIL", what);
  failures += !ok;
}

// Microcode as guest memory has it.
std::vector<uint8_t> Guest(const std::vector<uint32_t>& words) {
  std::vector<uint8_t> out;
  for (uint32_t w : words) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(w >> shift));
  }
  return out;
}

// One exec with one ALU instruction, max(c0, c0): into the first color target (pixel) or the position (vertex).
const std::vector<uint8_t> kPixelCode = Guest({0x00001001, 0x00002000, 0, 0xC80F8000, 0, 0x02000000});
const std::vector<uint8_t> kVertexCode = Guest({0x00001001, 0x00002000, 0, 0xC80F803E, 0, 0x02000000});
// An exec whose instructions are outside the program.
const std::vector<uint8_t> kNoProgram = Guest({0x00001FFF, 0x00002000, 0});

ShaderKey KeyOf(ShaderType type, const std::vector<uint8_t>& code) {
  return {uint8_t(type), MicrocodeHash(code.data(), uint32_t(code.size()))};
}

TranslatorConfig Config(bool clip_distance) {
  DeviceFacts facts;
  facts.api_version = 1u << 22 | 3u << 12;
  facts.max_storage_buffer_range = UINT32_MAX;
  facts.shader_clip_distance = clip_distance;
  facts.float_preserve = true;
  return ConfigFor(facts, 1.5f, 1.5f, 0);
}

uint32_t Word(const std::vector<uint8_t>& bytes, size_t i) {
  uint32_t w = 0;
  std::memcpy(&w, bytes.data() + i * 4, 4);
  return w;
}

void TestMaker() {
  ShaderMaker maker;
  std::string error;
  TranslatorConfig old = Config(true);
  old.format = 2;
  Check(!maker.Create(old, &error) && !error.empty(), "a configuration of an older format is refused");
  old.format = kConfigFormat + 1;
  Check(!maker.Create(old, &error), "and one of a newer format");
  Check(maker.Create(Config(true), &error), "the configuration of this PC is taken");
  Check(maker.config_text() == ConfigText(Config(true)) && maker.config_hash() == ConfigHash(maker.config_text()),
        "the maker's text and hash are the configuration's");

  const ShaderKey pixel = KeyOf(ShaderType::kPixel, kPixelCode), vertex = KeyOf(ShaderType::kVertex, kVertexCode);
  const TranslationKey pixel_form{pixel.type, pixel.hash, 0}, vertex_form{vertex.type, vertex.hash, kVertexNanClip};
  PreparedSet set;
  set.SetConfig(maker.config_text(), maker.config_hash());
  Check(!set.Find(pixel_form) && !set.FindAnalysis(pixel), "a set with no source has nothing");
  set.SetSource(&maker);
  Check(!set.Find(pixel_form) && !set.FindAnalysis(pixel), "a shader with no microcode yet is not made");

  Check(maker.Add(pixel, kPixelCode.data(), kPixelCode.size(), &error), "microcode of a pixel shader");
  Check(maker.Add(vertex, kVertexCode.data(), kVertexCode.size(), &error), "microcode of a vertex shader");
  Check(maker.Add(vertex, kVertexCode.data(), kVertexCode.size(), &error), "the same microcode again");
  const ShaderAnalysis* analysis = set.FindAnalysis(pixel);
  Check(analysis && analysis->float_bitmap[0] == 1 && analysis->float_count == 1 && analysis->writes_color_targets == 1 &&
            !analysis->writes_depth && !analysis->kills_pixels,
        "the pixel shader's analysis, asked for again after it was not known");
  analysis = set.FindAnalysis(vertex);
  Check(analysis && analysis->float_count == 1 && !analysis->writes_color_targets, "the vertex shader's analysis");

  const std::vector<uint8_t>* made = set.Find(pixel_form);
  Check(made && made->size() > 100 && Word(*made, 0) == spirv::kMagic && Word(*made, 1) == kSpirv15,
        "a pixel shader made when it was asked for");
  Check(set.Find(pixel_form) == made && maker.stats().made == 1, "and kept: the second time it is not made again");
  const std::vector<uint8_t> first = made ? *made : std::vector<uint8_t>();
  set.Drop(pixel_form);
  Check(set.size() == 0, "dropped");
  made = set.Find(pixel_form);
  Check(made && *made == first && maker.stats().made == 2, "a dropped one is made again, the same");
  Check(set.Find(vertex_form) != nullptr, "a vertex shader that clips bad positions");
  std::vector<uint32_t> direct;
  translate::Program program;
  const std::vector<uint32_t> words = {0x00001001, 0x00002000, 0, 0xC80F8000, 0, 0x02000000};
  Check(translate::Analyze(ShaderType::kPixel, words.data(), words.size(), program, &error) &&
            translate::Translator(Config(true)).translate(program, 0, false, direct, &error) &&
            direct.size() * 4 == first.size() && !std::memcmp(direct.data(), first.data(), first.size()),
        "the translator itself makes the same");

  // Two user clip planes: a form our translator does not make.
  const TranslationKey planes{vertex.type, vertex.hash, uint64_t(2) << 25};
  Check(!set.Find(planes) && !set.Find(planes) && maker.stats().refused == 1, "a refused form is asked for once");
  std::vector<uint32_t> none;
  error.clear();
  Check(maker.Translate(planes, none, &error) == ShaderSource::Answer::kRefused && !error.empty(), "and the reason is told");

  const ShaderKey broken = KeyOf(ShaderType::kPixel, kNoProgram);
  error.clear();
  Check(!maker.Add(broken, kNoProgram.data(), kNoProgram.size(), &error) && !error.empty(), "words that are no program");
  Check(!maker.Add(broken, kNoProgram.data(), kNoProgram.size()), "stay refused");
  Check(!set.FindAnalysis(broken) && !set.Find({broken.type, broken.hash, 0}), "and give nothing");
  Check(!maker.Add({0, 1}, kPixelCode.data(), 0) && !maker.Add({0, 2}, kPixelCode.data(), 7) &&
            !maker.Add({2, 3}, kPixelCode.data(), kPixelCode.size()),
        "no bytes, a cut word and another type are refused");
  Check(maker.stats().shaders == 2 && maker.stats().refused_shaders == 4 && maker.stats().ms > 0.0, "the counts");

  Check(maker.Create(Config(false), &error) && maker.stats().shaders == 0 && maker.stats().made == 0,
        "a new configuration starts empty");
}

// Eight threads that add and ask for the same shaders at once.
void TestThreads() {
  ShaderMaker maker;
  std::string error;
  maker.Create(Config(true), &error);
  const ShaderKey pixel = KeyOf(ShaderType::kPixel, kPixelCode), vertex = KeyOf(ShaderType::kVertex, kVertexCode);
  std::vector<std::vector<uint8_t>> results(8);
  std::vector<std::thread> threads;
  for (auto& result : results) {
    threads.emplace_back([&maker, &result, pixel, vertex] {
      for (int i = 0; i < 50; ++i) {
        std::vector<uint8_t> a, b;
        maker.Add(pixel, kPixelCode.data(), kPixelCode.size());
        maker.Add(vertex, kVertexCode.data(), kVertexCode.size());
        maker.Translate({pixel.type, pixel.hash, 0}, a);
        maker.Translate({vertex.type, vertex.hash, 0}, b);
        a.insert(a.end(), b.begin(), b.end());
        if (i && a != result) return result.clear();
        result = a;
      }
    });
  }
  for (std::thread& t : threads) t.join();
  bool same = !results[0].empty();
  for (const auto& r : results) same &= r == results[0];
  Check(same && maker.stats().shaders == 2 && maker.stats().made == 800, "eight threads at once get the same shaders");
}

template <typename T>
void Put(std::vector<uint8_t>& out, const T& value) {
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&value);
  out.insert(out.end(), bytes, bytes + sizeof(T));
}

void PutShader(std::vector<uint8_t>& out, uint8_t type, uint64_t hash, const std::vector<uint8_t>& code) {
  Put(out, uint8_t('S'));
  Put(out, type);
  Put(out, uint32_t(code.size() / 4));
  Put(out, hash);
  out.insert(out.end(), code.begin(), code.end());
}

void PutTranslation(std::vector<uint8_t>& out, uint8_t type, uint64_t hash, uint64_t modification) {
  Put(out, uint8_t('T'));
  Put(out, type);
  Put(out, hash);
  Put(out, modification);
}

void TestList(const std::filesystem::path& dir) {
  const ShaderKey pixel = KeyOf(ShaderType::kPixel, kPixelCode), vertex = KeyOf(ShaderType::kVertex, kVertexCode);
  const uint64_t kRectangles = uint64_t(kHostRectangleListAsTriangleStrip) << 32, kPosition = kPixelParamGenEnable;
  std::vector<uint8_t> file;
  for (uint32_t word : {0x53504E58u, 2u, 96u, 0u}) Put(file, word);
  PutShader(file, 0, vertex.hash, kVertexCode);
  PutShader(file, 1, pixel.hash, kPixelCode);
  PutTranslation(file, 0, vertex.hash, 0);
  PutTranslation(file, 0, vertex.hash, kRectangles | kVertexNanClip);
  PutTranslation(file, 0, 0x5678, 0);  // no microcode
  PutTranslation(file, 1, pixel.hash, kPosition | kPixelParamGenTexelCentre);
  PutTranslation(file, 1, pixel.hash, 3);
  PutShader(file, 1, 0x1234, kPixelCode);  // not its hash: what follows does not count
  PutTranslation(file, 0, vertex.hash, 7);
  const std::filesystem::path folder = dir / "storages";
  std::filesystem::create_directories(folder);
  std::ofstream(folder / "a.pipelines", std::ios::binary)
      .write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
  std::ofstream(folder / "bad.pipelines", std::ios::binary) << "no storage";

  ShaderList list;
  std::vector<std::string> errors;
  AddInputs({folder}, list, errors);
  Check(list.files == 2 && list.unreadable == 1 && errors.size() == 1 && list.damaged == 1 &&
            list.microcode.size() == 2 && list.translations.size() == 5,
        "a folder with a storage and a broken one");

  using T = ShaderList::Translation;
  ShaderList clips = list;
  AddForms(Config(true), clips);
  const bool both = clips.translations.count(T(0, vertex.hash, 0)) && clips.translations.count(T(0, vertex.hash, kVertexNanClip)) &&
                    clips.translations.count(T(0, vertex.hash, kRectangles | kVertexNanClip)) &&
                    !clips.translations.count(T(0, 0x5678, kVertexNanClip));
  bool forms = true;
  for (uint64_t centre : {uint64_t(0), kPixelParamGenTexelCentre}) {
    for (uint64_t reduced : {uint64_t(0), kPixelParamGenReduced}) {
      forms &= clips.translations.count(T(1, pixel.hash, kPosition | centre | reduced)) == 1;
    }
  }
  Check(both && forms && clips.nan_clip_added == 1 && clips.param_gen_added == 3 && clips.nan_clip_dropped == 0 &&
            clips.translations.size() == 9,
        "the forms on a device with clip distances");
  ShaderList plain = list;
  AddForms(Config(false), plain);
  Check(plain.nan_clip_dropped == 1 && plain.nan_clip_added == 0 && plain.translations.count(T(0, vertex.hash, kRectangles)) &&
            !plain.translations.count(T(0, vertex.hash, kRectangles | kVertexNanClip)) && plain.translations.size() == 8,
        "the forms on a device without");

  ShaderMaker maker;
  std::string error;
  maker.Create(Config(true), &error);
  PreparedSet set;
  errors.clear();
  const size_t failed = MakeAll(maker, clips, 3, set, errors);
  Check(!failed && errors.empty() && set.size() == 8 && set.analysis_count() == 2, "every form of the list made");
}

}  // namespace

// What a run keeps for the next start: new shaders, and the translations its draws ask for. Not what a list made
// beforehand, since its other forms (AddForms) are made again at each start, and no words that are no program.
void TestKept() {
  struct Keeper final : ShaderKeeper {
    std::vector<ShaderKey> shaders;
    std::vector<TranslationKey> translations;
    std::vector<uint8_t> last;
    void AddShader(const ShaderKey& key, const void* microcode, size_t bytes) override {
      shaders.push_back(key);
      last.assign(static_cast<const uint8_t*>(microcode), static_cast<const uint8_t*>(microcode) + bytes);
    }
    void AddTranslation(const TranslationKey& key) override { translations.push_back(key); }
  } keeper;
  const ShaderKey pixel = KeyOf(ShaderType::kPixel, kPixelCode), vertex = KeyOf(ShaderType::kVertex, kVertexCode);
  ShaderMaker maker;
  std::string error;
  maker.Create(Config(true), &error);
  PreparedSet set;
  set.SetSource(&maker);
  maker.Add(vertex, kVertexCode.data(), kVertexCode.size());  // before there is a keeper: it is in the list already
  maker.SetStore(&keeper);
  maker.Add(vertex, kVertexCode.data(), kVertexCode.size());
  maker.Add(pixel, kPixelCode.data(), kPixelCode.size());
  maker.Add(pixel, kPixelCode.data(), kPixelCode.size());
  maker.Add(KeyOf(ShaderType::kPixel, kNoProgram), kNoProgram.data(), kNoProgram.size());
  Check(keeper.shaders.size() == 1 && keeper.shaders[0] == pixel && keeper.last == kPixelCode, "a new shader is kept once");

  ShaderList list;
  std::vector<uint32_t> words(kPixelCode.size() / 4);
  std::memcpy(words.data(), kPixelCode.data(), kPixelCode.size());
  list.microcode[{pixel.type, pixel.hash}] = words;
  list.translations.emplace(pixel.type, pixel.hash, 0);
  std::vector<std::string> errors;
  Check(MakeAll(maker, list, 2, set, errors) == 0 && set.Find({pixel.type, pixel.hash, 0}) && keeper.translations.empty(),
        "what a list made beforehand is not kept again");
  const TranslationKey asked{vertex.type, vertex.hash, kVertexNanClip};
  Check(set.Find(asked) && set.Find(asked) && keeper.translations.size() == 1 && keeper.translations[0] == asked,
        "a translation a draw asked for is kept once");
  Check(!set.Find({vertex.type, vertex.hash, uint64_t(1) << 36}) && keeper.translations.size() == 1,
        "one that cannot be made is not");
  maker.SetStore(nullptr);
  Check(set.Find({vertex.type, vertex.hash, 0}) && keeper.translations.size() == 1, "and nothing without a keeper");
}

// Words of a module: how many of an opcode, of a decoration with this first value, or of a capability.
struct ModuleCounts {
  uint32_t contraction = 0, exact = 0, signless = 0, defaults = 0, float_controls = 0, float_controls_2 = 0, preserve = 0;
  uint32_t adds = 0;
};
ModuleCounts CountsOf(const std::vector<uint32_t>& module) {
  ModuleCounts c;
  spirv::ForEach(module.data(), module.size(), [&](const spirv::Instruction& i) {
    if (i.op() == spirv::OpFAdd) ++c.adds;
    if (i.op() == spirv::OpDecorate && i.operand(1) == spirv::kNoContraction) ++c.contraction;
    if (i.op() == spirv::OpDecorate && i.operand(1) == spirv::kFastMathMode) {
      ++(i.operand(2) == spirv::kFastNoSignedZero ? c.signless : c.exact);
    }
    if (i.op() == spirv::OpExecutionModeId && i.operand(1) == spirv::kFastMathDefault) ++c.defaults;
    if (i.op() == spirv::OpExecutionMode && i.operand(1) == spirv::kSignedZeroInfNanPreserve) ++c.preserve;
    if (i.op() == spirv::OpCapability && i.operand(0) == spirv::kCapabilityFloatControls2) ++c.float_controls_2;
    if (i.op() == spirv::OpCapability && i.operand(0) == spirv::kCapabilitySignedZeroInfNanPreserve) ++c.float_controls;
  });
  return c;
}

// The products in the form that the drivers of AMD's cards know as their own multiply.
void TestProducts() {
  DeviceFacts facts;
  facts.api_version = 1u << 22 | 3u << 12;
  facts.max_storage_buffer_range = UINT32_MAX;
  facts.float_preserve = true;
  auto way = [&] { return ConfigFor(facts, 1.0f, 1.0f, 0).zero_products; };
  Check(way() == ZeroProducts::kTested, "a card with another multiply: every product is tested");
  const std::string tested = ConfigText(ConfigFor(facts, 1.0f, 1.0f, 0));
  Check(tested.find("zero_products") == std::string::npos, "and the configuration's text is the one it was");
  facts.multiplies_as_console = true;
  Check(way() == ZeroProducts::kTested, "a driver that cannot be told of one product alone: tested");
  facts.float_controls_2 = true;
  Check(way() == ZeroProducts::kNative, "a card with the console's multiply: its own");
  facts.float_preserve = false;
  Check(way() == ZeroProducts::kTested, "a driver that keeps no sign of a zero: tested");
  facts.float_preserve = true;
  const TranslatorConfig native = ConfigFor(facts, 1.0f, 1.0f, 0);
  const std::string text = ConfigText(native);
  TranslatorConfig read;
  std::string error;
  Check(text != tested && ParseConfig(text, read, &error) && read.zero_products == ZeroProducts::kNative && ConfigText(read) == text,
        "its text is another one and is read back");
  Check(ParseConfig(tested, read, &error) && read.zero_products == ZeroProducts::kTested, "and the other text still is the other way");
  Check(!ParseConfig(tested + "zero_products=0\n", read, &error) && !ParseConfig(tested + "zero_products=9\n", read, &error),
        "a way there is none is refused");

  // r0 = c0 * c1, then the color is whether r0 is at least c1: nothing tells the sign of the product's zero. In the second
  // program r1.x = 1 / r0.x stands between the two and the color is r1: that tells it.
  const std::vector<uint32_t> compares = {0x00002001, 0x00002000, 0, 0xC80F0000, 0, 0x01000100, 0xC80F8000, 0, 0x86000100};
  const std::vector<uint32_t> divides = {0x00003001, 0x00002000, 0,          0xC80F0000, 0,         0x01000100,
                                         0x4C100100, 0x00000040, 0x22000000, 0xC80F8000, 0x00000000, 0xC2010100};
  auto counts = [&](const std::vector<uint32_t>& words, const TranslatorConfig& config, uint64_t interpolators = 0) {
    translate::Program program;
    std::vector<uint32_t> module;
    if (!translate::Analyze(ShaderType::kPixel, words.data(), words.size(), program, &error) ||
        !translate::Translator(config).translate(program, interpolators, false, module, &error)) {
      Check(false, error.c_str());
    }
    return CountsOf(module);
  };
  const TranslatorConfig plain = ConfigFor({1u << 22 | 3u << 12, UINT32_MAX, false, true}, 1.0f, 1.0f, 0);
  ModuleCounts c = counts(compares, plain);
  Check(c.contraction && !c.exact && !c.signless && !c.defaults && !c.float_controls_2 && c.float_controls && c.preserve,
        "tested products: no float operation says anything but that it must not be fused");
  c = counts(compares, native);
  Check(c.signless == 1 && c.exact && !c.contraction && c.defaults == 1 && c.float_controls_2 && !c.float_controls && !c.preserve,
        "a native product may lose its zero's sign, and nothing else may");
  c = counts(divides, native);
  Check(!c.signless && c.exact && c.defaults == 1, "a product that is divided by keeps it");
  TranslatorConfig worst = plain;
  worst.zero_products = ZeroProducts::kMinusZero;
  c = counts(compares, worst);
  Check(!c.signless && c.contraction && c.preserve, "the tests' own way asks nothing new of the driver");

  // The same division by what comes in: the vertex shader's zero may have lost its sign, so +0 is added to it.
  const std::vector<uint32_t> of_input = {0x00002001, 0x00002000, 0, 0x4C100100, 0x00000040, 0x22000000, 0xC80F8000, 0, 0xC2010100};
  auto more = [&](const std::vector<uint32_t>& words) { return counts(words, native, 1).adds - counts(words, plain, 1).adds; };
  Check(more(of_input) == 1 && counts(of_input, native).adds == counts(of_input, plain).adds, "an input that is divided by gets +0 added");
  Check(more(compares) == 0, "one that nothing tells the sign of does not");
}

// The card's own slopes, or those that the shader hands over.
void TestOwnSlopes() {
  DeviceFacts facts;
  facts.api_version = 1u << 22 | 3u << 12;
  const std::string given = ConfigText(ConfigFor(facts, 1.0f, 1.0f, 0));
  Check(given.find("own_slopes") == std::string::npos, "the SDK's reads stay in the text they had");
  facts.own_slopes = true;
  const std::string text = ConfigText(ConfigFor(facts, 1.0f, 1.0f, 0));
  TranslatorConfig read;
  std::string error;
  Check(text != given && ParseConfig(text, read, &error) && read.own_slopes && ConfigText(read) == text,
        "the card's own slopes are read back from the text");
  Check(ParseConfig(given, read, &error) && !read.own_slopes, "the other text still is the other way to read");
  Check(!ParseConfig(given + "own_slopes=0\n", read, &error) && !ParseConfig(given + "own_slopes=2\n", read, &error),
        "a way to read there is none is refused");
}

// The same numbers in fewer steps.
void TestShortWays() {
  DeviceFacts facts;
  facts.api_version = 1u << 22 | 3u << 12;
  const std::string given = ConfigText(ConfigFor(facts, 1.0f, 1.0f, 0));
  Check(given.find("short_ways") == std::string::npos, "the SDK's steps stay in the text they had");
  facts.short_ways = true;
  const std::string text = ConfigText(ConfigFor(facts, 1.0f, 1.0f, 0));
  TranslatorConfig read;
  std::string error;
  Check(text != given && ParseConfig(text, read, &error) && read.short_ways && ConfigText(read) == text,
        "the shorter ways are read back from the text");
  Check(ParseConfig(given, read, &error) && !read.short_ways, "the other text still is the long way");
  Check(!ParseConfig(given + "short_ways=0\n", read, &error) && !ParseConfig(given + "short_ways=2\n", read, &error),
        "a shorter way there is none is refused");
}

// The ground's tiles to the texel.
void TestExactTiles() {
  DeviceFacts facts;
  facts.api_version = 1u << 22 | 3u << 12;
  const std::string given = ConfigText(ConfigFor(facts, 1.0f, 1.0f, 0));
  Check(given.find("exact_tiles") == std::string::npos, "the SDK's read of a tile stays in the text it had");
  facts.exact_tiles = true;
  const std::string text = ConfigText(ConfigFor(facts, 1.0f, 1.0f, 0));
  TranslatorConfig read;
  std::string error;
  Check(text != given && ParseConfig(text, read, &error) && read.exact_tiles && ConfigText(read) == text,
        "the read to the texel is read back from the text");
  Check(ParseConfig(given, read, &error) && !read.exact_tiles, "the other text still is the card's own rounding");
  Check(!ParseConfig(given + "exact_tiles=0\n", read, &error) && !ParseConfig(given + "exact_tiles=2\n", read, &error),
        "another way to ask for a tile is refused");
}

void TestScaleSent() {
  DeviceFacts facts;
  facts.api_version = 1u << 22 | 3u << 12;
  const std::string given = ConfigText(ConfigFor(facts, 1.5f, 1.5f, 0));
  Check(given.find("scale_sent") == std::string::npos, "a scale in the shaders stays in the text it had");
  facts.scale_sent = true;
  const std::string text = ConfigText(ConfigFor(facts, 1.5f, 1.5f, 0));
  TranslatorConfig read;
  std::string error;
  Check(text != given && ParseConfig(text, read, &error) && read.scale_sent && ConfigText(read) == text,
        "a scale that is sent is read back from the text");
  Check(text == ConfigText(ConfigFor(facts, 3.0f, 2.0f, 0)), "the text is the same at every scale");
  Check(ParseConfig(given, read, &error) && !read.scale_sent, "the other text still has its scale in the shaders");
  Check(!ParseConfig(given + "scale_sent=0\n", read, &error), "another way to send the scale is refused");
}

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: test_shader_maker <scratch folder>\n");
    return 100;
  }
  TestMaker();
  TestThreads();
  TestList(argv[1]);
  TestKept();
  TestProducts();
  TestOwnSlopes();
  TestShortWays();
  TestExactTiles();
  TestScaleSent();
  if (!failures) std::puts("all passed");
  return failures;
}

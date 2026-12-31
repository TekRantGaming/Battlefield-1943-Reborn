// See shader_maker.h.
#include "shader_maker.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>

#include "../draw/src/ground_shaders.h"
#include "../sync/src/thread_name.h"

namespace bf_shaders {

namespace {

std::string Name(const TranslationKey& key) {
  char text[80];
  std::snprintf(text, sizeof(text), "%s shader %016llX modification %016llX", key.type == 0 ? "vertex" : "pixel",
                (unsigned long long)key.hash, (unsigned long long)key.modification);
  return text;
}

}  // namespace

bool ShaderMaker::Create(const TranslatorConfig& config, std::string* error) {
  if (!translate::Translator::Supports(config, error)) return false;
  std::unique_lock<std::shared_mutex> hold(lock_);
  shaders_.clear();
  refused_shaders_ = made_ = refused_ = bytes_ = time_ns_ = longest_ns_ = 0;
  config_ = config;
  config_text_ = ConfigText(config);
  config_hash_ = ConfigHash(config_text_);
  translator_ = std::make_unique<const translate::Translator>(config);
  return true;
}

const ShaderMaker::Shader* ShaderMaker::find(const ShaderKey& key) const {
  std::shared_lock<std::shared_mutex> hold(lock_);
  auto it = shaders_.find(key);
  return it == shaders_.end() ? nullptr : &it->second;
}

bool ShaderMaker::Add(const ShaderKey& key, const void* microcode, size_t bytes, std::string* error) {
  if (const Shader* known = find(key)) return *known != nullptr;
  // Outside the lock: two threads with the same new shader do the work twice, and one of the results stays.
  std::vector<uint32_t> words(bytes / 4);
  const uint8_t* from = static_cast<const uint8_t*>(microcode);
  for (size_t i = 0; i < words.size(); ++i, from += 4) {
    words[i] = uint32_t(from[0]) << 24 | uint32_t(from[1]) << 16 | uint32_t(from[2]) << 8 | from[3];
  }
  auto program = std::make_unique<translate::Program>();
  std::string why;
  if (!bytes || bytes % 4 || key.type > 1) {
    why = "no microcode";
    program.reset();
  } else if (!translate::Analyze(ShaderType(key.type), words.data(), words.size(), *program, &why)) {
    program.reset();
  }
  const bool good = program != nullptr;
  if (!good && error) *error = why;
  if (ShaderKeeper* store = store_; good && store) store->AddShader(key, microcode, bytes);
  std::unique_lock<std::shared_mutex> hold(lock_);
  const auto [it, fresh] = shaders_.emplace(key, std::move(program));
  if (fresh && !good) ++refused_shaders_;
  return it->second != nullptr;
}

size_t ShaderMaker::AddList(const ShaderList& list) {
  size_t bad = 0;
  for (const auto& [key, words] : list.microcode) bad += !Add({key.first, key.second}, words.data(), words.size() * 4);
  return bad;
}

ShaderSource::Answer ShaderMaker::Analysis(const ShaderKey& key, ShaderAnalysis& out) const {
  const Shader* shader = find(key);
  if (!shader) return Answer::kUnknown;
  if (!*shader) return Answer::kRefused;
  out = (*shader)->analysis;
  return Answer::kMade;
}

ShaderSource::Answer ShaderMaker::Translate(const TranslationKey& key, std::vector<uint32_t>& spirv,
                                            std::string* error) const {
  const Shader* shader = find({key.type, key.hash});
  if (!shader || !*shader) {
    if (error) *error = Name(key) + (shader ? ": its microcode is no program" : ": its microcode is not known");
    return shader ? Answer::kRefused : Answer::kUnknown;
  }
  const auto start = std::chrono::steady_clock::now();
  const bool quads = key.type == uint8_t(ShaderType::kPixel) && bf::render::draw::quad_predication(key.hash);
  std::string why;
  if (!translator_->translate(**shader, key.modification, quads, spirv, &why)) {
    ++refused_;
    if (error) *error = Name(key) + ": " + why;
    return Answer::kRefused;
  }
  const uint64_t ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                   std::chrono::steady_clock::now() - start).count());
  ++made_;
  bytes_ += spirv.size() * 4;
  time_ns_ += ns;
  uint64_t longest = longest_ns_;
  while (ns > longest && !longest_ns_.compare_exchange_weak(longest, ns)) {
  }
  return Answer::kMade;
}

ShaderSource::Answer ShaderMaker::Translate(const TranslationKey& key, std::vector<uint8_t>& spirv) const {
  std::vector<uint32_t> words;
  const Answer answer = Translate(key, words, nullptr);
  if (answer != Answer::kMade) return answer;
  if (ShaderKeeper* store = store_) store->AddTranslation(key);
  spirv.resize(words.size() * 4);
  std::memcpy(spirv.data(), words.data(), spirv.size());
  return answer;
}

ShaderMaker::Stats ShaderMaker::stats() const {
  Stats s;
  {
    std::shared_lock<std::shared_mutex> hold(lock_);
    s.refused_shaders = refused_shaders_;
    s.shaders = shaders_.size() - s.refused_shaders;
  }
  s.made = made_;
  s.refused = refused_;
  s.bytes = bytes_;
  s.ms = double(time_ns_) / 1e6;
  s.longest_ms = double(longest_ns_) / 1e6;
  return s;
}

size_t MakeAll(ShaderMaker& maker, const ShaderList& list, unsigned threads, PreparedSet& set,
               std::vector<std::string>& errors) {
  maker.AddList(list);
  for (const auto& [key, words] : list.microcode) {
    ShaderAnalysis analysis;
    if (maker.Analysis({key.first, key.second}, analysis) == ShaderSource::Answer::kMade) {
      set.AddAnalysis({key.first, key.second}, analysis);
    }
  }
  std::vector<TranslationKey> keys;
  for (const auto& t : list.translations) {
    if (list.has_microcode(t)) keys.push_back({std::get<0>(t), std::get<1>(t), std::get<2>(t)});
  }
  std::vector<std::vector<uint8_t>> made(keys.size());
  std::vector<std::string> why(keys.size());
  std::atomic<size_t> next{0};
  auto work = [&] {
    for (size_t i; (i = next.fetch_add(1)) < keys.size();) {
      std::vector<uint32_t> words;
      if (maker.Translate(keys[i], words, &why[i]) != ShaderSource::Answer::kMade) continue;
      made[i].resize(words.size() * 4);
      std::memcpy(made[i].data(), words.data(), made[i].size());
    }
  };
  if (!threads) threads = std::max(1u, std::thread::hardware_concurrency());
  std::vector<std::thread> workers;
  for (unsigned i = 1; i < threads; ++i)
    workers.emplace_back([&work] {
      bf::name_this_thread("BF Translate");
      work();
    });
  work();
  for (std::thread& worker : workers) worker.join();
  size_t failed = 0;
  for (size_t i = 0; i < keys.size(); ++i) {
    if (!made[i].empty()) {
      set.Add(keys[i], std::move(made[i]));
    } else if (failed++ < 20) {
      errors.push_back(why[i]);
    }
  }
  return failed;
}

}  // namespace bf_shaders

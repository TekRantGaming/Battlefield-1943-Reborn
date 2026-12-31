// See shader_store.h.
#ifndef XXH_INLINE_ALL
#define XXH_INLINE_ALL
#endif
#include <xxhash.h>

#include "shader_store.h"

#include <chrono>
#include <cstring>
#include <fstream>
#include <system_error>

#include "../sync/src/thread_name.h"
#include "whole_file.h"

namespace bf_shaders {

namespace {

uint64_t KeyOf(uint8_t type, uint64_t hash, uint64_t modification) {
  const uint64_t words[3] = {type, hash, modification};
  return XXH3_64bits(words, sizeof(words));
}

template <typename T>
void Put(std::vector<uint8_t>& out, const T& value) {
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&value);
  out.insert(out.end(), bytes, bytes + sizeof(T));
}

// The file with the first `kept` bytes of what it had, or a new one with none.
bool Renew(const std::filesystem::path& path, size_t kept) {
  std::vector<uint8_t> old;
  if (kept && (!ReadFile(path, old) || old.size() < kept)) return false;
  const std::span<const uint8_t> header(reinterpret_cast<const uint8_t*>(kStorageHeader), sizeof(kStorageHeader));
  return ReplaceFile(path, {kept ? std::span<const uint8_t>(old).first(kept) : header});
}

}  // namespace

bool ShaderStore::Open(const std::filesystem::path& path, StorageContents& contents, Found* found, std::string* error) {
  Close();
  std::error_code ignored;
  std::filesystem::create_directories(path.parent_path(), ignored);
  const bool there = std::filesystem::exists(path, ignored);
  Found what = Found::kWhole;
  if (!there) {
    what = Found::kNothing;
  } else if (!ReadStorage(path, contents, nullptr)) {
    what = Found::kOtherVersion;
  } else if (contents.damaged) {
    what = Found::kDamaged;
  } else if (contents.cut_short) {
    what = Found::kCutShort;
  }
  if (found) *found = what;
  if (what == Found::kDamaged) {
    std::filesystem::path marker = path;
    marker += ".damaged";
    std::ofstream(marker, std::ios::trunc) << "damaged at byte " << contents.good_bytes << " of " << contents.bytes
                                           << "\n";
  }
  const bool renew = what != Found::kWhole;
  if (renew && !Renew(path, what == Found::kNothing || what == Found::kOtherVersion ? 0 : contents.good_bytes)) {
    if (error) *error = path.string() + ": cannot be written";
    return false;
  }
  std::unique_lock<std::mutex> hold(lock_);
  path_ = path;
  waiting_.clear();
  shaders_.clear();
  translations_.clear();
  pipelines_.clear();
  stats_ = {};
  for (const StoredShader& s : contents.shaders) shaders_.insert(KeyOf(s.type, s.hash, 0));
  for (const StoredTranslation& t : contents.translations) translations_.insert(KeyOf(t.type, t.hash, t.modification));
  for (const StoredPipeline& p : contents.pipelines) pipelines_.insert(XXH3_64bits(&p, sizeof(p)));
  open_ = true;
  ending_ = false;
  thread_ = std::thread([this] { work(); });
  return true;
}

bool ShaderStore::is_open() const {
  std::lock_guard<std::mutex> hold(lock_);
  return open_;
}

void ShaderStore::Close() {
  {
    std::lock_guard<std::mutex> hold(lock_);
    ending_ = true;
  }
  wake_.notify_all();
  if (thread_.joinable()) thread_.join();
  Flush();
  std::lock_guard<std::mutex> hold(lock_);
  open_ = false;
}

void ShaderStore::AddShader(const ShaderKey& key, const void* microcode, size_t bytes) {
  std::lock_guard<std::mutex> hold(lock_);
  if (!open_ || !bytes || bytes % 4 || !shaders_.insert(KeyOf(key.type, key.hash, 0)).second) return;
  waiting_.push_back(kStoredShaderTag);
  Put(waiting_, key.type);
  Put(waiting_, uint32_t(bytes / 4));
  Put(waiting_, key.hash);
  const uint8_t* from = static_cast<const uint8_t*>(microcode);
  waiting_.insert(waiting_.end(), from, from + bytes);
  ++stats_.shaders;
  wake_.notify_all();
}

void ShaderStore::AddTranslation(const TranslationKey& key) {
  std::lock_guard<std::mutex> hold(lock_);
  if (!open_ || !translations_.insert(KeyOf(key.type, key.hash, key.modification)).second) return;
  waiting_.push_back(kStoredTranslationTag);
  Put(waiting_, key.type);
  Put(waiting_, key.hash);
  Put(waiting_, key.modification);
  ++stats_.translations;
  wake_.notify_all();
}

void ShaderStore::AddPipeline(const StoredPipeline& pipeline) {
  StoredPipeline stored = pipeline;
  stored.state.shaders[0] = stored.state.shaders[1] = 0;
  std::lock_guard<std::mutex> hold(lock_);
  if (!open_ || !pipelines_.insert(XXH3_64bits(&stored, sizeof(stored))).second) return;
  waiting_.push_back(kStoredPipelineTag);
  Put(waiting_, stored);
  ++stats_.pipelines;
  wake_.notify_all();
}

// `hold` has lock_. It is let go while the disk is written, so that adding never waits for it.
bool ShaderStore::write(std::unique_lock<std::mutex>& hold, std::string* error) {
  if (!open_ || waiting_.empty()) return !stats_.failed;
  std::vector<uint8_t> piece;
  hold.unlock();
  bool good;
  {
    std::lock_guard<std::mutex> one(file_);
    hold.lock();
    piece.swap(waiting_);
    const std::filesystem::path path = path_;
    hold.unlock();
    good = AppendFile(path, piece);
  }
  hold.lock();
  if (good) {
    stats_.bytes += piece.size();
  } else {
    stats_.failed = true;
    open_ = false;
    if (error) *error = path_.string() + ": cannot be written, so new shaders are not kept";
  }
  return good;
}

bool ShaderStore::Flush(std::string* error) {
  std::unique_lock<std::mutex> hold(lock_);
  return write(hold, error);
}

void ShaderStore::work() {
  bf::name_this_thread("BF Shader store");
  std::unique_lock<std::mutex> hold(lock_);
  while (!ending_) {
    wake_.wait(hold, [this] { return ending_ || !waiting_.empty(); });
    // The others of this moment come with it.
    if (!ending_) wake_.wait_for(hold, std::chrono::milliseconds(kWaitMilliseconds), [this] { return ending_; });
    if (!ending_) write(hold, nullptr);
  }
}

ShaderStore::Stats ShaderStore::stats() const {
  std::lock_guard<std::mutex> hold(lock_);
  return stats_;
}

}  // namespace bf_shaders

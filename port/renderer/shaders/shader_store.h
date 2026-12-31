// The shaders and pipelines a run met, kept on disk so that the next start makes them before the first draw.
//
// The file is NativeXRenderer's storage (storage_reader.h), record for record as its PipelineStorage writes it. So a
// player's file from an older Reborn goes on being used, Reborn's shader_prep.cpp fills it at a first start and again
// after damage, and its sharing of pipelines reads it as before. No SPIR-V is kept: the file has the microcode, and to
// make a whole game's translations anew takes no longer than to read them (docs/renderer-shaders.md, section 6).
//
//   StorageContents known;
//   store.Open(cache / "renderer" / "5841097E.pipelines", known, &found, &error);
//   maker.SetStore(&store);            // new shaders and translations are kept from now on
//   store.AddPipeline(record);         // a pipeline that a draw asked for and that was made
//   store.Close();                     // at the end: what is still waiting is written
//
// What is added is written by a thread of the store's own, some seconds later and in one piece, so a frame never waits
// for the disk. Add and Close may be called by any thread. Standard C++20 and xxHash's header.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "prepared_set.h"
#include "storage_reader.h"

namespace bf_shaders {

class ShaderStore final : public ShaderKeeper {
 public:
  ShaderStore() = default;
  ~ShaderStore() override { Close(); }
  ShaderStore(const ShaderStore&) = delete;
  ShaderStore& operator=(const ShaderStore&) = delete;

  // What Open found at the path.
  enum class Found : uint8_t {
    kNothing,       // no file: a new one was begun
    kWhole,
    kOtherVersion,  // a file of another version or none of ours: begun anew
    kCutShort,      // its last record was cut short, as when the program was ended while it wrote: written without it
    kDamaged,       // a record is wrong (D407): written with the records before it. "<path>.damaged" was left beside it,
                    // by which Reborn's shader preparation fills the file from the shipped list at the next start
  };
  // Reads the file into `contents`, puts it right when it must, and takes new records from then on. False with an
  // `error` when the file cannot be written: nothing is kept then, and `contents` still has what was read.
  bool Open(const std::filesystem::path& path, StorageContents& contents, Found* found, std::string* error);
  bool is_open() const;
  // Writes what waits and ends the thread.
  void Close();

  // A record the file has already is not written again.
  void AddShader(const ShaderKey& key, const void* microcode, size_t bytes) override;
  void AddTranslation(const TranslationKey& key) override;
  // Its state's shader pointers count as 0.
  void AddPipeline(const StoredPipeline& pipeline);
  // Writes what waits now. False when the file could not be written: the store is closed then, and says why once.
  bool Flush(std::string* error = nullptr);

  struct Stats {
    uint64_t shaders = 0, translations = 0, pipelines = 0;  // new since Open
    uint64_t bytes = 0;                                     // written since Open
    bool failed = false;                                    // the file could not be written
  };
  Stats stats() const;

  // How long a new record waits for others before all are written.
  static constexpr int kWaitMilliseconds = 3000;

 private:
  void work();
  bool write(std::unique_lock<std::mutex>& hold, std::string* error);

  mutable std::mutex lock_;  // guards everything below but the file's own writing
  std::mutex file_;          // one writer at a time, in the order of the pieces
  std::condition_variable wake_;
  std::thread thread_;
  std::filesystem::path path_;
  bool open_ = false, ending_ = false;
  std::vector<uint8_t> waiting_;
  std::unordered_set<uint64_t> shaders_, translations_, pipelines_;  // hashes of the records' keys
  Stats stats_;
};

}  // namespace bf_shaders

// The player's Xbox 360 package into the game folder (game_install.h). The STFS reader of tools\stfs_extract.py in
// C++, written for this project from the public format description (Free60 wiki): the file table, each file's
// block chain through the level 0 hash tables, every data block checked against its SHA1 entry.

#include "game_install.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

#include <bf/reborn/player_file.h>  // ours: to_the_disk
#include <rex/logging.h>

#include "lang.h"

namespace bf1943::install {
namespace {
namespace fs = std::filesystem;

constexpr uint32_t kBlock = 0x1000;
constexpr uint32_t kPerTable = 0xAA;
constexpr uint32_t kL1Span = 0xAA * 0xAA;

uint32_t U24Le(const uint8_t* b) { return b[0] | b[1] << 8 | b[2] << 16; }
uint32_t U24Be(const uint8_t* b) { return b[0] << 16 | b[1] << 8 | b[2]; }
uint32_t U32Be(const uint8_t* b) { return uint32_t(b[0]) << 24 | b[1] << 16 | b[2] << 8 | b[3]; }

bool Sha1(const uint8_t* data, size_t size, uint8_t out[20]) {
#if defined(_WIN32)
  return BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA1_ALG_HANDLE, nullptr, 0, const_cast<uint8_t*>(data), ULONG(size), out, 20));
#else
  (void)data, (void)size, (void)out;
  return false;
#endif
}

class Stfs {
 public:
  bool Open(const fs::path& path, std::string& error) {
    f_.open(path, std::ios::binary);
    if (!f_) return error = N_("The file cannot be opened."), false;
    std::vector<uint8_t> h(0xB000);
    f_.read(reinterpret_cast<char*>(h.data()), std::streamsize(h.size()));
    if (f_.gcount() < 0x1000) return error = N_("This is not an Xbox 360 package."), false;
    if (std::memcmp(h.data(), "CON ", 4) && std::memcmp(h.data(), "LIVE", 4) && std::memcmp(h.data(), "PIRS", 4))
      return error = N_("This is not an Xbox 360 package."), false;
    header_size_ = U32Be(&h[0x340]);
    title_id_ = U32Be(&h[0x360]);
    const uint8_t* vd = &h[0x379];
    const uint8_t sep = vd[2];
    ft_blocks_ = vd[3] | vd[4] << 8;
    ft_start_ = U24Le(vd + 5);
    shift_ = (sep & 1) ? 0 : 1;
    first_table_ = (uint64_t(header_size_) + 0xFFF) & ~uint64_t(0xFFF);
    step0_ = shift_ == 0 ? 0xAB : 0xAC;
    for (int i = 0; i < 0x40; ++i) {
      const uint16_t c = uint16_t(h[0x411 + 2 * i] << 8 | h[0x412 + 2 * i]);
      if (!c) break;
      name_ += c < 0x80 ? char(c) : '?';
    }
    f_.clear();
    return true;
  }
  uint32_t title_id() const { return title_id_; }
  const std::string& name() const { return name_; }

  struct Entry {
    std::string name;
    bool dir = false, consecutive = false;
    uint32_t blocks = 0, start = 0, size = 0;
    int16_t parent = -1;
  };
  bool Files(std::vector<Entry>& out) {
    std::vector<uint8_t> raw;
    uint32_t n = ft_start_;
    for (uint32_t i = 0; i < ft_blocks_; ++i) {
      std::array<uint8_t, kBlock> b;
      if (!Read(n, b.data())) return false;
      raw.insert(raw.end(), b.begin(), b.end());
      n = HashNext(n);
    }
    for (size_t i = 0; i + 0x40 <= raw.size(); i += 0x40) {
      const uint8_t* e = &raw[i];
      if (!e[0]) break;
      Entry x;
      const uint8_t flags = e[0x28];
      x.name.assign(reinterpret_cast<const char*>(e), flags & 0x3F);
      x.dir = flags & 0x80, x.consecutive = flags & 0x40;
      x.blocks = U24Le(e + 0x29), x.start = U24Le(e + 0x2F);
      x.parent = int16_t(e[0x32] << 8 | e[0x33]);
      x.size = U32Be(e + 0x34);
      out.push_back(x);
    }
    return true;
  }
  bool Read(uint32_t n, uint8_t* out) {
    f_.seekg(std::streamoff(first_table_ + uint64_t(Backing(n)) * kBlock));
    f_.read(reinterpret_cast<char*>(out), kBlock);
    const auto got = f_.gcount();
    if (got < std::streamsize(kBlock)) std::memset(out + got, 0, size_t(kBlock - got));
    f_.clear();
    return got > 0;
  }
  // The block's SHA1 and the next block of its chain, from its level 0 hash entry.
  bool Hash(uint32_t n, uint8_t sha[20], uint32_t& next) {
    uint8_t e[0x18];
    f_.seekg(std::streamoff(first_table_ + uint64_t(L0(n)) * kBlock + (n % kPerTable) * 0x18));
    f_.read(reinterpret_cast<char*>(e), sizeof(e));
    f_.clear();
    std::memcpy(sha, e, 20);
    next = U24Be(e + 21);
    return true;
  }
  uint32_t HashNext(uint32_t n) {
    uint8_t sha[20];
    uint32_t next = 0;
    Hash(n, sha, next);
    return next;
  }

 private:
  uint32_t Backing(uint32_t n) const {
    const uint32_t r = (((n + kPerTable) / kPerTable) << shift_) + n;
    if (n < kPerTable) return r;
    if (n < kL1Span) return r + (((n + kL1Span) / kL1Span) << shift_);
    return (1u << shift_) + r + (((n + kL1Span) / kL1Span) << shift_);
  }
  uint32_t L0(uint32_t n) const {
    if (n < kPerTable) return 0;
    uint32_t r = (n / kPerTable) * step0_;
    r += ((n / kL1Span) + 1) << shift_;
    if (n / kL1Span == 0) return r;
    return r + (1u << shift_);
  }
  std::ifstream f_;
  uint32_t header_size_ = 0, title_id_ = 0, ft_blocks_ = 0, ft_start_ = 0, shift_ = 1, step0_ = 0xAC;
  uint64_t first_table_ = 0;
  std::string name_;
};

// The first file in `dir` (or under 5841097E\000D0000 below it) that is a package of the game.
fs::path FindPackage(const fs::path& dir) {
  std::error_code ec;
  for (const fs::path& d : {dir / "5841097E" / "000D0000", dir / "000D0000", dir}) {
    if (!fs::is_directory(d, ec)) continue;
    for (const auto& e : fs::directory_iterator(d, ec)) {
      if (!e.is_regular_file(ec) || e.file_size(ec) < 0x10000) continue;
      Stfs s;
      std::string error;
      if (s.Open(e.path(), error) && s.title_id() == kTitleId) return e.path();
    }
  }
  return {};
}
}  // namespace

Source Inspect(const fs::path& picked) {
  Source s;
  std::error_code ec;
  fs::path p = picked;
  if (p.filename() == "default.xex") p = p.parent_path();
  if (fs::is_directory(p, ec)) {
    if (OtherGame(p)) {  // King Kong Recompiled's game folder, say
      s.error = TRF("That folder holds another game (title {:08X}), not Battlefield 1943 (5841097E).",
                    XexTitleId(p / "default.xex"));
      return s;
    }
    if (Installed(p)) return s.ok = s.extracted = true, s.path = p, s.name = "Battlefield 1943", s;
    p = FindPackage(p);
    if (p.empty()) {
      s.error = TR("No Battlefield 1943 package in that folder. Select the package file itself (in "
                   "5841097E\\000D0000).");
      return s;
    }
  }
  Stfs stfs;
  if (!stfs.Open(p, s.error)) return s.error = TR(s.error), s;
  if (stfs.title_id() != kTitleId) {
    s.error = TRF("This package is another game (title {:08X}), not Battlefield 1943 (5841097E).", stfs.title_id());
    return s;
  }
  s.ok = true, s.path = p, s.name = stfs.name();
  return s;
}

bool Extract(const fs::path& package, const fs::path& out, Progress& progress) {
  // `why` for the log (English), `shown` for the player (the setup page).
  auto fail = [&](const std::string& why, const std::string& shown) {
    std::lock_guard lock(progress.mutex);
    progress.error = shown;
    progress.failed = true;
    progress.finished = true;
    REXLOG_ERROR("BF install: {}", why);
    return false;
  };
  Stfs s;
  std::string error;
  if (!s.Open(package, error)) return fail(error, TR(error));
  std::vector<Stfs::Entry> entries;
  if (!s.Files(entries) || entries.empty())
    return fail("The package's file list cannot be read.", TR("The package's file list cannot be read."));
  uint64_t total = 0;
  for (const auto& e : entries) total += e.dir ? 0 : e.size;
  progress.total = total;
  std::error_code ec;
  fs::create_directories(out, ec);
  const fs::path part = out / "default.xex.part";
  fs::remove(part, ec);  // left by a run cut short
  std::vector<uint8_t> block(kBlock);
  uint64_t bad = 0;
  // Paths by the package's own entry order (a parent comes before its children); default.xex written last, as
  // default.xex.part renamed once every block is checked, so an install cut short is never taken for a finished one.
  const std::vector<Stfs::Entry>& original = entries;
  std::vector<fs::path> paths(original.size());
  for (size_t i = 0; i < original.size(); ++i) {
    const auto& e = original[i];
    const fs::path parent = e.parent >= 0 && size_t(e.parent) < i ? paths[size_t(e.parent)] : fs::path();
    paths[i] = parent / e.name;
  }
  std::vector<size_t> order(original.size());
  for (size_t i = 0; i < order.size(); ++i) order[i] = i;
  std::stable_partition(order.begin(), order.end(), [&](size_t i) { return original[i].name != "default.xex"; });
  for (size_t i : order) {
    const auto& e = original[i];
    const fs::path dest = paths[i] == "default.xex" ? part : out / paths[i];
    if (e.dir) {
      fs::create_directories(dest, ec);
      continue;
    }
    fs::create_directories(dest.parent_path(), ec);
    std::ofstream o(dest, std::ios::binary | std::ios::trunc);
    if (!o)
      return fail("Cannot write " + paths[i].string() + " (is the folder writable and the disk not full?).",
                  TRF("Cannot write {} (is the folder writable and the disk not full?).", paths[i].string()));
    uint32_t n = e.start, left = e.size;
    for (uint32_t b = 0; b < e.blocks && left; ++b) {
      if (!s.Read(n, block.data()))
        return fail("The package is cut short (" + paths[i].string() + ").",
                    TRF("The package is cut short ({}).", paths[i].string()));
      uint8_t want[20], got[20];
      uint32_t next = 0;
      s.Hash(n, want, next);
      if (Sha1(block.data(), kBlock, got) && std::memcmp(want, got, 20)) ++bad;
      const uint32_t chunk = std::min(left, kBlock);
      o.write(reinterpret_cast<const char*>(block.data()), chunk);
      left -= chunk;
      progress.done += chunk;
      n = e.consecutive ? n + 1 : next;
    }
    o.close();  // ours: what is still in its buffer may be what the disk has no room for
    if (!o)
      return fail("Cannot write " + paths[i].string() + " (is the disk full?).",
                  TRF("Cannot write {} (is the disk full?).", paths[i].string()));
    // Ours: the system writes it to the disk seconds later, and nobody looks at the game's files again. So a PC whose power
    // went would have an installed game with files full of zeros. default.xex, the last, says that all are there.
    bf::reborn::to_the_disk(dest);
  }
  if (bad) {
    fs::remove(part, ec);
    fs::remove(out / "default.xex", ec);
    return fail("The package is damaged: " + std::to_string(bad) + " blocks do not match their checksums.",
                TRF("The package is damaged: {} blocks do not match their checksums.", bad));
  }
  if (fs::exists(part, ec)) {
    fs::rename(part, out / "default.xex", ec);
    if (ec)
      return fail("Cannot write default.xex (" + ec.message() + ").",
                  TRF("Cannot write default.xex ({}).", ec.message()));
    bf::reborn::name_to_the_disk(out / "default.xex");
  }
  REXLOG_INFO("BF install: {} files, {} MB from {} into {}", original.size(), total >> 20, package.filename().string(),
              out.string());
  progress.finished = true;
  return true;
}

}  // namespace bf1943::install

// ---- the server package's install, without a window: bf1943.exe --install_game=<package or folder>
// [--game_data_root=<folder>]. Progress and the result on stdout (server_setup.ps1 reads them); the exit code is 0
// when the game is installed.
#include <chrono>
#include <rex/cvar.h>
REXCVAR_DEFINE_STRING(install_game, "", "BF1943",
                      "Install the game from this package (or a folder holding it) into the game folder, then exit");
// RecompLauncher's setup step (recomplauncher.json prepare, run again after every new release): "progress <0 to 1>
// <text>" lines on stdout, and a game already in the game folder is kept without reading a package, so --install_game
// may be left out (prepare.keeps_copy: a player who deleted their package is not asked for it again). A game folder
// picked instead of the package is copied into the game folder. Off: --install_game as before.
REXCVAR_DEFINE_BOOL(install_progress, false, "BF1943",
                    "Print progress lines as it installs, and keep a game already installed (--install_game optional)");

namespace bf1943::install {
namespace {
// A game folder the player picked (default.xex, or the folder with it) copied into `out`, default.xex last, as
// default.xex.part renamed once it is all there, so a copy cut short is never taken for a finished one.
template <class Line>
int CopyGame(const fs::path& from, const fs::path& out, Line line) {
  std::error_code ec;
  const fs::path part = out / "default.xex.part";
  fs::remove(out / "default.xex", ec);
  fs::remove(part, ec);  // left by a run cut short
  std::vector<fs::path> files;
  uint64_t total = 0, done = 0;
  for (auto it = fs::recursive_directory_iterator(from, ec); !ec && it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    if (!it->is_regular_file(ec)) continue;
    const fs::path rel = it->path().lexically_relative(from);
    if (rel != "default.xex") files.push_back(rel);
    total += it->file_size(ec);
  }
  if (ec) {
    std::printf("error: Cannot read %s (%s).\n", from.string().c_str(), ec.message().c_str());
    return 1;
  }
  files.push_back("default.xex");
  int shown = -1;
  for (const fs::path& rel : files) {
    const int percent = total ? int(done * 100 / total) : 0;
    if (percent != shown) line(percent / 100.0, "Copying the game from your folder"), shown = percent;
    fs::create_directories((out / rel).parent_path(), ec);
    const fs::path to = rel == "default.xex" ? part : out / rel;
    if (!ec) fs::copy_file(from / rel, to, fs::copy_options::overwrite_existing, ec);
    if (ec) {
      fs::remove(part, ec);
      std::printf("error: Cannot write %s (is the folder writable and the disk not full?).\n", rel.string().c_str());
      return 1;
    }
    bf::reborn::to_the_disk(to);  // ours, as above
    done += fs::file_size(from / rel, ec);
  }
  fs::rename(part, out / "default.xex", ec);
  if (ec) {
    const std::string why = ec.message();
    fs::remove(part, ec);
    std::printf("error: Cannot write default.xex (%s).\n", why.c_str());
    return 1;
  }
  bf::reborn::name_to_the_disk(out / "default.xex");
  line(1, "The game is installed");
  std::printf("installed: %s\n", out.string().c_str());
  return 0;
}
}  // namespace

// Hotfix 0.4.8.1: the install's process ends here, its output flushed, without the runtime's own shutdown. On SDK v0.11
// an ordinary exit from the app's start (std::exit, std::_Exit: both reach ExitProcess) never finished: Windows unloads
// the DLLs, and the graphics module's static teardown (rexgpu, through rexui) waits on the UI thread, which the exit has
// already ended. One thread stayed stuck in the loader, the process never ended, and the server manager's "install the
// game" waited forever (0.4.8.11-test9; the stack of a stuck process, 27 Nov 2026). 0.4.8 (SDK v0.10) ended at once.
// The game's own quit and the dedicated server already end hard (gm_host.cpp).
[[noreturn]] void EndInstallProcess(int code) {
  std::fflush(nullptr);
#if defined(_WIN32)
  TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
#endif
  std::_Exit(code);
}

int InstallFromCommandLine(const std::filesystem::path& game_dir) {
  const bool lines = REXCVAR_GET(install_progress);
  auto line = [](double at, const char* text) {
    std::printf("progress %.3f %s\n", at, text);
    std::fflush(stdout);
  };
  if (lines && Installed(game_dir) && !OtherGame(game_dir)) {
    line(1, "Already built");
    std::printf("installed: %s\n", game_dir.string().c_str());
    return 0;
  }
  if (lines && REXCVAR_GET(install_game).empty()) {
    std::printf("error: The game is not installed in %s and no package was given. Pick your Battlefield 1943 package "
                "(the single file in 5841097E\\000D0000) and set up again.\n",
                game_dir.string().c_str());
    return 1;
  }
  if (lines) line(0, "Checking your package");
  const Source source = Inspect(REXCVAR_GET(install_game));
  if (!source.ok) {
    std::printf("error: %s\n", source.error.c_str());
    return 1;
  }
  std::error_code ec;
  if (source.extracted && lines && !fs::equivalent(source.path, game_dir, ec))
    return CopyGame(source.path, game_dir, line);
  if (source.extracted) {
    std::printf("installed: %s\n", source.path.string().c_str());
    return 0;
  }
  Progress progress;
  std::atomic<bool> ended{false};
  std::thread worker([&] {
    Extract(source.path, game_dir, progress);
    ended = true;
  });
  if (lines) {
    int shown = -1;
    while (!ended) {
      const uint64_t total = progress.total, done = progress.done;
      const int percent = total ? int(done * 100 / total) : 0;
      if (percent != shown) {
        line(percent / 100.0, "Installing the game from your package");
        shown = percent;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
  }
  worker.join();
  if (lines && !progress.failed) line(1, "The game is installed");
  if (progress.failed) {
    std::printf("error: %s\n", progress.error.c_str());
    return 1;
  }
  std::printf("installed: %s\n", game_dir.string().c_str());
  return 0;
}
}  // namespace bf1943::install

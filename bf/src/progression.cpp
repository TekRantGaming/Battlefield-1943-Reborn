// The original game's progression on our dedicated servers (stats and progression, 0.4.8.13; docs/STATS.md).
//
// Battlefield 1943 has 50 ranks, 24 stamps and 24 postcards, counted by the server and shown on the player's screen.
// None of it ever ran on our servers (found 21 Dec 2026):
//   1. The files that define it (Persistence/MP_Awards, MP_Template, Awards/PointSystemParams and what they name) are in
//      async\startup-00.fbrb. A player's game opens that archive; a dedicated server never does, looks for each file by
//      itself (Output\Xenon\persistence\mp_awards.dbx), finds none and runs with no awards, no ranks and the code's own
//      points (15 for a kill, not the game's 10). Here those opens get the file, taken from the server owner's own copy
//      of the archive into the user's cache. We ship none of it.
//   2. The engine throws away every file nobody holds (sub_82646FD0, the unused partitions), 150 ms after the server had
//      loaded these: its rank list went from 50 to 0, and an award's name was read from freed memory. That name went into
//      the message to the player as 900,000 letters, which never fits a packet, so every message behind it waited for
//      ever: no points, no medals on their screen. The server holds these files now.

#include "progression.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <system_error>
#include <vector>

#include "bf1943_pch.h"
#include "guest_readable.h"

#include <bf/reborn/whole_files.h>  // ours: note_whole, still_whole
#include <rex/cvar.h>
#include <rex/filesystem/file_system.h>
#include <rex/filesystem/mount.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

REXCVAR_DECLARE(bool, server);

namespace fs = std::filesystem;

namespace bf1943 {
bool ReadFbrbMatching(const fs::path& archive, const std::string& prefix, const std::string& suffix,
                      std::map<std::string, std::vector<uint8_t>>& out);  // shader_prep.cpp

namespace {

constexpr const char* kDevice = "\\Device\\BFProgression";
constexpr const char* kLink = "BFPROG:";
constexpr const char* kFolders[] = {"persistence/", "awards/"};

std::string Lower(std::string s) {
  for (char& c : s) c = c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}
// "output/xenon/awards/beachweapons.dbx" -> "awards/beachweapons.dbx"; "" for a file that is not ours.
std::string OurName(const std::string& lower) {
  for (const char* folder : kFolders) {
    const size_t at = lower.rfind(folder);
    if (at != std::string::npos && (at == 0 || lower[at - 1] == '/')) return lower.substr(at);
  }
  return {};
}

// The files, written once from the owner's archive (again when that archive changes). False: it could not be read.
bool Prepare(const fs::path& game, const fs::path& dir) {
  std::error_code ec;
  const fs::path archive = game / "dist" / "xenon" / "async" / "startup-00.fbrb", marker = dir / "made_from.txt";
  const auto size = fs::file_size(archive, ec);
  if (ec) {
    REXLOG_ERROR("BF progression: {} is not there: this server runs without ranks and medals", archive.string());
    return false;
  }
  const std::string made_from = "1 " + std::to_string(size) + " " + std::to_string(fs::last_write_time(archive, ec).time_since_epoch().count());
  if (std::ifstream f(marker); f) {
    std::string was;
    std::getline(f, was);
    if (was == made_from && bf::reborn::still_whole(dir / "whole.txt")) return true;  // ours: and none of them is broken
  }
  std::map<std::string, std::vector<uint8_t>> entries;
  if (!ReadFbrbMatching(archive, "", ".dbx", entries)) {
    REXLOG_ERROR("BF progression: {} could not be read: this server runs without ranks and medals", archive.string());
    return false;
  }
  std::vector<fs::path> files;
  for (const auto& [name, data] : entries) {
    const std::string ours = OurName(Lower(name));
    if (ours.empty() || ours.find("..") != std::string::npos) continue;
    const fs::path out = dir / fs::path(ours);
    fs::create_directories(out.parent_path(), ec);
    std::ofstream f(out, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    if (!f.good()) {
      REXLOG_ERROR("BF progression: {} could not be written", out.string());
      return false;
    }
    files.push_back(out);
  }
  if (files.empty()) return false;
  bf::reborn::note_whole(dir / "whole.txt", files);
  std::ofstream(marker, std::ios::trunc) << made_from << "\n";
  REXLOG_INFO("BF progression: {} files taken from the game's own {}", files.size(), archive.filename().string());
  return true;
}

bool Mount(const fs::path& dir) {
  auto* runtime = ::rex::kernel::GetProcessRuntime();
  if (!runtime) return false;
  auto& vfs = runtime->GetFileSystem();
  rex::filesystem::MountEntry entry;
  entry.path = kDevice;
  entry.type = rex::filesystem::ProviderType::kHostDirectory;
  entry.source = dir;
  entry.flags = rex::filesystem::MountFlags::kNone;  // read only
  if (!vfs.Mount(entry).has_value() || !vfs.Link(kLink, kDevice).has_value()) {
    REXLOG_ERROR("BF progression: the device for {} could not be made", dir.string());
    return false;
  }
  return true;
}

uint32_t Load(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void Store(uint8_t* base, uint32_t a, uint32_t v) {
  for (int i = 0; i < 4; ++i) base[a + i] = uint8_t(v >> (24 - 8 * i));
}

}  // namespace

std::string ProgressionFile(const std::string& path, const fs::path& game, const fs::path& user) {
  if (!REXCVAR_GET(server) || game.empty() || user.empty()) return {};
  const std::string lower = Lower(path);
  if (lower.find("/output/xenon/") == std::string::npos || !lower.ends_with(".dbx")) return {};
  const std::string ours = OurName(lower);
  if (ours.empty()) return {};
  static std::mutex mutex;
  static int ready = -1;
  const fs::path dir = user / "cache" / "progression";
  {
    std::lock_guard lock(mutex);
    if (ready < 0) ready = Prepare(game, dir) && Mount(dir);
  }
  std::error_code ec;
  if (!ready || !fs::is_regular_file(dir / fs::path(ours), ec)) return {};
  std::string target = std::string(kLink) + "\\" + ours;
  std::replace(target.begin(), target.end(), '/', '\\');
  return target;
}

}  // namespace bf1943

// The engine's sweep of unused partitions: (r3 the database: +112 to +116 its partitions, r4 all of them). A partition is
// its name (+0) and its holders (+60, the top seven bits; none: thrown away). On a dedicated server ours are held.
REX_EXTERN(__imp__sub_82646FD0);
REX_HOOK_RAW(sub_82646FD0) {
  if (REXCVAR_GET(server) && !(ctx.r4.u32 & 0xFF)) {
    using namespace bf1943;
    const uint32_t from = Load(base, ctx.r3.u32 + 112), to = Load(base, ctx.r3.u32 + 116);
    int held = 0;
    for (uint32_t at = from; at < to && to - from < 0x100000; at += 4) {
      const uint32_t part = Load(base, at), name = part ? Load(base, part) : 0, bits = part ? Load(base, part + 60) : 0;
      if (!name || int32_t(bits & 0xFE000000u) > 0) continue;
      const char* text = reinterpret_cast<const char*>(base + name);
      if (OurName(Lower(std::string(text, strnlen(text, 200)))).empty()) continue;
      Store(base, part + 60, bits + 0x02000000u);
      ++held;
    }
    if (held) REXLOG_INFO("BF progression: {} progression files held for this server", held);
  }
  __imp__sub_82646FD0(ctx, base);
}

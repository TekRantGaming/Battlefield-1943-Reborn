// Level variants: a level the game never had, made from the player's own game files when it is first loaded (custom
// maps, custom_maps.cpp).
//
// How the game finds a level (sub_822CEE90, run cs*): a level "Levels/<Name>" is the folder
// dist\xenon\levels\<name>, whose archives it opens by name: reduced-level-00.fbrb (the level's own data, its main
// partition levels/<name>.dbx among them), terrain-00.fbrb, ui\multiplayer-00.fbrb, vo\<language>-00.fbrb, and
// level-00.fbrb if there is one; then ..\levels-common-00.fbrb. So a variant is a folder name the game is given (the
// server's -level, its map rotation), whose opens are answered here:
//   - its reduced-level-00.fbrb is our own archive, built once into the user's cache from the player's files (the
//     base level's archive with its main partition changed, and what it needs from the other levels' archives added),
//     never shipped;
//   - everything else in it is the base level's own file (terrain, map pictures, voice overs).
// The game opens files with NtCreateFile, NtOpenFile and NtQueryFullAttributesFile (an object attributes block: its
// name an ANSI string); for a variant's path the name is swapped, for that call only, for the file it stands for. Our
// archive is read through a device of its own (BFLEVELS:, the cache folder, read only).

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <SDL3/SDL_thread.h>
#include <bf/reborn/exports.h>
#include <bf/reborn/whole_files.h>  // ours: level_whole
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/filesystem/file_system.h>
#include <rex/filesystem/mount.h>
#include <rex/kernel/title_runtime.h>
#include <rex/system/kernel_state.h>  // compat: REX_KERNEL_MEMORY (the system heap)

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "custom_maps.h"
#include "level_variants.h"
#include <bf/reborn/next_level.h>
#include "progression.h"
#include "xmas_frozen.h"
#include "xmas_frozen_shared.h"

namespace fs = std::filesystem;

namespace bf1943 {
namespace {

std::mutex g_mutex;
fs::path g_game, g_user;
bool g_device = false;                // BFLEVELS: registered
std::string g_device_link = "BFLEVELS:";  // the newest device's name (RegisterDevice)
std::string g_device_sig;                 // the cache folder's files when it was made
std::atomic<bool> g_variant_loaded{false};  // the level now loaded is a variant (its archive was opened last)
std::string g_last_folder;  // the folder of the level archive opened last (under g_last_mutex)
// Its own: a worker holds g_mutex for a second or more while it makes the variants' archives, and the game's thread asks
// for the level. g_game and g_user change under both locks, so either is enough to read them.
std::mutex g_last_mutex;
std::atomic<bool> g_missed{false};  // ours: an archive could not be made when the program began

uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
void Store32(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v); }
void Store16(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 8), p[1] = uint8_t(v); }
std::string Lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

const LevelVariant* Find(const std::string& folder) {
  for (const LevelVariant& v : LevelVariants())
    if (folder == v.folder) return &v;
  return maps::CustomMapVariant(folder);  // the map editor's custom maps (custom_maps.cpp): custom_<id>
}

// Our archives' device: the cache's levels folder, read only, as BFLEVELS:.
fs::path ArchiveDir() { return g_user / "cache" / "levels"; }
// The cache folder's files, sizes and times: a device lists its folder once, when it is made, so a folder or archive
// made or rebuilt after that (a second custom map in one run, the map editor's builds) needs a new one.
std::string DeviceSignature() {
  std::string s;
  std::error_code ec;
  for (auto it = fs::recursive_directory_iterator(ArchiveDir(), ec); !ec && it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    if (!it->is_regular_file(ec)) continue;
    s += it->path().lexically_relative(ArchiveDir()).generic_string() + "|" + std::to_string(it->file_size(ec)) + "|" +
         std::to_string(it->last_write_time(ec).time_since_epoch().count()) + "\n";
  }
  return s;
}
// The device for our archives, made again (under a new name: BFLEVELS1:, BFLEVELS2:, ...) when the cache folder changed
// since the last one. The old ones stay: a file the game still has open from one stays valid. Its link ("BFLEVELS1:"),
// copied under the lock (the empty string: none could be made).
std::string RegisterDevice() {
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  if (g_user.empty()) return {};
  std::error_code ec;
  fs::create_directories(ArchiveDir(), ec);
  std::string sig = DeviceSignature();
  if (g_device && sig == g_device_sig) return g_device_link;
  // SDK v0.11: the title's file system (TitleRuntime::GetFileSystem), a host folder mounted read only.
  auto* runtime = ::rex::kernel::GetProcessRuntime();
  if (!runtime) return {};
  auto& vfs = runtime->GetFileSystem();
  static int made = 0;
  const std::string suffix = made ? std::to_string(made) : std::string();
  // No device's name begins another's (the file system finds a path's device by the start of the path).
  const std::string device_name = "\\Device\\BF" + suffix + "Levels", link = "BFLEVELS" + suffix + ":";
  rex::filesystem::MountEntry entry;
  entry.path = device_name;
  entry.type = rex::filesystem::ProviderType::kHostDirectory;
  entry.source = ArchiveDir();
  entry.flags = rex::filesystem::MountFlags::kNone;  // read only
  if (!vfs.Mount(entry).has_value()) {
    REXLOG_ERROR("BF level variants: the device for {} could not be made", ArchiveDir().string());
    return {};
  }
  if (!vfs.Link(link, device_name).has_value())
    REXLOG_WARN("BF level variants: the link {} to {} could not be made", link, device_name);
  if (made) REXLOG_INFO("BF level variants: the cache's levels changed: {} made", link);
  ++made;
  g_device = true, g_device_sig = std::move(sig), g_device_link = link;
  return link;
}

// The variant's archive, built if it is not there yet (or was built from other files or by an older recipe).
bool EnsureArchive(const LevelVariant& v) {
  if (g_game.empty() || g_user.empty()) return false;
  const fs::path out = ArchiveDir() / v.folder / "reduced-level-00.fbrb";
#if defined(BF_DEV_TOOLS)
  // Developer: an archive made elsewhere (the Python prototype) in place of ours.
  if (const char* p = std::getenv("BF_DEV_LEVEL_ARCHIVE"); p && *p) {
    std::error_code ec;
    fs::create_directories(out.parent_path(), ec);
    fs::copy_file(p, out, fs::copy_options::overwrite_existing, ec);
    // Ours: and its ground, a file beside it with ".ground" behind its name.
    if (std::error_code none; !ec && fs::exists(std::string(p) + ".ground", none))
      fs::copy_file(std::string(p) + ".ground", out.parent_path() / "terrain-00.fbrb", fs::copy_options::overwrite_existing, ec);
    REXLOG_INFO("BF level variants: {} from {} (BF_DEV_LEVEL_ARCHIVE){}", v.folder, p, ec ? ": copy failed" : "");
    return !ec;
  }
#endif
  return v.build(g_game, out);
}

PPCFunc* RuntimeKernelExport(const char* name) {
  return ::bf::reborn::original_export(name);
}

}  // namespace

void SetLevelVariantRoots(const fs::path& game, const fs::path& user) {
  maps::SetCustomMapRoots(game, user);
  {
    // Every start says it twice. The second time must not wait for the worker: the window stayed black until the first
    // start's archive was made, 3 seconds on a fast PC and 40 on a busy one.
    std::lock_guard lock(g_last_mutex);
    // Ours: a new player's start names the folder before the game is in it, and once more when it was installed there. The
    // archives are made then, not in the first loading of Wake Island Frozen, which would stand for them.
    if (g_game == game && g_user == user && !g_missed.exchange(false)) return;
  }
  {
    std::scoped_lock lock(g_mutex, g_last_mutex);
    g_game = game, g_user = user;
  }
  // Built now, on a worker, so a server's first load or a player's join does not wait for it (a few seconds).
  std::thread([] {
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);  // ours: a first start has the shaders to make meanwhile
    std::lock_guard lock(g_mutex);
    for (const LevelVariant& v : LevelVariants()) {
      if (v.when_loaded) continue;  // ours: 60 MB each, for a mode that many never play
      if (!EnsureArchive(v)) {
        g_missed.store(true);
        REXLOG_WARN("BF level variants: {} could not be made now (tried again when loaded)", v.folder);
      }
    }
  }).detach();
}

bool LevelVariantLoaded() { return g_variant_loaded.load(); }

// The map picture's level (the pause menu's map, TekRantGaming, 18 Dec 2026: "on custom maps the pause menu map is
// blank we know its wake island so just show the original map"): a built-in variant's or a custom map's base level
// (Wake Island Frozen: wake_island_s), else the level itself. A custom map's base is read from its map file: ask once
// a level, never each frame.
std::string MapPictureFolder(const std::string& folder) {
  const LevelVariant* v = Find(folder);
  std::error_code ec;  // ours: Air Superiority's islands have one of their own, once they are built
  if (v && v->when_loaded && !g_user.empty() && fs::exists(g_user / "cache" / "extracted" / "minimap" / (folder + ".png"), ec)) return folder;
  return v && v->base_folder ? std::string(v->base_folder) : folder;
}

std::string LevelFilesFolder(const std::string& folder) {
  for (const LevelVariant& v : LevelVariants())
    if (folder == v.folder) return v.base_folder;
  return folder;
}

fs::path VariantArchive(const std::string& folder) {  // ours
  for (const LevelVariant& v : LevelVariants())
    if (folder == v.folder) {
      std::lock_guard lock(g_last_mutex);
      return g_user.empty() ? fs::path() : g_user / "cache" / "levels" / folder / "reduced-level-00.fbrb";
    }
  return {};
}

// The map editor (map_editor.cpp): the folder of the level loaded last ("wake_island_s", "custom_<id>").
std::string LastLevelFolder() {
  std::lock_guard lock(g_last_mutex);
  return g_last_folder;
}

namespace {
// An open's name (a guest ANSI string), for the log.
std::string LowerName(const uint8_t* base, uint32_t name) {
  const uint32_t length = uint32_t(base[name]) << 8 | base[name + 1];
  return Lower(std::string(reinterpret_cast<const char*>(base + Be32(base + name + 4)), length));
}
// The open's name swapped for `target`, until RestoreLevelOpen.
bool Swap(uint8_t* base, uint32_t attributes, uint32_t name, const std::string& target, LevelOpenRedirect& r) {
  auto* memory = REX_KERNEL_MEMORY();
  const uint32_t block = memory ? memory->SystemHeapAlloc(uint32_t(8 + target.size() + 1)) : 0;
  if (!block) return false;
  uint8_t* p = base + block;
  Store16(p, uint32_t(target.size())), Store16(p + 2, uint32_t(target.size() + 1)), Store32(p + 4, block + 8);
  std::memcpy(p + 8, target.data(), target.size());
  p[8 + target.size()] = 0;
  r.attributes = attributes, r.old_name = name, r.block = block;
  Store32(base + attributes + 4, block);
  static std::atomic<int> logged{0};
  if (logged.fetch_add(1) < 40) REXLOG_INFO("BF level variants: {} -> {}", LowerName(base, name), target);
  return true;
}
}  // namespace

bool RedirectLevelOpen(uint8_t* base, uint32_t attributes, LevelOpenRedirect& r) {
  r = {};
  if (attributes < 0x10000 || attributes >= 0xF0000000u) return false;
  // Relative to an open directory: never a level's path (0 and 0xFFFFFFFD, ObDosDevices, are the absolute ones).
  if (const uint32_t root = Be32(base + attributes); root != 0 && root != 0xFFFFFFFDu) return false;
  const uint32_t name = Be32(base + attributes + 4);
  if (name < 0x10000 || name >= 0xF0000000u) return false;
  const uint32_t length = uint32_t(base[name]) << 8 | base[name + 1], buffer = Be32(base + name + 4);
  if (!length || length > 400 || buffer < 0x10000 || buffer >= 0xF0000000u) return false;
  const std::string path(reinterpret_cast<const char*>(base + buffer), length);
  std::string lower = Lower(path);
  for (char& c : lower) c = c == '/' ? '\\' : c;
  const size_t at = lower.find("\\levels\\");
  if (at == std::string::npos) {
    fs::path game, user;
    if (lower.find("\\output\\xenon\\") != std::string::npos) {
      std::lock_guard lock(g_last_mutex);
      game = g_game, user = g_user;
    }
    const std::string ours = ProgressionFile(path, game, user);  // a server's ranks and medals (progression.cpp)
    return !ours.empty() && Swap(base, attributes, name, ours, r);
  }
  const size_t start = at + 8;
  size_t end = lower.find('\\', start);
  const std::string folder = lower.substr(start, end == std::string::npos ? std::string::npos : end - start);
  if (end != std::string::npos) bf::reborn::next_level::opened(folder);  // ours: the next map's name
  if (end != std::string::npos && lower.compare(end, std::string::npos, "\\reduced-level-00.fbrb") == 0) {
    std::lock_guard lock(g_last_mutex);
    g_last_folder = folder;
  }
  const LevelVariant* v = Find(folder);
  if (!v) {
    // Another level's own archive: the level now loaded is no variant.
    if (end != std::string::npos && lower.compare(end, std::string::npos, "\\reduced-level-00.fbrb") == 0)
      g_variant_loaded.store(false);
    return false;
  }
  const std::string rest = end == std::string::npos ? std::string() : path.substr(end);  // "\reduced-level-00.fbrb"
  std::string target;
  if (Lower(rest) == "\\reduced-level-00.fbrb") {
    std::lock_guard lock(g_mutex);
    static std::string built;  // the variants built in this run
    // A custom map is checked at each load: the map editor builds it again after each change (its stamp says when).
    const bool custom = folder.rfind("custom_", 0) == 0;
    if (custom || built.find("|" + folder + "|") == std::string::npos) {
      // Ours: an archive that is not as it was built ended the game in the loading of it, at each start again, for its stamp
      // was right. So it is read once here, and the game finds it in memory. Broken by whatever: it is built anew.
      const fs::path archive = ArchiveDir() / folder / "reduced-level-00.fbrb";
      fs::path stamp = archive;
      stamp += ".stamp";
      std::error_code ec;
      if (fs::exists(stamp, ec) && !bf::reborn::level_whole(archive)) {
        REXLOG_WARN("BF level variants: {} is not as it was built: it is built anew", folder);
        fs::remove(stamp, ec);
      }
      if (!EnsureArchive(*v)) {
        REXLOG_ERROR("BF level variants: {} could not be made: the level will not load", folder);
        return false;
      }
      built += "|" + folder + "|";
    }
    const std::string link = RegisterDevice();
    if (link.empty()) return false;
    target = link + "\\" + folder + "\\reduced-level-00.fbrb";
    g_variant_loaded.store(true);
  } else if (Lower(rest) == "\\terrain-00.fbrb" && fs::is_regular_file(ArchiveDir() / folder / "terrain-00.fbrb")) {
    // A custom map with terrain shaping: its own terrain archive (custom_maps.cpp BuildTerrain, built with its level);
    // a built-in variant with ground of its own (Wake Island Frozen's ice, xmas_frozen.cpp): built with its level too.
    const std::string link = RegisterDevice();
    if (link.empty()) return false;
    target = link + "\\" + folder + "\\terrain-00.fbrb";
  } else {
    target = path.substr(0, start) + v->base_folder + rest;
  }
  return Swap(base, attributes, name, target, r);
}

void RestoreLevelOpen(uint8_t* base, const LevelOpenRedirect& r) {
  if (!r.block) return;
  Store32(base + r.attributes + 4, r.old_name);
  if (auto* memory = REX_KERNEL_MEMORY()) memory->SystemHeapFree(r.block);
}

const std::vector<LevelVariant>& LevelVariants() {
  static const std::vector<LevelVariant> variants = [] {
    std::vector<LevelVariant> all = {
      // Wake Island Frozen (xmas_frozen.cpp): in every build, so every player's game can load it when an event server
      // plays it; only the event's switch ever loads it. (0.4.8.11: this list was empty in the public source, so a
      // build from it had no Wake Island Frozen and its servers crashed loading the event's first round.)
      {frozen::kFolder, frozen::kBaseFolder, frozen::kLevel, frozen::kTitle, frozen::BuildLevel},
    };
    for (const LevelVariant& v : maps::AirLevels()) all.push_back(v);  // ours: Air Superiority on the islands
    for (const LevelVariant& v : maps::LargeLevels()) all.push_back(v);  // ours: Large Conquest
    return all;
  }();
  return variants;
}
}  // namespace bf1943

// The third way the game asks after a file (r3 its object attributes): a variant's files are the ones they stand for.
extern "C" REX_FUNC(__imp__NtQueryFullAttributesFile) {
  static PPCFunc* original = bf1943::RuntimeKernelExport("__imp__NtQueryFullAttributesFile");
  bf1943::LevelOpenRedirect r;
  bf1943::RedirectLevelOpen(base, ctx.r3.u32, r);
  original(ctx, base);
  bf1943::RestoreLevelOpen(base, r);
}

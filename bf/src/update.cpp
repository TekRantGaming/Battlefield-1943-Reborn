// Updates, King Kong's way (update.h): kk/src/update.cpp (task 370) and its lessons (codex/state/updater-audit.md).

#include "update.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <spawn.h>
#include <unistd.h>
extern char** environ;
#if defined(__APPLE__)
#include <crt_externs.h>  // _NSGetArgc, _NSGetArgv
#include <mach-o/dyld.h>  // _NSGetExecutablePath
#include <sys/wait.h>

#include <cerrno>
#endif
#endif

#include <rex/cvar.h>
#include <rex/logging.h>
#include <bf/reborn/split_screen.h>  // ours (RestartSelf)
#include <bf/reborn/player_file.h>
#include <bf/reborn/second_start.h>

#include "http.h"
#include "lang.h"
#include "update_files.h"

// The releases' feed: the public release repository's releases/latest (0.1.x asked for TekRantGaming/BF1943-Reborn,
// which never existed, so they never found an update).
REXCVAR_DEFINE_STRING(bf_update_feed,
                      "https://api.github.com/repos/TekRantGaming/Battlefield-1943-Reborn/releases/latest", "BF1943",
                      "Where updates are looked for (a GitHub releases/latest API address)");

namespace bf1943 {
const char* BfVersion();                // pipeline_upload.cpp
std::filesystem::path ExecutableDir();  // shader_prep.cpp
}  // namespace bf1943

namespace bf1943::update {
namespace {

// Player facing messages (the launcher's update page and its Home row). Kept in English (logged; the menu compares
// kUpToDate) and translated (TR) where they are put into g_status.message.
constexpr const char* kCouldNotCheck = N_("Could not check for updates.");
constexpr const char* kUpToDate = "Up to date";
constexpr const char* kFromRecompLauncher = N_("Updates come from RecompLauncher.");
constexpr const char* kNoFeed = N_("This build does not look for updates.");
constexpr const char* kDownloadFailed =
    N_("The download failed. Check your internet connection; it tries again later.");
constexpr const char* kDamaged = N_("The download did not pass its check, so nothing was changed.");
#if defined(_WIN32) || defined(__APPLE__)
constexpr const char* kUnpackFailed = N_("Could not unpack the update.");
constexpr const char* kNoProgram = N_("The update did not contain the game's program.");
#endif
#if defined(_WIN32)
constexpr const char* kListDamaged = N_("The update's file list is damaged, so nothing was changed.");
#endif

Status g_status;
std::atomic<bool> g_working{false};
std::mutex g_protect_mutex;
std::vector<fs::path> g_protect;
// The checked release, ready to install (kChecked): Windows, the unpacked folder holding bf1943.exe; Linux, the
// checked AppImage in the work folder; macOS, the checked zip of the app in the work folder. Set and read under g_status.mutex.
fs::path g_ready;

void SetState(State s, const std::string& message = {}) {
  if (!message.empty()) {
    std::lock_guard lock(g_status.mutex);
    g_status.message = message;
  }
  g_status.state = int(s);
}

#if defined(BF_DEV_TOOLS)
// Developer aid (King Kong's KK_DEV_UPDATE_ZIP): a release zip (Linux: an AppImage) on this PC offered as the newest
// version and installed from that file instead of a download.
const char* DevUpdateZip() {
  const char* v = std::getenv("BF_DEV_UPDATE_ZIP");
  return v && *v ? v : nullptr;
}
#endif

// This platform's download: only a name that ENDS with it (King Kong's lesson: old updaters took any name containing
// it, so no other asset may contain it either; tools/make_packages.ps1 checks).
#if defined(_WIN32)
constexpr const char* kAssetTail = "windows-x64.zip";
#elif defined(__APPLE__)
constexpr const char* kAssetTail = "macos-arm64.zip";  // tools/macos/build_app.sh
#else
constexpr const char* kAssetTail = "linux-x86_64.AppImage";
#endif
// The release for this platform.
bool ParseOurs(const std::string& json, Release& r) { return ParseRelease(json, kAssetTail, r); }

std::string ReadText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

fs::path WorkDir(const char* name) {
  std::error_code ec;
#if defined(_WIN32)
  return fs::temp_directory_path(ec) / name;
#elif defined(__APPLE__)
  const char* home = std::getenv("HOME");
  return (home && *home ? fs::path(home) / "Library" / "Caches" : fs::temp_directory_path(ec)) / "bf1943-reborn" / name;
#else
  // Not /tmp (often memory): the cache, on the same disk as the player's games.
  const char* xdg = std::getenv("XDG_CACHE_HOME");
  const char* home = std::getenv("HOME");
  const fs::path cache = xdg && *xdg ? fs::path(xdg) : home && *home ? fs::path(home) / ".cache" : fs::temp_directory_path(ec);
  return cache / "bf1943-reborn" / name;
#endif
}

// The hash the release's SHA256SUMS.txt gives the download (the developer zip: a SHA256SUMS.txt beside it, if any).
// False with `why` set when the release cannot be checked: then nothing is installed (no size only fallback: every
// release of ours has SHA256SUMS.txt, so one without it is a mistake and is refused).
bool WantedHash(const Release& r, bool dev, std::string& want, std::string& why) {
  want.clear();
  if (dev) {
    const fs::path sums = fs::path(r.url).parent_path() / "SHA256SUMS.txt";
    std::error_code ec;
    if (!fs::exists(sums, ec)) return true;  // developer files: their size and type only
    want = SumFor(ReadText(sums), UrlFileName(r.url));
    if (want.empty()) {
      REXLOG_WARN("BF update: {} has no line for {}", Utf8(sums), UrlFileName(r.url));
      return why = kDamaged, false;
    }
    return true;
  }
  if (r.sums_url.empty()) {
    REXLOG_WARN("BF update: v{} has no SHA256SUMS.txt: not installed", r.version);
    return why = kDamaged, false;
  }
  std::vector<uint8_t> sums;
  if (!HttpGet(r.sums_url, sums, nullptr, nullptr, 20000)) return why = kDownloadFailed, false;
  want = SumFor(std::string(sums.begin(), sums.end()), UrlFileName(r.url));
  if (want.empty()) {
    REXLOG_WARN("BF update: SHA256SUMS.txt has no line for {}", UrlFileName(r.url));
    return why = kDamaged, false;
  }
  return true;
}

// Downloads (or reuses a checked copy from an earlier try) the release's file into `file` and checks it: its size,
// SHA256SUMS.txt's hash, and on Linux that it is a program. On failure `why` is a player facing message.
bool FetchFile(const Release& r, bool dev, const fs::path& file, std::string& why) {
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  std::string want;
  if (!WantedHash(r, dev, want, why)) return false;
  g_status.bytes = 0;
  g_status.total = r.size;
  if (!want.empty() && fs::is_regular_file(file, ec) && (r.size == 0 || fs::file_size(file, ec) == r.size) &&
      FileSha256(file) == want) {
    REXLOG_INFO("BF update: using the checked download from an earlier try ({})", Utf8(file));
    return true;
  }
  fs::remove(file, ec);
  std::vector<uint8_t> data;
  if (dev) {
#if defined(BF_DEV_TOOLS)
    // A local copy, in pieces so the screen shows progress.
    std::ifstream in(fs::path(r.url), std::ios::binary);
    if (!in) {
      REXLOG_WARN("BF_DEV_UPDATE_ZIP: could not read {}", r.url);
      return why = kDownloadFailed, false;
    }
    g_status.total = fs::file_size(fs::path(r.url), ec);
    std::vector<char> buf(4 << 20);
    while (in) {
      in.read(buf.data(), std::streamsize(buf.size()));
      if (in.gcount() > 0) data.insert(data.end(), buf.data(), buf.data() + in.gcount()), g_status.bytes += uint64_t(in.gcount());
      if (std::getenv("BF_DEV_UPDATE_SLOW")) std::this_thread::sleep_for(std::chrono::milliseconds(60));  // to see it
    }
#endif
  } else if (!HttpGet(r.url, data, &g_status.bytes, &g_status.total)) {
    return why = kDownloadFailed, false;
  }
  if (r.size && data.size() != r.size) {
    REXLOG_WARN("BF update: the download is {} bytes, the release lists {}", data.size(), r.size);
    return why = kDamaged, false;
  }
#if defined(__APPLE__)
  if (data.size() < (1u << 20) || std::memcmp(data.data(), "PK\x03\x04", 4) != 0) {
    REXLOG_WARN("BF update: the download ({} bytes) is not a zip", data.size());
    return why = kDamaged, false;
  }
#elif !defined(_WIN32)
  if (data.size() < (1u << 20) || std::memcmp(data.data(), "\x7f" "ELF", 4) != 0) {
    REXLOG_WARN("BF update: the download ({} bytes) is not a program", data.size());
    return why = kDamaged, false;
  }
#endif
  if (!want.empty()) {
    const std::string got = Sha256Of(data.data(), data.size());
    if (got != want) {
      REXLOG_WARN("BF update: sha256 {} is not SHA256SUMS.txt's {}", got, want);
      return why = kDamaged, false;
    }
  }
  {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()))) {
      REXLOG_WARN("BF update: could not save {}", Utf8(file));
      out.close();
      fs::remove(file, ec);
      return why = kDownloadFailed, false;
    }
  }
  REXLOG_INFO("BF update: v{} downloaded and checked ({} bytes{})", r.version, data.size(),
              want.empty() ? ", developer file: size only" : ", SHA256 matches SHA256SUMS.txt");
  return true;
}

#if defined(__APPLE__)
// The app this program runs from (BF1943 Reborn.app: the program is its Contents/MacOS/bf1943), or empty when it runs
// from a build folder.
fs::path AppBundle() {
  const fs::path exe_dir = ExecutableDir();
  if (exe_dir.filename() != "MacOS" || exe_dir.parent_path().filename() != "Contents") return {};
  return exe_dir.parent_path().parent_path();
}

// Beside the app, on its disk: the update unpacked there, and the app it replaced until the next start removes it.
fs::path UpdateFolder(const fs::path& app) { return app.parent_path() / ".bf1943-reborn-update"; }

bool Unzip(const fs::path& zip, const fs::path& into) {
  const std::string from = zip.string(), to = into.string();
  // ditto: the app's links, permissions and signature come out as they went in.
  const char* argv[] = {"ditto", "-x", "-k", from.c_str(), to.c_str(), nullptr};
  pid_t pid = 0;
  if (posix_spawn(&pid, "/usr/bin/ditto", nullptr, nullptr, const_cast<char* const*>(argv), environ) != 0) return false;
  int status = 0;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
#endif

#if defined(_WIN32)
bool RunAndWait(std::wstring command, const std::wstring& folder) {
  STARTUPINFOW si{sizeof(si)};
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, folder.c_str(), &si, &pi))
    return false;
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return code == 0;
}

// Windows' tar.exe reads its command line in the system's code page and opens no path with a letter outside it: the whole
// path has the player's user name. So it runs in the folder (ours) and gets the two short names there.
bool Untar(const fs::path& work) {
  wchar_t system_dir[MAX_PATH];
  GetSystemDirectoryW(system_dir, MAX_PATH);  // Windows 10 and 11 include tar.exe
  return RunAndWait(L"\"" + std::wstring(system_dir) + L"\\tar.exe\" -xf update.zip -C files", work.wstring());
}

// The release zip unpacked into work/files: `root` is the folder holding bf1943.exe nearest the top.
bool Unpack(const fs::path& work, fs::path& root, std::string& why) {
  std::error_code ec;
  fs::remove_all(work / "files", ec);
  fs::create_directories(work / "files", ec);
  if (!Untar(work)) {
    REXLOG_WARN("BF update: tar.exe did not unpack {}", Utf8(work / "update.zip"));
    return why = kUnpackFailed, false;
  }
  root.clear();
  size_t depth = SIZE_MAX;
  for (auto& e : fs::recursive_directory_iterator(work / "files", ec)) {
    if (e.path().filename() != "bf1943.exe") continue;
    const size_t d = size_t(std::distance(e.path().begin(), e.path().end()));
    if (d < depth) depth = d, root = e.path().parent_path();
  }
  if (root.empty()) return why = kNoProgram, false;
  return true;
}

// The protected paths (update_files.h) plus the player's folders when they are inside the program folder.
Protected MakeProtected(const fs::path& exe_dir) {
  std::vector<std::string> extra;
  std::lock_guard lock(g_protect_mutex);
  for (const auto& p : g_protect) {
    if (p.empty()) continue;
    std::error_code ec;
    const fs::path rel = fs::relative(fs::weakly_canonical(p, ec), fs::weakly_canonical(exe_dir, ec), ec);
    const std::string r = Utf8(rel);
    if (!ec && !rel.empty() && r != "." && r.rfind("..", 0) != 0) extra.push_back(r);
  }
  return Protected(std::move(extra));
}

Log LogTo(const char* what) {
  return [what](const std::string& line) { REXLOG_INFO("BF {}: {}", what, line); };
}

// `shown`: in the player's language (the update page), else English (the log).
std::string InstallMessage(const InstallResult& r, bool shown) {
  switch (r.outcome) {
    case Outcome::kOk: return {};
    case Outcome::kNoSource: return shown ? TR(kDamaged) : kDamaged;
    case Outcome::kWrite:
      if (shown)
        return r.error.empty() ? TRF("Could not write {} into the game's folder, so nothing was changed. If your "
                                     "antivirus blocked it, allow the game's folder and try again.",
                                     r.path)
                               : TRF("Could not write {} ({}) into the game's folder, so nothing was changed. If your "
                                     "antivirus blocked it, allow the game's folder and try again.",
                                     r.path, r.error);
      return "Could not write " + r.path + (r.error.empty() ? "" : " (" + r.error + ")") +
             " into the game's folder, so nothing was changed. If your antivirus blocked it, allow the game's folder "
             "and try again.";
    case Outcome::kInUse:
      if (shown)
        return TRF("{} is in use by another program, so the update was undone and nothing was changed. Close it and "
                   "try again.",
                   r.path);
      return r.path + " is in use by another program, so the update was undone and nothing was changed. Close it and "
                      "try again.";
  }
  return shown ? TR(kDamaged) : kDamaged;
}
#endif

void Check() {
  SetState(State::kChecking);
  Release r;
  bool dev = false;
#if defined(BF_DEV_TOOLS)
  if (const char* zip = DevUpdateZip()) {
    if (std::getenv("BF_DEV_UPDATE_RELAUNCHED")) {  // the program it just installed: no update (and no feed)
      REXLOG_INFO("BF dev: BF_DEV_UPDATE_ZIP installed; not offered again");
      return SetState(State::kNone, kUpToDate);
    }
    const char* v = std::getenv("BF_DEV_UPDATE_VERSION");
    r.version = v && *v ? v : "9.9.9";
    r.url = zip;
    dev = true;
    REXLOG_INFO("BF dev: BF_DEV_UPDATE_ZIP offers v{} from {}", r.version, zip);
  }
#endif
  // Started by RecompLauncher (RECOMPLAUNCHER=1): the launcher installs every release itself, so the game does not
  // update itself as well. Started any other way, as before.
  if (const char* rl = std::getenv("RECOMPLAUNCHER"); !dev && rl && std::strcmp(rl, "1") == 0) {
    REXLOG_INFO("BF update: started by RecompLauncher, which installs the updates: not looked for here");
    return SetState(State::kNone, TR(kFromRecompLauncher));
  }
#if defined(__APPLE__)
  // The app replaces itself; a program run from its build folder has nothing to replace.
  if (AppBundle().empty()) {
    REXLOG_INFO("BF update: not started from BF1943 Reborn.app: updates are not looked for");
    return SetState(State::kNone, "Not an app");
  }
#elif !defined(_WIN32)
  // The AppImage replaces itself; a program started some other way (a developer's build) has nothing to replace.
  const char* appimage = std::getenv("APPIMAGE");
  if (!appimage || !*appimage) {
    REXLOG_INFO("BF update: not started from an AppImage: updates are not looked for");
    return SetState(State::kNone, TR("Not an AppImage"));
  }
#endif
  if (!dev) {
    const std::string feed = REXCVAR_GET(bf_update_feed);
    std::vector<uint8_t> data;
    if (feed.empty()) {
      REXLOG_INFO("BF update: no update address: nothing is looked for");
      return SetState(State::kNone, TR(kNoFeed));
    }
    if (!HttpGet(feed, data, nullptr, nullptr, 20000)) {
      REXLOG_INFO("BF update: no answer from {}", feed);
      return SetState(State::kNone, TR(kCouldNotCheck));
    }
    if (!ParseOurs(std::string(data.begin(), data.end()), r)) {
      if (r.version.empty()) {
        REXLOG_WARN("BF update: {} gave no release", feed);
        return SetState(State::kNone, TR(kCouldNotCheck));
      }
      // King Kong's lesson: a release without this platform's file is no update, not a failed check.
      REXLOG_INFO("BF update: v{} has no {} download: no update", r.version, kAssetTail);
      return SetState(State::kNone, kUpToDate);
    }
    // The version this program was just updated to (RelaunchSelf) is never offered again: a test release can carry
    // a program of another number.
    const char* updated = std::getenv("BF_UPDATED_TO");
    if (!IsNewerVersion(r.version, BfVersion()) || (updated && r.version == updated)) {
      REXLOG_INFO("BF update: no update (latest v{}, this is v{})", r.version, BfVersion());
      return SetState(State::kNone, kUpToDate);
    }
  }
  {
    std::lock_guard lock(g_status.mutex);
    g_status.version = r.version;
  }
  REXLOG_INFO("BF update: v{} found (this is v{}): downloading {}", r.version, BfVersion(), r.url);
  SetState(State::kDownloading);
  std::string why;
#if defined(_WIN32)
  const fs::path work = WorkDir("bf1943_update");
  fs::path root;
  if (!FetchFile(r, dev, work / "update.zip", why) || !Unpack(work, root, why)) {
    std::error_code ec;
    fs::remove_all(work / "files", ec);  // a checked zip stays for the next try
    return SetState(State::kFailed, TR(why));
  }
  {
    std::lock_guard lock(g_status.mutex);
    g_ready = root;
  }
#else
  const fs::path file = WorkDir("update") / UrlFileName(r.url);
  if (!FetchFile(r, dev, file, why)) return SetState(State::kFailed, TR(why));
  {
    std::lock_guard lock(g_status.mutex);
    g_ready = file;
  }
#endif
  SetState(State::kChecked, TRF("Update ready: version {}", r.version));
}

void Install() {
  SetState(State::kInstalling);
  fs::path ready;
  std::string version;
  {
    std::lock_guard lock(g_status.mutex);
    ready = g_ready;
    version = g_status.version;
  }
  std::error_code ec;
#if defined(_WIN32)
  const fs::path exe_dir = ExecutableDir(), work = WorkDir("bf1943_update");
  const Protected keep = MakeProtected(exe_dir);
  const auto log = LogTo("update");
  InstallResult result;
  if (fs::exists(ready / kFilesList, ec)) {
    // Every file the release lists whose copy here differs (any folder: no list of allowed ones), its file list last.
    std::string error;
    const auto list = ReadManifest(ready / kFilesList, &error);
    if (!list) {
      REXLOG_WARN("BF update: {}: {}", kFilesList, error);
      fs::remove_all(work, ec);
      return SetState(State::kFailed, TR(kListDamaged));
    }
    std::vector<std::string> plan = MissingOrWrong(exe_dir, *list, keep, UINT64_MAX);
    plan.push_back(kFilesList);
    REXLOG_INFO("BF update: v{} lists {} files; {} to install", list->version, list->files.size(), plan.size());
    result = InstallFiles(ready, exe_dir, plan, log);
    if (result.outcome == Outcome::kOk) {
      if (const auto retired = ReadManifest(ready / kRetiredList, &error)) {
        const auto removed = RetireFiles(exe_dir, *retired, *list, keep, log);
        REXLOG_INFO("BF update: {} retired files removed", removed.size());
      } else if (fs::exists(ready / kRetiredList, ec)) {
        REXLOG_WARN("BF update: {}: {} (nothing removed)", kRetiredList, error);
      }
    }
  } else {
    // A release without the list (none of ours from 0.2.0 on): every file but the protected ones, nothing removed.
    std::vector<std::string> plan;
    for (auto& e : fs::recursive_directory_iterator(ready, ec)) {
      if (!e.is_regular_file(ec)) continue;
      const std::string rel = Utf8(fs::relative(e.path(), ready, ec));
      if (SafePath(rel) && !keep(rel)) plan.push_back(rel);
    }
    REXLOG_INFO("BF update: v{} has no {}: its {} files", version, kFilesList, plan.size());
    result = InstallFiles(ready, exe_dir, plan, log);
  }
  if (result.outcome != Outcome::kOk) {
    fs::remove_all(work / "files", ec);  // the checked zip stays for a retry
    REXLOG_WARN("BF update: {}", InstallMessage(result, false));
    return SetState(State::kFailed, InstallMessage(result, true));
  }
  fs::remove_all(work, ec);
#elif defined(__APPLE__)
  // The app is a folder: the checked zip unpacked beside it (same disk, so each rename is one step), then the app
  // moved aside and the new one renamed into its place (allowed while it runs: this program's files stay open until
  // it quits). The old one goes at the next start (CleanUpAfterUpdate).
  const fs::path app = AppBundle();
  if (app.empty()) return SetState(State::kFailed, "Updates install themselves in BF1943 Reborn.app only.");
  // Opened from a download without being moved, macOS runs a read only copy of the app from a hidden folder.
  if (app.string().find("/AppTranslocation/") != std::string::npos)
    return SetState(State::kFailed, "Move BF1943 Reborn to your Applications folder, open it from there, and update again.");
  const fs::path folder = UpdateFolder(app), unpacked = folder / "new", old = folder / "old";
  fs::remove_all(folder, ec);
  if (!fs::create_directories(unpacked, ec)) {
    REXLOG_WARN("BF update: could not make {}: {}", Utf8(unpacked), ec.message());
    return SetState(State::kFailed, "Could not save the update beside the app, so nothing was changed. Is its "
                                    "folder read only?");
  }
  if (!Unzip(ready, unpacked)) {
    fs::remove_all(folder, ec);
    return SetState(State::kFailed, kUnpackFailed);
  }
  fs::path fresh;
  for (auto& e : fs::directory_iterator(unpacked, ec))
    if (e.path().extension() == ".app" && fs::is_regular_file(e.path() / "Contents" / "MacOS" / "bf1943", ec))
      fresh = e.path();
  if (fresh.empty()) {
    fs::remove_all(folder, ec);
    return SetState(State::kFailed, kNoProgram);
  }
  fs::create_directories(old, ec);
  fs::rename(app, old / app.filename(), ec);
  if (ec) {
    REXLOG_WARN("BF update: could not move {} aside: {}", Utf8(app), ec.message());
    fs::remove_all(folder, ec);
    return SetState(State::kFailed, "Could not replace the app with the new version, so nothing was changed.");
  }
  fs::rename(fresh, app, ec);
  if (ec) {
    REXLOG_WARN("BF update: could not move the new app to {}: {}", Utf8(app), ec.message());
    std::error_code e;
    fs::rename(old / app.filename(), app, e);  // the old one back
    return SetState(State::kFailed, "Could not replace the app with the new version, so nothing was changed.");
  }
  fs::remove(ready, ec);
#else
  // The AppImage is one file: the checked download copied beside it (same disk, so the rename is one step), made
  // runnable, and renamed over it (allowed while it runs: this program keeps the old one open until it quits).
  const char* appimage = std::getenv("APPIMAGE");
  if (!appimage || !*appimage) return SetState(State::kFailed, TR("Updates install themselves in the AppImage only."));
  const fs::path target = appimage;
  fs::path tmp = target;
  tmp += ".new";
  if (!fs::copy_file(ready, tmp, fs::copy_options::overwrite_existing, ec)) {
    REXLOG_WARN("BF update: could not write {}: {}", Utf8(tmp), ec.message());
    fs::remove(tmp, ec);
    return SetState(State::kFailed, TR("Could not save the update beside the AppImage, so nothing was changed. Is "
                                       "its folder read only?"));
  }
  fs::permissions(tmp, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read |
                           fs::perms::others_exec, ec);
  bf::reborn::to_the_disk(tmp);  // ours: a power cut a moment later leaves the old one or the new one, whole
  fs::rename(tmp, target, ec);
  if (ec) {
    REXLOG_WARN("BF update: could not rename {} over {}: {}", Utf8(tmp), Utf8(target), ec.message());
    std::error_code e;
    fs::remove(tmp, e);
    return SetState(State::kFailed,
                    TR("Could not replace the AppImage with the new version, so nothing was changed."));
  }
  bf::reborn::name_to_the_disk(target);
  fs::remove(ready, ec);
  setenv("BF_UPDATED_TO", version.c_str(), 1);  // a Flatpak's launcher notes the version it now starts (SpawnSelf)
#endif
  REXLOG_INFO("BF update: v{} installed; restarting", version);
  SetState(State::kInstalled, TRF("Updated to version {}. Restarting...", version));
}

// The first start check (update.h; King Kong's FinishUpdate, task 370 E). Windows only: the AppImage is always whole.
void Finish(const fs::path& state_file) {
#if defined(_WIN32)
  const fs::path exe_dir = ExecutableDir();
  std::error_code ec;
  const std::string text = ReadText(exe_dir / kFilesList);
  if (text.empty()) {
    REXLOG_INFO("BF files check: no {} beside the program (not a packaged release): skipped", kFilesList);
    return;
  }
  // Remembered: this list, in this folder, passed before.
  const std::string passed = Sha256Of(text.data(), text.size()) + "\n" + Utf8(exe_dir) + "\n";
  if (ReadText(state_file) == passed) return;
  auto remember = [&] {
    // Ours: what was read here came from memory, and the disk may not have it yet. Without this a PC whose power goes now has
    // files full of zeros, and no later start looks at them again.
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
    if (const auto listed = ParseManifest(text))
      for (const auto& f : listed->files) bf::reborn::to_the_disk(PathOf(exe_dir, f.path));
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
    fs::create_directories(state_file.parent_path(), ec);
    std::ofstream(state_file, std::ios::binary | std::ios::trunc) << passed;
  };
  std::string error;
  const auto list = ParseManifest(text, &error);
  if (!list) {
    REXLOG_WARN("BF files check: {}: {}", kFilesList, error);
    return;
  }
  if (list->version != BfVersion()) {
    REXLOG_WARN("BF files check: {} is for v{}, this program is v{}: skipped", kFilesList, list->version, BfVersion());
    return;
  }
  const Protected keep = MakeProtected(exe_dir);
  const auto log = LogTo("files check");
  if (const auto retired = ReadManifest(exe_dir / kRetiredList, &error)) {
    const auto removed = RetireFiles(exe_dir, *retired, *list, keep, log);
    if (!removed.empty()) REXLOG_INFO("BF files check: {} retired files removed", removed.size());
  }
  // Every file is read whole, not only those up to 4 MB: a font, the bots' maps or the program itself with a wrong byte is
  // found too. That is 263 MB, 2 s from memory, once for each version. The thread's work and its reads give way to the
  // game's meanwhile, so nobody waits for them; the look for a newer version comes after it.
  SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
  const auto needed = MissingOrWrong(exe_dir, *list, keep, UINT64_MAX);
  SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
  if (needed.empty()) {
    REXLOG_INFO("BF files check: all {} files of v{} are in place", list->files.size(), BfVersion());
    remember();
    return;
  }
  std::string names;
  for (size_t i = 0; i < needed.size() && i < 8; ++i) names += (i ? ", " : "") + needed[i];
  bool fetched = !REXCVAR_GET(bf_update_feed).empty();
#if defined(BF_DEV_TOOLS)
  fetched = fetched || DevUpdateZip();
#endif
  if (!fetched) {  // nothing to download from: the menu says so (game_menu_launcher.inc, DamagedFiles)
    REXLOG_WARN("BF files check: {} files missing or wrong ({}{}), and no update address to fetch them from", needed.size(),
                names, needed.size() > 8 ? ", ..." : "");
    g_status.damaged = int(needed.size());
    return;
  }
  REXLOG_INFO("BF files check: {} files missing or wrong ({}{}): downloading v{} again", needed.size(), names,
              needed.size() > 8 ? ", ..." : "", BfVersion());
  {  // A folder it cannot write to would mean downloading the release at every start for nothing.
    const fs::path probe = exe_dir / "bf-write-test.tmp";
    const bool writable = static_cast<bool>(std::ofstream(probe, std::ios::binary | std::ios::trunc));
    fs::remove(probe, ec);
    if (!writable) {
      REXLOG_WARN("BF files check: the program folder is read only: nothing downloaded");
      return;
    }
  }
  Release r;
  bool dev = false;
#if defined(BF_DEV_TOOLS)
  if (const char* zip = DevUpdateZip()) r.version = BfVersion(), r.url = zip, dev = true;
#endif
  if (!dev) {
    // This version's own release, by its tag (the feed's address with releases/tags/v<version> for releases/latest).
    std::string api = REXCVAR_GET(bf_update_feed);
    api = api.substr(0, api.rfind('/') + 1);
    if (const size_t latest = api.rfind("/latest/"); latest != std::string::npos) api.erase(latest + 1);
    api += std::string("tags/v") + BfVersion();
    std::vector<uint8_t> data;
    if (!HttpGet(api, data, nullptr, nullptr, 20000) || !ParseOurs(std::string(data.begin(), data.end()), r) ||
        r.version != BfVersion()) {
      REXLOG_WARN("BF files check: could not find the v{} release ({}); trying again next start", BfVersion(), api);
      return;
    }
  }
  g_status.finishing = true;
  const fs::path work = WorkDir("bf1943_finish");
  fs::path root;
  std::string why;
  if (!FetchFile(r, dev, work / "update.zip", why) || !Unpack(work, root, why)) {
    g_status.finishing = false;
    fs::remove_all(work / "files", ec);
    REXLOG_WARN("BF files check: {} Trying again next start.", why);
    return;
  }
  const auto result = InstallFromSource(root, exe_dir, *list, needed, log);
  g_status.finishing = false;
  if (result.install.outcome != Outcome::kOk) {
    fs::remove_all(work / "files", ec);
    REXLOG_WARN("BF files check: could not install the files ({}); trying again next start", result.install.path);
    return;
  }
  fs::remove_all(work, ec);
  REXLOG_INFO("BF files check: {} files installed{}", result.installed.size(),
              result.unavailable.empty() ? "" : ", " + std::to_string(result.unavailable.size()) + " not in the release");
  // Files the release itself lacks would only be downloaded again at every start: remembered as checked.
  remember();
#else
  (void)state_file;
#endif
}

#if !defined(_WIN32)
// This program again (the AppImage itself when it runs from one), with the same arguments.
bool SpawnSelf() {
  std::vector<std::string> args;
#if defined(__APPLE__)
  for (int i = 0; i < *_NSGetArgc(); ++i) args.push_back((*_NSGetArgv())[i]);
#else
  {
    std::ifstream cmdline("/proc/self/cmdline", std::ios::binary);
    for (std::string arg; std::getline(cmdline, arg, '\0');) args.push_back(arg);
  }
#endif
  const char* appimage = std::getenv("APPIMAGE");
  // In a Flatpak (TekRantGaming, 13 Nov 2026: "the Linux version of the game should now be a flatpack version") the
  // program is the release's AppImage in the sandbox's data folder, unpacked and started by the package's launcher
  // (tools/linux/flatpak/bf1943-reborn): a sandbox has no FUSE, so the AppImage file cannot start itself there. The
  // launcher names itself in BF_RESTART_WITH, and a restart goes through it.
  const char* launcher = std::getenv("BF_RESTART_WITH");
  std::error_code ec;
#if defined(__APPLE__)
  char own[4096];
  uint32_t own_size = sizeof(own);
  const std::string self = _NSGetExecutablePath(own, &own_size) == 0 ? fs::canonical(own, ec).string() : std::string();
#else
  const std::string self = fs::read_symlink("/proc/self/exe", ec).string();
#endif
  const std::string exe = launcher && *launcher  ? std::string(launcher)
                          : appimage && *appimage ? std::string(appimage)
                                                  : self;
  if (exe.empty()) return false;
  std::vector<char*> argv;
  argv.push_back(const_cast<char*>(exe.c_str()));
  for (size_t i = 1; i < args.size(); ++i) argv.push_back(args[i].data());
  argv.push_back(nullptr);
  // An AppImage sets its own library path again (AppRun); the old one names the copy this program runs from.
#if defined(__APPLE__)
  setenv("BF_RESTARTED_BY", std::to_string(getpid()).c_str(), 1);  // WaitForRestartingProgram
#endif
  std::vector<char*> env;
  for (char** e = environ; *e; ++e)
    if (!((appimage || launcher) && std::strncmp(*e, "LD_LIBRARY_PATH=", 16) == 0)) env.push_back(*e);
  env.push_back(nullptr);
  pid_t pid = 0;
  if (posix_spawn(&pid, exe.c_str(), nullptr, nullptr, argv.data(), env.data()) != 0) {
    REXLOG_WARN("BF restart: could not start {} again", exe);
    return false;
  }
  REXLOG_INFO("BF restart: started again (PID {}, {})", int(pid), exe);
  return true;
}
#endif

}  // namespace

Status& Get() { return g_status; }

void SetProtectedFolders(std::vector<fs::path> folders) {
  std::lock_guard lock(g_protect_mutex);
  g_protect = std::move(folders);
}

void StartInBackground(const fs::path& state_file) {
  if (bf::reborn::split_screen::second()) return;  // ours: the first game updates
  if (g_working.exchange(true)) return;
  std::thread([state_file] {
    Finish(state_file);
    Check();
    g_working = false;
  }).detach();
}

void CheckInBackground() {
  if (bf::reborn::split_screen::second()) return;  // ours: the first game updates
  if (g_working.exchange(true)) return;
  const int s = g_status.state;
  if (s == int(State::kChecked) || s == int(State::kInstalling) || s == int(State::kInstalled)) {
    g_working = false;
    return;
  }
  std::thread([] {
    Check();
    g_working = false;
  }).detach();
}

void InstallInBackground() {
  if (bf::reborn::split_screen::second()) return;  // ours: the first game updates
  if (g_status.state != int(State::kChecked) || g_working.exchange(true)) return;
  std::thread([] {
    Install();
    g_working = false;
  }).detach();
}

bool RelaunchSelf() {
  std::string version;
  {
    std::lock_guard lock(g_status.mutex);
    version = g_status.version;
  }
  // The new program never offers this release again (nor, in developer builds, the developer zip).
#if defined(_WIN32)
  SetEnvironmentVariableA("BF_UPDATED_TO", version.c_str());
#if defined(BF_DEV_TOOLS)
  if (DevUpdateZip()) SetEnvironmentVariableA("BF_DEV_UPDATE_RELAUNCHED", "1");
#endif
#else
  setenv("BF_UPDATED_TO", version.c_str(), 1);
#if defined(BF_DEV_TOOLS)
  if (DevUpdateZip()) setenv("BF_DEV_UPDATE_RELAUNCHED", "1", 1);
#endif
#endif
  return RestartSelf();
}

bool RestartSelf() {
  if (bf::reborn::split_screen::starts_again()) return true;  // ours: the second player's game is started by the first
  bf::reborn::finish_player_files(std::chrono::seconds(10));  // ours: the program that starts reads the settings
  bf::reborn::give_way_to_the_next_start();                   // ours: it waits until this one has ended
#if defined(_WIN32)
  // The program file by its path (the command line's first word can be relative), the same command line and folder.
  wchar_t exe[MAX_PATH];
  const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  std::wstring command = GetCommandLineW();
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(n && n < MAX_PATH ? exe : nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                      &si, &pi)) {
    REXLOG_WARN("BF restart: could not start the program again ({})", GetLastError());
    return false;
  }
  REXLOG_INFO("BF restart: started again (PID {})", pi.dwProcessId);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return true;
#else
  return SpawnSelf();
#endif
}

#if defined(__APPLE__)
void WaitForRestartingProgram() {
  const char* by_text = std::getenv("BF_RESTARTED_BY");
  if (!by_text || !*by_text) return;
  const pid_t by = pid_t(std::atoi(by_text));
  unsetenv("BF_RESTARTED_BY");  // not passed on to the private match's server or a later restart
  // The program that started this one is its parent until it ends.
  const auto start = std::chrono::steady_clock::now();
  bool ended = getppid() != by;
  while (!ended && std::chrono::steady_clock::now() - start < std::chrono::seconds(30)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ended = getppid() != by;
  }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
  if (ended)
    REXLOG_INFO("BF restart: the program before this one (PID {}) ended {} ms after this one started", int(by),
                ms.count());
  else REXLOG_WARN("BF restart: the program before this one (PID {}) still runs after 30 s: going on (its pipelines "
                   "compile again)", int(by));
}
#endif

void CleanUpAfterUpdate() {
#if defined(_WIN32)
  // On a worker, tried for 20 s: right after an update the program that installed it may still be closing, and its
  // old files are in use until it has. Only the .old copies beside the files the lists name (King Kong's way: a file
  // of the player's is never touched).
  std::thread([] {
    const fs::path exe_dir = ExecutableDir();
    std::vector<Manifest> lists;
    for (const char* name : {kFilesList, kRetiredList})
      if (auto m = ReadManifest(exe_dir / name)) lists.push_back(std::move(*m));
    Manifest self;
    self.files.push_back({"bf1943.exe", 0, ""});  // the program's own, list or not
    lists.push_back(self);
    for (int attempt = 0; attempt < 20; ++attempt) {
      int left = 0;
      for (const auto& m : lists) left += RemoveOldCopies(exe_dir, m);
      if (!left) return;
      std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    REXLOG_WARN("BF update: old files from the last update are still in use; removed at a later start");
  }).detach();
#elif defined(__APPLE__)
  // The app the last update replaced, and an update left half unpacked.
  if (const fs::path app = AppBundle(); !app.empty()) {
    std::error_code ec;
    if (fs::remove_all(UpdateFolder(app), ec) > 0) REXLOG_INFO("BF update: {} removed", Utf8(UpdateFolder(app)));
  }
#else
  // A copy an update could not rename over the AppImage.
  if (const char* appimage = std::getenv("APPIMAGE"); appimage && *appimage) {
    std::error_code ec;
    fs::path tmp = appimage;
    tmp += ".new";
    if (fs::remove(tmp, ec)) REXLOG_INFO("BF update: a half installed update removed ({})", Utf8(tmp));
  }
#endif
}

bool RequestShaderRebuild(const fs::path& cache_root) {
  std::error_code ec;
  fs::create_directories(cache_root, ec);
  std::ofstream f(cache_root / "shaders-version.txt", std::ios::trunc);
  f << "rebuild\n";
  const bool ok = bool(f);
  REXLOG_INFO("BF shaders: a rebuild asked for in Settings{}: the next start deletes the shader cache and builds it again",
              ok ? "" : " (the marker could not be written)");
  return ok;
}

bool ShaderRebuildRequested(const fs::path& cache_root) {
  std::ifstream f(cache_root / "shaders-version.txt");
  std::string line;
  std::getline(f, line);
  return line.rfind("rebuild", 0) == 0;
}

bool PrepareShadersAfterUpdate(const fs::path& cache_root, const std::string& prepared_for) {
  // Every update deletes the player's shaders and builds a fresh set, without exception (TekRantGaming, 16 Nov 2026:
  // "make sure if the game is updated it removes it shader chashe and builds a fresh batch of shaders"; 17 Nov 2026,
  // after players' black bars went away with a cache deleted by hand: "every single update that we release going
  // forward has to automatically wipe everyone's shaders and rebuild them"). Until v0.4.7 King Kong's rule kept the
  // cache and made every pipeline again over it. Deleted here, at the start, before PrepareShaders writes this
  // version's list and before the renderer opens its storage:
  // - renderer: the renderer's storage (5841097E.pipelines: the shaders and pipelines of this version's list and those
  //   learned in play) and its pipeline caches beside it (5841097E.vkcache and .weather.vkcache, the driver's binaries);
  // - shaders: the prepared shaders (shareable/5841097E.xsh and the preparation's marker, so they are prepared again).
  // Two markers say which version the cache was made by, and either one differing deletes it:
  // - the settings' shaders_prepared_for (written once the shader page has compiled them all);
  // - the cache's own shaders-version.txt (since v0.4.7.4), so a cache is deleted even when the settings file was
  //   lost, reset or copied from elsewhere, and a cache with no marker at all (made before v0.4.7.4) is never kept.
  // The shader page then compiles every pipeline of this version's list from nothing. A page left before its end keeps
  // the old settings marker, so the next start is an update again; the cache is not deleted twice for one version
  // (cleared-for.txt), so that start goes on over what this version made.
  const fs::path nxr = cache_root / "renderer";
  const fs::path shaders = cache_root / "shaders";
  const fs::path cleared = nxr / "cleared-for.txt";
  const fs::path stamp = cache_root / "shaders-version.txt";
  std::error_code ec;
  auto read_line = [](const fs::path& p) {
    std::ifstream f(p);
    std::string line;
    std::getline(f, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    return line;
  };
  auto write_stamp = [&] {
    fs::create_directories(cache_root, ec);
    std::ofstream(stamp, std::ios::trunc) << BfVersion() << "\n";
  };
  const bool updated = !prepared_for.empty() && prepared_for != BfVersion();
  const std::string made_by = read_line(stamp);
  const bool have_nxr = fs::exists(nxr / "5841097E.pipelines", ec), have_shaders = fs::exists(shaders, ec);
  const bool cache_there = fs::exists(nxr, ec) || have_shaders;
  // Half a cache counts as none (TekRantGaming, 18 Nov 2026: he deleted cache\shaders by hand and the game went on
  // without the shader page, its pipelines made again in a second from the renderer's storage and the driver's
  // cache beside it): either folder gone deletes the other too, and the shader page builds the whole set.
  const bool half = cache_there && have_nxr != have_shaders;
  const bool cache_stale = (cache_there && made_by != BfVersion()) || half;
  if (!updated && !cache_stale) {
    if (made_by != BfVersion()) write_stamp();  // a first start: no cache yet, this version makes it
    return false;
  }
  if (updated && !cache_stale && read_line(cleared) == BfVersion()) {
    REXLOG_INFO("BF update: shaders were prepared for v{}, this is v{}: the cache was deleted for it at an earlier start "
                "whose shader page was left before its end; the shader page goes on",
                prepared_for, BfVersion());
    return true;
  }
  uintmax_t files = 0, bytes = 0;
  bool failed = false;
  for (const fs::path& dir : {nxr, shaders}) {
    if (!fs::exists(dir, ec)) continue;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
      if (it->is_regular_file(ec)) ++files, bytes += it->file_size(ec);
    ec.clear();
    if (fs::remove_all(dir, ec) == static_cast<uintmax_t>(-1) || ec) {
      failed = true;
      REXLOG_WARN("BF update: the old shader cache {} could not be deleted in full: {}", Utf8(dir), ec.message());
      ec.clear();
    }
  }
  fs::create_directories(nxr, ec);
  std::ofstream(cleared, std::ios::trunc) << BfVersion() << "\n";
  write_stamp();
  REXLOG_INFO("BF update: shaders were prepared for v{} and the cache made by v{}, this is v{}{}: the old shader cache "
              "deleted ({} files, {} MB{}); the shader page builds a fresh set",
              prepared_for.empty() ? "(none)" : prepared_for, made_by.empty() ? "(unmarked)" : made_by, BfVersion(),
              half ? fmt::format(" and only its {} folder was there", have_nxr ? "renderer" : "shaders") : "",
              files, bytes >> 20, failed ? ", not all of it" : "");
  // Only a version change says "UPDATED TO VERSION": a lost settings file or half a cache shows the first start's
  // shader page (CheckShadersAfterUpdate: the renderer's storage is gone).
  return updated;
}

}  // namespace bf1943::update

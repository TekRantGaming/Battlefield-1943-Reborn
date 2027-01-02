// The main menu's live picture, Reborn's side (menu_scene.h, docs/r2d/main-menu.md).
#if defined(BF_REBORN_LAYER)

#define BF_REBORN_LOG_CATEGORY "ui"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "second_game.h"

#include <bf/reborn/cache_keeper.h>
#include <bf/reborn/event_countdown.h>
#include <bf/reborn/log.h>
#include <bf/reborn/menu_scene.h>
#include <bf/reborn/scripted_run.h>
#include <bf/reborn/settings.h>
#include <bf/reborn/split_screen.h>

#include "platform/core/thread_name.h"
#include "platform/split/scene.h"
#include "platform/split/screen.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <SDL3/SDL_cpuinfo.h>
#include <SDL3/SDL_power.h>

REXCVAR_DECLARE(std::string, user_data_root);
REXCVAR_DECLARE(std::string, cache_root);

namespace bf::reborn::menu_scene
{
namespace
{

namespace fs = std::filesystem;
namespace scene = bf::split::scene;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr auto kWaitedFor = 120s;  // for so long the loading screen waits for it; then the menu comes, and the scene as soon as it stands
constexpr auto kMustStand = 600s;  // one that has not come by then never will
constexpr auto kFade = 1400ms;     // from the menu's old backdrop to the scene
constexpr auto kSettled = 200ms;   // the menu is up for as long before anything starts
constexpr int kTries = 2;
// Free memory of the PC that it is started with. It and its match took 2,800 at the most on Windows (1 January 2027), and a part of
// that can wait on the disk. Everybody is to have the beach, so this only keeps a PC that is full already from standing still.
constexpr double kRoomMb = 2500;

std::mutex g_mutex; // of what follows
std::condition_variable g_wake;
std::thread g_thread;
std::string g_trouble;
bool g_ends = false;
std::atomic<bool> g_want{false};    // the scene's program is to run
std::atomic<bool> g_gave_up{false}; // it did not come, and is not tried again in this run
std::atomic<bool> g_late{false};    // the menu does not wait for it any longer
std::atomic<std::uint32_t> g_height{0};
std::atomic<std::int64_t> g_started{0};                  // the running scene's start, in ticks of Clock
std::atomic<double> g_expect{20}, g_took{0};             // seconds, from its start to its picture
std::atomic<int> g_kit{1};
constexpr const char *kKitWord = "BF_MENU_SCENE_KIT";

double free_mb()
{
#if defined(BF_DEV_TOOLS)
    // BF_DEV_MENU_SCENE_FREE=<MB>,<s> (tests): a full PC, which has room again after that many seconds.
    static const std::string full = second_game::variable("BF_DEV_MENU_SCENE_FREE");
    static const auto asked = Clock::now();
    if (const auto comma = full.find(','); comma != std::string::npos && Clock::now() - asked < std::chrono::duration<double>(std::atof(full.c_str() + comma + 1)))
        return std::atof(full.c_str());
#endif
#if defined(_WIN32)
    MEMORYSTATUSEX state{};
    state.dwLength = sizeof(state);
    return GlobalMemoryStatusEx(&state) ? double(state.ullAvailPhys) / 1048576 : 0;
#else
    std::ifstream info("/proc/meminfo");
    for (std::string line; std::getline(info, line);)
        if (line.starts_with("MemAvailable:"))
            return std::atof(line.c_str() + 13) / 1024;
    return 0;
#endif
}

// ---- its map ----

#include <bf/reborn/game/menu_scene_map.inc>

// ---- its folder ----

fs::path folder() { return fs::path(REXCVAR_GET(user_data_root)) / "menu_scene"; }

// The picture is the player's own: their preset. What costs twice for the same picture is left out.
void write_settings(const fs::path &from, const fs::path &to, std::uint32_t height)
{
    second_game::Lines now;
    for (const auto &[key, value] : second_game::read_lines(from / "bf1943-settings.txt"))
        if (!second_game::who_line(key))
            now[key] = value;
    now["player_name"] = "Main menu";
    now["player_name_chosen"] = "1";
    now["frame_rate"] = "60";
    now["vsync"] = "off";
    static constexpr std::pair<const char *, const char *> kIts[] = {
        {"bf_music_volume", "0"}, {"bf_voices_volume", "0"}, {"bf_voiceover_volume", "0"}, {"bf_voice_volume", "0"},
        {"bf_menu_sounds", "false"}, {"bf_menu_music", "false"}, {"bf_voice_mode", "off"}, {"bf_discord_status", "false"},
        {"bf_temporal", "off"}, {"native_x_renderer_frame_generation", "false"},
        {"bf_performance_metrics", "off"}, {"bf_master_volume", "0"}};
    for (const auto &[key, value] : kIts)
        now[std::string("cvar.") + key] = value;
    // The sun stands behind the soldier: the middle tones a little up, for his face.
    const auto gamma = now.find("cvar.bf_gamma");
    now["cvar.bf_gamma"] = std::to_string(std::clamp(1.15 * (gamma == now.end() ? 1.0 : std::atof(gamma->second.c_str())), 0.5, 1.5));
    // On a 4K screen 1440 lines, made larger: nobody walks up to this picture, and the card stays quiet.
    if (height > 1500)
    {
        now["cvar.native_x_renderer_scaling"] = "fsr";
        const char *mode = std::getenv("BF_DEV_MENU_SCENE_SIZE");  // for tests: quality, balanced, performance
        now["cvar.bf_upscaler_mode"] = mode ? mode : "quality";
        if (const auto aa = now.find("cvar.bf_post_aa"); aa == now.end() || aa->second.empty() || aa->second == "off")
            now["cvar.bf_post_aa"] = "fxaa";
    }
    second_game::write_lines(to / "bf1943-settings.txt", now);
}

bool start_it(std::uint32_t height, std::string *why)
{
    const fs::path from = REXCVAR_GET(user_data_root), to = folder();
    std::error_code error;
    fs::create_directories(to, error);
    // Up to 0.4.9.1 a picture of it was kept here.
    std::error_code none;
    for (fs::directory_iterator it(to, none), end; !none && it != end; it.increment(none))
        if (const std::string name = it->path().filename().string(); name.starts_with("still") && name.ends_with(".jpg"))
        {
            std::error_code gone;
            fs::remove(it->path(), gone);
        }
    if (error)
        return *why = "no folder for it: " + error.message(), false;
    second_game::lend_cache(REXCVAR_GET(cache_root), to / "cache");
    note_lent_cache(to / "cache");
    write_settings(from, to, height);
    if (!write_map(to / "maps"))
        return *why = "its map cannot be written", false;
    if (!scene::make(why))
        return false;
    scene::link()->block()->sound.store(0);

    bf::split::Link::Start start;
    for (const std::string &word : second_game::words())
        if (!word.starts_with("--bf_online_host") && !word.starts_with("--bf_backend_registry"))
            start.words.push_back(word);
    for (const std::string &word : second_game::hidden_words(to))
        start.words.push_back(word);
    // It meets nobody: no sign in, no list, no news, and every socket of its match stays on this PC.
    for (const char *word : {"--bf_online_host=127.0.0.1", "--bf_backend_registry=off"})
        start.words.push_back(word);
    start.words.push_back("--bf_maps_dir=" + (to / "maps").string());
    start.drops = [](const std::string &name) { return second_game::drops(name) || name == "BF_SPLIT_PADS"; };
    start.env = second_game::told_by_test("BF_SCENE_");
    for (const auto &[name, value] : {std::pair{scene::kWord, "1"}, std::pair{"BF_LOOPBACK_ONLY", "1"}, std::pair{"BF_SPLIT_GUEST", "1"},
                                      std::pair{"BF_NEWS_NO_VIDEO", "1"}, std::pair{"BF_RENDER_PRIORITY", "0"}})
        start.env.emplace_back(name, value);
    start.env.emplace_back(kKitWord, std::to_string(g_kit.load()));
    start.below_normal = true;
    bf::split::Link *const link = scene::link();
    bf::split::Block &b = *link->block();
    b.asks.store(0);
    b.focused.store(1); // its game does not wait for a window
    b.want_width.store(0);
    b.want_height.store(0);
    b.moves.read.store(b.moves.written.load());
    if (!link->start(start, why))
        return false;
    scene::set_alive(true);
    return true;
}

void end_it()
{
    if (bf::split::Link *const link = scene::link(); link && scene::alive())
    {
        scene::set_alive(false);
        link->end(0); // nothing of it is worth waiting for
    }
}

// ---- the thread that starts and ends it ----

// What the first game unpacks was whole when a scene stood with this very program: nothing of it is made now, and the scene
// starts at once. After an update, or with another cache, it waits until the unpacking is over (second_game::unpacked).
std::string this_program()
{
#if defined(_WIN32)
    wchar_t name[1024];
    const DWORD length = GetModuleFileNameW(nullptr, name, 1024);
    const fs::path file(std::wstring(name, length));
#else
    std::error_code none;
    const fs::path file = fs::read_symlink("/proc/self/exe", none);
#endif
    std::error_code error;
    const auto size = fs::file_size(file, error);
    const auto time = fs::last_write_time(file, error);
    return error ? std::string() : std::format("{} {} {}", size, time.time_since_epoch().count(), REXCVAR_GET(cache_root));
}

fs::path lent_file() { return folder() / "unpacked.txt"; }

bool lent_before()
{
    static const bool before = [] {
        std::ifstream in(lent_file(), std::ios::binary);
        const std::string was{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()}, is = this_program();
        std::error_code error;
        return !is.empty() && was == is && fs::exists(fs::path(REXCVAR_GET(cache_root)) / "extracted", error);
    }();
    return before;
}

void note_lent()
{
    if (const std::string is = this_program(); !is.empty() && !lent_before())
        std::ofstream(lent_file(), std::ios::binary | std::ios::trunc) << is;
}

// It stands. (BF_DEV_MENU_SCENE_SLOW: a test's slow PC, it comes that many seconds after its start at the earliest.)
bool ready()
{
    static const double slow = std::atof(second_game::variable("BF_DEV_MENU_SCENE_SLOW").c_str());
    return scene::ready() &&
           (slow <= 0 || std::chrono::duration<double>(Clock::now().time_since_epoch() - Clock::duration(g_started.load())).count() >= slow);
}

void keep()
{
    bf::name_this_thread("BF Scene");
    Clock::time_point started{}, wanted_since{}, again{}, stood_at{};
    int tries = 0, troubles = 0;
    bool lent = false, stood = false;
    std::unique_lock lock(g_mutex);
    while (!g_ends)
    {
        g_wake.wait_for(lock, 100ms);
        if (g_ends)
            break;
        lock.unlock();
        std::string trouble;
        const auto now = Clock::now();
        if (!g_want.load())
        {
            wanted_since = {};
            if (scene::alive())
            {
                end_it();
                if (stood)
                    stood = false, tries = troubles = 0;
                REXLOG_INFO("menu scene: ended");
            }
        }
        else if (scene::alive())
        {
            bf::split::Link *const link = scene::link();
            if (!link->runs())
            {
                scene::set_alive(false);
                trouble = "it ended by itself, code " + std::to_string(link->exit_code());
                stood = false;
            }
            else if (!stood && ready())
            {
                stood = true, stood_at = now;
                g_late.store(false);
                g_took.store(std::chrono::duration<double>(now - started).count());
                note_lent();
                REXLOG_INFO("menu scene: it stands, {:.1f} s after its start", std::chrono::duration<double>(now - started).count());
            }
            else if (!stood && now - started > kWaitedFor && !g_late.exchange(true))
            {
                REXLOG_WARN("menu scene: not there after two minutes; the menu comes without it, and it goes on loading");
            }
            else if (!stood && now - started > kMustStand)
            {
                end_it();
                trouble = "it did not come within ten minutes";
                tries = kTries;             // nobody waits for that twice
                g_took.store(std::chrono::duration<double>(now - started).count());
            }
        }
        else if (!g_gave_up.load() && now >= again)
        {
            if (wanted_since == Clock::time_point{})
                wanted_since = now;
            lent = lent || lent_before() || second_game::unpacked(REXCVAR_GET(cache_root));
            if (lent && now - wanted_since > kSettled && free_mb() < kRoomMb)
            {
                if (!g_late.exchange(true))
                    REXLOG_WARN("menu scene: only {} MB of the PC's memory are free; it comes as soon as there are {}", int(free_mb()), int(kRoomMb));
                again = now + 5s;
            }
            else if (lent && now - wanted_since > kSettled)
            {
                stood = false;
                started = now;
                g_started.store(now.time_since_epoch().count());
                ++tries;
                const scene::Card card = scene::card();
                if (start_it(g_height.load(), &trouble))
                    REXLOG_INFO("menu scene: started, program {}; {} MB of the PC's {} are free, {} threads, a card {} with {} MB{}", scene::link()->second_pid(),
                                int(free_mb()), SDL_GetSystemRAM(), SDL_GetNumLogicalCPUCores(), card.own ? "of its own" : "of the processor", card.memory >> 20,
                                on_battery() ? ", on battery" : "");
            }
        }
        if (!trouble.empty())
        {
            REXLOG_WARN("menu scene: {}", trouble);
            again = Clock::now() + 3s; // the loading screen is up meanwhile
            ++troubles;
            if (troubles > 2 * kTries || tries >= kTries)
                g_gave_up.store(true);
        }
        lock.lock();
        if (!trouble.empty())
            g_trouble = trouble;
        else if (stood)
        {
            g_trouble.clear();
            // One that ends again and again soon after it came is given up as well.
            if (now - stood_at > 60s)
                tries = troubles = 0;
        }
    }
    lock.unlock();
    end_it();
}

} // namespace

// ---- the program that draws it ----

bool mine() { return scene::mine(); }

std::uint16_t match_port()
{
#if defined(_WIN32)
    const unsigned long id = GetCurrentProcessId() / 4;
#else
    const unsigned long id = static_cast<unsigned long>(getpid());
#endif
    return std::uint16_t(18500 + id % 400); // a player's own begin at 18300
}

void board() { event_countdown::paint_on(board_face()); }

void tell_ready()
{
    REXLOG_INFO("menu scene: ready");
    scene::tell_ready();
}

fs::path stands_file(bool anew)
{
    const fs::path file = fs::path(REXCVAR_GET(user_data_root)) / "stands.txt";
    std::error_code error;
    if (anew)
        fs::remove(file, error);
    return file;
}

int kit()
{
    const std::string word = second_game::variable(kKitWord);
    return word.empty() ? 1 : std::clamp(std::atoi(word.c_str()), 0, 2);
}

bool resting()
{
    const bf::split::Block *const b = bf::split::block();
    return b && b->resting.load() != 0;
}

float sound()
{
    const bf::split::Block *const b = bf::split::block();
    return b && b->want_width.load() ? float(b->sound.load()) : 0;
}

// ---- the program with the menu ----

namespace
{
// A test that asks for something else gets no second game beside it.
bool never()
{
    static const bool out = mine() || split_screen::second() || (scripted_run() && second_game::variable("BF_DEV_MENU_SCENE") != "1");
    return out;
}
} // namespace

bool expected() { return !never() && !g_gave_up.load() && !g_late.load(); }
bool refused() { return scene::refused(); }
bool stands() { return scene::alive() && ready(); }
double took() { return g_took.exchange(0); }

void expect(double seconds)
{
    if (seconds > 1)
        g_expect.store(std::min(seconds, 120.0));
}

float progress()
{
    if (stands())
        return 1;
    if (!scene::alive())
        return 0;
    const double t = std::chrono::duration<double>(Clock::now().time_since_epoch() - Clock::duration(g_started.load())).count() / g_expect.load();
    // Past nine tenths it goes on, slower and slower: nobody knows the rest.
    return float(t < 0.9 ? t : 1 - 0.1 * std::exp(-(t - 0.9) * 2));
}

void look(const Now &now)
{
    if (never())
        return;
    const bool may = now.in_menus && !refused();
    g_kit.store(now.kit, std::memory_order_relaxed);
    if (bf::split::Link *const link = scene::link())
        link->block()->sound.store(std::uint32_t(std::clamp(now.sound, 0.0f, 100.0f))), link->block()->resting.store(now.resting);
    if (may && !g_want.load() && !g_gave_up.load())
    {
        std::lock_guard lock(g_mutex);
        if (!g_thread.joinable())
            g_thread = std::thread(keep);
    }
    if (g_want.exchange(may) != may)
        g_wake.notify_one();
    scene::set_wanted(may && now.main_menu);
}

void picture_height(std::uint32_t height) { g_height.store(height, std::memory_order_relaxed); }

void end()
{
    g_want.store(false);
    scene::set_wanted(false);
    std::thread thread;
    {
        std::lock_guard lock(g_mutex);
        g_ends = true;
        thread = std::move(g_thread);
    }
    g_wake.notify_one();
    if (thread.joinable())
        thread.join();
}

float shown()
{
    static std::uint64_t count = 0;
    static Clock::time_point last{}, began{};
    const auto now = Clock::now();
    if (const std::uint64_t drawn = scene::drawn(); drawn != count)
    {
        if (now - last > 300ms)
            began = now;
        count = drawn;
        last = now;
    }
    if (!count || now - last > 300ms || !scene::wanted() || !ready())
        return 0;
    const float at = std::clamp(std::chrono::duration<float>(now - began) / std::chrono::duration<float>(kFade), 0.0f, 1.0f);
    return at * at * (3 - 2 * at);
}

std::string trouble()
{
    std::lock_guard lock(g_mutex);
    return g_trouble;
}

bool runs() { return scene::alive(); }

bool on_battery()
{
#if defined(BF_DEV_TOOLS)
    if (std::getenv("BF_DEV_BATTERY")) // tests: this PC has none
        return true;
#endif
    return SDL_GetPowerInfo(nullptr, nullptr) == SDL_POWERSTATE_ON_BATTERY;
}

std::atomic<bool> g_front{true};
void note_front(bool front) { g_front.store(front, std::memory_order_relaxed); }
bool window_in_front()
{
#ifdef _WIN32
    const HWND front = GetForegroundWindow();
    DWORD process = 0;
    if (front)
        GetWindowThreadProcessId(front, &process);
    return process == GetCurrentProcessId() && !IsIconic(front);
#else
    return g_front.load(std::memory_order_relaxed);
#endif
}

} // namespace bf::reborn::menu_scene
#endif

// The start and the end of our renderer in the host program, each frame's present, and the pages before the game
// (docs/app-render.md).
//
// The game: one HostSession (port/renderer/draw/src/session.h) on the game's window, made on the UI thread before the
// guest starts, and used by the thread that plays the game's calls (bind_play.h). At Present 82160850 the front buffer
// goes through the gamma ramp and the scaling into the swap chain's image, Reborn's overlay is drawn over it, and the
// frame's submit carries the swap chain's semaphores (port/renderer/features/present, task T-0210).
//
// The pages before the game: a small device of their own on the same window, on the UI thread, gone before the
// session is made.
#include <bf/app/app_host.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include <bf/reborn/linux_window.h>
#include <bf/runtime/log.h>

#include "bind_features.h"
#include "bind_library_list.h"
#include "bind_play.h"
#include "bind_render.h"
#include "bind_render_begin.h"
#include "bind_render_calls.h"
#include "bind_render_load.h"
#include "bind_render_feel.h"
#include "bind_render_log.h"
#include "bind_render_pictures.h"
#include "bind_render_session.h"
#include "bind_render_show.h"
#include "bind_render_sizes.h"
#include "bind_render_split.h"
#include "bind_render_submits.h"
#include "bind_render_times.h"
#include "give_back.h"
#include "large_memory.h"
#include "reborn_net.h"
#include "platform/screens/row.h"
#include "platform/split/scene.h"
#include "platform/split/screen.h"
#include "renderer/device/src/context.h"
#include "renderer/draw/src/session.h"
#include "renderer/features/api/api.h"
#include "renderer/features/hud/game/hud_game.h"
#include "renderer/features/present/src/chain.h"
#include "renderer/features/present/src/frame_times.h"
#include "renderer/features/present/src/overlay.h"
#include "renderer/features/present/src/pregame.h"
#include "renderer/features/present/src/presenter.h"
#include "renderer/features/present/src/rules.h"
#include "renderer/features/temporal/upscaler.h"
#include "renderer/sync/src/cores.h"
#include "renderer/sync/src/gamma.h"
#include "renderer/sync/src/thread_name.h"

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace bf::app::render
{
namespace
{

namespace backend = bf::render::backend;
namespace present = bf::render::present;
using bf::render::draw::HostSession;
using bf::runtime::LogLevel;
using bf::runtime::write_log;

constexpr u32 kPhysicalView = 0xA0000000;
constexpr u64 kPhysicalBytes = 0x20000000;

const char *setting(const char *name)
{
    const char *value = std::getenv(name);
    return value && *value ? value : nullptr;
}

std::string milliseconds(double value)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.2f", value);
    return text;
}

void log_backend(int level, const char *text)
{
    const LogLevel to = level <= 0 ? LogLevel::info : level == 1 ? LogLevel::warn : LogLevel::error;
    bf::runtime::log_message(to, "render: {}", {std::string_view(text)});
}

backend::Window native_window(void *handle)
{
    backend::Window window;
#if defined(_WIN32)
    window.kind = backend::WindowKind::kWin32;
    window.display = GetModuleHandleW(nullptr);
    window.window = handle;
#else
    if (const auto *const from = static_cast<const bf::reborn::LinuxWindow *>(handle))
    {
        window.kind = from->surface ? backend::WindowKind::kWayland : backend::WindowKind::kXcb;
        window.display = from->display;
        window.window = from->surface;
        window.xcb_window = from->window;
    }
#endif
    return window;
}

bool client_size(void *handle, u32 &width, u32 &height)
{
    width = height = 0;
#if defined(_WIN32)
    RECT rect{};
    if (!handle || !GetClientRect(static_cast<HWND>(handle), &rect))
        return false;
    width = u32(rect.right - rect.left);
    height = u32(rect.bottom - rect.top);
#else
    const std::uint64_t now = handle ? static_cast<const bf::reborn::LinuxWindow *>(handle)->pixels.load() : 0;
    width = u32(now >> 32);
    height = u32(now);
#endif
    return width && height;
}

// A picture whose image of the window is late (Presenter::wait_first): so many microseconds are waited for it without V-Sync
// once the card is through with the frame two back. BF_RENDER_IMAGE_FIRST, for a measurement: another time, or -1 for no such
// wait at all, so that each such picture is copied to the window.
std::atomic<int> g_image_first{1000};

// What the presenter needs for an image of the window that never comes (docs/renderer-backend.md).
void image_rules(present::PresenterConfig &presenter, [[maybe_unused]] const StartOptions &options)
{
    // BF_RENDER_IMAGE_FENCE=0, the way back: the driver tells the card when an image of the window is free. Else the
    // program does, so that an image that never comes holds up nothing.
    const char *const fence = setting("BF_RENDER_IMAGE_FENCE");
    presenter.image_fence = !(fence && fence[0] == '0');
    // BF_RENDER_IN_ORDER=0, the way back: such a picture's submit waits on the card until the program gives the word. The
    // game's memory follows the same switch (port/renderer/draw/src/session.cpp).
    const char *const in_order = setting("BF_RENDER_IN_ORDER");
    presenter.in_order = !(in_order && in_order[0] == '0');
    // BF_RENDER_WINDOW_COPY=1, for a measurement: every picture is copied to the window.
    const char *const copy = setting("BF_RENDER_WINDOW_COPY");
    presenter.copy_all = copy && copy[0] == '1';
    // BF_RENDER_DXGI=0, the way back: without V-Sync the driver shows the pictures on every screen. 1: through DXGI on a screen
    // with HDR with any card, 2: on any screen.
    if (const char *const dxgi = setting("BF_RENDER_DXGI"))
        presenter.dxgi = dxgi[0] == '0'   ? present::DxgiUse::kNever
                         : dxgi[0] == '2' ? present::DxgiUse::kAlways
                                          : present::DxgiUse::kHdr;
    if (const char *const first = setting("BF_RENDER_IMAGE_FIRST"))
        g_image_first.store(std::atoi(first));
#if !defined(_WIN32)
    presenter.vsync_mailbox = options.linux_vsync_mailbox; // as the original: a hidden window must not hold up the game
    // SDL's flags: hidden, minimized or occluded, as the desktop tells it. A HWND answers by itself (Surface::state).
    if (const auto *const from = static_cast<const bf::reborn::LinuxWindow *>(options.window))
        presenter.window_there = [from] { return from->pixels.load() != 0; };
#endif
}

// The picture has the size of the window's surface, whatever was asked for. The window goes by the same one, and the
// menus with it (SurfaceSize). The thread that draws.
void match_window([[maybe_unused]] void *handle, [[maybe_unused]] u32 width, [[maybe_unused]] u32 height,
                  [[maybe_unused]] const present::PassTarget &got)
{
#if !defined(_WIN32)
    static bf::reborn::SurfaceSize size;
    const u64 pixels = u64(got.width) << 32 | got.height;
    const auto told = reborn_render().surface_has;
    if (!told || !size.other(u64(width) << 32 | height, pixels, std::chrono::steady_clock::now()))
        return;
    write_log(LogLevel::warn, "render: the window's surface has {} x {}, and SDL says {} x {}: the window goes by its surface",
              got.width, got.height, width, height);
    told(*static_cast<const bf::reborn::LinuxWindow *>(handle), pixels);
#endif
}

std::filesystem::path program_folder()
{
#if defined(_WIN32)
    std::wstring name(32768, L'\0');
    name.resize(GetModuleFileNameW(nullptr, name.data(), DWORD(name.size())));
    return std::filesystem::path(name).parent_path();
#else
    std::error_code error;
    return std::filesystem::read_symlink("/proc/self/exe", error).parent_path();
#endif
}

// ---- the program's priority ----

// The whole program runs one step above normal while it draws the game. Other programs that fill every processor kept
// one of the game's own threads ready but without a processor for up to a second, and the whole game stood for it
// (docs/app-render.md, "The long stops"). Its threads that make pipelines stay at the priority of everybody else
// (pipelines.cpp). A program that was started with another priority keeps it, and BF_RENDER_PRIORITY=0 is for a
// measurement without this.
[[maybe_unused]] bool g_raised = false; // Linux gives no program more than its share without rights

void raise_program()
{
#if defined(_WIN32)
    const char *const own = std::getenv("BF_RENDER_PRIORITY");
    if (g_raised || (own && own[0] == '0') || GetPriorityClass(GetCurrentProcess()) != NORMAL_PRIORITY_CLASS)
        return;
    g_raised = SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS) != 0;
    write_log(g_raised ? LogLevel::info : LogLevel::warn, "render: the program {} one step above normal priority",
              g_raised ? "runs" : "could not be put");
#endif
}

void lower_program()
{
#if defined(_WIN32)
    if (g_raised)
        SetPriorityClass(GetCurrentProcess(), NORMAL_PRIORITY_CLASS);
    g_raised = false;
#endif
}

// ---- the driver's calls ----

// The calls that record and submit are made by a thread of their own (port/renderer/backend/calls.h), so that the thread that
// draws has time for the next draw. Only where the program has processors to spare: with fewer than six the two would take
// each other's place, and the game's threads'. And only while no limit holds the frames (bind_render_calls.h).
// BF_RENDER_CALLS, for a test: 0 never, 1 always, 2 by need on any PC.
enum : int { kCallsNever, kCallsAlways, kCallsByNeed };
struct Calls
{
    bool raise_priority = false;
    int way = kCallsNever;
    CallThreadNeed need;
    u32 frames = 0, rested = 0; // since the log's last line
    std::atomic<int> asked{-1}; // by the measurement in bind_render_feel.h: a way, from the next frame on
} g_calls;

void start_call_thread(HostSession &session, bool raise_priority)
{
    constexpr u32 kProcessors = 6;
    g_calls.raise_priority = raise_priority;
    const char *const wanted = setting("BF_RENDER_CALLS");
    g_calls.way = wanted ? std::clamp(std::atoi(wanted), 0, 2) : bf::processor_cores() < kProcessors ? kCallsNever : kCallsAlways;
    if (g_calls.way != kCallsNever)
        session.set_call_thread(true, raise_priority);
}

// Between two frames, on the drawing thread.
void switch_call_thread(HostSession &session, bool vsync)
{
    if (g_calls.asked.load(std::memory_order_relaxed) >= 0) [[unlikely]]
    {
        g_calls.way = g_calls.asked.exchange(-1);
        session.set_call_thread(g_calls.way != kCallsNever, g_calls.raise_priority);
    }
    if (const bool wanted = g_calls.need.frame(frame_was_held(vsync)); g_calls.way == kCallsByNeed)
        session.rest_call_thread(!wanted);
    ++g_calls.frames;
    g_calls.rested += session.call_thread().running() && session.call_thread().resting();
}

// ---- the shaders and pipelines ----

// What the next map is drawn with is made ahead of what the others are. Under the session's lock, at each present. Gives
// the api's count of the maps that were named, as far as the session knows them.
u32 tell_map_locked(HostSession &session)
{
    u32 told = 0;
    bf::render::api::next_map(&told);
    if (const auto next = reborn_render().next_map)
        session.set_next_map(bf_shaders::MapBit(next()));
    return told;
}

// How far the pipelines of the storage are, for Reborn's pages. Its shader page waits for what the menu is drawn with.
// Once the player goes to a match, the level's first pictures and most of the rest of that map count as well: the join
// waits for them (D134), and so does the page when it still stands. A map that nobody here knows waits for all of them,
// after the page has had the time to see the end of its part.
void tell_storage(const HostSession &session, u32 maps_told)
{
    // From where a join waits to the level's first picture the game needs 3.4 s and more, and the threads that make
    // pipelines go on meanwhile, beside the load (docs/r2d/platform.md, "Speed").
    constexpr double kRestOfJoin = 2000.0; // ms
    const bf::render::draw::StoredPipelines &stored = session.stored_pipelines();
    constexpr u32 kPageLooks = 60; // presents
    static u32 since_menu = 0;
    since_menu += since_menu < kPageLooks && stored.page.finished;
    const bool of_map = session.next_map() != 0;
    const auto part = of_map || since_menu == kPageLooks ? stored.both() : stored.page;
    // What the map needs may rest in the driver's store, made long ago, so it is not in what the parts still have to make.
    const bool enough = of_map ? stored.page.finished && !session.next_map_first() && session.next_map_ms() < kRestOfJoin
                               : part.finished;
    bf::render::api::set_storage_progress(part.asked, part.made + part.failed, 1, enough, maps_told);
    // Those the driver refused, for Reborn's menu and its reports.
    static u32 told = 0;
    for (const u32 failed = stored.both().failed + stored.drawn_failed; told < failed; ++told)
        bf::render::api::note_failed_pipeline();
}

// The translations are our own (port/renderer/shaders): each is made from the game's microcode when a draw first asks
// for it, and its pipelines when a draw first draws with them. The storage of Reborn's first start (shader_prep.cpp),
// which every run adds to, names those that a run will ask for. The session makes the translations here on all threads,
// about 0.2 s for the whole game, and the pipelines beside the game's start, so that no draw of a match waits for one.
// Under the session's lock. BF_RENDER_STORAGE=0, for a test: none of them is made before a draw asks.
bool has_storage(const std::filesystem::path &cache_root)
{
    const char *const wanted = setting("BF_RENDER_STORAGE");
    return !cache_root.empty() && !(wanted && wanted[0] == '0' && !wanted[1]);
}

void open_storage(HostSession &session, const std::filesystem::path &cache_root)
{
    std::string error;
    // What every player's first match would find out draw by draw (port/renderer/shaders/setup/matched_lists.py).
    const std::filesystem::path given = program_folder() / "data" / "shaders" / "5841097E.matched";
    if (!session.open_pipelines(cache_root / "renderer" / "5841097E.pipelines", &error, given))
        write_log(LogLevel::warn, "render: this run adds nothing to the list of the game's pipelines: {}", error);
    const bf_shaders::CacheOwner owner = session.stored_pipelines().cache;
    bf::render::api::set_driver_changed(owner == bf_shaders::CacheOwner::kOtherCard ||
                                        owner == bf_shaders::CacheOwner::kOtherDriver);
    tell_storage(session, tell_map_locked(session));
}

// What the player is at: the threads that make pipelines leave the processors to the game, and freed memory goes back where
// nobody plays. Under the session's lock, at each present, as is the next.
void tell_place_locked(HostSession &session, u64 number)
{
    using Scene = bf::render::draw::Pipelines::Scene;
    static Scene scene = Scene::kMenu;
    // The end of a loading screen is seen at once, for the memory that goes back there.
    if (reborn_render().place && number % (scene == Scene::kLoading ? 4 : 64) == 0)
    {
        const std::string place = reborn_render().place();
        scene = place == "menu" ? Scene::kMenu : place.starts_with("loading") ? Scene::kLoading : Scene::kPlay;
        session.set_scene(scene);
    }
    const bf::render::draw::StoredPipelines &stored = session.stored_pipelines();
    give_back_step(stored.finished() + stored.rest_made, scene == Scene::kMenu      ? Where::kMenu
                                                         : scene == Scene::kLoading ? Where::kLoading
                                                                                    : Where::kPlay);
}

// BF_RENDER_MATCH_USED=<folder>, for the list that comes with the program (port/renderer/shaders/setup/matched_lists.py):
// what a run is drawn with at each place (RebornRender::place) goes into <folder>/<place>-<process>.matched.
void note_drawn_locked(HostSession &session, u64 number)
{
    static const char *const folder = setting("BF_RENDER_MATCH_USED");
    const auto place = reborn_render().place;
    if (!folder || !place || number % 64 != 0)
        return;
#if defined(_WIN32)
    const unsigned long process = GetCurrentProcessId();
#else
    const long process = long(getpid());
#endif
    session.note_drawn_in(std::filesystem::path(folder) / (place() + "-" + std::to_string(process) + ".matched"));
}

// ---- when a picture goes to the driver ----

// At once. BF_RENDER_PRESENT_DONE, for a measurement: 0 to 3, a present::ShowWhen. A thread of NVIDIA's driver asks the
// clock without a pause while the card is behind. Whether one of the other ways lets it sleep is not settled
// (docs/r2d/core.md).
present::ShowWhen show_when()
{
    const char *const set = setting("BF_RENDER_PRESENT_DONE");
    return set && set[0] >= '0' && set[0] <= '3' ? present::ShowWhen(set[0] - '0') : present::ShowWhen::kAtOnce;
}

// ---- the graphics card's memory ----

std::atomic<backend::Device *> g_card{nullptr}; // it lives until the process ends (stop)

// What this program has of the card's memory and what the system lets it have, over the heaps that lie on the card, as
// NativeXRenderer answers it (Device::QueryVideoMemory), as the system said last. From any thread.
bool card_memory(bf::render::api::VideoMemory *out)
{
    const backend::Device *const card = g_card.load(std::memory_order_acquire);
    if (!card)
        return false;
    const backend::CardMemory memory = card->known_memory();
    card->ask_memory(); // for the next time
    *out = {};
    out->heap_size = memory.heap;
    out->used = memory.used;
    out->budget = memory.budget;
    return out->heap_size > 0;
}

// ---- the game's present ----

// How long a frame of the game waits for others at most (docs/app-render.md, "The long stops"): for the overlay, whose
// last frame is drawn once more; for the picture before it, which the driver still has; and for that picture again when
// it stood already, about a frame of a 60 Hz screen, so that the game does not run ahead without a limit.
constexpr std::chrono::milliseconds kOverlayWait{4}, kPictureWait{100}, kPictureStands{16};
constexpr int kOverlaySkips = 32;
// The first frames of the game are not shown until the first overlay is there: its textures are made again for this device,
// and with nothing to draw once more the game's own start would be seen under the menu that hides it. So many at most.
constexpr int kOverlayFirst = 240;

// The card's clock hears of each command buffer that goes to the card.
struct CardClock final : public HostSession::SubmitListener
{
    present::CardTimer timer;
    void begun(VkCommandBuffer commands, bool) override { timer.begin(commands); }
    void ending(VkCommandBuffer commands, bool) override { timer.end(commands); }
    void submitted(u64 point) override { timer.submitted(point); }
};

struct Showing
{
    void *window = nullptr;
    present::Chain chain;
    present::Overlay overlay;
    present::Presenter presenter;
    CardClock card;
    ShowThread thread; // not running: our drawing thread presents itself
    // Of a split screen (bind_render_split.h). At most one of them, and none when the game is alone.
    std::unique_ptr<SplitFirst> first_game;
    std::unique_ptr<SplitSecond> second_game; // the window is not shown, and there is no swap chain
    MenuScene scene;                          // behind the main menu
    TestPictures pictures;
    bool vsync = false; // Reborn's V-Sync as last given to the presenter
    bool overlay_asked = false; // for the frame after `number`
    bool overlay_late = false;  // the last frame had none in time
    int overlay_skips = 0;      // so many frames do not wait for it
    bool overlay_came = false;  // the first one, or the word that there is none
    int overlay_waits = 0;      // so many of the first frames are not shown, for it has not come yet
    bool small_card = false; // present::small_card
    bool stands = false; // the driver still had the last picture when the game's frame was through with its wait
    u64 number = 0; // of the last frame's swap
    u64 shown = 0, hidden = 0, no_picture = 0, late = 0;
    u64 closer = 0; // at the last line of the log: Presenter::Stats::closer
    u64 images_late = 0, image_waits = 0, copied = 0; // the same: the images of the window that were waited for
    double image_ms = 0.0;
    present::Presenter::Stats first; // then
    present::LastFront front;
    std::chrono::steady_clock::time_point logged{};
    FrameCounts at_log;
    int mode_told = -1; // limit_by_screen's line of the log: the present mode, and the two limits
    double screen_limit_told = 0.0, own_limit_told = 0.0;
};

std::atomic<bool> g_started{false};
std::atomic<bool> g_ends{false}; // the player closed the program: whatever becomes of the card, they are told nothing

// Once the card stood for 30 s and the device counts as lost. Reborn's message and the end of the game are the work of the
// window's thread, and that one may stand too: a call into the driver can stand with a lock that every other call needs
// (docs/r2d/platform.md, "When the window stands too"). So this looks whether that thread still answers, and later whether
// the end gets anywhere. If not the program ends here. It counts looks and no time, so a PC that sleeps ends nothing.
void see_to_the_end(const RebornRender &reborn)
{
    using namespace std::chrono_literals;
    constexpr int kAnswers = 10, kEnds = 90; // seconds
    static std::atomic<bool> answers{false};
    const auto ask = [to = reborn.on_window_thread] { to([] { answers.store(true); }); };
    try
    {
        std::thread(ask).detach(); // it may not come back
    }
    catch (const std::system_error &)
    {
        ask();
    }
    for (int looks = 0; !answers.load() && !g_ends.load(); ++looks)
    {
        if (looks == kAnswers * 10)
            reborn.end_at_once(std::format("the graphics card stood for good, and the window's thread has not answered for "
                                           "{} s since", kAnswers), true);
        std::this_thread::sleep_for(100ms);
    }
    while (!g_ends.load()) // the player reads the message
        std::this_thread::sleep_for(1s);
    for (int looks = 0; looks < kEnds; ++looks) // the player's files may take a minute (title_app.cpp)
        std::this_thread::sleep_for(1s);
    reborn.end_at_once(std::format("the graphics card stood for good, and the program has not come to its end for {} s since",
                                   kEnds), false);
}

// By the thread that found it, which may be the backend's watch: whoever draws may stand in the driver.
void tell_of_lost_card()
{
    if (g_ends.load())
        return;
    write_log(LogLevel::error, "render: the GPU device is lost");
    // For the next start (help_after_lost_cards of title_app.cpp).
#if defined(_WIN32)
    const wchar_t *const file = _wgetenv(L"BF_RENDER_LOST_FILE"); // a player's folder may have any letters
    std::FILE *const f = file && *file ? _wfopen(file, L"ab") : nullptr;
#else
    const char *const file = std::getenv("BF_RENDER_LOST_FILE");
    std::FILE *const f = file && *file ? std::fopen(file, "ab") : nullptr;
#endif
    if (f)
        {
            std::fputs("lost\n", f);
            std::fclose(f);
        }
    const RebornRender &reborn = reborn_render();
    if (reborn.device_lost)
        reborn.device_lost();
    // Not after a reset by Windows: then every call into the driver comes back.
    const backend::Device *const card = g_card.load();
    if (!card || !card->stuck() || !reborn.on_window_thread || !reborn.end_at_once)
        return;
    try
    {
        std::thread([&reborn] {
            name_this_thread("BF Last End");
            see_to_the_end(reborn);
        }).detach();
    }
    catch (const std::system_error &)
    {
    }
}
std::unique_ptr<Showing> g_showing;
std::thread g_opening; // of the storage, joined by stop

// V-Sync that the driver does not keep by waiting for the screen, which is MAILBOX (always so on Linux, and wherever FIFO
// lost the window's images): the game's frame limit keeps it then, or the card would draw pictures that nobody sees. At
// each frame.
void limit_by_screen(Showing &show)
{
    const RebornRender &reborn = reborn_render();
    if (!reborn.screen_limit)
        return;
    const VkPresentModeKHR mode = show.presenter.mode();
    const double screen = show.vsync && !show.presenter.paced() && reborn.screen_rate ? reborn.screen_rate() : 0.0;
    const double own = reborn.screen_limit(screen);
    const bool by_screen = screen > 0 && own <= 0;
    begin_follow(by_screen);
    if (show.shown < 60 || (int(mode) == show.mode_told && screen == show.screen_limit_told && own == show.own_limit_told))
        return; // the screen's rate is known some frames after the first
    show.mode_told = int(mode);
    show.screen_limit_told = screen;
    show.own_limit_told = own;
    const auto number = [](double fps) {
        char text[32];
        std::snprintf(text, sizeof(text), "%.4g", fps);
        return std::string(text);
    };
    const std::string limit = by_screen  ? number(screen) + ", as many as the screen shows"
                              : own > 0 ? number(own) + ", the frame limit of the settings"
                                        : std::string("no limit");
    write_log(LogLevel::info, "render: V-Sync {}, present mode {}; frames a second at most: {}", show.vsync ? "on" : "off",
              mode == VK_PRESENT_MODE_IMMEDIATE_KHR ? "IMMEDIATE"
              : mode == VK_PRESENT_MODE_MAILBOX_KHR ? "MAILBOX"
              : mode == VK_PRESENT_MODE_FIFO_KHR    ? "FIFO"
                                                    : "FIFO_RELAXED",
              limit);
}

// A line of what was drawn, so that a wrong picture can be told from no picture: at the first frames, then every ten
// seconds.
void log_frames(Showing &show)
{
    const auto now = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(now - show.logged).count();
    if (show.shown != 1 && show.shown != 60 && seconds < 10.0)
        return;
    const FrameCounts counts = frame_counts();
    const FrameCounts &old = show.at_log;
    const u64 frames = std::max<u64>(1, counts.frames - old.frames);
    std::string refused;
    for (u32 i = 0; i < FrameCounts::kResults; ++i)
    {
        const u64 added = counts.results[i] - old.results[i];
        if (!added || i == u32(bf::render::draw::DrawResult::kDrawn))
            continue;
        refused += refused.empty() ? "" : ", ";
        refused += bf::render::draw::draw_result_name(bf::render::draw::DrawResult(i));
        refused += " " + std::to_string(added);
    }
    write_log(LogLevel::info,
              "render: frame {}, {} ms a frame; a frame: {} draws, {} drawn, {} of a command buffer, {} clears, {} "
              "resolves, {} submits; since the last line: not drawn: {}; {} draws waited {} ms for their pipelines "
              "(the longest of all {} ms); recorded calls lost {}, unknown buffers {}, "
              "frames without a picture {}, not shown {}, {} more while the driver held a picture; the longest "
              "time between two pictures {} ms; the stream {} KB a frame, waited for {} times a frame; a draw's pipeline "
              "was missing in {} pictures",
              counts.frames, milliseconds(show.logged.time_since_epoch().count() ? seconds * 1000.0 / double(frames) : 0),
              (counts.draws - old.draws) / frames, (counts.drawn - old.drawn) / frames,
              (counts.replayed - old.replayed) / frames, (counts.clears - old.clears) / frames,
              (counts.resolves - old.resolves) / frames, (counts.submits - old.submits) / frames,
              refused.empty() ? std::string("none") : refused, counts.waits - old.waits,
              milliseconds(counts.waited_ms - old.waited_ms), milliseconds(counts.longest_wait_ms),
              counts.recorded_lost - old.recorded_lost, counts.runs_unknown - old.runs_unknown, show.no_picture,
              show.hidden, show.late, milliseconds(show.thread.longest_gap()),
              (counts.stream_bytes - old.stream_bytes) / frames / 1024, (counts.slept - old.slept) / frames,
              counts.late_frames - old.late_frames);
    if (show.first_game)
        if (const auto share = show.first_game->share(); share.pictures != decltype(share.pictures){})
        {
            std::string others = std::to_string(share.pictures[1]);
            for (int i = 2; i < split::players(); ++i)
                others += ", " + std::to_string(share.pictures[std::size_t(i)]);
            write_log(LogLevel::info, "render: split screen: {} pictures of the first player since the last line and {} of the others; the "
                      "first waited for the card to do theirs in {} of them, {} ms each", frames, others, share.waits,
                      milliseconds(share.waits ? share.ms / double(share.waits) : 0.0));
        }
    if (const std::string late = late_repeats(); !late.empty())
        bf::runtime::log_message(LogLevel::info,
                                 "render: features drew without these since the last line, their pipelines were not there: {}",
                                 {std::string_view(late)});
    if (const std::string stands = standing_pipelines(); !stands.empty())
        bf::runtime::log_message(LogLevel::info, "render: pipelines that stand: {}", {std::string_view(stands)});
    if (const std::string times = average_frame(); !times.empty())
        bf::runtime::log_message(LogLevel::info, "render: a frame's time since the last line: {}", {std::string_view(times)});
    if (g_calls.way == kCallsByNeed && g_calls.frames)
        write_log(LogLevel::info, "render: the thread of the driver's calls rested in {}% of the frames since the last line",
                  g_calls.rested * 100 / g_calls.frames);
    g_calls.frames = g_calls.rested = 0;
    if (counts.matched_asked)
        write_log(LogLevel::info,
                  "render: shaders that know their textures: {}% of the draws with a pixel shader since the last line, "
                  "which were {}% of all; {} of {} made in {} "
                  "ms (the longest {} ms), {} of them from the driver's results, {} refused, {} past the limits; {} draws "
                  "had one before the pipeline itself was made; {} pipelines are drawn with as they are",
                  counts.pixels > old.pixels ? (counts.matched - old.matched) * 100 / (counts.pixels - old.pixels) : 0,
                  counts.drawn > old.drawn ? (counts.pixels - old.pixels) * 100 / (counts.drawn - old.drawn) : 0,
                  counts.matched_made, counts.matched_asked, milliseconds(counts.matched_ms),
                  milliseconds(counts.matched_longest_ms), counts.matched_cached, counts.matched_refused,
                  counts.matched_over, counts.matched_first - old.matched_first, counts.general);
    if (const BeginTimes late = begin_times(); late.frames)
        write_log(LogLevel::info,
                  "render: {} of {} frames began late since the last line, {} ms each; the card has all of a frame {} ms "
                  "after it began and needs {} ms for one; with V-Sync a refresh every {} ms, a frame is to be ready {} "
                  "ms before it, of which the system needs {}; {} refreshes of it because {} pictures were lost so far",
                  late.waited, late.frames, milliseconds(late.waited ? late.ms / double(late.waited) : 0.0),
                  milliseconds(late.lead), milliseconds(late.cost), milliseconds(late.refresh), milliseconds(late.spare),
                  milliseconds(late.ahead), late.more, late.lost);
    if (const auto clock = begin_follows(); clock.refresh > 0)
        write_log(LogLevel::info,
                  "render: the frame limit follows the screen, which refreshes {} times a second; a picture is ready {} "
                  "to {} ms before that; {} frames so far, and it gave up {} times",
                  milliseconds(1000.0 / clock.refresh), milliseconds(clock.least), milliseconds(clock.most), clock.pushed,
                  clock.rested);
    const present::Presenter::Stats &shown = show.presenter.stats();
    if (const u64 first = shown.first - show.first.first)
        write_log(LogLevel::info,
                  "render: for {} of {} pictures the thread waited before their last pass, since their image was late: {} "
                  "ms for the frame two back and {} ms more; {} images had come then",
                  first, frames, milliseconds((shown.first_done_ms - show.first.first_done_ms) / double(first)),
                  milliseconds((shown.first_image_ms - show.first.first_image_ms) / double(first)),
                  shown.first_there - show.first.first_there);
    show.first = shown;
    if (const u64 images = shown.images_late - show.images_late, waits = show.presenter.image_waits() - show.image_waits;
        images || waits || shown.images_lost)
        write_log(LogLevel::info,
                  "render: {} of {} pictures waited for their image of the window since the last line, {} ms each: {} "
                  "were copied to it, for {} the card itself waited, and the thread that draws for {} so far; {} images "
                  "never came so far",
                  images, frames, milliseconds(images ? (shown.image_ms - show.image_ms) / double(images) : 0.0),
                  shown.copied - show.copied, waits, shown.not_copied, shown.images_lost);
    show.images_late = shown.images_late;
    show.image_ms = shown.image_ms;
    show.copied = shown.copied;
    show.image_waits = show.presenter.image_waits();
    const u64 closer = shown.closer;
    if (const ReadTimes read = features_read_times(); read.count)
        write_log(LogLevel::info,
                  "render: {} pictures that the game reads since the last line, each in its memory {} ms after it was "
                  "drawn (the slowest {} ms); the card was held closer behind in {} frames",
                  read.count, milliseconds(read.ms / double(read.count)), milliseconds(read.longest),
                  closer - show.closer);
    show.closer = closer;
    show.logged = now;
    show.at_log = counts;
}

// Nothing was resolved at the game's front buffer: a black screen has to have a line in the log.
void log_front(const present::LastFront &front, u32 address, bool picture)
{
    if (front.tells())
        write_log(LogLevel::warn, "render: nothing was resolved at the front buffer {:08X}: {} frames so far, {} in a "
                  "row{}", address, front.missing(), front.in_a_row(), picture ? "; the last picture stands in" : "");
    else if (front.ended())
        write_log(LogLevel::info, "render: the front buffer {:08X} has a picture again after {} frames", address,
                  front.ended());
}

} // namespace

static const char *scaling_name(const present::Chain &chain)
{
    return !chain.sharpening().active                ? "bilinear, not sharpened"
           : chain.filter() == present::Filter::kFsr ? "AMD FSR 1"
           : chain.filter() == present::Filter::kNis ? "NVIDIA Image Scaling"
                                                     : "AMD CAS";
}

// The filter that takes the picture into the window, and whether NIS runs on this card: Reborn offers it in the row
// Upscaler only where it does, and makes it a new player's choice on an NVIDIA card (NativeXRenderer's D158). It would run on
// any card, but only one of NVIDIA's is offered NVIDIA's (TekRantGaming, 30 December 2026, who saw it on the ROG Ally).
static void tell_scaling(const present::Chain &chain, present::Filter wanted, bool check, const char *card, bool nvidia)
{
    const bool runs = chain.nis_runs();
    if (check || wanted == present::Filter::kNis)
        bf::render::api::set_nis_support(runs && nvidia, card);
    if (!runs)
        write_log(LogLevel::warn, "render: NVIDIA Image Scaling cannot run on this card ({}){}", chain.nis_error(),
                  wanted == present::Filter::kNis ? ": AMD FSR 1 instead" : "");
    write_log(LogLevel::info, "render: scaling to the window: {}{}", scaling_name(chain),
              runs ? "; NVIDIA Image Scaling runs on this card" : "");
}

// The temporal upscalers that the menu may offer: those whose makers' own checks say yes.
static void tell_upscalers(backend::Device &device)
{
    const auto runs = bf::render::features::temporal::which_run(device);
    bf::render::api::set_temporal_support(runs.fsr4, runs.fsr3, runs.xess, runs.dlss);
    write_log(LogLevel::info, "render: temporal upscalers on this card: AMD FSR 3.1 {}, AMD FSR 4 {}, Intel XeSS {}, NVIDIA DLSS {}",
              runs.fsr3 ? "yes" : "no", runs.fsr4 ? "yes" : "no", runs.xess ? "yes" : "no", runs.dlss ? "yes" : "no");
}

bool start(const StartOptions &options, std::string *error)
{
    if (g_started.load())
        return true;
    backend::set_log(log_backend);
    AppHost *host = AppHost::current();
    if (!host)
    {
        *error = "no host";
        return false;
    }
    bf::render::draw::SessionConfig config;
    // BF_RENDER_SET, for a test: a file of prepared shaders, drawn at its own scale.
    if (const char *named = setting("BF_RENDER_SET"))
        config.set_path = named;
    else
    {
        config.scale = float(options.wanted_scale);
        config.scale_y = float(options.wanted_scale_y);
        config.full_scale = float(options.full_scale);
        config.full_scale_y = float(options.full_scale_y);
        config.upscalers = options.upscalers;
        config.upscaler_extensions = options.upscaler_extensions;
        config.chosen_extensions = options.chosen_extensions;
    }
    config.validation = options.validation || setting("BF_RENDER_VALIDATION");
    config.device_index = options.device_index;
    // A new pipeline is made beside the frame, and its draws wait for it. BF_RENDER_WAIT_PIPELINES: the frame waits.
    config.compile_workers = !setting("BF_RENDER_WAIT_PIPELINES");
    // The pixel shaders with the answers about their textures written in (port/renderer/draw/src/matched_pipelines.h).
    // BF_RENDER_MATCH, for a test: 0 none, 2 each made before the draw that asks for it.
    if (!setting("BF_RENDER_MATCH"))
        config.match = 1;
    config.hash_texture_loads = check_wanted();
    config.draws_while_busy = 1536;
    const split::Role role = split::role();
    const bool second = role == split::Role::kSecond;
    config.share_pictures = true; // of a split screen, or of the picture behind the main menu
    if (!second)
        config.window = native_window(options.window);
    features_config(config);
    raise_program(); // before the session's threads are made
#if defined(__linux__)
    large_memory_start(host->virtual_base(), host->physical_base());
#endif
    share_frame_times();
    auto session = std::make_unique<HostSession>();
    const auto begun = std::chrono::steady_clock::now();
    const bf::resources::PhysicalMemory memory{host->virtual_base() + kPhysicalView, kPhysicalBytes};
    for (;; session = std::make_unique<HostSession>())
    {
        reborn_render().pictures.begin(FirstPictures::kGame);
        if (session->create(config, memory, error))
            break;
        if (!reborn_render().pictures.refused(FirstPictures::kGame))
            return false;
    }
    if (options.upscalers && !session->takes_upscalers() && reborn_render().device_plain)
        reborn_render().device_plain();
    const char *const by_frames = setting("BF_RENDER_LIGHT_BY_TIME"); // 0, for a measurement: as the game has it
    session->draws().options().particle_light_by_time = !(by_frames && by_frames[0] == '0');
    session->set_call_thread(false); // it takes the driver's functions with the clocks around them
    clock_submits(session->device());
    time_driver(session->device().fn);
    start_call_thread(*session, options.raise_priority);
    draw_lists_start(options.own_draw_list);
    auto show = std::make_unique<Showing>();
    show->window = options.window;
    if (options.window)
    {
        present::ChainConfig chain;
        chain.filter = present::parse_filter(options.filter);
        chain.sharpness = options.sharpness;
        chain.nis_arch = present::nis_arch_for_vendor(session->device().properties.vendorID);
        present::PresenterConfig presenter;
        presenter.present_mode = options.present_mode;
        presenter.show_when = show_when();
        if (const char *const images = setting("BF_RENDER_IMAGES"))
            presenter.images = std::clamp(u32(std::strtoul(images, nullptr, 10)), 2u, 8u);
        // BF_RENDER_IMAGE_WAIT=driver, for a measurement: the wait for the next image is the driver's.
        const char *const image_wait = setting("BF_RENDER_IMAGE_WAIT");
        presenter.sleep_for_image = !image_wait || std::string_view(image_wait) != "driver";
        image_rules(presenter, options);
        presenter.allocator = &session->allocator();
        backend::Surface *surface = session->surface();
        if (!surface && !second)
        {
            *error = "the session has no surface on the window";
            return false;
        }
        u32 width = options.width, height = options.height;
        client_size(options.window, width, height);
        if (const auto vsync = reborn_render().display_vsync)
            show->vsync = vsync();
        if (!show->chain.create(session->device(), session->allocator(), session->command_pool(), chain, error) ||
            !show->overlay.create(session->device(), session->allocator(), show->chain.passes(), error))
            return false;
        if (second)
        {
            show->second_game = std::make_unique<SplitSecond>();
            if (!show->second_game->start(session->device(), error))
                return false;
        }
        else
        {
            show->presenter.set_storage(show->chain.wants_storage());
            if (!show->presenter.create(session->device(), *surface, width, height, presenter, error))
                return false;
        }
        if (!second)
            show->scene.start(session->device());
        if (role == split::Role::kFirst)
        {
            show->first_game = std::make_unique<SplitFirst>();
            show->first_game->start(session->device());
        }
        // Here a picture that the driver may never show is refused, so that a fault of that kind is seen at once.
        session->device().refuses_open_words = presenter.in_order && presenter.image_fence && reborn_net().developer;
        tell_scaling(show->chain, chain.filter, options.check_nis, session->device_name(),
                     session->device().properties.vendorID == 0x10DE);
        if (options.check_upscalers)
            tell_upscalers(session->device());
        show->small_card = present::small_card(session->device());
        if (show->small_card)
            write_log(LogLevel::info, "render: a small card: the picture behind the gamma ramp has 10 bits a colour, "
                                      "but for Ultra (BF_RENDER_CHAIN=floats turns it off)");
        show->chain.set_filter(bf_features_hud_picture_filter());
    }
    if (show->card.timer.create(session->device()))
        session->add_submit_listener(&show->card);
    if (const char *const own = std::getenv("BF_RENDER_PRESENT_THREAD"); options.window && !second && !(own && own[0] == '0'))
        show->thread.start(show->presenter);
    write_log(LogLevel::info, "render: Vulkan device '{}'", session->device_name());
    write_log(LogLevel::info,
              "render: our renderer draws the game: {} shader translations {}, render scale {} x {}, started in {} ms",
              session->set().size(), config.set_path.empty() ? "made here" : "of " + config.set_path,
              milliseconds(session->render_scale().x), milliseconds(session->render_scale().y),
              milliseconds(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count()));
    if (options.window && !second)
    {
        begin_start(session->device(), options.window, [by = &show->presenter](u64 number, std::chrono::milliseconds patience) {
            return by->seen_within(number, patience);
        });
        feel_start({[by = &show->presenter](int when) { by->set_show_when(present::ShowWhen(when & 3)); },
                    [](int way) { g_calls.asked.store(way); },
                    [thread = &session->call_thread()](u32 looks, u64 part) { thread->tune(looks, part); },
                    [by = &show->presenter](bool on) { by->set_image_fence(on); },
                    [by = &show->presenter, device = &session->device()](bool on) {
                        by->set_in_order(on);
                        device->refuses_open_words = on && reborn_net().developer;
                    },
                    [](int us) { g_image_first.store(us); }});
    }
    g_showing = std::move(show);
    g_card.store(&session->device(), std::memory_order_release);
    session->device().when_lost(tell_of_lost_card);
    bf::render::api::set_video_memory_provider(card_memory);
    bf::render::api::set_card_stands_provider(card_stands);
    // Reborn's shader page asks from the moment there is a renderer, which is now. Until the storage is open it hears
    // that nothing is known yet. It heard "0 of 0, finished" on a PC with three cores (24 Dec 2026): it noted that the
    // shaders were prepared, went away for good, and the first match ran while all 1,976 pipelines were made.
    const bool stored = has_storage(options.cache_root);
    if (stored)
        bf::render::api::set_storage_progress(0, 0, 0, 0);
    attach_session(session.release(), host->virtual_base());
    play_start(options.raise_priority, options.spin_cores);
    // The storage takes a second or less to open: on a thread of its own, beside the guest's start. It has the session's
    // lock before this returns, so the first draw is played when every translation is there and every pipeline is asked
    // for.
    std::promise<void> held;
    std::future<void> begun_opening = held.get_future();
    g_opening = std::thread([&held, stored, root = options.cache_root] {
        name_this_thread("BF Storage");
        std::lock_guard<std::mutex> hold(session_mutex());
        HostSession *const made = bf::app::render::session();
        held.set_value();
        if (made && stored)
            open_storage(*made, root);
    });
    begun_opening.wait();
    g_started.store(true, std::memory_order_release);
    return true;
}

bool started()
{
    return g_started.load(std::memory_order_acquire);
}

void stop()
{
    reborn_render().pictures.end(FirstPictures::kGame);
    if (!g_started.exchange(false))
        return;
    if (g_opening.joinable())
        g_opening.join();
    give_back_end();
#if defined(__linux__)
    large_memory_stop();
#endif
    lower_program();
    play_stop();
    feel_stop();
    begin_stop();
    if (g_showing)
        g_showing->thread.stop();
    // The session is not destroyed: a feature keeps it to the end of the process, and the weather's threads may still
    // make pipelines with its device.
    HostSession *const session = detach_session();
    if (session && session->device().stays())
    {
        // The card holds our last frames for good. The driver would wait for them wherever something of theirs goes, so
        // it all stays as it is, and the program ends.
        write_log(LogLevel::warn, "render: the card stands, so nothing is given back to it");
        (void)g_showing.release();
        return;
    }
    bf::render::features::temporal::settle();
    if (session)
        session->device().graphics.wait_idle();
    if (g_showing && reborn_render().overlay_release)
        reborn_render().overlay_release(g_showing->overlay);
    if (g_showing && session)
    {
        session->remove_submit_listener(&g_showing->card);
        g_showing->card.timer.destroy();
        g_showing->first_game.reset();
        g_showing->second_game.reset();
        g_showing->scene.stop();
        g_showing->presenter.destroy();
        g_showing->overlay.destroy();
        g_showing->chain.destroy();
    }
    g_showing.reset();
}

void end_of_program()
{
    g_ends.store(true);
    if (backend::Device *const card = g_card.load())
        card->end_of_program();
}

bool card_stands()
{
    const backend::Device *const card = g_card.load();
    return card && card->stands();
}

void guest_gamma(u32 (&table)[256], u32 (&pwl)[128][3], u64 &version)
{
    for (u32 i = 0; i < 128; ++i)
    {
        const u32 entry = ((i * 0xFFFF / 0x7F) & ~0x3Fu) | (i < 0x7F ? 0x200u << 16 : 0u);
        for (u32 j = 0; j < 3; ++j)
            pwl[i][j] = entry;
    }
    bf::sync::game_gamma(table);
    version = 1;
}

namespace
{

// Of the picture that this program's match has on the window: all of it, or with two players the half that is its own.
bool picture_size(const Showing &show, u32 &width, u32 &height)
{
    if (split::scene::mine())
        return false; // a picture for behind the main menu
    if (show.second_game)
    {
        const split::Block *const b = split::block();
        if (!b || split::view() != split::View::kHalves)
            return false;
        width = b->want_width.load(), height = b->want_height.load();
        return width && height;
    }
    if (!client_size(show.window, width, height))
        return false;
    if (split::role() == split::Role::kFirst)
    {
        const split::Part half = split::match_part(width, height, 0);
        width = half.width, height = half.height;
    }
    else if (const screens::Spread across = screens::spread_of(width, height))
    {
        width = u32(across.picture_width);
    }
    return true;
}

// The part of the window that the menus have, for the scene behind the main menu.
present::PassTarget behind_menu(present::PassTarget target, const screens::Spread &across)
{
    if (across)
        target.width = u32(across.menu_width);
    return target;
}

void show_frame(Showing *show, u32 texture, u32 fetch1, u32 fetch3, u64 number)
{
    InPhase in(Phase::kShow);
    const RebornRender &reborn = reborn_render();
    // The UI thread builds the overlay's frame. It may be in a call of this renderer, so no lock is held here.
    const OverlayBuilt overlay = [&] {
        InPhase waiting(Phase::kOverlay);
        const auto patience = show->overlay_skips ? std::chrono::milliseconds(0) : kOverlayWait;
        return show->window && reborn.overlay_build ? reborn.overlay_build(patience) : OverlayBuilt::kNone;
    }();
    // One frame waits for an overlay that does not come. Those behind it draw the last one again and do not wait, until one is
    // there in time again, in the frame that asked for it, or so many frames are over.
    const bool late_before = std::exchange(show->overlay_late, overlay == OverlayBuilt::kLate);
    if (show->overlay_late && !show->overlay_skips)
        show->overlay_skips = kOverlaySkips;
    else if (!show->overlay_late && !late_before)
        show->overlay_skips = 0;
    else if (show->overlay_skips)
        --show->overlay_skips;
    if (overlay == OverlayBuilt::kNone)
        show->overlay.forget();
    const bool bare = !show->overlay_came && overlay == OverlayBuilt::kLate && show->overlay_waits < kOverlayFirst;
    if (bare)
        ++show->overlay_waits;
    else if (!std::exchange(show->overlay_came, true) && show->overlay_waits)
        write_log(LogLevel::info, "render: {} frames were not shown before the first overlay", show->overlay_waits);
    show->overlay_asked = false;
    show->number = number;
    // There is a picture to draw into. While the driver still has the last one and gives none the frame is drawn, since
    // the next ones need what it draws, and not shown.
    const auto asked = std::chrono::steady_clock::now();
    show->stands = !show->thread.ready_within(show->stands ? kPictureStands : kPictureWait);
    begin_held(number, asked);
    const bool late = show->stands;
    present::GammaRamp ramp;
    guest_gamma(ramp.table, ramp.pwl, ramp.version);
    if (reborn.gamma)
        reborn.gamma(ramp);
    if (const bool vsync = reborn.display_vsync && reborn.display_vsync(); vsync != show->vsync)
    {
        show->vsync = vsync;
        show->presenter.set_vsync(vsync ? 1 : 0);
    }
    SplitSecond *const second = show->second_game.get();
    if (!second)
    {
        begin_screen(reborn.screen_rate);
        limit_by_screen(*show);
    }
    else if (reborn.screen_limit)
    {
        reborn.screen_limit(0.0); // the settings' own limit alone: the first game's pictures set the pace
    }
    u64 point = 0, early = 0; // of the frame's last submit, and of the one before it when the present waits for that
    bool shown = false;
    {
        std::unique_lock<std::mutex> hold(session_mutex(), std::defer_lock);
        {
            InPhase waiting(Phase::kLock);
            hold.lock();
        }
        HostSession *held = session();
        if (!held)
            return;
        if (u32 w = 0, h = 0; !late && !bare && picture_size(*show, w, h))
        {
            follow_sizes(*held, w, h);
            // A quarter of 1080p has 540 lines, and a TV's players sit far from it. Two players keep the size they know.
            const bool small = split::everybody() > 2 && split::view() == split::View::kHalves;
            bf::render::api::set_hud_lift(small ? std::clamp(720.0f / float(h), 1.0f, 1.3f) : 1.0f);
        }
        frame_features_locked(number);
        tell_storage(*held, tell_map_locked(*held));
        tell_place_locked(*held, number);
        note_drawn_locked(*held, number);
        u32 width = 0, height = 0;
        const bool sized = !late && !bare && (second || client_size(show->window, width, height));
        if (const int soon = g_image_first.load();
            sized && soon >= 0 && show->thread.running() && show->presenter.image_late())
        {
            if (!(early = held->flush())) // the card draws the frame meanwhile
                early = held->last_submit();
            hold.unlock();
            const auto first = std::chrono::steady_clock::now();
            {
                InPhase waiting(Phase::kShown);
                show->presenter.wait_first(std::chrono::microseconds(soon));
            }
            begin_held(number, first);
            {
                InPhase waiting(Phase::kLock);
                hold.lock();
            }
            if (!(held = session()))
                return;
        }
        const bool split = sized && show->thread.running() && show->presenter.wants_early_submit(held->card_behind());
        if (split && !early && !(early = held->flush()))
            early = held->last_submit(); // a submit ended with the frame's last draw
        const VkCommandBuffer commands = sized ? held->frame_commands() : VK_NULL_HANDLE;
        present::PassTarget target;
        if (commands == VK_NULL_HANDLE ||
            !(second ? second->begin(commands, target)
                     : show->presenter.update_size(width, height) && show->presenter.begin(commands, target)))
        {
            held->frame_commands(); // so that there is a submit, whose point the next frames wait for
            point = held->end_frame();
        }
        else
        {
            if (!second)
                match_window(show->window, width, height, target);
            if (show->first_game)
                show->first_game->before(commands, show->chain.passes(), target);
            show->chain.set_ramp(ramp);
            const screens::Spread across = second ? screens::Spread{} : screens::spread_of(target.width, target.height);
            const present::Rect wide{across.picture_x, 0, u32(across.picture_width), target.height};
            const split::Part *const apart = show->first_game ? show->first_game->apart() : nullptr;
            const present::Rect there = apart ? present::Rect{apart->x, apart->y, apart->width, apart->height} : wide;
            show->chain.set_area(across || apart ? &there : nullptr);
            float sharpness = 0.0f;
            if (std::string filter; reborn.scaling && reborn.scaling(filter, sharpness) &&
                                    show->chain.set_scaling(present::parse_filter(filter), sharpness))
            {
                write_log(LogLevel::info, "render: scaling to the window from now on: {}, sharpness {} of 100",
                          scaling_name(show->chain), int(sharpness * 100.0f));
                show->presenter.set_storage(show->chain.wants_storage()); // from the next frame on
            }
            // Ultra is the one preset with shadow maps of four times the size, and whoever wants the most gets the floats.
            show->chain.set_ten_bits(show->small_card && held->shadow_scale() < 4.0f);
            HostSession::FrontBuffer found;
            present::FrontBuffer front;
            const u32 address = bf::device::gpu_address(fetch1 & 0xFFFFF000u);
            bool picture = texture && held->front_buffer(address, found);
            if (const u32 other = texture ? show->front.note(address, found.found) : 0)
                picture = held->front_buffer(other, found);
            if (texture)
                log_front(show->front, address, picture);
            if (picture)
            {
                front.view = found.view;
                front.width = found.width;
                front.height = found.height;
                front.guest_format = fetch1 & 0x3F;
                front.swizzle = (fetch3 >> 1) & 0xFFF;
            }
            else
            {
                ++show->no_picture;
            }
            show->chain.compose(commands, picture ? &front : nullptr, apart ? show->first_game->whole() : target);
            if (split_page())
                show->chain.passes().clear(commands, target, kNothing);
            // Beside a second game only while the first player has the whole window.
            if (!second && (!show->first_game || split::view() != split::View::kHalves))
                show->scene.draw(commands, show->presenter.target_image(), behind_menu(target, across), across.menu_x);
            if (split::scene::mine())
                ; // a picture for behind a menu: no word of its own in it
            else if (overlay == OverlayBuilt::kNew)
                reborn.overlay_draw(show->overlay, commands, show->first_game ? show->first_game->menus(target) : target);
            else if (overlay == OverlayBuilt::kLate)
                show->overlay.draw_again(commands, show->first_game ? show->first_game->menus(target) : target);
            if (show->first_game)
                show->first_game->after(commands, show->presenter.target_image());
            if (second)
            {
                second->end(commands);
                point = held->end_frame();
                second->submitted(point);
            }
            else
            {
                const auto &whole = show->first_game ? show->first_game->whole() : target;
                show->presenter.end(commands, show->pictures.next(*held, whole.width, whole.height));
                const backend::Queue::Wait wait = show->presenter.wait();
                const VkSemaphore signal = show->presenter.signal();
                point = held->end_frame(&wait, 1, &signal, 1);
            }
            if (show->first_game)
                show->first_game->submitted(point);
            show->scene.submitted(point);
            show->chain.close(point);
            show->overlay.close(point);
            shown = true;
        }
        if (shown)
            feel_submitted(number);
        bf::sync::timeline_add(bf::sync::Moment::kPlayed, bf::sync::timeline_now(), number);
        if (begin_submitted(number, point, show->presenter.paced(), show->presenter.tells()))
            held->when_given([number] { begin_given(number); });
        list_memory_locked(*held, number);
        show->card.timer.frame(number);
        switch_call_thread(*held, show->vsync);
        frame_work_locked(*held);
    }
    bf::render::api::note_frame_presented();
    // The image is shown and the card is waited for with no lock held, until it is through with the frame two back (or
    // the one before, D630). With V-Sync on the next frame begins when this one is with the screen: begun before, it
    // would only be older when it is seen.
    const bool handed_over = shown && show->thread.running();
    if (shown)
    {
        if (second)
        {
            second->wait();
            feel_shown(number, std::chrono::steady_clock::now());
        }
        else if (handed_over)
        {
            const bool paced = show->presenter.paced();
            show->presenter.submitted(point, number, early);
            show->thread.show(number);
            const auto handed = std::chrono::steady_clock::now();
            if (paced)
                show->stands = !show->thread.finish_within(kPictureWait);
            show->presenter.wait_for_frames_in_flight();
            if (show->first_game)
                show->first_game->let_others();
            begin_held(number + 1, handed);
        }
        else
        {
            show->presenter.present(point);
            feel_shown(number, std::chrono::steady_clock::now());
            if (show->first_game)
                show->first_game->let_others();
        }
        ++show->shown;
        reborn_render().pictures.shown(FirstPictures::kGame);
        log_frames(*show);
    }
    else
    {
        if (second)
            second->wait();
        else
            show->presenter.hidden(point);
        if (show->first_game)
            show->first_game->not_shown();
        ++(late ? show->late : show->hidden);
    }
    if (!handed_over)
        bf::render::api::note_frame_shown();
    double card_ms = 0.0;
    for (u64 finished = 0; show->card.timer.take(finished, card_ms);)
    {
        card_frame_ended(finished, card_ms);
        begin_card(card_ms);
        feel_card(finished, card_ms);
    }
}

} // namespace

void frame_reads_back(u32 depth)
{
    if (Showing *const show = g_showing.get())
        show->presenter.note_read_back(depth);
}

void overlay_ahead()
{
    Showing *const show = g_showing.get();
    if (!show || show->overlay_asked || !show->window || !started() || swaps_issued() <= show->number)
        return;
    show->overlay_asked = true;
    if (const auto ask = reborn_render().overlay_ask)
        ask();
}

void present_frame(u32 texture, u32 fetch1, u32 fetch3, u64 number)
{
    Showing *show = g_showing.get();
    if (!started() || !show)
        return;
    show_frame(show, texture, fetch1, fetch3, number);
    our_frame_ended(number);
    if (!show->thread.running())
        note_load();
}

ShowCounts show_counts()
{
    Showing *const show = g_showing.get();
    if (!show)
        return {};
    show->thread.finish();
    const present::Presenter &by = show->presenter;
    return {show->shown,
            show->hidden,
            show->no_picture,
            show->late,
            by.stats().rebuilt,
            by.swapchain().extent.width,
            by.swapchain().extent.height,
            by.paced()};
}

// ---- the pages before the game ----

namespace
{

struct Pages
{
    void *window = nullptr;
    backend::Instance instance;
    backend::Surface surface;
    backend::Device device;
    backend::Allocator allocator;
    backend::CommandPool pool;
    present::PreGame pregame;
    std::unique_ptr<SplitFirst> first_game;   // of a split screen, as the game's
    std::unique_ptr<SplitSecond> second_game; // its passes and overlay, in the place of `pregame`
    MenuScene scene;                          // behind the main menu
    TestPictures pictures;
    present::Passes passes;
    present::Overlay over;

    present::Overlay &overlay() { return second_game ? over : pregame.overlay(); }
    ~Pages()
    {
        if (device.graphics.handle)
            device.graphics.wait_idle();
        scene.stop();
        first_game.reset();
        second_game.reset();
        over.destroy();
        passes.destroy();
        // In the reverse order. The overlay's textures are Dear ImGui's, which makes them again on the next device.
        pregame.destroy();
        pool.destroy();
        allocator.destroy();
        device.destroy();
        surface.destroy();
        instance.destroy();
    }
};
std::unique_ptr<Pages> g_pages;

} // namespace

bool finds_card(const StartOptions &options)
{
    backend::Instance instance;
    backend::Device device;
    backend::DeviceConfig config;
    config.index = options.device_index;
    return instance.create({}, nullptr) && device.create(instance, config, nullptr);
}

bool pages_start(const StartOptions &options, std::string *error)
{
    if (g_pages)
        return true;
    if (!options.window)
    {
        *error = "no window";
        return false;
    }
    backend::set_log(log_backend);
    backend::InstanceConfig instance;
    instance.validation = options.validation;
    if (const char *card = setting("BF_RENDER_CARD"))
        instance.pretend = card;
    backend::DeviceConfig device;
    device.index = options.device_index;
    std::unique_ptr<Pages> pages;
    for (;;)
    {
        reborn_render().pictures.begin(FirstPictures::kPages);
        pages = std::make_unique<Pages>();
        pages->window = options.window;
        const bool second = split::role() == split::Role::kSecond;
        device.surface = second ? nullptr : &pages->surface;
        device.share_pictures = true; // split screen may be turned on while these pages are up
        if (pages->instance.create(instance, error) &&
            (second || pages->surface.create(pages->instance, native_window(options.window), error)) &&
            pages->device.create(pages->instance, device, error))
            break;
        if (!reborn_render().pictures.refused(FirstPictures::kPages))
            return false;
    }
    if (!pages->allocator.create(pages->device) || !pages->pool.create(pages->device, pages->device.graphics))
    {
        *error = "no allocator or command pool";
        return false;
    }
    u32 width = options.width, height = options.height;
    client_size(options.window, width, height);
    present::PresenterConfig presenter;
    presenter.present_mode = options.present_mode;
    image_rules(presenter, options);
    presenter.allocator = &pages->allocator;
    if (split::role() == split::Role::kSecond)
    {
        pages->second_game = std::make_unique<SplitSecond>();
        if (!pages->passes.create(pages->device, pages->allocator, pages->pool, present::NisArch::kNvidia, error) ||
            !pages->over.create(pages->device, pages->allocator, pages->passes, error) ||
            !pages->second_game->start(pages->device, error))
            return false;
    }
    else if (!pages->pregame.create(pages->device, pages->allocator, pages->pool, pages->surface, width, height, presenter,
                                    error))
        return false;
    g_pages = std::move(pages);
    g_pages->scene.start(g_pages->device);
    write_log(LogLevel::info, "render: the pages before the game are drawn by '{}'",
              std::string_view(g_pages->device.properties.deviceName));
    return true;
}

void pages_frame()
{
    Pages *pages = g_pages.get();
    if (!pages)
        return;
    const RebornRender &reborn = reborn_render();
    // Nothing is behind these pages, so they wait for the overlay as long as it takes.
    const bool overlay =
        reborn.overlay_build && reborn.overlay_build(std::chrono::hours(1)) == OverlayBuilt::kNew;
    if (pages->second_game)
    {
        const VkCommandBuffer commands = pages->pool.begin();
        present::PassTarget target;
        const bool drawn = pages->second_game->begin(commands, target);
        if (drawn)
        {
            static constexpr float kBlack[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            pages->passes.clear(commands, target, split_page() ? kNothing : kBlack);
            if (overlay)
                reborn.overlay_draw(pages->over, commands, target);
            pages->second_game->end(commands);
        }
        const u64 point = pages->pool.submit(commands);
        pages->passes.close(point);
        pages->over.close(point);
        if (drawn)
            pages->second_game->submitted(point);
        pages->second_game->wait();
        reborn.pictures.shown(FirstPictures::kPages);
        return;
    }
    if (const bool first = split::role() == split::Role::kFirst; first != bool(pages->first_game))
    {
        if (first)
        {
            pages->first_game = std::make_unique<SplitFirst>();
            pages->first_game->start(pages->device);
        }
        else
        {
            pages->device.wait_idle();
            pages->first_game.reset();
        }
    }
    u32 width = 0, height = 0;
    client_size(pages->window, width, height);
    const bool shown = pages->pregame.frame(
        width, height, [&](VkCommandBuffer commands, const present::PassTarget &target, present::Overlay &over) {
            match_window(pages->window, width, height, target);
            present::PassTarget own = target;
            if (pages->first_game)
                pages->first_game->before(commands, pages->pregame.passes(), own);
            if (!pages->first_game || split::view() != split::View::kHalves)
            {
                const screens::Spread across = screens::spread_of(target.width, target.height);
                pages->scene.draw(commands, pages->pregame.presenter().target_image(), behind_menu(target, across), across.menu_x);
            }
            if (overlay)
                reborn.overlay_draw(over, commands, pages->first_game ? pages->first_game->menus(own) : own);
            if (pages->first_game)
                pages->first_game->after(commands, pages->pregame.presenter().target_image());
        });
    if (pages->first_game)
        shown ? pages->first_game->submitted(pages->pregame.point()) : pages->first_game->not_shown();
    if (shown)
        pages->scene.submitted(pages->pregame.point());
    reborn.pictures.shown(FirstPictures::kPages);
}

void pages_stop()
{
    reborn_render().pictures.end(FirstPictures::kPages);
    if (!g_pages)
        return;
    if (reborn_render().overlay_release)
        reborn_render().overlay_release(g_pages->overlay());
    g_pages.reset();
}

} // namespace bf::app::render

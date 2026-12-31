// Reborn's side of our renderer (docs/app-render.md): its settings, its calls to the renderer's interface
// (port/renderer/features/api) and its overlay. app_build.py links this file only with Reborn's code, compiled with
// Reborn's flags for each variant.
//
// - The start: Reborn's app calls native_x_renderer::Initialize once the title is attached and before the guest runs.
//   The provider here makes the session (bind_render.cpp) on the game's window with Reborn's settings.
// - The pages before the game: StartPreGamePresenter, PresentPreGameFrame and StopPreGamePresenter.
// - The overlay: Dear ImGui's frame is built on the UI thread, as the SDK's UISystem::DrawOverlays builds it for
//   NativeXRenderer, and drawn on the thread that presents.
// - What Reborn's code asks of the renderer that runs (bf/reborn/graphics.h): the gamma ramp, and the wait for the GPU,
//   which its frame rate code asks for.
//
// The repository's compile check sees this file without BF_REBORN_LAYER, as an empty unit.
#if defined(BF_REBORN_LAYER)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

#include <imgui.h>
#include <vulkan/vulkan_core.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <bf/reborn/display_mode.h>
#include <bf/reborn/frame_beat.h>
#include <bf/reborn/graphics.h>
#include <bf/reborn/host.h>
#include <bf/reborn/linux_window.h>
#include <bf/reborn/overlay.h>
#include <bf/reborn/player_file.h>
#include <bf/reborn/split_screen.h>

#include "platform/screens/row.h"
#include <bf/reborn/tick_files.h>
#include <bf/reborn/upscaler_files.h>
#include <bf/reborn/window.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "../src/bind_render.h"
#include "../src/bind_render_begin.h"
#include "platform/split/screen.h"
#include "renderer/features/api/api.h"
#include "renderer/features/present/game/overlay_imgui.h"
#include "renderer/features/present/src/chain.h"
#include "renderer/features/present/src/rules.h"
#include "renderer/features/temporal/upscaler.h"

REXCVAR_DECLARE(std::int32_t, video_mode_width); // shared_settings.cpp
REXCVAR_DECLARE(std::int32_t, video_mode_height);
REXCVAR_DECLARE(double, video_mode_refresh_rate);
REXCVAR_DECLARE(bool, vsync);
REXCVAR_DECLARE(std::string, native_x_renderer_scaling); // port/renderer/features/api/settings.cpp
REXCVAR_DECLARE(double, native_x_renderer_sharpness);
REXCVAR_DECLARE(std::string, native_x_renderer_present_mode);
REXCVAR_DECLARE(bool, native_x_renderer_linux_vsync_mailbox);
REXCVAR_DECLARE(double, native_x_renderer_resolution_scale);
REXCVAR_DECLARE(double, native_x_renderer_upscale_ratio);
REXCVAR_DECLARE(bool, native_x_renderer_fill_screen);
REXCVAR_DECLARE(double, native_x_renderer_aspect);
REXCVAR_DECLARE(bool, native_x_renderer_raise_priority);
REXCVAR_DECLARE(int32_t, native_x_renderer_spin_cores);
REXCVAR_DECLARE(bool, native_x_renderer_check_nis);
REXCVAR_DECLARE(bool, native_x_renderer_check_temporal);
REXCVAR_DECLARE(std::string, cache_root); // the program's folder of what it can make again
REXCVAR_DECLARE(std::int32_t, vulkan_device); // Reborn's gpu_preference.cpp: the player's card or Reborn's choice, or -1
REXCVAR_DECLARE(double, native_x_renderer_hitch_ms);
REXCVAR_DECLARE(bool, native_x_renderer_hide_hud); // the benchmark's camera path and Reborn's free camera set it
// Not in Reborn. Its menu writes the kept answer of which upscalers run on this card (patch 0150).
REXCVAR_DEFINE_STRING(bf_upscaler_device, "all", "BF1943",
                      "The temporal upscalers that the graphics card's device is made for, so that they can be chosen while "
                      "the game runs: all, or fsr, xess and dlss, each with a comma behind it (read at startup)");
// Not in Reborn. For a player whose picture is wrong or whose game ends: from the next start on.
REXCVAR_DEFINE_BOOL(bf_own_draw_list, true, "BF1943",
                    "The game's loop over a list of draws is the port's own, which is faster; off: the game's own loop");

namespace bf1943
{
extern std::atomic<std::uint64_t> g_throttle_total_us, g_limit_waited_us; // frame_rate.cpp
void NoteThrottleWait(std::uint64_t us);
bool TwoFramesInFlight();                                                                        // frame_throttle.cpp
void GameFrame(const std::uint8_t *base, void (*hand_over)(void *what), void *what);             // frame_stats.cpp
namespace benchmark
{
enum class Phase; // benchmark.h: 0 no run, 1 its match is hosted and joined
Phase PhaseNow();
} // namespace benchmark
namespace diagnostics
{
const char *SceneName();
}
namespace lang
{
enum class Lang : int;
Lang Current();                     // lang.cpp: English, French, German, Italian, Spanish, Japanese
const char *T(const char *english);
}
std::string LoadedLevelFolder();                                                                 // shader_prep.cpp
std::uint64_t LevelLoadCount();                                                                  // auto_join.cpp
std::string LevelFilesFolder(const std::string &folder);                                         // level_variants.cpp
}
void SetFrameRate(double fps); // frame_rate.cpp

namespace
{

namespace api = bf::render::api;
namespace render = bf::app::render;
namespace present = bf::render::present;
namespace temporal = bf::render::features::temporal;

// ---- the overlay ----

std::mutex g_drawer_mutex;
rex::ui::ImGuiDrawer *g_drawer = nullptr; // written on the UI thread
rex::ui::Window *g_window = nullptr;
ImDrawData *g_frame = nullptr; // the frame overlay_build took last
render::OverlayHand<ImDrawData> g_hand; // from the UI thread, which makes it

class Overlay final : public bf::reborn::OverlayRenderer
{
public:
    void attach(rex::ui::ImGuiDrawer *drawer) override
    {
        std::lock_guard<std::mutex> hold(g_drawer_mutex);
        g_drawer = drawer;
    }
    void request_paint() override {} // every present draws the overlay again
    bool can_draw(bool in_game, bool &no_card) override;
};

void overlay_ask()
{
    if (!g_hand.ask())
        return; // the UI thread still makes the last one, or nobody took it
    rex::ui::ImGuiDrawer *drawer;
    rex::ui::Window *window;
    {
        std::lock_guard<std::mutex> hold(g_drawer_mutex);
        drawer = g_drawer;
        window = g_window;
    }
    // The UI thread's queue runs every call that it took, at the program's end too.
    if (!drawer || !window || !drawer->HasDialogs() || !window->app_context().CallInUIThread([] {
            std::unique_lock<std::mutex> hold(g_drawer_mutex);
            rex::ui::ImGuiDrawer *const now = g_drawer;
            hold.unlock();
            g_hand.made(now ? now->DrawFrame() : nullptr);
        }))
        g_hand.none();
}

render::OverlayBuilt overlay_build(std::chrono::milliseconds patience)
{
    overlay_ask();
    return g_hand.take(g_frame, patience);
}

void overlay_draw(present::Overlay &overlay, VkCommandBuffer commands, const present::PassTarget &target)
{
    if (!g_frame)
        return;
    // Over several monitors the menus have the part of the window that is their monitor's, and in a split screen that is not at the
    // window's corner, or has a free place beside it, the first player's own. The rest of the window is theirs to draw into too.
    ImDrawData &frame = *g_frame;
    const ImVec2 pos = frame.DisplayPos, size = frame.DisplaySize;
    bf::split::Part own;
    if (const bf::screens::Spread across = bf::screens::spread_of(target.width, target.height))
        own = {across.menu_x, 0, std::uint32_t(across.menu_width), target.height};
    else if (!bf::split::over_all(target.width, target.height, own))
        own = {};
    if (own.width && own.height && size.x > 0.0f)
    {
        const float across = size.x / float(own.width), down = size.y / float(own.height);
        frame.DisplayPos = {pos.x - float(own.x) * across, pos.y - float(own.y) * down};
        frame.DisplaySize = {float(target.width) * across, float(target.height) * down};
    }
    present::render_imgui(overlay, commands, target, frame);
    frame.DisplayPos = pos, frame.DisplaySize = size;
    g_frame = nullptr;
}

void overlay_release(present::Overlay &overlay)
{
    present::release_imgui_textures(overlay);
}

// ---- the settings ----

render::VideoMode video_mode()
{
    render::VideoMode mode;
    mode.width = std::uint32_t(std::max(1, REXCVAR_GET(video_mode_width)));
    mode.height = std::uint32_t(std::max(1, REXCVAR_GET(video_mode_height)));
    mode.refresh = REXCVAR_GET(video_mode_refresh_rate);
    return mode;
}

bool guest_vsync()
{
    return REXCVAR_GET(vsync);
}

bool display_vsync()
{
    return api::vsync();
}

// The UI thread alone may ask the system. It does so once a second, so that a window on another screen and a mode that
// changes are known soon.
double screen_rate()
{
    static std::atomic<double> rate{0};
    static std::chrono::steady_clock::time_point asked{}; // our drawing thread
    if (const auto now = std::chrono::steady_clock::now(); now - asked >= std::chrono::seconds(1))
    {
        asked = now;
        std::unique_lock<std::mutex> hold(g_drawer_mutex);
        rex::ui::Window *const window = g_window;
        hold.unlock();
        if (window)
            window->app_context().CallInUIThread([] {
                std::unique_lock<std::mutex> hold(g_drawer_mutex);
                rex::ui::Window *const now = g_drawer ? g_window : nullptr; // the window lives longer than its drawer
                hold.unlock();
                if (now)
                    rate.store(double(rex::ui::GetCurrentDisplayMode(0, now).refresh_rate));
            });
    }
    return rate.load(std::memory_order_relaxed);
}

void gamma(present::GammaRamp &ramp)
{
    rex::system::GammaRamp from;
    rex::system::IGraphicsSystem *graphics = rex::system::bfnative_graphics();
    if (!graphics || !graphics->GetGammaRamp(from))
        return;
    static_assert(sizeof(ramp.table) == sizeof(from.table) && sizeof(ramp.pwl) == sizeof(from.pwl));
    std::memcpy(ramp.table, from.table, sizeof(ramp.table));
    std::memcpy(ramp.pwl, from.pwl, sizeof(ramp.pwl));
    ramp.version = from.version;
}

void device_lost()
{
    api::set_device_lost();
}

void on_window_thread(void (*work)())
{
    std::lock_guard<std::mutex> hold(g_drawer_mutex);
    if (g_window)
        g_window->app_context().CallInUIThreadDeferred(work);
}

void end_at_once(const std::string &why, bool tell)
{
    // What was saved goes to the disk first: the settings, the achievements, and the files that Reborn writes beside the game.
    // On a thread of its own, while the player reads, since one that holds their lock may stand too. A file that is not done
    // stays as it was.
    static std::atomic<bool> saved{false};
    const auto save = [] {
        bf::reborn::tick_files::finish_all();
        saved.store(bf::reborn::finish_player_files(std::chrono::seconds(10)));
    };
    bool begun = true;
    try
    {
        std::thread(save).detach();
    }
    catch (const std::system_error &)
    {
        begun = false;
    }
    REXLOG_ERROR("BF run ===== THE GAME ENDS HERE, by its own last thread and not by a crash: {} =====", why);
    rex::FlushLogging();
#if defined(_WIN32)
    // The words of Reborn's own message (gpu_lost.cpp), which comes on the window's thread. A test's run has no box.
    const char *const scripted = std::getenv("BF_DEV_SCRIPTED");
    if (tell && !(scripted && *scripted == '1'))
    {
        const auto wide = [](const char *text) {
            std::wstring out(std::size_t(MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0)), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, text, -1, out.data(), int(out.size()));
            out.resize(std::wcslen(out.c_str())); // without the end that Windows counts too
            return out;
        };
        const char *const text = bf1943::lang::T(
            "Your graphics driver stopped responding and reset the graphics card, so the game can no longer draw anything "
            "(the picture froze).\n\n"
            "Battlefield 1943 Reborn closes now. Start it again to keep playing.\n\n"
            "If this keeps happening, update or reinstall your graphics driver.");
        // A program whose threads stand in the driver can stay in Windows' list although it has ended.
        static constexpr const wchar_t *kRestart[] = {
            L"If Windows does not let you start it again, restart your PC.",
            L"Si Windows ne vous laisse pas le relancer, red\u00E9marrez votre PC.",
            L"Wenn Windows das nicht zul\u00E4sst, starte deinen PC neu.",
            L"Se Windows non permette di riavviarlo, riavvia il PC.",
            L"Si Windows no te permite volver a iniciarlo, reinicia el PC.",
            L"\u3082\u3046\u4E00\u5EA6\u8D77\u52D5\u3067\u304D\u306A\u3044\u5834\u5408\u306F\u3001"
            L"PC\u3092\u518D\u8D77\u52D5\u3057\u3066\u304F\u3060\u3055\u3044\u3002"};
        const std::size_t language = std::size_t(bf1943::lang::Current());
        const std::wstring words = wide(text) + L"\n\n" + kRestart[language < std::size(kRestart) ? language : 0];
        MessageBoxW(nullptr, words.c_str(), wide(bf1943::lang::T("Battlefield 1943 Reborn: graphics driver reset")).c_str(),
                    MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
    }
#else
    (void)tell; // SDL's box needs the window's thread
#endif
    if (!begun)
        save();
    int looks = 0;
    for (; looks < 150 && !saved.load(); ++looks)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    REXLOG_INFO("BF run: the player's files: {}", saved.load() ? "written" : "the disk did not take them in time");
    rex::FlushLogging();
#if defined(_WIN32)
    // No library hears of the end: the driver's own could wait for its lock.
    TerminateProcess(GetCurrentProcess(), EXIT_FAILURE);
#endif
    std::_Exit(EXIT_FAILURE);
}

bool hud_hidden()
{
    return REXCVAR_GET(native_x_renderer_hide_hud);
}

// ---- the picture's sizes and the upscaler ----

// All of these belong to the drawing thread, but for the start.
present::ScaleInputs g_scale_inputs; // the game's side of them, and the picture's shape as it was at the start
bool g_fills = false;
bool g_enlarged_by_fsr = false;   // a temporal upscaler is chosen and does not run: AMD FSR 1 stands in for it
std::string g_asked, g_failed;    // native_x_renderer_antialiasing: of the last look, and of an upscaler that does not run
std::string g_good_upscaler = "off", g_good_mode; // Reborn's two rows, as they were with the last one that ran

// The sizes for a picture of so many pixels on the window. Without `fixed` as the start chooses them, the shape too: how
// wide the cameras see is told to the game once, so a window of another shape gets the picture in the shape it had.
render::PictureSizes sizes_of(present::ScaleInputs wanted, bool fixed, double *aspect_factor = nullptr)
{
    render::PictureSizes sizes;
    wanted.resolution_scale = REXCVAR_GET(native_x_renderer_resolution_scale);
    wanted.fill_screen = fixed ? g_fills : REXCVAR_GET(native_x_renderer_fill_screen);
    if (!fixed)
        wanted.aspect = REXCVAR_GET(native_x_renderer_aspect);
    g_asked = rex::cvar::GetFlagByName("native_x_renderer_antialiasing");
    if (g_asked != g_failed)
        g_failed.clear();
    const temporal::Choice asked = temporal::wanted_choice(g_asked);
    if (g_enlarged_by_fsr = bool(asked); asked && g_failed.empty())
    {
        // A temporal upscaler draws the view smaller and all behind it at the window's size.
        wanted.upscale_ratio = 1.0;
        const present::ScaleChoice full = present::choose_render_scale(wanted);
        wanted.upscale_ratio = double(asked.ratio);
        const present::ScaleChoice view = present::choose_render_scale(wanted);
        // The view is never below 720 lines. In a window or a half of a split screen that has hardly more, an upscaler
        // saves nothing and only costs its own work.
        if (asked.ratio <= 1.0f || full.scale.x >= 1.2f * view.scale.x)
        {
            sizes.upscaler = asked;
            sizes.full = full.scale.x, sizes.full_y = full.scale.y;
            g_enlarged_by_fsr = false;
        }
    }
    wanted.upscale_ratio = asked ? double(asked.ratio) : REXCVAR_GET(native_x_renderer_upscale_ratio);
    const present::ScaleChoice choice = present::choose_render_scale(wanted);
    sizes.scale = choice.scale.x, sizes.scale_y = choice.scale.y;
    if (sizes.upscaler)
    {
        // The upscaler takes the view as a picture of whole pixels. Balanced drew 1270.6 lines into one of 1271, and all
        // came out up to 0.7 of a pixel off its place.
        const auto whole = [](float &scale, double guest) { scale = float(std::round(double(scale) * guest) / guest); };
        whole(sizes.scale, wanted.guest_width), whole(sizes.scale_y, wanted.guest_height);
    }
    if (!fixed)
    {
        g_fills = choice.fill;
        g_scale_inputs = wanted;
        if (choice.fill && !(wanted.aspect > 0.0))
            g_scale_inputs.aspect = double(wanted.output_width) / std::max(wanted.output_height, 1u);
    }
    if (aspect_factor)
        *aspect_factor = choice.aspect_factor;
    return sizes;
}

bool sizes(std::uint32_t width, std::uint32_t height, render::PictureSizes &wanted)
{
    // The player gave the game other monitors: the picture takes their shape, and the cameras with it. The window follows a
    // little later, so for a moment it goes by every size that comes.
    static std::uint32_t shape = bf::screens::shape();
    static std::chrono::steady_clock::time_point until{};
    if (const std::uint32_t now = bf::screens::shape(); now != shape)
        shape = now, until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    // The parts of a split screen get another shape with each layout and number of players.
    static double part = double(g_scale_inputs.output_width) / std::max(g_scale_inputs.output_height, 1u);
    if (const double now = double(width) / std::max(height, 1u); bf::split::role() != bf::split::Role::kAlone && std::abs(now / part - 1.0) > 0.005)
        part = now, until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    present::ScaleInputs inputs = g_scale_inputs;
    inputs.output_width = width, inputs.output_height = height;
    if (std::chrono::steady_clock::now() < until)
    {
        double aspect_factor = 1.0;
        wanted = sizes_of(inputs, false, &aspect_factor);
        if (aspect_factor != api::AspectFactor())
        {
            REXLOG_INFO("BF render: the picture is {} x {} now, the cameras widened by {:.3f}", width, height, aspect_factor);
            api::set_aspect_factor(aspect_factor);
        }
        return true;
    }
    wanted = sizes_of(inputs, true);
    return true;
}

// The rows of the upscaler, for both halves of a split screen: Reborn's own, and the renderer's that they set.
constexpr const char *kScalingRows[] = {"bf_temporal", "bf_temporal_mode", "bf_upscaler_mode", "bf_post_aa",
                                        "native_x_renderer_antialiasing", "native_x_renderer_scaling",
                                        "native_x_renderer_upscale_ratio", "native_x_renderer_sharpness",
                                        "native_x_renderer_upscaler_sharpness", "native_x_renderer_msaa"};

std::string scaling_told()
{
    std::string told;
    for (const char *const row : kScalingRows)
        if (rex::cvar::GetFlagInfo(row))
            told += std::string(row) + '=' + rex::cvar::GetFlagByName(row) + '\n';
    return told;
}

void take_scaling(const std::string &told)
{
    for (std::size_t at = 0; at < told.size();)
    {
        const std::size_t end = std::min(told.find('\n', at), told.size()), is = told.find('=', at);
        if (is < end)
        {
            const std::string name = told.substr(at, is - at), value = told.substr(is + 1, end - is - 1);
            if (rex::cvar::GetFlagInfo(name) && rex::cvar::GetFlagByName(name) != value)
                rex::cvar::SetFlagByName(name, value);
        }
        at = end + 1;
    }
}

void upscaler_good()
{
    g_good_upscaler = g_enlarged_by_fsr ? "off" : rex::cvar::GetFlagByName("bf_temporal");
    g_good_mode = rex::cvar::GetFlagByName("bf_temporal_mode");
    if (g_good_upscaler != "off")
        bf::reborn::upscaler_back().ran = true;
}

// The menu's two rows go back to the last one that ran, and with them the renderer's settings.
void upscaler_failed()
{
    g_failed = g_asked;
    if (rex::cvar::GetFlagByName("bf_temporal") == g_good_upscaler && rex::cvar::GetFlagByName("bf_temporal_mode") == g_good_mode)
        g_good_upscaler = "off";
    bf::reborn::UpscalerBack &back = bf::reborn::upscaler_back();
    std::lock_guard lock(back.mutex);
    back.waits = true;
    back.upscaler = g_good_upscaler, back.mode = g_good_mode;
}

bool scaling(std::string &filter, float &sharpness)
{
    filter = g_enlarged_by_fsr ? "fsr" : REXCVAR_GET(native_x_renderer_scaling);
    sharpness = float(REXCVAR_GET(native_x_renderer_sharpness));
    return true;
}

double hitch_ms()
{
    return REXCVAR_GET(native_x_renderer_hitch_ms);
}

void game_waits(std::uint64_t *fence, std::uint64_t *limit)
{
    *fence = bf1943::g_throttle_total_us.load(std::memory_order_relaxed);
    *limit = bf1943::g_limit_waited_us.load(std::memory_order_relaxed);
}

bool set_setting(const std::string &name, const std::string &value)
{
    namespace beat = bf::reborn::frame_beat;
    beat::Ways ways = beat::ways();
    if (name == "fps")
        SetFrameRate(std::strtod(value.c_str(), nullptr));
    else if (name == "screen")
        api::SetVsync(value == "1");
    else if (name == "late_look")
        ways.late_look = value == "1";
    else if (name == "limit_behind")
        ways.limit_behind = value == "1";
    else
        return rex::cvar::SetFlagByName(name, value);
    beat::set(ways);
    return true;
}

render::StartOptions options_for(rex::ui::Window &window)
{
    render::StartOptions options;
    options.window = window.GetNativeWindowHandle();
    options.width = window.GetActualPhysicalWidth();
    options.height = window.GetActualPhysicalHeight();
    options.filter = REXCVAR_GET(native_x_renderer_scaling);
    options.sharpness = float(REXCVAR_GET(native_x_renderer_sharpness));
    options.present_mode = REXCVAR_GET(native_x_renderer_present_mode);
    options.linux_vsync_mailbox = REXCVAR_GET(native_x_renderer_linux_vsync_mailbox);
    options.raise_priority = REXCVAR_GET(native_x_renderer_raise_priority);
    options.spin_cores = std::uint32_t(std::max(0, REXCVAR_GET(native_x_renderer_spin_cores)));
    options.check_nis = REXCVAR_GET(native_x_renderer_check_nis);
    options.check_upscalers = REXCVAR_GET(native_x_renderer_check_temporal);
    options.own_draw_list = REXCVAR_GET(bf_own_draw_list);
    options.device_index = REXCVAR_GET(vulkan_device);
    options.cache_root = REXCVAR_GET(cache_root);
    return options;
}

// ---- the renderer's interface ----

bool start_renderer(const api::Profile &profile, rex::system::IGraphicsSystem *graphics, rex::ui::Window *window,
                    const std::filesystem::path &cache_root)
{
    if (!window || (graphics && !graphics->draws()))
        return false;
    render::StartOptions options = options_for(*window);
#if !defined(_WIN32)
    // Full screen comes with the desktop's answer, and the picture's size is chosen once, below. A start right into the
    // game was ahead of it and kept the size of the window before (NativeXRenderer's WaitForFullscreenSize).
    if (SDL_Window *const own = window->sdl_window(); own && window->IsFullscreen())
    {
        if (const std::uint64_t pixels = bf::reborn::settled_size(own))
        {
            options.width = std::uint32_t(pixels >> 32);
            options.height = std::uint32_t(pixels);
        }
    }
#endif
    options.cache_root = cache_root;
    present::ScaleInputs wanted;
    wanted.guest_width = profile.output_width;
    wanted.guest_height = profile.output_height;
    wanted.widens_cameras = profile.widens_cameras;
    wanted.output_width = options.width;
    wanted.output_height = options.height;
    // In a split screen the menu has the whole window, and the match, which the scale is for, a half of it.
    bf::reborn::split_screen::match_size(window->sdl_window(), &wanted.output_width, &wanted.output_height);
    if (const bf::screens::Spread across = bf::screens::spread())
        wanted.output_width = std::uint32_t(across.picture_width), wanted.output_height = std::uint32_t(across.height);
    wanted.max_texture_2d = 16384;
    double aspect_factor = 1.0;
    const render::PictureSizes sizes = sizes_of(wanted, false, &aspect_factor);
    options.wanted_scale = double(sizes.scale), options.wanted_scale_y = double(sizes.scale_y);
    options.full_scale = double(sizes.full), options.full_scale_y = double(sizes.full_y);
    // The device is made for each upscaler that may be chosen later. BF_TEMPORAL_DEVICE=0, for a measurement: only for
    // the one that is chosen now. =1: for FSR on a card that is not offered it too.
    const std::string made_for = REXCVAR_GET(bf_upscaler_device);
    const char *const every = std::getenv("BF_TEMPORAL_DEVICE");
    const auto has = [&](const char *name) { return made_for == "all" || made_for.find(name) != std::string::npos; };
    const bool xess = has("xess,"), dlss = has("dlss,");
    options.upscalers = (xess || dlss || has("fsr") || (every && *every == '1')) && !(every && *every == '0');
    options.upscaler_extensions = [xess, dlss](VkInstance_T *instance, VkPhysicalDevice_T *card, std::vector<std::string> &out) {
        if (xess)
            temporal::xess_extensions(instance, card, out);
        if (dlss)
            temporal::dlss_extensions(instance, card, out);
    };
    if (sizes.upscaler.maker == temporal::Maker::kXess)
        options.chosen_extensions = temporal::xess_extensions;
    else if (sizes.upscaler.maker == temporal::Maker::kDlss)
        options.chosen_extensions = temporal::dlss_extensions;
    // Reborn tells a change of V-Sync through SetVsync. The start is the saved setting.
    api::SetVsync(options.present_mode == "vsync");
    std::string error;
    if (!render::start(options, &error))
    {
        REXLOG_ERROR("BF render: our renderer did not start, so the game is not drawn: {}", error);
        return false;
    }
    api::set_aspect_factor(aspect_factor);
    REXLOG_INFO("BF render: the window is {} x {}, the scale wanted {:.3f} x {:.3f}, the cameras widened by {:.3f}",
                options.width, options.height, sizes.scale, sizes.scale_y, aspect_factor);
    return true;
}

bool pages_start(rex::ui::Window *window)
{
    if (!window)
        return false;
    std::string error;
    if (render::pages_start(options_for(*window), &error))
        return true;
    REXLOG_WARN("BF render: the pages before the game are not drawn: {}", error);
    return false;
}

// The pages may fail for the window's sake and the game still be drawn, so they end the start only without a card.
bool Overlay::can_draw(bool in_game, bool &no_card)
{
    if (!g_window || (in_game ? api::Renders() : pages_start(g_window)))
        return true;
    no_card = !render::finds_card(options_for(*g_window));
    return !in_game && !no_card;
}

// ---- what Reborn's code asks of the renderer that runs ----

bf::reborn::RenderCalls render_calls()
{
    bf::reborn::RenderCalls calls;
    calls.gamma_ramp = [](rex::system::GammaRamp &ramp) { render::guest_gamma(ramp.table, ramp.pwl, ramp.version); };
    return calls;
}

std::unique_ptr<bf::reborn::OverlayRenderer> create_overlay(rex::ui::Window &window,
                                                            rex::system::IGraphicsSystem *graphics)
{
    if (graphics && !graphics->draws())
        return nullptr;
    {
        std::lock_guard<std::mutex> hold(g_drawer_mutex);
        g_window = &window;
    }
    api::set_start_provider(start_renderer);
    api::set_pre_game_presenter({pages_start, render::pages_frame, render::pages_stop});
    bf::reborn::set_render_calls(render_calls());
    return std::make_unique<Overlay>();
}

// "menu", "loading", "loading-wake_island_s", or the folder of the level that is played, of a custom map the one it was
// made from. The tutorial is one scene from the game's command to its end: until its level is in, it loads.
std::string place()
{
    static bool in_tutorial = false; // one thread asks
    static std::uint64_t loads_before = 0;
    std::string scene = bf1943::diagnostics::SceneName();
    const bool tutorial = scene == "tutorial";
    if (tutorial && !in_tutorial)
        loads_before = bf1943::LevelLoadCount();
    in_tutorial = tutorial;
    if (tutorial && bf1943::LevelLoadCount() == loads_before)
        scene = "loading";
    if (scene.empty() || scene == "starting" || scene == "menus")
        // A benchmark's match, that of the first start's preset test too, loads from its start on. As "menu" the spare
        // pipelines took a PC with four threads whole for 90 s, and the match's own backend gave no answer.
        return int(bf1943::benchmark::PhaseNow()) == 1 ? "loading" : "menu";
    const std::string level = bf1943::LevelFilesFolder(bf1943::LoadedLevelFolder());
    if (scene == "loading")
        return level.empty() ? scene : scene + "-" + level;
    return level.empty() ? "menu" : level;
}

// The map of the server that the player went to last, until the game has loaded another level since: that level then. The
// game says nothing of a level before it opens its files, and until then the folder is that of the match before.
std::string next_map()
{
    static std::uint32_t seen = 0; // one thread asks
    static std::string before;
    std::uint32_t told = 0;
    const std::string chosen = api::next_map(&told), level = bf1943::LoadedLevelFolder();
    if (told != seen)
        seen = told, before = level;
    return level == before ? chosen : bf1943::LevelFilesFolder(level);
}

struct Install
{
    Install()
    {
        render::RebornRender &to = render::reborn_render();
        to.video_mode = video_mode;
        to.guest_vsync = guest_vsync;
        to.display_vsync = display_vsync;
        to.screen_rate = screen_rate;
        to.create_overlay = create_overlay;
        to.overlay_ask = overlay_ask;
        to.overlay_build = overlay_build;
        to.overlay_draw = overlay_draw;
        to.overlay_release = overlay_release;
        to.gamma = gamma;
        to.device_lost = device_lost;
        to.on_window_thread = on_window_thread;
        to.end_at_once = end_at_once;
        to.hud_hidden = hud_hidden;
        to.scaling = scaling;
        to.sizes = sizes;
        to.scaling_told = scaling_told;
        to.take_scaling = take_scaling;
        to.upscaler_good = upscaler_good;
        to.upscaler_changing = [](bool changing) { bf::reborn::upscaler_back().changing = changing; };
        to.upscaler_failed = upscaler_failed;
        to.device_plain = [] { bf::reborn::upscaler_back().next_start = true; };
        to.hitch_ms = hitch_ms;
        to.game_waits = game_waits;
        to.set_setting = set_setting;
        to.present_begins = bf::reborn::frame_beat::present_begins;
        to.limit_begins = bf::reborn::frame_beat::begins;
        to.others_took = bf::reborn::frame_beat::others_took;
        to.present_returned = bf::reborn::frame_beat::present_returned;
        to.screen_limit = bf::reborn::frame_beat::set_screen_limit;
        bf::reborn::frame_beat::set_screen(
            [](std::chrono::steady_clock::duration period) { return render::begin_limited(render::swaps_issued() + 1, period); });
        bf::reborn::frame_beat::set_screen_push(
            [](std::chrono::steady_clock::time_point due, std::chrono::steady_clock::duration period, bool waits) {
                return render::begin_push(render::swaps_issued() + 1, due, period, waits);
            });
        to.game_frame = bf1943::GameFrame;
        to.two_frames = bf1943::TwoFramesInFlight;
        to.fence_waited = bf1943::NoteThrottleWait;
        to.place = place;
        to.next_map = next_map;
#if !defined(_WIN32)
        to.surface_has = bf::reborn::surface_has;
#endif
    }
};
const Install g_install;

} // namespace

#endif // BF_REBORN_LAYER

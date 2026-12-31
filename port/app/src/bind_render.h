// Our renderer in the host program: what its files share (docs/app-render.md).
//
// bind_library.cpp      the calls of the Direct3D library and the state of each device
// bind_frame.cpp        its frame, its fences, its locks and its queries
// bind_library_gone.cpp the functions of the library that nothing calls any more
// bind_record.cpp       what a call becomes in the stream: the writer
// bind_stream.cpp       the stream's commands and its memory
// bind_play.cpp         the thread that plays the stream into the session
// bind_render_draw.cpp  the session and the changed ranges of guest memory
// bind_render.cpp       the start and the end, the frame's present, the pages before the game
// reborn_side/render_reborn.cpp  Reborn's settings, its calls to the renderer's interface, and the overlay
// reborn_side/layers_reborn.cpp  the overlays and recorders of other programs, at the first pictures
//
// Nothing of Reborn and nothing of ReXGlue is here. Reborn's side gives plain values and functions.
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <bf/runtime/context.h>

#include "bind_render_overlay.h"
#include "renderer/features/temporal/choice.h"

struct VkInstance_T;
struct VkPhysicalDevice_T;

typedef struct VkCommandBuffer_T *VkCommandBuffer;

namespace bf::render::present
{
class Overlay;
struct PassTarget;
struct GammaRamp;
} // namespace bf::render::present
namespace bf::reborn
{
class OverlayRenderer;
struct LinuxWindow;
}
namespace rex::system
{
class IGraphicsSystem;
}
namespace rex::ui
{
class Window;
}

namespace bf::app::render
{

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

// ---- what Reborn's side gives (null: the default beside it) ----

struct VideoMode
{
    u32 width = 1280, height = 720;
    double refresh = 60.0;
};

// The first pictures of a device, so that a game starts in spite of another program's broken overlay
// (bf/reborn/start_guard.h). Nothing happens where nobody gives them.
struct FirstPictures
{
    enum Of // each has a device of its own, one after the other
    {
        kPages, // before the game
        kGame,
    };
    // Once, before the first Vulkan instance of the process.
    void (*start)(const std::filesystem::path &cache_root, const std::filesystem::path &player_root) =
        [](const std::filesystem::path &, const std::filesystem::path &) {};
    void (*begin)(Of of) = [](Of) {}; // its Vulkan instance is made next
    void (*shown)(Of of) = [](Of) {}; // one picture. Any thread
    void (*end)(Of of) = [](Of) {};   // by our own code
    bool (*refused)(Of of) = [](Of) { return false; }; // its device could not be made. True: once more
};

// Host pixels to one of the game's in the view, and with a temporal upscaler in what is drawn behind it (0: there is none).
struct PictureSizes
{
    float scale = 0.0f, scale_y = 0.0f, full = 0.0f, full_y = 0.0f;
    bf::render::features::temporal::Choice upscaler;
};

struct RebornRender
{
    FirstPictures pictures;
    VideoMode (*video_mode)() = nullptr;
    bool (*guest_vsync)() = nullptr;   // the game's own 60 Hz tick: true
    bool (*display_vsync)() = nullptr; // Reborn's V-Sync on the screen, asked at each present
    double (*screen_rate)() = nullptr; // refreshes of the window's screen in a second, 0: not known. At each present too
    // The host's create_overlay (bf/reborn/host.h).
    std::unique_ptr<bf::reborn::OverlayRenderer> (*create_overlay)(rex::ui::Window &window,
                                                                   rex::system::IGraphicsSystem *graphics) = nullptr;
    // The overlay. `ask` has the UI thread make one frame of it and returns at once; nothing happens while one that was
    // asked for is not taken. `build` takes that frame, waits until it is made but no longer than `patience`, and asks
    // first when nobody did. `draw` draws a new one on the calling thread. `release` lets its textures go with their
    // device. All of them on the thread that draws.
    void (*overlay_ask)() = nullptr;
    OverlayBuilt (*overlay_build)(std::chrono::milliseconds patience) = nullptr;
    void (*overlay_draw)(bf::render::present::Overlay &overlay, VkCommandBuffer commands,
                         const bf::render::present::PassTarget &target) = nullptr;
    void (*overlay_release)(bf::render::present::Overlay &overlay) = nullptr;
    // The game's gamma ramp through Reborn's brightness and gamma.
    void (*gamma)(bf::render::present::GammaRamp &ramp) = nullptr;
    void (*device_lost)() = nullptr;
    // For the end after that. The first runs `work` on the window's thread, soon. The second writes the player's files and
    // `why` into the log, tells the player if they are to be told, and ends the program. It does not come back.
    void (*on_window_thread)(void (*work)()) = nullptr;
    void (*end_at_once)(const std::string &why, bool tell) = nullptr;
    // native_x_renderer_hide_hud, asked at each present for the next frame: no HUD over a frame with a 3D view.
    bool (*hud_hidden)() = nullptr;
    // native_x_renderer_scaling and native_x_renderer_sharpness, asked at each present (D952).
    bool (*scaling)(std::string &filter, float &sharpness) = nullptr;
    // What the settings ask for now with a picture of that size on the window, asked at each present (bind_render_sizes.h).
    // False: nothing yet. Then: the upscaler that runs runs well, and: the one asked for last does not run here.
    bool (*sizes)(u32 width, u32 height, PictureSizes &wanted) = nullptr;
    // Split screen: what the first player chose in the rows of the upscaler, as text, for the second player's game, which
    // takes it over with the other one.
    std::string (*scaling_told)() = nullptr;
    void (*take_scaling)(const std::string &told) = nullptr;
    void (*upscaler_good)() = nullptr;
    void (*upscaler_changing)(bool) = nullptr; // another than the one that runs is on its way
    void (*upscaler_failed)() = nullptr;
    void (*device_plain)() = nullptr; // the device was made without what the upscalers want: a change waits for the next start
    // native_x_renderer_hitch_ms, asked at each present: a longer frame is told in the log (bind_render_times.h).
    double (*hitch_ms)() = nullptr;
    // Around the game's Present (bf/reborn/frame_beat.h). `late`: the next frame begins in the last, and not at the swap.
    // That one gives true when it did, and hears how long we waited in front of the frame, which we ask the one between
    // for: no shorter than until that moment, for the frame limit, 0 without.
    void (*present_begins)(bool late) = nullptr;
    std::chrono::steady_clock::time_point (*limit_begins)() = nullptr;
    bool (*present_returned)(double waited_ms) = nullptr;
    // Before those two: the longest time of our thread or the card for a frame since the last one, without their waits.
    void (*others_took)(double ms) = nullptr;
    // V-Sync without a driver that waits for the screen: so many pictures a second at most, 0: no such limit. Asked at each
    // present. Gives the player's own limit when that is the one that counts, else 0.
    double (*screen_limit)(double hertz) = nullptr;
    // For a measurement: a setting while the game runs, by the names of bind_render_feel.h. False: no such setting.
    bool (*set_setting)(const std::string &name, const std::string &value) = nullptr;
    // How long the game's threads waited so far, in microseconds: for our thread, as fence_waited told it, and for the
    // frame limit. The second starts again at 0 now and then.
    void (*game_waits)(std::uint64_t *fence, std::uint64_t *limit) = nullptr;
    // Reborn's work once a frame, inside the game's Present: its frame limit first, then it calls `hand_over(what)`,
    // which gives the frame to our thread, then the rest (its numbers, its watchdog, its settings).
    void (*game_frame)(const std::uint8_t *base, void (*hand_over)(void *what), void *what) = nullptr;
    // bf_two_frames_in_flight, asked at each present: the game may be two frames ahead of our thread instead of one.
    bool (*two_frames)() = nullptr;
    // A thread of the game waited for our thread, so many microseconds.
    void (*fence_waited)(std::uint64_t us) = nullptr;
    // What the player is at: "menu"; "loading", from a join or the end of a round to the deploy screen, and with "-" and
    // the level's folder behind it as soon as that is known; the level's folder in a match.
    std::string (*place)() = nullptr;
    // The map that comes next, as far as it is known: the one of the server that the player joins, then the level's
    // folder.
    std::string (*next_map)() = nullptr;
    // Linux: the window's surface has another size than its LinuxWindow says (bf/reborn/linux_window.h). `pixels` as there.
    void (*surface_has)(const bf::reborn::LinuxWindow &window, std::uint64_t pixels) = nullptr;
};
RebornRender &reborn_render();

// ---- the start (bind_render.cpp) ----

struct StartOptions
{
    void *window = nullptr; // the window's own handle: its HWND, or a bf::reborn::LinuxWindow
    u32 width = 1280, height = 720; // of its client area
    std::filesystem::path cache_root;
    double wanted_scale = 0.0; // the render scale wanted, 0 for the set's own
    double wanted_scale_y = 0.0; // downward, for a picture not as wide as the game's; 0: the same
    double full_scale = 0.0, full_scale_y = 0.0; // what a temporal upscaler makes of it; 0: there is none
    // The device is made for the temporal upscalers too, with the extensions that all of their libraries want, so that
    // one can be chosen while the game runs. The second: those of the one chosen now, for a card that refuses the others.
    bool upscalers = false;
    std::function<void(VkInstance_T *, VkPhysicalDevice_T *, std::vector<std::string> &)> upscaler_extensions, chosen_extensions;
    bool check_upscalers = false; // native_x_renderer_check_temporal: tell the menu which of them run on this card
    std::string filter;        // native_x_renderer_scaling
    float sharpness = -1.0f;
    std::string present_mode;  // native_x_renderer_present_mode
    bool linux_vsync_mailbox = true; // native_x_renderer_linux_vsync_mailbox: V-Sync there is MAILBOX, false: FIFO
    bool raise_priority = false; // native_x_renderer_raise_priority: our thread one step above normal
    // native_x_renderer_spin_cores: our thread spins for a moment before it sleeps only on a PC with so many cores.
    u32 spin_cores = 4;
    // vulkan_device, an index in vkEnumeratePhysicalDevices' order: the player's card, or the one Reborn chose for a PC
    // with several. -1: the backend chooses, a discrete card first.
    std::int32_t device_index = -1;
    bool own_draw_list = true; // bf_own_draw_list: the loop over a list of draws is ours (bind_library_list.h)
    bool check_nis = false; // native_x_renderer_check_nis: tell the menu whether NIS runs on this card
    bool validation = false;
};
// Makes the session on the window. On the UI thread, before the guest starts.
bool start(const StartOptions &options, std::string *error);
bool started();
// Nothing is drawn any more. The guest's threads may still run: their calls leave nothing in the stream. The device stays
// until the process ends.
void stop();
// The program ends, with whatever its threads do. From any thread, and without a lock: the drawing thread may stand in one.
void end_of_program();
// The card or a call into its driver stands (Device::stands).
bool card_stands();
// The console's gamma tables as the game leaves them (DC_LUT_30_COLOR and DC_LUT_PWL_DATA words). They never change.
void guest_gamma(u32 (&table)[256], u32 (&pwl)[128][3], u64 &version);

// The pages before the game, on the UI thread, with a device of their own.
bool pages_start(const StartOptions &options, std::string *error);
// After a start that failed: whether the PC has a graphics card and a driver that can draw at all.
bool finds_card(const StartOptions &options);
void pages_frame();
void pages_stop();

// The game's Present, on the thread that plays the stream: the front buffer's object (0: none), two words of its fetch
// constant, and the number of the swap.
void present_frame(u32 texture, u32 fetch1, u32 fetch3, u64 number);
// While that thread still draws a frame that the game has ended, the window's thread builds the overlay for it. To be
// called now and then, with no lock held.
void overlay_ahead();

// The presents so far, for a test: only while nothing is written or played (drain_program).
struct ShowCounts
{
    u64 shown = 0, hidden = 0, no_picture = 0;
    u64 late = 0;               // drawn while the driver still had the picture before, so not shown
    u64 rebuilt = 0;            // swap chains made
    u32 width = 0, height = 0;  // of the swap chain
    bool vsync = false;         // it holds the frames to the screen's rate
};
ShowCounts show_counts();

// ---- how far the work is (bind_render_draw.cpp) ----

// Whether everything up to a place of the stream (publish_program) is played, and what it reads back for the game is in
// the game's memory. And the wait for it. Any thread.
bool work_passed(u64 place);
void work_wait(u64 place);

// ---- the frame (bind_frame.cpp) ----

// The game's Presents so far.
u64 swaps_issued();
// One refresh of the screen as the game's own clock has it, in nanoseconds.
u64 refresh_period();

} // namespace bf::app::render

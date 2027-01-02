// What the program under this layer gives: guest memory, the game's threads, the start of the game and the
// renderer. The loader (T-0099) makes the one Host, on the platform groups' own interfaces where they have one
// (docs/reborn-on-runtime.md names the task behind each call).
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <bf/reborn/title_exit.h>
#include <bf/runtime/function.h>

namespace bf::platform::memory
{
class GuestSpace;
}
namespace rex
{
struct PPCImageInfo;
}
namespace rex::system
{
class IGraphicsSystem;
class IInputSystem;
} // namespace rex::system
namespace rex::ui
{
class ImGuiDrawer;
class Window;
} // namespace rex::ui

namespace bf::reborn
{

// A guest thread as the thread dump and the crash report read it. The context lives while the thread does.
struct GuestThreadInfo
{
    PPCContext *context = nullptr;
    u32 id = 0;
    u32 handle = 0;
    u32 start_address = 0;
    u32 start_context = 0;
    bool main = false;
    bool guest = true;
    std::string name;
};

struct StartConfig
{
    std::filesystem::path game_root;
    std::filesystem::path user_root;
    std::filesystem::path update_root;
    std::filesystem::path cache_root;
    std::uint32_t language = 1; // the title's, a number of XGetLanguage's: kernel.h's title_language
    std::string command_line; // the setting cl: more words for the game's command line (a server's -dedicated -level)
    const rex::PPCImageInfo *image = nullptr;
    rex::ui::Window *window = nullptr;
    rex::system::IInputSystem *input = nullptr; // for the four XamInput imports
    rex::system::IGraphicsSystem *graphics = nullptr;
    bool audio = true;
    // The game ended itself in another way than by the end of its main thread. Called from the game's thread.
    std::function<void(rex::kernel::TitleExitReason)> title_ended;
};

struct TitleData
{
    const u8 *data = nullptr; // the title's XDBF resource in guest memory
    std::size_t size = 0;
};

// The renderer's side of the overlay. It calls ImGuiDrawer::DrawFrame on the UI thread and draws what that gives.
// The textures follow ImGui's own protocol (ImGuiBackendFlags_RendererHasTextures).
class OverlayRenderer
{
public:
    virtual ~OverlayRenderer() = default;
    virtual void attach(rex::ui::ImGuiDrawer *drawer) = 0;
    virtual void request_paint() = 0;
    // Asked twice in a start: once the app is set up, for the pages before the game, and when the title is about to run,
    // for the game. False: nothing can be drawn, so the start has failed, and `no_card` says whether the reason is that
    // the PC has no graphics card or driver for it.
    virtual bool can_draw(bool /*in_game*/, bool & /*no_card*/) { return true; }
};

// Two rules: no call of the host calls back into this layer while it runs, and every host thread that runs guest
// code is bound with bf::runtime::bind_thread, since ThreadState::Get reads that.
class Host
{
public:
    virtual ~Host() = default;

    // Guest memory (T-0060).
    virtual bf::platform::memory::GuestSpace &guest_space() = 0;
    virtual u8 *virtual_base() = 0;
    virtual u8 *physical_base() = 0;

    // The game's threads (T-0037 and T-0099).
    virtual u32 current_thread_id() = 0; // must not read guest memory: a crash report calls it
    virtual std::vector<GuestThreadInfo> guest_threads() = 0;

    // Files (T-0038): a folder of the host as a guest device, and a link (BFLEVELS:) to a device. False when the
    // start has taken the name.
    virtual bool mount_folder(const std::string &device, const std::filesystem::path &folder, bool writable) = 0;
    virtual bool link_device(const std::string &link, const std::string &device) = 0;
    // A device whose files are these bytes, by their paths ("\wake_island_rush\terrain-00.fbrb"): a level that the disk did
    // not take (level_making.h). Whoever has one open keeps it. No files: the device goes.
    using MemoryFile = std::pair<std::string, std::shared_ptr<const std::vector<std::uint8_t>>>;
    virtual bool mount_memory(const std::string &device, const std::vector<MemoryFile> &files) = 0;

    // The start (T-0099). Each returns an NT status where it returns a number.
    // The file that load_image is asked for later, as the PC names it: a host may read it meanwhile, beside the rest of the
    // start. Before setup.
    virtual void image_to_come(const std::filesystem::path & /*file*/) {}
    virtual u32 setup(const StartConfig &config) = 0;
    virtual u32 load_image(std::string_view guest_path) = 0;
    virtual u32 title_id() = 0;
    virtual TitleData title_data() = 0;
    virtual bool prepare_main_thread(GuestThreadInfo *main) = 0; // made suspended
    virtual void resume_main_thread() = 0;
    virtual void wait_main_thread() = 0;
    virtual void terminate_title() = 0;
    virtual void broadcast_notice(u32 id, u32 data) = 0; // to the game's listeners (XNotifyGetNext). Any thread

    // The renderer (T-0045 and T-0046). Null: a server that draws nothing.
    virtual std::unique_ptr<OverlayRenderer> create_overlay(rex::ui::Window &window,
                                                            rex::system::IGraphicsSystem *graphics) = 0;
};

// The loader defines this.
std::unique_ptr<Host> create_host();
// And this. A program that shows something calls it once, when the settings are read and before anything has asked for
// the graphics card: a card's driver reads what it is told only then.
void before_graphics(const std::filesystem::path &cache_root, const std::filesystem::path &player_root);
// And this, when the program ends as it should: whatever the graphics did, they were not the end of it.
void after_graphics();
// And the last of all, in front of the process's end with this code. It comes back unless the graphics driver stands: at a
// common end every library hears of it, and the driver's own could wait for a lock that one of its threads had.
void leave(int code);
// A server has just begun to load a map, its first one or the next. On the game's thread. Once the map is there, what the load
// took goes back to the system (Linux).
void after_level_change();
// Whether the game loads a map now, or another package of its files. Any thread.
bool level_loads();

// The one the program runs on. Null until the runtime is made, as the old kernel state was.
Host *host();
void set_host(Host *host);

} // namespace bf::reborn

// What the app gives the runtime, and what it holds once the runtime is set up. The app itself: title_app.h.
#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include <rex/image_info.h>

#include "audio.h"
#include "graphics.h"
#include "input.h"
#include "kernel.h"
#include "overlay.h"
#include "settings.h"
#include "title_exit.h"
#include "window.h"

REXCVAR_DECLARE(std::string, game_data_root);
REXCVAR_DECLARE(std::string, user_data_root);
REXCVAR_DECLARE(std::string, update_data_root);
REXCVAR_DECLARE(std::string, cache_root);

namespace rex
{

// Why a start failed, for Reborn's page that tells the player (start_failure.cpp).
enum class SelfQuitCause
{
    kNone,
    kInitFailed,
    kRuntimeSetupFailed,
    kModuleLaunchFailed,
    kGuestExited,
    kSettingsFailed, // Reborn 0.4.8.7: the settings, the config file or the command line were refused
    kDataUnreadable, // ours (patches/0020): the game could not read one of its own files
};
// kInitFailed: because the PC has no graphics card, or no driver, that can draw the game (title_app.cpp).
bool NoGraphicsCard();

struct PathConfig
{
    std::filesystem::path game_data_root;
    std::filesystem::path user_data_root;
    std::filesystem::path update_data_root;
    std::filesystem::path cache_root;
};

// The sound output is the platform's, so the choice here is only whether there is one.
using AudioFactory = std::function<bool()>;

struct RuntimeConfig
{
    std::unique_ptr<system::IGraphicsSystem> graphics;
    AudioFactory audio_factory;
    std::function<std::unique_ptr<system::IInputSystem>(bool tool_mode)> input_factory;
    std::function<void(kernel::TitleExitReason)> title_ended; // host.h's StartConfig
};

// What the app holds once the runtime is set up.
class Runtime
{
public:
    Runtime(bf::reborn::Host &host, const PathConfig &paths);
    ~Runtime();
    Runtime(const Runtime &) = delete;
    Runtime &operator=(const Runtime &) = delete;

    bool Setup(const PPCImageInfo &image, RuntimeConfig config, ui::Window *window);

    system::KernelState *kernel_state() const { return kernel_.get(); }
    rex::memory::Memory *memory() const { return kernel_ ? kernel_->memory() : nullptr; }
    system::IGraphicsSystem *graphics_system() const { return graphics_.get(); }
    system::IInputSystem *input_system() const { return input_.get(); }
    const std::filesystem::path &game_data_root() const { return paths_.game_data_root; }
    const std::filesystem::path &user_data_root() const { return paths_.user_data_root; }
    const std::filesystem::path &cache_root() const { return paths_.cache_root; }

private:
    bf::reborn::Host &host_;
    PathConfig paths_;
    std::unique_ptr<system::KernelState> kernel_;
    std::unique_ptr<system::IGraphicsSystem> graphics_;
    std::unique_ptr<system::IInputSystem> input_;
};

} // namespace rex

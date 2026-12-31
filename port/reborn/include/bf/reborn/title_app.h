// SDK 0.12's TitleApp, the app Reborn 0.4.8.7 derives from (Bf1943App), on our layer. Task T-0243.
//
// The program's start (REX_TITLE_APP_MAIN) hands the command line to Reborn's own main (Bf1943Main), which reads its
// settings and then drives the app: Init, RunFrame while its pages before the game show, LaunchTitle, Run, Shutdown.
// The phases and the hooks are SDK 0.12's (rex/app/app.h, rex/app/title_app.h of SDK 0.12); what runs in each is our
// layer's: the one settings registry, the log, our window, overlay and drawer, the runtime's host and kernel state.
// title_app.cpp says what each phase does.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <rex/image_info.h>

#include "app.h"
#include "driver.h"
#include "input_system.h"
#include "module.h"
#include "result.h"
#include "settings_registry.h"
#include "title_runtime.h"
#include "ui_system.h"

// The image the generated init file describes (bf1943_init.cpp of the game code). SDK 0.12's generated file gives it
// as kPPCImageConfig, the name Reborn 0.4.8.7's app passes to TitleApp; SDK 0.10's, which our runtime builds, as
// PPCImageConfig.
extern const rex::PPCImageInfo PPCImageConfig;
inline const rex::PPCImageInfo &kPPCImageConfig = PPCImageConfig;

namespace bf::reborn
{

// The renderer's own files (the list of the game's pipelines, the driver's results) lie in <cache>/renderer. Reborn's
// program has them in native_x_renderer. That folder of a player's gets our name once, with all that is in it, so that
// nothing which is ready is made again. Called at the start, before anything reads the folder.
void take_over_storage(const std::filesystem::path &cache);

} // namespace bf::reborn

namespace rex
{

// What the app needs of the systems. Our layer reads ui (a window, else headless); the others are SDK 0.12's names,
// always met here (one renderer, the platform's sound and input).
struct AppSysRequirements
{
    bool graphics = true;
    bool audio = true;
    bool input = true;
    bool ui = true;
};

// The command line words the app gets (Reborn's own settings already taken out by its main).
class CLIArgList
{
public:
    CLIArgList() = default;
    explicit CLIArgList(std::vector<std::string> words) : words_(std::move(words)) {}
    static CLIArgList Parse(std::vector<std::string> words) { return CLIArgList(std::move(words)); }
    const std::vector<std::string> &GetAll() const { return words_; }

private:
    std::vector<std::string> words_;
};

namespace app
{

enum class AppPhase : std::uint8_t
{
    kStart,       // settings, paths and the log
    kProviders,   // the renderer's choice, the runtime's host, input and sound
    kRunning,     // the window, the overlay and the UI, with no title
    kTitleLaunch, // the title loads, then starts
    kTitleRunning,
    kTitleStop,
    kShutdown,
};

// Ends Run (and RunFrame's loop) from any thread. The first code stands.
void RequestShutdown(std::int32_t exit_code);
bool ShutdownRequested();

class TitleApp
{
public:
    TitleApp(std::string_view name, const PPCImageInfo &image);
    virtual ~TitleApp();
    TitleApp(const TitleApp &) = delete;
    TitleApp &operator=(const TitleApp &) = delete;

    // The phases up to kRunning, with OnConfigure, OnSettingsSettled, OnRegisterModules and OnInit. False (after
    // ReportError) when one failed.
    bool Init(const CLIArgList &args);
    // One pass of the UI thread's loop: the window's events and the calls sent to the UI thread. False once the app
    // is to end.
    bool RunFrame();
    // Loads the title (title.game_root), calls OnTitleLaunch, then starts its main thread. False (after ReportError)
    // when it did not start.
    bool LaunchTitle();
    // RunFrame until the app is to end.
    void Run();
    // OnShutdown, the title stopped, the log flushed. The exit code: RequestShutdown's, else 1 for a start that
    // failed, else 0.
    int Shutdown();

    AppPhase GetPhase() const { return phase_.load(std::memory_order_acquire); }
    ui::IUISystem &GetUI() { return *ui_; }
    hid::IInputSystem &GetInput() { return input_; }
    const std::string &GetName() const { return name_; }

protected:
    virtual Result<void> OnConfigure(SettingsRegistry &) { return {}; }
    virtual Result<void> OnSettingsSettled(SettingsRegistry &) { return {}; }
    virtual AppSysRequirements GetRequirements() const { return {}; }
    virtual void OnRegisterModules(std::vector<IModule *> &) {}
    virtual Result<void> OnInit() { return {}; }
    virtual Result<void> OnTitleLaunch(kernel::TitleRuntime &) { return {}; }
    virtual void OnTitleExit(kernel::TitleExitReason) {}
    virtual void OnShutdown() {}
    // The base logs the error and shows it in a message box (Windows) or on the error output.
    virtual void ReportError(std::string_view message);

private:
    bool fail(std::string_view message);
    bool start_log();
    [[noreturn]] void refuse_unnamed_test();
    bool start_providers();
    bool start_ui(bool window);
    bool start_drawing(bool in_game);
    bool load_title();
    void title_ended(kernel::TitleExitReason reason); // from any thread; the first reason is told to OnTitleExit
    bool start_modules();
    void stop_modules();
    std::unique_ptr<input::InputDriver> module_pad_driver(std::string_view name);

    std::string name_;
    PPCImageInfo image_;
    std::atomic<AppPhase> phase_{AppPhase::kStart};
    bool failed_ = false;
    bool headless_ = false; // no window: context_ is not SDL's
    std::vector<IModule *> modules_;         // registered by OnRegisterModules
    std::vector<IModule *> started_modules_; // connected and started, in order
    bf::reborn::ModuleFactory module_factory_{started_modules_};
    std::unique_ptr<ui::WindowedAppContext> context_;
    std::unique_ptr<bf::reborn::Host> host_;
    std::unique_ptr<ui::Window> window_;
    std::unique_ptr<bf::reborn::OverlayRenderer> overlay_;
    std::unique_ptr<ui::ImGuiDrawer> drawer_;
    std::unique_ptr<ui::WindowInputListener> keys_; // the binds' keys (keybinds.h)
    std::unique_ptr<ui::IUISystem> ui_;
    hid::IInputSystem input_;
    RuntimeConfig config_;
    std::unique_ptr<Runtime> runtime_;
    std::unique_ptr<kernel::TitleRuntime> title_;
    std::thread main_thread_wait_;
    std::atomic<bool> title_end_told_{false};
};

// Given by REX_TITLE_APP_MAIN: makes the app and runs the program's main with the command line's words.
int RunTitleAppMain(const CLIArgList &args);

} // namespace app

} // namespace rex

#define REX_TITLE_APP_MAIN(AppClass, MainFunction)                                                         \
    int rex::app::RunTitleAppMain(const ::rex::CLIArgList &args)                                           \
    {                                                                                                      \
        AppClass app;                                                                                      \
        return MainFunction(app, args);                                                                    \
    }

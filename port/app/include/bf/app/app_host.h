// The host of Reborn's layer on our loader, kernel state and platform groups (task T-0166).
//
// bf::reborn::create_host gives an AppHost. It owns the guest space of T-0060, the kernel state of T-0165 with
// its threads, the function table of the recompiled code and the objects of the sync group, and it mounts the
// player's folders in the files group of T-0038 as ReXGlue's Runtime::SetupVfs does. The sockets group of T-0049
// keeps its own table (bind_sockets.cpp). docs/app.md has the order, what is checked and what is left.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <bf/loader/load.h>
#include <bf/loader/start/kernel_state.h>
#include <bf/reborn/host.h>

namespace bf::platform::threads
{
class Runtime;
}
namespace bf::runtime
{
class FunctionTable;
}

namespace bf::app
{

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

// The paths of ReXGlue's Runtime::SetupVfs and of its null device.
inline constexpr const char *kGamePartition = "\\Device\\Harddisk0\\Partition1";
inline constexpr const char *kUpdatePartition = "\\Device\\Harddisk0\\PartitionUpdate";
inline constexpr const char *kNullDeviceRoot = "\\Device\\Harddisk0";

class ObjectRouter;

class AppHost final : public bf::reborn::Host
{
public:
    // Null with a reason when the guest space cannot be mapped.
    static std::unique_ptr<AppHost> create(std::string *error);
    ~AppHost() override;

    // bf::reborn::Host.
    bf::platform::memory::GuestSpace &guest_space() override;
    u8 *virtual_base() override;
    u8 *physical_base() override;
    u32 current_thread_id() override;
    std::vector<bf::reborn::GuestThreadInfo> guest_threads() override;
    bool mount_folder(const std::string &device, const std::filesystem::path &folder, bool writable) override;
    bool mount_memory(const std::string &device, const std::vector<MemoryFile> &files) override;
    bool link_device(const std::string &link, const std::string &device) override;
    void image_to_come(const std::filesystem::path &file) override;
    u32 setup(const bf::reborn::StartConfig &config) override;
    u32 load_image(std::string_view guest_path) override;
    u32 title_id() override;
    bf::reborn::TitleData title_data() override;
    bool prepare_main_thread(bf::reborn::GuestThreadInfo *main) override;
    void resume_main_thread() override;
    void wait_main_thread() override;
    void terminate_title() override;
    void broadcast_notice(u32 id, u32 data) override;
    // The game ends itself (SDK 0.12's ExitTitle): the app hears the reason and ends the program in its own time.
    // The game's thread that called stays here.
    [[noreturn]] void end_title(rex::kernel::TitleExitReason reason);
    std::unique_ptr<bf::reborn::OverlayRenderer> create_overlay(rex::ui::Window &window,
                                                                rex::system::IGraphicsSystem *graphics) override;

    // For the import bindings and the tests.
    bf::platform::memory::MappedGuestSpace &space() { return *space_; }
    bf::platform::threads::Runtime &objects(); // every object by handle, whichever group made it
    void set_event(u32 handle);
    u32 dos_error(u32 status); // of an NT status
    bf::loader::start::KernelState *kernel() { return kernel_.get(); }
    const bf::loader::LoadedModule *loaded() const { return loaded_ ? loaded_.get() : nullptr; }
    const bf::reborn::StartConfig &config() const { return config_; }
    bf::loader::start::Thread *main_thread() const { return main_; }
    // The host path of a guest path of the game's links (game:, d:, update:). Empty when none holds it.
    std::filesystem::path host_path(std::string_view guest_path) const;
    // The guest path ReXGlue's VFS gives the module (ExLoadedImageName): the device path of the game's file.
    static std::string device_path(std::string_view guest_path);

    // The one host of the process, or null.
    static AppHost *current();

private:
    AppHost();

    std::unique_ptr<bf::platform::memory::MappedGuestSpace> space_;
    std::unique_ptr<bf::loader::start::KernelState> kernel_;
    std::unique_ptr<bf::runtime::FunctionTable> table_;
    std::unique_ptr<ObjectRouter> router_;
    std::unique_ptr<bf::loader::LoadedModule> loaded_;
    // The game's program, read by a thread of its own since image_to_come.
    struct Image
    {
        bf::loader::ReadModule module;
        std::string error; // not empty: it cannot be used
        bool found = false;
    };
    Image read_image(const std::filesystem::path &file) const;
    std::filesystem::path image_path_;
    std::future<Image> image_;
    bf::reborn::StartConfig config_;
    bf::loader::start::Thread *main_ = nullptr;
    bool set_up_ = false;
};

// Checks that every import Reborn's code looks up by name (bf::reborn::original_export) has an answer
// registered with bf::runtime::named_functions. false with the names that have none.
bool check_named_imports(std::vector<std::string> *missing);

} // namespace bf::app

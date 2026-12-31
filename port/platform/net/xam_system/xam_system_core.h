// Platform net, XAM system group (task T-0052): the answers of the 37 XAM imports Reborn does not touch (system
// information, allocation, the loader, content, enumerators, the guide UI and tasks), on guest memory in the
// Xbox byte order. No ReXGlue here: port/app/src/bind_xam.cpp reads the registers and calls these.
//
// Each answer is ReXGlue's (src/kernel/xam/xam_info.cpp, xam_video.cpp, xam_enum.cpp, xam_task.cpp,
// xam_content.cpp, xam_content_device.cpp, xam_ui.cpp and xam_user.cpp of the SDK copy), oddities included
// (docs/platform-net.md, design rule 3). Every value returned is an unsigned 32 bit one, which ReXGlue's hook
// zero extends in r3. A void entry and a stub leave r3 as it was.
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "codes.h"
#include "content_store.h"
#include "enumerators.h"
#include "guest_memory.h"
#include "runtime.h"

namespace bf::net::xam_system {

class System {
public:
    explicit System(Runtime &runtime) : rt_(runtime), content_(runtime), enumerators_(runtime) {}

    // Information.
    static uint32_t get_av_pack();
    static uint32_t get_game_region();
    uint32_t get_language() { return rt_.language(); }
    static uint32_t get_system_version();
    void get_video_mode(const Guest &g, uint32_t mode);
    uint32_t get_execution_id(const Guest &g, uint32_t info_ptr);

    // Allocation.
    uint32_t alloc(const Guest &g, uint32_t flags, uint32_t size, uint32_t out_ptr);
    uint32_t free(uint32_t address);

    // The loader.
    uint32_t loader_get_launch_data(const Guest &g, uint32_t buffer, uint32_t size);
    uint32_t loader_set_launch_data(const Guest &g, uint32_t data, uint32_t size);
    void loader_launch_title(const Guest &g, uint32_t name, uint32_t flags);
    void loader_terminate_title();

    // Content.
    uint32_t content_close(const Guest &g, uint32_t root, uint32_t overlapped);
    uint32_t content_create_enumerator(const Guest &g, uint32_t user, uint32_t device, uint32_t type, uint32_t flags,
                                       uint32_t items_per_enumerate, uint32_t size_ptr, uint32_t handle_out);
    uint32_t content_create_ex(const Guest &g, uint32_t user, uint32_t root, uint32_t data, uint32_t flags,
                               uint32_t disposition_ptr, uint32_t license_ptr, uint32_t overlapped);
    uint32_t content_delete(const Guest &g, uint32_t user, uint32_t data, uint32_t overlapped);
    uint32_t content_get_creator(const Guest &g, uint32_t user, uint32_t data, uint32_t is_creator_ptr,
                                 uint32_t xuid_ptr, uint32_t overlapped);
    uint32_t content_get_device_data(const Guest &g, uint32_t device, uint32_t out);
    uint32_t content_get_device_state(uint32_t device, uint32_t overlapped);
    uint32_t content_get_license_mask(const Guest &g, uint32_t mask_ptr, uint32_t overlapped);
    uint32_t content_set_thumbnail(const Guest &g, uint32_t user, uint32_t data, uint32_t buffer, uint32_t size,
                                   uint32_t overlapped);

    // Enumerators.
    static uint32_t create_enumerator_handle();
    uint32_t enumerate(const Guest &g, uint32_t handle, uint32_t flags, uint32_t buffer, uint32_t items_ptr,
                       uint32_t overlapped);
    uint32_t get_private_enum_structure(const Guest &g, uint32_t handle, uint32_t out_ptr);
    // The route of NtClose: false for a handle that is not ours.
    bool close_handle(uint32_t handle, uint32_t *status);
    // An enumerator of another group (task T-0170), for example the achievement enumerator of the XAM users group:
    // the guest object of XEnumerator::Initialize with `info`, a handle of our block, the items `list` writes.
    // XamEnumerate, XamGetPrivateEnumStructureFromHandle and NtClose then treat it as one of ours. 0 and the
    // handle, or the status (no memory) with the handle unchanged.
    uint32_t create_other_enumerator(const Guest &g, const EnumeratorInfo &info, std::shared_ptr<Enumerator> list,
                                     uint32_t *handle);

    // The guide UI. A dialog that the host would draw is not drawn here: forward is set and the binding gives
    // the call to the host's dialog (README.md, "What stays with the runtime").
    uint32_t show_signin_ui();
    uint32_t show_device_selector_ui(const Guest &g, uint32_t device_ptr, uint32_t overlapped);
    uint32_t show_keyboard_ui(const Guest &g, uint32_t default_text, uint32_t buffer, uint32_t buffer_length,
                              uint32_t overlapped, bool *forward);
    void show_dirty_disc_error_ui(uint32_t user, bool *forward);
    uint32_t show_message_box_ui_ex();
    void ui_stub(const char *name);  // the five stubs: a warning, and r3 as it was

    // Tasks.
    uint32_t task_schedule(const Guest &g, uint32_t callback, uint32_t message, uint32_t handle_ptr);
    static uint32_t task_should_exit();
    static uint32_t task_close_handle();

    struct LoaderData {
        bool present = false;
        std::vector<uint8_t> data;
        uint32_t flags = 0;
        std::string path;
    };
    LoaderData loader_data();
    size_t open_enumerators() { return enumerators_.count(); }

private:
    uint32_t immediate(uint32_t overlapped, uint32_t result);
    uint32_t dispatch_headless(uint32_t overlapped, std::function<uint32_t()> work);

    Runtime &rt_;
    ContentStore content_;
    EnumeratorTable enumerators_;
    std::mutex loader_mutex_;
    LoaderData loader_;
    std::atomic<bool> message_box_warned_{false};
};

}  // namespace bf::net::xam_system

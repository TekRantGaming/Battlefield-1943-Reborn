// Platform net, XAM system group (task T-0052): what the entries need from the runtime.
//
// port/app/src/bind_xam.cpp gives the program's (docs/platform-net.md, design rule 6). The host tests give their own.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace bf::net::xam_system {

// The configured display, after ReXGlue's clamps.
struct VideoMode {
    uint32_t width;
    uint32_t height;
    float refresh_rate;
};

// An enumerator as XamEnumerate uses one: ours, or one another group made.
class Enumerator {
public:
    virtual ~Enumerator() = default;
    // Writes the next items to buffer. Returns 0, or 0x12 when none is left.
    virtual uint32_t write_items(uint32_t buffer_address, uint8_t *buffer, uint32_t *written) = 0;
};

// The work of an overlapped call: returns the result and gives the extended error and the length.
using Work = std::function<uint32_t(uint32_t &extended_error, uint32_t &length)>;

class Runtime {
public:
    virtual ~Runtime() = default;

    // The system heap: a cleared block, 0x20 aligned, 0 when it is full.
    virtual uint32_t alloc(uint32_t size) = 0;
    virtual void free(uint32_t address) = 0;

    virtual uint64_t xuid() = 0;  // the profile's, as ReXGlue's content entries take it
    virtual uint32_t title_id() = 0;
    virtual std::filesystem::path content_root() = 0;
    virtual uint32_t license_mask() = 0;  // the setting license_mask
    virtual VideoMode video_mode() = 0;
    virtual uint32_t language() = 0;  // the title's, a number of XGetLanguage's
    virtual uint32_t execution_info(uint32_t *guest_address) = 0;  // the status, and the header's address
    virtual std::string module_path() = 0;

    // A folder as a guest device with the link "<root>:" on it, and its removal. unmount closes no file.
    virtual void mount(const std::string &root, const std::string &device, const std::filesystem::path &folder) = 0;
    virtual void unmount(const std::string &root, const std::string &device) = 0;
    virtual void close_files(const std::string &root) = 0;  // every file open below "<root>:"

    // Overlapped completions: at once, or later from the runtime's dispatch thread (the result is pending until
    // then; pre, 100 ms, the work, the completion, post).
    virtual void complete_now(uint32_t overlapped, uint32_t result, uint32_t extended_error, uint32_t length) = 0;
    virtual void complete_later(uint32_t overlapped, Work work, std::function<void()> pre,
                                std::function<void()> post) = 0;
    virtual void broadcast(uint32_t id, uint32_t data) = 0;
    virtual void sleep_ms(uint32_t ms) = 0;

    // An enumerator of another group (the achievement enumerator), or null.
    virtual std::shared_ptr<Enumerator> other_enumerator(uint32_t handle) = 0;
    // XamGetPrivateEnumStructureFromHandle of one of those: retains the handle and gives the guest object.
    virtual bool other_private_enumerator(uint32_t handle, uint32_t *guest_object) = 0;

    virtual bool headless() = 0;
    virtual bool has_dialogs() = 0;  // the host can draw a dialog

    virtual uint32_t module_stack_size() = 0;
    virtual uint32_t start_task_thread(uint32_t stack_size, uint32_t callback, uint32_t message) = 0;
    virtual void terminate_title() = 0;  // does not return on a guest thread
    virtual void exit_process(int code) = 0;

    virtual void warn(const char *text) = 0;
    virtual void error(const char *text) = 0;
};

}  // namespace bf::net::xam_system

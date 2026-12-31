// Platform net, XAM system group (task T-0052): the answers. xam_system_core.h.

#include "xam_system_core.h"

#include <algorithm>
#include <bit>
#include <cstdio>

namespace bf::net::xam_system {

namespace {

constexpr uint32_t kAvPackVga = 6;
constexpr uint32_t kRegionAll = 0xFFFF;
constexpr uint32_t kAllocWorkspace = 0x10000000;
constexpr uint32_t kAllocSystem = 0x04000000;
constexpr uint32_t kTaskHandle = 12345;
constexpr uint32_t kTaskStackMin = 0x4000;
constexpr uint32_t kUiCloseDelayMs = 100;
constexpr uint32_t kNotifySystemUi = 0x9;
constexpr uint32_t kNotifySigninChanged = 0xA;

namespace video_layout {
constexpr uint32_t width = 0x00;
constexpr uint32_t height = 0x04;
constexpr uint32_t interlaced = 0x08;
constexpr uint32_t widescreen = 0x0C;
constexpr uint32_t hi_def = 0x10;
constexpr uint32_t refresh_rate = 0x14;
constexpr uint32_t standard = 0x18;
constexpr uint32_t unknown_8a = 0x1C;
constexpr uint32_t unknown_01 = 0x20;
constexpr uint32_t size = 0x30;
}  // namespace video_layout

// What XamContentCreateEx tells the game it did.
enum class Disposition : uint32_t { unknown = 0, create = 1, open = 2 };

namespace create_mode {
constexpr uint32_t create_new = 1;
constexpr uint32_t create_always = 2;
constexpr uint32_t open_existing = 3;
constexpr uint32_t open_always = 4;
constexpr uint32_t truncate_existing = 5;
}  // namespace create_mode

// ReXGlue's two dummy devices (xam_content_device.cpp).
struct Device {
    uint32_t id;
    uint32_t type;
    uint64_t total;
    uint64_t free;
    const char16_t *name;
};
constexpr uint64_t kGb = 1024ull * 1024ull * 1024ull;
constexpr uint32_t kHdd = 1;
constexpr Device kDevices[] = {
    {1, 1, 20 * kGb, 3 * kGb, u"Dummy HDD"},
    {2, 4, 7 * kGb, 0, u"Dummy ODD"},
};

namespace device_layout {
constexpr uint32_t id = 0x0;
constexpr uint32_t type = 0x4;
constexpr uint32_t total = 0x8;
constexpr uint32_t free = 0x10;
constexpr uint32_t name = 0x18;
constexpr uint32_t name_units = 28;
constexpr uint32_t size = 0x50;
}  // namespace device_layout

const Device *find_device(uint32_t id)
{
    for (const Device &device : kDevices) {
        if (device.id == id)
            return &device;
    }
    return nullptr;
}

}  // namespace

namespace {

std::string hex(uint32_t value)
{
    char text[16];
    std::snprintf(text, sizeof text, "0x%X", unsigned(value));
    return text;
}

}  // namespace

uint32_t System::get_av_pack() { return kAvPackVga; }
uint32_t System::get_game_region() { return kRegionAll; }
uint32_t System::get_system_version() { return 0; }

// VdQueryVideoMode.
void System::get_video_mode(const Guest &g, uint32_t mode)
{
    if (!mode)
        return;
    namespace vl = video_layout;
    const VideoMode v = rt_.video_mode();
    g.fill(mode, 0, vl::size);
    g.store32(mode + vl::width, v.width);
    g.store32(mode + vl::height, v.height);
    g.store32(mode + vl::interlaced, 0);
    g.store32(mode + vl::widescreen, v.width * 3 >= v.height * 4);
    g.store32(mode + vl::hi_def, v.width >= 1280 || v.height >= 720);
    g.store32(mode + vl::refresh_rate, std::bit_cast<uint32_t>(v.refresh_rate));
    g.store32(mode + vl::standard, 1);  // NTSC
    g.store32(mode + vl::unknown_8a, 0x4A);
    g.store32(mode + vl::unknown_01, 1);
}

uint32_t System::get_execution_id(const Guest &g, uint32_t info_ptr)
{
    uint32_t address = 0;
    const uint32_t status = rt_.execution_info(&address);
    if (info_ptr)
        g.store32(info_ptr, code::failed(status) ? 0 : address);
    return code::failed(status) ? status : code::success;
}

// SDK 0.12 has a workspace of 384 KB for the title and a heap of XAM's own. Here both are the system heap.
uint32_t System::alloc(const Guest &g, uint32_t flags, uint32_t size, uint32_t out_ptr)
{
    if (!out_ptr)
        return code::e_invalidarg;
    g.store32(out_ptr, 0);
    if (flags && !(flags & (kAllocWorkspace | kAllocSystem))) {
        rt_.error(("XamAlloc: flags " + hex(flags) + " select no heap").c_str());
        return code::e_unexpected;
    }
    const uint32_t address = rt_.alloc(std::max(size, 1u));
    if (!address) {
        rt_.warn(("XamAlloc: no room for " + hex(size) + " bytes, flags " + hex(flags)).c_str());
        return code::e_outofmemory;
    }
    g.store32(out_ptr, address);
    return code::success;
}

uint32_t System::free(uint32_t address)
{
    rt_.free(address);
    return code::success;
}

uint32_t System::loader_get_launch_data(const Guest &g, uint32_t buffer, uint32_t size)
{
    std::lock_guard<std::mutex> hold(loader_mutex_);
    if (!loader_.present)
        return code::not_found;
    const size_t count = std::min<size_t>(loader_.data.size(), size);
    if (count && buffer)
        std::memcpy(g.ptr(buffer), loader_.data.data(), count);
    return code::success;
}

uint32_t System::loader_set_launch_data(const Guest &g, uint32_t data, uint32_t size)
{
    std::lock_guard<std::mutex> hold(loader_mutex_);
    loader_.present = size != 0;
    loader_.data.resize(size);
    if (size && data)
        std::memcpy(loader_.data.data(), g.ptr(data), size);
    return code::success;
}

void System::loader_launch_title(const Guest &g, uint32_t name, uint32_t flags)
{
    {
        std::lock_guard<std::mutex> hold(loader_mutex_);
        loader_.flags = flags;
        if (name) {
            std::string path = g.string8(name, g.length8(name));
            if (path.empty()) {
                path = "game:\\default.xex";
            } else if (path.find('\\') == std::string::npos) {
                // A bare name is taken next to the running module.
                const std::string module = rt_.module_path();
                const size_t cut = module.find_last_of('\\');
                if (cut != std::string::npos && cut != 0)
                    path = module.substr(0, cut) + "\\" + path;
            }
            loader_.path = path;
        }
    }
    rt_.terminate_title();
}

void System::loader_terminate_title()
{
    rt_.terminate_title();
}

System::LoaderData System::loader_data()
{
    std::lock_guard<std::mutex> hold(loader_mutex_);
    return loader_;
}

// KernelState::CompleteOverlappedImmediate: the length is all ones when the result is an error.
uint32_t System::immediate(uint32_t overlapped, uint32_t result)
{
    if (!overlapped)
        return result;
    rt_.complete_now(overlapped, result, result, result ? 0xFFFFFFFFu : 0u);
    return code::io_pending;
}

uint32_t System::content_close(const Guest &g, uint32_t root, uint32_t overlapped)
{
    return immediate(overlapped, content_.close(g.string8(root, g.length8(root))));
}

uint32_t System::content_create_enumerator(const Guest &g, uint32_t, uint32_t device, uint32_t type, uint32_t,
                                           uint32_t items_per_enumerate, uint32_t size_ptr, uint32_t handle_out)
{
    if ((device && !find_device(device)) || !handle_out) {
        if (size_ptr)
            g.store32(size_ptr, 0);
        return code::e_invalidarg;
    }
    if (size_ptr)
        g.store32(size_ptr, content_layout::data_size * items_per_enumerate);

    std::vector<uint8_t> items;
    if (!device || device == kHdd) {
        const uint64_t xuid = rt_.xuid();
        const auto append = [&items](const std::vector<Record> &records) {
            for (const Record &record : records)
                items.insert(items.end(), record.bytes.begin(), record.bytes.begin() + content_layout::data_size);
        };
        append(content_.list(xuid, type));
        if (xuid)
            append(content_.list(0, type));
    }

    const EnumeratorInfo info{0xFF, 0xFE, 0x20005, 0x20007, 0, items_per_enumerate};
    auto list = std::make_shared<StaticEnumerator>(items_per_enumerate, content_layout::data_size, std::move(items));
    uint32_t handle = 0;
    const uint32_t status = enumerators_.create(g, info, std::move(list), &handle);
    if (code::failed(status))
        return status == code::status_no_memory ? code::not_enough_memory : status;
    g.store32(handle_out, handle);
    return code::success;
}

uint32_t System::content_create_ex(const Guest &g, uint32_t, uint32_t root, uint32_t data, uint32_t flags,
                                   uint32_t disposition_ptr, uint32_t license_ptr, uint32_t overlapped)
{
    uint64_t xuid = rt_.xuid();
    const Record record = Record::from_guest(g.ptr(data));
    if (record.content_type() == content_layout::type_marketplace)
        xuid = 0;
    if (overlapped && disposition_ptr)
        g.store32(disposition_ptr, 0);

    Work work = [this, g, xuid, name = g.string8(root, g.length8(root)), flags, record, disposition_ptr,
                 license_ptr](uint32_t &extended_error, uint32_t &length) -> uint32_t {
        uint32_t result = code::invalid_parameter;
        Disposition disposition = Disposition::unknown;
        switch (flags & 0xF) {
        case create_mode::create_new:
            if (content_.exists(xuid, record))
                result = code::already_exists;
            else
                disposition = Disposition::create;
            break;
        case create_mode::create_always:
            content_.close(name);
            if (content_.exists(xuid, record) && content_.remove(xuid, record) != code::success)
                result = code::access_denied;
            else
                disposition = Disposition::create;
            break;
        case create_mode::open_existing:
            if (!content_.exists(xuid, record))
                result = code::path_not_found;
            else
                disposition = Disposition::open;
            break;
        case create_mode::open_always:
            disposition = content_.exists(xuid, record) ? Disposition::open : Disposition::create;
            break;
        case create_mode::truncate_existing:
            if (!content_.exists(xuid, record)) {
                result = code::path_not_found;
            } else {
                content_.close(name);
                if (content_.remove(xuid, record) != code::success)
                    result = code::access_denied;
                else
                    disposition = Disposition::create;
            }
            break;
        default:
            break;
        }

        uint32_t license = 0;
        if (disposition == Disposition::create) {
            result = content_.create(name, xuid, record);
            if (result == code::success) {
                result = content_.write_header(xuid, record);
                if (result != code::success) {  // no header, no package
                    content_.close(name);
                    content_.remove(xuid, record);
                }
            }
        } else if (disposition == Disposition::open) {
            result = content_.open(name, xuid, record, &license);
        }
        if (license_ptr && result == code::success)
            g.store32(license_ptr, license);
        if (disposition_ptr)
            g.store32(disposition_ptr, uint32_t(disposition));
        extended_error = code::hresult_from_win32(result);
        length = uint32_t(disposition);
        return result;
    };

    if (!overlapped) {
        uint32_t extended_error, length;
        return work(extended_error, length);
    }
    rt_.complete_later(overlapped, std::move(work), nullptr, nullptr);
    return code::io_pending;
}

uint32_t System::content_delete(const Guest &g, uint32_t, uint32_t data, uint32_t overlapped)
{
    const uint64_t xuid = rt_.xuid();
    return immediate(overlapped, content_.remove(xuid, Record::from_guest(g.ptr(data))));
}

uint32_t System::content_get_creator(const Guest &g, uint32_t, uint32_t data, uint32_t is_creator_ptr,
                                     uint32_t xuid_ptr, uint32_t overlapped)
{
    const uint64_t xuid = rt_.xuid();
    const Record record = Record::from_guest(g.ptr(data));
    uint32_t result = code::success;
    if (content_.exists(xuid, record)) {
        const bool save = record.content_type() == content_layout::type_saved_game;
        if (is_creator_ptr)
            g.store32(is_creator_ptr, save);
        if (xuid_ptr)
            g.store64(xuid_ptr, save ? xuid : 0);
    } else {
        result = code::path_not_found;
    }
    return immediate(overlapped, result);
}

uint32_t System::content_get_device_data(const Guest &g, uint32_t device, uint32_t out)
{
    const Device *info = find_device(device);
    if (!info)
        return code::device_not_connected;
    if (out) {
        namespace dl = device_layout;
        g.fill(out, 0, dl::size);
        g.store32(out + dl::id, info->id);
        g.store32(out + dl::type, info->type);
        g.store64(out + dl::total, info->total);
        g.store64(out + dl::free, info->free);
        g.store_string16(out + dl::name, info->name, dl::name_units);
    }
    return code::success;
}

uint32_t System::content_get_device_state(uint32_t device, uint32_t overlapped)
{
    if (find_device(device))
        return immediate(overlapped, code::success);
    if (!overlapped)
        return code::device_not_connected;
    rt_.complete_now(overlapped, code::function_failed, code::device_not_connected, 0);
    return code::io_pending;
}

uint32_t System::content_get_license_mask(const Guest &g, uint32_t mask_ptr, uint32_t overlapped)
{
    const uint32_t mask = rt_.license_mask();
    if (mask_ptr)
        g.store32(mask_ptr, mask);
    return immediate(overlapped, code::success);
}

uint32_t System::content_set_thumbnail(const Guest &g, uint32_t, uint32_t data, uint32_t buffer, uint32_t size,
                                       uint32_t overlapped)
{
    const uint64_t xuid = rt_.xuid();
    const Record record = Record::from_guest(g.ptr(data));
    return immediate(overlapped, content_.set_thumbnail(xuid, record, buffer ? g.ptr(buffer) : nullptr, size));
}

uint32_t System::create_enumerator_handle()
{
    return code::invalid_parameter;
}

uint32_t System::enumerate(const Guest &g, uint32_t handle, uint32_t, uint32_t buffer, uint32_t items_ptr,
                           uint32_t overlapped)
{
    const auto find = [this, handle] {
        return is_our_handle(handle) ? enumerators_.find(handle) : rt_.other_enumerator(handle);
    };
    if (!find()) {
        if (!overlapped && items_ptr)
            g.store32(items_ptr, 0);
        return code::invalid_handle;
    }
    // The handle is looked up again when the work runs: a list that was closed meanwhile is none.
    const auto run = [g, find, buffer](uint32_t &extended_error, uint32_t &length) -> uint32_t {
        uint32_t result = code::invalid_parameter, count = 0;
        if (const std::shared_ptr<Enumerator> list = find(); !list)
            result = code::invalid_handle;
        else if (buffer)
            result = list->write_items(buffer, g.ptr(buffer), &count);
        extended_error = code::hresult_from_win32(result);
        length = count;
        return result;
    };
    if (overlapped) {
        // The result word says only that it failed. Why is in the extended error.
        rt_.complete_later(
            overlapped,
            [run](uint32_t &extended_error, uint32_t &length) -> uint32_t {
                return run(extended_error, length) == code::success ? code::success : code::function_failed;
            },
            nullptr, nullptr);
        return code::io_pending;
    }
    uint32_t extended_error = 0, count = 0;
    const uint32_t result = run(extended_error, count);
    if (items_ptr)
        g.store32(items_ptr, result == code::success ? count : 0);
    return result;
}

uint32_t System::get_private_enum_structure(const Guest &g, uint32_t handle, uint32_t out_ptr)
{
    uint32_t object = 0;
    const bool found = is_our_handle(handle) ? enumerators_.retain(handle, &object)
                                             : rt_.other_private_enumerator(handle, &object);
    if (!found)
        return code::status_invalid_handle;
    if (out_ptr)
        g.store32(out_ptr, object);
    return code::success;
}

uint32_t System::create_other_enumerator(const Guest &g, const EnumeratorInfo &info, std::shared_ptr<Enumerator> list,
                                         uint32_t *handle)
{
    return enumerators_.create(g, info, std::move(list), handle);
}

bool System::close_handle(uint32_t handle, uint32_t *status)
{
    if (!is_our_handle(handle))
        return false;
    *status = enumerators_.close(handle);
    return true;
}

uint32_t System::show_signin_ui()
{
    rt_.broadcast(kNotifySigninChanged, 1);
    rt_.broadcast(kNotifySystemUi, 0);
    return code::success;
}

// xeXamDispatchHeadless: the UI notifications around the work.
uint32_t System::dispatch_headless(uint32_t overlapped, std::function<uint32_t()> work)
{
    const auto pre = [this] { rt_.broadcast(kNotifySystemUi, 1); };
    const auto post = [this] {
        rt_.sleep_ms(kUiCloseDelayMs);
        rt_.broadcast(kNotifySystemUi, 0);
    };
    if (!overlapped) {
        pre();
        const uint32_t result = work();
        post();
        return result;
    }
    rt_.complete_later(
        overlapped,
        [work = std::move(work)](uint32_t &extended_error, uint32_t &length) {
            const uint32_t result = work();
            extended_error = result;
            length = 0;
            return result;
        },
        pre, post);
    return code::io_pending;
}

uint32_t System::show_device_selector_ui(const Guest &g, uint32_t device_ptr, uint32_t overlapped)
{
    return dispatch_headless(overlapped, [g, device_ptr] {
        if (device_ptr)
            g.store32(device_ptr, kHdd);
        return code::success;
    });
}

uint32_t System::show_keyboard_ui(const Guest &g, uint32_t default_text, uint32_t buffer, uint32_t buffer_length,
                                  uint32_t overlapped, bool *forward)
{
    *forward = false;
    if (!buffer)
        return code::invalid_parameter;
    if (!rt_.headless() && rt_.has_dialogs()) {
        *forward = true;
        return code::success;
    }
    return dispatch_headless(overlapped, [g, default_text, buffer, buffer_length] {
        if (!default_text)
            g.fill(buffer, 0, size_t(buffer_length) * 2);
        else
            g.store_string16(buffer, g.string16_unswapped(default_text), buffer_length);
        return code::success;
    });
}

void System::show_dirty_disc_error_ui(uint32_t user, bool *forward)
{
    *forward = rt_.has_dialogs();
    if (*forward)
        return;
    const std::string called = "XamShowDirtyDiscErrorUI called! user_index=" + std::to_string(user);
    rt_.error(called.c_str());
    rt_.error("This indicates a disc/file read error. Check that all game files exist.");
    rt_.error("Disc Read Error: the game ends");
    rt_.exit_process(1);
}

uint32_t System::show_message_box_ui_ex()
{
    if (!message_box_warned_.exchange(true))
        rt_.warn("[STUB] XamShowMessageBoxUIEx: not implemented");
    return code::success;
}

void System::ui_stub(const char *name)
{
    const std::string text = std::string(name) + " STUB";
    rt_.warn(text.c_str());
}

uint32_t System::task_schedule(const Guest &g, uint32_t callback, uint32_t message, uint32_t handle_ptr)
{
    if (handle_ptr)
        g.store32(handle_ptr, kTaskHandle);
    const uint32_t stack = std::max(kTaskStackMin, (rt_.module_stack_size() + 0xFFF) & 0xFFFFF000u);
    const uint32_t status = rt_.start_task_thread(stack, callback, message);
    if (code::failed(status)) {
        rt_.error("XAM task creation failed");
        return status;
    }
    return code::success;
}

uint32_t System::task_should_exit() { return 0; }
uint32_t System::task_close_handle() { return code::success; }

}  // namespace bf::net::xam_system

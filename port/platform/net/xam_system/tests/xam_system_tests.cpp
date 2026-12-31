// Platform net, XAM system group (task T-0052): host tests of the answers, without the game and without ReXGlue,
// on Windows and Linux. A buffer stands for guest memory and a folder made here for the content root. The
// expected values are ReXGlue's (read in the SDK copy). On Windows tests/rex_xam_diff.cpp also compares the
// entries with ReXGlue's own on random sequences.

#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "xam_system_core.h"

#include "../../../core/files/files.h"

namespace xs = bf::net::xam_system;
namespace fs = std::filesystem;
namespace cl = xs::content_layout;

namespace {

int g_checks = 0;
int g_failed = 0;

void check_true(bool ok, int line, const char *what)
{
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("FAIL line %d: %s\n", line, what);
    }
}

#define CHECK(...) check_true(bool(__VA_ARGS__), __LINE__, #__VA_ARGS__)

constexpr uint64_t kXuid = 0xB13EBABEBABEBABEull;
constexpr uint32_t kTitle = 0x454108B4;
constexpr uint32_t kOtherHandle = 0xF8000010;

// Guest addresses the tests use.
constexpr uint32_t kOut = 0x100;
constexpr uint32_t kOut2 = 0x110;
constexpr uint32_t kRootName = 0x200;
constexpr uint32_t kData = 0x400;
constexpr uint32_t kBuffer = 0x1000;
constexpr uint32_t kOverlapped = 0x2000;
constexpr uint32_t kText = 0x3000;

struct Completion {
    uint32_t overlapped, result, extended_error, length;
};

struct OneItem final : xs::Enumerator {
    bool done = false;
    uint32_t seen_address = 0;
    uint32_t write_items(uint32_t address, uint8_t *buffer, uint32_t *written) override
    {
        seen_address = address;
        if (done)
            return 0x12;
        done = true;
        buffer[0] = 0x5A;
        *written = 1;
        return 0;
    }
};

struct TestRuntime : xs::Runtime {
    fs::path root;
    uint32_t next = 0x40000;
    bool heap_full = false;
    std::vector<uint32_t> freed;
    std::vector<std::string> events;  // mounts and files closed, in order
    std::vector<Completion> completions;
    struct Later {
        uint32_t overlapped;
        xs::Work work;
        std::function<void()> pre, post;
    };
    std::vector<Later> later;
    std::vector<std::pair<uint32_t, uint32_t>> broadcasts;
    uint32_t slept = 0;
    bool is_headless = false;
    bool dialogs = false;
    uint32_t stack = 0x40000;
    uint32_t create_status = 0;
    uint32_t exec_status = 0;
    std::vector<uint32_t> task;
    int terminated = 0;
    int exit_code = -1;
    int warns = 0;
    int errors = 0;
    uint32_t mask = 0;
    std::shared_ptr<OneItem> other = std::make_shared<OneItem>();
    int other_retained = 0;
    xs::VideoMode mode{1280, 720, 60.0f};

    uint32_t alloc(uint32_t size) override
    {
        if (heap_full)
            return 0;
        const uint32_t at = next;
        next += (size + 0x1F) & ~0x1Fu;
        return at;
    }
    void free(uint32_t address) override { freed.push_back(address); }
    uint64_t xuid() override { return kXuid; }
    uint32_t title_id() override { return kTitle; }
    fs::path content_root() override { return root; }
    uint32_t license_mask() override { return mask; }
    xs::VideoMode video_mode() override { return mode; }
    uint32_t language() override { return 4; }
    uint32_t execution_info(uint32_t *address) override
    {
        *address = 0x30001230;
        return exec_status;
    }
    std::string module_path() override { return "game:\\default.xex"; }
    void mount(const std::string &name, const std::string &device, const fs::path &) override
    {
        events.push_back("mount " + name + " " + device);
    }
    void unmount(const std::string &name, const std::string &device) override
    {
        events.push_back("unmount " + name + " " + device);
    }
    void close_files(const std::string &name) override { events.push_back("close " + name); }
    void complete_now(uint32_t o, uint32_t result, uint32_t extended, uint32_t length) override
    {
        completions.push_back({o, result, extended, length});
    }
    void complete_later(uint32_t o, xs::Work work, std::function<void()> pre, std::function<void()> post) override
    {
        later.push_back({o, std::move(work), std::move(pre), std::move(post)});
    }
    void broadcast(uint32_t id, uint32_t data) override { broadcasts.emplace_back(id, data); }
    void sleep_ms(uint32_t ms) override { slept += ms; }
    std::shared_ptr<xs::Enumerator> other_enumerator(uint32_t handle) override
    {
        if (handle == kOtherHandle)
            return other;
        return nullptr;
    }
    bool other_private_enumerator(uint32_t handle, uint32_t *object) override
    {
        if (handle != kOtherHandle)
            return false;
        ++other_retained;
        *object = 0x30002000;
        return true;
    }
    bool headless() override { return is_headless; }
    bool has_dialogs() override { return dialogs; }
    uint32_t module_stack_size() override { return stack; }
    uint32_t start_task_thread(uint32_t size, uint32_t callback, uint32_t message) override
    {
        task = {size, callback, message};
        return create_status;
    }
    void terminate_title() override { ++terminated; }
    void exit_process(int code) override { exit_code = code; }
    void warn(const char *) override { ++warns; }
    void error(const char *) override { ++errors; }

    // The dispatch thread's part: the oldest deferred call.
    Completion dispatch()
    {
        Later l = std::move(later.front());
        later.erase(later.begin());
        if (l.pre)
            l.pre();
        uint32_t extended = 0xEEEEEEEE, length = 0xEEEEEEEE;
        const uint32_t result = l.work(extended, length);
        if (l.post)
            l.post();
        return {l.overlapped, result, extended, length};
    }
};

// The content mounts of the binding with BF_PLATFORM_CORE_FILES (task T-0107): the files group's file system.
struct FilesMountRuntime final : TestRuntime {
    bf::platform::files::FileSystem files;
    void mount(const std::string &name, const std::string &device, const fs::path &folder) override
    {
        files.mount_package(name, device, folder);
    }
    void unmount(const std::string &name, const std::string &device) override
    {
        files.unmount_package(name, device);
    }
    void close_files(const std::string &name) override { files.close_below(name + ":"); }
};

// What the file calls need, on a fixture's memory.
struct FileCalls final : bf::platform::files::Runtime {
    explicit FileCalls(std::vector<uint8_t> &memory) : memory_(memory) {}
    uint8_t *translate(uint32_t address) override { return memory_.data() + address; }
    uint32_t read_buffer(uint32_t address, uint32_t, uint8_t **host) override
    {
        *host = memory_.data() + address;
        return 0;
    }
    void read_done(uint32_t, uint32_t) override {}
    bool is_event(uint32_t) override { return false; }
    void set_event(uint32_t) override {}
    void queue_apc(uint32_t, uint32_t, uint32_t, uint32_t) override {}

private:
    std::vector<uint8_t> &memory_;
};

template <typename ContentRuntime = TestRuntime>
struct FixtureOf {
    std::vector<uint8_t> memory = std::vector<uint8_t>(0x80000, 0xCD);
    ContentRuntime rt;
    xs::System sys{rt};
    xs::Guest g{memory.data()};

    FixtureOf()
    {
        static int number = 0;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        rt.root = fs::temp_directory_path() /
                  ("bf_xam_system_" + std::to_string(stamp) + "_" + std::to_string(++number));
        fs::create_directories(rt.root);
    }
    ~FixtureOf()
    {
        std::error_code error;
        fs::remove_all(rt.root, error);  // the folder made above
    }
    FixtureOf(const FixtureOf &) = delete;
    FixtureOf &operator=(const FixtureOf &) = delete;

    void text8(uint32_t at, const std::string &text) { std::memcpy(g.ptr(at), text.c_str(), text.size() + 1); }

    void data(uint32_t type, const std::string &name, const std::u16string &display = u"My save")
    {
        g.fill(kData, 0, cl::data_size + 0x10);
        g.store32(kData + cl::device_id, 1);
        g.store32(kData + cl::content_type, type);
        g.store_string16(kData + cl::display_name, display, cl::display_units);
        text8(kData + cl::file_name, name);
    }

    uint32_t create(const char *root_name, uint32_t flags, uint32_t overlapped = 0)
    {
        text8(kRootName, root_name);
        g.store32(kOut, 0xAAAAAAAA);
        g.store32(kOut2, 0xAAAAAAAA);
        return sys.content_create_ex(g, 0, kRootName, kData, flags, kOut, kOut2, overlapped);
    }

    uint32_t close(const char *root_name)
    {
        text8(kRootName, root_name);
        return sys.content_close(g, kRootName, 0);
    }

    fs::path header(const char *name, const char *type = "00000001", const char *xuid = "B13EBABEBABEBABE") const
    {
        return rt.root / xuid / "454108B4" / "Headers" / type / (std::string(name) + ".header");
    }

    fs::path package(const char *name, const char *type = "00000001", const char *xuid = "B13EBABEBABEBABE") const
    {
        return rt.root / xuid / "454108B4" / type / name;
    }
};

using Fixture = FixtureOf<>;

// XamContentCreateEx and XamContentClose with the files group under them.
void test_content_files()
{
    namespace pf = bf::platform::files;
    FixtureOf<FilesMountRuntime> f;
    FileCalls calls(f.memory);
    pf::FileSystem &files = f.rt.files;
    constexpr uint32_t handle_out = 0x3800, block = 0x3810, attributes = 0x3820, name = 0x3830, text = 0x3840;
    constexpr uint32_t read_write = 0xC0000000, read_only = 0x80000000, synchronous = 0x20;
    const auto open = [&](const std::string &path, uint32_t access, uint32_t disposition) {
        f.text8(text, path);
        f.g.store32(name, uint32_t(path.size()) << 16 | uint32_t(path.size() + 1));
        f.g.store32(name + 4, text);
        f.g.store32(attributes, 0);
        f.g.store32(attributes + 4, name);
        f.g.store32(attributes + 8, 0x40);
        return files.create_file(calls, handle_out, access, attributes, block, 0, 0, 0, disposition, synchronous);
    };

    f.data(1, "ONE");
    CHECK(f.create("save", 1) == 0);
    CHECK(open("save:\\slot.dat", read_write, 2).status == 0);
    const uint32_t file = f.g.load32(handle_out);
    std::memcpy(f.g.ptr(kBuffer), "one", 3);
    CHECK(files.write_file(calls, file, 0, 0, 0, block, kBuffer, 3, 0).status == 0);

    CHECK(f.close("save") == 0);
    CHECK(files.read_file(calls, file, 0, 0, 0, block, kBuffer, 3, 0).status == pf::status::invalid_handle);
    CHECK(files.open_handles() == 0);
    CHECK(open("save:\\slot.dat", read_only, 1).status == pf::status::object_path_not_found);  // no such link
    CHECK(fs::file_size(f.package("ONE") / "slot.dat") == 3);

    f.data(1, "TWO");
    CHECK(f.create("save", 1) == 0);
    CHECK(open("save:\\slot.dat", read_only, 1).status == pf::status::object_name_not_found);
    CHECK(open("save:\\slot.dat", read_write, 2).status == 0);
    // Create always on the same root: closed with the file open, deleted, made again empty.
    CHECK(f.create("save", 2) == 0);
    CHECK(files.open_handles() == 0);
    CHECK(!fs::exists(f.package("TWO") / "slot.dat"));
    CHECK(fs::exists(f.package("ONE") / "slot.dat"));
    CHECK(f.close("save") == 0);
}

void test_information()
{
    Fixture f;
    CHECK(xs::System::get_av_pack() == 6);
    CHECK(xs::System::get_game_region() == 0xFFFF);
    CHECK(f.sys.get_language() == 4);
    CHECK(xs::System::get_system_version() == 0);

    f.sys.get_video_mode(f.g, kBuffer);
    const uint32_t expected[12] = {1280, 720, 0, 1, 1, std::bit_cast<uint32_t>(60.0f), 1, 0x4A, 1, 0, 0, 0};
    for (uint32_t i = 0; i < 12; ++i)
        CHECK(f.g.load32(kBuffer + 4 * i) == expected[i]);
    CHECK(f.g.load32(kBuffer + 0x30) == 0xCDCDCDCD);
    f.rt.mode = {640, 480, 50.0f};
    f.sys.get_video_mode(f.g, kBuffer);
    CHECK(f.g.load32(kBuffer + 0xC) == 1);  // 640 x 480 counts as wide: 1920 >= 1920
    CHECK(f.g.load32(kBuffer + 0x10) == 0);
    f.rt.mode = {1024, 1024, 60.0f};
    f.sys.get_video_mode(f.g, kBuffer);
    CHECK(f.g.load32(kBuffer + 0xC) == 0);
    CHECK(f.g.load32(kBuffer + 0x10) == 1);

    CHECK(f.sys.get_execution_id(f.g, kOut) == 0);
    CHECK(f.g.load32(kOut) == 0x30001230);
    f.g.store32(kOut, 7);
    f.rt.exec_status = 0xC0000225;
    CHECK(f.sys.get_execution_id(f.g, kOut) == 0xC0000225);
    CHECK(f.g.load32(kOut) == 0);
}

void test_allocation()
{
    Fixture f;
    CHECK(f.sys.alloc(f.g, 0x18000000, 0x40, kOut) == 0);
    CHECK(f.g.load32(kOut) == 0x40000);
    CHECK(f.sys.free(0x40000) == 0);
    CHECK(f.rt.freed == std::vector<uint32_t>{0x40000});
    CHECK(f.sys.alloc(f.g, 0, 0, kOut) == 0 && f.g.load32(kOut) == 0x40040);  // nothing is one byte
    CHECK(f.sys.alloc(f.g, 0x04000000, 0x20, kOut) == 0 && f.g.load32(kOut) == 0x40060);
    CHECK(f.sys.alloc(f.g, 0x10100000, 0x20, 0) == 0x80070057);
    CHECK(f.rt.warns == 0 && f.rt.errors == 0);
    // Flags that name no heap, and a heap that is full.
    CHECK(f.sys.alloc(f.g, 0x08000000, 0x20, kOut) == 0x8000FFFF && f.g.load32(kOut) == 0);
    CHECK(f.rt.errors == 1);
    f.g.store32(kOut, 7);
    f.rt.heap_full = true;
    CHECK(f.sys.alloc(f.g, 0, 0x40, kOut) == 0x8007000E && f.g.load32(kOut) == 0);
    CHECK(f.rt.warns == 1);
}

void test_loader()
{
    Fixture f;
    CHECK(f.sys.loader_get_launch_data(f.g, kBuffer, 16) == 0x490);
    f.text8(kData, "CDX1launch");
    CHECK(f.sys.loader_set_launch_data(f.g, kData, 10) == 0);
    CHECK(f.sys.loader_get_launch_data(f.g, kBuffer, 4) == 0);
    CHECK(std::memcmp(f.g.ptr(kBuffer), "CDX1\xCD", 5) == 0);
    CHECK(f.sys.loader_get_launch_data(f.g, kBuffer, 64) == 0);
    CHECK(std::memcmp(f.g.ptr(kBuffer), "CDX1launch\xCD", 11) == 0);
    CHECK(f.sys.loader_set_launch_data(f.g, kData, 0) == 0);
    CHECK(f.sys.loader_get_launch_data(f.g, kBuffer, 4) == 0x490);

    f.text8(kText, "other.xex");
    f.sys.loader_launch_title(f.g, kText, 2);
    CHECK(f.sys.loader_data().path == "game:\\other.xex" && f.sys.loader_data().flags == 2);
    f.text8(kText, "d:\\x.xex");
    f.sys.loader_launch_title(f.g, kText, 0);
    CHECK(f.sys.loader_data().path == "d:\\x.xex");
    f.text8(kText, "");
    f.sys.loader_launch_title(f.g, kText, 0);
    CHECK(f.sys.loader_data().path == "game:\\default.xex");
    f.sys.loader_launch_title(f.g, 0, 0x100);  // the dashboard: the path stays
    CHECK(f.sys.loader_data().path == "game:\\default.xex" && f.sys.loader_data().flags == 0x100);
    f.sys.loader_terminate_title();
    CHECK(f.rt.terminated == 5);
}

void test_devices()
{
    Fixture f;
    CHECK(f.sys.content_get_device_data(f.g, 1, kBuffer) == 0);
    CHECK(f.g.load32(kBuffer) == 1 && f.g.load32(kBuffer + 4) == 1);
    CHECK(f.g.load32(kBuffer + 8) == 5 && f.g.load32(kBuffer + 0xC) == 0);  // 20 GB
    CHECK(f.g.load32(kBuffer + 0x10) == 0 && f.g.load32(kBuffer + 0x14) == 0xC0000000);  // 3 GB
    CHECK(f.g.load16(kBuffer + 0x18) == 'D' && f.g.load16(kBuffer + 0x18 + 16) == 'D');
    CHECK(f.g.load16(kBuffer + 0x18 + 18) == 0 && f.g.load32(kBuffer + 0x4C) == 0);
    CHECK(f.g.load32(kBuffer + 0x50) == 0xCDCDCDCD);
    CHECK(f.sys.content_get_device_data(f.g, 2, kBuffer) == 0);
    CHECK(f.g.load32(kBuffer + 4) == 4 && f.g.load32(kBuffer + 8) == 1 && f.g.load32(kBuffer + 0xC) == 0xC0000000);
    CHECK(f.sys.content_get_device_data(f.g, 3, kBuffer) == 0x48F);

    CHECK(f.sys.content_get_device_state(1, 0) == 0);
    CHECK(f.sys.content_get_device_state(0, 0) == 0x48F);
    CHECK(f.sys.content_get_device_state(2, kOverlapped) == 0x3E5);
    CHECK(f.rt.completions.back().result == 0 && f.rt.completions.back().length == 0);
    CHECK(f.sys.content_get_device_state(9, kOverlapped) == 0x3E5);
    const Completion c = f.rt.completions.back();
    CHECK(c.result == 0x65B && c.extended_error == 0x48F && c.length == 0);

    f.rt.mask = 0x80000001;
    CHECK(f.sys.content_get_license_mask(f.g, kOut, 0) == 0 && f.g.load32(kOut) == 0x80000001);
    CHECK(f.sys.content_get_license_mask(f.g, kOut, kOverlapped) == 0x3E5);
    CHECK(f.rt.completions.back().overlapped == kOverlapped);
}

void test_content_create()
{
    Fixture f;
    f.data(1, "SAVE");
    CHECK(f.create("sv", 3) == 3);  // open existing: no path
    CHECK(f.g.load32(kOut) == 0 && f.g.load32(kOut2) == 0xAAAAAAAA);  // the license only with the content
    CHECK(f.create("sv", 5) == 3);
    CHECK(f.create("sv", 0) == 0x57);
    CHECK(f.create("sv", 6) == 0x57);

    CHECK(f.create("sv", 1) == 0);
    CHECK(f.g.load32(kOut) == 1);
    CHECK(fs::is_directory(f.package("SAVE")));
    CHECK(fs::file_size(f.header("SAVE")) == 0x148);
    CHECK(f.rt.events.back() == "mount sv \\Device\\Content\\1\\");
    {
        std::ifstream in(f.header("SAVE"), std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(bytes.size() == 0x148 && std::memcmp(bytes.data(), f.g.ptr(kData), 0x134) == 0);
        CHECK(bytes.size() == 0x148 && bf::net::load_be32(bytes.data(), cl::title_id) == kTitle);
        CHECK(bytes.size() == 0x148 && bf::net::load_be32(bytes.data(), cl::xuid) == 0);
    }

    CHECK(f.create("other", 1) == 0xB7);  // create new, it is there
    CHECK(f.g.load32(kOut) == 0);
    CHECK(f.create("SV", 3) == 0xB7);  // the root is open, whatever its case
    CHECK(f.g.load32(kOut) == 2);
    CHECK(f.sys.content_delete(f.g, 0, kData, 0) == 5);  // open content is not deleted

    // A create that fails on an open root leaves nothing.
    f.data(1, "SECOND");
    CHECK(f.create("sv", 4) == 0xB7);
    CHECK(f.g.load32(kOut) == 1);
    CHECK(!fs::exists(f.header("SECOND")) && !fs::exists(f.package("SECOND")));

    // Another root does not make open content again: it cannot be deleted.
    f.data(1, "SAVE");
    CHECK(f.create("other", 2) == 5 && f.g.load32(kOut) == 0);
    CHECK(f.create("other", 5) == 5 && f.g.load32(kOut) == 0);
    CHECK(fs::exists(f.header("SAVE")) && fs::exists(f.package("SAVE")));

    CHECK(f.close("SV") == 0);
    CHECK(f.rt.events[f.rt.events.size() - 2] == "close sv");  // the opener's spelling
    CHECK(f.rt.events.back() == "unmount sv \\Device\\Content\\1\\");
    CHECK(f.close("sv") == 2);

    // A license mask after the record, in the host's byte order.
    f.data(1, "SAVE");
    {
        const uint32_t mask = 0x00000105;
        std::ofstream(f.header("SAVE"), std::ios::binary | std::ios::app)
            .write(reinterpret_cast<const char *>(&mask), 4);
    }
    CHECK(f.create("sv", 4) == 0);
    CHECK(f.g.load32(kOut) == 2 && f.g.load32(kOut2) == 0x105);

    // Create always closes the root, deletes and makes the package again.
    std::ofstream(f.package("SAVE") / "file.bin") << "x";
    CHECK(f.create("sv", 2) == 0);
    CHECK(f.g.load32(kOut) == 1 && f.g.load32(kOut2) == 0);
    CHECK(!fs::exists(f.package("SAVE") / "file.bin"));
    std::ofstream(f.package("SAVE") / "file.bin") << "x";
    CHECK(f.create("sv", 5) == 0);
    CHECK(f.g.load32(kOut) == 1 && !fs::exists(f.package("SAVE") / "file.bin"));
    CHECK(f.close("sv") == 0);

    // Where the header cannot be written there is no package either: the error is told.
    f.data(1, "NOPLACE");
    fs::create_directories(f.header("NOPLACE"));
    CHECK(f.create("np", 1) == 2 && f.g.load32(kOut) == 1);
    CHECK(!fs::exists(f.package("NOPLACE")));
    CHECK(f.close("np") == 2);

    // Marketplace content is kept under xuid 0.
    f.data(2, "DLC");
    CHECK(f.create("dlc", 1) == 0);
    CHECK(fs::is_directory(f.package("DLC", "00000002", "0000000000000000")));
    CHECK(fs::exists(f.header("DLC", "00000002", "0000000000000000")));

    // With an overlapped: pending, then the work with the extended error and the disposition as the length.
    f.data(1, "LATER");
    CHECK(f.create("later", 3, kOverlapped) == 0x3E5);
    CHECK(f.g.load32(kOut) == 0);  // cleared before the work
    Completion c = f.rt.dispatch();
    CHECK(c.result == 3 && c.extended_error == 0x80070003 && c.length == 0 && c.overlapped == kOverlapped);
    CHECK(f.create("later", 1, kOverlapped) == 0x3E5);
    CHECK(!fs::exists(f.package("LATER")));
    f.text8(kRootName, "LATEX and more");  // the name is the one of the call
    c = f.rt.dispatch();
    CHECK(c.result == 0 && c.extended_error == 0 && c.length == 1);
    CHECK(f.rt.events.back().rfind("mount later ", 0) == 0);
}

void test_content_other()
{
    Fixture f;
    f.data(1, "SAVE");
    CHECK(f.sys.content_get_creator(f.g, 0, kData, kOut, kOut2, 0) == 3);
    CHECK(f.sys.content_get_creator(f.g, 0, kData, kOut, kOut2, kOverlapped) == 0x3E5);
    CHECK(f.rt.completions.back().length == 0xFFFFFFFF && f.rt.completions.back().extended_error == 3);
    CHECK(f.create("sv", 1) == 0);
    CHECK(f.sys.content_get_creator(f.g, 0, kData, kOut, kOut2, 0) == 0);
    CHECK(f.g.load32(kOut) == 1);
    CHECK(f.g.load32(kOut2) == uint32_t(kXuid >> 32) && f.g.load32(kOut2 + 4) == uint32_t(kXuid));

    f.text8(kBuffer, "PNG");
    CHECK(f.sys.content_set_thumbnail(f.g, 0, kData, kBuffer, 3, 0) == 0);
    CHECK(fs::file_size(f.package("SAVE") / "__thumbnail.png") == 3);

    CHECK(f.close("sv") == 0);
    CHECK(f.sys.content_delete(f.g, 0, kData, 0) == 0);
    CHECK(!fs::exists(f.package("SAVE")) && !fs::exists(f.header("SAVE")));
    CHECK(f.sys.content_delete(f.g, 0, kData, 0) == 2);
    CHECK(f.sys.content_delete(f.g, 0, kData, kOverlapped) == 0x3E5);
    CHECK(f.rt.completions.back().result == 2 && f.rt.completions.back().length == 0xFFFFFFFF);

    f.data(0x10000, "INFO");
    CHECK(f.create("info", 1) == 0);
    CHECK(f.sys.content_get_creator(f.g, 0, kData, kOut, kOut2, 0) == 0);
    CHECK(f.g.load32(kOut) == 0 && f.g.load32(kOut2) == 0 && f.g.load32(kOut2 + 4) == 0);

    // The names are cut at their first zero: 127 units, 42 bytes.
    f.data(1, "0123456789012345678901234567890123456789012", std::u16string(200, u'A'));
    for (uint32_t i = 0; i < cl::display_units; ++i)
        bf::net::store_be16(f.g.ptr(kData), cl::display_name + 2 * i, 'A');
    const xs::Record r = xs::Record::from_guest(f.g.ptr(kData));
    CHECK(r.file_name().size() == 42);
    CHECK(bf::net::load_be16(r.bytes.data(), cl::display_name + 2 * 126) == 'A');
    CHECK(bf::net::load_be16(r.bytes.data(), cl::display_name + 2 * 127) == 0);
    CHECK(r.title_id() == cl::running_title && r.xuid() == 0);
}

void test_enumerators()
{
    Fixture f;
    const auto create_enumerator = [&f](uint32_t device, uint32_t type, uint32_t per, uint32_t *handle) {
        f.g.store32(kOut, 0xAAAAAAAA);
        f.g.store32(kOut2, 0xAAAAAAAA);
        const uint32_t r = f.sys.content_create_enumerator(f.g, 0, device, type, 0, per, kOut2, kOut);
        *handle = f.g.load32(kOut);
        return r;
    };
    uint32_t h = 0;
    CHECK(create_enumerator(3, 1, 2, &h) == 0x80070057);
    CHECK(f.g.load32(kOut2) == 0 && h == 0xAAAAAAAA);
    CHECK(f.sys.content_create_enumerator(f.g, 0, 1, 1, 0, 2, kOut2, 0) == 0x80070057);

    // No content: the game's case.
    CHECK(create_enumerator(1, 1, 4, &h) == 0);
    CHECK(h == 0xF3000000 && f.g.load32(kOut2) == 4 * 0x134);
    const uint32_t object = 0x40000 + xs::object_layout::header_size;
    CHECK(f.g.load32(object) == 0xFE && f.g.load32(object + 4) == 0x20005 && f.g.load32(object + 8) == 0x20007);
    CHECK(f.g.load32(object + 0xC) == 0xFF && f.g.load32(object + 0x10) == 4 && f.g.load32(object + 0x14) == 0);
    CHECK(f.g.load32(0x40000 + 0x10) == 0x40040);  // the type object
    f.g.store32(kOut, 9);
    CHECK(f.sys.enumerate(f.g, h, 0, kBuffer, kOut, 0) == 0x12 && f.g.load32(kOut) == 0);
    CHECK(f.sys.enumerate(f.g, h, 0, 0, kOut, 0) == 0x57);
    CHECK(f.sys.enumerate(f.g, h, 0, kBuffer, 0, kOverlapped) == 0x3E5);
    Completion c = f.rt.dispatch();
    CHECK(c.result == 0x65B && c.extended_error == 0x80070012 && c.length == 0);

    uint32_t status = 1;
    CHECK(f.sys.close_handle(h, &status) && status == 0);
    CHECK(f.rt.freed.size() == 2 && f.sys.open_enumerators() == 0);
    CHECK(f.sys.close_handle(h, &status) && status == 0xC0000008);
    CHECK(!f.sys.close_handle(0xF8000004, &status));
    CHECK(!f.sys.close_handle(0xF6000000, &status));
    CHECK(!f.sys.close_handle(0xF3000002, &status));
    CHECK(f.sys.enumerate(f.g, h, 0, kBuffer, kOut, 0) == 6 && f.g.load32(kOut) == 0);
    CHECK(f.sys.enumerate(f.g, h, 0, kBuffer, 0, kOverlapped) == 6 && f.rt.later.empty());

    // Three saves, one common save and a folder without a header, two at a time.
    const char *const names[] = {"A", "B", "C"};
    for (const char *name : names) {
        f.data(1, name);
        CHECK(f.create(name, 1) == 0);
    }
    fs::create_directories(f.package("COMMON", "00000001", "0000000000000000"));
    fs::create_directories(f.header("COMMON", "00000001", "0000000000000000").parent_path());
    {
        std::vector<uint8_t> record(0x148, 0);
        record[cl::file_name] = 'Z';
        std::ofstream(f.header("COMMON", "00000001", "0000000000000000"), std::ios::binary)
            .write(reinterpret_cast<const char *>(record.data()), 0x148);
    }
    fs::create_directories(f.package("NOHEADER"));
    std::ofstream(f.rt.root / "B13EBABEBABEBABE" / "454108B4" / "00000001" / "afile") << "not content";

    CHECK(create_enumerator(0, 1, 2, &h) == 0);
    CHECK(h == 0xF3000004);  // a closed handle is not given again at once
    std::vector<uint8_t> seen;
    uint32_t total = 0;
    for (;;) {
        f.g.fill(kBuffer, 0xEE, 2 * cl::data_size);
        const uint32_t r = f.sys.enumerate(f.g, h, 0, kBuffer, kOut, 0);
        if (r) {
            CHECK(r == 0x12 && f.g.load32(kOut) == 0);
            break;
        }
        for (uint32_t i = 0; i < f.g.load32(kOut); ++i, ++total)
            seen.push_back(f.g.ptr(kBuffer + i * cl::data_size)[cl::file_name]);
        if (total > 10)
            break;
    }
    CHECK(total == 5);
    CHECK(!seen.empty() && seen.back() == 'Z');  // the common content comes last
    if (!seen.empty())
        seen.pop_back();
    std::sort(seen.begin(), seen.end());
    CHECK(seen == std::vector<uint8_t>{'A', 'B', 'C', 'N'});  // the folder without a header goes by its name

    uint32_t h2 = 0;
    CHECK(create_enumerator(2, 1, 2, &h2) == 0);  // the disc has none
    CHECK(f.sys.enumerate(f.g, h2, 0, kBuffer, kOut, 0) == 0x12);

    // The record of that folder, whole.
    uint32_t h3 = 0;
    CHECK(create_enumerator(1, 1, 8, &h3) == 0);
    CHECK(f.sys.enumerate(f.g, h3, 0, kBuffer, 0, kOverlapped) == 0x3E5);
    c = f.rt.dispatch();
    CHECK(c.result == 0 && c.length == 5 && c.extended_error == 0);
    int by_name = 0;
    for (uint32_t i = 0; i < 5; ++i) {
        const uint32_t record = kBuffer + i * cl::data_size;
        if (std::memcmp(f.g.ptr(record + cl::file_name), "NOHEADER", 9) != 0)
            continue;
        ++by_name;
        CHECK(f.g.load32(record + cl::device_id) == 1 && f.g.load32(record + cl::content_type) == 1);
        CHECK(f.g.load16(record + cl::display_name) == 'N' && f.g.load16(record + cl::display_name + 14) == 'R' &&
              f.g.load16(record + cl::display_name + 16) == 0);
    }
    CHECK(by_name == 1);
    // At the end, and with a list that is closed before the work runs: the result says that it failed, the extended
    // error why.
    CHECK(f.sys.enumerate(f.g, h3, 0, kBuffer, 0, kOverlapped) == 0x3E5);
    c = f.rt.dispatch();
    CHECK(c.result == 0x65B && c.length == 0 && c.extended_error == 0x80070012);
    CHECK(f.sys.enumerate(f.g, h3, 0, kBuffer, 0, kOverlapped) == 0x3E5);
    CHECK(f.sys.close_handle(h3, &status) && status == 0);
    c = f.rt.dispatch();
    CHECK(c.result == 0x65B && c.length == 0 && c.extended_error == 0x80070006);

    // The private structure takes a reference, so one close is not the last.
    CHECK(f.sys.get_private_enum_structure(f.g, h, kOut) == 0);
    CHECK(f.g.load32(f.g.load32(kOut)) == 0xFE);
    CHECK(f.sys.close_handle(h, &status) && status == 0);
    CHECK(f.sys.enumerate(f.g, h, 0, kBuffer, kOut, 0) == 0x12);
    CHECK(f.sys.close_handle(h, &status) && status == 0);
    CHECK(f.sys.close_handle(h, &status) && status == 0xC0000008);
    CHECK(f.sys.get_private_enum_structure(f.g, h, kOut) == 0xC0000008);

    // Another group's enumerator goes through the runtime.
    CHECK(f.sys.enumerate(f.g, kOtherHandle, 0, kBuffer, kOut, 0) == 0 && f.g.load32(kOut) == 1);
    CHECK(f.rt.other->seen_address == kBuffer);
    CHECK(f.sys.get_private_enum_structure(f.g, kOtherHandle, kOut) == 0 && f.rt.other_retained == 1);
    CHECK(f.g.load32(kOut) == 0x30002000);

    CHECK(xs::System::create_enumerator_handle() == 0x57);
    f.rt.heap_full = true;
    CHECK(create_enumerator(1, 1, 1, &h) == 8);
    CHECK(f.g.load32(kOut2) == 0x134 && h == 0xAAAAAAAA);
}

// An enumerator of another group (task T-0170): the achievement enumerator of the XAM users group is made through
// create_other_enumerator. It is then one of ours for XamEnumerate, the private structure and NtClose.
struct Counted final : xs::Enumerator {
    uint32_t left;
    uint32_t per;
    uint32_t next_value = 0;
    std::vector<uint32_t> addresses;
    Counted(uint32_t items, uint32_t per_call) : left(items), per(per_call) {}
    uint32_t write_items(uint32_t address, uint8_t *buffer, uint32_t *written) override
    {
        addresses.push_back(address);
        if (!left)
            return 0x12;
        const uint32_t n = std::min(left, per);
        for (uint32_t i = 0; i < n; ++i) {
            buffer[i * 4] = uint8_t(next_value);  // one byte of each four byte item
            ++next_value;
        }
        left -= n;
        *written = n;
        return 0;
    }
};

void test_other_group_enumerators()
{
    Fixture f;
    const xs::EnumeratorInfo info{2, 0xFB, 0xB000A, 0xB000B, 0, 6};
    auto list = std::make_shared<Counted>(20, 6);
    uint32_t h = 0xAAAAAAAA;
    CHECK(f.sys.create_other_enumerator(f.g, info, list, &h) == 0);
    CHECK(h == 0xF3000000 && xs::is_our_handle(h) && f.sys.open_enumerators() == 1);
    const uint32_t object = 0x40000 + xs::object_layout::header_size;
    CHECK(f.g.load32(object) == 0xFB && f.g.load32(object + 4) == 0xB000A && f.g.load32(object + 8) == 0xB000B);
    CHECK(f.g.load32(object + 0xC) == 2 && f.g.load32(object + 0x10) == 6 && f.g.load32(object + 0x14) == 0);
    CHECK(f.g.load32(0x40000 + 0x10) == 0x40040);  // the type object

    // XamEnumerate: 6, 6, 6, 2, then no more; the items land in the guest buffer.
    uint32_t got = 0;
    std::vector<uint32_t> counts;
    for (int i = 0; i < 8; ++i) {
        f.g.store32(kOut, 0xAAAAAAAA);
        const uint32_t r = f.sys.enumerate(f.g, h, 0, kBuffer, kOut, 0);
        if (r) {
            CHECK(r == 0x12 && f.g.load32(kOut) == 0);
            break;
        }
        const uint32_t n = f.g.load32(kOut);
        counts.push_back(n);
        for (uint32_t k = 0; k < n; ++k, ++got)
            CHECK(f.g.ptr(kBuffer)[k * 4] == uint8_t(got));
    }
    CHECK(counts == std::vector<uint32_t>{6, 6, 6, 2} && got == 20);
    CHECK(!list->addresses.empty() && list->addresses.front() == kBuffer);

    // Overlapped: pending, then the completion of the dispatch thread.
    auto list2 = std::make_shared<Counted>(3, 6);
    uint32_t h2 = 0;
    CHECK(f.sys.create_other_enumerator(f.g, info, list2, &h2) == 0 && h2 == 0xF3000004);
    CHECK(f.sys.enumerate(f.g, h2, 0, kBuffer, 0, kOverlapped) == 0x3E5);
    Completion c = f.rt.dispatch();
    CHECK(c.overlapped == kOverlapped && c.result == 0 && c.length == 3 && c.extended_error == 0);
    CHECK(f.sys.enumerate(f.g, h2, 0, kBuffer, 0, kOverlapped) == 0x3E5);
    c = f.rt.dispatch();
    CHECK(c.result == 0x65B && c.extended_error == 0x80070012 && c.length == 0);

    // The private structure: our guest object, and one more reference.
    f.g.store32(kOut, 0);
    CHECK(f.sys.get_private_enum_structure(f.g, h, kOut) == 0 && f.g.load32(kOut) == object);
    CHECK(f.rt.other_retained == 0);  // not the runtime's
    uint32_t status = 1;
    CHECK(f.sys.close_handle(h, &status) && status == 0 && f.sys.open_enumerators() == 2);
    CHECK(f.rt.freed.empty());
    CHECK(f.sys.close_handle(h, &status) && status == 0 && f.sys.open_enumerators() == 1);
    CHECK(f.rt.freed == std::vector<uint32_t>{0x40040, 0x40000});  // the type, then the object
    CHECK(f.sys.close_handle(h, &status) && status == 0xC0000008);
    CHECK(f.sys.enumerate(f.g, h, 0, kBuffer, kOut, 0) == 6 && f.g.load32(kOut) == 0);
    CHECK(f.sys.get_private_enum_structure(f.g, h, kOut) == 0xC0000008);
    CHECK(f.sys.close_handle(h2, &status) && status == 0 && f.sys.open_enumerators() == 0);

    // A full system heap: no memory, the handle unchanged, nothing listed.
    f.rt.heap_full = true;
    uint32_t h3 = 0xAAAAAAAA;
    CHECK(f.sys.create_other_enumerator(f.g, info, std::make_shared<Counted>(1, 1), &h3) == 0xC0000017);
    CHECK(h3 == 0xAAAAAAAA && f.sys.open_enumerators() == 0);
    f.rt.heap_full = false;

    // Ours and the content enumerators share one block: the next handle follows.
    uint32_t h4 = 0;
    f.g.store32(kOut, 0xAAAAAAAA);
    CHECK(f.sys.content_create_enumerator(f.g, 0, 1, 1, 0, 2, kOut2, kOut) == 0);
    CHECK(f.sys.create_other_enumerator(f.g, info, std::make_shared<Counted>(1, 1), &h4) == 0);
    CHECK(f.g.load32(kOut) == 0xF3000008 && h4 == 0xF300000C);
}

void test_ui()
{
    Fixture f;
    using Notes = std::vector<std::pair<uint32_t, uint32_t>>;
    CHECK(f.sys.show_signin_ui() == 0);
    CHECK(f.rt.broadcasts == Notes{{0xA, 1}, {9, 0}});

    f.rt.broadcasts.clear();
    CHECK(f.sys.show_device_selector_ui(f.g, kOut, 0) == 0);
    CHECK(f.g.load32(kOut) == 1 && f.rt.slept == 100);
    CHECK(f.rt.broadcasts == Notes{{9, 1}, {9, 0}});
    f.rt.broadcasts.clear();
    f.g.store32(kOut, 0);
    CHECK(f.sys.show_device_selector_ui(f.g, kOut, kOverlapped) == 0x3E5);
    CHECK(f.g.load32(kOut) == 0 && f.rt.broadcasts.empty());
    const Completion c = f.rt.dispatch();
    CHECK(c.result == 0 && c.extended_error == 0 && c.length == 0 && f.g.load32(kOut) == 1);
    CHECK(f.rt.broadcasts == Notes{{9, 1}, {9, 0}});

    bool forward = true;
    CHECK(f.sys.show_keyboard_ui(f.g, 0, 0, 8, 0, &forward) == 0x57 && !forward);
    f.g.fill(kBuffer, 0xEE, 32);
    CHECK(f.sys.show_keyboard_ui(f.g, 0, kBuffer, 8, 0, &forward) == 0 && !forward);
    CHECK(f.g.load32(kBuffer + 12) == 0 && f.g.load16(kBuffer + 16) == 0xEEEE);
    // ReXGlue's oddity: the default text comes out with each unit's bytes reversed.
    f.g.store_string16(kText, u"abcdef", 16);
    f.g.fill(kBuffer, 0xEE, 32);
    CHECK(f.sys.show_keyboard_ui(f.g, kText, kBuffer, 4, 0, &forward) == 0);
    CHECK(f.g.load16(kBuffer) == 0x6100 && f.g.load16(kBuffer + 4) == 0x6300);
    CHECK(f.g.load16(kBuffer + 6) == 0 && f.g.load16(kBuffer + 8) == 0xEEEE);
    f.rt.dialogs = true;
    f.sys.show_keyboard_ui(f.g, 0, kBuffer, 8, 0, &forward);
    CHECK(forward);
    f.rt.is_headless = true;
    f.sys.show_keyboard_ui(f.g, 0, kBuffer, 8, 0, &forward);
    CHECK(!forward);

    f.sys.show_dirty_disc_error_ui(0, &forward);
    CHECK(forward && f.rt.exit_code == -1);  // the dialog shows whatever headless says
    f.rt.dialogs = false;
    f.sys.show_dirty_disc_error_ui(0, &forward);
    CHECK(!forward && f.rt.exit_code == 1 && f.rt.errors == 3);

    CHECK(f.sys.show_message_box_ui_ex() == 0);
    CHECK(f.sys.show_message_box_ui_ex() == 0 && f.rt.warns == 1);
    f.sys.ui_stub("__imp__XamShowFriendsUI");
    f.sys.ui_stub("__imp__XamShowFriendsUI");
    CHECK(f.rt.warns == 3);
}

void test_tasks()
{
    Fixture f;
    CHECK(f.sys.task_schedule(f.g, 0x827D6870, 0x5000, kOut) == 0);
    CHECK(f.g.load32(kOut) == 12345);
    CHECK(f.rt.task == std::vector<uint32_t>{0x40000, 0x827D6870, 0x5000});
    f.rt.stack = 0x1001;
    f.sys.task_schedule(f.g, 1, 2, kOut);
    CHECK(f.rt.task[0] == 0x4000);
    f.rt.stack = 0x4001;
    f.sys.task_schedule(f.g, 1, 2, kOut);
    CHECK(f.rt.task[0] == 0x5000);
    f.rt.create_status = 0xC0000017;
    f.g.store32(kOut, 0);
    CHECK(f.sys.task_schedule(f.g, 1, 2, kOut) == 0xC0000017);
    CHECK(f.g.load32(kOut) == 12345);  // written before the thread is made
    CHECK(xs::System::task_should_exit() == 0);
    CHECK(xs::System::task_close_handle() == 0);
}

}  // namespace

int main()
{
    test_information();
    test_allocation();
    test_loader();
    test_devices();
    test_content_create();
    test_content_other();
    test_content_files();
    test_enumerators();
    test_other_group_enumerators();
    test_ui();
    test_tasks();
    std::printf("xam_system_tests: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

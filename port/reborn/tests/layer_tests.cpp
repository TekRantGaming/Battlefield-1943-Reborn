// The parts of the layer that stand on a host: the kernel view, guest memory, the exports, the window's events
// and the overlay. The host here is a fake one on the platform groups' interfaces. SDL runs on its offscreen driver,
// so no window is ever shown.
#if defined(BF_REBORN_LAYER)

#include <bf/reborn/achievements.h>
#include <bf/reborn/app.h>
#include <bf/reborn/crash.h>
#include <bf/reborn/christmas_host.h>
#include <bf/reborn/crash_memory.h>
#include <bf/reborn/display_mode.h>
#include <bf/reborn/disk_turn.h>
#include <bf/reborn/start_parts.h>
#include <bf/reborn/event_countdown.h>
#include <bf/reborn/exports.h>
#include <bf/reborn/file_system.h>
#include <bf/reborn/frame_beat.h>
#include <bf/reborn/pointer.h>
#include <bf/reborn/resting_menu.h>
#include <bf/reborn/game_files.h>
#include <bf/reborn/keybinds.h>
#include <bf/reborn/keyboard_mouse.h>
#include <bf/reborn/linux_window.h>
#include <bf/reborn/match_address.h>
#include <bf/reborn/media/decoders.h>
#include <bf/reborn/media/mp4.h>
#include <bf/reborn/media/web_file.h>
#include <bf/reborn/message_box.h>
#include <bf/reborn/log.h>
#include <bf/reborn/pad_in_hand.h>
#include <bf/reborn/pad_motion.h>
#include <bf/reborn/pads_now.h>
#include <bf/reborn/seat_look.h>
#include <bf/reborn/stick_look.h>
#include <bf/reborn/trigger_rumble.h>
#include <bf/reborn/cache_keeper.h>
#include <bf/reborn/cache_list.h>
#include <bf/reborn/level_making.h>
#include <bf/reborn/whole_files.h>
#include <bf/reborn/player_file.h>
#include <bf/reborn/player_folder.h>
#include <bf/reborn/read_ahead.h>
#include <bf/reborn/second_start.h>
#include <bf/reborn/settings_registry.h>
#include <bf/reborn/shortcut_keys.h>
#include <bf/reborn/start_guard.h>
#include <bf/reborn/stop_signals.h>
#include <bf/reborn/tick_files.h>
#include <bf/reborn/title_app.h>
#include <bf/reborn/unpack.h>
#include <bf/reborn/virtual_memory.h>
#include <bf/reborn/window_sdl.h>
#include <bf/runtime/crash_room.h>
#include <bf/runtime/dispatch.h>
#include <bf/runtime/hook.h>

#include <platform/core/memory/guest_space.h>
#include <platform/core/memory/native_heap.h>
#include <platform/core/memory/native/mapped_space.h>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>

#include <src/update_files.h>            // the updater's work on the disk, Reborn's own with our patches
#include <third_party/miniz/miniz.h> // Reborn's own, in the stage

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <semaphore>
#include <stdexcept>
#include <span>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>

#include <windows.h>

#include <dbghelp.h>
#include <tlhelp32.h>
#include <process.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

// Reborn's two settings that our program starts with other defaults, as its update.cpp and pipeline_upload.cpp have them.
REXCVAR_DEFINE_STRING(bf_update_feed, "https://example.invalid/feed", "BF1943", "Where updates come from");
REXCVAR_DEFINE_BOOL(bf_share_pipelines, true, "BF1943", "Send the list of pipelines");

// The host of the next app that starts: null for the apps that never get as far.
std::function<std::unique_ptr<bf::reborn::Host>()> g_make_host;
std::unique_ptr<bf::reborn::Host> bf::reborn::create_host()
{
    return g_make_host ? g_make_host() : nullptr;
}
std::vector<std::filesystem::path> g_before_graphics;
void bf::reborn::before_graphics(const std::filesystem::path &cache_root, const std::filesystem::path &)
{
    g_before_graphics.push_back(cache_root);
}
void bf::reborn::after_graphics() {}
void bf::reborn::leave(int) {}
void bf::reborn::after_level_change() {}
bool bf::reborn::level_loads() { return false; }

// What the countdown (event_countdown.cpp) takes from Reborn's languages and from the renderer.
namespace bf1943::lang
{
enum class Lang : int;
Lang g_language{};
Lang Current() { return g_language; }
const char *T(const char *english) { return english; }
std::string Upper(std::string_view utf8) { return std::string(utf8); }
} // namespace bf1943::lang
namespace bf::render::api
{
struct Sign;
void set_sign(std::shared_ptr<const Sign>) {}
} // namespace bf::render::api

namespace
{

int g_checks = 0;
int g_failed = 0;

void check(bool ok, const char *what, int line)
{
    ++g_checks;
    if (!ok)
    {
        ++g_failed;
        std::printf("FAILED line %d: %s\n", line, what);
    }
}

#define CHECK(condition) check((condition), #condition, __LINE__)

namespace memory = bf::platform::memory;

constexpr u32 kArenaSize = 1u << 20;

class FakeHeap final : public memory::Heap
{
public:
    memory::HeapKind kind() const override { return memory::HeapKind::Virtual; }
    u32 heap_base() const override { return 0; }
    u32 heap_size() const override { return kArenaSize; }
    u32 page_size() const override { return 4096; }
    bool alloc(u32 size, u32, u32 type, u32 protect, bool, u32 *out) override
    {
        last_size = size;
        state = type;
        protection = protect;
        *out = 0x3000;
        return true;
    }
    bool alloc_fixed(u32, u32, u32, u32 type, u32 protect) override
    {
        state = type;
        protection = protect;
        return true;
    }
    bool alloc_range(u32, u32, u32, u32, u32, u32, bool, u32 *) override { return false; }
    bool decommit(u32, u32) override { return false; }
    bool release(u32 address, u32 *out) override
    {
        released = address;
        if (out)
            *out = last_size;
        return true;
    }
    bool release_range(u32, u32, u32 *, u32 *) override { return false; }
    bool protect(u32, u32, u32) override { return false; }
    bool query_region_info(u32 address, memory::RegionInfo *out) override
    {
        out->base_address = address;
        out->region_size = 4096;
        out->state = state;
        out->protect = protection;
        return true;
    }
    bool query_protect(u32, u32 *out) override
    {
        *out = protection;
        return true;
    }
    u32 physical_address_of(u32) const override { return 0xFFFFFFFF; }

    u32 last_size = 0;
    u32 state = 0;
    u32 protection = 0;
    u32 released = 0;
};

class FakeSpace final : public memory::GuestSpace
{
public:
    memory::Heap *lookup_heap(u32 address) override { return address < kArenaSize ? &heap : nullptr; }
    memory::Heap *lookup_heap_by_type(bool, u32) override { return &heap; }
    u32 physical_address(u32) override { return 0xFFFFFFFF; }
    u32 system_heap_alloc(u32 size, u32 alignment) override
    {
        allocated = size;
        aligned = alignment;
        return 0x5000;
    }
    void system_heap_free(u32 address) override { freed = address; }
    u8 read_u8(u32) override { return 0; }
    u32 read_u32(u32) override { return 0; }
    void write_u32(u32, u32) override {}
    void write_u8(u32, u8) override {}
    void zero(u32, u32) override {}

    FakeHeap heap;
    u32 allocated = 0;
    u32 aligned = 0;
    u32 freed = 0;
};

class FakeHost : public bf::reborn::Host
{
public:
    explicit FakeHost(u8 *arena) : base(arena) {}

    memory::GuestSpace &guest_space() override { return space; }
    u8 *virtual_base() override { return base; }
    u8 *physical_base() override { return base + 0x40000; }
    u32 current_thread_id() override { return 6; }
    std::vector<bf::reborn::GuestThreadInfo> guest_threads() override
    {
        bf::reborn::GuestThreadInfo info;
        info.context = &context;
        info.id = 6;
        info.handle = 0xF5000004;
        info.start_address = 0x82010000;
        info.start_context = 0x1234;
        info.main = true;
        info.name = "main";
        return {info};
    }
    bool mount_folder(const std::string &device, const std::filesystem::path &folder, bool writable) override
    {
        mounted.push_back(device + (writable ? "=rw " : "=ro ") + folder.filename().string());
        return device != "\\Device\\Taken";
    }
    bool mount_memory(const std::string &device, const std::vector<MemoryFile> &files) override
    {
        mounted.push_back(device + "=memory " + std::to_string(files.size()));
        return true;
    }
    bool link_device(const std::string &link, const std::string &device) override
    {
        mounted.push_back(link + "->" + device);
        return true;
    }
    u32 setup(const bf::reborn::StartConfig &) override { return 0; }
    u32 load_image(std::string_view) override { return 0; }
    u32 title_id() override { return 0x5841097E; }
    bf::reborn::TitleData title_data() override { return {}; }
    bool prepare_main_thread(bf::reborn::GuestThreadInfo *) override { return true; }
    void resume_main_thread() override {}
    void wait_main_thread() override {}
    void terminate_title() override { terminated = true; }
    void broadcast_notice(u32, u32) override {}
    std::unique_ptr<bf::reborn::OverlayRenderer> create_overlay(rex::ui::Window &,
                                                                rex::system::IGraphicsSystem *) override
    {
        return nullptr;
    }

    u8 *base;
    FakeSpace space;
    PPCContext context{};
    bool terminated = false;
    std::vector<std::string> mounted;
};

u32 load32(const u8 *at)
{
    u32 value;
    std::memcpy(&value, at, 4);
    return __builtin_bswap32(value);
}

void test_kernel()
{
    using namespace rex::system;
    std::vector<u8> arena(kArenaSize);
    FakeHost host(arena.data());

    CHECK(kernel_state() == nullptr);
    CHECK(rex::runtime::ThreadState::Get() == nullptr);
    bf::reborn::set_host(&host);
    {
        KernelState kernel(host);
        CHECK(kernel_state() == &kernel && REX_KERNEL_STATE() == &kernel);
        CHECK(kernel.title_id() == 0x5841097E);

        rex::memory::Memory *memory = REX_KERNEL_MEMORY();
        CHECK(memory->virtual_membase() == arena.data());
        CHECK(memory->TranslateVirtual<u8 *>(0x1234) == arena.data() + 0x1234);
        CHECK(memory->TranslatePhysical<u8 *>(0xA0001000u) == arena.data() + 0x41000);
        CHECK(memory->TranslatePhysical<u8 *>(0xC0001000u) == arena.data() + 0x41000);
        CHECK(memory->TranslateVirtual<u8 *>(0xE0000000u) ==
              arena.data() + 0xE0000000ull + bf::runtime::physical_host_offset(0xE0000000u));
        CHECK(memory->SystemHeapAlloc(64) == 0x5000 && host.space.allocated == 64 && host.space.aligned == 0x20);
        CHECK(memory->SystemHeapAlloc(64, 16) == 0x5000 && host.space.aligned == 16);
        memory->SystemHeapFree(0x5000);
        CHECK(host.space.freed == 0x5000);
        rex::memory::BaseHeap *heap = memory->LookupHeap(0x3000);
        CHECK(heap && heap == memory->LookupHeap(0x4000) && heap->page_size() == 4096);
        CHECK(memory->LookupHeap(0x20000000) == nullptr);
        u32 page = 0;
        const u32 type = rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit;
        const u32 access = rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite;
        CHECK(heap->Alloc(0x1000, 0x1000, type, access, false, &page) && page == 0x3000);
        rex::memory::HeapAllocationInfo info{};
        info.allocation_size = 77;
        CHECK(heap->QueryRegionInfo(page, &info) && info.state == type && info.protect == access);
        CHECK(info.allocation_size == 77); // a free page's is left alone
        u32 protect = 0;
        CHECK(heap->QueryProtect(page, &protect) && protect == access);
        CHECK(heap->Release(page) && host.space.heap.released == page);

        {
            const auto list = kernel.runtime().GetThreadRegistry().All();
            CHECK(list.size() == 1 && list[0]->IsMainThread() && list[0]->IsGuestThread());
            CHECK(list[0]->GetThreadID() == 6 && list[0]->GetThreadState()->GetContext() == &host.context);
            CHECK(list[0]->GetCreationParams()->start_address == 0x82010000 &&
                  list[0]->GetCreationParams()->start_context == 0x1234);
            CHECK(list[0]->GetName() == "main" && list[0]->GetHandle() == 0xF5000004);
        }

        // The calling thread.
        const bf::runtime::GuestThread before = bf::runtime::bind_thread({&host.context, arena.data()});
        rex::runtime::ThreadState *state = rex::runtime::ThreadState::Get();
        CHECK(state && state->GetContext() == &host.context && state->GetThreadID() == 6 &&
              state->GetAddressSpace() == memory);
        bool none_on_other_thread = false;
        std::thread([&] { none_on_other_thread = rex::runtime::ThreadState::Get() == nullptr; }).join();
        CHECK(none_on_other_thread);
        bf::runtime::bind_thread(before);

        // Reborn's own folders on the title's files, each name once.
        rex::filesystem::IFileSystem files;
        rex::filesystem::MountEntry entry;
        entry.path = "\\Device\\BfTest";
        entry.source = std::filesystem::temp_directory_path();
        CHECK(files.Mount(entry).has_value());
        CHECK(!files.Mount(entry).has_value());
        entry.path = "\\DEVICE\\BFTEST";
        CHECK(!files.Mount(entry).has_value()); // without regard to case
        entry.path = "\\Device\\Taken";
        CHECK(!files.Mount(entry).has_value()); // the host's own
        entry.path = "\\Device\\NoFolder";
        entry.source /= "bf_no_such_folder";
        CHECK(!files.Mount(entry).has_value());
        entry.source = std::filesystem::temp_directory_path();
        entry.type = rex::filesystem::ProviderType::kSTFS;
        CHECK(!files.Mount(entry).has_value());
        CHECK(files.Link("bftest:", "\\Device\\BfTest").has_value() && !files.Link("BFTEST:", "x").has_value());
        CHECK(host.mounted.back() == "bftest:->\\Device\\BfTest");

        const std::uint64_t changes = rex::memory::HostPageChanges();
        rex::memory::NoteHostPageChange();
        CHECK(rex::memory::HostPageChanges() == changes + 1);

        kernel.TerminateTitle();
        CHECK(host.terminated);
    }
    CHECK(kernel_state() == nullptr);
    bf::reborn::set_host(nullptr);
}

// Whether memory can be read, as the bots ask: the answer kept by a thread is the one a look at each page gives, after
// every change and on every thread, and like pages are walked over only once while nothing changes.
void test_readable()
{
    struct Heap final : memory::NativeHeap
    {
        Heap() : NativeHeap(memory::HeapKind::Virtual, 0x40000000, 0x01000000, 0x10000) {}
        bool query_region_info(u32 address, memory::RegionInfo *out) override
        {
            ++walked;
            return NativeHeap::query_region_info(address, out);
        }
        bool range_readable(u32 low, u32 high) override
        {
            ++asked;
            return NativeHeap::range_readable(low, high);
        }
        std::atomic<int> walked{0}, asked{0};
    } pages;
    constexpr u32 kBase = 0x40000000, kPage = 0x10000, kPages = 0x100;
    constexpr u32 kUse = rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit;
    constexpr u32 kAccess = rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite;
    rex::memory::BaseHeap heap;
    heap.heap = &pages;
    const auto each_page = [&](u32 low, u32 high) {
        for (u32 page = low / kPage; page <= high / kPage; ++page)
        {
            memory::RegionInfo info{};
            if (!pages.NativeHeap::query_region_info(page * kPage, &info) || !(info.state & 2) || !(info.protect & 1))
                return false;
        }
        return true;
    };

    CHECK(!heap.QueryRangeCommittedReadable(kBase, kBase + 3));
    CHECK(pages.alloc_fixed(kBase + 4 * kPage, 32 * kPage, kPage, kUse, kAccess));
    pages.asked = 0;
    for (int times = 0; times < 5; ++times)
    {
        // One page, two pages, and 33 bytes over the edge of two.
        CHECK(heap.QueryRangeCommittedReadable(kBase + 20 * kPage + 8, kBase + 20 * kPage + 11));
        CHECK(heap.QueryRangeCommittedReadable(kBase + 21 * kPage + 0x3FFC, kBase + 21 * kPage + 0x401F));
        CHECK(heap.QueryRangeCommittedReadable(kBase + 22 * kPage - 1, kBase + 22 * kPage + 31));
    }
    CHECK(pages.asked == 3); // each question asks the heap once while the memory stays as it is
    CHECK(heap.QueryRangeCommittedReadable(kBase + 4 * kPage, kBase + 36 * kPage - 1));
    CHECK(!heap.QueryRangeCommittedReadable(kBase + 36 * kPage - 4, kBase + 36 * kPage)); // a page too far
    CHECK(!heap.QueryRangeCommittedReadable(kBase + 3 * kPage, kBase + 4 * kPage));
    CHECK(!heap.QueryRangeCommittedReadable(kBase + 8, kBase + 7) && !heap.QueryRangeCommittedReadable(0x3FFFFFFC, 0x3FFFFFFF));
    CHECK(!heap.QueryRangeCommittedReadable(kBase + 0x01000000, kBase + 0x01000003));
    rex::memory::BaseHeap other; // the same addresses of another heap
    Heap empty;
    other.heap = &empty;
    CHECK(!other.QueryRangeCommittedReadable(kBase + 20 * kPage, kBase + 20 * kPage + 3));

    CHECK(pages.decommit(kBase + 20 * kPage, kPage));
    CHECK(!heap.QueryRangeCommittedReadable(kBase + 20 * kPage + 8, kBase + 20 * kPage + 11));
    CHECK(heap.QueryRangeCommittedReadable(kBase + 19 * kPage, kBase + 20 * kPage - 1));
    CHECK(heap.QueryRangeCommittedReadable(kBase + 21 * kPage, kBase + 36 * kPage - 1));
    CHECK(pages.protect(kBase + 30 * kPage, kPage, 0));
    CHECK(!heap.QueryRangeCommittedReadable(kBase + 30 * kPage, kBase + 30 * kPage + 3));
    CHECK(pages.protect(kBase + 30 * kPage, kPage, rex::memory::kMemoryProtectRead));
    CHECK(heap.QueryRangeCommittedReadable(kBase + 29 * kPage, kBase + 31 * kPage + 3)); // three runs of pages

    // Another thread keeps its own answers, and a release ends them too.
    std::binary_semaphore released(0), looked(0);
    bool before = false, after = true;
    std::thread thread([&] {
        before = heap.QueryRangeCommittedReadable(kBase + 10 * kPage, kBase + 10 * kPage + 3);
        looked.release();
        released.acquire();
        after = heap.QueryRangeCommittedReadable(kBase + 10 * kPage, kBase + 10 * kPage + 3);
    });
    looked.acquire();
    CHECK(pages.release(kBase + 4 * kPage, nullptr));
    released.release();
    thread.join();
    CHECK(before && !after && !heap.QueryRangeCommittedReadable(kBase + 10 * kPage, kBase + 10 * kPage + 3));

    // A long row of changes and questions by chance.
    u32 seed = 1943;
    const auto chance = [&](u32 below) { return (seed = seed * 1664525u + 1013904223u) / 65536 % below; };
    int wrong = 0, yes = 0;
    for (int i = 0; i < 40000; ++i)
    {
        const u32 page = chance(kPages), count = 1 + chance(24);
        const u32 address = kBase + page * kPage;
        switch (chance(40))
        {
        case 0: pages.alloc_fixed(address, count * kPage, kPage, kUse, kAccess); break;
        case 1: pages.alloc_fixed(address, count * kPage, kPage, rex::memory::kMemoryAllocationReserve, kAccess); break;
        case 2: pages.release(address, nullptr); break;
        case 3: pages.decommit(address, count * kPage); break;
        case 4: pages.protect(address, count * kPage, chance(4)); break;
        default: break;
        }
        const u32 low = kBase + chance(kPages) * kPage + chance(kPage), high = low + chance(3 * kPage);
        const bool answer = heap.QueryRangeCommittedReadable(low, high);
        wrong += answer != (high < kBase + kPages * kPage && each_page(low, high));
        yes += answer;
    }
    CHECK(wrong == 0);
    CHECK(yes > 4000 && yes < 36000);
    CHECK(pages.walked == 0); // the pages asked about alone, never a walk of a region
}

// A search through all of the game's memory reads what the game holds, every byte once.
void test_held_memory()
{
    std::string error;
    const auto space = memory::MappedGuestSpace::create(&error);
    CHECK(space != nullptr);
    if (!space)
    {
        std::printf("%s\n", error.c_str());
        return;
    }
    u8 *const base = space->virtual_base();
    rex::memory::Memory game(*space, base, space->physical_base());
    const auto bytes = [](const std::vector<bf::reborn::GuestRange> &ranges) {
        std::uint64_t sum = 0;
        for (const auto &range : ranges)
            sum += range.end - range.start;
        return sum;
    };
    const std::uint64_t before = bytes(bf::reborn::held_memory(game));
    CHECK(before < (32u << 20)); // the system's own, where all committed pages are 1.5 GB

    // Memory taken in each heap, with a word at its first and its last byte.
    const u32 reserve = rex::memory::kMemoryAllocationReserve, commit = rex::memory::kMemoryAllocationCommit;
    const u32 read = rex::memory::kMemoryProtectRead, write = rex::memory::kMemoryProtectWrite;
    std::vector<u32> taken;
    std::uint64_t asked = 0;
    constexpr u32 kHeaps[] = {0x00010000, 0x40000000, 0xA0000000, 0xC0000000, 0xE0000000};
    for (int round = 0; round < 3; ++round)
        for (const u32 place : kHeaps)
        {
            rex::memory::BaseHeap *heap = game.LookupHeap(place);
            const u32 size = heap->GetPageSize() * 3;
            u32 address = 0;
            CHECK(heap->Alloc(size, heap->GetPageSize(), reserve | commit, read | write, round == 1, &address));
            const u32 mark = 0x19430000u + u32(taken.size());
            std::memcpy(base + address, &mark, 4);
            std::memcpy(base + address + size - 4, &mark, 4);
            taken.push_back(address);
            asked += size;
        }
    auto held = bf::reborn::held_memory(game);
    CHECK(bytes(held) == before + asked);
    CHECK(std::adjacent_find(held.begin(), held.end(), [](const auto &a, const auto &b) { return a.end >= b.start; }) ==
          held.end()); // in order, none over another, and what touches is one
    std::vector<int> seen(taken.size());
    for (const auto &range : held)
        for (std::uint64_t at = range.start; at < range.end; at += 4)
        {
            u32 word;
            std::memcpy(&word, base + at, 4);
            if (word >= 0x19430000u && word < 0x19430000u + seen.size())
                ++seen[word - 0x19430000u];
        }
    CHECK(std::count(seen.begin(), seen.end(), 2) == std::ptrdiff_t(seen.size()));

    // What is only reserved, closed or given back is not read.
    u32 address = 0;
    CHECK(game.LookupHeap(0x40000000)->Alloc(0x10000, 0x10000, reserve, read | write, false, &address));
    CHECK(game.LookupHeap(0xE0000000)->Alloc(0x1000, 0x1000, reserve | commit, 0, false, &address));
    CHECK(bytes(bf::reborn::held_memory(game)) == before + asked);
    for (const u32 start : taken)
        CHECK(game.LookupHeap(start)->Release(start));
    CHECK(bytes(bf::reborn::held_memory(game)) == before);
}

void answer(PPCContext &ctx, u8 *)
{
    ctx.r3.u64 = 1943;
}

bool ready()
{
    return true;
}

void test_small_parts()
{
    CHECK(bf::reborn::original_export("__imp__NtClose") == nullptr);
    static bf::runtime::NamedFunctionEntry entry("__imp__NtClose", &answer);
    PPCFunc *found = bf::reborn::original_export("__imp__NtClose");
    CHECK(found == &answer);
    if (found)
    {
        PPCContext context{};
        found(context, nullptr);
        CHECK(context.r3.u32 == 1943);
    }
    CHECK(bf::reborn::original_export("__imp__NtCloseX") == nullptr);

    CHECK(bf::reborn::render_ready_check() == nullptr);
    rex::audio::SetRenderReadyCheck(&ready);
    CHECK(bf::reborn::render_ready_check() == &ready);

    const auto null_renderer = rex::system::LoadGpuPlugin("bfnative", "null");
    CHECK(null_renderer && !null_renderer->draws());
    const auto renderer = rex::system::LoadGpuPlugin("bfnative");
    CHECK(renderer && renderer->draws());
    CHECK(rex::system::LoadGpuPlugin("xenos") == nullptr);
}

// The checksum that Reborn's miniz asks for (src/checksum.cpp), against the values of the published definition and
// against a slow one, for every length and start around a step of sixteen bytes.
void test_checksum()
{
    const auto of = [](unsigned long before, const void *data, std::size_t size)
    { return mz_crc32(before, static_cast<const unsigned char *>(data), size); };
    CHECK(of(0, "123456789", 9) == 0xCBF43926ul);
    CHECK(of(0, "The quick brown fox jumps over the lazy dog", 43) == 0x414FA339ul);
    CHECK(of(0, "", 0) == 0);
    CHECK(mz_crc32(123, nullptr, 0) == 0);

    std::vector<unsigned char> bytes(300);
    std::uint32_t dice = 1943;
    for (unsigned char &byte : bytes)
        byte = static_cast<unsigned char>((dice = dice * 1664525u + 1013904223u) >> 24);
    bool same = true, in_parts = true;
    for (std::size_t start = 0; start < 17; ++start)
        for (std::size_t size = 0; size < 100; ++size)
        {
            std::uint32_t slow = 0xFFFFFFFFu;
            for (std::size_t i = 0; i < size; ++i)
            {
                slow ^= bytes[start + i];
                for (int bit = 0; bit < 8; ++bit)
                    slow = (slow & 1) ? 0xEDB88320u ^ (slow >> 1) : slow >> 1;
            }
            const unsigned long whole = of(0, &bytes[start], size);
            same = same && whole == static_cast<unsigned long>(~slow);
            const std::size_t first = size / 3;
            in_parts = in_parts && of(of(0, &bytes[start], first), &bytes[start + first], size - first) == whole;
        }
    CHECK(same);
    CHECK(in_parts);
}

// Gzip data unpacked (src/unpack.cpp), against what miniz packed: whole, as far as it is needed, and broken data, which
// miniz has to read the same way or ours has to refuse.
void test_unpack()
{
    namespace fs = std::filesystem;
    const auto packed = [](const std::vector<u8> &data, int level, int strategy) {
        std::size_t size = 0;
        void *const made = tdefl_compress_mem_to_heap(
            data.data(), data.size(), &size, int(tdefl_create_comp_flags_from_zip_params(level, -15, strategy)));
        std::vector<u8> out(static_cast<u8 *>(made), static_cast<u8 *>(made) + size);
        mz_free(made);
        return out;
    };
    const auto member = [&](const std::vector<u8> &data, u8 flags) {
        std::vector<u8> out{0x1F, 0x8B, 8, flags, 0, 0, 0, 0, 0, 11};
        if (flags & 4)
            out.insert(out.end(), {3, 0, 'a', 'b', 'c'});
        if (flags & 8)
            out.insert(out.end(), {'n', 'a', 'm', 'e', 0});
        const std::vector<u8> body = packed(data, 6, 0);
        out.insert(out.end(), body.begin(), body.end());
        const std::size_t size = data.size();
        out.insert(out.end(), {1, 2, 3, 4, u8(size), u8(size >> 8), u8(size >> 16), u8(size >> 24)});
        return out;
    };
    std::uint32_t dice = 1943;
    const auto roll = [&](std::uint32_t below) {
        dice = dice * 1664525u + 1013904223u;
        return std::uint32_t(std::uint64_t(dice) * below >> 32);
    };
    const auto made_up = [&](std::uint32_t kind, std::size_t size) {
        std::vector<u8> out(size);
        for (std::size_t i = 0; i < size; ++i)
        {
            const std::uint32_t any = roll(65536);
            const int bits = std::popcount(any);
            switch (kind)
            {
            case 0: // nothing to win, so blocks as they are
                out[i] = u8(any);
                break;
            case 1:
                out[i] = u8(any % 4);
                break;
            case 2: // copies from near and far
                out[i] = i > 700 && any % 9 ? out[i - 1 - roll(any & 16 ? 20 : 700)] : u8(any);
                break;
            case 3: // the same byte again and again
                out[i] = u8(i / 5000);
                break;
            default: // some bytes far more seldom than others, so long codes
                out[i] = u8(bits * bits);
                break;
            }
        }
        return out;
    };
    using bf::reborn::unpack_deflate;
    bool whole = true, inside = true, in_part = true, no_more = true, as_miniz = true;
    int refused = 0, taken = 0;
    for (std::uint32_t round = 0; round < 700; ++round)
    {
        const std::vector<u8> data = made_up(round % 5, round < 5 ? 0 : roll(round % 7 ? 3000 : 100000));
        const std::vector<u8> in = packed(data, int(roll(11)), int(roll(5)));
        std::vector<u8> out(data.size() + 64, u8(0xA5));
        const auto guarded = [&](std::size_t room) {
            return std::all_of(out.begin(), out.begin() + 32, [](u8 byte) { return byte == 0xA5; }) &&
                   std::all_of(out.begin() + 32 + std::ptrdiff_t(room), out.end(), [](u8 byte) { return byte == 0xA5; });
        };
        whole = whole && unpack_deflate(in.data(), in.size(), out.data() + 32, data.size()) == std::int64_t(data.size()) &&
                std::equal(data.begin(), data.end(), out.begin() + 32);
        inside = inside && guarded(data.size());
        if (data.empty())
            continue;
        std::fill(out.begin(), out.end(), u8(0xA5));
        const std::size_t needed = roll(std::uint32_t(data.size()) + 1);
        const std::int64_t got = unpack_deflate(in.data(), in.size(), out.data() + 32, data.size(), needed);
        in_part = in_part && got >= std::int64_t(needed) && std::equal(data.begin(), data.begin() + got, out.begin() + 32);
        std::fill(out.begin(), out.end(), u8(0xA5));
        no_more = no_more && unpack_deflate(in.data(), in.size(), out.data() + 32, data.size() - 1) == bf::reborn::kNoRoom;
        inside = inside && guarded(data.size() - 1);

        std::vector<u8> bad = in;
        if (round % 3 == 0)
            bad.resize(roll(std::uint32_t(bad.size())));
        else
            bad[roll(std::uint32_t(bad.size()))] ^= u8(1u << roll(8));
        std::fill(out.begin(), out.end(), u8(0xA5));
        const std::int64_t mine = unpack_deflate(bad.data(), bad.size(), out.data() + 32, data.size());
        inside = inside && guarded(data.size());
        ++(mine < 0 ? refused : taken);
        if (mine < 0)
            continue;
        std::vector<u8> theirs(data.size());
        const std::size_t size = tinfl_decompress_mem_to_mem(theirs.data(), theirs.size(), bad.data(), bad.size(), 0);
        as_miniz = as_miniz && size == std::size_t(mine) && std::equal(theirs.begin(), theirs.begin() + mine, out.begin() + 32);
    }
    CHECK(whole);
    CHECK(in_part);
    CHECK(no_more);
    CHECK(inside);
    CHECK(as_miniz);
    CHECK(refused > 100 && taken > 100);

    // A file with something before and behind the member, read as far as that is needed.
    const std::vector<u8> data = made_up(4, 6'000'000), one = member(data, 4 | 8);
    std::vector<u8> got;
    CHECK(bf::reborn::unpack_gzip(one.data(), one.size(), got) && got == data);
    std::vector<u8> padded = one;
    padded.resize(one.size() + 40); // so its last word says nothing
    CHECK(bf::reborn::unpack_gzip(padded.data(), padded.size(), got) && got == data);
    CHECK(!bf::reborn::unpack_gzip(one.data(), one.size() / 2, got) && got.empty());
    CHECK(!bf::reborn::unpack_gzip(data.data(), data.size(), got));
    // One broken byte. In the middle of a block the codes that follow are read right again soon, and in the tables before
    // it nearly none is any good. Nobody asks for much more room than the last word says to find that out.
    refused = 0;
    bool near_it = true;
    for (int round = 0; round < 60; ++round)
    {
        std::vector<u8> bad = one, room;
        bad[20 + roll(round % 2 ? 60 : std::uint32_t(one.size() - 40))] ^= u8(1u << roll(8));
        const bool good = bf::reborn::unpack_gzip(bad.data(), bad.size(), room);
        refused += !good;
        near_it = near_it && (good || room.empty()) && room.capacity() <= data.size() + data.size() / 2;
    }
    CHECK(near_it);
    CHECK(refused > 0);
    const fs::path file = "unpack-test.bin";
    {
        std::ofstream to(file, std::ios::binary);
        to << "before";
        to.write(reinterpret_cast<const char *>(one.data()), std::streamsize(one.size()));
        to << "behind";
    }
    for (const std::size_t needed : {std::size_t(0), std::size_t(1), data.size() / 10, data.size() / 2, data.size()})
    {
        bf::reborn::FileFront front(file);
        CHECK(front.size() == one.size() + 12 && front.have(6) && !std::memcmp(front.data(), "before", 6));
        CHECK(bf::reborn::unpack_gzip(front, 6, one.size(), got, needed));
        CHECK(got.size() >= needed && got.size() < needed + 1000 && std::equal(got.begin(), got.end(), data.begin()));
        CHECK(needed > data.size() / 10 || front.there() < one.size() / 2);
    }
    bf::reborn::FileFront front(file);
    CHECK(bf::reborn::unpack_gzip(front, 6, one.size(), got, SIZE_MAX / 2) && got == data);
    CHECK(!bf::reborn::unpack_gzip(front, 7, one.size(), got, 1) && got.empty());
    CHECK(!bf::reborn::unpack_gzip(front, 6, one.size() + 7, got, 1)); // more than the file has
    CHECK(front.have(front.size()) && !front.have(front.size() + 1));
    CHECK(bf::reborn::FileFront("there-is-no-such-file.bin").size() == 0);
    std::error_code error;
    fs::remove(file, error);
}

class FakeInput final : public rex::system::IInputSystem
{
public:
    rex::X_STATUS Setup() override { return 0; }
    void Shutdown() override {}
    rex::X_RESULT GetCapabilities(std::uint32_t value, std::uint32_t, rex::input::X_INPUT_CAPABILITIES *) override
    {
        user = value;
        return X_ERROR_SUCCESS;
    }
    rex::X_RESULT GetState(std::uint32_t value, rex::input::X_INPUT_STATE *out) override
    {
        user = value;
        had_pointer = out != nullptr;
        if (out)
            out->packet_number = 77u;
        return X_ERROR_SUCCESS;
    }
    rex::X_RESULT SetState(std::uint32_t value, rex::input::X_INPUT_VIBRATION *) override
    {
        user = value;
        return X_ERROR_SUCCESS;
    }
    rex::X_RESULT GetKeystroke(std::uint32_t, std::uint32_t, rex::input::X_INPUT_KEYSTROKE *) override
    {
        return X_ERROR_EMPTY;
    }
    void AttachWindow(rex::ui::Window *) override {}
    void SetActiveCallback(std::function<bool()>) override {}

    std::uint32_t user = 99;
    bool had_pointer = false;
};

void test_input_imports()
{
    std::vector<u8> arena(0x1000);
    PPCFunc *state = bf::reborn::original_export("__imp__XamInputGetState");
    PPCFunc *caps = bf::reborn::original_export("__imp__XamInputGetCapabilities");
    PPCFunc *rumble = bf::reborn::original_export("__imp__XamInputSetState");
    CHECK(state && caps && rumble);
    if (!state || !caps || !rumble)
        return;
    FakeInput input;
    const auto call = [&](PPCFunc *function, u32 r3, u32 r4, u32 r5) {
        PPCContext ctx{};
        ctx.r3.u64 = r3;
        ctx.r4.u64 = r4;
        ctx.r5.u64 = r5;
        input.user = 99;
        function(ctx, arena.data());
        return ctx.r3.u64;
    };
    CHECK(call(state, 0, 0, 0x100) == 0x48F); // no system yet
    bf::reborn::set_game_input(&input);
    CHECK(call(state, 0, 0, 0x100) == 0 && input.user == 0 && load32(arena.data() + 0x100) == 77);
    CHECK(call(state, 2, 1, 0) == 0 && input.user == 2 && !input.had_pointer);
    CHECK(call(state, 0xFF, 0, 0x100) == 0 && input.user == 0);
    CHECK(call(state, 3, 1u << 30, 0x100) == 0 && input.user == 0);
    CHECK(call(state, 1, 2, 0x100) == 0x48F && input.user == 99); // another kind of device
    CHECK(call(caps, 1, 1, 0) == 0xA0);
    CHECK(call(caps, 1, 2, 0x100) == 0x48F);
    CHECK(call(caps, 0x1FF, 0, 0x100) == 0 && input.user == 0);
    CHECK(call(rumble, 1, 0, 0) == 0xA0);
    CHECK(call(rumble, 2, 1u << 30, 0x100) == 0 && input.user == 2); // SetState has no any user flag
    CHECK(call(rumble, 0xFF, 0, 0x100) == 0 && input.user == 0);
    bf::reborn::set_game_input(nullptr);
}

// A driver whose pads come and go at the test's word.
class FakePads final : public rex::input::InputDriver
{
public:
    explicit FakePads(bool counted) : InputDriver(nullptr, 0), counted_(counted) {}

    rex::X_STATUS Setup() override { return 0; }
    std::uint64_t DeviceRevision() override { return counted_ ? revision : 0; }
    void EnumerateDevices(std::vector<rex::input::DeviceInfo> &out) override
    {
        ++listed;
        out.insert(out.end(), pads.begin(), pads.end());
    }
    rex::X_RESULT GetDeviceState(rex::input::DeviceId id, rex::input::X_INPUT_STATE *out) override
    {
        for (const rex::input::DeviceInfo &pad : pads)
            if (pad.id == id)
            {
                *out = {};
                out->gamepad.buttons = static_cast<std::uint16_t>(id == pressed ? 0x1000 : 0);
                out->gamepad.thumb_lx = static_cast<std::int16_t>(id); // tells whose state it is
                return X_ERROR_SUCCESS;
            }
        return X_ERROR_DEVICE_NOT_CONNECTED;
    }
    rex::X_RESULT GetDeviceCapabilities(rex::input::DeviceId, std::uint32_t,
                                        rex::input::X_INPUT_CAPABILITIES *) override
    {
        return X_ERROR_SUCCESS;
    }
    rex::X_RESULT SetDeviceVibration(rex::input::DeviceId, rex::input::X_INPUT_VIBRATION *) override
    {
        return X_ERROR_SUCCESS;
    }
    rex::X_RESULT GetDeviceKeystroke(rex::input::DeviceId, std::uint32_t, rex::input::X_INPUT_KEYSTROKE *) override
    {
        return X_ERROR_EMPTY;
    }

    void add(int id, int slot = -1)
    {
        rex::input::DeviceInfo pad;
        pad.id = static_cast<rex::input::DeviceId>(id);
        pad.xinput_slot = slot;
        pads.push_back(pad);
        ++revision;
    }
    void take(int id)
    {
        std::erase_if(pads, [&](const auto &pad) { return pad.id == static_cast<rex::input::DeviceId>(id); });
        ++revision;
    }

    std::vector<rex::input::DeviceInfo> pads;
    rex::input::DeviceId pressed = rex::input::DeviceId::kInvalid;
    std::uint64_t revision = 1;
    int listed = 0;

private:
    bool counted_;
};

// The setting user_language as SDK 0.12 resolves it: 0 is the first of the PC's languages that the console has.
void test_title_language()
{
    using bf::reborn::resolve_title_language;
    CHECK(resolve_title_language(1) == 1 && resolve_title_language(6) == 6 && resolve_title_language(17) == 17);
    CHECK(resolve_title_language(18) == 1 && resolve_title_language(0xFFFFFFFFu) == 1);
    const auto pc = [](const char *locales)
    {
        SDL_SetHint(SDL_HINT_PREFERRED_LOCALES, locales);
        return resolve_title_language(0);
    };
    CHECK(pc("de_AT") == 3 && pc("fr") == 4 && pc("ja_JP,en_US") == 2 && pc("nb_NO") == 15);
    CHECK(pc("fi_FI,es_MX") == 5 && pc("fi_FI") == 1);
    CHECK(pc("zh_TW") == 8 && pc("zh_CN") == 17 && pc("zh") == 17);
    SDL_ResetHint(SDL_HINT_PREFERRED_LOCALES);
}

// The mouse in a seat's first person view: within the seat's reach, still while the mouse moves, and back ahead after a rest.
void test_seat_look()
{
    using namespace bf::reborn;
    using std::chrono::milliseconds;
    const auto about = [](double a, double b, double by = 1e-9) { return std::fabs(a - b) <= by; };
    const SeatReach reach{130.0, 90.0, 80.0, 10.0}; // the Willys'
    const SeatLook::Clock::time_point begin{milliseconds(1'000'000)};
    SeatLook look;
    look.turn(45.0, 0.0, reach, begin, 1.0);
    CHECK(about(look.share(reach, begin, 1.0).yaw, 0.5) && look.share(reach, begin, 1.0).pitch == 0.0);
    look.turn(-45.0 - 65.0, 40.0, reach, begin, 1.0); // the same way of the mouse is the same angle on both sides
    CHECK(about(look.share(reach, begin, 1.0).yaw, -0.5) && about(look.share(reach, begin, 1.0).pitch, 0.5));
    look.turn(1000.0, -1000.0, reach, begin, 1.0);
    CHECK(about(look.share(reach, begin, 1.0).yaw, 1.0) && about(look.share(reach, begin, 1.0).pitch, -1.0));
    look.turn(-9.0, 1.0, reach, begin, 1.0); // what went past the end is lost: the way back begins at once
    CHECK(about(look.share(reach, begin, 1.0).yaw, 0.9) && about(look.share(reach, begin, 1.0).pitch, -0.9));
    CHECK(about(look.share(reach, begin + milliseconds(1000), 1.0).yaw, 0.9));
    CHECK(about(look.share(reach, begin + milliseconds(1300), 1.0).yaw, 0.45)); // half of the way back
    look.turn(0.0, 0.0, reach, begin + milliseconds(1300), 1.0);                // caught there
    CHECK(about(look.share(reach, begin + milliseconds(2300), 1.0).yaw, 0.45));
    CHECK(look.share(reach, begin + milliseconds(2900), 1.0).yaw == 0.0);
    CHECK(about(look.share(reach, begin + milliseconds(99000), 0.0).yaw, 0.45)); // 0: it stays
    look.reset();
    CHECK(look.share(reach, begin, 1.0).yaw == 0.0);
    CHECK(look.share({}, begin, 1.0).yaw == 0.0); // a seat that lets nothing turn
}

// The Reborn controller input: dead zones, speeds, and the game's ticks against the pictures.
void test_stick_look()
{
    using namespace bf::reborn;
    using std::chrono::microseconds;
    const auto about = [](double a, double b, double by = 1e-9) { return std::fabs(a - b) <= by; };
    CHECK(shaped({0.05, 0.05}, 0.08, 0.03).length() == 0.0 && about(shaped({0.98, 0.0}, 0.08, 0.03).x, 1.0));
    CHECK(about(shaped({-1.0, 1.0}, 0.08, 0.03).length(), 1.0)); // a corner of a square way
    const Push slant = shaped({0.3, -0.4}, 0.1, 0.1);
    CHECK(about(slant.length(), 0.5) && about(slant.x / slant.y, -0.75)); // the direction stays
    CHECK(about(kCurveStandard.at(1.0), 1.0) && about(kCurvePrecise.at(1.0), 1.0) && about(kCurveLinear.at(0.4), 0.4));
    CHECK(kCurveStandard.at(0.0) == 0.0 && kCurvePrecise.at(0.5) < kCurveStandard.at(0.5) && kCurveStandard.at(0.5) < 0.5);

    constexpr double kDegrees = 180.0 / 3.14159265358979323846;
    StickFeel feel;
    StickLook look;
    CHECK(about(look.speed({1.0, 0.0}, feel, 1.0, false, 0.0).yaw * kDegrees, 240.0));
    for (int i = 0; i < 40; ++i)
        look.speed({1.0, 0.0}, feel, 1.0, false, 0.01);
    CHECK(about(look.speed({1.0, 0.0}, feel, 1.0, false, 0.01).yaw * kDegrees, 336.0)); // held at the edge
    CHECK(about(look.speed({1.0, 0.0}, feel, 0.5, true, 0.01).yaw * kDegrees, 120.0)); // no boost while aiming
    CHECK(about(look.speed({0.0, -1.0}, feel, 1.0, false, 0.01).pitch * kDegrees, -160.0));

    // Any frame rate against any tick: the view turns evenly, each tick gets its even share, and nothing is lost.
    for (const auto &[picture, tick] : {std::pair{16667, 16667}, {6944, 16667}, {33333, 16667}, {3000, 33333}, {19000, 10000}})
    {
        look.reset();
        const StickLook::Clock::time_point begin{microseconds(1'000'000'000)};
        auto next_tick = begin + microseconds(tick);
        double given = 0.0, widest = 0.0, least = 1e9, before = 0.0;
        bool even = true;
        look.frame(begin, {}, {});
        int ticks = 0;
        for (int i = 1; i <= 600; ++i)
        {
            const auto now = begin + microseconds(picture) * i;
            for (; next_tick <= now; next_tick += microseconds(tick))
            {
                const double share = look.take(next_tick).yaw;
                given += share;
                if (++ticks > 6)
                    widest = std::max(widest, share), least = std::min(least, share);
            }
            look.frame(now, {2.0, 0.0}, {});
            const double view = given + look.ahead().yaw;
            even = even && about(view - before, 2.0 * picture * 1e-6, 1e-9);
            before = view;
        }
        CHECK(even && about(widest, 2.0 * tick * 1e-6, 1e-6) && about(least, 2.0 * tick * 1e-6, 1e-6));
        // Let go: it stands with the next picture, and the game gets what is left.
        const auto end = begin + microseconds(picture) * 601;
        look.frame(end, {}, {});
        CHECK(about(given + look.ahead().yaw, before));
        given += look.take(end).yaw;
        CHECK(about(given, before) && look.idle());
    }
    // The end of the way up.
    look.reset();
    look.frame(StickLook::Clock::time_point(microseconds(0)), {}, {});
    look.frame(StickLook::Clock::time_point(microseconds(10000)), {0.0, 1.0}, {0.0, 0.5});
    look.drop_pitch(0.5);
    CHECK(about(look.ahead().pitch, 0.01));

    // The game holds the player still, and lets go again. A push that comes from nowhere of ours.
    look.reset();
    for (int i = 0; i < StickLook::kUnseen - 1; ++i)
        look.tick(false, 1.0);
    CHECK(!look.stopped());
    look.tick(false, 1.0);
    CHECK(look.stopped());
    look.tick(false, 0.0);
    CHECK(look.stopped());
    look.tick(true, 1.0);
    CHECK(!look.stopped() && !look.from_elsewhere());
    for (int i = 0; i < 100; ++i)
        look.tick(false, 0.1); // below the push that counts
    CHECK(!look.stopped());
    for (int i = 0; i < StickLook::kUnseen; ++i)
        look.tick(true, 0.0);
    CHECK(look.from_elsewhere());
    look.tick(false, 0.0);
    CHECK(!look.from_elsewhere());

    Blend blend;
    CHECK(about(blend.step(true, 0.05, 0.1), 0.5) && blend.step(true, 1.0, 0.1) == 1.0 && blend.step(false, 1.0, 0.1) == 0.0);

    // The gyro. Flat before the player a turn to the left is one round y, upright it is one round z.
    const float flat[3] = {0.0f, 9.8f, 0.0f}, upright[3] = {0.0f, 0.0f, 9.8f};
    for (const bool stands : {false, true})
    {
        PadMotion motion;
        for (int i = 0; i < 500; ++i)
            motion.accelerated(stands ? upright : flat);
        const float left[3] = {0.0f, stands ? 0.0f : 1.0f, stands ? 1.0f : 0.0f}, up[3] = {1.0f, 0.0f, 0.0f};
        motion.turned(left, 0.01);
        CHECK(about(motion.take().yaw, -0.01, 1e-4));
        motion.turned(up, 0.01);
        const Turn turned = motion.take();
        CHECK(about(turned.pitch, 0.01, 1e-4) && about(turned.yaw, 0.0, 1e-4) && motion.take().pitch == 0.0);
        // On a table: the sensor's own error is learned, and a slow turn by hand is not.
        const float error[3] = {0.02f, -0.03f, 0.01f};
        for (int i = 0; i < 2000; ++i)
            motion.turned(error, 0.004);
        motion.take();
        for (int i = 0; i < 250; ++i)
            motion.turned(error, 0.004);
        const Turn rests = motion.take();
        CHECK(about(rests.yaw, 0.0, 1e-4) && about(rests.pitch, 0.0, 1e-4));
    }
}

// Which pad feeds which of the game's four users, and what the game hears of it.
void test_pads()
{
    using namespace rex::input;
    struct Set
    {
        explicit Set(bool shared, bool counted = true)
        {
            auto driver = std::make_unique<FakePads>(counted);
            pads = driver.get();
            system.AddDriver(std::move(driver));
            system.AddDriver(bf::reborn::create_idle_pad());
            if (shared)
                system.SetDeviceAssignment(std::make_unique<SharedAssignment>());
            else
                system.SetDeviceAssignment(std::make_unique<SlotAssignment>());
            system.SetConnectionListener([this](std::uint32_t user, bool connected) {
                heard += (connected ? "+" : "-") + std::to_string(user);
            });
        }
        // The pads of each user as their ids: "7,8/-/-/-". 0: only the stand in.
        std::string who()
        {
            std::string out;
            for (std::uint32_t user = 0; user < 4; ++user)
            {
                X_INPUT_STATE state{};
                const bool any = system.GetState(user, &state) == X_ERROR_SUCCESS;
                out += (user ? "/" : "") + (any ? std::to_string(state.gamepad.thumb_lx.get()) : std::string("-"));
            }
            return out;
        }
        InputSystem system{nullptr};
        FakePads *pads;
        std::string heard;
    };

    Set one(false);
    CHECK(one.who() == "0/-/-/-" && one.heard.empty()); // the stand in is a pad for the game, but nobody's controller
    one.pads->add(7);
    CHECK(one.who() == "7/-/-/-" && one.heard == "+0");
    one.pads->add(8);
    CHECK(one.who() == "7/8/-/-" && one.heard == "+0+1");
    const int listed = one.pads->listed;
    CHECK(one.who() == "7/8/-/-" && one.pads->listed == listed); // nothing came or went: not listed again
    // The first pad goes: the player holds the second then, and gets the first back when it returns.
    one.pads->take(7);
    CHECK(one.who() == "8/-/-/-" && one.heard == "+0+1-1");
    one.pads->add(9);
    CHECK(one.who() == "9/8/-/-" && one.heard == "+0+1-1+1");
    one.pads->take(9);
    one.pads->take(8);
    CHECK(one.who() == "0/-/-/-" && one.heard == "+0+1-1+1-0-1");

    // Windows' numbers: the first is the first player's though another kind of pad is listed before it.
    Set two(false);
    two.pads->add(5);
    two.pads->add(6, 0);
    CHECK(two.who() == "6/5/-/-");
    two.pads->add(4, 3);
    CHECK(two.who() == "6/5/-/4");
    Set lone(false);
    lone.pads->add(6, 1); // the only pad, and Windows calls it the second
    CHECK(lone.who() == "6/-/-/-" && lone.heard == "+0");
    lone.pads->add(7, 1); // the number is taken
    CHECK(lone.who() == "7/6/-/-");

    Set shared(true);
    shared.pads->add(3);
    shared.pads->add(2);
    CHECK(shared.who() == "3/-/-/-" && shared.heard == "+0"); // the stick pushed furthest
    shared.pads->pressed = static_cast<DeviceId>(2);
    X_INPUT_STATE state{};
    CHECK(shared.system.GetState(0, &state) == X_ERROR_SUCCESS && state.gamepad.buttons == 0x1000);

    // The packet number: one more when something changed, whichever pad it was.
    const std::uint32_t packet = state.packet_number;
    CHECK(shared.system.GetState(0, &state) == X_ERROR_SUCCESS && state.packet_number == packet);
    shared.pads->pressed = static_cast<DeviceId>(3);
    shared.pads->take(2);
    CHECK(shared.system.GetState(0, &state) == X_ERROR_SUCCESS && state.packet_number == packet + 1);
    shared.pads->pressed = DeviceId::kInvalid;
    CHECK(shared.system.GetState(0, &state) == X_ERROR_SUCCESS && state.packet_number == packet + 2);
    CHECK(shared.system.GetState(4, &state) == X_ERROR_DEVICE_NOT_CONNECTED);

    // A driver that does not say when its pads change is asked each time.
    Set asked(false, false);
    CHECK(asked.who() == "0/-/-/-" && asked.pads->listed == 4);
    asked.pads->pads.push_back({static_cast<DeviceId>(7)});
    CHECK(asked.who() == "7/-/-/-" && asked.heard == "+0");
}

// The keys as Reborn 0.4.8.12 takes them itself: the pad's feed off, and which binds are held.
void test_keys()
{
    using namespace rex::input;
    namespace mnk = rex::input::mnk;
    mnk::MnkInputDriver driver(nullptr, 0);
    driver.set_is_active_callback([] { return true; });
    std::vector<DeviceInfo> devices;
    driver.EnumerateDevices(devices);
    CHECK(devices.size() == 1);
    if (devices.size() != 1)
        return;
    X_INPUT_STATE state{};
    const auto read = [&] {
        state = {};
        return driver.GetDeviceState(devices[0].id, &state) == X_ERROR_SUCCESS;
    };
    constexpr std::uint16_t kSpace = 0x20, kW = 0x57, kF = 0x46, kShift = 0x10;
    CHECK(mnk::PadFeed() && read() && !mnk::KeysHeld("Space"));
    mnk::SetTestKey(kSpace, true);
    mnk::SetTestKey(kW, true);
    CHECK(!mnk::KeysHeld("Space")); // as of the last read
    CHECK(read() && state.gamepad.buttons == X_INPUT_GAMEPAD_A && state.gamepad.thumb_ly == 32767);
    CHECK(mnk::KeysHeld("Space") && mnk::KeysHeld("Q, W") && !mnk::KeysHeld("Q") && !mnk::KeysHeld(""));
    CHECK(mnk::HeldBindButtons() == X_INPUT_GAMEPAD_A && mnk::LastKeyButtons() == X_INPUT_GAMEPAD_A);
    mnk::SetPadFeed(false);
    CHECK(read() && state.gamepad.buttons == 0 && state.gamepad.thumb_ly == 0);
    CHECK(mnk::LastKeyButtons() == 0 && !mnk::LastKeyAxes());
    CHECK(mnk::HeldBindButtons() == X_INPUT_GAMEPAD_A && mnk::KeysHeld("Space"));
    mnk::SetPadFeed(true);
    CHECK(read() && state.gamepad.buttons == X_INPUT_GAMEPAD_A);
    mnk::SetTestKey(kSpace, false);
    mnk::SetTestKey(kW, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(40)); // a press lasts one tick of the game at least
    mnk::SetTestKey(kF, true);
    CHECK(read() && mnk::KeysHeld("F") && !mnk::KeysHeld("Shift+F") && mnk::HeldBindButtons() != X_INPUT_GAMEPAD_A);
    mnk::SetTestKey(kShift, true);
    CHECK(read() && mnk::KeysHeld("Shift+F"));
    mnk::SetTestKey(kF, false);
    mnk::SetTestKey(kShift, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    CHECK(read() && !mnk::KeysHeld("F") && mnk::HeldBindButtons() == 0);
    mnk::SetTestKey(kF, true); // a script's press that is over before the read counts like one of the window's
    mnk::SetTestKey(kF, false);
    CHECK(read() && mnk::KeysHeld("F"));
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    CHECK(read() && !mnk::KeysHeld("F"));
}

// A press that is over before the game looks: the tap of a touch pad, a click over a remote desktop, a slow PC.
void test_taps()
{
    using namespace rex::input;
    using namespace std::chrono_literals;
    namespace mnk = rex::input::mnk;
    using rex::ui::MouseEvent;
    using rex::ui::VirtualKey;
    mnk::MnkInputDriver driver(nullptr, 0);
    driver.set_is_active_callback([] { return true; });
    std::vector<DeviceInfo> devices;
    driver.EnumerateDevices(devices);
    CHECK(devices.size() == 1);
    if (devices.size() != 1)
        return;
    X_INPUT_STATE state{};
    const auto read = [&] {
        state = {};
        return driver.GetDeviceState(devices[0].id, &state) == X_ERROR_SUCCESS;
    };
    const auto press = [&](VirtualKey which, bool down) {
        if (which == VirtualKey::kLButton)
        {
            MouseEvent event(nullptr, MouseEvent::Button::kLeft, 0, 0);
            down ? driver.OnMouseDown(event) : driver.OnMouseUp(event);
            return;
        }
        rex::ui::KeyEvent event(nullptr, which, 1, false, false, false, false, false);
        down ? driver.OnKeyDown(event) : driver.OnKeyUp(event);
    };
    // A tap, and what the game sees of it so many ms later. A busy PC can take longer than a tap lasts: then once more.
    std::chrono::steady_clock::time_point tapped;
    const auto tap = [&](VirtualKey which, std::chrono::milliseconds later, auto &&looks) {
        for (int tries = 0; tries < 20; ++tries)
        {
            CHECK(read()); // the one before is over
            tapped = std::chrono::steady_clock::now();
            press(which, true);
            press(which, false);
            if (later > 0ms)
                std::this_thread::sleep_for(later);
            const bool good = looks();
            if (std::chrono::steady_clock::now() - tapped < 115ms)
                return good;
            std::this_thread::sleep_for(130ms);
        }
        return false;
    };

    // The soldier's own actions: the game asks for the keys, the pad has none of them.
    mnk::SetPadFeed(false);
    CHECK(read() && !mnk::KeysHeld("LMB"));
    CHECK(tap(VirtualKey::kLButton, 0ms, [&] {
        const bool early = mnk::KeysHeld("LMB"); // as of the last read
        return !early && read() && mnk::KeysHeld("LMB") && mnk::KeysHeld("RMB,LMB") && !mnk::KeysHeld("RMB");
    }));
    // Asked for at once, it lasts one tick, however many frames ask.
    int frames = 0;
    while (read() && mnk::KeysHeld("LMB") && ++frames < 10000)
        std::this_thread::sleep_for(1ms);
    CHECK(frames < 10000 && std::chrono::steady_clock::now() - tapped >= 34ms);

    // Frames that are longer than a tick: the first one that asks has it, the one after it has not.
    CHECK(tap(VirtualKey::kF, 50ms, [&] { return read() && read() && mnk::KeysHeld("F"); }));
    CHECK(read() && !mnk::KeysHeld("F"));

    // Nobody asks for it: a click in a menu is no shot when the menu is gone.
    press(VirtualKey::kLButton, true);
    press(VirtualKey::kLButton, false);
    std::this_thread::sleep_for(130ms);
    CHECK(read() && !mnk::KeysHeld("LMB"));

    // A press that the game sees is as long as it is, and one that is held stays.
    press(VirtualKey::kF, true);
    CHECK(read() && mnk::KeysHeld("F"));
    std::this_thread::sleep_for(150ms);
    CHECK(read() && mnk::KeysHeld("F"));
    press(VirtualKey::kF, true); // the keyboard's own repeats are no presses
    press(VirtualKey::kF, false);
    CHECK(read() && !mnk::KeysHeld("F"));

    // The pad's buttons, where the game reads those: one read has it, as long as a tick or a frame lasts.
    mnk::SetPadFeed(true);
    CHECK(tap(VirtualKey::kSpace, 50ms, [&] {
        const bool there = driver.GetDeviceState(devices[0].id, nullptr) == X_ERROR_SUCCESS; // no look at the pad
        return there && read() && state.gamepad.buttons == X_INPUT_GAMEPAD_A;
    }));
    CHECK(read() && state.gamepad.buttons == 0);

    // Another window came to the front in between: nothing is left of it.
    press(VirtualKey::kSpace, true);
    press(VirtualKey::kSpace, false);
    rex::ui::UISetupEvent moved(nullptr);
    driver.OnLostFocus(moved);
    CHECK(read() && state.gamepad.buttons == 0);
    driver.OnGotFocus(moved);
    CHECK(read() && state.gamepad.buttons == 0);
}

// A wheel with notches is what it was. A touch pad and a wheel without them give one notch for the steps of one.
void test_wheel()
{
    using namespace std::chrono_literals;
    const auto start = std::chrono::steady_clock::now();
    bf::reborn::WheelNotches wheel;
    CHECK(wheel.add(120, start) == 1 && wheel.add(120, start + 5ms) == 1 && wheel.add(-120, start + 10ms) == -1);
    CHECK(wheel.add(360, start + 20ms) == 1); // three notches in one message count once, as before
    CHECK(wheel.add(0, start + 25ms) == 0);

    const auto turn = [&](std::int32_t step, int steps, std::chrono::milliseconds apart, std::chrono::steady_clock::time_point at) {
        int up = 0, down = 0;
        for (int i = 0; i < steps; ++i)
        {
            const int notch = wheel.add(step, at + i * apart);
            up += notch > 0, down += notch < 0;
        }
        return up * 100 + down;
    };
    CHECK(turn(15, 8, 4ms, start + 1s) == 100);  // one notch of a fine wheel
    CHECK(turn(-15, 8, 4ms, start + 2s) == 1);
    CHECK(turn(7, 86, 8ms, start + 3s) == 500);  // a swipe of 602: five
    CHECK(turn(30, 3, 10ms, start + 5s) == 0);   // not a whole one
    CHECK(turn(-30, 4, 10ms, start + 5050ms) == 1); // back again: what was there of the other way does not count
    CHECK(turn(60, 1, 10ms, start + 6s) == 0 && turn(60, 1, 10ms, start + 6400ms) == 0); // a rest in between
    CHECK(turn(60, 1, 10ms, start + 6500ms) == 100);
    CHECK(turn(2147483647, 2, 1ms, start + 8s) == 200 && turn(-2147483647 - 1, 2, 1ms, start + 9s) == 2);
}

// Windows' shortcuts for its typing aids rest while the game has the keyboard, and nothing else is ever touched.
std::uint32_t g_aids[bf::reborn::kTypingAids];
bf::reborn::AidNote g_aid_notes[bf::reborn::kTypingAids]; // both 0: none
int g_aids_set = 0;
bool g_aids_refuse = false, g_notes_refuse = false;

void test_shortcut_keys()
{
    using namespace bf::reborn;
    const TypingAidCalls played{[](TypingAid aid, std::uint32_t &flags) {
                                    flags = g_aids[static_cast<int>(aid)];
                                    return true;
                                },
                                [](TypingAid aid, std::uint32_t flags) {
                                    ++g_aids_set;
                                    if (!g_aids_refuse)
                                        g_aids[static_cast<int>(aid)] = flags;
                                    return !g_aids_refuse;
                                },
                                [](TypingAid aid, const AidNote &note) {
                                    if (!g_notes_refuse)
                                        g_aid_notes[static_cast<int>(aid)] = note;
                                    return !g_notes_refuse;
                                },
                                [](TypingAid aid, AidNote &note) {
                                    note = g_aid_notes[static_cast<int>(aid)];
                                    return note.before != note.now;
                                },
                                [](TypingAid aid) { g_aid_notes[static_cast<int>(aid)] = {}; }};
    const auto windows = [&](std::uint32_t sticky, std::uint32_t filter, std::uint32_t toggle) {
        g_aids[0] = sticky, g_aids[1] = filter, g_aids[2] = toggle, g_aids_set = 0;
        g_aids_refuse = g_notes_refuse = false;
    };
    const auto are = [&](std::uint32_t sticky, std::uint32_t filter, std::uint32_t toggle, int set) {
        return g_aids[0] == sticky && g_aids[1] == filter && g_aids[2] == toggle && g_aids_set == set;
    };
    const auto notes = [&] {
        return static_cast<int>(std::count_if(std::begin(g_aid_notes), std::end(g_aid_notes),
                                              [](const AidNote &note) { return note.before != note.now; }));
    };
    {
        ShortcutKeys keys(played);
        windows(0x1FE, 0x7E, 0x3E); // a new Windows
        keys.rest();
        CHECK(are(0x1F2, 0x72, 0x32, 3) && notes() == 3);
        keys.rest(); // the keyboard is ours already
        CHECK(g_aids_set == 3);
        keys.back();
        CHECK(are(0x1FE, 0x7E, 0x3E, 6) && notes() == 0);
        keys.back();
        CHECK(g_aids_set == 6);

        windows(0x1FF, 0x72, 0x3E); // Sticky Keys in use, Filter Keys' shortcut off by the player's own wish
        keys.rest();
        CHECK(are(0x1FF, 0x72, 0x32, 1) && notes() == 1);
        g_aids[2] = 0x3F; // the player turns Toggle Keys on meanwhile
        keys.back();
        CHECK(are(0x1FF, 0x72, 0x3F, 1) && notes() == 0);

        windows(0x1F6, 0x72, 0x32); // the shortcut works without the question: it is in use
        keys.rest();
        CHECK(are(0x1F6, 0x72, 0x32, 0) && notes() == 0);

        windows(0x1FE, 0x7E, 0x3E);
        g_aids_refuse = true; // Windows says no: nothing to give back
        keys.rest();
        keys.back();
        CHECK(are(0x1FE, 0x7E, 0x3E, 3) && notes() == 0);

        windows(0x1FE, 0x7E, 0x3E);
        g_notes_refuse = true; // no note, no change
        keys.rest();
        CHECK(are(0x1FE, 0x7E, 0x3E, 0));

        windows(0x1FE, 0x7E, 0x3E);
        keys.rest();
    }
    CHECK(are(0x1FE, 0x7E, 0x3E, 6) && notes() == 0); // the program has ended

    // Killed while it had the keyboard: the shortcuts rest, and the next program finds the notes.
    const auto killed = std::make_unique<ShortcutKeys>(played);
    windows(0x1FE, 0x7E, 0x3E);
    killed->rest();
    CHECK(are(0x1F2, 0x72, 0x32, 3) && notes() == 3);
    {
        ShortcutKeys next(played);
        next.back(); // a program that never had the keyboard, as a match's server
        CHECK(are(0x1F2, 0x72, 0x32, 3) && notes() == 3);
        next.rest();
        CHECK(are(0x1F2, 0x72, 0x32, 3) && notes() == 3);
        next.back();
        CHECK(are(0x1FE, 0x7E, 0x3E, 6) && notes() == 0);
    }
    for (const bool chosen : {false, true})
    {
        const auto again = std::make_unique<ShortcutKeys>(played);
        windows(0x1FE, 0x7E, 0x3E);
        again->rest();
        if (chosen)
            g_aids[0] = 0x1FF; // since the kill the player uses Sticky Keys
        ShortcutKeys next(played);
        next.take_over(); // the player leaves the shortcuts alone in the settings now
        next.back();
        CHECK(are(chosen ? 0x1FF : 0x1FE, 0x7E, 0x3E, chosen ? 5 : 6) && notes() == 0);
    }
#if defined(_WIN32)
    STICKYKEYS now{sizeof(STICKYKEYS), 0};
    std::uint32_t flags = 0;
    CHECK(SystemParametersInfoW(SPI_GETSTICKYKEYS, sizeof(now), &now, 0) != FALSE);
    CHECK(typing_aid_calls().get(TypingAid::sticky_keys, flags) && flags == now.dwFlags); // read, never set in a test

    // The real notes, in a registry file of this test's own: HKEY_CURRENT_USER is another key for this program alone.
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "bf1943_layer_notes.dat";
    const auto remove_file = [&] {
        std::error_code ignored;
        for (const wchar_t *end : {L"", L".LOG1", L".LOG2"})
            std::filesystem::remove(file.native() + end, ignored);
    };
    remove_file();
    HKEY own = nullptr;
    CHECK(RegLoadAppKeyW(file.c_str(), &own, KEY_ALL_ACCESS, 0, 0) == ERROR_SUCCESS);
    CHECK(RegOverridePredefKey(HKEY_CURRENT_USER, own) == ERROR_SUCCESS);
    AidNote note;
    CHECK(!typing_aid_calls().read_note(TypingAid::filter_keys, note));
    CHECK(typing_aid_calls().keep_note(TypingAid::filter_keys, {0x8000007E, 0x72}));
    CHECK(typing_aid_calls().read_note(TypingAid::filter_keys, note) && note.before == 0x8000007E && note.now == 0x72);
    CHECK(!typing_aid_calls().read_note(TypingAid::sticky_keys, note));
    typing_aid_calls().drop_note(TypingAid::filter_keys);
    CHECK(!typing_aid_calls().read_note(TypingAid::filter_keys, note));
    CHECK(RegOverridePredefKey(HKEY_CURRENT_USER, nullptr) == ERROR_SUCCESS);
    RegCloseKey(own);
    remove_file();
#else
    std::uint32_t flags = 0;
    AidNote note;
    CHECK(!typing_aid_calls().get(TypingAid::sticky_keys, flags));
    CHECK(!typing_aid_calls().read_note(TypingAid::sticky_keys, note));
#endif
}

// A setting has one value under SDK 0.12's name and under the older one that Reborn's code reads.
void test_setting_names()
{
    rex::SettingsRegistry &settings = rex::GetSettingsRegistry();
    CHECK(settings.SetText("apu.mono", "true").has_value());
    CHECK(rex::cvar::GetFlagByName("audio_mono") == "true");
    CHECK(rex::cvar::SetFlagByName("audio_mono", "false"));
    const auto mono = settings.Find("apu.mono");
    CHECK(mono.has_value() && (*mono)->GetText() == "false");
    for (const char *name : {"apu.device", "apu.mute", "apu.gain", "apu.max_queued_frames", "hid.keybind_a",
                             "kernel.user_language", "runtime.job_wait_floor_ms"})
        CHECK(settings.Find(name).has_value());
    CHECK(!settings.Find("apu.no_such_setting").has_value());

    // A default of our program: the value and the default change, a value that was given stays.
    CHECK(rex::cvar::SetProgramDefault("audio_maxqframes", "5"));
    CHECK(rex::cvar::GetFlagByName("audio_maxqframes") == "5" && !rex::cvar::HasNonDefaultValue("audio_maxqframes"));
    CHECK(rex::cvar::SetFlagByName("audio_maxqframes", "9"));
    CHECK(rex::cvar::SetProgramDefault("audio_maxqframes", "6"));
    CHECK(rex::cvar::GetFlagByName("audio_maxqframes") == "9" && rex::cvar::HasNonDefaultValue("audio_maxqframes"));
    CHECK(!rex::cvar::SetProgramDefault("no_such_setting", "1"));
}

// An app that sees the settings in its first hook and stops the start there.
class StoppedApp final : public rex::app::TitleApp
{
public:
    explicit StoppedApp(const rex::PPCImageInfo &image) : TitleApp("layer_tests", image) {}
    std::string feed = "no hook ran", shared = feed;

protected:
    rex::Result<void> OnConfigure(rex::SettingsRegistry &) override
    {
        feed = rex::cvar::GetFlagByName("bf_update_feed");
        shared = rex::cvar::GetFlagByName("bf_share_pipelines");
        return rex::MakeError("stopped by the test");
    }
    void ReportError(std::string_view) override {}
};

// Our program takes no update of Reborn's and sends Reborn's server no list, unless the player's file or command line
// says so. Until 23 Dec 2026 the lines that see to it stood in a class that nothing made. A release, which has
// data/release.txt beside it, looks for newer ones.
void test_own_defaults()
{
    static const rex::PPCImageInfo image{};
    const std::string user = rex::cvar::GetFlagByName("user_data_root"), cache = rex::cvar::GetFlagByName("cache_root");
    const std::filesystem::path data = std::filesystem::path(SDL_GetBasePath()) / "data", mark = data / "release.txt";
    const bool made = std::filesystem::create_directories(data);
    CHECK(static_cast<bool>(std::ofstream(mark) << "a test\n"));
    {
        StoppedApp app(image);
        CHECK(!app.Init(rex::CLIArgList()));
        CHECK(app.feed == "https://example.invalid/feed");
        CHECK(app.shared == "false");
    }
    CHECK(std::filesystem::remove(mark) && (!made || std::filesystem::remove(data)));
    {
        StoppedApp app(image);
        CHECK(!app.Init(rex::CLIArgList()));
        CHECK(app.feed.empty());
        CHECK(app.shared == "false");
    }
    CHECK(rex::cvar::SetFlagByName("bf_share_pipelines", "true"));
    {
        StoppedApp app(image);
        CHECK(!app.Init(rex::CLIArgList()));
        CHECK(app.shared == "true");
    }
    CHECK(rex::cvar::SetFlagByName("user_data_root", user) && rex::cvar::SetFlagByName("cache_root", cache));
}

// An app that chooses its cache in the first hook and stops the start in the second one.
class SettledApp final : public rex::app::TitleApp
{
public:
    explicit SettledApp(const rex::PPCImageInfo &image) : TitleApp("layer_tests", image) {}
    std::vector<std::filesystem::path> told;

protected:
    rex::Result<void> OnConfigure(rex::SettingsRegistry &) override
    {
        rex::cvar::SetFlagByName("cache_root", "the_players_cache");
        return {};
    }
    rex::Result<void> OnSettingsSettled(rex::SettingsRegistry &) override
    {
        told = g_before_graphics;
        return rex::MakeError("stopped by the test");
    }
    void ReportError(std::string_view) override {}
};

// What the graphics card's driver has to know before its first call is told between the two hooks, with the folder that
// the app chose. A program without a window tells nothing.
void test_before_graphics()
{
    static const rex::PPCImageInfo image{};
    const std::string user = rex::cvar::GetFlagByName("user_data_root"), cache = rex::cvar::GetFlagByName("cache_root");
    const std::string driver = rex::cvar::GetFlagByName("ui.driver");
    for (const bool window : {true, false})
    {
        CHECK(rex::cvar::SetFlagByName("ui.driver", window ? "sdl" : "none"));
        g_before_graphics.clear();
        SettledApp app(image);
        CHECK(!app.Init(rex::CLIArgList()));
        CHECK(app.told.size() == (window ? 1u : 0u) && g_before_graphics.size() == app.told.size());
        CHECK(app.told.empty() || app.told[0] == "the_players_cache");
    }
    CHECK(rex::cvar::SetFlagByName("ui.driver", driver));
    CHECK(rex::cvar::SetFlagByName("user_data_root", user) && rex::cvar::SetFlagByName("cache_root", cache));
}

// A layer of another program that ends every start: one start without it, one with it again, and only then it stays off.
void test_start_guard()
{
    using Guard = bf::reborn::StartGuard;
    using Part = Guard::Part;
    using Names = std::vector<std::string>;
    const std::filesystem::path root = "start_guard_test", note = root / "cache" / "pictures.txt", crashes = root / "crashes";
    const Guard::Layer overlay{"VK_LAYER_RTSS", "1"}, recorder{"VK_LAYER_OBS_HOOK", "3"},
        steam{"VK_LAYER_VALVE_steam", "1"};
    const Names both{overlay.name, recorder.name}, none;
    Guard::Installed installed;
    std::string program;
    Names out;
    int asked = 0;
    const auto fresh = [&] {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
        installed = {{overlay, recorder}, "driver"};
        program = "one";
        asked = 0;
    };
    const auto start = [&] {
        out.clear(); // a new process
        return std::make_unique<Guard>(note, crashes, program,
                                       Guard::Layers{[&] { return ++asked, installed; },
                                                     [&](const Names &names) { out = names; }});
    };
    const auto shows = [](Guard &guard, Part part) {
        guard.begins(part);
        for (int i = 0; i < 200; ++i)
            guard.picture(part);
    };
    const auto crash = [&] {
        std::filesystem::create_directories(crashes);
        std::ofstream(crashes / "crash-1.txt") << "a report";
        // The same moment for both, and a whole second: WSL gives a file on a disk of Windows no date between two seconds.
        const auto then = std::chrono::floor<std::chrono::seconds>(std::filesystem::last_write_time(note));
        std::filesystem::last_write_time(note, then);
        std::filesystem::last_write_time(crashes / "crash-1.txt", then);
    };
    // One start after the other: which layers it went without. It shows all its pictures, or is closed by a player who
    // saw nothing (or only the pages), or ends with a report.
    enum End
    {
        kGood,
        kClosed,
        kClosedInPages,
        kCrash,
    };
    const auto run = [&](End end) {
        {
            const auto guard = start();
            end == kClosedInPages ? guard->begins(Part::pages) : shows(*guard, Part::pages);
            if (end != kClosedInPages)
                end == kGood ? shows(*guard, Part::game) : guard->begins(Part::game);
        }
        if (end == kCrash)
            crash();
        return out;
    };

    fresh();
    for (int i = 0; i < 3; ++i)
        CHECK(run(kGood) == none);
    crash(); // later in a match
    CHECK(run(kGood) == none);
    CHECK(asked == 0); // a good start does not even ask what is installed

    // A crash that is not the overlay's: one start without them, and then nothing is left of it.
    CHECK(run(kCrash) == none && run(kGood) == both && run(kGood) == none);
    asked = 0;
    CHECK(run(kGood) == none && asked == 1); // the last word about it
    CHECK(run(kGood) == none && asked == 1);
    CHECK(run(kCrash) == none && run(kGood) == both && run(kGood) == none); // the same again, not one step further

    // A player who ends the program twice while it shows nothing, with the task manager.
    fresh();
    CHECK(run(kClosed) == none && run(kClosed) == none && run(kGood) == both && run(kGood) == none && run(kGood) == none);
    fresh();
    CHECK(run(kClosedInPages) == none && run(kClosedInPages) == none);
    CHECK(run(kClosedInPages) == both); // nothing is known by this one
    CHECK(run(kGood) == both && run(kClosed) == none && run(kGood) == none && run(kGood) == none);

    // It is theirs: they stay off.
    const auto broken = [&] {
        fresh();
        CHECK(run(kCrash) == none && run(kGood) == both && run(kCrash) == none);
        for (int i = 0; i < 3; ++i)
            CHECK(run(kGood) == both);
        CHECK(run(kClosed) == both && run(kGood) == both);
    };
    broken();
    installed.layers.push_back(steam); // one more, which nobody has spoken against
    CHECK(run(kGood) == both);
    installed.layers[1].stamp = "4"; // OBS Studio was updated
    CHECK(run(kGood) == none && run(kGood) == none);
    broken();
    installed.driver = "a newer driver";
    CHECK(run(kGood) == none);
    broken();
    program = "two"; // an update of ours
    CHECK(run(kCrash) == none && run(kGood) == both && run(kCrash) == none && run(kGood) == both);
    broken();
    installed.layers.pop_back(); // OBS Studio is gone
    CHECK(run(kGood) == none);
    broken();
    CHECK(run(kCrash) == both && run(kGood) == none); // a start without them crashes, too

    // Neither with them nor without: nothing is held against them.
    fresh();
    for (int i = 0; i < 3; ++i)
        CHECK(run(kCrash) == none && run(kCrash) == both);
    CHECK(run(kGood) == none && run(kGood) == none);

    // Steam's layer works in the games that Steam starts.
    fresh();
    installed.layers = {overlay, steam};
    CHECK((run(kCrash) == none && run(kGood) == Names{overlay.name, steam.name}));
    installed.layers[1].active = false; // once without Steam, and it crashes, too: Steam's is not to blame
    CHECK(run(kCrash) == none && run(kGood) == Names{overlay.name});
    installed.layers[1].active = true;
    CHECK(run(kGood) == Names{overlay.name});
    fresh();
    installed.layers = {steam};
    CHECK(run(kCrash) == none && run(kGood) == Names{steam.name});
    installed.layers[0].active = false;
    CHECK(run(kCrash) == none); // no layer at all in this one
    installed.layers[0].active = true;
    CHECK(run(kGood) == none);

    // What the player hears.
    const auto heard = [&](bool again = false) {
        const auto guard = start();
        bf::reborn::set_start_guard(guard.get());
        shows(*guard, Part::game);
        const Guard::News news = bf::reborn::start_guard()->news();
        CHECK(guard->news().programs.empty()); // once
        if (again)
            guard->use_again();
        bf::reborn::set_start_guard(nullptr);
        return news.programs + (news.stay_off ? ", for longer" : "");
    };
    const std::string programs = "RivaTuner (MSI Afterburner), OBS Studio";
    fresh();
    CHECK(heard().empty());
    run(kCrash);
    CHECK(heard() == programs); // off for this start
    CHECK(run(kCrash) == none);
    CHECK(run(kGood) == both); // off for longer, but its player did not come as far as the menu
    CHECK(heard() == programs + ", for longer");
    CHECK(heard().empty() && out == both);
    broken();
    CHECK(heard(true) == programs + ", for longer" && out == both); // "Use them again"
    CHECK(run(kGood) == none && run(kGood) == none);
    broken();
    heard(true);
    CHECK(run(kCrash) == none && run(kGood) == both && run(kCrash) == none); // the player was wrong
    CHECK(heard() == programs + ", for longer" && out == both);
    CHECK(bf::reborn::overlay_name("VK_LAYER_NV_optimus").empty());
    CHECK(bf::reborn::overlay_name("VK_LAYER_FROG_gamescope_wsi_x86_64").empty());
    CHECK(bf::reborn::overlay_name("VK_LAYER_VALVE_steam_fossilize") == "Steam");
    CHECK(bf::reborn::overlay_name("VK_LAYER_SOMEBODY") == "SOMEBODY");

    // No layer: no start is another one than before.
    fresh();
    installed.layers.clear();
    for (int i = 0; i < 4; ++i)
        CHECK(run(kCrash) == none);

    // A player who closes the window at once is no failed start.
    fresh();
    for (int i = 0; i < 4; ++i)
    {
        const auto guard = start();
        guard->begins(Part::pages);
        guard->picture(Part::pages);
        guard->ends(Part::pages);
        CHECK(out == none);
    }

    // The device cannot be made with them: once more in the same start, and in the next one, and then they stay off.
    fresh();
    for (int i = 0; i < 2; ++i)
    {
        const auto guard = start();
        guard->begins(Part::pages);
        CHECK(out == none && guard->refused(Part::pages) && out == both);
        shows(*guard, Part::pages);
        shows(*guard, Part::game);
        const Guard::News news = guard->news();
        CHECK(news.programs == programs && news.stay_off == (i == 1));
    }
    CHECK(run(kGood) == both && run(kGood) == both);
    // Nor without them.
    fresh();
    for (int i = 0; i < 2; ++i)
    {
        const auto guard = start();
        guard->begins(Part::game);
        CHECK(guard->refused(Part::game) && out == both);
        guard->begins(Part::game);
        CHECK(!guard->refused(Part::game) && out == none && guard->news().programs.empty());
    }
    CHECK(run(kGood) == none);

    // A note that was cut off, and one that a hand wrote.
    for (const char *const text : {"", "2 0", "2 2 9 9 0 0 0\nx\n", "2 0 1 0 7 0 0\nx\n", "text", "2 0 1 0 0 0 1\n",
                                   "0 0 3 0 0 0 0\n\n"})
    {
        fresh();
        std::filesystem::create_directories(note.parent_path());
        std::ofstream(note) << text;
        CHECK(run(kGood) == none);
        CHECK(run(kGood) == none);
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

// An app that keeps what the player is told and stops the start in the second hook.
class ToldApp final : public rex::app::TitleApp
{
public:
    explicit ToldApp(const rex::PPCImageInfo &image) : TitleApp("layer_tests", image) {}
    std::string told;

protected:
    rex::Result<void> OnSettingsSettled(rex::SettingsRegistry &) override
    {
        return rex::MakeError("stopped by the test");
    }
    void ReportError(std::string_view message) override { told = message; }
};

// The start options as Reborn's own program judges them: one that nobody knows ends the start with its name (the words
// of the original), the runtime's names old and new set our settings, and what only the old runtime has is left out.
void test_start_options()
{
    static const rex::PPCImageInfo image{};
    std::map<std::string, std::string> before;
    for (const char *name : {"user_data_root", "cache_root", "window_width", "vsync"})
        before[name] = rex::cvar::GetFlagByName(name);
    const auto start = [&](std::vector<std::string> words) {
        words.insert(words.begin(), "bf1943");
        std::vector<char *> argv;
        for (std::string &word : words)
            argv.push_back(word.data());
        rex::cvar::Init(static_cast<int>(argv.size()), argv.data());
        ToldApp app(image);
        CHECK(!app.Init(rex::CLIArgList::Parse(rex::cvar::UnparsedArgs())));
        return app.told;
    };
    const std::string settled = "The settings could not be applied: stopped by the test";
    CHECK(start({}) == settled);
    CHECK(start({"--no_such_setting=1"}) == "command line failed: unknown option '--no_such_setting=1'");
    CHECK(start({"--such", "--no-other", "--vsync", "word"}) ==
          "command line failed: unknown option '--such', '--no-other'");
    CHECK(start({}) == settled); // the last command line's, not every one's
    CHECK(start({"--native_x_renderer_verify=1", "--store_shaders", "--gpu.xenos.no_such=2"}) == settled);
    CHECK(start({"--ui.window_width=1777", "--no-gpu.vsync"}) == settled);
    CHECK(rex::cvar::GetFlagByName("window_width") == "1777" && rex::cvar::GetFlagByName("vsync") == "false");
    CHECK(start({"--window_width=wide"}) == "command line failed: window_width does not take 'wide'");
    CHECK(start({"--ui.window_width=wide"}) == "command line failed: ui.window_width does not take 'wide'");
    CHECK(rex::cvar::GetFlagByName("window_width") == "1777");
    rex::cvar::UnregisterFlag("bind_settings"); // the start registers it, after the command line was read
    CHECK(start({"--bind_settings=F9"}) == settled);
    CHECK(rex::cvar::GetFlagByName("bind_settings") == "F9");
    for (const auto &[name, value] : before)
        CHECK(rex::cvar::SetFlagByName(name, value));
}

// The renderer's folder of Reborn's program, as a player has it, gets our name with all that is in it. Ours stays when
// both are there.
void test_old_storage()
{
    namespace fs = std::filesystem;
    const fs::path cache = "storage_test", list = "5841097E.pipelines";
    const fs::path theirs = cache / "native_x_renderer", ours = cache / "renderer";
    const auto make = [&](const fs::path &folder, const char *text) {
        fs::create_directories(folder);
        std::ofstream(folder / list) << text;
    };
    const auto read = [&](const fs::path &folder) {
        std::string text;
        std::getline(std::ifstream(folder / list), text);
        return text;
    };
    std::error_code ignored;
    fs::remove_all(cache, ignored);

    bf::reborn::take_over_storage(cache);
    CHECK(!fs::exists(cache));
    make(theirs, "first");
    bf::reborn::take_over_storage(cache);
    CHECK(!fs::exists(theirs) && read(ours) == "first");
    make(theirs, "second");
    bf::reborn::take_over_storage(cache);
    CHECK(read(theirs) == "second" && read(ours) == "first");

    fs::remove_all(cache, ignored);
}

struct Listener : rex::ui::WindowInputListener, rex::ui::WindowListener
{
    int downs = 0, ups = 0, chars = 0, moves = 0, buttons = 0, wheel = 0;
    int opened = 0, closed = 0, resized = 0, lost = 0;
    bool take = false;
    bool allow_close = true;
    float dx = 0.0f;
    rex::ui::VirtualKey key = rex::ui::VirtualKey::kNone;
    std::uint32_t text[4] = {};
    std::vector<int> *order = nullptr;
    int number = 0;

    void OnKeyDown(rex::ui::KeyEvent &event) override
    {
        ++downs;
        key = event.virtual_key();
        if (order)
            order->push_back(number);
        if (take)
            event.set_handled(true);
    }
    void OnKeyUp(rex::ui::KeyEvent &) override { ++ups; }
    void OnKeyChar(rex::ui::KeyEvent &event) override
    {
        if (chars < 4)
            text[chars] = static_cast<std::uint32_t>(event.virtual_key());
        ++chars;
    }
    void OnMouseDown(rex::ui::MouseEvent &event) override
    {
        buttons = static_cast<int>(event.button());
    }
    void OnMouseMove(rex::ui::MouseEvent &event) override
    {
        ++moves;
        dx += event.dx();
    }
    void OnMouseWheel(rex::ui::MouseEvent &event) override { wheel += event.scroll_y(); }
    void OnOpened(rex::ui::UISetupEvent &) override { ++opened; }
    void OnClosing(rex::ui::UIEvent &) override { ++closed; }
    void OnResize(rex::ui::UISetupEvent &) override { ++resized; }
    void OnLostFocus(rex::ui::UISetupEvent &) override { ++lost; }
    bool OnCloseRequested(rex::ui::UIEvent &) override { return allow_close; }
};

class Page final : public rex::ui::ImGuiDialog
{
public:
    explicit Page(rex::ui::ImGuiDrawer *drawer) : ImGuiDialog(drawer) {}
    int drawn = 0;

protected:
    void OnDraw(ImGuiIO &) override
    {
        ++drawn;
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(300, 100));
        ImGui::Begin("page");
        ImGui::TextUnformatted("Battlefield 1943 Reborn");
        ImGui::End();
    }
};

class Closing final : public rex::ui::ImGuiDialog
{
public:
    Closing(rex::ui::ImGuiDrawer *drawer, int *closed) : ImGuiDialog(drawer), closed_(closed) {}

protected:
    void OnDraw(ImGuiIO &) override { Close(); }
    void OnClose() override { ++*closed_; }

private:
    int *closed_;
};

// A field to type in, with the cursor in it from its second frame on.
class Field final : public rex::ui::ImGuiDialog
{
public:
    explicit Field(rex::ui::ImGuiDrawer *drawer) : ImGuiDialog(drawer) {}
    char text[32] = {};

protected:
    void OnDraw(ImGuiIO &) override
    {
        ImGui::Begin("field");
        if (!ImGui::IsAnyItemActive())
            ImGui::SetKeyboardFocusHere();
        ImGui::InputText("##text", text, sizeof(text));
        ImGui::End();
    }
};

class FakeRenderer final : public bf::reborn::OverlayRenderer
{
public:
    void attach(rex::ui::ImGuiDrawer *value) override { drawer = value; }
    void request_paint() override { ++paints; }

    rex::ui::ImGuiDrawer *drawer = nullptr;
    int paints = 0;
};

// A start up to the game's first instruction. The renderer of the game starts in the app's answer to "the title is
// attached" and nowhere before, as Reborn's app has it, so the layer may ask only then whether the game can be drawn.
struct Start
{
    bool card = true; // the PC has a graphics card that can draw
    bool renderer = false;
    std::vector<std::string> steps;
};
Start *g_start = nullptr;

class StartedRenderer final : public bf::reborn::OverlayRenderer
{
public:
    void attach(rex::ui::ImGuiDrawer *) override {}
    void request_paint() override {}
    bool can_draw(bool in_game, bool &no_card) override
    {
        g_start->steps.push_back(in_game ? "the game?" : "the pages?");
        no_card = !g_start->card;
        return in_game ? g_start->renderer : g_start->card;
    }
};

class StartedHost final : public FakeHost
{
public:
    using FakeHost::FakeHost;
    void resume_main_thread() override { g_start->steps.push_back("the game runs"); }
    // As long as the program: the app is gone when the game ends, and nobody waits for the thread that waits here. A
    // test's app goes at once, so it waits until the thread is here: on Linux it came too late and met no host.
    static inline std::binary_semaphore waits{0};
    void wait_main_thread() override
    {
        static std::binary_semaphore never(0);
        waits.release();
        never.acquire();
    }
    std::unique_ptr<bf::reborn::OverlayRenderer> create_overlay(rex::ui::Window &,
                                                                rex::system::IGraphicsSystem *) override
    {
        return std::make_unique<StartedRenderer>();
    }
};

class StartedApp final : public rex::app::TitleApp
{
public:
    explicit StartedApp(const rex::PPCImageInfo &image) : TitleApp("layer_tests", image) {}
    std::string error;

protected:
    rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime &title) override
    {
        g_start->steps.push_back("the title is loaded");
        attached_ = title.OnTitleAttached([] {
            g_start->steps.push_back("the renderer starts");
            g_start->renderer = g_start->card;
        });
        return {};
    }
    void ReportError(std::string_view message) override { error = message; }

private:
    rex::ScopeGuard attached_;
};

// Until 23 Dec 2026 the layer asked for the game's renderer before it was started, and no game started any more.
void test_start()
{
    namespace fs = std::filesystem;
    static const rex::PPCImageInfo image{};
    static std::vector<u8> arena(0x80000);
    const fs::path folder = fs::absolute("start_test");
    std::error_code error;
    fs::create_directories(folder / "game", error);
    std::ofstream(folder / "game" / "default.xex") << "not a game";
    std::map<std::string, std::string> before;
    for (const auto &[name, value] :
         {std::pair<std::string, std::string>{"user_data_root", (folder / "user").string()},
          {"cache_root", (folder / "user" / "cache").string()},
          {"game_data_root", (folder / "game").string()},
          {"log_file", "false"},
          {"video_driver", "offscreen"},
          {"window_start", "hidden"},
          {"hid.drivers", "none"}})
    {
        before[name] = rex::cvar::GetFlagByName(name);
        CHECK(rex::cvar::SetFlagByName(name, value));
    }
    g_make_host = [] { return std::make_unique<StartedHost>(arena.data()); };
    for (const bool card : {true, false})
    {
        Start start;
        start.card = card;
        g_start = &start;
        StartedApp app(image);
        const bool ready = app.Init(rex::CLIArgList());
        CHECK(ready == card);
        CHECK(rex::NoGraphicsCard() == !card);
        if (!ready)
        {
            CHECK((start.steps == std::vector<std::string>{"the pages?"}));
            continue;
        }
        CHECK(app.LaunchTitle());
        CHECK(StartedHost::waits.try_acquire_for(std::chrono::seconds(20)));
        CHECK(app.error.empty());
        CHECK((start.steps == std::vector<std::string>{"the pages?", "the title is loaded", "the renderer starts",
                                                       "the game?", "the game runs"}));
    }
    {
        // The card is there at the pages and refuses the game.
        Start start;
        g_start = &start;
        StartedApp app(image);
        CHECK(app.Init(rex::CLIArgList()));
        start.card = false;
        CHECK(!app.LaunchTitle());
        CHECK(rex::NoGraphicsCard() && !app.error.empty());
        CHECK(start.steps.back() == "the game?");
    }
    g_start = nullptr;
    g_make_host = nullptr;
    for (const auto &[name, value] : before)
        rex::cvar::SetFlagByName(name, value);
}

// A rule for the window's physical size: to_physical, or the planted fault below.
using PhysicalRule = int (*)(std::uint32_t logical, float scale);

// The planted fault: rounding to the nearest pixel, as the layer did before T-0252. The checks must see it.
int physical_rounded_to_nearest(std::uint32_t logical, float scale)
{
    return static_cast<int>(std::lround(static_cast<double>(logical) * scale));
}

// How many sizes a rule gets wrong: every size 1 to 8192 at the scales 1, 1.25, 1.5 and 1.75 against SDK 0.12's
// formula and against SDK 0.10's DPI form (size * dpi + 95) / 96, then the picked values of T-0266.
int physical_size_faults(PhysicalRule rule)
{
    struct Scale
    {
        float scale;
        std::uint32_t dpi;
    };
    const Scale scales[] = {{1.0f, 96}, {1.25f, 120}, {1.5f, 144}, {1.75f, 168}};
    int faults = 0;
    for (const Scale &s : scales)
    {
        for (std::uint32_t size = 1; size <= 8192; ++size)
        {
            const int got = rule(size, s.scale);
            if (got != static_cast<int>(std::ceil(static_cast<double>(size) * s.scale - 1e-6)))
                ++faults;
            if (got != static_cast<int>((size * s.dpi + 95) / 96))
                ++faults;
        }
    }
    struct Picked
    {
        std::uint32_t size;
        float scale;
        int physical;
    };
    const Picked picked[] = {
        {1281, 1.25f, 1602}, // rounding to the nearest gave 1601
        {721, 1.25f, 902},
        {1, 1.75f, 2},
        {0, 1.25f, 0},
        {1280, 1.85f, 2369}, // the float 1.85f is a little above 1.85
    };
    for (const Picked &p : picked)
    {
        if (rule(p.size, p.scale) != p.physical)
            ++faults;
    }
    return faults;
}

// ---- the films under EXTRAS (docs/r2d/extras.md) ----

// A film of a million bytes that is read by jumps, over a line that breaks: each byte is the right one, and only the parts that
// were asked for are fetched.
void test_web_file()
{
    using bf::reborn::media::WebFile;
    const auto byte_at = [](std::uint64_t at) { return std::uint8_t(at * 7 + at / 251); };
    constexpr std::uint64_t kSize = 200'000'000;
    std::atomic<std::uint64_t> sent{0};
    std::atomic<int> asked{0};
    const auto fetch = [&](const std::string &, std::uint64_t from, const std::function<bool(const std::uint8_t *, std::size_t)> &take) {
        const int turn = ++asked;
        std::vector<std::uint8_t> piece(16384);
        for (std::uint64_t at = from, last = turn == 2 ? from + 100'000 : kSize; at < kSize; at += piece.size())
        {
            if (at > last)
                return false; // the line breaks
            piece.resize(std::size_t(std::min<std::uint64_t>(16384, kSize - at)));
            for (std::size_t i = 0; i < piece.size(); ++i)
                piece[i] = byte_at(at + i);
            sent += piece.size();
            if (!take(piece.data(), piece.size()))
                return false;
        }
        return true;
    };
    WebFile file("made up", fetch);
    const auto right = [&](std::uint64_t at, std::size_t size) {
        std::vector<std::uint8_t> got(size);
        if (!file.read(at, got.data(), size))
            return false;
        for (std::size_t i = 0; i < size; ++i)
            if (got[i] != byte_at(at + i))
                return false;
        return true;
    };
    CHECK(right(0, 100));
    CHECK(right(3'000'000, 5000));
    CHECK(asked == 1);
    CHECK(right(150'000'000, 300'000)); // a jump, and the line breaks on the way
    CHECK(right(151'000'000, 1000));
    CHECK(right(150'500'000, 1000)); // a little back
    CHECK(right(20'000'000, 1000));
    CHECK(right(kSize - 100, 100));
    CHECK(!right(kSize - 50, 100)); // past its end
    CHECK(sent < kSize / 2);
    CHECK(!file.failed());
    std::thread later([&] { std::this_thread::sleep_for(std::chrono::milliseconds(50)), file.stop(); });
    while (right(1'000'000, 1000)) // whoever waits comes back
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    later.join();
    CHECK(!right(1'000'000, 1000));

    WebFile gone("made up", [](const std::string &, std::uint64_t, const auto &) { return false; });
    std::uint8_t one = 0;
    CHECK(!gone.read(0, &one, 1)); // no answer: said after some tries, not waited for without an end
    CHECK(gone.failed());
}

struct Mp4Maker
{
    std::vector<std::uint8_t> bytes;
    Mp4Maker &n(std::uint64_t v, int size)
    {
        for (int i = size - 1; i >= 0; --i)
            bytes.push_back(std::uint8_t(v >> (8 * i)));
        return *this;
    }
    Mp4Maker &all(std::initializer_list<std::uint32_t> list)
    {
        for (const std::uint32_t v : list)
            n(v, 4);
        return *this;
    }
    Mp4Maker &box(const char *name, const Mp4Maker &inside)
    {
        n(inside.bytes.size() + 8, 4), bytes.insert(bytes.end(), name, name + 4);
        bytes.insert(bytes.end(), inside.bytes.begin(), inside.bytes.end());
        return *this;
    }
};

// A table of four pictures and three pieces of sound, as a film has it, and the same one damaged in ten thousand ways: what comes
// from the web must never end the game.
void test_mp4()
{
    namespace media = bf::reborn::media;
    const Mp4Maker avc = Mp4Maker().n(0x014D401E, 4).n(0xFF, 1).n(0xE1, 1).n(3, 2).n(0x674D40, 3).n(1, 1).n(2, 2).n(0x68CE, 2);
    const Mp4Maker entry = Mp4Maker().all({0, 1, 0, 0, 0, 0}).n(640, 2).n(360, 2).all({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}).n(0, 2).box("avcC", avc);
    const Mp4Maker pictures = Mp4Maker()
                                  .box("stsd", Mp4Maker().all({0, 1}).box("avc1", entry))
                                  .box("stts", Mp4Maker().all({0, 1, 4, 1000}))
                                  .box("ctts", Mp4Maker().all({0, 2, 1, 1000, 3, 2000}))
                                  .box("stss", Mp4Maker().all({0, 2, 1, 4}))
                                  .box("stsc", Mp4Maker().all({0, 2, 1, 3, 1, 2, 1, 1}))
                                  .box("stsz", Mp4Maker().all({0, 0, 4, 100, 20, 30, 90}))
                                  .box("stco", Mp4Maker().all({0, 2, 1000, 5000}));
    const Mp4Maker es = Mp4Maker().n(0, 4).n(3, 1).n(25, 1).n(1, 2).n(0, 1).n(4, 1).n(17, 1).n(0x40, 1).all({0, 0, 0}).n(5, 1).n(2, 1).n(0x1210, 2);
    const Mp4Maker sound_entry = Mp4Maker().all({0, 1, 0, 0}).n(2, 2).n(16, 2).n(0, 4).n(44100u << 16, 4).box("esds", es);
    const Mp4Maker sounds = Mp4Maker()
                                .box("stsd", Mp4Maker().all({0, 1}).box("mp4a", sound_entry))
                                .box("stts", Mp4Maker().all({0, 1, 3, 1024}))
                                .box("stsc", Mp4Maker().all({0, 1, 1, 3, 1}))
                                .box("stsz", Mp4Maker().all({0, 50, 3}))
                                .box("co64", Mp4Maker().all({0, 1, 1, 0}));
    const auto track = [](const char *kind, std::uint32_t scale, std::uint32_t length, const Mp4Maker &table) {
        Mp4Maker hdlr = Mp4Maker().all({0, 0});
        hdlr.bytes.insert(hdlr.bytes.end(), kind, kind + 4);
        return Mp4Maker().box("mdia", Mp4Maker().box("mdhd", Mp4Maker().all({0, 0, 0, scale, length, 0})).box("hdlr", hdlr).box("minf", Mp4Maker().box("stbl", table)));
    };
    const Mp4Maker moov = Mp4Maker().box("trak", track("vide", 25000, 4000, pictures)).box("trak", track("soun", 44100, 3072, sounds));
    media::Mp4 film;
    CHECK(media::parse_moov(moov.bytes.data(), moov.bytes.size(), film));
    CHECK(film.picture.width == 640 && film.picture.height == 360 && film.picture.length_size == 4);
    CHECK(film.picture.settings == (std::vector<std::uint8_t>{0, 0, 0, 1, 0x67, 0x4D, 0x40, 0, 0, 0, 1, 0x68, 0xCE}));
    const auto &p = film.picture.samples;
    CHECK(p.size() == 4 && p[1].at == 1100 && p[2].at == 1120 && p[3].at == 5000 && p[3].size == 90);
    CHECK(p.size() == 4 && p[0].whole && !p[1].whole && p[3].whole);
    CHECK(p.size() == 4 && std::abs(p[0].show - 0.04) < 1e-9 && std::abs(p[3].show - 0.20) < 1e-9);
    CHECK(film.sound.samples.size() == 3 && film.sound.rate == 44100 && film.sound.channels == 2 && film.sound.samples[2].at == (1ull << 32) + 100);
    CHECK(media::picture_before(film.picture, 0.1) == 0 && media::picture_before(film.picture, 1) == 3);

    // A whole picture has the settings in front, each part its start code.
    const std::uint8_t raw[] = {0, 0, 0, 2, 0x65, 9, 0, 0, 0, 1, 0x06};
    std::vector<std::uint8_t> packet;
    media::picture_packet(film.picture, {.at = 0, .size = sizeof(raw), .whole = true}, raw, packet);
    CHECK(packet.size() == 13 + 6 + 5 && packet[4] == 0x67 && packet[17] == 0x65 && packet.back() == 0x06);
    media::picture_packet(film.picture, {.at = 0, .size = sizeof(raw), .whole = false}, raw, packet);
    CHECK(packet.size() == 6 + 5 && packet[4] == 0x65);
    media::sound_packet(film.sound, raw, sizeof(raw), packet);
    CHECK(packet.size() == 7 + sizeof(raw) && packet[0] == 0xFF && (packet[1] & 0xF0) == 0xF0 && ((packet[3] & 3) << 11 | packet[4] << 3 | packet[5] >> 5) == int(packet.size()));

    std::uint32_t seed = 1943;
    const auto dice = [&] { return seed = seed * 1664525 + 1013904223, seed >> 8; };
    std::size_t read = 0;
    for (int i = 0; i < 10000; ++i)
    {
        std::vector<std::uint8_t> bad = moov.bytes;
        for (std::uint32_t k = 0, n = 1 + dice() % 6; k < n; ++k)
            bad[dice() % bad.size()] = std::uint8_t(dice() % 3 ? dice() : 255);
        if (i % 5 == 0)
            bad.resize(dice() % bad.size());
        media::Mp4 other;
        read += media::parse_moov(bad.data(), bad.size(), other);
        const std::vector<std::uint8_t> data(200, std::uint8_t(dice()));
        for (const auto &s : other.picture.samples)
            if (s.size <= data.size())
                media::picture_packet(other.picture, s, data.data(), packet);
    }
    CHECK(read > 1000 && read < 10000);
}

// Black, white and the red of the standard, as a television shows them.
void test_film_colours()
{
    const auto one = [](std::uint8_t y, std::uint8_t u, std::uint8_t v) {
        const std::uint8_t light[] = {y, y, y, y};
        bf::reborn::media::RawPicture p{.width = 2, .height = 2, .y = light, .u = &u, .v = &v, .y_step = 2, .uv_step = 1};
        std::array<std::uint8_t, 16> out{};
        bf::reborn::media::to_rgba(p, out.data());
        return std::array<int, 4>{out[12], out[13], out[14], out[15]};
    };
    CHECK((one(16, 128, 128) == std::array<int, 4>{0, 0, 0, 255}));
    CHECK((one(235, 128, 128) == std::array<int, 4>{255, 255, 255, 255}));
    const auto red = one(81, 90, 240);
    CHECK(red[0] > 250 && red[1] < 4 && red[2] < 4);
}

// The mouse's arrow while a controller is in the hand (bf/reborn/pointer.h).
void test_pointer()
{
    namespace pointer = bf::reborn::pointer;
    using std::chrono::milliseconds;
    const auto at = pointer::Clock::now();
    CHECK(!pointer::away()); // nobody has used a controller yet
    pointer::controller_used();
    CHECK(pointer::away());
    pointer::mouse_moved(3, 2, at); // a nudge of the desk
    CHECK(pointer::away());
    pointer::mouse_moved(3, 5, at + milliseconds(500)); // and one more, later
    CHECK(pointer::away());
    pointer::mouse_moved(-3, 5, at + milliseconds(520)); // a hand
    CHECK(!pointer::away());
    pointer::controller_used();
    CHECK(pointer::away());
    pointer::mouse_used(); // a button, the wheel
    CHECK(!pointer::away());
}

// The menu while nobody is at the PC (bf/reborn/resting_menu.h).
void test_resting_menu()
{
    namespace rest = bf::reborn::resting_menu;
    using std::chrono::milliseconds;
    const auto sleep = [](int ms) { std::this_thread::sleep_for(milliseconds(ms)); };
    const auto waits = [&](int ms) { return rest::wait_until(rest::Clock::now() + milliseconds(ms)); };

    {
        rest::Way stick;
        rest::Clock::time_point at{std::chrono::hours(1)};
        const auto moved = [&](int to) { return stick.moved(to, at += milliseconds(20)); };
        CHECK(moved(6000)); // it is there for the first time
        for (const int trembles : {6400, 5200, 7900, 4100, 6000})
            CHECK(!moved(trembles)); // worn: it rests beside its middle
        CHECK(moved(10200) && moved(6000) && moved(-32768) && !moved(-32000) && moved(0)); // a hand
        // It wanders 9000 to each side in half a minute and trembles, for an hour. Then the same with an event a minute alone.
        int hands = 0;
        for (int i = 0; i < 180000; ++i)
            hands += moved(int(9000.0 * std::sin(i * 0.02 * 2.0 * 3.14159265 / 60.0)) + (i * 7919) % 1201 - 600);
        CHECK(hands == 0);
        at += std::chrono::minutes(1), stick.moved(0, at);
        for (const int warm : {3000, 6000, 9000, 6000, 3000})
            CHECK(!stick.moved(warm, at += std::chrono::minutes(1)));
        // A hand that moves it by a quarter of its way in a tenth of a second is seen whenever it begins.
        for (int begins = 0; begins < 1000; begins += 35)
        {
            rest::Way one;
            rest::Clock::time_point then{std::chrono::hours(1)};
            for (int i = 0; i < begins / 5; ++i)
                one.moved(i % 2 ? 300 : 0, then += milliseconds(5));
            bool seen = false;
            for (int to = 1640; to <= 8200; to += 1640)
                seen |= one.moved(to, then += milliseconds(20));
            CHECK(seen);
        }
    }

    rest::page(rest::kNone, milliseconds(0));
    CHECK(!rest::resting() && !waits(5000)); // no page that may rest: it does not wait either
    rest::page(4, milliseconds(0));
    CHECK(rest::resting() && waits(20));

    // Another page counts as a touch, the same one again does not.
    const auto before = rest::last_touch();
    rest::page(4, std::chrono::hours(1));
    CHECK(rest::last_touch() == before && !rest::resting());
    sleep(2);
    rest::page(5, milliseconds(0));
    CHECK(rest::last_touch() > before);

    // Something plays: for half a second after its last picture the menu does not rest.
    CHECK(rest::resting());
    rest::playing();
    CHECK(!waits(5000));
    sleep(600);
    CHECK(rest::resting());

    // Somebody comes while it waits.
    rest::page(5); // ten seconds
    rest::touched();
    CHECK(!waits(5000));
    rest::page(5, milliseconds(400));
    sleep(450);
    CHECK(rest::resting());
    std::thread hand([&] { sleep(50), rest::touched(); });
    const auto began = rest::Clock::now();
    CHECK(!waits(60000));
    CHECK(rest::Clock::now() - began < std::chrono::seconds(30));
    hand.join();

    rest::page(rest::kNone);
}

// When a frame begins, and how the frame limit's wait is shared out (bf/reborn/frame_beat.h).
void test_frame_beat()
{
    namespace beat = bf::reborn::frame_beat;
    using std::chrono::milliseconds;
    beat::Work work;
    for (int i = 0; i < 29; ++i)
        work.add(5.0);
    CHECK(work.lead() == 0.0); // too few are known
    work.add(7.0);
    CHECK(std::abs(work.lead() - 8.5) < 1e-4);
    for (int i = 0; i < 1024; ++i)
        work.add(4.0);
    CHECK(std::abs(work.lead() - 5.5) < 1e-4); // the long one is forgotten
    work.add(60.0);
    work.add(9.0);
    CHECK(std::abs(work.lead() - 5.5) < 1e-4); // two of a thousand do not count
    work.add(20.0);
    CHECK(std::abs(work.lead() - 10.5) < 1e-4 && work.longest() == 9.0); // the third longest does
    beat::Work few;
    for (int i = 0; i < 600; ++i)
        few.add(i == 50 ? 30.0 : i == 60 ? 12.0 : 4.0);
    CHECK(few.longest() == 12.0); // and while half as many are known one does not

    static int begun = 0;
    const auto begin = [] { ++begun; };
    const auto frame = [&](int at_the_swap, bool late = false) {
        beat::present_begins(late);
        beat::swapped(begin);
        CHECK(begun == at_the_swap);
        return beat::present_returned();
    };
    CHECK(!frame(1)); // as Reborn has it
    CHECK(frame(1, true) && begun == 2); // the program asks for it
    beat::set({true, false});
    CHECK(frame(2) && begun == 3);
    beat::swapped(begin); // no Present around it
    CHECK(begun == 4);

    // Frames of 2 ms, whose swaps are due at once, and then one that is due in 20 ms.
    beat::set({false, true});
    std::atomic<std::uint64_t> waited_us{0};
    constexpr int kAll = 1024; // as many as are known
    for (int i = 0; i < kAll; ++i)
    {
        beat::limited(beat::Clock::now() + milliseconds(2), beat::Clock::now(), waited_us);
        frame(4 + i);
    }
    CHECK(waited_us == 0);
    // A busy PC may give this thread its turn late, so one good wait of a few is enough.
    bool shared = false;
    for (int i = 0; i < 20 && !shared; ++i)
    {
        waited_us = 0;
        beat::limited(beat::Clock::now() + milliseconds(2), beat::Clock::now() + milliseconds(20), waited_us);
        CHECK(frame(4 + kAll + i) && begun == 5 + kAll + i);
        shared = waited_us > 8000 && waited_us < 20000;
    }
    CHECK(shared);

    // The program waits in front of the frame and asks until when the limit wants it. Its wait counts as the limit's.
    waited_us = 0;
    const auto due = beat::Clock::now() + milliseconds(500);
    beat::limited(beat::Clock::now() + milliseconds(2), due, waited_us);
    beat::present_begins(true);
    beat::swapped(begin);
    CHECK(beat::begins() != beat::kNoMoment && beat::begins() < due);
    // Our thread and the card need their time too: a frame begins no later than the longer one of them takes, no stop counted.
    for (int i = 0; i < 1024; ++i)
        beat::others_took(i == 100 ? 300.0 : i < 800 ? 90.0 : 100.0);
    CHECK(beat::begins() == due - std::chrono::microseconds(101500));
    for (int i = 0; i < 1024; ++i)
        beat::others_took(1.0);
    beat::others_took(0.0); // not known
    CHECK(beat::begins() > due - milliseconds(100));
    beat::limited(beat::Clock::now(), beat::Clock::now(), waited_us); // as if that moment had come
    CHECK(beat::present_returned(3.0) && waited_us >= 3000 && waited_us < 4000);

    // V-Sync with a driver that does not wait for the screen: no more pictures than it shows.
    CHECK(beat::limit(0) == 0 && beat::limit(90) == 90);
    CHECK(beat::set_screen_limit(95) == 90 && beat::limit(90) == 90 && beat::limit(94.9) == 95 && beat::limit(90) == 90);
    CHECK(beat::set_screen_limit(59.95) == 0);
    CHECK(beat::limit(0) == 59.95 && beat::limit(90) == 59.95 && beat::limit(30) == 30);
    // While the screen's limit is the one that counts, the program may push the clock. Never the player's own.
    static bool waits = false;
    beat::set_screen_push([](beat::Clock::time_point, beat::Clock::duration period, bool waiting) {
        waits = waiting;
        return period / 100;
    });
    const auto soon = beat::Clock::now() + std::chrono::seconds(9);
    CHECK(beat::limit(0) == 59.95 && beat::due(milliseconds(16), soon) == soon + beat::Clock::duration(milliseconds(16)) / 100 && waits);
    CHECK(beat::due(milliseconds(16), beat::Clock::now() - milliseconds(1)) != beat::kNoMoment && !waits);
    CHECK(beat::limit(59.8) == 59.95 && beat::due(milliseconds(16), soon) != soon); // nearly the same is the screen's
    CHECK(beat::limit(30) == 30 && beat::due(milliseconds(16), soon) == soon);
    CHECK(beat::set_screen_limit(0) == 30 && beat::limit(0) == 0);
    CHECK(beat::due(milliseconds(16), soon) == soon);
    beat::set_screen_push(nullptr);

    // With V-Sync the program may know when a swap is due, from the screen's beat. Then the limit has no wait of its own.
    static beat::Clock::time_point screen{};
    beat::set_screen([](beat::Clock::duration) { return screen; });
    const auto next = beat::Clock::now() + milliseconds(9);
    CHECK(beat::due(milliseconds(16), next) == next); // no Present around it
    beat::present_begins(true);
    CHECK(beat::due(milliseconds(16), next) == next); // it does not know
    screen = beat::Clock::now() + milliseconds(4);
    CHECK(beat::due(milliseconds(16), next) == screen);
    beat::limited(beat::Clock::now(), next + milliseconds(16), waited_us);
    beat::swapped(begin);
    CHECK(beat::begins() == beat::kNoMoment);
    CHECK(beat::present_returned());
    beat::set_screen(nullptr);
    beat::set({});
}

// A map that is not as it was built is seen, whatever its size, its name and its time say.
void test_whole_files()
{
    namespace fs = std::filesystem;
    using bf::reborn::level_whole, bf::reborn::note_level;
    std::error_code error;
    const fs::path folder = fs::path("whole-files-test") / u8"J\u00FCrgen" / "wake_island_frozen";
    fs::remove_all(folder, error);
    fs::create_directories(folder);
    const fs::path level = folder / "reduced-level-00.fbrb", terrain = folder / "terrain-00.fbrb";
    const auto put = [](const fs::path &file, const std::string &bytes) {
        std::ofstream(file, std::ios::binary | std::ios::trunc).write(bytes.data(), std::streamsize(bytes.size()));
    };
    std::string bytes(3 << 20, 'x'); // more than one read
    bytes.back() = 'y';
    CHECK(!note_level(level) && !level_whole(level)); // nothing there
    put(level, bytes), put(terrain, "the ice"), put(folder / "reduced-level-00.fbrb.stamp", "recipe 1");
    CHECK(!level_whole(level)); // of an older version, which wrote no note
    CHECK(note_level(level) && level_whole(level));
    // The last block, as zeros, at the old time.
    const auto time = fs::last_write_time(level);
    put(level, bytes.substr(0, bytes.size() - 4096) + std::string(4096, '\0'));
    fs::last_write_time(level, time);
    CHECK(!level_whole(level));
    put(level, bytes);
    CHECK(level_whole(level));
    put(terrain, "the sea");
    CHECK(!level_whole(level));
    fs::remove(terrain);
    CHECK(!level_whole(level));
    CHECK(note_level(level) && level_whole(level)); // a map without ground of its own
    put(folder / "reduced-level-00.fbrb.whole", std::string(60, '\0'));
    CHECK(!level_whole(level));
    put(terrain, "");
    CHECK(!note_level(level) && !fs::exists(folder / "reduced-level-00.fbrb.whole"));
}

void test_variable(const char *name, const char *value);

// A level of ours: made once, by one program at a time, and what happens when it cannot be made.
void test_level_making()
{
    namespace fs = std::filesystem;
    namespace making = bf::reborn::level_making;
    using namespace std::chrono_literals;
    std::error_code error;
    const fs::path root = fs::path("level-making-test") / u8"J\u00FCrgen", game = root / "game";
    fs::remove_all(root, error);
    const auto put = [](const fs::path &file, const std::string &bytes) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary | std::ios::trunc).write(bytes.data(), std::streamsize(bytes.size()));
    };
    const auto text = [](const fs::path &file) {
        std::ifstream in(file, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), {});
    };
    const std::string whole_game("FbRB\0\0\0\0", 8); // with no head to unpack: neither whole nor good for anything
    int made = 0, drawn = 0;
    std::string stands = "a level";
    const auto level_in = [&](const char *user) {
        making::Level level;
        level.archive = root / user / "cache/levels/wake_island_rush/reduced-level-00.fbrb";
        level.game = game;
        level.recipe = "rush 1";
        level.from = {"wake_island_s/reduced-level-00.fbrb"};
        level.ground = true;
        level.picture = root / user / "cache/extracted/minimap/wake_island_rush.png";
        // As lvl::WriteArchive does it: the disk, or the memory when the disk does not take it.
        const auto write = [](const fs::path &file, const std::string &bytes) {
            if (!making::memory_only())
                if (std::ofstream out(file, std::ios::binary | std::ios::trunc); out && out.write(bytes.data(), std::streamsize(bytes.size())) && out.flush())
                    return true;
            if (!making::serves())
                return false;
            making::keep(file, std::vector<std::uint8_t>(bytes.begin(), bytes.end()));
            return true;
        };
        level.make = [&made, &stands, level, write, put] {
            ++made;
            {
                const std::string there = "what stands there", more = "a picture " + std::to_string(made);
                making::Reads read(level.game / level.from[0]);
                read.entry("levels/wake_island_s.dbx", reinterpret_cast<const std::uint8_t *>(there.data()), there.size());
                read.entry("textures/a.res", reinterpret_cast<const std::uint8_t *>(more.data()), more.size());
            }
            making::part(making::Part::packing);
            put(level.picture, "a picture");
            return write(level.archive.parent_path() / "terrain-00.fbrb", "its ground") && write(level.archive, stands);
        };
        level.draw = [&drawn, level, put] { return ++drawn, put(level.picture, "a picture"), true; };
        return level;
    };
    put(game / "wake_island_s/reduced-level-00.fbrb", whole_game);
    const making::Level one = level_in("one"), two = level_in("two");
    const fs::path stamp = fs::path(one.archive).concat(".stamp");

    // Once, and not again in the next run.
    CHECK(!making::ready(one.archive) && making::sum_of(one.archive) == 0);
    CHECK(making::have(one) && making::have(one) && made == 1 && making::ready(one.archive) && fs::exists(stamp));
    const std::uint32_t sum = making::sum_of(one.archive);
    CHECK(sum != 0);
    making::testing::forget_all();
    CHECK(making::have(one) && made == 1 && making::sum_of(one.archive) == sum);
    // Cut, or with another byte in it, or another recipe, or another file of the game: made anew.
    const auto again = [&](const making::Level &level) {
        const int before = made;
        making::testing::forget_all();
        return making::have(level) && made == before + 1 && making::ready(level.archive);
    };
    fs::resize_file(one.archive, 3);
    CHECK(!making::ready(one.archive) && making::have(one) && made == 2 && text(one.archive) == stands); // in the same run too
    put(one.archive, "a lewel");
    CHECK(again(one) && making::sum_of(one.archive) == sum);
    fs::remove(one.archive.parent_path() / "terrain-00.fbrb");
    CHECK(again(one));
    making::Level other = level_in("one");
    other.recipe = "rush 2";
    CHECK(again(other) && making::sum_of(one.archive) != sum && again(one));
    fs::last_write_time(game / "wake_island_s/reduced-level-00.fbrb", fs::file_time_type::clock::now() - 24h);
    CHECK(again(one) && !again(one));
    // The picture alone.
    put(one.picture, "a scribble");
    making::testing::forget_all();
    int before = made;
    CHECK(making::have(one) && made == before && drawn == 1 && text(one.picture) == "a picture");

    // A file of the game that is broken is named, and the level is not tried again with it.
    making::testing::forget_all();
    making::Level bad = level_in("one");
    bad.recipe = "rush 3";
    int tried = 0;
    bad.make = [&tried]() -> bool { ++tried; throw std::runtime_error("an island's level could not be read"); };
    CHECK(!making::have(bad) && !making::have(bad) && tried == 1 && !making::ready(bad.archive) && !fs::exists(bad.archive) && !fs::exists(stamp));
    const making::Trouble trouble = making::trouble_of(bad.archive);
    CHECK(trouble.reason == making::Reason::game_file && trouble.file == bad.from[0] && trouble.said == "an island's level could not be read");
    CHECK(making::words(trouble) == "A file of your game is missing or damaged: wake_island_s/reduced-level-00.fbrb.");
    const making::Trouble there = making::unpacked(making::packed(trouble));
    CHECK(there.reason == trouble.reason && there.file == trouble.file && !making::unpacked("") && !making::unpacked("77 x"));
    put(game / "wake_island_s/reduced-level-00.fbrb", whole_game + "x"); // the player has put another one there
    CHECK(!making::have(bad) && tried == 2);
    CHECK(making::have(one) && !making::trouble_of(one.archive));
    bad.make = [&tried]() -> bool { ++tried; throw std::bad_alloc(); };
    bad.from.clear();
    making::testing::forget_all();
    CHECK(!making::have(bad) && making::trouble_of(bad.archive).reason == making::Reason::memory);

    // Another folder has it: a second name for the same file, or it is given to that folder.
    const auto lend_from = [&](const char *user) {
        const std::u8string folder = user ? (root / user / "cache/levels").u8string() : std::u8string();
        CHECK(rex::cvar::SetFlagByName("levels_from", std::string(folder.begin(), folder.end())));
    };
    making::testing::forget_all();
    CHECK(making::have(one));
    lend_from("one");
    before = made;
    CHECK(making::have(two) && made == before && making::sum_of(two.archive) == making::sum_of(one.archive));
    CHECK(fs::equivalent(one.archive, two.archive) && fs::hard_link_count(two.archive) == 2 && text(two.picture) == "a picture");
    CHECK(making::taken({root / "one/cache", root / "two/cache"}) < 400);
    fs::remove_all(root / "one/cache");
    fs::remove_all(root / "two/cache");
    CHECK(again(two) && fs::equivalent(one.archive, two.archive)); // made here, and there too
    before = made;
    lend_from(nullptr);
    making::testing::forget_all();
    CHECK(making::have(one) && made == before);

    // Two threads that want it at once, and then another program that makes it: nobody makes it twice.
    fs::remove_all(root / "one/cache");
    making::testing::forget_all();
    before = made;
    std::vector<std::thread> threads;
    std::atomic<int> had{0};
    for (int i = 0; i < 4; ++i)
        threads.emplace_back([&] { had += making::have(one); });
    for (std::thread &thread : threads)
        thread.join();
    CHECK(had == 4 && made == before + 1);
    const std::string files[] = {text(one.archive), text(one.archive.parent_path() / "terrain-00.fbrb"), text(fs::path(one.archive).concat(".whole")), text(stamp)};
    fs::remove_all(root / "one/cache");
    fs::create_directories(one.archive.parent_path());
    making::testing::forget_all();
    CHECK(!making::made_elsewhere(root / "one/cache/levels", "wake_island_rush"));
    const fs::path lock = one.archive.parent_path() / "making";
#if defined(_WIN32)
    const HANDLE held = CreateFileW(lock.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    DWORD done = 0;
    WriteFile(held, "2\n", 2, &done, nullptr);
#else
    const int held = open(lock.c_str(), O_RDWR | O_CREAT, 0644);
    CHECK(held >= 0 && flock(held, LOCK_EX | LOCK_NB) == 0 && write(held, "2\n", 2) == 2);
#endif
    CHECK(making::made_elsewhere(root / "one/cache/levels", "wake_island_rush") == making::Part::drawing);
    before = made;
    std::thread waits([&] { had = making::have(one); });
    for (int i = 0; i < 100 && !making::now().elsewhere; ++i)
        std::this_thread::sleep_for(20ms);
    std::this_thread::sleep_for(100ms);
    const making::Making now = making::now();
    CHECK(now.elsewhere && now.awaited && now.folder == "wake_island_rush" && now.part == making::Part::drawing);
    put(one.picture, "a picture"), put(one.archive, files[0]), put(one.archive.parent_path() / "terrain-00.fbrb", files[1]);
    put(fs::path(one.archive).concat(".whole"), files[2]), put(stamp, files[3]);
#if defined(_WIN32)
    CloseHandle(held);
#else
    close(held);
#endif
    waits.join();
    CHECK(had == 1 && made == before && making::now().folder.empty());

    // A disk that is full: a program that cannot give the level to the game out of its memory says so, and the others play.
    fs::remove_all(root / "one/cache");
    making::testing::forget_all();
    making::testing::room = 100 << 20;
    {
        std::thread later([&] {
            const making::Quiet quiet(true);
            CHECK(!making::have(one) && !making::trouble_of(one.archive)); // nobody waits: it is left for later
        });
        later.join();
    }
    making::can_serve();
    before = made;
    CHECK(making::have(one) && making::have(one) && made == before + 1 && making::ready(one.archive) && making::disk() == making::Disk::full);
    CHECK(!fs::exists(one.archive) && !fs::exists(stamp) && making::kept(one.archive) && making::kept(one.archive)->size() == stands.size());
    CHECK(bf::reborn::LargeReads(one.archive).size() == stands.size());
    making::testing::room.reset();
    // A file where the folder should be: nothing can be made there, and the level is played all the same.
    fs::remove_all(root / "one/cache");
    put(root / "one/cache/levels/wake_island_rush", "a file");
    making::testing::forget_all();
    CHECK(making::have(one) && making::disk() == making::Disk::refuses && making::kept(one.archive));
    // And a folder in the level's place.
    fs::remove_all(root / "one/cache");
    fs::create_directories(one.archive / "a folder");
    making::testing::forget_all();
    CHECK(making::have(one) && making::disk() == making::Disk::refuses && making::kept(one.archive) && !making::kept(one.archive.parent_path() / "terrain-00.fbrb"));
    fs::remove_all(root / "one/cache");
    CHECK(!making::ready(one.archive) || making::kept(one.archive));

    // What a program left that ended in the middle, and a level that nobody knows any more. What is not ours stays.
    making::testing::forget_all();
    CHECK(making::have(one) && making::disk() == making::Disk::good);
    const fs::path levels = root / "one/cache/levels", left = levels / "wake_island_rush/reduced-level-00.fbrb.77.0.tmp", fresh = levels / "wake_island_rush/terrain-00.fbrb.78.0.tmp";
    put(left, "half"), put(fresh, "half"), put(levels / "old_rush/reduced-level-00.fbrb", "old"), put(levels / "old_rush/reduced-level-00.fbrb.stamp", "recipe 3");
    put(levels / "older_rush/reduced-level-00.fbrb", "old"), put(levels / "older_rush/my notes.txt", "mine"), put(levels / "custom_mine/reduced-level-00.fbrb", "a map");
    put(root / "one/cache/extracted/minimap/a.png.5.0.tmp", "half");
    for (const fs::path &file : {left, root / "one/cache/extracted/minimap/a.png.5.0.tmp"})
        fs::last_write_time(file, fs::file_time_type::clock::now() - 11min);
    making::clean(root / "one/cache", [](const std::string &folder) { return folder == "wake_island_rush" || folder.starts_with("custom_"); });
    CHECK(!fs::exists(left) && fs::exists(fresh) && !fs::exists(root / "one/cache/extracted/minimap/a.png.5.0.tmp"));
    CHECK(!fs::exists(levels / "old_rush") && !fs::exists(levels / "older_rush/reduced-level-00.fbrb") && fs::exists(levels / "older_rush/my notes.txt"));
    CHECK(fs::exists(levels / "custom_mine/reduced-level-00.fbrb") && fs::exists(one.archive));
    making::clear({root / "one/cache"}, "wake_island_rush");
    CHECK(fs::exists(one.archive) && !fs::exists(levels / "custom_mine/reduced-level-00.fbrb"));
    making::clear({root / "one/cache"}, "");
    CHECK(!fs::exists(one.archive) && !fs::exists(stamp) && making::taken({root / "one/cache"}) == 0);
    making::testing::forget_all();

    // Into its place, though somebody looks at the old one just then.
    const fs::path place = root / "place.txt";
    put(place, "old"), put(root / "place.new", "new");
#if defined(_WIN32)
    const HANDLE reader = CreateFileW(place.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    std::thread closes([&] { std::this_thread::sleep_for(150ms), CloseHandle(reader); });
#endif
    CHECK(bf::reborn::put_in_place(root / "place.new", place, error) && !error && text(place) == "new");
#if defined(_WIN32)
    closes.join();
#endif
    CHECK(!bf::reborn::put_in_place(root / "nothing.new", place, error) && error && text(place) == "new");
}

// A match that this PC hosts beside a VPN which lets nothing pass inside the PC but 127.0.0.1.
void test_match_address()
{
    using bf::reborn::match_address;
#if defined(_WIN32)
    WSADATA data;
    CHECK(WSAStartup(MAKEWORD(2, 2), &data) == 0); // in the program it is done long before
#endif
    CHECK(bf::reborn::datagram_comes_back(0x7F000001));
    CHECK(bf::reborn::datagram_comes_back(0x7F00000B)); // Windows and Linux have all of 127.x
    CHECK(!bf::reborn::datagram_comes_back(0xC0000201)); // 192.0.2.1, an address that no PC has
    CHECK(match_address("127.0.0.11").address == "127.0.0.11" && match_address("127.0.0.11").shift == 0);
    static int asked = 0;
    bf::reborn::testing::comes_back = [](std::uint32_t address) { return ++asked, address == 0x7F000001; };
    const auto beside = match_address("127.0.0.11");
    CHECK(beside.address == "127.0.0.1" && beside.shift == 0 && asked == 2);
    // Port 1003 is held, on Linux 31003: the next block.
#if defined(_WIN32)
    const SOCKET other = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    const std::uint16_t held = 1003;
#else
    const int other = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    const std::uint16_t held = 31003;
#endif
    sockaddr_in at{};
    at.sin_family = AF_INET, at.sin_port = htons(held), at.sin_addr.s_addr = htonl(0x7F000001);
    CHECK(bind(other, reinterpret_cast<const sockaddr *>(&at), sizeof(at)) == 0);
    const auto next = match_address("127.0.0.11");
    CHECK(next.address == "127.0.0.1" && next.shift == 31024);
#if defined(_WIN32)
    closesocket(other);
#else
    close(other);
#endif
    test_variable("BF_MATCH_ADDRESS", "127.0.0.11"); // the way back
    CHECK(match_address("127.0.0.51").address == "127.0.0.11");
    test_variable("BF_MATCH_ADDRESS", "");
    // Not even 127.0.0.1 answers, then nothing is won by it.
    bf::reborn::testing::comes_back = [](std::uint32_t) { return false; };
    CHECK(match_address("127.0.0.11").address == "127.0.0.11");
    bf::reborn::testing::comes_back = bf::reborn::datagram_comes_back;
}

// A player whose settings are full of zeros is not a new one: the copy of the start before counts.
void test_player_file_copy()
{
    namespace fs = std::filesystem;
    using bf::reborn::PlayerFile, bf::reborn::read_player_file;
    std::error_code error;
    const fs::path folder = fs::path("player-copy-test") / u8"J\u00FCrgen";
    fs::remove_all(folder, error);
    fs::create_directories(folder);
    // Each name is another start: the copy is made once in a run.
    const auto put = [&](const char *name, const std::string &bytes) {
        std::ofstream(folder / name, std::ios::binary | std::ios::trunc).write(bytes.data(), std::streamsize(bytes.size()));
    };
    const auto has = [&](const char *name) {
        std::ifstream in(folder / name, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto done = [] { return bf::reborn::finish_player_files(std::chrono::seconds(20)); };
    const std::string first = "name = GunnerTiger69\r\ncode = 1234\r\n", second = "name = Soldier1000\r\ncode = 5678\r\n";
    std::string text;
    put("a.txt", first);
    CHECK(read_player_file(folder / "a.txt", text) == PlayerFile::read && text == first && done());
    CHECK(has("a.txt.before") == first);
    put("a.txt", second); // changed in the same run: the copy stays what the start found
    CHECK(read_player_file(folder / "a.txt", text) == PlayerFile::read && text == second && done());
    CHECK(has("a.txt.before") == first);
    for (const std::string &broken : {std::string(400, '\0'), std::string(), first.substr(0, 9) + std::string(100, '\0')})
    {
        put("a.txt", broken);
        CHECK(read_player_file(folder / "a.txt", text) == PlayerFile::read && text == first);
        CHECK(done() && has("a.txt") == first && has("a.txt.before") == first);
    }
    // Nothing to go back to, or no better one: as it was.
    put("b.txt", std::string(40, '\0'));
    CHECK(read_player_file(folder / "b.txt", text) == PlayerFile::read && text == std::string(40, '\0'));
    put("b.txt.before", std::string(40, '\0'));
    CHECK(read_player_file(folder / "b.txt", text) == PlayerFile::read && text == std::string(40, '\0'));
    // Who takes the file away wants a new one.
    fs::remove(folder / "a.txt");
    CHECK(read_player_file(folder / "a.txt", text) == PlayerFile::missing && text.empty());
}

// What was not on the disk when the PC went off is made again. Nothing else goes, whatever the clock says.
std::atomic<bool> g_cache_busy{false};
void test_cache_keeper()
{
    namespace fs = std::filesystem;
    namespace testing = bf::reborn::testing;
    using bf::reborn::keep_cache;
    std::error_code error;
    const fs::path cache = fs::path("cache-keeper-test") / u8"J\u00FCrgen \u0414\u043C\u0438\u0442\u0440\u0438\u0439";
    fs::remove_all(cache, error);
    fs::create_directories(cache);
    const auto put = [&](const char8_t *name, std::string_view text) {
        fs::create_directories((cache / name).parent_path());
        std::ofstream(cache / name, std::ios::binary | std::ios::trunc) << text;
    };
    const auto there = [&](const char8_t *name) { return fs::exists(cache / name); };
    const auto start = [&](const char *pc) {
        testing::pc_start = pc;
        keep_cache(cache, [] { return g_cache_busy.load(); });
        return testing::taken_away();
    };
    testing::fall_with_cache(); // the app of a test above kept its own
    // An earlier version's cache is taken as it is.
    put(u8"bf_font_normal_large.bin", "old");
    CHECK(start("7 1000") == 0 && there(u8"bf_font_normal_large.bin"));
    CHECK(testing::look_at_cache()); // its thread has written its first note
    put(u8"extracted/menu/logo.png", "a picture");
    put(u8"extracted/menu/ready.txt", "it is there");
    put(u8"driver/GLCache/index.bin", "the driver's");
    std::vector<fs::path> on_disk;
    testing::on_disk = &on_disk;
    CHECK(testing::look_at_cache());
    testing::on_disk = nullptr;
    // The picture, its mark, and the note, but nothing that was there before and nothing of the driver's.
    CHECK(std::count(on_disk.begin(), on_disk.end(), cache / "extracted" / "menu" / "logo.png") == 1);
    CHECK(std::count(on_disk.begin(), on_disk.end(), cache / "extracted" / "menu" / "ready.txt") == 1);
    CHECK(on_disk.size() == 3);
    put(u8"bf_font_normal_small.bin", "a font");
    testing::fall_with_cache();
    // The same start of the PC: the system has written the font meanwhile. The clock was set right by a minute.
    CHECK(start("7 1060") == 0 && there(u8"bf_font_normal_small.bin"));
    testing::fall_with_cache();
    // The PC went off before anybody looked again.
    CHECK(start("8 5000") == 1 && !there(u8"bf_font_normal_small.bin"));
    CHECK(there(u8"bf_font_normal_large.bin") && there(u8"extracted/menu/logo.png") && there(u8"extracted/menu/ready.txt"));
    CHECK(there(u8"driver/GLCache/index.bin"));
    // A run that came to its end left nothing open.
    put(u8"bf_font_normal_small.bin", "a font");
    bf::reborn::leave_cache(std::chrono::seconds(20));
    CHECK(start("9 9000") == 0 && there(u8"bf_font_normal_small.bin"));
    // Known by its name is not enough, and an old time does not help: the clock was set back.
    put(u8"bf_font_normal_small.bin", "a fond");
    fs::last_write_time(cache / "bf_font_normal_small.bin", fs::last_write_time(cache / "bf_font_normal_large.bin") - std::chrono::hours(24 * 365));
    put(u8"bf_font_list_item.bin", "made tomorrow");
    fs::last_write_time(cache / "bf_font_list_item.bin", fs::last_write_time(cache / "bf_font_normal_large.bin") + std::chrono::hours(24 * 365));
    testing::fall_with_cache();
    CHECK(start("10 100") == 2 && !there(u8"bf_font_normal_small.bin") && !there(u8"bf_font_list_item.bin") && there(u8"bf_font_normal_large.bin"));
    // No look while a map loads.
    g_cache_busy = true;
    put(u8"bf_font_normal_small.bin", "a font");
    CHECK(!testing::look_at_cache(std::chrono::milliseconds(100)));
    g_cache_busy = false;
    CHECK(testing::look_at_cache());
#if defined(_WIN32)
    // Another program holds a file, so what is younger does not count either: its mark could stand alone.
    put(u8"extracted/sounds/tick.wav", "a picture");
    fs::last_write_time(cache / "extracted/sounds/tick.wav", fs::last_write_time(cache / "bf_font_normal_small.bin") + std::chrono::seconds(1));
    put(u8"extracted/sounds/back.wav", "it is there");
    fs::last_write_time(cache / "extracted/sounds/back.wav", fs::last_write_time(cache / "bf_font_normal_small.bin") + std::chrono::seconds(2));
    const HANDLE held = CreateFileW((cache / "extracted/sounds/tick.wav").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, 0, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    CHECK(!testing::look_at_cache());
    CloseHandle(held);
    testing::fall_with_cache();
    CHECK(start("11 100") == 2 && !there(u8"extracted/sounds/tick.wav") && !there(u8"extracted/sounds/back.wav"));
    // A file that nobody may write to stops nothing.
    put(u8"christmas/holiday_mayhem-9.wav", "read only");
    SetFileAttributesW((cache / "christmas/holiday_mayhem-9.wav").c_str(), FILE_ATTRIBUTE_READONLY);
    CHECK(testing::look_at_cache());
    SetFileAttributesW((cache / "christmas/holiday_mayhem-9.wav").c_str(), FILE_ATTRIBUTE_NORMAL);
#endif
    testing::fall_with_cache();
    // A note that cannot be read knows nothing.
    std::ofstream(cache / "bf1943-on-disk.txt", std::ios::binary | std::ios::trunc) << std::string(100, '\0');
    CHECK(start("12 100") >= 4 && !there(u8"bf_font_normal_large.bin") && there(u8"driver/GLCache/index.bin"));
    bf::reborn::leave_cache(std::chrono::seconds(20));
    testing::pc_start.clear();
    CHECK(testing::same_pc_start("311 1000", "311 1100") && !testing::same_pc_start("311 1000", "311 1200"));
    CHECK(!testing::same_pc_start("311 1000", "312 1000") && !testing::same_pc_start("", ""));
    CHECK(testing::same_pc_start("0c5d-11", "0c5d-11") && !testing::same_pc_start("0c5d-11", "0c5d-12"));
    CHECK(testing::same_pc_start(testing::this_pc_start(), testing::this_pc_start()));
}

// The words about a broken game: only the archives' own checksums bring them, and only when something is wrong already.
void test_game_files()
{
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path game = fs::path("game-files-test") / u8"J\u00FCrgen" / "game", archives = game / "dist" / "xenon";
    fs::remove_all(game, error);
    const auto put = [](const fs::path &file, const std::string &text) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
    };
    // A gzip member with its data as it is: one block, not packed.
    const auto gzip = [](const std::string &text) {
        const auto word = [](unsigned long value, int bytes) {
            std::string out;
            for (int i = 0; i < bytes; ++i)
                out += static_cast<char>(value >> i * 8 & 0xFF);
            return out;
        };
        return std::string("\x1F\x8B\x08\0\0\0\0\0\0\3\1", 11) + word(text.size(), 2) + word(~text.size(), 2) + text +
               word(mz_crc32(0, reinterpret_cast<const unsigned char *>(text.data()), text.size()), 4) + word(text.size(), 4);
    };
    const auto archive = [&](const std::string &head, const std::string &rest) {
        const std::string packed = gzip(head) + std::string(3, '\0'); // two of the game's have zeros there
        return std::string("FbRB\0\0", 6) + static_cast<char>(packed.size() >> 8) + static_cast<char>(packed.size() & 0xFF) +
               packed + rest;
    };
    const std::string text(3000, 'x'), good = archive("the head", gzip(text)), plain = archive("the head", text);
    const auto broken = [&] { return bf::reborn::broken_game_file(game); };
    CHECK(broken().empty()); // no game at all: not a broken one
    put(archives / "a-00.fbrb", good);
    put(archives / "async/plain-00.fbrb", plain);
    put(archives / "levels/wake_island_s/level-00.fbrb", good);
    put(archives / "notes.txt", "not an archive");
    CHECK(broken().empty());
    const auto with = [&](const std::string &bytes) {
        put(archives / "levels/wake_island_s/level-00.fbrb", bytes);
        return broken() == "dist/xenon/levels/wake_island_s/level-00.fbrb";
    };
    std::string one = good;
    one[good.size() - 1000] ^= 1; // unpacks as before, and only the checksum knows
    CHECK(with(one));
    CHECK(with(std::string(good.size(), '\0')));
    CHECK(with(good.substr(0, 1500) + std::string(good.size() - 1500, '\0')));
    CHECK(with(good.substr(0, 1500)));
    CHECK(with(""));
    one = plain;
    one[8 + 15] ^= 1;
    CHECK(with(one)); // the head of one whose rest has no checksum
    CHECK(bf::reborn::broken_game_file(game, [] { return true; }).empty());
    CHECK(!with(good));

    // A picture each 2 s, or a file, and a load that goes on for minutes: nothing stands.
    using namespace std::chrono_literals;
    bf::reborn::testing::GameStands stands;
    std::chrono::milliseconds now = 0ms;
    std::uint32_t pictures = 0, files = 0, makings = 0;
    const auto for_20_s = [&](bool draws, bool opens, bool loads, bool makes = false) {
        bool stood = false;
        for (int i = 0; i < 10; ++i)
            stood |= stands.ask(now += 2s, pictures += draws, files += opens, loads, makings += makes);
        return stood;
    };
    CHECK(!for_20_s(false, false, false) && !for_20_s(false, false, false)); // Home: the game was not started
    CHECK(!for_20_s(false, false, false, true) && !for_20_s(false, false, false) && !for_20_s(false, false, false)); // nor by a map that is made there
    CHECK(!for_20_s(false, true, false));                                    // it reads and has no picture yet
    CHECK(!for_20_s(true, true, true) && !for_20_s(true, false, false) && !for_20_s(true, false, false)); // it plays
    CHECK(!for_20_s(true, true, true) && !for_20_s(false, true, true) && !for_20_s(false, true, true));   // a slow disk
    CHECK(!for_20_s(true, false, true, true) && !for_20_s(true, false, true, true)); // a load that waits for a map that is made
    CHECK(for_20_s(true, false, true)); // the loading picture moves on, and nothing comes from the disk
    CHECK(!for_20_s(true, true, false) && for_20_s(false, false, false)); // no picture and no file
}

// What a version without the keeper left in the cache is made anew once, and nothing is lost by it.
void test_old_cache()
{
    namespace fs = std::filesystem;
    namespace testing = bf::reborn::testing;
    std::error_code error;
    const fs::path folder = fs::path("old-cache-test") / u8"J\u00FCrgen", game = folder / "game";
    fs::remove_all(folder, error);
    const std::string png = std::string("\x89PNG") + std::string(50, 'x') + "IEND" + "\xAE\x42\x60\x82";
    const char *const kAtStart[] = {"bf_font_normal_small.bin", "extracted/menu/logo.png", "extracted/menu/ready.txt",
                                    "extracted/sounds/back.wav", "extracted/music/menu.wav"};
    const char *const kStay[] = {"renderer/5841097E.pipelines", "projects/sms-launcher.img", "news/pic_0123456789abcdef.img",
                                 "progression/x.bin", "pictures.txt", "maps/1.bfmap", "levels/custom_1/map.fbrb",
                                 "driver/index.bin", "notes.txt", "extracted/menu/holiday.png", "extracted/mine.txt"};
    const auto put = [](const fs::path &file, std::string_view text) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
    };
    const auto text = [](const fs::path &file) {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto old_cache = [&](const char *name) {
        const fs::path cache = folder / name;
        for (const char *const one : kAtStart)
            put(cache / one, "old");
        for (const char *const one : kStay)
            put(cache / one, "old");
        put(cache / "christmas/holiday_mayhem-5.wav", "old");
        put(cache / "extracted/achievements/1.png", png);
        put(cache / "extracted/achievements/2.png", std::string(100, '\0'));
        put(cache / "extracted/achievements/3.png", png.substr(0, 40) + std::string(30, '\0'));
        return cache;
    };
    const auto start = [&](const fs::path &cache) {
        testing::fall_with_cache();
        bf::reborn::keep_cache(cache, nullptr);
        CHECK(testing::look_at_cache()); // its thread has written its first note
        bf::reborn::renew_cache(game);
    };
    const auto is = [&](const fs::path &cache, const auto &list, std::string_view what) {
        return std::ranges::all_of(list, [&](const char *one) { return text(cache / one) == what; });
    };
    testing::pc_start = "1 1000";
    const fs::path cache = old_cache("a"), before = cache / "bf1943-before";
    // No game, one whose files cannot be read, no room: the old ones stay, and the next start asks again.
    start(cache);
    put(game / "default.xex", "XEX2 and more");
    put(game / "dist/xenon/build_overlay-00.fbrb", "FbRB and more");
    put(game / "dist/xenon/menu/main/mainmenu-00.fbrb", std::string(100, '\0'));
    start(cache);
    put(game / "dist/xenon/menu/main/mainmenu-00.fbrb", "FbRB and more");
    testing::cache_room = 200'000'000;
    start(cache);
    testing::cache_room = 0;
    bf::reborn::cache_renewed(); // nothing is aside
    CHECK(is(cache, kAtStart, "old") && text(cache / "christmas/holiday_mayhem-5.wav") == "old" && !fs::exists(before));
    CHECK(fs::exists(cache / "extracted/achievements/2.png"));
    start(cache);
    CHECK(is(before, kAtStart, "old") && is(cache, kAtStart, "") && is(cache, kStay, "old"));
    CHECK(!fs::exists(cache / "christmas/holiday_mayhem-5.wav") && text(cache / "extracted/achievements/1.png") == png);
    CHECK(!fs::exists(cache / "extracted/achievements/2.png") && !fs::exists(cache / "extracted/achievements/3.png"));
    // The PC of a person who closes the game before all is made: two are new, the next start has the turn once more.
    put(cache / kAtStart[0], "new");
    put(cache / kAtStart[1], "new");
    put(before / "mine.txt", "somebody's");
    testing::fall_with_cache();
    bf::reborn::keep_cache(cache, nullptr);
    CHECK(text(cache / kAtStart[0]) == "new" && text(cache / kAtStart[1]) == "new" && text(cache / kAtStart[2]) == "old");
    CHECK(text(before / "mine.txt") == "somebody's");
    CHECK(testing::look_at_cache());
    bf::reborn::renew_cache(game);
    CHECK(is(cache, kAtStart, "") && text(before / kAtStart[0]) == "new" && text(before / kAtStart[4]) == "old");
    // One cannot be made, for its archive is broken: the old one comes back in the same start. And that was the turn.
    for (int i = 0; i < 4; ++i)
        put(cache / kAtStart[i], "newer");
    bf::reborn::cache_renewed();
    CHECK(is(cache, std::span(kAtStart).first(4), "newer") && text(cache / kAtStart[4]) == "old");
    CHECK(!fs::exists(before / "extracted") && !fs::exists(before / kAtStart[0]) && is(cache, kStay, "old"));
    CHECK(testing::look_at_cache());
    start(cache);
    CHECK(is(cache, std::span(kAtStart).first(4), "newer") && text(cache / kAtStart[4]) == "old");
    CHECK(bf::reborn::program_fell()); // the start before had no end
    // Somebody may have ended it from outside. Only a report of its own, younger than its last note, says that it crashed.
    const fs::path reports = folder / "crashes";
    CHECK(!bf::reborn::program_crashed(reports));
    put(reports / "crash-20261226-131612.txt", "older");
    const auto noted = fs::last_write_time(cache / "bf1943-on-disk.txt");
    fs::last_write_time(reports / "crash-20261226-131612.txt", noted - std::chrono::hours(1));
    start(cache);
    CHECK(bf::reborn::program_fell() && !bf::reborn::program_crashed(reports));
    put(reports / "hang-20261226-141612.txt", "not a crash");
    put(reports / "crash-20261226-141612.dmp", "not the report");
    start(cache);
    CHECK(!bf::reborn::program_crashed(reports));
    put(reports / "crash-20261226-141612.txt", "of the run before");
    start(cache);
    CHECK(bf::reborn::program_crashed(reports));
    // The turn is over also when nothing changed after it but the note's word.
    fs::remove_all(folder / "b", error);
    const fs::path second = folder / "b";
    put(second / kAtStart[3], "old");
    start(second);
    CHECK(!fs::exists(second / kAtStart[3]));
    bf::reborn::cache_renewed();
    bf::reborn::leave_cache(std::chrono::seconds(20));
    start(second);
    CHECK(text(second / kAtStart[3]) == "old");
    CHECK(!bf::reborn::program_fell());
    // A new player has nothing old, and what the first start makes is not old at the second.
    const fs::path empty = folder / "c";
    start(empty);
    CHECK(!bf::reborn::program_fell());
    put(empty / kAtStart[0], "new");
    testing::fall_with_cache();
    start(empty);
    CHECK(text(empty / kAtStart[0]) == "new" && !fs::exists(empty / "bf1943-before"));
    // Files that came whole from another cache of this version: with a note they stay as they are.
    const fs::path lent = old_cache("lent");
    bf::reborn::note_lent_cache(lent);
    start(lent);
    CHECK(is(lent, kAtStart, "old") && is(lent, kStay, "old") && !fs::exists(lent / "bf1943-before"));
    CHECK(bf::reborn::keepers_own("bf1943-on-disk.txt") && !bf::reborn::keepers_own("extracted"));
    testing::fall_with_cache();
    testing::pc_start.clear();
}

// Whatever is not on the list stays, wherever it lies and however broken the note is, and it is not even brought to the
// disk: the cache's folder is a setting, and people lay files anywhere.
void test_cache_strangers()
{
    namespace fs = std::filesystem;
    namespace testing = bf::reborn::testing;
    using bf::reborn::cache_kind;
    std::error_code error;
    const fs::path cache = fs::path("cache-strangers-test") / u8"J\u00FCrgen";
    fs::remove_all(cache, error);
    const auto put = [&](const fs::path &name) {
        fs::create_directories((cache / name).parent_path());
        std::ofstream(cache / name, std::ios::binary | std::ios::trunc) << name.generic_string();
    };
    const char *const kOurs[] = {"bf_font_headnumbers.bin", "extracted/menu/ready.txt", "extracted/menu/award_pq2.png",
                                 "extracted/achievements/12.png", "news/pic_0123456789abcdef.img", "projects/sms-launcher.src"};
    // Beside ours in the root and in each folder, with names that are nearly ours, and what looks after itself.
    const char *const kOthers[] = {
        "notes.txt", "bf_font_mine.bin", "bf_font_headnumbers.bin.old", "Bf_font_headnumbers.bin", "extracted/holiday.jpg",
        "extracted/menu/holiday.png", "extracted/menu/award_pqx.png", "extracted/menu/rank_.png", "extracted/achievements/12a.png",
        "news/pic_0123456789abcde.img", "news/pic_0123456789abcdef0.img", "projects/disk.img", "christmas/holiday_mayhem.wav",
        "extracted/menu/mine/logo.png", "extracted/logo.png", "music/menu.wav"};
    const char *const kThemselves[] = {"pictures.txt", "shaders-version.txt", "news/feed.json", "renderer/5841097E.pipelines",
                                       "maps/mine-0123456789abcdef.bfmap", "levels/custom_mine/reduced-level-00.fbrb",
                                       "progression/a.dbx", "driver/index.bin", "news/webview2/Default/Cookies"};
    for (const char *const one : kOurs)
        CHECK(cache_kind(one) && !cache_kind(one)->again.empty() && !cache_kind(one)->what.empty());
    for (const char *const one : kOthers)
        CHECK(!cache_kind(one));
    for (const char *const one : kThemselves)
        CHECK(!cache_kind(one) || cache_kind(one)->again.empty());
    const auto all = [&](const auto &list, bool there) {
        return std::ranges::all_of(list, [&](const char *one) {
            std::ifstream in(cache / one, std::ios::binary);
            return there ? std::string(std::istreambuf_iterator<char>(in), {}) == one : !fs::exists(cache / one);
        });
    };
    const auto put_all = [&] {
        for (const std::span<const char *const> list : {std::span<const char *const>(kOurs), std::span<const char *const>(kOthers),
                                                        std::span<const char *const>(kThemselves)})
            for (const char *const one : list)
                if (std::string_view(one) != "Bf_font_headnumbers.bin") // the same file as ours on Windows
                    put(one);
    };
    const auto others = std::span(kOthers).first(3);
    testing::fall_with_cache();
    // The keeper has seen the empty folder. Then everything comes, and the PC goes off.
    testing::pc_start = "1 1000";
    bf::reborn::keep_cache(cache, nullptr);
    CHECK(testing::look_at_cache());
    testing::fall_with_cache();
    put_all();
    // Names that are no text: half a letter on Windows, any bytes on Linux.
#if defined(_WIN32)
    const fs::path odd = cache / L"\xD83D.bin", old_note = cache / "on-disk.txt";
#else
    const fs::path odd = cache / "\xFF\xFE.bin", old_note = cache / "on-disk.txt";
#endif
    std::ofstream(odd) << "odd";
    std::ofstream(old_note) << "a list of somebody's";
    CHECK(fs::exists(odd));
    testing::pc_start = "2 9000";
    bf::reborn::keep_cache(cache, nullptr);
    CHECK(testing::taken_away() == std::size(kOurs) && all(kOurs, false));
    CHECK(all(others, true) && all(std::span(kOthers).subspan(4), true) && all(kThemselves, true));
    // Those in the folders that it looks into: 5 in the root, 3 of the menu, 1 of the achievements, 2 of the news, and one
    // each of the projects and Christmas.
    CHECK(testing::left_alone() == 13);
    CHECK(fs::exists(odd) && fs::file_size(old_note) == 20);
    // Nothing of them goes to the disk or into the note.
    CHECK(testing::look_at_cache()); // its thread has written its first note
    put(kOurs[0]);
    std::vector<fs::path> on_disk;
    testing::on_disk = &on_disk;
    CHECK(testing::look_at_cache());
    testing::on_disk = nullptr;
    CHECK(on_disk.size() == 2 && std::count(on_disk.begin(), on_disk.end(), cache / kOurs[0]) == 1);
    testing::fall_with_cache();
    // A note that cannot be read: the worst case for ours, and still nothing of the others'.
    put_all();
    std::ofstream(cache / "bf1943-on-disk.txt", std::ios::binary | std::ios::trunc) << std::string(100, '\0');
    bf::reborn::keep_cache(cache, nullptr);
    CHECK(testing::taken_away() == std::size(kOurs) && all(std::span(kOthers).subspan(4), true) && all(kThemselves, true));
    testing::fall_with_cache();
    // The shaders' store stays whatever the note says, but not when it begins with zeros.
    const fs::path store = cache / "renderer" / "5841097E.pipelines";
    std::ofstream(store, std::ios::binary | std::ios::trunc) << "XESV" << std::string(100, '\0');
    bf::reborn::keep_cache(cache, nullptr);
    CHECK(fs::file_size(store) == 104);
    testing::fall_with_cache();
    std::ofstream(store, std::ios::binary | std::ios::trunc) << std::string(16, '\0');
    bf::reborn::keep_cache(cache, nullptr);
    CHECK(!fs::exists(store) && all(std::span(kOthers).subspan(4), true));
    testing::fall_with_cache();
    // The setting points at a folder full of other things, and so does everything in it that has a name of our folders.
    const fs::path full = fs::path("cache-strangers-test") / "documents";
    std::vector<fs::path> theirs;
    for (const char *const folder : {"", "projects", "projects/game", "news", "christmas", "extracted", "tutorial", "photos/2026"})
        for (const char *const name : {"a.png", "letter.txt", "disk.img", "song.wav", "logo.png", "index.html"})
            theirs.push_back(full / folder / name);
    for (const fs::path &one : theirs)
    {
        fs::create_directories(one.parent_path());
        std::ofstream(one, std::ios::binary) << one.generic_string();
    }
    testing::pc_start = "3 1000";
    bf::reborn::keep_cache(full, nullptr);
    CHECK(testing::look_at_cache());
    testing::fall_with_cache();
    for (const fs::path &one : theirs) // written to since, so nothing of it would match a note
        std::ofstream(one, std::ios::binary | std::ios::app) << "more";
    testing::pc_start = "4 9000";
    bf::reborn::keep_cache(full, nullptr);
    CHECK(testing::taken_away() == 0);
    std::size_t files = 0;
    for (const fs::path &one : theirs)
    {
        std::ifstream in(one, std::ios::binary);
        files += std::string(std::istreambuf_iterator<char>(in), {}) == one.generic_string() + "more";
    }
    CHECK(files == theirs.size());
    testing::fall_with_cache();
    testing::pc_start.clear();
}

// A player's file is whole or as it was, whatever the disk and other programs do.
void test_player_file()
{
    namespace fs = std::filesystem;
    using bf::reborn::PlayerFile;
    std::error_code error;
    const fs::path folder = fs::path("player-file-test") / u8"J\u00FCrgen \u0414\u043C\u0438\u0442\u0440\u0438\u0439";
    fs::remove_all(folder, error);
    fs::create_directories(folder);
    const fs::path file = folder / "settings.txt";
    const auto on_disk = [&] {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
#if defined(_WIN32)
    const std::string kFileText = "name = GunnerTiger69\r\ncode = 1234\r\n";
#else
    const std::string kFileText = "name = GunnerTiger69\ncode = 1234\n";
#endif
    std::string text;
    CHECK(bf::reborn::read_player_file(file, text) == PlayerFile::missing && text.empty());
    CHECK(bf::reborn::write_player_file(file, "name = GunnerTiger69\ncode = 1234\n"));
    CHECK(on_disk() == (kFileText));
    CHECK(bf::reborn::read_player_file(file, text) == PlayerFile::read && text == on_disk());
    CHECK(bf::reborn::finish_player_files(std::chrono::seconds(20))); // the copy, settings.txt.before

    // A full disk: what was there stays, and nothing else is left behind.
    const std::string before = on_disk();
    for (const std::size_t room : {0, 5, 30})
    {
        bf::reborn::testing::disk_room = room;
        CHECK(!bf::reborn::write_player_file(file, "name = Soldier1000\ncode = 5678\n"));
        CHECK(on_disk() == before);
    }
    bf::reborn::testing::disk_room = SIZE_MAX;
    CHECK(std::distance(fs::directory_iterator(folder), fs::directory_iterator()) == 2);

    // Nothing can be made beside it: a folder stands in the way. The file is written over, also with a shorter text.
    fs::create_directory(folder / "settings.txt.new");
    CHECK(bf::reborn::write_player_file(file, "a = 1\n"));
    CHECK(bf::reborn::read_player_file(file, text) == PlayerFile::read && text == on_disk() && text.starts_with("a = 1"));
    CHECK(text.size() < 9);
    fs::remove(folder / "settings.txt.new");

    // A setting that changes with every frame, on a disk that takes 50 ms for a file: nobody waits for it, who reads gets
    // the last text, a second file is not kept from its turn, and only a few of the texts are written.
    using std::chrono::milliseconds;
    const auto since = [](std::chrono::steady_clock::time_point begin) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
    };
    const fs::path other = folder / "unlocked.txt";
    CHECK(bf::reborn::finish_player_files(milliseconds(0))); // nothing was saved yet
    bf::reborn::testing::disk_takes = milliseconds(50);
    auto began = std::chrono::steady_clock::now();
    for (int i = 0; i < 200; ++i)
    {
        const std::string first = "a = " + std::to_string(i);
        bf::reborn::save_player_file(file, first + "\n" + std::string(6000, 'x') + "\n");
        bf::reborn::save_player_file(other, "b = " + std::to_string(i) + "\n");
        CHECK(bf::reborn::read_player_file(i % 2 ? file : fs::absolute(file), text) == PlayerFile::read &&
              text.starts_with(first));
    }
    const double saved = since(began);
    CHECK(!bf::reborn::finish_player_files(milliseconds(0)));
    CHECK(bf::reborn::finish_player_files(std::chrono::minutes(1)));
    const double written = since(began);
    bf::reborn::testing::disk_takes = milliseconds(0);
    std::printf("player file: 400 changes kept in %.1f ms, on the disk after %.0f ms\n", saved, written);
    CHECK(saved < 2000 && written < 10000); // one by one they would take 20 s
    CHECK(on_disk().starts_with("a = 199") && on_disk().size() > 6000);
    CHECK(bf::reborn::read_player_file(file, text) == PlayerFile::read && text == on_disk());
    CHECK(bf::reborn::read_player_file(other, text) == PlayerFile::read && text.starts_with("b = 199"));
    fs::remove(other);
    // A full disk: who reads gets what is on it.
    bf::reborn::testing::disk_room = 10;
    bf::reborn::save_player_file(file, "a = 200\n" + std::string(100, 'x') + "\n");
    CHECK(bf::reborn::finish_player_files(std::chrono::minutes(1)));
    bf::reborn::testing::disk_room = SIZE_MAX;
    CHECK(bf::reborn::read_player_file(file, text) == PlayerFile::read && text.starts_with("a = 199"));

#if defined(_WIN32)
    const auto hold = [&](DWORD share) {
        return CreateFileW(file.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    };
    // A program that reads it and lets others write, as copies and scanners do.
    for (const DWORD share : {DWORD(FILE_SHARE_READ | FILE_SHARE_WRITE), DWORD(FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)})
    {
        const HANDLE handle = hold(share);
        CHECK(bf::reborn::write_player_file(file, "a = " + std::to_string(share) + "\n"));
        CloseHandle(handle);
        CHECK(on_disk() == "a = " + std::to_string(share) + "\r\n");
    }
    // One that keeps it for itself and lets it go after 300 ms, and one that does not let it go.
    HANDLE handle = hold(0);
    std::thread later([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CloseHandle(handle);
    });
    CHECK(bf::reborn::read_player_file(file, text) == PlayerFile::read && text == "a = 7\r\n");
    later.join();
    handle = hold(0);
    CHECK(bf::reborn::read_player_file(file, text) == PlayerFile::held && text.empty());
    CHECK(!bf::reborn::write_player_file(file, "a = 8\n"));
    const auto again = std::chrono::steady_clock::now();
    CHECK(bf::reborn::read_player_file(file, text) == PlayerFile::held);
    CHECK(std::chrono::steady_clock::now() - again < std::chrono::milliseconds(500)); // the wait was once
    CloseHandle(handle);
    CHECK(on_disk() == "a = 7\r\n");
#endif

    // The achievements are kept by the same rules.
    rex::system::AchievementManager before_it, after_it;
    for (rex::system::AchievementManager *one : {&before_it, &after_it})
    {
        for (const std::uint32_t id : {7u, 8u})
        {
            rex::system::AchievementInfo info;
            info.id = id;
            one->RegisterAchievement(info);
        }
        one->SetUnlockSavePath(folder / "unlocked.toml");
    }
    before_it.UnlockAchievement(7, rex::system::AchievementNotification::kSuppress);
    CHECK(bf::reborn::finish_player_files(std::chrono::minutes(1)));
    bf::reborn::testing::disk_room = 40;
    before_it.UnlockAchievement(8, rex::system::AchievementNotification::kSuppress);
    CHECK(bf::reborn::finish_player_files(std::chrono::minutes(1)));
    bf::reborn::testing::disk_room = SIZE_MAX;
    after_it.LoadUnlockState();
    CHECK(after_it.IsUnlocked(7) && !after_it.IsUnlocked(8));
    CHECK(after_it.GetUnlockTime(7) == before_it.GetUnlockTime(7));
    fs::remove_all("player-file-test", error);
}

// The player's folder is beside the program where that can be written, else in the player's account.
void test_player_folder()
{
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path place = fs::absolute("player-folder-test") / u8"J\u00FCrgen \u0414\u043C\u0438\u0442\u0440\u0438\u0439";
    const fs::path beside = place / "program" / "user", account = place / "account" / "user";
    const auto put = [](const fs::path &file, const std::string &text) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
    };
    const auto text = [](const fs::path &file) {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    // The settings of this player, written that many minutes after the test's beginning.
    const auto began = fs::file_time_type::clock::now() - std::chrono::hours(48);
    const auto settings = [&](const fs::path &folder, int minutes, const std::string &text, const char *player = "1") {
        put(folder / "bf1943-settings.txt", "player_id = " + std::string(player) + "\n" + text);
        fs::last_write_time(folder / "bf1943-settings.txt", began + std::chrono::minutes(minutes));
    };
    const auto reads = [&](const fs::path &folder, const std::string &wanted, const char *player = "1") {
        return text(folder / "bf1943-settings.txt") == "player_id = " + std::string(player) + "\n" + wanted;
    };
    const auto count = [](const fs::path &folder) {
        return fs::is_directory(folder) ? std::distance(fs::directory_iterator(folder), fs::directory_iterator()) : 0;
    };
    // The folders in which something was set aside.
    const auto before = [](const fs::path &folder) {
        std::vector<fs::path> found;
        for (const auto &entry : fs::directory_iterator(folder))
            if (entry.path().filename().u8string().starts_with(u8"before "))
                found.push_back(entry.path());
        std::sort(found.begin(), found.end());
        return found;
    };
    // Nobody may write in the program's folder, as in Program Files.
    const auto lock = [&](bool on, const fs::path &folder) {
#if defined(_WIN32)
        std::wstring line = L"icacls.exe \"" + folder.wstring() + L"\"" +
                            (on ? L" /deny *S-1-1-0:(OI)(CI)(WD,AD,DC,DE)" : L" /remove:d *S-1-1-0") + L" /T /Q";
        STARTUPINFOW start{};
        start.cb = sizeof(start);
        PROCESS_INFORMATION process{};
        CHECK(CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start,
                             &process));
        WaitForSingleObject(process.hProcess, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
        CHECK(code == 0);
#else
        for (const auto &entry : fs::recursive_directory_iterator(folder))
            if (entry.is_directory())
                fs::permissions(entry.path(), on ? fs::perms(0555) : fs::perms(0755));
        fs::permissions(folder, on ? fs::perms(0555) : fs::perms(0755));
#endif
    };
    for (const char *name : {"program", "moved", "second"})
        if (fs::exists(place / name))
            lock(false, place / name);
    fs::remove_all(place, error);
    fs::create_directories(place / "program");

    // As always: beside the program, and nothing is made in the account.
    CHECK(bf::reborn::player_folder(beside, account) == beside);
    CHECK(fs::is_directory(beside) && fs::is_empty(beside) && !fs::exists(place / "account"));
    CHECK(bf::reborn::player_folder(beside, {}) == beside);

    // The program ran as an administrator once, and now nothing can be written there.
    settings(beside, 0, "volume = 1\n");
    put(beside / "achievements.toml", "old\n");
    put(beside / "careers" / "one.txt", "a career\n");
    put(beside / "careers" / "cache" / "big.bin", "made again\n");
    put(beside / "cache" / "renderer" / "big.bin", "made again\n");
    put(beside / "logs" / "bf1943_1.log", "of that place\n");
    put(beside / "bf1943.log", "of that place\n");
    fs::permissions(beside / "achievements.toml", fs::perms::owner_write, fs::perm_options::remove);
#if !defined(_WIN32)
    if (geteuid() == 0)
        return; // root may write anywhere
#endif
    lock(true, place / "program");
    CHECK(bf::reborn::player_folder(beside, account) == account);
    CHECK(reads(account, "volume = 1\n") && text(account / "achievements.toml") == "old\n");
    CHECK(text(account / "careers" / "one.txt") == "a career\n" && count(account / "careers") == 1);
    CHECK(count(account) == 3); // no cache, no logs, no pieces
    // What they play from then on stays, and what they throw away stays away.
    settings(account, 10, "volume = 5\n");
    put(account / "achievements.toml", "new\n");
    CHECK(bf::reborn::player_folder(beside, account) == account && reads(account, "volume = 5\n") && count(account) == 3);
    fs::remove_all(account, error);
    CHECK(bf::reborn::player_folder(beside, account) == account && count(account) == 0);
    settings(account, 20, "volume = 6\n");
    put(account / "achievements.toml", "new\n");
    // No other place: as before, and it says so.
    CHECK(bf::reborn::player_folder(beside, {}) == beside);
    put(place / "in-the-way", "a file\n");
    CHECK(bf::reborn::player_folder(beside, place / "in-the-way" / "user") == beside);

    // The program can write again. What was played meanwhile is newer, so it comes back; what was there is kept.
    lock(false, place / "program");
    CHECK(bf::reborn::player_folder(beside, account) == beside);
    CHECK(reads(beside, "volume = 6\n") && text(beside / "achievements.toml") == "new\n" && !fs::exists(beside / "careers"));
    CHECK(text(beside / "cache" / "renderer" / "big.bin") == "made again\n" && fs::exists(beside / "bf1943.log"));
    CHECK(before(beside).size() == 1 && reads(before(beside)[0], "volume = 1\n"));
    CHECK(text(before(beside)[0] / "careers" / "one.txt") == "a career\n" && count(before(beside)[0]) == 3);
    CHECK(reads(account, "volume = 6\n") && count(account) == 2); // the other folder is as it was
    // Once only.
    CHECK(bf::reborn::player_folder(beside, account) == beside && before(beside).size() == 1);
    settings(beside, 30, "volume = 7\n");
    CHECK(bf::reborn::player_folder(beside, account) == beside && reads(beside, "volume = 7\n"));
    // As an administrator one day, and not the next.
    lock(true, place / "program");
    CHECK(bf::reborn::player_folder(beside, account) == account && reads(account, "volume = 7\n"));
    CHECK(before(account).size() == 1 && reads(before(account)[0], "volume = 6\n"));
    settings(account, 40, "volume = 8\n");
    lock(false, place / "program");
    CHECK(bf::reborn::player_folder(beside, account) == beside && reads(beside, "volume = 8\n") && before(beside).size() == 2);
    // They delete the folder beside the program for a fresh start: it stays fresh.
    fs::remove_all(beside, error);
    CHECK(!error && bf::reborn::player_folder(beside, account) == beside && count(beside) == 0);

    // A new copy of the program somewhere else: they stay who they are. The old folder moved there with its old files:
    // what was played last counts.
    CHECK(bf::reborn::player_folder(place / "new" / "user", account) == place / "new" / "user");
    CHECK(reads(place / "new" / "user", "volume = 8\n") && before(place / "new" / "user").empty());
    settings(place / "moved" / "user", 5, "volume = 2\n");
    CHECK(bf::reborn::player_folder(place / "moved" / "user", account) == place / "moved" / "user");
    CHECK(reads(place / "moved" / "user", "volume = 8\n") && before(place / "moved" / "user").size() == 1);
    // Another player's folder beside a program that can write stays theirs, however old.
    settings(place / "second" / "user", 1, "volume = 3\n", "2");
    CHECK(bf::reborn::player_folder(place / "second" / "user", account) == place / "second" / "user");
    CHECK(reads(place / "second" / "user", "volume = 3\n", "2") && before(place / "second" / "user").empty());
    // Their old files put beside a program that cannot write: taken along once, though they are old.
    settings(place / "second" / "user", 2, "volume = 4\n", "3");
    lock(true, place / "second");
    CHECK(bf::reborn::player_folder(place / "second" / "user", account) == account && reads(account, "volume = 4\n", "3"));
    CHECK(before(account).size() == 2 && reads(before(account)[1], "volume = 8\n"));
    settings(account, 50, "volume = 9\n");
    CHECK(bf::reborn::player_folder(place / "second" / "user", account) == account && reads(account, "volume = 9\n"));
    lock(false, place / "second");

#if defined(_WIN32)
    // Another program holds a file of what is there: nothing is changed, and the next start does it.
    settings(place / "new" / "user", 45, "volume = 10\n");
    put(place / "new" / "user" / "achievements.toml", "mine\n");
    const HANDLE held = CreateFileW((place / "new" / "user" / "achievements.toml").c_str(), GENERIC_READ, FILE_SHARE_READ,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    CHECK(bf::reborn::player_folder(place / "new" / "user", account) == place / "new" / "user");
    CHECK(reads(place / "new" / "user", "volume = 10\n") && count(place / "new" / "user") == 2);
    CloseHandle(held);
    CHECK(bf::reborn::player_folder(place / "new" / "user", account) == place / "new" / "user");
    CHECK(reads(place / "new" / "user", "volume = 9\n") && before(place / "new" / "user").size() == 1);
    CHECK(text(before(place / "new" / "user")[0] / "achievements.toml") == "mine\n");
#endif
    fs::remove_all(place, error);
}

// The small files of a server's tick on their own thread (bf/reborn/tick_files.h).
// The music of the Christmas event's boss fight in a match of this PC, with small files made here, and the event's maps.
void test_christmas_host()
{
    namespace event = bf::reborn::christmas_host;
    namespace fs = std::filesystem;
    using Maps = std::vector<std::string>;
    CHECK((event::rotation({}) == Maps{"wake:plain", "coral:dawn", "guadalcanal:plain", "iwo:plain"}));
    CHECK((event::rotation({"coral:night"}) == Maps{"coral:dawn"}));
    CHECK(event::round_name("Iwo Jima") == "Present Run on Iwo Jima" && event::round_name("Midway").empty());
    CHECK(event::near_by("127.0.0.1") && event::near_by("192.168.1.4:18300") && event::near_by("172.31.0.9") && event::near_by("10.0.0.2"));
    CHECK(!event::near_by("172.32.0.9") && !event::near_by("203.0.113.7:18300") && !event::near_by("") && !event::near_by("10.0.0") &&
          !event::near_by("10.0.0.2.example.com") && !event::near_by("server.example.com"));

    const auto number = [](std::uint32_t v) {
        return std::string{char(v >> 24), char(v >> 16), char(v >> 8), char(v)};
    };
    const auto real = [&](float v) { return number(std::bit_cast<std::uint32_t>(v)); };
    const fs::path folder = "christmas_host_test";
    fs::create_directories(folder);
    // A frame is 24 ms, and its sound here is its own number.
    const auto song = [&](const char *name, std::uint32_t frames) {
        std::string data = "BFMUSIC1" + number(48000) + number(1152) + number(frames) + real(120) + real(0.5f);
        for (std::uint32_t i = 0; i < frames; ++i)
            data += std::string("\0\4", 2) + "light!" + number(i);
        std::ofstream(folder / name, std::ios::binary) << data;
    };
    song("xmas_boss_fight.bfmusic", 100), song("xmas_boss_win.bfmusic", 3), song("xmas_boss_lose.bfmusic", 3);
    song("kinetic_krampus.bfmusic", 5);
    std::ofstream(folder / "xmas_boss_music.json")
        << R"({"rise": [0.0, 0.48], "loop": [0.48, 0.96], "rage_branch": 0.72, "rage": [0.96, 1.44], "rage_loop_start": 1.2})";

    // The state as the boss writes it: the phase, its time, no lists, and the length of the match before it.
    const auto state = [&](int phase, float time, bool rage) {
        std::string s = std::string{char(2), char(phase), 0, 0} + real(time);
        s.resize(64);
        s[41] = rage ? 1 : 0;
        return s + std::string("\x03\x84", 2) + std::string(8, 0); // 900 s
    };
    CHECK(event::Music::left(state(1, 477.5f, false)) == 422.5 && event::Music::left(state(3, 10, false)) == 0);
    CHECK(event::Music::left("") == 0 && event::Music::left(std::string(61, '\1')) == 0);

    std::vector<std::string> sent;
    std::vector<std::string> told;
    event::Music music;
    double now = 100;
    const auto run = [&](const std::string &s, double seconds) {
        for (const double until = now + seconds; now < until; now += 0.012)
            music.step(now, folder, s, [&](const std::string &b) { sent.push_back(b); }, [&](const std::string &t) { told.push_back(t); });
    };
    const auto frame = [](const std::string &packet) { return static_cast<int>(static_cast<unsigned char>(packet.back())); };
    run({}, 1), run(state(1, 100, false), 1);
    CHECK(sent.empty() && told.empty());
    run(state(1, 480, false), 1); // the light show, once
    CHECK(sent.size() == 6 && frame(sent[4]) == 4 && sent[0][10] == 8 && sent[5][1] == 0 && told.size() == 2);
    sent.clear(), run(state(1, 485, false), 1);
    CHECK(sent.empty());
    run(state(3, 1, false), 1.2); // the rise, then its loop from frame 20 to 39
    CHECK(sent.size() == 50 && frame(sent[39]) == 39 && frame(sent[40]) == 20 && sent[0][8] == 1 && sent[1][8] == 2);
    run(state(3, 1, true), 1.5); // the rage: from the branch at 30 to 40, then from 50 to 59 for good
    std::set<int> heard;
    for (std::size_t i = sent.size() - 20; i < sent.size(); ++i)
        heard.insert(frame(sent[i]));
    CHECK(*heard.begin() == 50 && *heard.rbegin() == 59);
    sent.clear(), run(state(4, 1, false), 1.5);
    CHECK(sent.size() == 3 && sent[0][1] == 0); // stopped, and the ending waits
    run(state(6, 1, false), 1.5);
    CHECK(sent.size() == 6 && frame(sent[5]) == 2);
    sent.clear(), run({}, 0.1), run(state(5, 1, false), 0.1);
    CHECK(!sent.empty() && frame(sent.back()) < 5);

    // A player's program: the light show's song alone. It plays once a round, the tree that wakes ends it, the fight is silent.
    const fs::path players = folder / "players";
    fs::create_directories(players);
    fs::copy_file(folder / "kinetic_krampus.bfmusic", players / "kinetic_krampus.bfmusic");
    event::Music show;
    sent.clear(), told.clear();
    const auto play = [&](const std::string &s, double seconds) {
        for (const double until = now + seconds; now < until; now += 0.012)
            show.step(now, players, s, [&](const std::string &b) { sent.push_back(b); }, [&](const std::string &t) { told.push_back(t); });
    };
    play(state(1, 480, false), 1);
    CHECK(sent.size() == 6 && sent[0][10] == 8 && told.size() == 2 && told[0].find("left out on purpose") != std::string::npos);
    sent.clear(), play(state(1, 485, false), 1), play(state(3, 1, false), 1), play(state(3, 1, true), 1), play(state(4, 1, false), 1);
    CHECK(sent.empty() && told.size() == 2);
    play(state(1, 5, false), 0.1), play(state(1, 480, false), 0.05); // the next round, and the tree wakes in the middle of the song
    CHECK(!sent.empty() && sent.back()[1] == 1);
    sent.clear(), play(state(2, 0, false), 1);
    CHECK(sent.size() == 3 && sent[0][1] == 0);

    event::Music silent; // a program without any song
    told.clear();
    for (int i = 0; i < 100; ++i)
        silent.step(i * 0.1, folder / "none", state(3, 1, false), [&](const std::string &) { CHECK(false); },
                    [&](const std::string &t) { told.push_back(t); });
    CHECK(told.size() == 1);

    event::write_modes(folder);
    CHECK(fs::exists(folder / "ctf_mode.txt") && fs::exists(folder / "frozen_mode.txt"));
    event::remove_modes(folder);
    CHECK(!fs::exists(folder / "ctf_mode.txt") && !fs::exists(folder / "event_mode.txt"));
    CHECK(!event::state(event::kBoss, "ab") && event::phase(event::kBoss) == 0); // not the event: the files stay in use
    fs::remove_all(folder);
}

void test_tick_files()
{
    namespace files = bf::reborn::tick_files;
    namespace fs = std::filesystem;
    using std::chrono::milliseconds;
    using Clock = std::chrono::steady_clock;
    const fs::path folder = fs::path("tick_files_test") / "deep"; // made by the first write
    std::error_code ignored;
    fs::remove_all(folder.parent_path(), ignored);
    const auto holds = [](const fs::path &file) {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto soon = [](const auto &is) {
        for (const auto until = Clock::now() + std::chrono::seconds(5); Clock::now() < until;)
        {
            if (is())
                return true;
            std::this_thread::sleep_for(milliseconds(10));
        }
        return is();
    };
#if defined(_WIN32)
    const std::string end = "\r\n";
#else
    const std::string end = "\n";
#endif
    for (const bool thread : {false, true})
    {
        CHECK(rex::cvar::SetFlagByName("bf_tick_files_thread", thread ? "true" : "false"));
        CHECK(files::write_text(folder / "match.txt", "1 0.5\n"));
        files::finish(folder / "match.txt");
        CHECK(holds(folder / "match.txt") == "1 0.5" + end);
        CHECK(files::write_bytes(folder / "state.bin", std::string("a\nb\0c", 5)));
        files::finish(folder / "state.bin");
        CHECK(holds(folder / "state.bin") == std::string("a\nb\0c", 5));
        files::append_text(folder / "events.txt", "one\n", true);
        files::append_text(folder / "events.txt", "two\n", false);
        files::append_text(folder / "events.txt", "three\n", false);
        CHECK(soon([&] { return holds(folder / "events.txt") == "one" + end + "two" + end + "three" + end; }));
        files::append_text(folder / "events.txt", "anew\n", true);
        CHECK(soon([&] { return holds(folder / "events.txt") == "anew" + end; }));
        CHECK(files::read(folder / "no such file").empty());
    }

    // The thread is held for a while: the callers go on, the newest text wins, and nothing is left beside the file.
    static std::atomic<int> turns{0};
    static std::atomic<bool> held{false};
    static std::binary_semaphore go_on(0);
    files::repeat(
        [] {
            if (!turns++)
            {
                held = true;
                (void)go_on.try_acquire_for(std::chrono::seconds(20));
                held = false;
            }
        },
        milliseconds(20));
    CHECK(soon([] { return held.load(); }));
    for (int i = 0; i < 100; ++i)
        files::write_text(folder / "match.txt", std::to_string(i) + "\n");
    CHECK(files::read(folder / "no such file").empty());
    CHECK(held); // none of these calls waited for the thread
    go_on.release();
    files::finish(folder / "match.txt", std::chrono::seconds(10));
    CHECK(holds(folder / "match.txt") == "99" + end && !held);
    CHECK(!fs::exists(folder / "match.txt.new"));
    CHECK(soon([] { return turns > 3; }));

    // What another program writes is seen, and a reader that holds the file open only delays the next text.
    {
        std::ofstream(folder / "mode.txt") << "ctf 1\n";
        CHECK(files::read(folder / "mode.txt") == "ctf 1\n");
        std::ofstream(folder / "mode.txt") << "ctf 0\n";
        CHECK(soon([&] { return files::read(folder / "mode.txt") == "ctf 0\n"; }));
        fs::remove(folder / "mode.txt", ignored);
        CHECK(soon([&] { return files::read(folder / "mode.txt").empty(); }));
        std::ifstream reader(folder / "match.txt");
        files::write_text(folder / "match.txt", "last\n");
        std::this_thread::sleep_for(milliseconds(100));
        reader.close();
        files::finish(folder / "match.txt", std::chrono::seconds(5));
        CHECK(holds(folder / "match.txt") == "last" + end);
    }

    // A file that does not open: its lines wait in their order, and the end of the program waits only so long for them.
    const fs::path shut = folder / "shut" / "events.txt";
    std::ofstream(folder / "shut") << "a file where the folder should be";
    files::append_text(shut, "one\n", true);
    std::this_thread::sleep_for(milliseconds(50));
    files::append_text(shut, "two\n", false);
    CHECK(!files::finish_all(milliseconds(100)));
    files::append_text(shut, "three\n", false);
    fs::remove(folder / "shut", ignored);
    files::write_text(folder / "match.txt", "the end\n");
    CHECK(files::finish_all());
    CHECK(holds(shut) == "one" + end + "two" + end + "three" + end);
    CHECK(holds(folder / "match.txt") == "the end" + end);
    CHECK(rex::cvar::SetFlagByName("bf_tick_files_thread", "true"));
    fs::remove_all(folder.parent_path(), ignored);
}

void test_physical_sizes()
{
    CHECK(physical_size_faults(rex::ui::to_physical) == 0);
    CHECK(physical_size_faults(physical_rounded_to_nearest) > 0); // the checks can fail
}

// What decides full screen, without a window: a test's window never covers the screen, and which of a display's modes
// a chosen size takes.
void test_full_screen_decisions()
{
    using namespace rex::ui;
    CHECK(MayCoverScreen("normal") && MayCoverScreen(""));
    CHECK(!MayCoverScreen("background") && !MayCoverScreen("hidden"));
    const std::vector<DisplayMode> modes = {{3840, 2160, 120.0f}, {3840, 2160, 60.0f},   {1920, 1080, 59.94f},
                                            {1920, 1080, 144.0f}, {1920, 1080, 120.0f}, {1280, 720, 60.0f}};
    CHECK(ListedFullscreenMode(modes, 1920, 1080, 0.0f) == 3);   // no rate asked: the highest
    CHECK(ListedFullscreenMode(modes, 1920, 1080, 60.0f) == 2);  // the nearest
    CHECK(ListedFullscreenMode(modes, 1920, 1080, 130.0f) == 4); // the nearest
    CHECK(ListedFullscreenMode(modes, 3840, 2160, 240.0f) == 0);
    CHECK(ListedFullscreenMode(modes, 2560, 1440, 60.0f) == -1); // not listed: SDL's closest is asked then
    CHECK(ListedFullscreenMode({}, 1280, 720, 0.0f) == -1);
}

// Nobody sees a message box without a screen, and SDL ends the program there (message_box.h).
void test_message_box()
{
    using bf::reborn::box_drivers;
    check(box_drivers("x11", true) == "x11" && box_drivers("wayland", true) == "wayland,x11", "message box: the desktop's, then X11's", __LINE__);
    check(box_drivers("wayland", false) == "wayland", "message box: no X11 beside Wayland, so none is asked for", __LINE__);
    check(box_drivers("offscreen", true).empty() && box_drivers("", false).empty(), "message box: a server has none", __LINE__);
}

// The window goes by the size of its surface when SDL lost it (linux_window.h). `SurfaceSize` is one object in the
// renderer and one in the window, as here.
void test_surface_size()
{
    using namespace std::chrono_literals;
    using bf::reborn::SurfaceSize;
    using u64 = std::uint64_t;
    const auto size = [](u64 width, u64 height) { return width << 32 | height; };
    const u64 before = size(1038, 506), full = size(1920, 1080), other = size(1280, 800);
    std::chrono::steady_clock::time_point now{1h};

    // SDL never says that the window became full screen. The surface has 1920 x 1080, and every picture with it.
    SurfaceSize renderer, window;
    u64 sdl = before, asked = window.now(sdl);
    int told = 0, first = -1;
    const auto draw = [&](int frames, u64 surface) {
        for (int i = 0; i < frames; ++i, now += 10ms)
        {
            if (renderer.other(asked, surface, now))
            {
                first = told++ ? first : i;
                asked = window.now(sdl, surface); // surface_has's event
            }
            if (i % 7 == 6)
                asked = window.now(sdl); // any other event of the window
        }
    };
    draw(300, full);
    check(told == 1 && first == 25 && asked == full, "surface: the window hears the size of its surface once, after 250 ms", __LINE__);
    // A real change, told by SDL.
    sdl = other;
    asked = window.now(sdl, sdl);
    draw(100, other);
    check(told == 1 && asked == other, "surface: SDL's own change is taken as before", __LINE__);
    // The surface goes back to a size that SDL gave all the time: SDL has no news then.
    sdl = before;
    asked = window.now(sdl, sdl);
    draw(100, full);
    check(told == 2 && asked == full, "surface: a second change that got lost", __LINE__);
    draw(100, before);
    check(told == 3 && asked == before, "surface: back to the size that SDL never left", __LINE__);

    // The edge of a window is pulled: the picture is one event behind for a while, and nobody is told.
    told = 0;
    for (int i = 0; i < 200; ++i, now += 10ms)
    {
        const u64 surface = size(800 + u64(i), 600);
        told += renderer.other(asked, surface, now);
        sdl = surface;
        asked = window.now(sdl, sdl);
    }
    draw(5, asked);
    // The image that was taken ahead has the old size for one picture, also where each takes longer than the wait.
    told += renderer.other(full, asked, now += 400ms);
    told += renderer.other(full, full, now += 400ms);
    told += renderer.other(before, full, now += 400ms);
    told += renderer.other(before, before, now += 400ms);
    check(told == 0, "surface: a size that is on its way is no news", __LINE__);
    // A window that takes the size it is asked for, as with Wayland, and one that is closed.
    check(window.now(0) == 0 && window.now(full) == full, "surface: a closed window has no size", __LINE__);
}

// A wake of the window's thread that stands in the system: who asks for it goes on, and no call is lost with it.
void test_waker()
{
    using namespace std::chrono_literals;
    using bf::reborn::Waker;
    struct Door
    {
        std::atomic<int> began{0}, ended{0};
        std::atomic<bool> shut{true};
        void through()
        {
            ++began;
            while (shut.load())
                std::this_thread::sleep_for(1ms);
            ++ended;
        }
    };
    const auto within = [](auto &&done) {
        for (int i = 0; i < 5000 && !done(); ++i)
            std::this_thread::sleep_for(1ms);
        return done();
    };
    const auto door = std::make_shared<Door>();
    {
        Waker waker("BF Test wake", [door] { door->through(); });
        waker.ask();
        CHECK(within([&] { return door->began == 1; }));
        CHECK(door->ended == 0); // it stands, and this thread does not
        for (int i = 0; i < 100; ++i)
            waker.ask();
        CHECK(door->began == 1);
        door->shut = false;
        CHECK(within([&] { return door->ended == 2; })); // the asks behind the first share one more
        std::this_thread::sleep_for(20ms);
        CHECK(door->began == 2);
        CHECK(waker.end(5s));
        waker.ask();
        std::this_thread::sleep_for(20ms);
        CHECK(door->began == 2);
    }
    door->shut = true;
    {
        Waker waker("BF Test wake", [door] { door->through(); });
        waker.ask();
        CHECK(within([&] { return door->began == 3; }));
        CHECK(!waker.end(1ms));
    } // it goes while its call stands
    door->shut = false;
    CHECK(within([&] { return door->ended == 3; }));
    // The end that comes while the thread takes an ask is not lost with it. It falls on every place of the thread's first
    // 60 microseconds. An end that is lost never comes. One that is late says nothing: with BF_DEV_THREADS_LATE the thread
    // writes its line to the disk before all else, and that stood for 1.6 s once.
    bool lost = false;
    const int ends = std::getenv("BF_DEV_THREADS_LATE") ? 200 : 10000;
    for (int i = 0; i < ends && !lost; ++i)
    {
        Waker waker("BF Test wake", [] {});
        waker.ask();
        const auto until = std::chrono::steady_clock::now() + i % 600 * 100ns;
        while (std::chrono::steady_clock::now() < until)
        {
        }
        lost = !waker.end(60s);
    }
    CHECK(!lost);
    std::thread::id made_on;
    Waker here("", [&made_on] { made_on = std::this_thread::get_id(); }, false);
    here.ask();
    CHECK(made_on == std::this_thread::get_id());

    // A call whose wake never comes runs with the window's next pass all the same.
    rex::cvar::SetFlagByName("video_driver", "offscreen");
    rex::ui::SDLWindowedAppContext context;
    CHECK(context.Initialize());
    context.RunFrame(0);
    int ran = 0;
    CHECK(context.CallInUIThreadDeferred([&ran] { ++ran; }));
    CHECK(within([] { return SDL_HasEvents(SDL_EVENT_USER, SDL_EVENT_LAST); }));
    SDL_FlushEvents(SDL_EVENT_USER, SDL_EVENT_LAST);
    context.RunFrame(0);
    CHECK(ran == 1);
}

void test_window_and_overlay()
{
    using namespace rex::ui;
    rex::cvar::SetFlagByName("video_driver", "offscreen");
    rex::cvar::SetFlagByName("window_start", "hidden");
    rex::cvar::SetFlagByName("typing_aid_shortcuts", "true"); // the window is told that it has the keyboard: not this PC's
    SDLWindowedAppContext context;
    CHECK(context.Initialize());
    CHECK(SDL_GetCurrentVideoDriver() && SDL_strcmp(SDL_GetCurrentVideoDriver(), "offscreen") == 0);

    auto window = Window::Create(context, "test", 640, 360);
    auto *sdl = static_cast<WindowSDL *>(window.get());
    Listener first, second, above;
    std::vector<int> order;
    first.order = second.order = above.order = &order;
    first.number = 1;
    second.number = 2;
    above.number = 3;
    window->AddListener(&first);
    window->AddInputListener(&first, 0);
    window->AddInputListener(&above, 64);
    window->AddInputListener(&second, 0);
    CHECK(window->Open() && sdl->sdl_window());
    CHECK(first.opened == 1 && first.resized >= 1);
    CHECK(first.lost == 0); // a window that opens without focus says nothing of it
    CHECK(window->GetActualPhysicalWidth() == 640 && window->GetActualPhysicalHeight() == 360);
    CHECK(window->GetDpi() == 96);
    window->SetTitle("Battlefield 1943 Reborn");
    CHECK(SDL_strcmp(SDL_GetWindowTitle(sdl->sdl_window()), "Battlefield 1943 Reborn") == 0);

    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.windowID = SDL_GetWindowID(sdl->sdl_window());
    key.key.scancode = SDL_SCANCODE_GRAVE;
    sdl->handle(key);
    CHECK(first.key == VirtualKey::kOem3);
    CHECK((order == std::vector<int>{3, 2, 1})); // the higher layer, then the later of one layer
    above.take = true;
    order.clear();
    sdl->handle(key);
    CHECK((order == std::vector<int>{3})); // handled: no further
    above.take = false;
    window->RemoveInputListener(&above);

    const struct
    {
        SDL_Scancode code;
        VirtualKey key;
    } codes[] = {{SDL_SCANCODE_A, VirtualKey::kA},         {SDL_SCANCODE_Z, VirtualKey::kZ},
                 {SDL_SCANCODE_0, VirtualKey::k0},         {SDL_SCANCODE_9, VirtualKey::k9},
                 {SDL_SCANCODE_F12, VirtualKey::kF12},     {SDL_SCANCODE_F24, VirtualKey::kF24},
                 {SDL_SCANCODE_KP_0, VirtualKey::kNumpad0}, {SDL_SCANCODE_KP_9, VirtualKey::kNumpad9},
                 {SDL_SCANCODE_RCTRL, VirtualKey::kControl}, {SDL_SCANCODE_KP_ENTER, VirtualKey::kReturn}};
    for (const auto &row : codes)
    {
        key.key.scancode = row.code;
        sdl->handle(key);
        CHECK(first.key == row.key);
    }

    SDL_Event text{};
    text.type = SDL_EVENT_TEXT_INPUT;
    text.text.text = "A\xC3\xA9\xE2\x84\xA2"; // A, e with acute, the trademark sign
    sdl->handle(text);
    CHECK(first.chars == 3 && first.text[0] == 'A' && first.text[1] == 0xE9 && first.text[2] == 0x2122);
    text.text.text = "\xF0\x9F\xA4\x94" "B"; // the thinking face (U+1F914, cut to 16 bits a Chinese letter), then B
    sdl->handle(text);
    CHECK(first.chars == 4 && first.text[3] == 'B');

    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.xrel = 2.5f;
    sdl->handle(motion);
    CHECK(first.moves == 1 && first.dx == 2.5f);
    SDL_Event button{};
    button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    button.button.button = SDL_BUTTON_X2;
    sdl->handle(button);
    CHECK(first.buttons == static_cast<int>(MouseEvent::Button::kX2));
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.y = -1.0f;
    sdl->handle(wheel);
    CHECK(first.wheel == -120);

    // Whether somebody is at the PC (resting_menu.h).
    const auto by_a_hand = [&](const SDL_Event &event) {
        const auto before = bf::reborn::resting_menu::last_touch();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        sdl->handle(event);
        return bf::reborn::resting_menu::last_touch() > before;
    };
    SDL_Event focus{}, up = key, still{};
    focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    up.type = SDL_EVENT_KEY_UP;
    still.type = SDL_EVENT_MOUSE_MOTION;
    CHECK(by_a_hand(key) && by_a_hand(motion) && by_a_hand(button) && by_a_hand(wheel) && by_a_hand(focus));
    CHECK(!by_a_hand(still) && !by_a_hand(up));
    focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    CHECK(!by_a_hand(focus));

    bool ran = false;
    std::thread([&] { context.CallInUIThreadDeferred([&] { ran = true; }); }).join();
    CHECK(!ran);
    context.ExecutePendingFunctionsFromUIThread();
    CHECK(ran);

    const std::vector<DisplayInfo> displays = GetDisplays();
    CHECK(!displays.empty() && displays.front().number == 1 && displays.front().width > 0 && displays.front().scale > 0.0f);
    CHECK(std::count_if(displays.begin(), displays.end(), [](const DisplayInfo &info) { return info.primary; }) == 1);
    CHECK(DisplayOf(1, nullptr).number == 1 && DisplayOf(99, nullptr).primary && DisplayOf(0, nullptr).primary);
    CHECK(GetDesktopDisplayMode(0, window.get()).width > 0);
    {
        const auto row = ParseMadeUpDisplays("-1920,0,1920,1080;!0,0,2560,1440@144*1.25;2560,-10,1920,1200@59.94", 0.0);
        CHECK(row.size() == 3 && row[0].x == -1920 && row[1].primary && !row[0].primary && row[2].y == -10);
        CHECK(row.size() == 3 && row[1].desktop.refresh_rate == 144.0f && row[1].scale == 1.25f && row[0].scale == 1.0f);
        CHECK(row.size() == 3 && row[2].number == 3 && row[2].desktop.height == 1200 && row[2].made_up);
        const char *later = "0,0,800,600;800,0,800,600|20:0,0,800,600";
        CHECK(ParseMadeUpDisplays(later, 1.0).size() == 2 && ParseMadeUpDisplays(later, 21.0).size() == 1);
        CHECK(ParseMadeUpDisplays("0,0,800,600", 0.0).front().primary);
        CHECK(ParseMadeUpDisplays("0,0,800", 0.0).empty() && ParseMadeUpDisplays("0,0,800,600,1", 0.0).empty());
        CHECK(ParseMadeUpDisplays("a,0,800,600", 0.0).empty() && ParseMadeUpDisplays("", 0.0).empty());
    }
    {
        using bf::screens::Row;
        using bf::screens::row_of;
        // Three alike: the middle one has the menus, the picture is the window.
        Row row = row_of({{0, 0, 1920, 1080}, {1920, 0, 1920, 1080}, {-1920, 0, 1920, 1080}}, 0);
        CHECK(row.why == Row::Why::kFits && row.main == 0 && row.window.x == -1920 && row.window.width == 5760 && !row.cut && !row.narrower);
        CHECK(row.spread.menu_x == 1920 && row.spread.menu_width == 1920 && row.spread.picture_x == 0 && row.spread.picture_width == 5760);
        CHECK(row_of({{0, 0, 1920, 1080}, {1920, 0, 1920, 1080}, {-1920, 0, 1920, 1080}}, 1).main == 0);
        // Two: the middle of the view on the chosen one, so the picture goes on where no monitor is.
        row = row_of({{0, 0, 1920, 1080}, {1920, 0, 1920, 1080}}, 0);
        CHECK(row.main == 0 && row.window.width == 3840 && row.spread.menu_x == 0 && row.spread.picture_x == -1920 && row.spread.picture_width == 5760);
        row = row_of({{0, 0, 1920, 1080}, {1920, 0, 1920, 1080}}, 1);
        CHECK(row.main == 1 && row.spread.menu_x == 1920 && row.spread.picture_x == 0 && row.spread.picture_width == 5760);
        // Unequal: the lines that both have. One above, one far off and a much smaller one do not belong to it.
        row = row_of({{0, 0, 2560, 1440}, {2560, 180, 1920, 1080}, {0, -1440, 2560, 1440}}, 0);
        CHECK(row.why == Row::Why::kFits && row.cut && row.window.y == 180 && row.window.height == 1080 && row.window.width == 4480);
        CHECK(row.spread.menu_width == 2560 && 2 * row.spread.picture_x + row.spread.picture_width == 2560);
        CHECK(row_of({{0, 0, 1920, 1080}}, 0).why == Row::Why::kOne);
        CHECK(row_of({{0, 0, 1920, 1080}, {0, 1080, 1920, 1080}}, 0).why == Row::Why::kApart);
        CHECK(row_of({{0, 0, 1920, 1080}, {1920, 900, 1920, 1080}}, 0).why == Row::Why::kApart);
        // No wider than 48:9: three of 21:9 have black at the ends.
        row = row_of({{0, 0, 2560, 1080}, {2560, 0, 2560, 1080}, {5120, 0, 2560, 1080}}, 0);
        CHECK(row.main == 1 && row.narrower && row.spread.picture_width == 5760 && row.spread.picture_x == 960);
        // Four: one of the two in the middle, the chosen one if it is one of them.
        const std::vector<bf::screens::Screen> four = {{0, 0, 1000, 1000}, {1000, 0, 1000, 1000}, {2000, 0, 1000, 1000}, {3000, 0, 1000, 1000}};
        CHECK(row_of(four, 0).main == 1 && row_of(four, 1).main == 1 && row_of(four, 2).main == 2 && row_of(four, 3).main == 1);
        CHECK(!bf::screens::spread());
        bf::screens::set_spread(row.spread);
        CHECK(bf::screens::spread_of(7680, 1080) == row.spread && !bf::screens::spread_of(1920, 1080));
        bf::screens::set_spread({});
    }
    int desktop_width = 0, desktop_height = 0;
    float scale = 0.0f;
    CHECK(DesktopPixelsAnyTime(0, &desktop_width, &desktop_height, &scale) && desktop_width > 0 && scale > 0.0f);
    CHECK(SetFullscreenDisplayMode(window.get(), 0, 0, 0, 0.0f));

    {
        FakeRenderer renderer;
        ImGuiDrawer drawer(window.get(), 64);
        drawer.set_renderer(&renderer);
        CHECK(renderer.drawer == &drawer);
        CHECK(drawer.DrawFrame() == nullptr);
        Page page(&drawer);
        ImDrawData *data = nullptr;
        for (int frame = 0; frame < 3; ++frame)
        {
            data = drawer.DrawFrame();
            // What a renderer does with ImGui's texture requests.
            if (data && data->Textures)
            {
                for (ImTextureData *texture : *data->Textures)
                {
                    if (texture->Status == ImTextureStatus_WantCreate ||
                        texture->Status == ImTextureStatus_WantUpdates)
                    {
                        CHECK(texture->GetPixels() != nullptr);
                        texture->SetTexID(1);
                        texture->SetStatus(ImTextureStatus_OK);
                    }
                }
            }
        }
        CHECK(page.drawn == 3);
        CHECK(data && data->TotalVtxCount > 0 && data->DisplaySize.x == 640.0f);
        CHECK(renderer.paints > 0);
        ImGuiIO &io = drawer.GetIO();
        CHECK(io.Fonts->Fonts.Size >= 1);

        SDL_Event down{};
        down.type = SDL_EVENT_KEY_DOWN;
        down.key.scancode = SDL_SCANCODE_F9;
        sdl->handle(down);
        drawer.DrawFrame();
        CHECK(ImGui::IsKeyDown(ImGuiKey_F9));
        down.type = SDL_EVENT_KEY_UP;
        sdl->handle(down);
        drawer.DrawFrame();
        CHECK(!ImGui::IsKeyDown(ImGuiKey_F9));

        // Ctrl and F go to the search of a page, Shift and Tab to the field before (SDK 0.12's own rule too).
        const auto held = [&](SDL_Scancode key, const bool &tells) {
            down.key.scancode = key;
            down.type = SDL_EVENT_KEY_DOWN;
            sdl->handle(down);
            drawer.DrawFrame();
            const bool seen = tells;
            down.type = SDL_EVENT_KEY_UP;
            sdl->handle(down);
            drawer.DrawFrame();
            return seen && !tells;
        };
        CHECK(held(SDL_SCANCODE_LCTRL, io.KeyCtrl) && held(SDL_SCANCODE_RCTRL, io.KeyCtrl));
        CHECK(held(SDL_SCANCODE_LSHIFT, io.KeyShift) && held(SDL_SCANCODE_RSHIFT, io.KeyShift));
        CHECK(held(SDL_SCANCODE_LALT, io.KeyAlt) && held(SDL_SCANCODE_LGUI, io.KeySuper));

        // The right Alt key of many keyboards comes as Ctrl and Alt: its signs reach a field, with Ctrl alone none does.
        {
            Field field(&drawer);
            const auto typed = [&](std::initializer_list<SDL_Scancode> keys, const char *sign) {
                const std::size_t before = std::strlen(field.text);
                const auto send = [&](Uint32 type) {
                    down.type = type;
                    for (const SDL_Scancode key : keys)
                    {
                        down.key.scancode = key;
                        sdl->handle(down);
                    }
                    drawer.DrawFrame();
                };
                send(SDL_EVENT_KEY_DOWN);
                text.text.text = sign;
                sdl->handle(text);
                for (int frame = 0; frame < 3; ++frame)
                    drawer.DrawFrame();
                send(SDL_EVENT_KEY_UP);
                return std::string(field.text + before);
            };
            for (int frame = 0; frame < 3; ++frame)
                drawer.DrawFrame();
            CHECK(ImGui::IsAnyItemActive());
            CHECK(typed({}, "a") == "a");
            CHECK(typed({SDL_SCANCODE_LCTRL, SDL_SCANCODE_RALT}, "@") == "@");
            CHECK(typed({SDL_SCANCODE_LCTRL}, "x").empty());
        }

        int closed = 0;
        new Closing(&drawer, &closed); // deletes itself
        drawer.DrawFrame();
        CHECK(closed == 1 && drawer.HasDialogs());
        // The textures are the renderer's. It gives them back before the drawer goes.
        for (ImTextureData *texture : ImGui::GetPlatformIO().Textures)
        {
            texture->SetTexID(ImTextureID_Invalid);
            texture->SetStatus(ImTextureStatus_Destroyed);
        }
    }

    {
        // Alt and Tab with a key and a mouse button held: the soldier stops, the mouse is free. Back in the window
        // the mouse is caught again, and nothing is held until it is pressed anew.
        using namespace rex::input;
        mnk::MnkInputDriver driver(window.get(), 0);
        driver.set_is_active_callback([] { return true; });
        driver.OnWindowAvailable(window.get());
        std::vector<DeviceInfo> devices;
        driver.EnumerateDevices(devices);
        CHECK(devices.size() == 1);
        X_INPUT_STATE state{};
        const auto read = [&] {
            state = {};
            const bool answered = driver.GetDeviceState(devices[0].id, &state) == X_ERROR_SUCCESS;
            context.ExecutePendingFunctionsFromUIThread(); // where the mouse is caught and let go
            return answered;
        };
        const auto caught = [&] {
            const bool relative = SDL_GetWindowRelativeMouseMode(sdl->sdl_window());
            const bool hidden = window->GetCursorVisibility() == Window::CursorVisibility::kHidden;
            CHECK(relative == hidden);
            return relative;
        };
        const auto send = [&](Uint32 type) {
            SDL_Event event{};
            event.type = type;
            event.key.scancode = SDL_SCANCODE_W;
            if (type == SDL_EVENT_MOUSE_BUTTON_DOWN || type == SDL_EVENT_MOUSE_BUTTON_UP)
                event.button.button = SDL_BUTTON_LEFT;
            sdl->handle(event);
        };
        const int lost = first.lost;
        send(SDL_EVENT_WINDOW_FOCUS_GAINED);
        mnk::SetMouseLookActive(true);
        send(SDL_EVENT_KEY_DOWN);
        send(SDL_EVENT_MOUSE_BUTTON_DOWN);
        CHECK(read() && mnk::KeysHeld("W") && mnk::KeysHeld("LMB") && state.gamepad.thumb_ly == 32767 && caught());
        send(SDL_EVENT_WINDOW_FOCUS_LOST);
        CHECK(first.lost == lost + 1 && !caught());
        CHECK(read() && !mnk::KeysHeld("W") && !mnk::KeysHeld("LMB") && state.gamepad.thumb_ly == 0 && !caught());
        sdl->handle(motion); // the pointer passes over the window that lies behind
        send(SDL_EVENT_WINDOW_FOCUS_GAINED);
        CHECK(read() && !mnk::KeysHeld("W") && !mnk::KeysHeld("LMB") && state.gamepad.thumb_rx == 0 && caught());
        send(SDL_EVENT_KEY_UP); // the keys let go outside
        send(SDL_EVENT_KEY_DOWN);
        CHECK(read() && mnk::KeysHeld("W") && state.gamepad.thumb_ly == 32767);
        send(SDL_EVENT_KEY_UP);
        mnk::SetMouseLookActive(false);                             // a menu opens
        std::this_thread::sleep_for(std::chrono::milliseconds(40)); // the shortest press is one tick
        CHECK(read() && !mnk::KeysHeld("W") && !caught());
    }

    first.allow_close = false;
    SDL_Event close{};
    close.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
    sdl->handle(close);
    CHECK(window->IsOpen() && first.closed == 0);
    first.allow_close = true;
    sdl->handle(close);
    CHECK(!window->IsOpen() && first.closed == 1 && sdl->sdl_window() == nullptr);
}

// A controller that is plugged in while the game runs, played, pulled out with a stick held, and plugged in again, then
// a second one beside it. They are SDL's virtual ones, and SDL's own drivers are off: the PC's controllers stay alone.
void test_controllers()
{
    using namespace rex::ui;
    using namespace rex::input;
    for (const char *driver : {SDL_HINT_JOYSTICK_HIDAPI, SDL_HINT_XINPUT_ENABLED, SDL_HINT_JOYSTICK_RAWINPUT,
                               SDL_HINT_JOYSTICK_WGI, SDL_HINT_JOYSTICK_DIRECTINPUT, SDL_HINT_JOYSTICK_GAMEINPUT})
        CHECK(SDL_SetHintWithPriority(driver, "0", SDL_HINT_OVERRIDE));
    // The test's window has no focus, and SDL leaves out what a controller does then.
    CHECK(SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1"));
    SDLWindowedAppContext context;
    CHECK(context.Initialize());
    auto window = Window::Create(context, "controllers", 640, 360);
    auto input = CreateInputSystem(false, "sdl3", false, {});
    input->SetActiveCallback([] { return true; });
    CHECK(window->Open());
    input->AttachWindow(window.get());

    X_INPUT_STATE state{};
    const auto read = [&](std::uint32_t user) {
        state = {};
        return input->GetState(user, &state) == X_ERROR_SUCCESS;
    };
    struct Motors
    {
        int low = -1, high = -1;
    } motors;
    const auto plug_in = [&motors] {
        SDL_VirtualJoystickDesc made;
        SDL_INIT_INTERFACE(&made);
        made.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        made.naxes = SDL_GAMEPAD_AXIS_COUNT;
        made.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        made.name = "test controller";
        made.userdata = &motors;
        made.Rumble = [](void *user, Uint16 low, Uint16 high) {
            *static_cast<Motors *>(user) = {low, high};
            return true;
        };
        return SDL_AttachVirtualJoystick(&made);
    };
    const auto at_rest = [&state] {
        const X_INPUT_GAMEPAD &pad = state.gamepad;
        return pad.buttons == 0 && pad.left_trigger == 0 && pad.right_trigger == 0 && pad.thumb_lx == 0 &&
               pad.thumb_rx == 0 && std::abs(pad.thumb_ly) <= 1 && std::abs(pad.thumb_ry) <= 1;
    };

    CHECK(read(0) && at_rest() && !read(1)); // the keyboard and the pad that nobody touches
    for (int round = 0; round < 2; ++round)
    {
        const SDL_JoystickID id = plug_in();
        CHECK(id != 0);
        CHECK(read(0) && at_rest() && !read(1));
        SDL_Joystick *stick = SDL_GetJoystickFromID(id);
        CHECK(stick != nullptr);
        if (!stick)
            return;
        // A stick that rests beside its middle is no hand at the PC (resting_menu.h).
        const auto alone_since = bf::reborn::resting_menu::last_touch();
        for (const Sint16 trembles : {Sint16(-3000), Sint16(-3800), Sint16(-2500)})
        {
            SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTY, trembles);
            read(0);
        }
        CHECK(bf::reborn::resting_menu::last_touch() == alone_since);
        SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTY, -7000); // a small way
        read(0);
        CHECK(bf::reborn::resting_menu::last_touch() > alone_since);
        SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTY, -32768); // up
        SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHTX, 32767);
        SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
        SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_SOUTH, true);
        CHECK(read(0) && state.gamepad.buttons == X_INPUT_GAMEPAD_A && state.gamepad.thumb_ly == 32767 &&
              state.gamepad.thumb_rx == 32767 && state.gamepad.right_trigger == 255 && state.gamepad.left_trigger == 0);
        X_INPUT_KEYSTROKE stroke{};
        CHECK(input->GetKeystroke(0, 0, &stroke) == X_ERROR_SUCCESS && (stroke.flags & X_INPUT_KEYSTROKE_KEYDOWN));

        X_INPUT_VIBRATION rumble{};
        rumble.left_motor_speed = 0x4000;
        rumble.right_motor_speed = 0x8000;
        CHECK(input->SetState(0, &rumble) == X_ERROR_SUCCESS && motors.low == 0x4000 && motors.high == 0x8000);
        rumble = {};
        CHECK(input->SetState(0, &rumble) == X_ERROR_SUCCESS && motors.low == 0 && motors.high == 0);

        CHECK(SDL_DetachVirtualJoystick(id)); // the stick and the button still held
        read(0); // the read that hears of it
        CHECK(read(0) && at_rest());
        CHECK(input->SetState(0, &rumble) == X_ERROR_SUCCESS); // the keyboard takes any rumble
    }

    const SDL_JoystickID one = plug_in(), two = plug_in();
    CHECK(read(0) && at_rest() && read(1) && at_rest());
    SDL_Joystick *second = SDL_GetJoystickFromID(two);
    CHECK(second != nullptr);
    SDL_SetJoystickVirtualButton(second, SDL_GAMEPAD_BUTTON_EAST, true);
    CHECK(read(1) && state.gamepad.buttons == X_INPUT_GAMEPAD_B);
    CHECK(read(0) && at_rest());
    CHECK(SDL_DetachVirtualJoystick(one)); // the one that is left plays for the only player (SlotAssignment)
    read(0);
    CHECK(read(0) && state.gamepad.buttons == X_INPUT_GAMEPAD_B && !read(1));
    CHECK(SDL_DetachVirtualJoystick(two));
    SDL_Event close{};
    close.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
    static_cast<WindowSDL *>(window.get())->handle(close);
    CHECK(!window->IsOpen() && !read(1));
}

// A controller that lives inside this program, by SDL's own virtual driver. No other program sees it.
struct VirtualPad
{
    static constexpr std::uint32_t kAllButtons = (1u << 21) - 1; // up to the button of a touch pad

    // SDL knows a kind of pad by its two numbers and keeps the buttons it saw at the first of them.
    explicit VirtualPad(const char *name, Uint16 product, std::uint32_t buttons = kAllButtons,
                        SDL_JoystickType type = SDL_JOYSTICK_TYPE_GAMEPAD, Uint16 vendor = 0x1943)
    {
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = static_cast<Uint16>(type);
        desc.vendor_id = vendor;
        desc.product_id = product;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.button_mask = buttons;
        desc.name = name;
        desc.userdata = this;
        desc.SetPlayerIndex = [](void *self, int index) { static_cast<VirtualPad *>(self)->light = index; };
        desc.Rumble = [](void *self, Uint16 low, Uint16 high) {
            auto *pad = static_cast<VirtualPad *>(self);
            pad->low = low;
            pad->high = high;
            return !pad->refuses;
        };
        id = SDL_AttachVirtualJoystick(&desc);
        stick = SDL_OpenJoystick(id);
        // SDL counts the buttons of the mask only: the nth of them is the nth of the pad.
        for (int button = 0; button < 32; ++button)
            if (buttons >> button & 1)
                places.push_back(button);
        // At rest a trigger is at its lowest end.
        axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
        axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);
    }
    ~VirtualPad() { unplug(); }
    VirtualPad(const VirtualPad &) = delete;
    VirtualPad &operator=(const VirtualPad &) = delete;

    void button(int which, bool down)
    {
        const auto place = std::find(places.begin(), places.end(), which) - places.begin();
        SDL_SetJoystickVirtualButton(stick, static_cast<int>(place), down);
    }
    void axis(SDL_GamepadAxis which, Sint16 value) { SDL_SetJoystickVirtualAxis(stick, which, value); }
    void unplug()
    {
        if (!stick)
            return;
        SDL_CloseJoystick(stick);
        SDL_DetachVirtualJoystick(id);
        stick = nullptr;
    }

    SDL_JoystickID id = 0;
    SDL_Joystick *stick = nullptr;
    std::vector<int> places;
    int light = -1;
    Uint16 low = 0, high = 0;
    bool refuses = false;
};

// Whose buttons the menus and the game show: the controller that is touched, or the only one (not on a handheld itself).
void test_pad_in_hand()
{
    using bf::reborn::pad_in_hand;
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x1943/1,0x054c/0x0ce6,0x28de/0x1205,0x28de/0x11ff");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    CHECK(SDL_InitSubSystem(SDL_INIT_GAMEPAD));
    CHECK(pad_in_hand(2) == 2); // none: as before
    const auto made = [](const char *name, Uint16 vendor, Uint16 product) {
        auto pad = std::make_unique<VirtualPad>(name, product, VirtualPad::kAllButtons, SDL_JOYSTICK_TYPE_GAMEPAD, vendor);
        CHECK(SDL_OpenGamepad(pad->id) != nullptr);
        return pad;
    };
    const auto press = [](VirtualPad &pad, bool down) {
        pad.button(SDL_GAMEPAD_BUTTON_SOUTH, down);
        SDL_UpdateGamepads();
    };
    {
        const auto sony = made("a PlayStation's", 0x054C, 0x0CE6);
        CHECK(pad_in_hand(0) == 1); // the only one, touched or not
        const auto deck = made("the Deck's", 0x28DE, 0x1205), other = made("another", 0x1943, 1);
        SDL_UpdateGamepads();
        CHECK(pad_in_hand(0) == 0 && pad_in_hand(2) == 2); // three, and nobody touches one
        for (const auto &[pad, kind] : {std::pair{sony.get(), 1}, {deck.get(), 2}, {other.get(), 0}})
        {
            press(*pad, true);
            CHECK(pad_in_hand(3) == kind);
            press(*pad, false);
        }
        deck->axis(SDL_GAMEPAD_AXIS_LEFTX, 30000);
        SDL_UpdateGamepads();
        CHECK(pad_in_hand(0) == 2);
    }
    SDL_UpdateGamepads();
    const auto steam = made("Steam's own", 0x28DE, 0x11FF);
    CHECK(pad_in_hand(3) == 0); // whatever it stands for, this is no Deck
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    using bf::reborn::made_by_a_program;
    CHECK(made_by_a_program(nullptr) && made_by_a_program("") && made_by_a_program("/dev/input/event9999"));
#if defined(__linux__)
    for (const char *kind : {"input", "hidraw"}) // whatever this PC has: its link names the place
    {
        std::error_code error;
        for (const auto &entry : std::filesystem::directory_iterator(std::string("/sys/class/") + kind, error))
        {
            const std::string place = std::filesystem::read_symlink(entry.path(), error).string();
            CHECK(made_by_a_program(("/dev/" + entry.path().filename().string()).c_str()) ==
                  (place.find("/virtual/") != std::string::npos));
        }
    }
#endif
}

// The controllers from SDL to what the game reads: found, played, felt, pulled out and put in again. The values are
// those of SDK 0.12's driver (hid/sdl3/sdl3_input_driver.cpp).
void test_sdl_pads()
{
    using namespace rex::input;
    // Only the test's own pads: a real one on this PC stays out of it.
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x1943/1,0x1943/2,0x1943/3");
    rex::ui::SDLWindowedAppContext context;
    CHECK(context.Initialize());
    auto window = rex::ui::Window::Create(context, "pads", 320, 200);
    CHECK(window->Open());
    CHECK(SDL_InitSubSystem(SDL_INIT_GAMEPAD));
    auto first = std::make_unique<VirtualPad>("first", 1); // there before the driver starts

    std::string heard;
    auto system = std::make_unique<InputSystem>(nullptr);
    system->AddDriver(bf::reborn::create_sdl_pads());
    system->AddDriver(bf::reborn::create_idle_pad());
    system->SetDeviceAssignment(std::make_unique<SlotAssignment>());
    system->SetConnectionListener([&](std::uint32_t user, bool connected) {
        heard += (connected ? "+" : "-") + std::to_string(user);
    });
    bool active = true;
    system->SetActiveCallback([&] { return active; });
    X_INPUT_STATE state{};
    CHECK(system->GetState(0, &state) == X_ERROR_SUCCESS && heard.empty()); // before there is a window: the stand in
    system->AttachWindow(window.get());

    // The pad as it is now. SDL's events reach the driver when somebody pumps, as the program's loop does.
    const auto read = [&](std::uint32_t user = 0) {
        SDL_PumpEvents();
        state = {};
        return system->GetState(user, &state);
    };
    CHECK(read() == X_ERROR_SUCCESS && heard == "+0" && first->light == 0);
    CHECK(read(1) == X_ERROR_DEVICE_NOT_CONNECTED);
    CHECK(state.gamepad.buttons == 0 && state.gamepad.left_trigger == 0 && state.gamepad.right_trigger == 0);

    // SDL's own rule: with a window but without the keyboard's focus a press is not heard. The test's window has none.
    first->button(SDL_GAMEPAD_BUTTON_SOUTH, true);
    CHECK(read() == X_ERROR_SUCCESS && state.gamepad.buttons == 0);
    first->button(SDL_GAMEPAD_BUTTON_SOUTH, false);
    read();
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");

    // The pad as it is now: nobody pumps SDL's events meanwhile.
    {
        using bf::reborn::PadNow;
        PadNow now;
        CHECK(!bf::reborn::pad_now(false, now)); // no program's own input yet
        system->AnswerPadNow();
        CHECK(bf::reborn::pad_now(false, now) && now.sticks[2] == 0 && !now.has_gyro);
        const auto comes = [&](int axis, int value) {
            for (int i = 0; i < 200; ++i, SDL_Delay(1))
                if (bf::reborn::pad_now(false, now) && now.sticks[axis] == value)
                    return true;
            return false;
        };
        first->axis(SDL_GAMEPAD_AXIS_RIGHTX, 12345);
        CHECK(comes(2, 12345));
        first->axis(SDL_GAMEPAD_AXIS_RIGHTY, -32768);
        CHECK(comes(3, 32767) && now.sticks[2] == 12345);
        CHECK(read() == X_ERROR_SUCCESS && state.gamepad.thumb_rx == 12345); // and the game's own read has it too
        CHECK(!bf::reborn::pad_now(false, now, 1) && now.sticks[2] == 0); // nobody is the second player
        active = false;
        CHECK(!bf::reborn::pad_now(false, now));
        active = true;
        first->axis(SDL_GAMEPAD_AXIS_RIGHTX, 0);
        first->axis(SDL_GAMEPAD_AXIS_RIGHTY, 0);
        CHECK(comes(2, 0) && comes(3, -1)); // SDL counts down, XInput up
    }

    // Windows' own way to an Xbox controller's triggers: that it is found and answers, with a controller there or none.
    if (const std::unique_ptr<bf::reborn::TriggerRumble> xbox = bf::reborn::xbox_trigger_rumble())
        std::printf("the triggers through Windows: %s\n", xbox->set(0, 0, 0, 0) ? "one Xbox controller" : "no Xbox controller here");

    // Rumble in a trigger comes with a shot alone, and a DualSense's triggers with their setting.
    {
        struct Felt
        {
            Uint16 left = 0, right = 0;
            std::vector<std::uint8_t> effect;
        } felt;
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.vendor_id = 0x054C, desc.product_id = 0x0CE6; // a DualSense's
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT, desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.name = "a made up DualSense";
        desc.userdata = &felt;
        desc.Rumble = [](void *, Uint16, Uint16) { return true; };
        desc.SetLED = [](void *, Uint8, Uint8, Uint8) { return true; };
        desc.RumbleTriggers = [](void *to, Uint16 left, Uint16 right) {
            static_cast<Felt *>(to)->left = left, static_cast<Felt *>(to)->right = right;
            return true;
        };
        desc.SendEffect = [](void *to, const void *data, int size) {
            const auto *bytes = static_cast<const std::uint8_t *>(data);
            static_cast<Felt *>(to)->effect.assign(bytes, bytes + size);
            return true;
        };
        SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x1943/1,0x1943/2,0x1943/3,0x054c/0x0ce6");
        const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
        SDL_Joystick *const stick = SDL_OpenJoystick(id);
        SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);
        CHECK(read(1) == X_ERROR_SUCCESS && felt.effect.empty());
        X_INPUT_VIBRATION shake{};
        shake.left_motor_speed = 20000, shake.right_motor_speed = 40000;
        CHECK(system->SetState(1, &shake) == X_ERROR_SUCCESS && felt.right == 0);
        SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
        CHECK(read(1) == X_ERROR_SUCCESS && state.gamepad.right_trigger == 255);
        CHECK(system->SetState(1, &shake) == X_ERROR_SUCCESS && felt.right == 28000 && felt.left == 0);
        rex::cvar::SetFlagByName("bf_trigger_rumble", "false");
        CHECK(system->SetState(1, &shake) == X_ERROR_SUCCESS && felt.right == 0);
        rex::cvar::SetFlagByName("bf_trigger_rumble", "true");
        rex::cvar::SetFlagByName("bf_dualsense", "true");
        CHECK(read(1) == X_ERROR_SUCCESS && felt.effect.size() == 47 && felt.effect[0] == 0x0C && felt.effect[10] == 0x25 &&
              felt.effect[11] == 0x48 && felt.effect[21] == 0x21);
        felt.effect.clear();
        CHECK(read(1) == X_ERROR_SUCCESS && felt.effect.empty()); // once
        rex::cvar::SetFlagByName("bf_dualsense", "false");
        CHECK(read(1) == X_ERROR_SUCCESS && felt.effect.size() == 47 && felt.effect[10] == 0x05 && felt.effect[21] == 0x05);
        SDL_CloseJoystick(stick);
        SDL_DetachVirtualJoystick(id);
        CHECK(read(1) == X_ERROR_DEVICE_NOT_CONNECTED);
        SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x1943/1,0x1943/2,0x1943/3");
        heard = "+0";
    }

    // Every button of SDL's list, the paddles too.
    constexpr std::uint16_t kExpected[21] = {0x1000, 0x2000, 0x4000, 0x8000, 0x0020, 0x0400, 0x0010,
                                             0x0040, 0x0080, 0x0100, 0x0200, 0x0001, 0x0002, 0x0004,
                                             0x0008, 0x0400, 0x8000, 0x2000, 0x4000, 0x1000, 0x0400};
    for (const bool guide : {false, true})
    {
        rex::cvar::SetFlagByName("guide_button", guide ? "true" : "false");
        for (int button = 0; button < 21; ++button)
        {
            const std::uint16_t expected = kExpected[button] == 0x0400 && !guide ? 0 : kExpected[button];
            first->button(button, true);
            read();
            CHECK(state.gamepad.buttons == expected);
            // SDL holds this one down for a quarter of a second at least, by its own clock. Another one sleeps on Linux.
            const Uint64 pressed = SDL_GetTicks();
            while (button == SDL_GAMEPAD_BUTTON_GUIDE && SDL_GetTicks() < pressed + 260)
                SDL_Delay(5);
            first->button(button, false);
            read();
            CHECK(state.gamepad.buttons == 0);
        }
    }
    rex::cvar::SetFlagByName("guide_button", "false");
    first->button(SDL_GAMEPAD_BUTTON_SOUTH, true);
    first->button(SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
    read();
    CHECK(state.gamepad.buttons == 0x1004);
    const std::uint32_t packet = state.packet_number;
    CHECK(read() == X_ERROR_SUCCESS && state.packet_number == packet);
    first->button(SDL_GAMEPAD_BUTTON_SOUTH, false);
    first->button(SDL_GAMEPAD_BUTTON_DPAD_LEFT, false);
    CHECK(read() == X_ERROR_SUCCESS && state.packet_number == packet + 1);

    // The sticks to the bit, up and down turned round. The triggers from 0 to 255.
    for (const int value : {-32768, -20000, -1, 0, 1, 12345, 32767})
    {
        for (int axis = SDL_GAMEPAD_AXIS_LEFTX; axis <= SDL_GAMEPAD_AXIS_RIGHTY; ++axis)
            first->axis(static_cast<SDL_GamepadAxis>(axis), static_cast<Sint16>(value));
        read();
        const auto turned = static_cast<std::int16_t>(~value);
        CHECK(state.gamepad.thumb_lx == value && state.gamepad.thumb_ly == turned);
        CHECK(state.gamepad.thumb_rx == value && state.gamepad.thumb_ry == turned);
    }
    for (int axis = SDL_GAMEPAD_AXIS_LEFTX; axis <= SDL_GAMEPAD_AXIS_RIGHTY; ++axis)
        first->axis(static_cast<SDL_GamepadAxis>(axis), 0);
    for (const auto [value, expected] : {std::pair{-32768, 0}, {0, 128}, {16384, 192}, {32767, 255}})
    {
        first->axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, static_cast<Sint16>(value));
        read();
        CHECK(std::abs(state.gamepad.left_trigger - expected) <= 1 && state.gamepad.right_trigger == 0);
    }
    first->axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
    first->axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
    read();
    CHECK(state.gamepad.left_trigger == 0 && state.gamepad.right_trigger == 255);
    first->axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);

    // The rumble, and what the pad says of itself.
    X_INPUT_VIBRATION shake{};
    shake.left_motor_speed = 0x1234;
    shake.right_motor_speed = 0xFFFF;
    CHECK(system->SetState(0, &shake) == X_ERROR_SUCCESS && first->low == 0x1234 && first->high == 0xFFFF);
    shake = {};
    CHECK(system->SetState(0, &shake) == X_ERROR_SUCCESS && first->low == 0 && first->high == 0);
    first->refuses = true;
    shake.left_motor_speed = 0x4000;
    CHECK(system->SetState(0, &shake) == X_ERROR_FUNCTION_FAILED);
    first->refuses = false;
    CHECK(system->SetState(1, &shake) == X_ERROR_DEVICE_NOT_CONNECTED);
    X_INPUT_CAPABILITIES caps{};
    CHECK(system->GetCapabilities(0, 1, &caps) == X_ERROR_SUCCESS && caps.type == 1 && caps.sub_type == 1);
    CHECK(caps.flags == 0 && caps.gamepad.buttons == 0xF3FF && caps.vibration.left_motor_speed == 0xFFFF);

    // The keystrokes of the game's menus.
    X_INPUT_KEYSTROKE key{};
    CHECK(read() == X_ERROR_SUCCESS && system->GetKeystroke(0, 0, &key) == X_ERROR_EMPTY);
    first->button(SDL_GAMEPAD_BUTTON_SOUTH, true);
    read();
    CHECK(system->GetKeystroke(0, 0, &key) == X_ERROR_SUCCESS && key.virtual_key == 0x5800 && key.flags == 1);
    CHECK(system->GetKeystroke(0, 0, &key) == X_ERROR_EMPTY);
    first->button(SDL_GAMEPAD_BUTTON_SOUTH, false);
    read();
    CHECK(system->GetKeystroke(0, 0, &key) == X_ERROR_SUCCESS && key.virtual_key == 0x5800 && key.flags == 2);

    // Behind another window the pad is at rest for the game, and what is held comes back with the window.
    first->button(SDL_GAMEPAD_BUTTON_EAST, true);
    active = false;
    CHECK(read() == X_ERROR_SUCCESS && state.gamepad.buttons == 0);
    active = true;
    CHECK(read() == X_ERROR_SUCCESS && state.gamepad.buttons == 0x2000);
    first->button(SDL_GAMEPAD_BUTTON_EAST, false);

    // A second pad in the middle of the game, one without a cross. It keeps its number and its light when the first
    // one goes, and is the player's then. The first one comes back as the first.
    auto second = std::make_unique<VirtualPad>("second", 2, (1u << SDL_GAMEPAD_BUTTON_DPAD_UP) - 1);
    CHECK(read(1) == X_ERROR_SUCCESS && state.gamepad.buttons == 0 && heard == "+0+1");
    second->button(SDL_GAMEPAD_BUTTON_NORTH, true);
    CHECK(read(1) == X_ERROR_SUCCESS && state.gamepad.buttons == 0x8000);
    CHECK(second->light == 1);
    CHECK(system->GetCapabilities(1, 1, &caps) == X_ERROR_SUCCESS && caps.flags == X_INPUT_CAPS_NO_NAVIGATION);
    CHECK(read(0) == X_ERROR_SUCCESS && state.gamepad.buttons == 0);
    first->button(SDL_GAMEPAD_BUTTON_WEST, true);
    CHECK(read(0) == X_ERROR_SUCCESS && state.gamepad.buttons == 0x4000);
    first->unplug();
    CHECK(read(0) == X_ERROR_SUCCESS && state.gamepad.buttons == 0x8000 && heard == "+0+1-1");
    CHECK(read(1) == X_ERROR_DEVICE_NOT_CONNECTED && second->light == 1);
    first = std::make_unique<VirtualPad>("first", 1);
    CHECK(read(0) == X_ERROR_SUCCESS && state.gamepad.buttons == 0 && heard == "+0+1-1+1" && first->light == 0);
    CHECK(read(1) == X_ERROR_SUCCESS && state.gamepad.buttons == 0x8000);

    // Something with sticks that SDL has no mapping for is no pad.
    {
        VirtualPad wheel("wheel", 3, VirtualPad::kAllButtons, SDL_JOYSTICK_TYPE_THROTTLE);
        CHECK(read(2) == X_ERROR_DEVICE_NOT_CONNECTED);
    }

    // The last pad goes: the stand in is there, and the game hears that the player has no controller.
    second->unplug();
    first->unplug();
    CHECK(read(0) == X_ERROR_SUCCESS && state.gamepad.buttons == 0);
    CHECK(read(1) == X_ERROR_DEVICE_NOT_CONNECTED && (heard == "+0+1-1+1-0-1" || heard == "+0+1-1+1-1-0"));

    // The window closes under a pad, and is asked after that.
    VirtualPad last("last", 1);
    CHECK(read(0) == X_ERROR_SUCCESS && heard.ends_with("+0"));
    SDL_Event close{};
    close.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
    close.window.windowID = SDL_GetWindowID(static_cast<rex::ui::WindowSDL *>(window.get())->sdl_window());
    static_cast<rex::ui::WindowSDL *>(window.get())->handle(close);
    CHECK(!window->IsOpen());
    CHECK(system->GetState(0, &state) == X_ERROR_SUCCESS && heard.ends_with("-0"));
    system.reset();
    last.unplug();
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    SDL_ResetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS);
    SDL_ResetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT);
}

std::vector<std::string> lines_of(const std::filesystem::path &file)
{
    std::vector<std::string> out;
    std::ifstream in(file, std::ios::binary);
    for (std::string line; std::getline(in, line);)
        out.push_back(line);
    return out;
}

// Digits as #, the thread's number as one, so a line can be compared.
std::string shape_of(const std::string &line)
{
    std::string out;
    for (const char c : line)
        if (c < '0' || c > '9')
            out += c;
        else if (out.size() < 23 || out.back() != '#')
            out += '#';
    return out;
}

// First in the program: the lines of its start belong to the first file.
void test_log()
{
    using bf::reborn::LogLevel;
    const std::filesystem::path folder = "log_test";
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
#if defined(_WIN32)
    const std::string end = "\r";
#else
    const std::string end;
#endif

    REXLOG_INFO("before the file");
    bf::reborn::LogConfig config;
    config.file = folder / "deep" / "one.log";
    config.console = false;
    CHECK(bf::reborn::log_open(config));
    REXLOG_INFO("{} {:08X} {:.1f} '{}'", -7, 0x82ABCDu, 3.14159, std::string("text"));
    REXLOG_INFO("braces {{}}\n");
    REXLOG_WARN("a warning");
    REXLOG_ERROR("an error");
    REXLOG_CRITICAL("the last");
    REXLOG_DEBUG("not written");
    bf::runtime::write_log(bf::runtime::LogLevel::info, "of the runtime {}", 1u);
    bf::runtime::write_log(bf::runtime::LogLevel::info, "DbgPrint: of the game");
    bf::reborn::set_category_level("title", LogLevel::warn);
    bf::runtime::write_log(bf::runtime::LogLevel::info, "DbgPrint: hidden");
    bf::runtime::write_log(bf::runtime::LogLevel::warn, "DbgPrint: a warning");
    bf::reborn::clear_category_level("title");
    // Nothing waits for a flush: a line of info or higher is on the disk when the call returns.
    std::vector<std::string> lines = lines_of(config.file);
    const std::string time = "####-##-## ##:##:##.### ";
    CHECK(lines.size() == 9);
    if (lines.size() == 9)
    {
        CHECK(shape_of(lines[0]) == time + "I core       t# before the file" + end);
        CHECK(lines[1].ends_with(" -7 0082ABCD 3.1 'text'" + end));
        CHECK(lines[2].ends_with(" braces {}" + end));
        CHECK(shape_of(lines[3]) == time + "W core       t# a warning" + end);
        CHECK(shape_of(lines[4]) == time + "E core       t# an error" + end);
        CHECK(shape_of(lines[5]) == time + "C core       t# the last" + end);
        CHECK(shape_of(lines[6]) == time + "I cpu        t# of the runtime #" + end);
        CHECK(shape_of(lines[7]) == time + "I title      t# DbgPrint: of the game" + end);
        CHECK(shape_of(lines[8]) == time + "W title      t# DbgPrint: a warning" + end);
    }

    // With a filter a thread of the log writes, and no line goes past the filter.
    rex::SetLogFileFilter([](const std::string &line) {
        std::string out = line;
        for (std::size_t at; (at = out.find("secret")) != std::string::npos;)
            out.replace(at, 6, "hidden");
        return out;
    });
    config.file = folder / "two.log";
    CHECK(bf::reborn::log_open(config));
    std::vector<std::thread> writers;
    for (int number = 0; number < 4; ++number)
        writers.emplace_back([number] {
            for (int i = 0; i < 500; ++i)
                REXLOG_INFO("secret {} {}", number, i);
        });
    for (std::thread &one : writers)
        one.join();
    REXLOG_INFO("{}", std::string(5000, 'x') + "\nsecret end");
    CHECK(rex::DrainLogFile(std::chrono::seconds(10)));
    lines = lines_of(config.file);
    CHECK(lines.size() == 2002);
    int next[4] = {};
    int wrong = 0;
    for (std::size_t i = 0; i < lines.size() && i < 2000; ++i)
    {
        int number = -1, count = -1;
        const std::size_t at = lines[i].find("hidden ");
        if (at == std::string::npos || std::sscanf(lines[i].c_str() + at, "hidden %d %d", &number, &count) != 2 ||
            number < 0 || number > 3 || next[number]++ != count)
            ++wrong;
    }
    CHECK(wrong == 0);
    if (lines.size() == 2002)
    {
        // The filter gets 4096 characters at a time, and what is past them in one line is left out.
        const std::size_t cut = lines[2000].find('x') + 5000 - 4096;
        CHECK(lines[2000].ends_with("x [... " + std::to_string(cut) + " more characters cut]"));
        CHECK(lines[2001] == "hidden end" + end);
    }

    // The limit of a file's size, with two older files kept.
    rex::SetLogFileFilter(nullptr);
    config.file = folder / "three.log";
    config.max_bytes = 2000;
    config.max_files = 2;
    CHECK(bf::reborn::log_open(config));
    for (int i = 0; i < 200; ++i)
        REXLOG_INFO("line {:03}", i);
    bf::reborn::log_close();
    const std::vector<std::string> newest = lines_of(folder / "three.log");
    CHECK(!newest.empty() && newest.back().ends_with(" line 199" + end));
    CHECK(std::filesystem::exists(folder / "three.1.log") && std::filesystem::exists(folder / "three.2.log"));
    CHECK(!std::filesystem::exists(folder / "three.3.log"));
    for (const char *name : {"three.log", "three.1.log", "three.2.log"})
        CHECK(std::filesystem::file_size(folder / name, ignored) <= 2000);

    // The next free name of a folder.
    config = {};
    config.console = false;
    config.folder = folder;
    config.app = "game";
    CHECK(bf::reborn::log_open(config));
    CHECK(bf::reborn::log_open(config));
    CHECK(std::filesystem::exists(folder / "game_001.log") && std::filesystem::exists(folder / "game_002.log"));
    bf::reborn::log_close();
    std::filesystem::remove_all(folder, ignored);
}

// A program that dies: this one once more, with the way it dies and its log as words (last_words).
std::string g_program;

struct BadNews : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

#if defined(_WIN32)
// The log's thread gets no turn any more, as on a PC that is full. It stands where it holds nothing.
void hold_the_log()
{
    const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 one{};
    one.dwSize = sizeof(one);
    for (BOOL more = Thread32First(all, &one); more; more = Thread32Next(all, &one))
    {
        if (one.th32OwnerProcessID != GetCurrentProcessId())
            continue;
        const HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION | THREAD_SUSPEND_RESUME, FALSE, one.th32ThreadID);
        PWSTR name = nullptr;
        if (thread && SUCCEEDED(GetThreadDescription(thread, &name)) && std::wstring_view(name) == L"BF Log")
        {
            while (SuspendThread(thread) != DWORD(-1) && !rex::DrainLogFile(std::chrono::milliseconds(50)))
            {
                ResumeThread(thread);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        LocalFree(name);
        if (thread)
            CloseHandle(thread);
    }
    CloseHandle(all);
}
#endif

// Never ends: the compiler cannot know.
int run_over(int depth)
{
    volatile int here[64];
    here[depth % 64] = depth;
    return depth < 0 ? 0 : run_over(depth + 1) + here[(depth + 1) % 64];
}

int last_words(const std::string &how, const std::filesystem::path &file)
{
    bf::reborn::LogConfig config;
    config.console = false;
    config.file = file;
    config.writer_thread = how != "throw_plain";
    if (!bf::reborn::log_open(config))
        return 1;
#if defined(_WIN32)
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); // nothing for Windows' error reporting
    // Reborn's crash reports, as its InstallCrashReports sets them.
    SetUnhandledExceptionFilter([](EXCEPTION_POINTERS *info) -> LONG {
        REXLOG_ERROR("the report of 0x{:08X}", info->ExceptionRecord->ExceptionCode);
        return EXCEPTION_CONTINUE_SEARCH;
    });
    std::signal(SIGABRT, [](int) { REXLOG_ERROR("the report of an abort"); });
    _putenv_s("BF_DEV_SCRIPTED", "1"); // no message box
#else
    rex::platform::SetFatalSignalHook(
        [](int signal_number, void *, void *) { REXLOG_ERROR("the report of signal {}", signal_number); });
#endif
    bf::reborn::set_last_words({"game", "The game", how != "server"});
    if (how == "overflow" || how == "overflow_thread")
    {
#if defined(_WIN32)
        AddVectoredExceptionHandler(0, [](EXCEPTION_POINTERS *info) -> LONG {
            volatile char report[40000]; // as much stack as a report may take
            for (std::size_t i = 0; i < sizeof(report); i += 4096)
                report[i] = 0;
            if (info->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW)
                REXLOG_ERROR("the stack ran over");
            return EXCEPTION_CONTINUE_SEARCH;
        });
#endif
        if (how == "overflow")
            return run_over(1);
        std::thread([] {
            bf::runtime::keep_crash_room(); // as each thread of the game
            run_over(1);
        }).join();
    }
#if defined(_WIN32)
    if (how == "held")
    {
        REXLOG_INFO("the log's thread stands");
        if (!rex::DrainLogFile(std::chrono::seconds(20)))
            return 1;
        hold_the_log();
        REXLOG_INFO("a line that nobody writes");
        std::abort();
    }
    if (how == "full") // Windows gives this program no more memory, as on a PC whose page file is full
    {
        // The log's thread is at work first. A thread that only begins while there is no memory finds no page for its
        // stack, and Windows ends the program without a word: 7 of 100 runs before this line was here.
        REXLOG_INFO("the memory goes");
        CHECK(rex::DrainLogFile(std::chrono::seconds(20)));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        limit.ProcessMemoryLimit = std::size_t(400) << 20;
        const HANDLE job = CreateJobObjectW(nullptr, nullptr);
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit)) ||
            !AssignProcessToJobObject(job, GetCurrentProcess()))
            return 1;
        for (std::size_t size = std::size_t(64) << 20; size >= 4096; size /= 2) // until not one page is left
        {
            while (VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE))
                ;
        }
        static char *volatile kept;
        for (;;)
            kept = new char[100000]; // no room: the exception that nobody catches
    }
#endif
    if (how == "fault")
        *static_cast<volatile int *>(nullptr) = 1;
    if (how == "abort" || how == "server")
        std::abort();
    if (how == "terminate")
        std::terminate();
    std::thread([&how] {
        if (how == "throw_plain")
            throw 1943;
        throw BadNews("no more ammunition");
    }).join();
    return 0;
}

// The lines without their time and their thread.
std::vector<std::string> words_of(const char *how, const std::filesystem::path &folder)
{
    const std::filesystem::path file = folder / (std::string(how) + ".log");
#if defined(_WIN32)
    const std::string quoted = '"' + file.string() + '"';
    const intptr_t code = _spawnl(_P_WAIT, g_program.c_str(), "layer_tests", "--die", how, quoted.c_str(), nullptr);
#else
    const pid_t child = fork();
    if (!child)
    {
        execl(g_program.c_str(), "layer_tests", "--die", how, file.c_str(), nullptr);
        _exit(0);
    }
    int code = 0;
    waitpid(child, &code, 0);
#endif
    CHECK(code != 0);
    std::vector<std::string> out;
    for (const std::string &line : lines_of(file))
    {
        const std::size_t thread = line.find(" t", 24);
        const std::size_t text = thread == std::string::npos ? thread : line.find(' ', thread + 1);
        out.push_back(text == std::string::npos ? line : line.substr(text + 1));
        while (!out.back().empty() && (out.back().back() == '\r' || out.back().back() == '\n'))
            out.back().pop_back();
    }
    return out;
}

bool has(const std::vector<std::string> &lines, std::string_view text)
{
    for (const std::string &line : lines)
    {
        if (line.find(text) != std::string::npos)
            return true;
    }
    return false;
}

#if defined(_WIN32)
// How often this program had to wait for a page from a disk (HardFaultCount of Windows' list of programs).
unsigned long pages_from_disk()
{
    using Ask = LONG(WINAPI *)(ULONG, void *, ULONG, ULONG *);
    static const Ask ask = reinterpret_cast<Ask>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation")));
    static std::vector<unsigned char> list(std::size_t(8) << 20);
    ULONG size = 0;
    if (!ask || ask(5, list.data(), static_cast<ULONG>(list.size()), &size) < 0)
        return ~0ul;
    for (std::size_t at = 0;;)
    {
        ULONG next = 0, count = 0;
        ULONG64 process = 0;
        std::memcpy(&next, &list[at], sizeof(next));
        std::memcpy(&count, &list[at + 0x10], sizeof(count));
        std::memcpy(&process, &list[at + 0x50], sizeof(process));
        if (process == GetCurrentProcessId())
            return count;
        if (!next)
            return ~0ul;
        at += next;
    }
}

// Touches every page of a program's code. How many of them came from a disk.
unsigned long touch_code(const void *program)
{
    const auto *const image = static_cast<const unsigned char *>(program);
    const auto *const head = reinterpret_cast<const IMAGE_NT_HEADERS *>(
        image + reinterpret_cast<const IMAGE_DOS_HEADER *>(image)->e_lfanew);
    const unsigned char *const code = image + head->OptionalHeader.BaseOfCode;
    const unsigned long before = pages_from_disk();
    volatile unsigned char seen = 0;
    for (std::size_t at = 0; at < head->OptionalHeader.SizeOfCode; at += 4096)
        seen = code[at];
    (void)seen;
    return pages_from_disk() - before;
}
#endif

// A program that Windows never had in memory: a new copy of this one, whose cached bytes are dropped. It is only laid
// into memory as a program. Were it started, Windows would remember its pages by its name and read them itself the
// next time.
void test_read_ahead()
{
    CHECK(bf::reborn::read_program_pages() > 0);
#if defined(_WIN32)
    wchar_t own[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, own, MAX_PATH);
    const std::filesystem::path copy = std::filesystem::path(own).parent_path() / "layer_tests_cold.bin";
    pages_from_disk(); // its list is in memory from here on
    unsigned long waits[2] = {};
    for (const bool ahead : {false, true})
    {
        std::error_code failed;
        std::filesystem::copy_file(own, copy, std::filesystem::copy_options::overwrite_existing, failed);
        CHECK(!failed);
        const HANDLE file = CreateFileW(copy.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                        FILE_FLAG_NO_BUFFERING, nullptr);
        CHECK(file != INVALID_HANDLE_VALUE);
        CloseHandle(file);
        const HMODULE image = LoadLibraryExW(copy.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
        CHECK(image != nullptr);
        if (!image)
            continue;
        CHECK(!ahead || bf::reborn::read_program_pages(image) > 0);
        waits[ahead] = touch_code(image);
        FreeLibrary(image);
        std::filesystem::remove(copy, failed);
    }
    std::printf("the code of a cold program: %lu waits for a disk, %lu when it was read ahead\n", waits[0], waits[1]);
    CHECK(waits[0] > 20);
    CHECK(waits[1] <= waits[0] / 20);
#endif
}

void test_variable(const char *name, const char *value)
{
#if defined(_WIN32)
    _putenv_s(name, value); // "" takes it away
#else
    *value ? setenv(name, value, 1) : unsetenv(name);
#endif
}

// Whoever reads much from a disk that seeks takes turns with the others, in the order in which they ask, and a file is
// read there in pieces that are worth the way of the arm.
void test_disk_turns()
{
    using bf::reborn::DiskTurn, bf::reborn::disk_readers, bf::reborn::kDiskTurn;
    std::vector<int> order;
    std::vector<std::thread> readers;
    {
        const DiskTurn mine(true);
        const DiskTurn free(false); // of an SSD: nobody waits
        for (int i = 0; i < 8; ++i)
        {
            readers.emplace_back([&order, i] {
                const DiskTurn turn(true);
                order.push_back(i);
            });
            while (disk_readers() < std::size_t(i) + 2)
                std::this_thread::yield();
        }
        CHECK(order.empty());
    }
    for (std::thread &one : readers)
        one.join();
    CHECK(order.size() == 8 && std::ranges::is_sorted(order) && disk_readers() == 0);

    const std::filesystem::path file = "disk-turn-test.bin";
    std::string data(2 * kDiskTurn + 12345, '\0');
    for (std::size_t i = 0; i < data.size(); ++i)
        data[i] = char((i * 2654435761u) >> 13);
    std::ofstream(file, std::ios::binary).write(data.data(), std::streamsize(data.size()));
    for (const bool by_turns : {true, false})
    {
        test_variable("BF_DISK_TURNS", by_turns ? "1" : "0");
        CHECK(bf::reborn::reads_by_turns(".") == by_turns);
        bf::reborn::FileFront front(file);
        CHECK(front.size() == data.size() && front.have(1));
        CHECK(front.there() == (by_turns ? kDiskTurn : std::size_t(1) << 20));
        CHECK(front.have(kDiskTurn + 1) && front.there() == (by_turns ? 2 * kDiskTurn : kDiskTurn + 1));
        CHECK(front.have(data.size()) && !std::memcmp(front.data(), data.data(), data.size()));
        CHECK(!front.have(data.size() + 1) && disk_readers() == 0);

        bf::reborn::LargeReads reads(file);
        std::string got(data.size(), '\0');
        CHECK(reads.size() == data.size() && reads.piece() == (by_turns ? kDiskTurn : std::size_t(1) << 20));
        CHECK(reads.read(got.data(), 5) && reads.read(got.data() + 5, got.size() - 5) && got == data);
        CHECK(reads.read(got.data(), 0) && !reads.read(got.data(), 1) && disk_readers() == 0);
    }
    test_variable("BF_DISK_TURNS", ""); // as this PC's disk wants it
    {
        bf::reborn::LargeReads reads(file);
        std::string got(data.size(), '\0');
        CHECK(reads.read(got.data(), 7) && reads.read(got.data() + 7, got.size() - 7) && got == data);
    }
    bf::reborn::LargeReads missing("no-such-file.bin"), folder(".");
    char one;
    CHECK(!missing.size() && !missing.read(&one, 1) && missing.read(&one, 0) && !folder.size() && !folder.read(&one, 1));
    test_variable("BF_DEV_SLOW_DISK", "12,90");
    CHECK(bf::reborn::reads_by_turns(".")); // the played hard disk is one
    test_variable("BF_DEV_SLOW_DISK", "");
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
}

// A part of a start that stands is told while it does, with the read that holds it, and once more when it is over. A quick
// one is not, nor one without patience, and behind the start nobody is watched.
void test_start_parts()
{
    using namespace std::chrono_literals;
    using bf::reborn::start_part, bf::reborn::start_told, bf::reborn::start_through, bf::reborn::ReadUnderWay;
    const int before = start_told().slow;
    const auto told = [&](int count) {
        for (int i = 0; i < 500 && start_told().slow < before + count; ++i)
            std::this_thread::sleep_for(10ms);
        return start_told().slow >= before + count;
    };
    const auto says = [](std::string_view words) { return start_told().last.find(words) != std::string::npos; };
    start_part("a quick part", 1min);
    bf::reborn::start_disks(".", ".");
    start_part("a part that stands", 50ms);
    {
        const ReadUnderWay read("folder/archive.fbrb", 8000000);
        CHECK(told(2)); // after 50 ms and 150
        CHECK(says("BF start: SLOW: a part that stands takes ") && says(" so far: ") && says(" s: 8.0 MB of archive.fbrb"));
        CHECK(says("under way") && !says("folder"));
        std::this_thread::sleep_for(520ms);
    }
    start_part("the player's own time", {});
    CHECK(says("a part that stands took ") && says("the longest read took ") && !says("under way") && says("memory"));
    const int so_far = start_told().slow;
    std::this_thread::sleep_for(200ms);
    CHECK(start_told().slow == so_far && !says("quick"));
    const std::string last = start_told().last;
#if defined(_WIN32)
    CHECK(says("the disk of the game's and the player's files was busy for ")); // one disk for both here
#endif
    start_through();
    start_part("behind the start", 1ms);
    const ReadUnderWay late("late.bin", 1);
    std::this_thread::sleep_for(50ms);
    CHECK(start_told().slow == so_far && start_told().last == last);
    std::printf("a start that stood: %s\n", last.c_str());
}

void test_last_words()
{
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "bf1943_layer_last_words";
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
    std::filesystem::create_directories(folder, ignored);

#if defined(_WIN32)
    // Reborn's report first, then the player is told, once.
    using Lines = std::vector<std::string>;
    const Lines aborted = {"the report of an abort", "the program crashed: a scripted run, no message box"};
    for (const char *how : {"abort", "terminate", "throw", "throw_plain"})
        CHECK(words_of(how, folder) == aborted);
    CHECK((words_of("fault", folder) == Lines{"the report of 0xC0000005", aborted[1]}));
    CHECK((words_of("server", folder) == Lines{aborted[0], "the program crashed"}));
    CHECK((words_of("held", folder) ==
           Lines{"the log's thread stands", "a line that nobody writes", aborted[0], aborted[1]}));
    const Lines full = words_of("full", folder);
    CHECK((full == Lines{"the memory goes", "the report of 0xE06D7363", aborted[1],
                         "the PC had no memory left: Windows refused 256 MB"}));
    CHECK(bf::reborn::end_message("game", true).starts_with("This PC has no memory left, so game had to end."));
    CHECK(bf::reborn::end_message("game", false) == "game crashed. The log file has the details.");
    for (const char *how : {"overflow", "overflow_thread"})
    {
        const Lines over = words_of(how, folder);
        CHECK(over.size() == 3 && over[0] == "the stack ran over" && over[1] == "the report of 0xC00000FD");
    }
#else
    for (const char *how : {"overflow", "overflow_thread"})
        CHECK(has(words_of(how, folder), std::format("the report of signal {}", SIGSEGV)));
    CHECK(has(words_of("throw", folder), "BadNews: no more ammunition"));
    CHECK(has(words_of("throw_plain", folder), "uncaught exception of a type not derived from std::exception"));
    CHECK(has(words_of("terminate", folder), "std::terminate with no active exception"));
#endif
    std::filesystem::remove_all(folder, ignored);
}

// An app that ends where Reborn's begins to read the player's folder.
class FolderApp final : public rex::app::TitleApp
{
public:
    FolderApp(const rex::PPCImageInfo &image, bool chooses) : TitleApp("layer_tests", image), chooses_(chooses) {}

protected:
    rex::Result<void> OnConfigure(rex::SettingsRegistry &) override
    {
        if (chooses_)
            rex::cvar::SetFlagAtTitle("user_data_root", "beside_the_program");
        return {};
    }
    rex::Result<void> OnSettingsSettled(rex::SettingsRegistry &) override { std::_Exit(42); }

private:
    bool chooses_;
};

// This program once more, as a script starts one (BF_DEV_SCRIPTED=1), or a hand.
int started_by(const std::string &how, const char *file)
{
#if defined(_WIN32)
    _putenv_s("BF_DEV_SCRIPTED", how == "a hand" ? "0" : "1");
#else
    setenv("BF_DEV_SCRIPTED", how == "a hand" ? "0" : "1", 1);
#endif
    rex::cvar::SetFlagByName("log_file", file);
    if (how == "a script that names a folder")
        rex::cvar::SetFlagByName("user_data_root", "the_folder_of_a_test");
    static const rex::PPCImageInfo image{};
    FolderApp app(image, how == "a script, and the program chooses");
    return app.Init(rex::CLIArgList()) ? 1 : 2;
}

// A program that a test starts without a folder ends before it reads one. The developers' program took the documents of
// whoever uses the PC, and a test of ours played from there, twice, on 24 December 2026.
// The game's memory in a crash report. The "game" is 16 MB of which some pages can be read.
void test_crash_memory()
{
#if defined(_WIN32)
    constexpr std::size_t kSize = std::size_t(16) << 20;
    u8 *const base = static_cast<u8 *>(VirtualAlloc(nullptr, kSize, MEM_RESERVE, PAGE_NOACCESS));
    const auto commit = [&](u32 address, u32 size) { VirtualAlloc(base + address, size, MEM_COMMIT, PAGE_READWRITE); };
    const auto put = [&](u32 address, std::initializer_list<u32> words) {
        for (const u32 word : words)
        {
            const u32 turned = __builtin_bswap32(word);
            std::memcpy(base + address, &turned, 4);
            address += 4;
        }
    };
    commit(0x100000, 0x3000);  // objects
    commit(0x200000, 0x10000); // the stack
    commit(0x300000, 0x1000);  // what the objects lead to
    commit(0x400000, 0x1000);  // and what a frame of the stack does
    put(0x100010, {0x00300080, 0, 0x82D5FA80, 0x41424344, 0x00410042, 0x00000041, 0x3F800000, 0x7F7F7F7F});
    put(0x102FF8, {1, 2}); // the last words before a page that is not there
    put(0x300080, {0xDEAD0001});
    put(0x200100, {0x00400040});
    put(0x400040, {0xDEAD0002});

    PPCContext context{};
    context.r1.u64 = 0x200000;
    context.r3.u64 = 0x100010, context.r4.u64 = 0x100010; // twice the same: one line
    context.r5.u64 = 0x20;                                // no address
    context.r9.u64 = 0x102FF8, context.r30.u64 = 0x500000, context.r31.u64 = 0x100012;
    const std::string text = bf::reborn::words_at_registers(context, base);
    CHECK(text == "Game memory at the registers:\n"
                  "  at r3 00100010: 00300080 00000000 82D5FA80 text text 00000041 3F800000 7F7F7F7F 00000000 00000000 "
                  "00000000 00000000\n"
                  "  at r9 00102FF8: 00000001 00000002\n");
    CHECK(bf::reborn::words_at_registers(PPCContext{}, base).empty());

    // The dump, with each of these words in it.
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "bf1943_layer_crash_memory.dmp";
    const auto dump = [&](PPCContext *of) {
        const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        const bf::runtime::GuestThread before = bf::runtime::bind_thread({of, base});
        const bool written = bf::reborn::write_crash_dump(file, nullptr);
        bf::runtime::bind_thread(before);
        LARGE_INTEGER size{};
        GetFileSizeEx(file, &size);
        std::string bytes(static_cast<std::size_t>(size.QuadPart), '\0');
        DWORD got = 0;
        SetFilePointer(file, 0, nullptr, FILE_BEGIN);
        CHECK(written && ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr) && got == bytes.size());
        CloseHandle(file);
        return bytes;
    };
    const auto held = [&](const std::string &bytes, u32 address) { // the word there, or 0 when the dump has not got it
        void *stream = nullptr;
        ULONG length = 0;
        u32 word = 0;
        if (!MiniDumpReadDumpStream(const_cast<char *>(bytes.data()), MemoryListStream, nullptr, &stream, &length))
            return word;
        const auto *const list = static_cast<const MINIDUMP_MEMORY_LIST *>(stream);
        const u64 at = reinterpret_cast<u64>(base) + address;
        for (ULONG32 i = 0; i < list->NumberOfMemoryRanges; ++i)
        {
            const MINIDUMP_MEMORY_DESCRIPTOR &part = list->MemoryRanges[i];
            if (at >= part.StartOfMemoryRange && at + 4 <= part.StartOfMemoryRange + part.Memory.DataSize)
                std::memcpy(&word, bytes.data() + part.Memory.Rva + (at - part.StartOfMemoryRange), 4);
        }
        return u32(__builtin_bswap32(word));
    };
    put(0x100800, {0xDEAD0003}); // too far from every register
    {
        const std::string some = dump(&context);
        CHECK(held(some, 0x100010) == 0x00300080 && held(some, 0x300080) == 0xDEAD0001);
        CHECK(held(some, 0x200100) == 0x00400040 && held(some, 0x400040) == 0xDEAD0002);
        CHECK(held(some, 0x102FFC) == 2 && held(some, 0x100800) == 0);
    }
    {
        const std::string none = dump(nullptr); // no thread of the game
        CHECK(!none.empty() && held(none, 0x100010) == 0);
    }
    {
        test_variable("BF_CRASH_MEMORY", "all");
        const std::string all = dump(nullptr);
        test_variable("BF_CRASH_MEMORY", "");
        CHECK(held(all, 0x100800) == 0xDEAD0003 && held(all, 0x400040) == 0xDEAD0002);
        // Not the whole room of 4 GB. What the stacks point at comes on top, 3 to 9 MB from one moment to the next.
        CHECK(all.size() > 0x15000 && all.size() < (std::size_t(64) << 20));
    }
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    VirtualFree(base, 0, MEM_RELEASE);
#endif
}

void test_folder_of_a_test()
{
    const std::filesystem::path file = std::filesystem::absolute("folder_of_a_test.log");
    const std::filesystem::path said = std::filesystem::absolute("folder_of_a_test.txt");
    std::error_code ignored;
    for (const auto &[how, code] : {std::pair{"a script", 3}, {"a script that names a folder", 42},
                                    {"a script, and the program chooses", 42}, {"a hand", 42}})
    {
        std::filesystem::remove(file, ignored);
        std::string words = std::format("\"{}\" --started-by \"{}\" \"{}\" 2>\"{}\"", g_program, how, file.string(),
                                        said.string());
#if defined(_WIN32)
        words = '"' + words + '"'; // cmd takes the outer pair away
        CHECK(std::system(words.c_str()) == code);
#else
        const int ended = std::system(words.c_str());
        CHECK(WIFEXITED(ended) && WEXITSTATUS(ended) == code);
#endif
        for (const std::filesystem::path &told : {file, said})
            CHECK(has(lines_of(told), "a test must name its folder") == (code == 3));
    }
    std::filesystem::remove(file, ignored);
    std::filesystem::remove(said, ignored);
}

// A program that is asked from outside to end while its tick has files to write (this one once more).
int stopped(const std::filesystem::path &folder)
{
    static std::atomic<bool> asked{false};
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(20));
        std::_Exit(3);
    }).detach();
    bf::reborn::hear_stop_signals([] {
        asked = true;
        asked.notify_all();
    });
#if defined(_WIN32)
    _putenv_s("BF_DEV_SLOW_FILES", "100");
    if (!GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, GetCurrentProcessId()))
        std::_Exit(43); // no console
#else
    setenv("BF_DEV_SLOW_FILES", "100", 1);
    raise(SIGTERM);
#endif
    asked.wait(false);
    for (const char *line : {"one\n", "two\n", "three\n"})
    {
        bf::reborn::tick_files::append_text(folder / "events.txt", line, line[0] == 'o');
        bf::reborn::tick_files::write_text(folder / "match.txt", line);
    }
    std::_Exit(bf::reborn::tick_files::finish_all() ? 42 : 1);
}

void test_stop()
{
    const std::filesystem::path folder = "stop_test";
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
#if defined(_WIN32)
    // In a group of its own, so that nobody else gets the signal.
    std::string words = '"' + g_program + "\" --stop stop_test";
    STARTUPINFOA start = {sizeof(start)};
    PROCESS_INFORMATION child = {};
    CHECK(CreateProcessA(nullptr, words.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &start,
                         &child));
    DWORD code = 0;
    WaitForSingleObject(child.hProcess, 30000);
    GetExitCodeProcess(child.hProcess, &code);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    if (code == 43)
        return;
    const std::string end = "\r\n";
#else
    const pid_t child = fork();
    if (!child)
    {
        execl(g_program.c_str(), "layer_tests", "--stop", "stop_test", nullptr);
        _exit(0);
    }
    int code = 0;
    waitpid(child, &code, 0);
    code = WIFEXITED(code) ? WEXITSTATUS(code) : -1;
    const std::string end = "\n";
#endif
    CHECK(code == 42);
    const auto holds = [](const std::filesystem::path &file) {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    CHECK(holds(folder / "events.txt") == "one" + end + "two" + end + "three" + end);
    CHECK(holds(folder / "match.txt") == "three" + end);
    std::filesystem::remove_all(folder, ignored);
}

// One start of a program with a player's folder, for test_second_start. 10: another one runs with it already.
int one_start(const std::string_view how, const std::filesystem::path &folder, int patience_ms, int lives_ms)
{
    if (bf::reborn::runs_already(folder, std::chrono::milliseconds(patience_ms)))
        return 10;
#if defined(_WIN32)
    using namespace std::chrono_literals;
    if (how != "unseen") // where nobody sees it, and it takes nobody's keyboard
        CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"A game of a test", WS_POPUP | WS_VISIBLE, -32000,
                        -32000, 10, 10, nullptr, nullptr, nullptr, nullptr);
    if (how == "leaves")
        bf::reborn::give_way_to_the_next_start();
    if (how == "silent")
        std::this_thread::sleep_for(6s); // Windows calls a window silent after five seconds
    std::ofstream(folder / "ready.txt") << how;
    for (const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(lives_ms);
         std::chrono::steady_clock::now() < until; std::this_thread::sleep_for(10ms))
        for (MSG message; how != "silent" && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);)
            DispatchMessageW(&message);
#endif
    return 11;
}

// A second double click brings the window of the game that runs to the front, and never leaves a player without a game.
void test_second_start()
{
#if defined(_WIN32)
    using Clock = std::chrono::steady_clock;
    const auto begin = [](const std::string &how, const std::filesystem::path &folder, int patience_ms, int lives_ms,
                          DWORD flags = 0) {
        std::error_code ignored;
        std::filesystem::create_directories(folder, ignored);
        std::string words = std::format("\"{}\" --one-start {} \"{}\" {} {}", g_program, how, folder.string(), patience_ms,
                                        lives_ms);
        STARTUPINFOA start = {sizeof(start)};
        PROCESS_INFORMATION child = {};
        CHECK(CreateProcessA(nullptr, words.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr, &start, &child));
        CloseHandle(child.hThread);
        return child.hProcess;
    };
    const auto end = [](HANDLE child) {
        DWORD code = 0;
        WaitForSingleObject(child, 30000);
        GetExitCodeProcess(child, &code);
        CloseHandle(child);
        return int(code);
    };
    const auto ready = [](const std::filesystem::path &folder) {
        for (int i = 0; i < 1500 && !std::filesystem::exists(folder / "ready.txt"); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    };
    const std::filesystem::path root = std::filesystem::absolute("second_start_test");
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    test_variable("BF_DEV_SCRIPTED", "1"); // so no window comes to the front of whoever uses this PC
    test_variable("BF_TWICE", "0");        // these programs have words on their command lines
    const HANDLE silent = begin("silent", root / "silent", 0, 60000); // it must outlive all that comes before its check
    {
        const HANDLE first = begin("shown", root / "one", 0, 4000);
        ready(root / "one");
        CHECK(end(begin("shown", root / "one", 20000, 0)) == 10);
        CHECK(end(begin("shown", root / "one" / ".." / "ONE", 20000, 0)) == 10); // the same folder
        CHECK(end(begin("shown", root / "two", 20000, 0)) == 11);                 // another one
        for (const char *const as_before : {"1", ""})
        {
            test_variable("BF_TWICE", as_before);
            CHECK(end(begin("shown", root / "one", 20000, 0)) == 11);
        }
        test_variable("BF_TWICE", "0");
        CHECK(end(first) == 11);
        CHECK(end(begin("shown", root / "one", 20000, 0)) == 11); // nothing of it is left
    }
    {
        const auto began = Clock::now();
        const HANDLE first = begin("leaves", root / "leaving", 0, 1500);
        ready(root / "leaving");
        const HANDLE second = begin("shown", root / "leaving", 20000, 0);
        CHECK(WaitForSingleObject(second, 300) == WAIT_TIMEOUT && WaitForSingleObject(first, 0) == WAIT_TIMEOUT);
        CHECK(end(second) == 11 && WaitForSingleObject(first, 0) == WAIT_OBJECT_0);
        CHECK(end(first) == 11 && Clock::now() - began < std::chrono::seconds(15));
    }
    {
        const HANDLE first = begin("unseen", root / "unseen", 0, 3000);
        ready(root / "unseen");
        CHECK(end(begin("shown", root / "unseen", 500, 0)) == 11 && WaitForSingleObject(first, 0) == WAIT_TIMEOUT);
        end(first);
    }
    {
        // One that has ended and never signals it, as when the graphics driver keeps one of its threads. Here it is a
        // debugger that keeps it, by not answering its last event.
        const HANDLE first = begin("unseen", root / "held", 0, 0, DEBUG_ONLY_THIS_PROCESS);
        DEBUG_EVENT event = {};
        while (WaitForDebugEvent(&event, 30000) && event.dwDebugEventCode != EXIT_PROCESS_DEBUG_EVENT)
        {
            if (event.dwDebugEventCode == CREATE_PROCESS_DEBUG_EVENT)
                CloseHandle(event.u.CreateProcessInfo.hFile);
            if (event.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT)
                CloseHandle(event.u.LoadDll.hFile);
            ContinueDebugEvent(event.dwProcessId, event.dwThreadId, DBG_CONTINUE);
        }
        DWORD code = 0;
        CHECK(WaitForSingleObject(first, 0) == WAIT_TIMEOUT && GetExitCodeProcess(first, &code) && code == 11);
        const auto began = Clock::now();
        CHECK(end(begin("shown", root / "held", 20000, 0)) == 11 && Clock::now() - began < std::chrono::seconds(10));
        CHECK(WaitForSingleObject(first, 0) == WAIT_TIMEOUT);
        ContinueDebugEvent(event.dwProcessId, event.dwThreadId, DBG_CONTINUE);
        end(first);
    }
    ready(root / "silent");
    CHECK(end(begin("shown", root / "silent", 500, 0)) == 11 && WaitForSingleObject(silent, 0) == WAIT_TIMEOUT);
    TerminateProcess(silent, 11);
    end(silent);
    test_variable("BF_TWICE", "");
    test_variable("BF_DEV_SCRIPTED", "");
    std::filesystem::remove_all(root, ignored);
#else
    CHECK(!bf::reborn::runs_already("."));
#endif
}

// An update while programs that ended and cannot leave still hold the files of the updates before it (patch 0086). A program's
// file that runs can be renamed and not deleted, one that somebody has open without a leave to delete it can neither.
void test_update_files()
{
#if defined(_WIN32)
    namespace fs = std::filesystem;
    using namespace bf1943::update;
    const fs::path root = fs::absolute("update_test"), from = root / "new", to = root / "game";
    std::error_code ignored;
    fs::remove_all(root, ignored);
    fs::create_directories(from);
    fs::create_directories(to / "data");
    const auto holds = [](const fs::path &file) {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const std::string library = holds(fs::absolute("SDL3.dll"));
    CHECK(library.size() > 100000);
    const auto put = [&](const fs::path &folder, const std::string &version) {
        fs::create_directories(folder / "data");
        std::ofstream(folder / "a.dll", std::ios::binary) << library << version;
        std::ofstream(folder / "data" / "b.txt", std::ios::binary) << version;
    };
    const std::vector<std::string> paths = {"a.dll", "data/b.txt"};
    Manifest list;
    for (const std::string &path : paths)
        list.files.push_back({path, 0, ""});
    const auto is = [&](const std::string &version) {
        return holds(to / "a.dll") == library + version && holds(to / "data" / "b.txt") == version;
    };
    const auto names = [&] {
        std::set<std::string> all;
        for (const auto &entry : fs::recursive_directory_iterator(to))
            if (entry.is_regular_file())
                all.insert(entry.path().filename().string());
        return all;
    };
    const auto runs = [&] { // as the DLL of a program that is held
        return LoadLibraryExW((to / "a.dll").c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    };
    put(to, "1");
    std::vector<HMODULE> held;
    const std::set<std::string> whole = {"a.dll", "b.txt"};
    std::set<std::string> now = whole;
    for (const char *const old : {"a.dll.old", "a.dll.old2", "a.dll.old3"}) // an update behind each of three such programs
    {
        held.push_back(runs());
        CHECK(held.back() != nullptr);
        const std::string version = std::to_string(held.size() + 1);
        put(from, version);
        std::vector<fs::path> on_disk; // patch 0091: the program's part before its name, the name before the old copy goes
        bf::reborn::testing::on_disk = &on_disk;
        CHECK(InstallFiles(from, to, paths).outcome == Outcome::kOk && is(version));
        bf::reborn::testing::on_disk = nullptr;
        CHECK((on_disk == std::vector<fs::path>{to / "a.dll.new", to / "a.dll"}));
        now.insert(old);
        CHECK(names() == now && RemoveOldCopies(to, list) == int(held.size()) && names() == now);
    }
    CHECK(Unlisted(to, list, Protected({})).empty());
    // A fourth finds no name left, and one in the middle can neither be renamed nor deleted: all is as it was.
    held.push_back(runs());
    put(from, "5");
    InstallResult result = InstallFiles(from, to, paths);
    CHECK(result.outcome == Outcome::kInUse && result.path == "a.dll" && is("4") && names() == now);
    for (HMODULE &one : held)
        FreeLibrary(one);
    CHECK(RemoveOldCopies(to, list) == 0 && names() == whole);
    const HMODULE again = runs();
    const HANDLE open = CreateFileW((to / "data" / "b.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    result = InstallFiles(from, to, paths);
    CHECK(result.outcome == Outcome::kInUse && result.path == "data/b.txt" && is("4") && names() == whole);
    CloseHandle(open);
    CHECK(InstallFiles(from, to, paths).outcome == Outcome::kOk && is("5"));
    FreeLibrary(again);
    CHECK(RemoveOldCopies(to, list) == 0 && names() == whole);
    fs::remove_all(root, ignored);
#endif
}

} // namespace

// The event's hour by the clocks of the world, in the menu's languages.
void test_countdown()
{
    namespace event = bf::reborn::event_countdown;
    CHECK(event::kStart.time_since_epoch().count() == 1799006400);
    const auto in = [](const char *zone, int language) {
#if defined(_WIN32)
        _putenv_s("TZ", zone);
        _tzset();
#else
        setenv("TZ", zone, 1);
        tzset();
#endif
        bf1943::lang::g_language = bf1943::lang::Lang(language);
        return event::when();
    };
    CHECK(in("GMT0BST", 0) == "Sunday 3 January, 20:00");
    CHECK(in("EST5EDT", 0) == "Sunday 3 January, 15:00");
    CHECK(in("PST8PDT", 4) == "Domingo 3 de enero, 12:00");
    CHECK(in("CET-1CEST", 2) == "Sonntag, 3. Januar, 21:00");
    CHECK(in("CET-1CEST", 1) == "Dimanche 3 janvier, 21:00");
    CHECK(in("CET-1CEST", 3) == "Domenica 3 gennaio, 21:00");
    CHECK(in("JST-9", 5) == "1月4日（月） 05:00");
    CHECK(in("IST-5:30", 0) == "Monday 4 January, 01:30");
    const std::string there = event::mark();
    in("GMT0BST", 0);
    if (event::now().phase != event::Phase::kNone)
        CHECK(there != event::mark() && !there.empty());
    else
        CHECK(event::mark().empty());
#if defined(_WIN32)
    _putenv_s("TZ", "");
    _tzset();
#else
    unsetenv("TZ");
    tzset();
#endif
}

int main(int argc, char **argv)
{
    if (argc == 3 && std::string_view(argv[1]) == "--stop")
        return stopped(argv[2]);
    if (argc == 4 && std::string_view(argv[1]) == "--die")
        return last_words(argv[2], argv[3]);
    if (argc == 4 && std::string_view(argv[1]) == "--started-by")
        return started_by(argv[2], argv[3]);
    if (argc == 6 && std::string_view(argv[1]) == "--one-start")
        return one_start(argv[2], argv[3], std::atoi(argv[4]), std::atoi(argv[5]));
    g_program = argv[0];
    test_log();
    test_last_words();
    test_crash_memory();
    test_folder_of_a_test();
    test_second_start();
    test_update_files();
    test_read_ahead();
    test_disk_turns();
    test_start_parts();
    test_stop();
    bf::reborn::set_log_level(bf::reborn::LogLevel::warn);
    test_kernel();
    test_readable();
    test_held_memory();
    test_small_parts();
    test_checksum();
    test_unpack();
    test_input_imports();
    test_title_language();
    test_stick_look();
    test_seat_look();
    test_pads();
    test_keys();
    test_taps();
    test_wheel();
    test_shortcut_keys();
    test_setting_names();
    test_own_defaults();
    test_before_graphics();
    test_start_guard();
    test_start_options();
    test_old_storage();
    test_frame_beat();
    test_web_file();
    test_mp4();
    test_film_colours();
    test_pointer();
    test_resting_menu();
    test_countdown();
    test_player_file();
    test_match_address();
    test_player_file_copy();
    test_whole_files();
    test_cache_keeper();
    test_cache_strangers();
    test_old_cache();
    test_game_files();
    test_level_making();
    test_player_folder();
    test_tick_files();
    test_christmas_host();
    test_physical_sizes();
    test_full_screen_decisions();
    test_surface_size();
    test_message_box();
    test_waker();
    test_window_and_overlay();
    test_start();
    test_sdl_pads(); // first: the next one lets SDL hear a pad without the focus
    test_pad_in_hand();
    test_controllers();
    std::printf("layer tests: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

#endif

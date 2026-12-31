// Platform core, system group (task T-0173): host tests of system_core, without the game and without ReXGlue, on
// Windows and Linux. A buffer stands for guest memory. The expected values are ReXGlue's (read in the SDK copy's
// xboxkrnl_rtl.cpp); for each entry a model written from that reading is run on random cases beside fixed ones.

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "../system_core.h"

namespace sy = bf::platform::system;

namespace {

int g_checks = 0;
int g_failed = 0;

void check_true(bool ok, int line, const char *what)
{
    ++g_checks;
    if (!ok) {
        ++g_failed;
        if (g_failed < 30)
            std::printf("FAIL line %d: %s\n", line, what);
    }
}

#define CHECK(...) check_true(bool(__VA_ARGS__), __LINE__, #__VA_ARGS__)

struct Memory {
    std::vector<sy::u8> bytes = std::vector<sy::u8>(0x20000, 0xCD);
    sy::Guest g{bytes.data()};
    void text(sy::u32 at, const std::string &s) { std::memcpy(g.ptr(at), s.c_str(), s.size() + 1); }
};

sy::u32 rng_state = 1943;
sy::u32 rng()
{
    rng_state = rng_state * 1103515245u + 12345u;
    return rng_state >> 8;
}

void test_init_ansi_string()
{
    Memory m;
    m.text(0x1000, "game:/default.xex");
    sy::rtl_init_ansi_string(m.g, 0x100, 0x1000);
    CHECK(m.g.load16(0x100) == 17 && m.g.load16(0x102) == 18 && m.g.load32(0x104) == 0x1000);
    m.text(0x1000, "");
    sy::rtl_init_ansi_string(m.g, 0x100, 0x1000);
    CHECK(m.g.load16(0x100) == 0 && m.g.load16(0x102) == 1 && m.g.load32(0x104) == 0x1000);
    sy::rtl_init_ansi_string(m.g, 0x100, 0);
    CHECK(m.g.load16(0x100) == 0 && m.g.load16(0x102) == 0 && m.g.load32(0x104) == 0);
    // 70000 bytes: the u16 fields wrap, as ReXGlue's casts do.
    std::vector<sy::u8> mem(0x30000, 'b');
    std::memset(mem.data() + 0x10, 'a', 70000);
    mem[0x10 + 70000] = 0;
    sy::Guest h{mem.data()};
    sy::rtl_init_ansi_string(h, 0x28000, 0x10);
    const sy::u16 length = sy::u16(70000);
    CHECK(h.load16(0x28000) == length && h.load16(0x28002) == sy::u16(length + 1) && h.load32(0x28004) == 0x10);
}

void test_compare_string_n()
{
    Memory m;
    m.text(0x1000, "Levels/Wake");
    m.text(0x2000, "levels/wake_island");
    CHECK(sy::rtl_compare_string_n(m.g, 0x1000, 11, 0x2000, 11, 1) == 0);
    CHECK(sy::rtl_compare_string_n(m.g, 0x1000, 11, 0x2000, 11, 0) != 0);
    CHECK(int(sy::rtl_compare_string_n(m.g, 0x1000, 11, 0x2000, 11, 0)) < 0);  // 'L' < 'l'
    CHECK(sy::rtl_compare_string_n(m.g, 0x1000, 0, 0x2000, 0, 0) == 0);
    // 0xFFFF is the string's own length: 11 against 6, then 11 against 18.
    CHECK(sy::rtl_compare_string_n(m.g, 0x1000, 0xFFFF, 0x2000, 6, 1) == 0);
    CHECK(sy::rtl_compare_string_n(m.g, 0x1000, 0xFFFF, 0x2000, 0xFFFF, 1) == 0);
    CHECK(sy::rtl_compare_string_n(m.g, 0x1000, 12, 0x2000, 0xFFFF, 1) != 0);
    // Random strings against the host's own compare, as ReXGlue calls it.
    const char letters[] = "aAbBzZ_/09";
    for (int round = 0; round < 20000; ++round) {
        std::string a, b;
        for (sy::u32 i = rng() % 12; i; --i)
            a.push_back(letters[rng() % 10]);
        b = a.substr(0, rng() % (a.size() + 1));
        for (sy::u32 i = rng() % 4; i; --i)
            b.push_back(letters[rng() % 10]);
        m.text(0x1000, a);
        m.text(0x2000, b);
        const sy::u32 l1 = rng() % 4 == 0 ? 0xFFFF : rng() % 14;
        const sy::u32 l2 = rng() % 4 == 0 ? 0xFFFF : rng() % 14;
        const sy::u32 ci = rng() % 2;
        const std::size_t n = std::min<std::size_t>(l1 == 0xFFFF ? a.size() : l1, l2 == 0xFFFF ? b.size() : l2);
        int want;
        if (ci) {
            std::string la = a, lb = b;
            for (auto &c : la)
                c = char(std::tolower(static_cast<unsigned char>(c)));
            for (auto &c : lb)
                c = char(std::tolower(static_cast<unsigned char>(c)));
            want = std::strncmp(la.c_str(), lb.c_str(), n);
        } else {
            want = std::strncmp(a.c_str(), b.c_str(), n);
        }
        const int got = int(sy::rtl_compare_string_n(m.g, 0x1000, l1, 0x2000, l2, ci));
        CHECK((got < 0) == (want < 0) && (got > 0) == (want > 0));
        if (!ci)
            CHECK(got == want);  // the same host call, so the same value
    }
}

void test_multi_byte_and_unicode()
{
    Memory m;
    for (int round = 0; round < 3000; ++round) {
        const sy::u32 dest_bytes = rng() % 40, src_bytes = rng() % 40;
        const sy::u32 written = rng() % 3 == 0 ? 0 : 0x300;
        std::vector<sy::u8> src(64);
        for (auto &b : src)
            b = sy::u8(rng());
        std::memcpy(m.g.ptr(0x1000), src.data(), src.size());
        std::memset(m.g.ptr(0x2000), 0xEE, 128);
        m.g.store32(0x300, 0xAAAAAAAA);
        CHECK(sy::rtl_multi_byte_to_unicode_n(m.g, 0x2000, dest_bytes, written, 0x1000, src_bytes) == 0);
        const sy::u32 count = std::min(dest_bytes / 2, src_bytes);
        for (sy::u32 i = 0; i < count; ++i)
            CHECK(m.g.load16(0x2000 + i * 2) == src[i]);
        CHECK(*m.g.ptr(0x2000 + count * 2) == 0xEE);
        CHECK(m.g.load32(0x300) == (written ? count * 2 : 0xAAAAAAAAu));

        std::vector<sy::u16> units(32);
        for (auto &u : units)
            u = sy::u16(rng() % 3 == 0 ? rng() : rng() % 256);
        for (sy::u32 i = 0; i < units.size(); ++i)
            m.g.store16(0x1000 + i * 2, units[i]);
        std::memset(m.g.ptr(0x2000), 0xEE, 128);
        m.g.store32(0x300, 0xAAAAAAAA);
        CHECK(sy::rtl_unicode_to_multi_byte_n(m.g, 0x2000, dest_bytes, written, 0x1000, src_bytes) == 0);
        const sy::u32 count2 = std::min(src_bytes / 2, dest_bytes);
        for (sy::u32 i = 0; i < count2; ++i)
            CHECK(*m.g.ptr(0x2000 + i) == (units[i] < 256 ? units[i] : '?'));
        CHECK(*m.g.ptr(0x2000 + count2) == 0xEE);
        CHECK(m.g.load32(0x300) == (written ? count2 : 0xAAAAAAAAu));
    }
}

}  // namespace

// NtDeviceIoControlFile and IoCreateDevice, from ReXGlue's xboxkrnl_io.cpp.
struct CountingAllocator final : sy::GuestAllocator {
    sy::u32 next = 0x8000;
    std::vector<sy::u32> sizes;
    sy::u32 alloc(sy::u32 size) override
    {
        sizes.push_back(size);
        const sy::u32 at = next;
        next += (size + 0x1F) & ~0x1Fu;
        return at;
    }
};

void test_io_devices()
{
    Memory m;
    // The drive geometry: 0xFF000 / 512 sectors, 512 bytes each, in the Xbox byte order.
    CHECK(sy::nt_device_io_control_file(m.g, 0x80, 0x70000, 0x100, 8) == sy::status::success);
    CHECK(m.g.load32(0x100) == 0x7F8 && m.g.load32(0x104) == 0x200);
    CHECK(m.g.load32(0x80) == 0 && m.g.load32(0x84) == 8 && m.g.load32(0x88) == 0xCDCDCDCD);
    CHECK(m.g.ptr(0x100)[2] == 0x07 && m.g.ptr(0x100)[3] == 0xF8);
    CHECK(m.g.load32(0x108) == 0xCDCDCDCD);
    // Too short: nothing written.
    CHECK(sy::nt_device_io_control_file(m.g, 0x90, 0x70000, 0x200, 7) == sy::status::buffer_too_small);
    CHECK(m.g.load32(0x200) == 0xCDCDCDCD && m.g.load32(0x90) == 0xCDCDCDCD);
    // The partition information: offset 0 and length 0xFF000, 64 bit each.
    CHECK(sy::nt_device_io_control_file(m.g, 0x80, 0x74004, 0x300, 0x10) == sy::status::success);
    CHECK(m.g.load32(0x80) == 0 && m.g.load32(0x84) == 0x10);
    CHECK(m.g.load32(0x300) == 0 && m.g.load32(0x304) == 0);
    CHECK(m.g.load32(0x308) == 0 && m.g.load32(0x30C) == 0xFF000);
    CHECK(m.g.load32(0x310) == 0xCDCDCDCD);
    CHECK(sy::nt_device_io_control_file(m.g, 0, 0x74004, 0x400, 0xF) == sy::status::buffer_too_small);
    CHECK(m.g.load32(0x400) == 0xCDCDCDCD);
    // Any other code, a long buffer or not.
    CHECK(sy::nt_device_io_control_file(m.g, 0x90, 0x70001, 0x500, 0x100) == sy::status::invalid_parameter);
    CHECK(sy::nt_device_io_control_file(m.g, 0x90, 0, 0x500, 0x100) == sy::status::invalid_parameter);
    CHECK(m.g.load32(0x500) == 0xCDCDCDCD && m.g.load32(0x90) == 0xCDCDCDCD);
    // No I/O status block.
    CHECK(sy::nt_device_io_control_file(m.g, 0, 0x70000, 0x500, 8) == sy::status::success);
    CHECK(m.g.load32(0) == 0xCDCDCDCD);

    // IoCreateDevice: a cleared block of 0x24, then a block of 0x1000 whose address goes at 0x18 of the first.
    CountingAllocator heap;
    CHECK(sy::io_create_device(m.g, heap, 0x600) == sy::status::success);
    CHECK(heap.sizes.size() == 2 && heap.sizes[0] == 0x24 && heap.sizes[1] == 0x1000);
    CHECK(m.g.load32(0x600) == 0x8000);
    bool cleared = true;
    for (sy::u32 i = 0; i < 0x24; ++i)
        cleared = cleared && (i >= 0x18 && i < 0x1C ? true : m.g.ptr(0x8000)[i] == 0);
    CHECK(cleared);
    CHECK(m.g.load32(0x8000 + 0x18) == 0x8040);
    CHECK(m.g.ptr(0x8024)[0] == 0xCD);  // nothing past the first block is cleared
    CHECK(m.g.ptr(0x8040)[0] == 0xCD);  // the second block is not cleared here
    // Each call makes new blocks.
    CHECK(sy::io_create_device(m.g, heap, 0x604) == sy::status::success);
    CHECK(m.g.load32(0x604) == 0x9040 && m.g.load32(0x9040 + 0x18) == 0x9080);

    CHECK(sy::io_dismount_volume_by_file_handle() == 0 && sy::stfs_create_device() == 0 &&
          sy::stfs_control_device() == 0);
}

// The second part: the debug, crypt, config, terminate and link entries, against a recording of their effects.
struct RecordingEffects final : sy::Effects {
    std::vector<std::pair<Level, std::string>> lines;
    int breaks = 0;
    bool debugger = false;
    std::vector<TitleEnd> ends;
    struct Thread {
        sy::u32 id;
        std::string name;
    };
    std::vector<Thread> threads{{1, "Main XThread"}, {7, "worker"}};
    sy::u32 current_id = 7;

    void log(Level level, const std::string &text) override { lines.emplace_back(level, text); }
    void debug_break() override { ++breaks; }
    bool debugger_attached() override { return debugger; }
    void end_title(TitleEnd reason) override { ends.push_back(reason); }
    bool set_thread_name(sy::u32 thread_id, const std::string &name, sy::u32 *found_id) override
    {
        const sy::u32 id = thread_id == 0xFFFFFFFFu ? current_id : thread_id;
        for (auto &t : threads) {
            if (t.id == id) {
                t.name = name;
                *found_id = id;
                return true;
            }
        }
        return false;
    }
};

struct RecordingLinks final : sy::Links {
    std::vector<std::pair<std::string, std::string>> links;
    void add_link(const std::string &name, const std::string &target) override
    {
        for (const auto &l : links)
            if (l.first == name)
                return;
        links.emplace_back(name, target);
    }
    bool remove_link(const std::string &name) override
    {
        for (auto it = links.begin(); it != links.end(); ++it) {
            bool same = it->first.size() == name.size();
            for (std::size_t i = 0; same && i < name.size(); ++i)
                same = std::tolower(static_cast<unsigned char>(it->first[i])) ==
                       std::tolower(static_cast<unsigned char>(name[i]));
            if (same) {
                links.erase(it);
                return true;
            }
        }
        return false;
    }
};

void test_debug_entries()
{
    RecordingEffects e;
    sy::dbg_break_point(e);
    CHECK(e.breaks == 1 && e.lines.empty());

    sy::ke_bug_check_ex(e, 0xDE, 1, 0x8200ABCD, 0xFFFFFFFF, 0);
    CHECK(e.breaks == 1 && e.lines.size() == 1 && e.lines[0].first == sy::Effects::Level::error);
    CHECK(e.ends.size() == 1 && e.ends[0] == sy::Effects::TitleEnd::bug_check);
    CHECK(e.lines[0].second == "*** STOP: 0x000000DE (0x00000001, 0x8200ABCD, 0xFFFFFFFF, 0x00000000)");
    e.debugger = true;  // the break is for a debugger only
    sy::ke_bug_check(e, 0xC0000005);
    CHECK(e.breaks == 2 && e.lines.size() == 2);
    CHECK(e.ends.size() == 2 && e.ends[1] == sy::Effects::TitleEnd::bug_check);
    CHECK(e.lines[1].second == "*** STOP: 0xC0000005 (0x00000000, 0x00000000, 0x00000000, 0x00000000)");

    sy::hal_return_to_firmware(e, 1);
    CHECK(e.ends.size() == 3 && e.ends[2] == sy::Effects::TitleEnd::hard_exit && e.lines.size() == 3);
    CHECK(e.lines[2].first == sy::Effects::Level::info &&
          e.lines[2].second == "Title requested a return to firmware");
    sy::hal_return_to_firmware(e, 2);  // any routine ends the title
    CHECK(e.ends.size() == 4 && e.ends[3] == sy::Effects::TitleEnd::hard_exit && e.breaks == 2);
}

void test_raise_exception()
{
    Memory m;
    RecordingEffects e;
    // SetThreadName of thread 1, with bytes to replace.
    m.g.store32(0x100 + 0x00, sy::kExceptionSetThreadName);
    m.g.store32(0x100 + 0x04, 1);
    m.g.store32(0x100 + 0x0C, 0x82123456);
    m.g.store32(0x100 + 0x10, 4);
    m.g.store32(0x100 + 0x14, 0x1000);
    m.g.store32(0x100 + 0x18, 0x400);
    m.g.store32(0x100 + 0x1C, 1);
    const char raw[] = {'R', 'e', 'n', 'd', 'e', 'r', '\x1F', '\x7F', '\x80', '\xFF', ' ', 'A', 0};
    std::memcpy(m.g.ptr(0x400), raw, sizeof raw);
    sy::rtl_raise_exception(m.g, e, 0x100);
    CHECK(e.breaks == 0 && e.threads[0].name == "Render?\x7F?? A");
    CHECK(e.lines.size() == 1 && e.lines[0].second == "SetThreadName(1, Render?\x7F?? A)");
    // The calling thread.
    m.g.store32(0x100 + 0x1C, 0xFFFFFFFF);
    m.text(0x400, "Audio");
    sy::rtl_raise_exception(m.g, e, 0x100);
    CHECK(e.threads[1].name == "Audio" && e.lines.size() == 2 && e.lines[1].second == "SetThreadName(7, Audio)");
    // No such thread: nothing named, nothing logged.
    m.g.store32(0x100 + 0x1C, 99);
    sy::rtl_raise_exception(m.g, e, 0x100);
    CHECK(e.lines.size() == 2 && e.breaks == 0);
    // A name pointer of 0.
    m.g.store32(0x100 + 0x18, 0);
    sy::rtl_raise_exception(m.g, e, 0x100);
    CHECK(e.lines.size() == 3 && e.lines[2].second == "SetThreadName called with null name_ptr" && e.breaks == 0);
    // A name without an end is cut at 256 bytes. Information of another type names nothing.
    std::memset(m.g.ptr(0x1000), 'n', 0x400);
    m.g.store32(0x100 + 0x18, 0x1000);
    m.g.store32(0x100 + 0x1C, 1);
    sy::rtl_raise_exception(m.g, e, 0x100);
    CHECK(e.threads[0].name == std::string(256, 'n') && e.lines.size() == 4);
    m.g.store32(0x100 + 0x14, 0x1001);
    m.text(0x1000, "Other");
    sy::rtl_raise_exception(m.g, e, 0x100);
    CHECK(e.threads[0].name == std::string(256, 'n') && e.lines.size() == 4 && e.breaks == 0);
    // A C++ exception breaks. Any other code is logged before it does.
    m.g.store32(0x100, sy::kExceptionCpp);
    sy::rtl_raise_exception(m.g, e, 0x100);
    CHECK(e.breaks == 1 && e.lines.size() == 4);
    m.g.store32(0x100, 0xC0000005);
    m.g.store32(0x100 + 0x10, 2);
    sy::rtl_raise_exception(m.g, e, 0x100);
    CHECK(e.breaks == 2 && e.lines.size() == 5 && e.lines[4].first == sy::Effects::Level::error);
    CHECK(e.lines[4].second == "RtlRaiseException: code C0000005, flags 00000001, address 82123456, "
                               "parameters [00001001 00001000]");
    m.g.store32(0x100 + 0x10, 0);
    sy::rtl_raise_exception(m.g, e, 0x100);
    CHECK(e.lines.size() == 6 && e.lines[5].second.ends_with("parameters []"));
    m.g.store32(0x100 + 0x10, 99);  // the record has room for 15
    sy::rtl_raise_exception(m.g, e, 0x100);
    CHECK(e.lines.size() == 7 && e.lines[6].second.size() == e.lines[5].second.size() + 15 * 9 - 1);
}

std::string hex(const sy::u8 *p, int n)
{
    std::string s;
    char b[3];
    for (int i = 0; i < n; ++i) {
        std::snprintf(b, sizeof b, "%02x", p[i]);
        s += b;
    }
    return s;
}

void test_crypt()
{
    Memory m;
    // FIPS 180 examples.
    m.text(0x100, "abc");
    std::memset(m.g.ptr(0x800), 0xEE, 32);
    sy::xe_crypt_sha(m.g, 0x100, 3, 0, 0, 0, 0, 0x800, 20);
    CHECK(hex(m.g.ptr(0x800), 20) == "a9993e364706816aba3e25717850c26c9cd0d89d");
    CHECK(*m.g.ptr(0x800 + 20) == 0xEE);
    // The same bytes in three inputs, with a skipped address of 0 and a skipped size of 0 between.
    std::memset(m.g.ptr(0x800), 0xEE, 32);
    m.text(0x200, "bc");
    sy::xe_crypt_sha(m.g, 0x100, 1, 0x300, 0, 0x200, 2, 0x800, 20);
    CHECK(hex(m.g.ptr(0x800), 20) == "a9993e364706816aba3e25717850c26c9cd0d89d");
    sy::xe_crypt_sha(m.g, 0, 5, 0x100, 1, 0x200, 2, 0x800, 20);
    CHECK(hex(m.g.ptr(0x800), 20) == "a9993e364706816aba3e25717850c26c9cd0d89d");
    m.text(0x100, "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq");
    sy::xe_crypt_sha(m.g, 0x100, 56, 0, 0, 0, 0, 0x800, 20);
    CHECK(hex(m.g.ptr(0x800), 20) == "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    // Nothing at all, and a short output.
    std::memset(m.g.ptr(0x800), 0xEE, 32);
    sy::xe_crypt_sha(m.g, 0, 0, 0, 0, 0, 0, 0x800, 8);
    CHECK(hex(m.g.ptr(0x800), 9) == "da39a3ee5e6b4b0dee");
    // A long output gets 20 bytes only.
    std::memset(m.g.ptr(0x800), 0xEE, 32);
    sy::xe_crypt_sha(m.g, 0, 0, 0, 0, 0, 0, 0x800, 0x100);
    CHECK(hex(m.g.ptr(0x800), 21) == "da39a3ee5e6b4b0d3255bfef95601890afd80709ee");

    std::memset(m.g.ptr(0x900), 0xEE, 0x200);
    CHECK(sy::xe_keys_console_private_key_sign(m.g, 0, 0x900) == 0 &&
          sy::xe_keys_console_private_key_sign(m.g, 0x100, 0) == 0 && m.g.load32(0x900) == 0xEEEEEEEE);
    CHECK(sy::xe_keys_console_private_key_sign(m.g, 0x100, 0x900) == 1);
    CHECK(hex(m.g.ptr(0x900), 0x26) == "00009301" "64e60700" "00000000" "00000000" "00000000" "00000000"
                                       "00000002" "02000005" "01010202" "0000");
    CHECK(hex(m.g.ptr(0x900 + 0x1A6), 4) == "0000eeee");
    CHECK(sy::xe_keys_console_signature_verification() == 1);
}

void test_terminate_notifications()
{
    using List = std::vector<sy::u32>;
    sy::TerminateNotifications n;
    n.update(0x100, 1);
    n.update(0x110, 1);
    n.update(0x120, 1);
    n.update(0x110, 1);  // there already
    CHECK(n.list() == List({0x100, 0x110, 0x120}));
    n.update(0x110, 0);
    n.update(0x110, 0);
    n.update(0x140, 0);
    CHECK(n.list() == List({0x100, 0x120}));
}

void test_xconfig()
{
    Memory m;
    RecordingEffects e;
    struct Case {
        sy::u32 category, setting, size;
        sy::u8 bytes[4];
    };
    const Case cases[] = {
        {2, 2, 4, {0x00, 0x00, 0x10, 0x00}}, {3, 1, 4, {0, 0, 0, 0}},          {3, 2, 4, {0, 0, 0, 0}},
        {3, 3, 4, {0, 0, 0, 0}},             {3, 4, 4, {0, 0, 0, 0}},          {3, 5, 4, {0, 0, 0, 0}},
        {3, 6, 4, {0, 0, 0, 0}},             {3, 7, 4, {0, 0, 0, 0}},          {3, 9, 4, {0, 0, 0, 1}},
        {3, 0xA, 4, {0x00, 0x04, 0x00, 0x00}}, {3, 0xB, 4, {0x00, 0x01, 0x00, 0x01}},
        {3, 0xC, 4, {0, 0, 0, 0x40}},        {3, 0xE, 1, {103, 0, 0, 0}},      {3, 0x19, 1, {0x03, 0, 0, 0}},
    };
    for (const Case &c : cases) {
        std::memset(m.g.ptr(0x200), 0xEE, 8);
        m.g.store16(0x300, 0xAAAA);
        // The high halves of the registers do not count.
        CHECK(sy::ex_get_xconfig_setting(m.g, e, c.category | 0xABC0000, c.setting | 0x10000, 0x200,
                                         0x50000 | 4, 0x300, 1, 103) == sy::status::success);
        CHECK(std::memcmp(m.g.ptr(0x200), c.bytes, c.size) == 0 && *m.g.ptr(0x200 + c.size) == 0xEE);
        CHECK(m.g.load16(0x300) == c.size);
        // No buffer and a size of 0: the size only.
        m.g.store16(0x300, 0xAAAA);
        CHECK(sy::ex_get_xconfig_setting(m.g, e, c.category, c.setting, 0, 0, 0x300, 1, 103) == sy::status::success);
        CHECK(m.g.load16(0x300) == c.size);
        // No buffer and a size: invalid parameter 3 and a size of 0.
        m.g.store16(0x300, 0xAAAA);
        CHECK(sy::ex_get_xconfig_setting(m.g, e, c.category, c.setting, 0, 4, 0x300, 1, 103) ==
              sy::status::invalid_parameter_3);
        CHECK(m.g.load16(0x300) == 0);
        // A buffer too small: nothing written, a size of 0.
        std::memset(m.g.ptr(0x200), 0xEE, 8);
        m.g.store16(0x300, 0xAAAA);
        CHECK(sy::ex_get_xconfig_setting(m.g, e, c.category, c.setting, 0x200, c.size - 1, 0x300, 1, 103) ==
              sy::status::buffer_too_small);
        CHECK(*m.g.ptr(0x200) == 0xEE && m.g.load16(0x300) == 0);
        // No size pointer.
        CHECK(sy::ex_get_xconfig_setting(m.g, e, c.category, c.setting, 0x200, 4, 0, 1, 103) == sy::status::success);
    }
    CHECK(e.lines.empty());
    // The language and the country come from the settings; the country is one byte.
    CHECK(sy::ex_get_xconfig_setting(m.g, e, 3, 9, 0x200, 4, 0, 0x0A, 0x1234) == 0 && m.g.load32(0x200) == 0x0A);
    CHECK(sy::ex_get_xconfig_setting(m.g, e, 3, 0xE, 0x200, 4, 0, 0x0A, 0x1234) == 0 && *m.g.ptr(0x200) == 0x34);
    // Unknown ones.
    m.g.store16(0x300, 0xAAAA);
    CHECK(sy::ex_get_xconfig_setting(m.g, e, 2, 1, 0x200, 4, 0x300, 1, 103) == sy::status::invalid_parameter_2);
    CHECK(m.g.load16(0x300) == 0 && e.lines.size() == 1 && e.lines[0].first == sy::Effects::Level::warn &&
          e.lines[0].second == "Unimplemented XConfig SECURED setting 0x0001");
    CHECK(sy::ex_get_xconfig_setting(m.g, e, 3, 8, 0x200, 4, 0x300, 1, 103) == sy::status::invalid_parameter_2);
    CHECK(e.lines.size() == 2 && e.lines[1].second == "Unimplemented XConfig USER setting 0x0008");
    CHECK(sy::ex_get_xconfig_setting(m.g, e, 0x10001, 2, 0x200, 4, 0x300, 1, 103) == sy::status::invalid_parameter_1);
    CHECK(e.lines.size() == 3 && e.lines[2].second == "Unimplemented XConfig category 0x0001");
    // An unknown setting with no buffer and a size is still invalid parameter 2: the setting is checked first.
    CHECK(sy::ex_get_xconfig_setting(m.g, e, 3, 0x30, 0, 4, 0, 1, 103) == sy::status::invalid_parameter_2);
}

void ansi(Memory &m, sy::u32 at, sy::u32 text_at, const std::string &text, sy::u16 length)
{
    m.text(text_at, text);
    m.g.store16(at, length);
    m.g.store16(at + 2, sy::u16(length + 1));
    m.g.store32(at + 4, text_at);
}

void test_links()
{
    Memory m;
    RecordingLinks links;
    ansi(m, 0x100, 0x1000, " \\??\\X:\\a\\..\\b\\.\\c \t", 20);
    ansi(m, 0x110, 0x1100, "\\Device\\Harddisk0\\Partition1\\x\\..\\", 34);
    CHECK(sy::ob_create_symbolic_link(m.g, links, 0x100, 0x110) == sy::status::success);
    CHECK(links.links.size() == 1 && links.links[0].first == "X:\\b\\c" &&
          links.links[0].second == "\\Device\\Harddisk0\\Partition1");
    // The length counts, not the terminator: "abcdef" of length 3 is "abc".
    ansi(m, 0x120, 0x1200, "abcdef", 3);
    ansi(m, 0x130, 0x1300, "\\Device\\Cdrom0", 14);
    CHECK(sy::ob_create_symbolic_link(m.g, links, 0x120, 0x130) == 0);
    CHECK(links.links.size() == 2 && links.links[1].first == "abc" && links.links[1].second == "\\Device\\Cdrom0");
    // "\??\" only in that spelling; a name already there keeps its target.
    ansi(m, 0x140, 0x1400, "\\??\\abc", 7);
    ansi(m, 0x150, 0x1500, "\\Device\\Other", 13);
    CHECK(sy::ob_create_symbolic_link(m.g, links, 0x140, 0x150) == 0);
    CHECK(links.links.size() == 2 && links.links[1].second == "\\Device\\Cdrom0");
    // An empty path and target.
    m.g.store16(0x160, 0);
    CHECK(sy::ob_create_symbolic_link(m.g, links, 0x160, 0) == 0);
    CHECK(links.links.size() == 3 && links.links[2].first.empty() && links.links[2].second.empty());
    CHECK(sy::translate_ansi_path(m.g, 0).empty() && sy::translate_ansi_path(m.g, 0x160).empty());

    // Delete: the path as the create takes it, the case does not count.
    ansi(m, 0x170, 0x1700, "  \\??\\ABC ", 10);
    CHECK(sy::ob_delete_symbolic_link(m.g, links, 0x170) == sy::status::success);
    CHECK(links.links.size() == 2 && links.links[1].first.empty());
    CHECK(sy::ob_delete_symbolic_link(m.g, links, 0x170) == sy::status::unsuccessful);
    ansi(m, 0x180, 0x1800, "x:\\B\\.\\C", 8);
    CHECK(sy::ob_delete_symbolic_link(m.g, links, 0x180) == sy::status::success && links.links.size() == 1);
}

// RtlNtStatusToDosError. Fixed cases, then, when run.py found ReXGlue's tables, every status they list and a
// model of ReXGlue's lookup (xeRtlNtStatusToDosError, from the reading) on the tables as read.
struct RexTable {
    sy::u32 base;
    std::vector<sy::u32> entries;
};

std::vector<RexTable> read_rex_tables(const char *path)
{
    std::vector<RexTable> out;
    std::ifstream f(path);
    std::string text;
    while (std::getline(f, text)) {
        RexTable t{};
        const char *p = text.c_str();
        bool first = true;
        while (*p && *p != '\n') {
            char *next = nullptr;
            const unsigned long v = std::strtoul(p, &next, 16);
            if (next == p)
                break;
            if (first)
                t.base = sy::u32(v);
            else
                t.entries.push_back(sy::u32(v));
            first = false;
            p = next;
        }
        if (!first)
            out.push_back(t);
    }
    return out;
}

sy::u32 rex_model(const std::vector<RexTable> &tables, sy::u32 status)
{
    if (!status || (status & 0x20000000))
        return status;
    if ((status >> 16) == 0x8007)
        return status & 0xFFFF;
    if ((status & 0xF0000000) == 0xD0000000)
        status &= ~0x30000000u;
    for (const RexTable &t : tables) {
        if (status < t.base)
            break;
        const sy::u32 index = status - t.base;
        if (index < t.entries.size()) {
            if (!t.entries[index])
                break;
            return t.entries[index];
        }
    }
    if ((status >> 16) == 0xC001)
        return status & 0xFFFF;
    return 317;
}

void test_dos_errors(const char *rex_tables)
{
    // Fixed cases.
    CHECK(sy::rtl_nt_status_to_dos_error(0) == 0);
    CHECK(sy::rtl_nt_status_to_dos_error(0xE0001234) == 0xE0001234);  // bit 29: given back
    CHECK(sy::rtl_nt_status_to_dos_error(0x20000000) == 0x20000000);
    CHECK(sy::rtl_nt_status_to_dos_error(0x80070005) == 5);
    CHECK(sy::rtl_nt_status_to_dos_error(0x8007FFFF) == 0xFFFF);
    CHECK(sy::rtl_nt_status_to_dos_error(0xC0000034) == 2);  // object name not found: file not found
    CHECK(sy::rtl_nt_status_to_dos_error(0xD0000034) == 2);  // 0xD counts as 0xC
    CHECK(sy::rtl_nt_status_to_dos_error(0xC000000F) == 2);
    CHECK(sy::rtl_nt_status_to_dos_error(0xC0000022) == 5);  // access denied
    CHECK(sy::rtl_nt_status_to_dos_error(0x00000103) == 0x3E5);  // pending: io pending
    CHECK(sy::rtl_nt_status_to_dos_error(0x00000104) == 317);   // not in the kernel's table
    CHECK(sy::rtl_nt_status_to_dos_error(0xC0010023) == 0x23);  // 0xC001xxxx not listed: its low half
    CHECK(sy::rtl_nt_status_to_dos_error(0xC0FFFFFF) == 317);
    CHECK(sy::rtl_nt_status_to_dos_error(0x00000001) == 317);
    // The six Xbox values.
    CHECK(sy::rtl_nt_status_to_dos_error(0xC000000E) == 2);
    CHECK(sy::rtl_nt_status_to_dos_error(0xC000022A) == 0xC000022A);
    CHECK(sy::rtl_nt_status_to_dos_error(0xC000022B) == 0xC000022B);
    CHECK(sy::rtl_nt_status_to_dos_error(0xC0000253) == 0x54F);
    CHECK(sy::rtl_nt_status_to_dos_error(0xC0050003) == 0x45D);
    CHECK(sy::rtl_nt_status_to_dos_error(0xC0050004) == 0x456);

    if (!rex_tables) {
        std::printf("RtlNtStatusToDosError: no ReXGlue tables given, fixed cases only\n");
        return;
    }
    const std::vector<RexTable> tables = read_rex_tables(rex_tables);
    CHECK(tables.size() == 14);
    int listed = 0, compared = 0;
    const auto same = [&compared](sy::u32 status, sy::u32 want) {
        ++compared;
        const sy::u32 got = sy::rtl_nt_status_to_dos_error(status);
        if (got != want)
            std::printf("  0x%08X: ours 0x%X, ReXGlue 0x%X\n", unsigned(status), unsigned(got), unsigned(want));
        CHECK(got == want);
    };
    for (const RexTable &t : tables) {
        for (sy::u32 i = 0; i < t.entries.size(); ++i) {
            const sy::u32 status = t.base + i;
            if (t.entries[i]) {
                ++listed;
                same(status, t.entries[i]);  // every status the table lists, as listed
            }
            same(status, rex_model(tables, status));
            same(status | 0x10000000, rex_model(tables, status | 0x10000000));
        }
        for (sy::u32 d = 1; d <= 3; ++d) {
            same(t.base - d, rex_model(tables, t.base - d));
            same(t.base + sy::u32(t.entries.size()) - 1 + d, rex_model(tables, t.base + sy::u32(t.entries.size()) - 1 + d));
        }
    }
    for (int round = 0; round < 200000; ++round) {
        sy::u32 s = rng() << 8 ^ rng();
        switch (round % 5) {
        case 0: s = 0xC0010000 | (s & 0xFFFF); break;
        case 1: s = 0x80070000 | (s & 0xFFFF); break;
        case 2: s = (s & 0x0FFFFFFF) | 0xD0000000; break;
        case 3: s = (s & 0xF00003FF); break;
        default: break;
        }
        same(s, rex_model(tables, s));
    }
    std::printf("RtlNtStatusToDosError: %d listed statuses, %d compared with ReXGlue's tables\n", listed, compared);
}

// The module entries against a kernel state made up here: the three kernel modules, the executable and, after
// XexLoadImage, one more user module.
struct FakeModules final : sy::ModuleHost {
    Memory *m;
    std::vector<std::pair<sy::u32, sy::ModuleRef>> table;  // handle, module
    bool has_executable = true;
    std::vector<std::string> loads;
    std::vector<sy::u32> unloads;
    std::vector<std::pair<sy::u32, sy::u32>> thunks;  // address, caller
    std::vector<std::pair<sy::u32, sy::u32>> exports;  // ordinal, caller

    explicit FakeModules(Memory &memory) : m(&memory)
    {
        add(0xF8000004, {0x5000, "xe:\\xboxkrnl.exe", true, 0, 0});
        add(0xF8000008, {0x5100, "xe:\\xam.xex", true, 0, 0});
        add(0xF800000C, {0x5200, "xe:\\xbdm.xex", true, 0, 0});
        add(0xF8000010, {0x5300, "\\Device\\Harddisk0\\Partition1\\default.xex", false, 0x6000, 0x10000});
    }
    void add(sy::u32 handle, const sy::ModuleRef &module)
    {
        table.emplace_back(handle, module);
        m->g.store32(module.hmodule + sy::ldr_entry::checksum, handle);
        m->g.store16(module.hmodule + sy::ldr_entry::load_count, 0);
    }
    bool executable(sy::ModuleRef *out) override
    {
        if (!has_executable)
            return false;
        *out = table[3].second;
        return true;
    }
    std::vector<sy::ModuleRef> kernel_modules() override
    {
        return {table[0].second, table[1].second, table[2].second};
    }
    std::vector<sy::ModuleRef> user_modules() override
    {
        std::vector<sy::ModuleRef> out;
        for (const auto &e : table)
            if (!e.second.kernel)
                out.push_back(e.second);
        return out;
    }
    std::string resolve_path(const std::string &name) override
    {
        if (name == "game:\\default.xex")
            return "\\Device\\Harddisk0\\Partition1\\default.xex";
        return std::string();
    }
    bool by_handle(sy::u32 handle, sy::ModuleRef *out) override
    {
        for (const auto &e : table) {
            if (e.first == handle) {
                *out = e.second;
                return true;
            }
        }
        return false;
    }
    sy::u32 kernel_export(const sy::ModuleRef &module, sy::u16 ordinal, sy::u32 caller) override
    {
        exports.emplace_back(ordinal, caller);
        if (module.path == "xe:\\xam.xex" && ordinal == 0xAFF)
            return 0x82FF0000;
        return 0;
    }
    sy::u32 thunk_for(sy::u32 address, sy::u32 caller) override
    {
        thunks.emplace_back(address, caller);
        return 0x83000000 + sy::u32(thunks.size()) * 8;
    }
    sy::u32 load_user_module(const std::string &name) override
    {
        loads.push_back(name);
        if (name != "extra.xex")
            return 0;
        add(0xF8000020, {0x5400, "\\Device\\Harddisk0\\Partition1\\extra.xex", false, 0x6800, 0x14000});
        return 0x5400;
    }
    void unload_user_module(const sy::ModuleRef &module) override { unloads.push_back(module.hmodule); }
};

void header_entry(Memory &m, sy::u32 header, sy::u32 index, sy::u32 key, sy::u32 value)
{
    m.g.store32(header + 0x18 + index * 8, key);
    m.g.store32(header + 0x18 + index * 8 + 4, value);
}

void test_modules()
{
    Memory m;
    FakeModules host(m);
    RecordingEffects e;
    // The executable's header: four optional headers, the security info at 0x200 with an export table at 0x7000.
    m.g.store32(0x6000 + 0x10, 0x200);
    m.g.store32(0x6000 + 0x14, 4);
    header_entry(m, 0x6000, 0, 0x00010201, 0x82000000);
    header_entry(m, 0x6000, 1, 0x000183FF, 0x1234);
    header_entry(m, 0x6000, 2, 0x00030000, 0x00000444);
    header_entry(m, 0x6000, 3, 0x00030000, 0x0000FFFF);  // a second one of the same key is never reached
    m.g.store32(0x6000 + 0x200 + 0x160, 0x7000);
    m.g.store32(0x7000 + 0x20, 0x8200);
    m.g.store32(0x7000 + 0x24, 3);
    m.g.store32(0x7000 + 0x28, 1);
    m.g.store32(0x7000 + 0x2C, 0x1000);
    m.g.store32(0x7000 + 0x30, 0x2000);
    m.g.store32(0x7000 + 0x34, 0x3000);

    // RtlImageXexHeaderField.
    CHECK(sy::rtl_image_xex_header_field(m.g, 0x6000, 0x00030000) == 0x444);
    CHECK(sy::rtl_image_xex_header_field(m.g, 0x6000, 0x00010201) == 0x6000 + 0x18 + 4);
    CHECK(sy::rtl_image_xex_header_field(m.g, 0x6000, 0x000183FF) == 0x6000 + 0x1234);
    CHECK(sy::rtl_image_xex_header_field(m.g, 0x6000, 0x00020200) == 0);
    CHECK(sy::rtl_image_xex_header_field(m.g, 0x6000, 0x00030001) == 0);
    m.g.store32(0x6400 + 0x14, 0);
    CHECK(sy::rtl_image_xex_header_field(m.g, 0x6400, 0x00030000) == 0);

    // XexCheckExecutablePrivilege: flags 0x444 are bits 2, 6 and 10; the shift is modulo 32.
    CHECK(sy::xex_check_executable_privilege(m.g, host, 2) == 1);
    CHECK(sy::xex_check_executable_privilege(m.g, host, 6) == 1);
    CHECK(sy::xex_check_executable_privilege(m.g, host, 10) == 1);
    CHECK(sy::xex_check_executable_privilege(m.g, host, 3) == 0);
    CHECK(sy::xex_check_executable_privilege(m.g, host, 34) == 1);
    CHECK(sy::xex_check_executable_privilege(m.g, host, 35) == 0);
    host.has_executable = false;
    CHECK(sy::xex_check_executable_privilege(m.g, host, 2) == 0);
    host.has_executable = true;

    // XexGetModuleHandle.
    const auto handle_of = [&](const char *name, sy::u32 *result) {
        m.g.store32(0x300, 0xAAAAAAAA);
        sy::u32 at = 0;
        if (name) {
            m.text(0x400, name);
            at = 0x400;
        }
        *result = sy::xex_get_module_handle(m.g, host, at, 0x300);
        return m.g.load32(0x300);
    };
    sy::u32 r = 1;
    CHECK(handle_of(nullptr, &r) == 0x5300 && r == 0);
    CHECK(handle_of("", &r) == 0x5300 && r == 0);
    CHECK(handle_of("xam.xex", &r) == 0x5100 && r == 0);
    CHECK(handle_of("XAM.XEX", &r) == 0x5100 && r == 0);
    CHECK(handle_of("xam", &r) == 0x5100 && r == 0);
    CHECK(handle_of("xe:\\xboxkrnl.exe", &r) == 0x5000 && r == 0);
    CHECK(handle_of("xbdm.xex", &r) == 0x5200 && r == 0);
    CHECK(handle_of("default.xex", &r) == 0x5300 && r == 0);
    CHECK(handle_of("Default", &r) == 0x5300 && r == 0);
    CHECK(handle_of("game:\\default.xex", &r) == 0x5300 && r == 0);
    CHECK(handle_of("kernel32.dll", &r) == 0 && r == 0x490);
    CHECK(handle_of("KERNEL32.DLL", &r) == 0 && r == 0x490);
    CHECK(handle_of("nothing.xex", &r) == 0 && r == 0x490);
    host.has_executable = false;
    CHECK(handle_of(nullptr, &r) == 0 && r == 0x490);
    host.has_executable = true;

    // XexLoadImage: a module there gets a count, a new one comes from LoadUserModule.
    m.text(0x400, "xam.xex");
    CHECK(sy::xex_load_image(m.g, host, 0x400, 0x300) == 0 && m.g.load32(0x300) == 0x5100);
    CHECK(sy::xex_load_image(m.g, host, 0x400, 0x300) == 0 && m.g.load16(0x5100 + 0x40) == 2);
    CHECK(host.loads.empty());
    m.text(0x400, "extra.xex");
    CHECK(sy::xex_load_image(m.g, host, 0x400, 0x300) == 0 && m.g.load32(0x300) == 0x5400);
    CHECK(m.g.load16(0x5400 + 0x40) == 1 && host.loads.size() == 1);
    CHECK(sy::xex_load_image(m.g, host, 0x400, 0x300) == 0 && m.g.load16(0x5400 + 0x40) == 2);
    CHECK(host.loads.size() == 1);  // now found by its name
    m.text(0x400, "missing.xex");
    m.g.store32(0x300, 0xAAAAAAAA);
    CHECK(sy::xex_load_image(m.g, host, 0x400, 0x300) == 0xC0000034 && m.g.load32(0x300) == 0);
    CHECK(host.loads.size() == 2 && host.loads[1] == "missing.xex");

    // XexUnloadImage.
    CHECK(sy::xex_unload_image(m.g, host, 0x5100) == 0 && m.g.load16(0x5100 + 0x40) == 2);  // a kernel module
    CHECK(sy::xex_unload_image(m.g, host, 0x5400) == 0 && m.g.load16(0x5400 + 0x40) == 1 && host.unloads.empty());
    CHECK(sy::xex_unload_image(m.g, host, 0x5400) == 0 && m.g.load16(0x5400 + 0x40) == 0);
    CHECK(host.unloads.size() == 1 && host.unloads[0] == 0x5400);
    m.g.store32(0x5800 + 0x48, 0xF8000FFF);
    CHECK(sy::xex_unload_image(m.g, host, 0x5800) == sy::status::invalid_handle);

    // XexGetProcedureAddress on the executable: the export table, then a thunk when there is a caller.
    m.g.store32(0x300, 0xAAAAAAAA);
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0, 1, 0x300, 0) == 0 && m.g.load32(0x300) == 0x82001000);
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0x5300, 3, 0x300, 0) == 0 && m.g.load32(0x300) == 0x82003000);
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0, 2, 0x300, 0x82400000) == 0);
    CHECK(m.g.load32(0x300) == 0x83000008 && host.thunks.size() == 1 && host.thunks[0].first == 0x82002000 &&
          host.thunks[0].second == 0x82400000);
    CHECK(e.lines.empty());
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0, 4, 0x300, 0x82400000) ==
          sy::status::driver_entrypoint_not_found);
    CHECK(m.g.load32(0x300) == 0 && e.lines.size() == 2 && e.lines[0].first == sy::Effects::Level::error &&
          e.lines[0].second == "GetProcAddress(003): ordinal out of bounds");
    CHECK(e.lines[1].first == sy::Effects::Level::warn &&
          e.lines[1].second == "ERROR: XexGetProcedureAddress ordinal 4 (0x4) in 'default' not found!");
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0, 0, 0x300, 0) == sy::status::driver_entrypoint_not_found);
    CHECK(e.lines[2].second == "GetProcAddress(FFFF): ordinal out of bounds");
    // Only the low half of the ordinal reaches the table: 0x10001 is a name address, not ordinal 1.
    // A kernel module: its export, the caller passed on.
    e.lines.clear();
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0x5100, 0xAFF, 0x300, 0x82511F14) == 0);
    CHECK(m.g.load32(0x300) == 0x82FF0000 && host.exports.back().first == 0xAFF &&
          host.exports.back().second == 0x82511F14);
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0x5100, 0x305, 0x300, 0) ==
          sy::status::driver_entrypoint_not_found);
    CHECK(m.g.load32(0x300) == 0 && e.lines.size() == 1 &&
          e.lines[0].second == "ERROR: XexGetProcedureAddress ordinal 773 (0x305) in 'xam' not found!");
    // By name: a kernel module has no names.
    e.lines.clear();
    m.text(0x10100, "XamPartyGetUserList");
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0x5100, 0x10100, 0x300, 0) ==
          sy::status::driver_entrypoint_not_found);
    CHECK(e.lines.size() == 2 && e.lines[0].first == sy::Effects::Level::error &&
          e.lines[0].second == "KernelModule::GetProcAddressByName not implemented" &&
          e.lines[1].second == "ERROR: XexGetProcedureAddress export 'XamPartyGetUserList' in 'xam' not found!");
    // No such module: nothing written.
    m.g.store32(0x300, 0xAAAAAAAA);
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0x5800, 1, 0x300, 0) == sy::status::invalid_handle);
    CHECK(m.g.load32(0x300) == 0xAAAAAAAA);
    host.has_executable = false;
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0, 1, 0x300, 0) == sy::status::invalid_handle);
    host.has_executable = true;

    // A user module with no export table but a PE export directory (little endian): extra.xex, base 0x14000.
    m.g.store32(0x6800 + 0x10, 0x200);
    m.g.store32(0x6800 + 0x14, 1);
    header_entry(m, 0x6800, 0, 0x00E10402, 0x100);  // the data directory at 0x6900
    m.g.store32(0x6800 + 0x200 + 0x160, 0);
    m.g.store32(0x6900, 0x500);  // the directory at 0x14500
    const auto le32 = [&m](sy::u32 at, sy::u32 v) {
        sy::u8 *p = m.g.ptr(at);
        p[0] = sy::u8(v);
        p[1] = sy::u8(v >> 8);
        p[2] = sy::u8(v >> 16);
        p[3] = sy::u8(v >> 24);
    };
    const sy::u32 dir = 0x14500;
    le32(dir + 0x14, 2);     // functions
    le32(dir + 0x18, 2);     // names
    le32(dir + 0x1C, 0x40);  // the function table
    le32(dir + 0x20, 0x50);  // the name table
    le32(dir + 0x24, 0x60);  // the ordinals of the names
    le32(dir + 0x40, 0x1110);
    le32(dir + 0x44, 0x2220);
    le32(dir + 0x50, 0x70);
    le32(dir + 0x54, 0x78);
    m.g.ptr(dir + 0x60)[0] = 1;
    m.g.ptr(dir + 0x60)[1] = 0;
    m.g.ptr(dir + 0x62)[0] = 0;
    m.g.ptr(dir + 0x62)[1] = 0;
    m.text(dir + 0x70, "alpha");
    m.text(dir + 0x78, "beta");
    m.text(0x400, "extra.xex");
    CHECK(sy::xex_load_image(m.g, host, 0x400, 0x300) == 0);
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0x5400, 1, 0x300, 0) == 0 && m.g.load32(0x300) == 0x14000 + 0x2220);
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0x5400, 0, 0x300, 0) == 0 && m.g.load32(0x300) == 0x14000 + 0x1110);
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0x5400, 2, 0x300, 0) == sy::status::driver_entrypoint_not_found);
    m.text(0x10200, "alpha");
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0x5400, 0x10200, 0x300, 0x82400000) == 0);
    CHECK(m.g.load32(0x300) == 0x14000 + 0x2220);  // by name: no thunk
    m.text(0x10200, "beta");
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0x5400, 0x10200, 0x300, 0) == 0 && m.g.load32(0x300) == 0x15110);
    m.text(0x10200, "gamma");
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0x5400, 0x10200, 0x300, 0) == sy::status::driver_entrypoint_not_found);
    // The executable has no PE directory: by name finds nothing.
    m.text(0x10200, "alpha");
    CHECK(sy::xex_get_procedure_address(m.g, e, host, 0, 0x10200, 0x300, 0) == sy::status::driver_entrypoint_not_found);

    CHECK(sy::module_name("xe:\\xam.xex") == "xam" && sy::module_name("a\\.hidden") == ".hidden" &&
          sy::module_name("noext") == "noext" && sy::module_name("x\\a.b.c\\") == "a.b");
}

// The format engine and the four entries on it. Fixed cases from the reading of ReXGlue's format_core, the
// conversions it shares with C against the host's snprintf, and the floating point text against a model of
// ReXGlue's format_double (an ostringstream, as it has it).
struct Printer {
    Memory m;
    std::string out;
    std::int32_t count = 0;
    // The arguments as a va_list at 0x3000.
    std::string run(const std::string &format, const std::vector<sy::u64> &values)
    {
        m.text(0x2000, format);
        for (std::size_t i = 0; i < values.size(); ++i) {
            m.g.store32(0x3000 + sy::u32(i) * 8, sy::u32(values[i] >> 32));
            m.g.store32(0x3000 + sy::u32(i) * 8 + 4, sy::u32(values[i]));
        }
        sy::ArrayArgs args(m.g, 0x3000);
        count = sy::format_guest(m.g, 0x2000, args, &out);
        return out;
    }
};

sy::u64 bits_of(double d)
{
    sy::u64 b;
    std::memcpy(&b, &d, sizeof b);
    return b;
}

std::string ostream_double(double value, int precision, char c, bool showpoint)
{
    if (precision < 0)
        precision = 6;
    else if (precision == 0 && c == 'g')
        precision = 1;
    std::ostringstream temp;
    temp << std::setprecision(precision);
    if (c == 'f')
        temp << std::fixed;
    else if (c == 'e' || c == 'E')
        temp << std::scientific;
    else if (c == 'a' || c == 'A')
        temp << std::hexfloat;
    else
        temp << std::defaultfloat;
    if (c == 'E' || c == 'G' || c == 'A')
        temp << std::uppercase;
    if (showpoint)
        temp << std::showpoint;
    temp << value;
    return temp.str();
}

void test_format_fixed()
{
    Printer p;
    const sy::u64 minus = ~sy::u64(0);
    CHECK(p.run("abc", {}) == "abc" && p.count == 3);
    CHECK(p.run("", {}) == "" && p.count == 0);
    CHECK(p.run("100%% sure", {}) == "100% sure" && p.count == 9);
    CHECK(p.run("%d|%i", {42, minus - 41}) == "42|-42");
    CHECK(p.run("%5d|%-5d|%05d|%-05d|", {42, 42, 42, 42}) == "   42|42   |00042|42   |");
    CHECK(p.run("%+d|% d|%+ d|% +d|%+d", {5, 5, 5, 5, minus - 4}) == "+5| 5|+5|+5|-5");
    CHECK(p.run("%05.3d", {7}) == "00007");  // ReXGlue keeps the zeros with a precision, C does not
    CHECK(p.run("%06d", {minus - 41}) == "-00042");
    CHECK(p.run("[%.0d]", {0}) == "[]" && p.count == 2);
    CHECK(p.run("%.5d", {42}) == "00042");
    CHECK(p.run("%x %X %#x %#X %#x %#.4x", {255, 255, 255, 255, 0, 0x12}) == "ff FF 0xff 0XFF 0 0x0012");
    CHECK(p.run("%o %#o %#o %#.0o", {8, 8, 0, 0}) == "10 010 0 0");
    CHECK(p.run("%u %u", {0xFFFFFFFF, 0x1FFFFFFFF}) == "4294967295 4294967295");
    CHECK(p.run("%hd %hu %hx", {0x18000, 0xFFFF, 0x8000}) == "-32768 4294967295 ffff8000");
    // Only I64 takes 64 bits; ll takes 32.
    CHECK(p.run("%I64d %I64x %lld %llx %I32d %ld %Lu",
                {minus - 4, 0x123456789ABCDEF0, minus, 0x123456789ABCDEF0, 7, 0x100000005, 9}) ==
          "-5 123456789abcdef0 -1 9abcdef0 7 5 9");
    CHECK(p.run("%I64u|%I64d", {0x8000000000000000, 0x8000000000000000}) ==
          "9223372036854775808|-9223372036854775808");
    CHECK(p.run("%p|%10p|%-10p|", {0x1234, 0xABCDEF, 1}) == "00001234|  00ABCDEF|00000001  |");
    CHECK(p.run("%lp", {0x1234}) == "00001234");
    CHECK(p.run("%c%c%3c%-3c|", {'A', 0x142, 'C', 'D'}) == "AB  CD  |");  // a narrow character is one byte
    CHECK(p.run("%lc%wc%C%hC", {'A', 'B', 'C', 'D'}) == "ABCD");
    CHECK(p.run("x%lcy", {0x263A}) == "x" && p.count == -1);  // a wide character above 0xFF
    CHECK(p.run("x%Cy", {0x100}) == "x" && p.count == -1);

    p.m.text(0x1000, "hello");
    CHECK(p.run("%s|%.3s|%8s|%-8s|%.0s|", {0x1000, 0x1000, 0x1000, 0x1000, 0x1000}) ==
          "hello|hel|   hello|hello   ||");
    CHECK(p.run("%s|%.2s|%8s", {0, 0, 0}) == "(null)|(n|  (null)");
    p.m.g.store16(0x1100, 'H');
    p.m.g.store16(0x1102, 'i');
    p.m.g.store16(0x1104, 0);
    CHECK(p.run("%ls|%S|%ws|%.1S|%hS", {0x1100, 0x1100, 0x1100, 0x1100, 0x1000}) == "Hi|Hi|Hi|H|hello");
    p.m.g.store16(0x1102, 0x263A);
    CHECK(p.run("%ls", {0x1100}) == "H" && p.count == -1);
    p.m.g.store16(0x1102, 0x00E9);
    CHECK(p.run("%ls", {0x1100}) == "H\xE9" && p.count == 2);

    CHECK(p.run("%*d|%*d|%.*d|%.*d|%*.*d", {sy::u64(-6), 42, 4, 1, 3, 5, minus, 5, 6, 3, 9}) ==
          "42    |   1|005|5|   009");
    // A character that is no conversion is text, without the width.
    CHECK(p.run("[%5y][%y][%-3q]", {}) == "[y][y][q]" && p.count == 9);
    CHECK(p.run("%l5d", {}) == "5d");
    // A counted string, narrow and wide.
    p.m.text(0x1000, "hello");
    p.m.g.store32(0x500, 0x00030010);  // three bytes
    p.m.g.store32(0x504, 0x1000);
    p.m.g.store32(0x508, 0xFFFF0010);  // a length below 0
    p.m.g.store32(0x50C, 0x1000);
    p.m.g.store32(0x510, 0x00040010);
    p.m.g.store32(0x514, 0x1100);
    p.m.g.store32(0x518, 0x00040010);
    p.m.g.store32(0x51C, 0);
    p.m.g.store16(0x1102, 'i');
    CHECK(p.run("%Z|%5Z|%Z|%wZ|%Z|%Z", {0x500, 0x500, 0x508, 0x510, 0x518, 0}) == "hel|  hel||Hi|(null)|(null)");
    // %n: the count so far.
    p.m.g.store32(0x400, 0xAAAAAAAA);
    CHECK(p.run("ab%nd|", {0x400}) == "abd|" && p.m.g.load32(0x400) == 2);
    p.m.g.store32(0x400, 0xAAAAAAAA);
    CHECK(p.run("abc%hn%d", {0x400, 1}) == "abc1" && p.m.g.load16(0x400) == 3 && p.m.g.load16(0x402) == 0xAAAA);
    CHECK(p.run("ab%n", {0x400}) == "ab" && p.count == 2);
    // A format that ends inside a conversion.
    CHECK(p.run("abc%", {}) == "abc" && p.count == -1);
    CHECK(p.run("%-", {}) == "" && p.count == -1);
    CHECK(p.run("%5", {}) == "" && p.count == -1);
    CHECK(p.run("%.", {}) == "" && p.count == -1);
    CHECK(p.run("%l", {}) == "" && p.count == -1);
    CHECK(p.run("%I6", {}) == "6" && p.count == 1);  // I without 64 or 32, then '6', which is no conversion

    // Floating point.
    CHECK(p.run("%f|%.2f|%e|%G|%.0g|%+.1f|%08.2f|%#.0f|%-8.1f|", {bits_of(1.5), bits_of(-2.25), bits_of(12345.678),
                                                                  bits_of(0.0001), bits_of(123.0), bits_of(3.0),
                                                                  bits_of(-1.5), bits_of(2.0), bits_of(0.375)}) ==
          "1.500000|-2.25|1.234568e+04|0.0001|1e+02|+3.0|-0001.50|2.|0.4     |");
    CHECK(p.run("%.3E| % f", {bits_of(0.5), bits_of(1.0)}) == "5.000E-01|  1.000000");
}

void test_format_against_c()
{
    Printer p;
    const char *strings[] = {"", "a", "Wake Island", "x\x7Fy", "0123456789abcdefghij"};
    for (int i = 0; i < 5; ++i)
        p.m.text(0x1000 + i * 0x40, strings[i]);
    const char convs[] = "diuxXocs";
    int compared = 0;
    for (int round = 0; round < 40000; ++round) {
        const char conv = convs[rng() % 8];
        std::string spec = "%";
        const bool has_precision = rng() % 2 == 0;
        if (rng() % 3 == 0)
            spec += '-';
        if (rng() % 3 == 0)
            spec += '+';
        if (rng() % 4 == 0)
            spec += ' ';
        if ((conv == 'x' || conv == 'X' || conv == 'o') && rng() % 2 == 0)
            spec += '#';
        if (!has_precision && conv != 'c' && conv != 's' && rng() % 3 == 0)
            spec += '0';
        if (rng() % 2)
            spec += std::to_string(rng() % 21);
        if (has_precision && conv != 'c')
            spec += "." + std::to_string(rng() % 13);
        spec += conv;
        const std::string format = "<" + spec + ">";
        char want[256];
        int want_count;
        sy::u64 arg;
        if (conv == 's') {
            const int which = int(rng() % 5);
            arg = 0x1000 + which * 0x40;
            want_count = std::snprintf(want, sizeof want, format.c_str(), strings[which]);
        } else if (conv == 'c') {
            arg = 0x20 + rng() % 0x5F;
            want_count = std::snprintf(want, sizeof want, format.c_str(), int(arg));
        } else {
            const sy::u32 v = rng() % 4 == 0 ? sy::u32(rng() % 3) : (rng() << 16 ^ rng());
            arg = 0xABCD000000000000ull | v;  // only the low half counts
            if (conv == 'd' || conv == 'i')
                want_count = std::snprintf(want, sizeof want, format.c_str(), int(std::int32_t(v)));
            else
                want_count = std::snprintf(want, sizeof want, format.c_str(), unsigned(v));
        }
        const std::string got = p.run(format, {arg});
        ++compared;
        if (got != want || p.count != want_count)
            std::printf("  %s: ours \"%s\" (%d), C \"%s\" (%d)\n", format.c_str(), got.c_str(), p.count, want,
                        want_count);
        CHECK(got == want && p.count == want_count);
    }
    // Floating point: the text of the engine against the model of format_double, for positive values.
    const char fconvs[] = "eEfgGaA";
    for (int round = 0; round < 20000; ++round) {
        const char conv = fconvs[rng() % 7];
        const bool showpoint = rng() % 4 == 0;
        const int precision = rng() % 3 == 0 ? -1 : int(rng() % 15);
        double v;
        switch (rng() % 4) {
        case 0: v = double(rng() % 1000) / 8.0; break;
        case 1: v = double(rng()) * double(rng()) / 977.0; break;
        case 2: v = 1.0 / double(1 + rng() % 100000); break;
        default: v = double(rng() % 10); break;
        }
        std::string spec = "%";
        if (showpoint)
            spec += '#';
        if (precision >= 0)
            spec += "." + std::to_string(precision);
        spec += conv;
        const std::string got = p.run(spec, {bits_of(v)});
        const std::string want = ostream_double(v, precision, conv, showpoint);
        if (got != want)
            std::printf("  %s of %.17g: ours \"%s\", model \"%s\"\n", spec.c_str(), v, got.c_str(), want.c_str());
        CHECK(got == want);
    }
    std::printf("format: %d cases against the host's snprintf, 20000 against the model of format_double\n",
                compared);
}

void test_print_entries()
{
    Memory m;
    RecordingEffects e;
    // StackArgs: r3 to r10 by index, then big endian 64 bit slots at r1 + 0x54.
    const sy::u64 regs[8] = {0x111, 0x222, 1, 2, 3, 4, 5, 6};
    const sy::u32 r1 = 0x8000;
    m.g.store32(r1 + 0x54, 0xFFFFFFFF);
    m.g.store32(r1 + 0x58, 7);
    m.g.store32(r1 + 0x5C, 0);
    m.g.store32(r1 + 0x60, 8);
    m.text(0x2000, "%d %d %d %d %d %d %d %d");
    sy::StackArgs args(m.g, regs, r1, 2);
    std::memset(m.g.ptr(0x2400), 0xEE, 64);
    CHECK(sy::crt_sprintf(m.g, 0x2400, 0x2000, args) == 15);
    CHECK(std::string(reinterpret_cast<const char *>(m.g.ptr(0x2400))) == "1 2 3 4 5 6 7 8");
    sy::StackArgs from_first(m.g, regs, r1, 0);
    CHECK(from_first.get64() == 0x111 && from_first.get64() == 0x222);
    sy::StackArgs from_ninth(m.g, regs, r1, 8);
    CHECK(from_ninth.get64() == 0xFFFFFFFF00000007ull && from_ninth.get32() == 8);

    sy::ArrayArgs none(m.g, 0x3000);
    // sprintf.
    CHECK(sy::crt_sprintf(m.g, 0, 0x2000, none) == -1);
    CHECK(sy::crt_sprintf(m.g, 0x2400, 0, none) == -1);
    m.text(0x2000, "");
    std::memset(m.g.ptr(0x2400), 0xEE, 64);
    CHECK(sy::crt_sprintf(m.g, 0x2400, 0x2000, none) == 0 && *m.g.ptr(0x2400) == 0 && *m.g.ptr(0x2401) == 0xEE);
    m.text(0x2000, "abc%");
    std::memset(m.g.ptr(0x2400), 0xEE, 64);
    CHECK(sy::crt_sprintf(m.g, 0x2400, 0x2000, none) == -1 && *m.g.ptr(0x2400) == 0 && *m.g.ptr(0x2401) == 0xEE);

    // _snprintf and _vsnprintf around the buffer's size.
    m.text(0x2000, "hello");
    const auto bounded = [&](bool v, sy::u32 count, std::int32_t *result) {
        std::memset(m.g.ptr(0x2400), 0xEE, 64);
        sy::ArrayArgs a(m.g, 0x3000);
        *result = v ? sy::crt_vsnprintf(m.g, 0x2400, count, 0x2000, a) : sy::crt_snprintf(m.g, 0x2400, count, 0x2000, a);
        return std::string(reinterpret_cast<const char *>(m.g.ptr(0x2400)), 7);
    };
    std::int32_t r = 0;
    for (int v = 0; v < 2; ++v) {
        CHECK(bounded(v, 10, &r) == std::string("hello\0\xEE", 7) && r == 5);
        CHECK(bounded(v, 5, &r) == std::string("hello\xEE\xEE", 7) && r == 5);  // no terminator
        CHECK(bounded(v, 4, &r) == std::string("hell\xEE\xEE\xEE", 7) && r == (v ? 5 : -1));
        CHECK(bounded(v, 0, &r) == std::string("\xEE\xEE\xEE\xEE\xEE\xEE\xEE", 7) && r == -1);
        CHECK(bounded(v, 0x80000000, &r) == std::string("\xEE\xEE\xEE\xEE\xEE\xEE\xEE", 7) && r == -1);
    }
    CHECK(sy::crt_snprintf(m.g, 0, 5, 0x2000, none) == -1 && sy::crt_vsnprintf(m.g, 0x2400, 5, 0, none) == -1);
    m.text(0x2000, "ab%");
    for (int v = 0; v < 2; ++v)
        CHECK(bounded(v, 10, &r) == std::string("\0\xEE\xEE\xEE\xEE\xEE\xEE", 7) && r == -1);
    m.text(0x2000, "");
    for (int v = 0; v < 2; ++v)
        CHECK(bounded(v, 10, &r) == std::string("\0\xEE\xEE\xEE\xEE\xEE\xEE", 7) && r == 0);

    // DbgPrint: trailing white space goes; nothing is logged for an empty text, an error or no format.
    m.text(0x2000, "loaded %d levels \r\n\t");
    m.g.store32(0x3000, 0);
    m.g.store32(0x3004, 4);
    sy::ArrayArgs four(m.g, 0x3000);
    CHECK(sy::dbg_print(m.g, e, 0x2000, four) == 0);
    CHECK(e.lines.size() == 1 && e.lines[0].first == sy::Effects::Level::info &&
          e.lines[0].second == "DbgPrint: loaded 4 levels");
    m.text(0x2000, "");
    CHECK(sy::dbg_print(m.g, e, 0x2000, none) == 0 && e.lines.size() == 1);
    m.text(0x2000, "bad %");
    CHECK(sy::dbg_print(m.g, e, 0x2000, none) == 0 && e.lines.size() == 1);
    CHECK(sy::dbg_print(m.g, e, 0, none) == 0 && e.lines.size() == 1);
    m.text(0x2000, " \n");
    CHECK(sy::dbg_print(m.g, e, 0x2000, none) == 0 && e.lines.size() == 2 && e.lines[1].second == "DbgPrint: ");
}

int main(int argc, char **argv)
{
    test_dos_errors(argc > 1 ? argv[1] : nullptr);
    test_io_devices();
    test_init_ansi_string();
    test_compare_string_n();
    test_multi_byte_and_unicode();
    CHECK(sy::ke_lock_l2() == 0 && sy::ki_apc_normal_routine_nop() == 0);
    test_debug_entries();
    test_raise_exception();
    test_crypt();
    test_terminate_notifications();
    test_xconfig();
    test_links();
    test_modules();
    test_format_fixed();
    test_format_against_c();
    test_print_entries();
    std::printf("system_tests: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

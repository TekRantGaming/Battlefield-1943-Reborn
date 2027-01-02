// Host tests of the files group (task T-0038). They run without the game and without ReXGlue: a plain buffer
// stands for guest memory, and a folder of mixed case names made at run time stands for the game folder.
// Every expected value is the one ReXGlue's entries give on the same platform (see ../README.md).
//
//   files_test <scratch folder>
//
// Exit code 0 when every check passes.
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../files.h"
#include "../guest_path.h"
#include "../wildcard.h"

using namespace bf::platform::files;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
        }                                                                        \
    } while (0)

#define CHECK_EQ(a, b)                                                                              \
    do {                                                                                            \
        ++g_checks;                                                                                 \
        const unsigned long long va = (unsigned long long)(a), vb = (unsigned long long)(b);        \
        if (va != vb) {                                                                             \
            ++g_failures;                                                                           \
            std::printf("FAIL %s:%d: %s == %s (0x%llX != 0x%llX)\n", __FILE__, __LINE__, #a, #b, va, vb); \
        }                                                                                           \
    } while (0)

// Guest memory: 1 MB at guest address 0.
class TestRuntime final : public Runtime {
public:
    std::vector<u8> memory = std::vector<u8>(1 << 20, 0);
    std::set<u32> events;
    std::vector<u32> events_set;
    struct Apc {
        u32 routine, context, argument1, argument2;
    };
    std::vector<Apc> apcs;

    u8 *translate(u32 address) override { return memory.data() + address; }
    u32 read_buffer(u32 address, u32 length, u8 **host) override
    {
        if (0xFFFFFFFFu - address < length || u64(address) + length > memory.size())
            return status::access_violation;
        *host = memory.data() + address;
        return status::success;
    }
    void read_done(u32, u32) override {}
    bool is_event(u32 handle) override { return events.count(handle) != 0; }
    void set_event(u32 handle) override { events_set.push_back(handle); }
    void queue_apc(u32 routine, u32 context, u32 argument1, u32 argument2) override
    {
        apcs.push_back({routine, context, argument1, argument2});
    }

    u32 get32(u32 a) const
    {
        const u8 *p = memory.data() + a;
        return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | p[3];
    }
    u64 get64(u32 a) const { return u64(get32(a)) << 32 | get32(a + 4); }
    void put32(u32 a, u32 v)
    {
        u8 *p = memory.data() + a;
        p[0] = u8(v >> 24), p[1] = u8(v >> 16), p[2] = u8(v >> 8), p[3] = u8(v);
    }
    void put64(u32 a, u64 v)
    {
        put32(a, u32(v >> 32));
        put32(a + 4, u32(v));
    }
    // An X_ANSI_STRING at a with its text at a + 16.
    void put_ansi(u32 a, const std::string &text)
    {
        memory[a] = u8(text.size() >> 8), memory[a + 1] = u8(text.size());
        memory[a + 2] = u8((text.size() + 1) >> 8), memory[a + 3] = u8(text.size() + 1);
        put32(a + 4, a + 16);
        std::memcpy(memory.data() + a + 16, text.data(), text.size());
    }
    // X_OBJECT_ATTRIBUTES at kAttributes naming path.
    u32 attributes(const std::string &path, u32 root = 0)
    {
        put32(kAttributes, root);
        put32(kAttributes + 4, kName);
        put32(kAttributes + 8, 0x40);
        put_ansi(kName, path);
        return kAttributes;
    }

    static constexpr u32 kAttributes = 0x1000;
    static constexpr u32 kName = 0x1100;
};

constexpr u32 kHandleOut = 0x2000;
constexpr u32 kStatusBlock = 0x2010;
constexpr u32 kOffset = 0x2020;
constexpr u32 kInfo = 0x3000;
constexpr u32 kBuffer = 0x10000;
constexpr u32 kEvent = 0xF8000010;

constexpr u32 kGenericRead = 0x80000000;
constexpr u32 kGenericWrite = 0x40000000;
constexpr u32 kSynchronous = 0x20;  // FILE_SYNCHRONOUS_IO_NONALERT
constexpr u32 kDirectory = 0x01;
constexpr u32 kNonDirectory = 0x40;

void write_file(const std::filesystem::path &path, const std::string &text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
}

// The game folder: names in mixed case, as the real package has them (dist/xenon/...).
void make_tree(const std::filesystem::path &root)
{
    std::error_code error;
    std::filesystem::remove_all(root, error);
    write_file(root / "Dist" / "XeNon" / "Levels" / "Wake.Bin", "0123456789ABCDEF");
    write_file(root / "Dist" / "XeNon" / "Levels" / "Iwo.BIN", "iwo");
    write_file(root / "Dist" / "XeNon" / "Levels" / "Notes.txt", "notes");
    write_file(root / "Dist" / "XeNon" / "Menu.dat", std::string(1000, 'm'));
    write_file(root / "ArcadeInfo.XML", "<x/>");
}

u32 open(FileSystem &fs, TestRuntime &rt, const std::string &path, u32 access = kGenericRead,
         u32 options = kSynchronous, u32 disposition = 1, u32 root = 0)
{
    rt.put32(kHandleOut, 0);
    const Answer a = fs.create_file(rt, kHandleOut, access, rt.attributes(path, root), kStatusBlock, 0, 0, 0,
                                    disposition, options);
    CHECK(!a.forward);
    return a.status;
}

void test_paths()
{
    CHECK(canonicalize_path("GAME:\\a\\..\\b\\.\\c") == "GAME:\\b\\c");
    CHECK(canonicalize_path("GAME:\\..\\x") == "GAME:\\x");
    CHECK(canonicalize_path("\\Device\\Harddisk0\\Partition1\\a/b") == "\\Device\\Harddisk0\\Partition1\\a\\b");
    CHECK(find_base_path("GAME:\\a") == "GAME:\\");
    CHECK(find_base_path("GAME:\\a\\b.txt") == "GAME:\\a");
    CHECK(find_base_path("GAME:\\a\\") == "GAME:\\");
    CHECK(find_base_path("GAME:") == "");
    CHECK(find_name("GAME:\\a\\b.txt") == "b.txt");
    CHECK(find_name("GAME:\\a\\") == "a");
    CHECK(trim_path("  GAME:\\x \r\n") == "GAME:\\x");
    CHECK(is_valid_path("GAME:\\a b;c=d", false));
    CHECK(!is_valid_path("GAME:\\a;c", false, true));
    CHECK(!is_valid_path("GAME:\\a|b", false));
    CHECK(!is_valid_path("GAME:\\*.bin", false));
    CHECK(is_valid_path("*.bin", true));
    CHECK(!is_valid_path("*bin", true));
    CHECK(!is_valid_path("caf\xC3\xA9", false));

    Wildcard w;
    w.set("*.bin");
    CHECK(w.match("Wake.BIN"));
    CHECK(!w.match("notes.txt"));
    w.set("w?ke*");
    CHECK(w.match("WAKE.bin"));
    CHECK(!w.match("xwake"));
    w.set("");
    CHECK(w.match("anything"));
}

void test_open_and_read(FileSystem &fs, TestRuntime &rt)
{
    // Lower case and upper case paths find the mixed case files, through both links and the device name.
    CHECK_EQ(open(fs, rt, "game:\\dist\\xenon\\levels\\wake.bin"), status::success);
    const u32 wake = rt.get32(kHandleOut);
    CHECK(is_our_handle(wake));
    CHECK_EQ(rt.get32(kStatusBlock), status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 1);  // FileAction opened
    CHECK_EQ(open(fs, rt, "D:\\DIST\\XENON\\LEVELS\\WAKE.BIN"), status::success);
    const u32 wake2 = rt.get32(kHandleOut);
    CHECK(wake2 != wake);
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition1\\dist/xenon\\LEVELS\\..\\Levels\\Iwo.bin"),
             status::success);
    CHECK_EQ(fs.close(rt.get32(kHandleOut)), status::success);

    // A synchronous read at the current position, twice.
    Answer a = fs.read_file(rt, wake, 0, 0, 0, kStatusBlock, kBuffer, 4, 0);
    CHECK(!a.forward);
    CHECK_EQ(a.status, status::success);
    CHECK_EQ(rt.get32(kStatusBlock), status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 4);
    CHECK(std::memcmp(rt.translate(kBuffer), "0123", 4) == 0);
    a = fs.read_file(rt, wake, 0, 0, 0, kStatusBlock, kBuffer, 4, 0);
    CHECK(std::memcmp(rt.translate(kBuffer), "4567", 4) == 0);

    // The SDK's oddity: an explicit offset of 0 reads from 0 but leaves the position moving on from 8.
    rt.put64(kOffset, 0);
    a = fs.read_file(rt, wake, 0, 0, 0, kStatusBlock, kBuffer, 2, kOffset);
    CHECK(std::memcmp(rt.translate(kBuffer), "01", 2) == 0);
    rt.put32(kInfo, 0xAAAAAAAA);
    fs.query_information_file(rt, wake, kStatusBlock, kInfo, 8, 14);
    CHECK_EQ(rt.get64(kInfo), 10);
    // A nonzero offset sets the position.
    rt.put64(kOffset, 12);
    a = fs.read_file(rt, wake, 0, 0, 0, kStatusBlock, kBuffer, 2, kOffset);
    CHECK(std::memcmp(rt.translate(kBuffer), "CD", 2) == 0);
    fs.query_information_file(rt, wake, kStatusBlock, kInfo, 8, 14);
    CHECK_EQ(rt.get64(kInfo), 14);

    // A read across the end gives what is there.
    a = fs.read_file(rt, wake, 0, 0, 0, kStatusBlock, kBuffer, 8, 0);
    CHECK_EQ(a.status, status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 2);
    // A read at the end gives no byte, which is a failure on both systems (tree.cpp). It leaves the status block.
    a = fs.read_file(rt, wake, 0, 0, 0, kStatusBlock, kBuffer, 8, 0);
    CHECK_EQ(a.status, status::end_of_file);
    CHECK_EQ(rt.get32(kStatusBlock), status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 2);

    // A zero length read does nothing and succeeds.
    a = fs.read_file(rt, wake, 0, 0, 0, kStatusBlock, kBuffer, 0, 0);
    CHECK_EQ(a.status, status::success);

    // A buffer outside guest memory.
    rt.put64(kOffset, 1);
    a = fs.read_file(rt, wake, 0, 0, 0, kStatusBlock, 0xFFFFFFF0, 0x20, kOffset);
    CHECK_EQ(a.status, status::access_violation);
    CHECK_EQ(rt.get32(kStatusBlock), status::success);

    // An event handle that is not an event.
    a = fs.read_file(rt, wake, 0xF8000020, 0, 0, kStatusBlock, kBuffer, 4, 0);
    CHECK_EQ(a.status, status::invalid_handle);
    CHECK_EQ(rt.get32(kStatusBlock), status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 0);

    // Handles that are not ours are forwarded.
    CHECK(fs.read_file(rt, 0xF8000004, 0, 0, 0, kStatusBlock, kBuffer, 4, 0).forward);
    CHECK(fs.query_information_file(rt, 0xF8000004, kStatusBlock, kInfo, 8, 14).forward);
    // An unknown handle of our range.
    CHECK_EQ(fs.read_file(rt, kHandleLast, 0, 0, 0, kStatusBlock, kBuffer, 4, 0).status, status::invalid_handle);

    CHECK_EQ(fs.close(wake), status::success);
    CHECK_EQ(fs.close(wake), status::invalid_handle);
    CHECK_EQ(fs.close(wake2), status::success);
}

void test_async(FileSystem &fs, TestRuntime &rt)
{
    // Without a synchronous option the read is done at once but answers pending, sets the event, queues the
    // APC, and leaves the file signalled for one wait.
    CHECK_EQ(open(fs, rt, "GAME:\\Dist\\Xenon\\Menu.DAT", kGenericRead, 0), status::success);
    const u32 menu = rt.get32(kHandleOut);
    rt.events.insert(kEvent);
    rt.events_set.clear();
    rt.apcs.clear();
    Answer a = fs.read_file(rt, menu, kEvent, 0x82001235, 0x4000, kStatusBlock, kBuffer, 100, 0);
    CHECK_EQ(a.status, status::success);
    CHECK_EQ(rt.get32(kStatusBlock), status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 100);
    CHECK_EQ(rt.events_set.size(), 1);
    CHECK_EQ(rt.apcs.size(), 1);
    if (!rt.apcs.empty()) {
        CHECK_EQ(rt.apcs[0].routine, 0x82001234);
        CHECK_EQ(rt.apcs[0].context, 0x4000);
        CHECK_EQ(rt.apcs[0].argument1, kStatusBlock);
    }
    const int64_t poll = 0;
    CHECK_EQ(fs.wait(menu, &poll), status::success);
    CHECK_EQ(fs.wait(menu, &poll), status::timeout);
    const int64_t short_wait = -10000;  // 1 ms
    CHECK_EQ(fs.wait(menu, &short_wait), status::timeout);

    // At the end of the file an asynchronous read answers end of file instead of pending.
    rt.put64(kOffset, 5000);
    a = fs.read_file(rt, menu, 0, 0, 0, kStatusBlock, kBuffer, 10, kOffset);
    CHECK_EQ(a.status, status::end_of_file);

    // Duplicate shares the object and its position; closing the source keeps the copy.
    u32 copy = 0;
    CHECK_EQ(fs.duplicate(menu, &copy, 1), status::success);
    CHECK(is_our_handle(copy) && copy != menu);
    CHECK_EQ(fs.close(menu), status::invalid_handle);
    CHECK_EQ(fs.query_information_file(rt, copy, kStatusBlock, kInfo, 8, 14).status, status::success);
    CHECK_EQ(rt.get64(kInfo), 100);  // the read past the end failed and left the position
    CHECK_EQ(fs.close(copy), status::success);
    CHECK_EQ(fs.duplicate(menu, &copy, 0), status::invalid_handle);
    CHECK_EQ(copy, 0xFFFFFFFF);
}

void test_open_failures(FileSystem &fs, TestRuntime &rt)
{
    // A missing file: the handle is written as invalid, the status block has "does not exist".
    rt.put32(kHandleOut, 0x1234);
    CHECK_EQ(open(fs, rt, "GAME:\\XenonGameSettings.cfg"), status::object_name_not_found);
    CHECK_EQ(rt.get32(kHandleOut), 0xFFFFFFFF);
    CHECK_EQ(rt.get32(kStatusBlock), status::object_name_not_found);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 5);
    // A missing folder on the way.
    CHECK_EQ(open(fs, rt, "GAME:\\nope\\wake.bin"), status::object_path_not_found);
    // The folder part is cleaned, the last part is not: a last ".." names no child.
    CHECK_EQ(open(fs, rt, "GAME:\\dist\\.."), status::success);
    CHECK_EQ(open(fs, rt, "GAME:\\dist\\.\\xenon\\..\\xenon\\menu.dat"), status::success);
    CHECK_EQ(fs.close(rt.get32(kHandleOut)), status::success);

    // A create on the read only game folder: access denied, action "created" (Reborn's log of GAME:\dvd-prb).
    CHECK_EQ(open(fs, rt, "GAME:\\dvd-prb", kGenericWrite, kSynchronous, 5), status::access_denied);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 5);

    // Create on an existing file: collision, action "exists".
    CHECK_EQ(open(fs, rt, "GAME:\\arcadeinfo.xml", kGenericRead, kSynchronous, 2), status::object_name_collision);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 4);

    // Overwrite on a read only device fails.
    CHECK_EQ(open(fs, rt, "GAME:\\arcadeinfo.xml", kGenericWrite, kSynchronous, 4), status::access_denied);

    // A write open on a read only device silently becomes a read open; the write then fails.
    CHECK_EQ(open(fs, rt, "GAME:\\ArcadeInfo.xml", kGenericRead | kGenericWrite), status::success);
    const u32 info = rt.get32(kHandleOut);
    Answer a = fs.write_file(rt, info, 0, 0, 0, kStatusBlock, kBuffer, 4, 0);
    CHECK_EQ(a.status, status::access_denied);
    CHECK_EQ(rt.get32(kStatusBlock), status::success);
    CHECK_EQ(fs.close(info), status::success);

    // A folder opened as a file.
    CHECK_EQ(open(fs, rt, "GAME:\\dist", kGenericRead, kSynchronous | kNonDirectory), status::file_is_a_directory);

    // Bad names: nothing is written.
    rt.put32(kHandleOut, 0x1234);
    rt.put32(kStatusBlock, 0x5678);
    CHECK_EQ(fs.create_file(rt, kHandleOut, kGenericRead, rt.attributes("GAME:\\a|b"), kStatusBlock, 0, 0, 0, 1,
                            kSynchronous)
                 .status,
             status::object_name_invalid);
    CHECK_EQ(rt.get32(kHandleOut), 0x1234);
    CHECK_EQ(rt.get32(kStatusBlock), 0x5678);
    CHECK_EQ(fs.create_file(rt, kHandleOut, kGenericRead, 0, kStatusBlock, 0, 0, 0, 1, 0).status,
             status::invalid_parameter);

    // Paths no device holds are answered here, as the SDK does.
    for (const char *path : {"save:\\\\profile", "cache:\\\\x"})
        CHECK_EQ(open(fs, rt, path), status::object_path_not_found);
}

void test_information(FileSystem &fs, TestRuntime &rt)
{
    CHECK_EQ(open(fs, rt, "game:\\DIST\\xenon\\menu.dat"), status::success);
    const u32 menu = rt.get32(kHandleOut);

    // Network open information: sizes, attributes normal and read only.
    std::memset(rt.translate(kInfo), 0xCC, 64);
    Answer a = fs.query_information_file(rt, menu, kStatusBlock, kInfo, 56, 34);
    CHECK_EQ(a.status, status::success);
    CHECK_EQ(rt.get64(kInfo + 0x28), 1000);
    CHECK_EQ(rt.get64(kInfo + 0x20), 1024);
    CHECK_EQ(rt.get32(kInfo + 0x30), 0x81);
    CHECK_EQ(rt.get32(kInfo + 0x34), 0);  // cleared before the write
    CHECK_EQ(rt.get64(kInfo + 0x18), rt.get64(kInfo + 0x10));
    CHECK(rt.get64(kInfo + 0x10) > 116444736000000000ull);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 56);

    // Class and length checks come before the handle; unsupported classes fail after clearing the buffer.
    CHECK_EQ(fs.query_information_file(rt, menu, kStatusBlock, kInfo, 64, 5).status, status::invalid_info_class);
    CHECK_EQ(fs.query_information_file(rt, menu, kStatusBlock, kInfo, 55, 34).status, status::info_length_mismatch);
    std::memset(rt.translate(kInfo), 0xCC, 40);
    CHECK_EQ(fs.query_information_file(rt, menu, kStatusBlock, kInfo, 40, 4).status, status::invalid_parameter);
    CHECK_EQ(rt.get32(kInfo), 0);
    CHECK_EQ(fs.query_information_file(rt, menu, kStatusBlock, kInfo, 8, 17).status, status::success);
    CHECK_EQ(fs.query_information_file(rt, menu, kStatusBlock, kInfo, 8, 6).status, status::success);
    CHECK(rt.get64(kInfo) != 0);

    // Set the position, then read from it.
    rt.put64(kInfo, 998);
    CHECK_EQ(fs.set_information_file(rt, menu, kStatusBlock, kInfo, 8, 14).status, status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 8);
    a = fs.read_file(rt, menu, 0, 0, 0, kStatusBlock, kBuffer, 10, 0);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 2);
    // End of file on a file opened for reading: access denied. Basic on a read only device: unsuccessful.
    rt.put64(kInfo, 10);
    CHECK_EQ(fs.set_information_file(rt, menu, kStatusBlock, kInfo, 8, 20).status, status::access_denied);
    CHECK_EQ(fs.set_information_file(rt, menu, kStatusBlock, kInfo, 40, 4).status, status::unsuccessful);
    CHECK_EQ(fs.set_information_file(rt, menu, kStatusBlock, kInfo, 8, 30).status, status::invalid_handle);
    CHECK_EQ(fs.set_information_file(rt, menu, kStatusBlock, kInfo, 4, 16).status, status::success);
    CHECK_EQ(fs.set_information_file(rt, menu, kStatusBlock, kInfo, 8, 5).status, status::invalid_info_class);

    // Volume information.
    CHECK_EQ(fs.query_volume_information_file(rt, menu, kStatusBlock, kInfo, 64, 5).status, status::success);
    CHECK_EQ(rt.get32(kInfo + 4), 255);
    CHECK_EQ(rt.get32(kInfo + 8), 4);
    CHECK(std::memcmp(rt.translate(kInfo + 12), "STFS", 4) == 0);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 16);
    CHECK_EQ(fs.query_volume_information_file(rt, menu, kStatusBlock, kInfo, 24, 3).status, status::success);
    CHECK_EQ(rt.get64(kInfo), 128 * 1024);
    CHECK_EQ(rt.get32(kInfo + 20), 0x200);
    CHECK_EQ(fs.query_volume_information_file(rt, menu, kStatusBlock, kInfo, 24, 1).status, status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 17);
    CHECK_EQ(fs.query_volume_information_file(rt, menu, kStatusBlock, kInfo, 8, 4).status, status::success);
    CHECK_EQ(rt.get32(kInfo), 0x22);
    CHECK_EQ(fs.query_volume_information_file(rt, menu, kStatusBlock, kInfo, 64, 2).status, status::invalid_info_class);

    // The file is open to read only: Windows refuses to flush it, Linux has nothing against it.
#if defined(_WIN32)
    CHECK_EQ(fs.flush_buffers_file(rt, menu, kStatusBlock).status, status::unsuccessful);
#else
    CHECK_EQ(fs.flush_buffers_file(rt, menu, kStatusBlock).status, status::success);
#endif
    CHECK_EQ(fs.close(menu), status::success);

    // Full attributes by path, without regard to case.
    std::memset(rt.translate(kInfo), 0xCC, 64);
    a = fs.query_full_attributes_file(rt, rt.attributes("GAME:\\DIST\\XENON\\LEVELS\\IWO.bin"), kInfo);
    CHECK(!a.forward);
    CHECK_EQ(a.status, status::success);
    CHECK_EQ(rt.get64(kInfo + 0x28), 3);
    CHECK_EQ(rt.get64(kInfo + 0x20), 512);
    CHECK_EQ(rt.get32(kInfo + 0x30), 0x81);
    CHECK_EQ(rt.get32(kInfo + 0x34), 0xCCCCCCCC);  // the padding is not written
    a = fs.query_full_attributes_file(rt, rt.attributes("d:\\dist"), kInfo);
    CHECK_EQ(a.status, status::success);
    CHECK_EQ(rt.get32(kInfo + 0x30), 0x10);
    CHECK_EQ(rt.get64(kInfo + 0x28), 0);
    CHECK_EQ(fs.query_full_attributes_file(rt, rt.attributes("GAME:\\missing.txt"), kInfo).status,
             status::object_name_not_found);
}

void test_directory(FileSystem &fs, TestRuntime &rt)
{
    CHECK_EQ(open(fs, rt, "GAME:\\dist\\xenon\\levels", kGenericRead, kSynchronous | kDirectory), status::success);
    const u32 levels = rt.get32(kHandleOut);
    constexpr u32 kPattern = 0x2100;
    rt.put_ansi(kPattern, "*.BIN");
    std::set<std::string> found;
    Answer a = fs.query_directory_file(rt, levels, 0, 0, 0, kStatusBlock, kInfo, 0x200, kPattern, 0);
    CHECK_EQ(a.status, status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 0x200);
    found.insert(std::string(reinterpret_cast<char *>(rt.translate(kInfo + 0x40)), rt.get32(kInfo + 0x3C)));
    a = fs.query_directory_file(rt, levels, 0, 0, 0, kStatusBlock, kInfo, 0x200, 0, 0);
    CHECK_EQ(a.status, status::success);
    found.insert(std::string(reinterpret_cast<char *>(rt.translate(kInfo + 0x40)), rt.get32(kInfo + 0x3C)));
    CHECK(found.count("Wake.Bin") == 1);
    CHECK(found.count("Iwo.BIN") == 1);
    a = fs.query_directory_file(rt, levels, 0, 0, 0, kStatusBlock, kInfo, 0x200, 0, 0);
    CHECK_EQ(a.status, status::no_more_files);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 0);
    // A restart without a pattern keeps the last pattern.
    a = fs.query_directory_file(rt, levels, 0, 0, 0, kStatusBlock, kInfo, 0x200, 0, 1);
    CHECK_EQ(a.status, status::success);
    CHECK(rt.get32(kInfo + 0x38) == 0x81);
    // No match for a new pattern: no such file. Too small: length mismatch. Bad pattern: invalid parameter.
    rt.put_ansi(kPattern, "*.xyz");
    CHECK_EQ(fs.query_directory_file(rt, levels, 0, 0, 0, kStatusBlock, kInfo, 0x200, kPattern, 0).status,
             status::no_such_file);
    CHECK_EQ(fs.query_directory_file(rt, levels, 0, 0, 0, kStatusBlock, kInfo, 71, kPattern, 0).status,
             status::info_length_mismatch);
    rt.put_ansi(kPattern, "*bin");
    CHECK_EQ(fs.query_directory_file(rt, levels, 0, 0, 0, kStatusBlock, kInfo, 0x200, kPattern, 0).status,
             status::invalid_parameter);
    // A name that does not fit after the 0x40 bytes of the record.
    rt.put_ansi(kPattern, "notes.txt");
    CHECK_EQ(fs.query_directory_file(rt, levels, 0, 0, 0, kStatusBlock, kInfo, 72, kPattern, 0).status,
             status::buffer_overflow);
    CHECK_EQ(fs.query_directory_file(rt, levels, 0, 0, 0, kStatusBlock, kInfo, 80, kPattern, 0).status,
             status::success);

    // Open relative to the folder's handle.
    CHECK_EQ(open(fs, rt, "WAKE.BIN", kGenericRead, kSynchronous, 1, levels), status::success);
    const u32 wake = rt.get32(kHandleOut);
    fs.read_file(rt, wake, 0, 0, 0, kStatusBlock, kBuffer, 3, 0);
    CHECK(std::memcmp(rt.translate(kBuffer), "012", 3) == 0);
    CHECK_EQ(fs.close(wake), status::success);
    CHECK_EQ(fs.close(levels), status::success);
}

void test_writable(const std::filesystem::path &scratch)
{
    // A writable game folder, as with ReXGlue's allow_game_relative_writes.
    const std::filesystem::path root = scratch / "Writable";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root);
    FileSystem fs;
    fs.mount_reborn(root, false);
    TestRuntime rt;

    // A create needs its folder: OpenFile resolves the base path first.
    CHECK_EQ(open(fs, rt, "GAME:\\Save\\Slot\\New.Dat", kGenericRead | kGenericWrite, kSynchronous, 2),
             status::object_path_not_found);
    CHECK_EQ(open(fs, rt, "GAME:\\Save", kGenericRead, kSynchronous | kDirectory, 2), status::success);
    CHECK_EQ(fs.close(rt.get32(kHandleOut)), status::success);
    CHECK_EQ(open(fs, rt, "game:\\SAVE\\Slot", kGenericRead, kSynchronous | kDirectory, 3), status::success);
    CHECK_EQ(fs.close(rt.get32(kHandleOut)), status::success);
    CHECK(std::filesystem::is_directory(root / "Save" / "Slot"));
    CHECK_EQ(open(fs, rt, "GAME:\\Save\\Slot\\New.Dat", kGenericRead | kGenericWrite, kSynchronous, 2),
             status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 2);
    const u32 file = rt.get32(kHandleOut);
    CHECK(std::filesystem::exists(root / "Save" / "Slot" / "New.Dat"));
    std::memcpy(rt.translate(kBuffer), "hello world", 11);
    Answer a = fs.write_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 11, 0);
    CHECK_EQ(a.status, status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 11);
    // ReXGlue's write at an explicit offset still only adds to the position (11 + 5 = 16).
    rt.put64(kOffset, 0);
    std::memcpy(rt.translate(kBuffer), "HELLO", 5);
    a = fs.write_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 5, kOffset);
    fs.query_information_file(rt, file, kStatusBlock, kInfo, 8, 14);
    CHECK_EQ(rt.get64(kInfo), 16);
    rt.put64(kOffset, 6);
    a = fs.read_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 5, kOffset);
    CHECK(std::memcmp(rt.translate(kBuffer), "world", 5) == 0);
    rt.put64(kInfo, 5);
    CHECK_EQ(fs.set_information_file(rt, file, kStatusBlock, kInfo, 8, 20).status, status::success);
    CHECK_EQ(fs.query_information_file(rt, file, kStatusBlock, kInfo, 56, 34).status, status::success);
    CHECK_EQ(rt.get64(kInfo + 0x28), 5);
    CHECK_EQ(rt.get32(kInfo + 0x30), 0x80);
    // Basic information is kept in memory: attributes come back as set.
    std::memset(rt.translate(kInfo), 0, 40);
    rt.put64(kInfo + 0x20, 0x20);
    CHECK_EQ(fs.set_information_file(rt, file, kStatusBlock, kInfo, 40, 4).status, status::success);
    fs.query_information_file(rt, file, kStatusBlock, kInfo, 56, 34);
    CHECK_EQ(rt.get32(kInfo + 0x30), 0x20);
    CHECK_EQ(fs.close(file), status::success);

    // Create again: collision. Overwrite if: the file is made again, empty.
    CHECK_EQ(open(fs, rt, "game:\\save\\slot\\new.dat", kGenericRead | kGenericWrite, kSynchronous, 2),
             status::object_name_collision);
    CHECK_EQ(open(fs, rt, "game:\\save\\slot\\new.dat", kGenericRead | kGenericWrite, kSynchronous, 5),
             status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 3);
    const u32 again = rt.get32(kHandleOut);
    fs.query_information_file(rt, again, kStatusBlock, kInfo, 56, 34);
    CHECK_EQ(rt.get64(kInfo + 0x28), 0);
    CHECK_EQ(fs.close(again), status::success);
    // The file was made again under the case the host had.
    CHECK(std::filesystem::exists(root / "Save" / "Slot"));
}

// A fresh folder for a test.
std::filesystem::path fresh(const std::filesystem::path &path)
{
    std::error_code error;
    std::filesystem::remove_all(path, error);
    std::filesystem::create_directories(path);
    return path;
}

std::string read_host(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    std::string text;
    std::getline(in, text, '\0');
    return text;
}

// Creates path and writes text in it. The handle stays open.
u32 make_file(FileSystem &fs, TestRuntime &rt, const std::string &path, const std::string &text)
{
    CHECK_EQ(open(fs, rt, path, kGenericRead | kGenericWrite, kSynchronous, 2), status::success);
    const u32 handle = rt.get32(kHandleOut);
    CHECK(is_our_handle(handle));
    std::memcpy(rt.translate(kBuffer), text.data(), text.size());
    CHECK_EQ(fs.write_file(rt, handle, 0, 0, 0, kStatusBlock, kBuffer, u32(text.size()), 0).status,
             status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), text.size());
    return handle;
}

// Task T-0107: a package made, written, its root closed with the file open, the root's name on another package.
void test_package(const std::filesystem::path &game, const std::filesystem::path &scratch)
{
    const std::filesystem::path base = fresh(scratch / "Packages");
    const std::filesystem::path first = base / "SAVE1", second = base / "SAVE2";
    FileSystem fs;
    fs.mount_reborn(game, true);
    TestRuntime rt;
    CHECK_EQ(open(fs, rt, "sv:\\slot.dat"), status::object_path_not_found);

    fs.mount_package("sv", "\\Device\\Content\\1\\", first);
    CHECK(std::filesystem::is_directory(first));  // a writable device makes its folder
    const u32 file = make_file(fs, rt, "sv:\\slot.dat", "first");
    u32 copy = 0;
    CHECK_EQ(fs.duplicate(file, &copy, 0), status::success);
    CHECK_EQ(open(fs, rt, "SV:\\", kGenericRead, kSynchronous | kDirectory), status::success);
    const u32 folder = rt.get32(kHandleOut);
    CHECK_EQ(open(fs, rt, "game:\\dist\\xenon\\menu.dat"), status::success);
    const u32 game_file = rt.get32(kHandleOut);

    CHECK_EQ(fs.close_below("sv:"), 2);  // the file's first handle and the root's folder: the duplicate keeps the file
    fs.unmount_package("sv", "\\Device\\Content\\1\\");
    CHECK_EQ(fs.query_information_file(rt, copy, kStatusBlock, kInfo, 56, 34).status, status::success);
    CHECK_EQ(fs.close(copy), status::success);
    for (const u32 handle : {file, folder}) {
        CHECK_EQ(fs.read_file(rt, handle, 0, 0, 0, kStatusBlock, kBuffer, 5, 0).status, status::invalid_handle);
        CHECK_EQ(fs.query_information_file(rt, handle, kStatusBlock, kInfo, 56, 34).status, status::invalid_handle);
        CHECK_EQ(fs.close(handle), status::invalid_handle);
    }
    CHECK_EQ(fs.read_file(rt, game_file, 0, 0, 0, kStatusBlock, kBuffer, 5, 0).status, status::success);
    CHECK_EQ(open(fs, rt, "sv:\\slot.dat"), status::object_path_not_found);
    CHECK_EQ(open(fs, rt, "\\Device\\Content\\1\\slot.dat"), status::object_path_not_found);
    CHECK(read_host(first / "slot.dat") == "first");

    fs.mount_package("sv", "\\Device\\Content\\2\\", second);
    CHECK_EQ(open(fs, rt, "sv:\\slot.dat"), status::object_name_not_found);  // the other package is empty
    const u32 other = make_file(fs, rt, "sv:\\slot.dat", "second package");
    CHECK(read_host(first / "slot.dat") == "first");
    CHECK_EQ(fs.close_below("SV:"), 1);  // the link is found without regard to case
    CHECK_EQ(fs.close(other), status::invalid_handle);
    fs.unmount_package("SV", "\\Device\\Content\\2\\");
    CHECK_EQ(open(fs, rt, "sv:\\slot.dat"), status::object_path_not_found);
    CHECK(read_host(second / "slot.dat") == "second package");

    std::error_code error;
    CHECK(std::filesystem::remove_all(first, error) == 2 && !error);  // nothing holds it
    CHECK_EQ(fs.close(game_file), status::success);
    CHECK_EQ(fs.open_handles(), 0);
}

void test_package_rules(const std::filesystem::path &game, const std::filesystem::path &scratch)
{
    const std::filesystem::path base = fresh(scratch / "Rules");
    FileSystem fs;
    fs.mount_reborn(game, true);
    TestRuntime rt;
    const std::string one = "\\Device\\Content\\1\\", ten = "\\Device\\Content\\10\\";
    fs.mount_package("a", one, base / "A");
    fs.mount_package("b", ten, base / "B");
    const u32 in_a = make_file(fs, rt, "a:\\x", "a");
    u32 in_b = make_file(fs, rt, "b:\\x", "b");

    // Package 1 is no prefix of package 10, and the target is compared with regard to case.
    // Another case of the target closes nothing.
    fs.add_link("lower:", "\\device\\content\\10\\");
    CHECK_EQ(fs.close_below("lower:"), 1);
    CHECK_EQ(open(fs, rt, "b:\\x", kGenericRead | kGenericWrite), status::success);
    in_b = rt.get32(kHandleOut);
    // A link to a link is not followed: no path starts with "b:".
    fs.add_link("alias:", "b:");
    CHECK_EQ(fs.close_below("alias:"), 0);
    CHECK(!fs.remove_mount("\\Device\\Content\\10"));  // only the exact path

    // A device taken away with a file open, then the one behind it: both handles work on.
    fs.unmount_package("a", one);
    CHECK_EQ(fs.write_file(rt, in_a, 0, 0, 0, kStatusBlock, kBuffer, 1, 0).status, status::success);
    CHECK_EQ(fs.query_information_file(rt, in_b, kStatusBlock, kInfo, 56, 34).status, status::success);
    CHECK_EQ(rt.get32(kInfo + 0x30), 0x80);
    CHECK_EQ(fs.close(in_a), status::success);

    // What the game set on an entry goes with the device.
    std::memset(rt.translate(kInfo), 0, 40);
    rt.put64(kInfo + 0x20, 0x20);
    CHECK_EQ(fs.set_information_file(rt, in_b, kStatusBlock, kInfo, 40, 4).status, status::success);
    CHECK_EQ(fs.query_information_file(rt, in_b, kStatusBlock, kInfo, 56, 34).status, status::success);
    CHECK_EQ(rt.get32(kInfo + 0x30), 0x20);
    CHECK_EQ(fs.close_below("b:"), 1);
    fs.unmount_package("b", ten);
    fs.mount_package("b", ten, base / "B");
    CHECK_EQ(fs.query_full_attributes_file(rt, rt.attributes("b:\\x"), kInfo).status, status::success);
    CHECK_EQ(rt.get32(kInfo + 0x30), 0x80);

    // A renamed file closes with its package.
    const u32 moved = make_file(fs, rt, "b:\\old", "m");
    std::memset(rt.translate(kInfo), 0, 16);
    rt.put_ansi(kInfo + 8, "b:\\new");
    CHECK_EQ(fs.set_information_file(rt, moved, kStatusBlock, kInfo, 16, 10).status, status::success);
    CHECK_EQ(fs.close_below("b:"), 1);
    CHECK(read_host(base / "B" / "new") == "m");

    // A root with the name of one of the game's links gets no link. Its close is the game's close.
    fs.mount_package("d", one, base / "D");
    CHECK_EQ(open(fs, rt, "d:\\dist\\xenon\\menu.dat"), status::success);
    const u32 game_file = rt.get32(kHandleOut);
    CHECK_EQ(fs.close_below("d:"), 1);
    CHECK_EQ(fs.close(game_file), status::invalid_handle);
    CHECK(fs.remove_link("D:"));
    CHECK(!fs.remove_link("d:"));
    CHECK(fs.remove_mount(one));

    // With no link of that name nothing closes, as in the SDK.
    CHECK_EQ(open(fs, rt, "game:\\dist\\xenon\\menu.dat"), status::success);
    const u32 everywhere = rt.get32(kHandleOut);
    CHECK_EQ(open(fs, rt, "b:\\x"), status::success);
    const u32 last = rt.get32(kHandleOut);
    CHECK_EQ(fs.close_below("none:"), 0);
    CHECK_EQ(fs.close(everywhere), status::success);
    CHECK_EQ(fs.close(last), status::success);
    CHECK_EQ(fs.open_handles(), 0);
}

// Packages come and go while other threads open files.
void test_package_threads(const std::filesystem::path &game, const std::filesystem::path &scratch)
{
    const std::filesystem::path base = fresh(scratch / "Threads");
    write_file(base / "P" / "f", "data");
    FileSystem fs;
    fs.mount_reborn(game, true);
    std::atomic<bool> stop{false};
    std::atomic<u32> bad{0}, game_opens{0}, package_opens{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 3; ++i) {
        threads.emplace_back([&, i] {
            TestRuntime rt;
            const bool package = i != 0;
            const std::string path = package ? "p:\\f" : "game:\\dist\\xenon\\menu.dat";
            while (!stop) {
                const Answer a = fs.create_file(rt, kHandleOut, kGenericRead, rt.attributes(path), kStatusBlock, 0, 0,
                                                0, 1, kSynchronous);
                if (a.forward || a.status != status::success) {
                    // The package may be away. The game's file never is.
                    if (!package || (!a.forward && a.status != status::object_name_not_found &&
                                     a.status != status::object_path_not_found))
                        ++bad;
                    continue;
                }
                const u32 handle = rt.get32(kHandleOut);
                const u32 read = fs.read_file(rt, handle, 0, 0, 0, kStatusBlock, kBuffer, 4, 0).status;
                const u32 closed = fs.close(handle);
                if (!package && (read != status::success || closed != status::success))
                    ++bad;
                if (package && read != status::success && read != status::invalid_handle)
                    ++bad;
                if (package)
                    ++package_opens;
                else
                    ++game_opens;
            }
        });
    }
    // Until every kind of thread had its turn, and for 300 rounds at least.
    for (u32 n = 1; n <= 300 || ((!game_opens || !package_opens) && n <= 100000); ++n) {
        const std::string device = "\\Device\\Content\\" + std::to_string(n) + "\\";
        fs.mount_package("p", device, base / "P");
        std::this_thread::yield();
        if (n % 7 == 0 || !package_opens)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        fs.close_below("p:");
        fs.unmount_package("p", device);
    }
    stop = true;
    for (std::thread &thread : threads)
        thread.join();
    CHECK_EQ(bad.load(), 0);
    CHECK(game_opens.load() != 0);
    CHECK(package_opens.load() != 0);
    CHECK_EQ(fs.open_handles(), 0);
}

}  // namespace

// The null device of the raw partitions (task T-0172). Each expected value is the answer of ReXGlue's NullDevice,
// NullEntry and NullFile through its VirtualFileSystem::OpenFile, XFile and the io entries (null_device.cpp,
// null_entry.cpp, null_file.cpp, entry.h, virtual_file_system.cpp, xfile.cpp, xboxkrnl_io.cpp,
// xboxkrnl_io_info.cpp of the SDK in local/reborn), read step by step.
const u32 kWriteData = 0x2;

// rex::memory::hash_combine(seed, path) as files.cpp has it, for the internal information.
u64 path_hash(size_t seed, const std::string &path)
{
    seed ^= std::hash<std::string>{}(path) + 0x9E3779B9 + (seed << 6) + (seed >> 2);
    return u64(seed);
}

void test_null_entry(FileSystem &fs, TestRuntime &rt, const std::string &path, const std::string &registered)
{
    // An open for reading and writing succeeds with the action "opened".
    rt.put32(kStatusBlock, 0xAAAAAAAA);
    rt.put32(kStatusBlock + 4, 0xAAAAAAAA);
    CHECK_EQ(open(fs, rt, path, kGenericRead | kGenericWrite), status::success);
    const u32 file = rt.get32(kHandleOut);
    CHECK(is_our_handle(file));
    CHECK_EQ(rt.get32(kStatusBlock), status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 1);

    // A read gives no bytes and leaves the buffer alone. The position stays where it was.
    std::memset(rt.translate(kBuffer), 0xAA, 32);
    Answer a = fs.read_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 16, 0);
    CHECK(!a.forward);
    CHECK_EQ(a.status, status::success);
    CHECK_EQ(rt.get32(kStatusBlock), status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 0);
    CHECK_EQ(rt.get32(kBuffer), 0xAAAAAAAA);
    CHECK_EQ(fs.query_information_file(rt, file, kStatusBlock, kInfo, 8, 14).status, status::success);
    CHECK_EQ(rt.get64(kInfo), 0);
    // XFile::ReadInternal still sets the position for a nonzero offset, then adds the 0 bytes read.
    rt.put64(kOffset, 0x2000);
    a = fs.read_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 16, kOffset);
    CHECK_EQ(a.status, status::success);
    fs.query_information_file(rt, file, kStatusBlock, kInfo, 8, 14);
    CHECK_EQ(rt.get64(kInfo), 0x2000);
    // XFile's checks of the guest buffer come first.
    CHECK_EQ(fs.read_file(rt, file, 0, 0, 0, kStatusBlock, 0xFFFFFFF0, 0x20, 0).status, status::access_violation);
    // A scatter read is the same: no bytes, success.
    rt.put32(kInfo, kBuffer);
    a = fs.read_file_scatter(rt, file, 0, 0, 0, kStatusBlock, kInfo, 16, 0);
    CHECK_EQ(a.status, status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 0);

    // A write takes the bytes: success, a count of 0, the position unchanged.
    std::memcpy(rt.translate(kBuffer), "write me", 8);
    a = fs.write_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 8, 0);
    CHECK(!a.forward);
    CHECK_EQ(a.status, status::success);
    CHECK_EQ(rt.get32(kStatusBlock), status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 0);
    rt.put64(kOffset, 0x10);
    CHECK_EQ(fs.write_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 8, kOffset).status, status::success);
    fs.query_information_file(rt, file, kStatusBlock, kInfo, 8, 14);
    CHECK_EQ(rt.get64(kInfo), 0x2000);

    // A length change succeeds and keeps nothing: the size stays 0.
    rt.put64(kInfo, 0x100000);
    CHECK_EQ(fs.set_information_file(rt, file, kStatusBlock, kInfo, 8, 20).status, status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 8);
    rt.put64(kInfo, 0x100000);
    CHECK_EQ(fs.set_information_file(rt, file, kStatusBlock, kInfo, 8, 19).status, status::success);

    // Network open information: all times, both sizes 0, the attributes "normal".
    std::memset(rt.translate(kInfo), 0xCC, 64);
    CHECK_EQ(fs.query_information_file(rt, file, kStatusBlock, kInfo, 56, 34).status, status::success);
    CHECK_EQ(rt.get64(kInfo + 0x00), 0);
    CHECK_EQ(rt.get64(kInfo + 0x10), 0);
    CHECK_EQ(rt.get64(kInfo + 0x20), 0);
    CHECK_EQ(rt.get64(kInfo + 0x28), 0);
    CHECK_EQ(rt.get32(kInfo + 0x30), 0x80);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 56);
    // The internal and sector information hash the entry's path as registered, whatever spelling was asked.
    CHECK_EQ(fs.query_information_file(rt, file, kStatusBlock, kInfo, 8, 6).status, status::success);
    CHECK_EQ(rt.get64(kInfo), path_hash(0, registered));
    CHECK_EQ(fs.query_information_file(rt, file, kStatusBlock, kInfo, 4, 26).status, status::success);
    const u64 sector = path_hash(size_t(82589933LL), registered);
    const u32 word = u32(sector ^ (sector >> 32));
        CHECK_EQ(rt.get32(kInfo), word << 24 | (word & 0xFF00) << 8 | (word >> 8 & 0xFF00) | word >> 24);

    // Basic information: the base Entry keeps none, so unsuccessful, and nothing changes.
    std::memset(rt.translate(kInfo), 0, 40);
    rt.put64(kInfo + 0x00, 0x01D0000000000000ull);
    rt.put32(kInfo + 0x20, 0x01);
    CHECK_EQ(fs.set_information_file(rt, file, kStatusBlock, kInfo, 40, 4).status, status::unsuccessful);
    CHECK_EQ(rt.get32(kStatusBlock), status::unsuccessful);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 40);
    fs.query_information_file(rt, file, kStatusBlock, kInfo, 56, 34);
    CHECK_EQ(rt.get64(kInfo), 0);
    CHECK_EQ(rt.get32(kInfo + 0x30), 0x80);

    // A rename is not supported; the target's checks come first.
    std::memset(rt.translate(kInfo), 0, 64);
    rt.put_ansi(kInfo + 8, "\\Device\\Harddisk0\\Partition9");
    CHECK_EQ(fs.set_information_file(rt, file, kStatusBlock, kInfo, 16, 10).status, status::not_supported);
    CHECK_EQ(rt.get32(kStatusBlock), status::not_supported);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 16);
    rt.put_ansi(kInfo + 8, "\\Device\\Harddisk0\\a|b");
    CHECK_EQ(fs.set_information_file(rt, file, kStatusBlock, kInfo, 16, 10).status, status::object_name_invalid);

    // The volume is NullDevice's.
    CHECK_EQ(fs.query_volume_information_file(rt, file, kStatusBlock, kInfo, 24, 3).status, status::success);
    CHECK_EQ(rt.get64(kInfo + 0x00), 0x10);
    CHECK_EQ(rt.get64(kInfo + 0x08), 0x10);
    CHECK_EQ(rt.get32(kInfo + 0x10), 0x80);
    CHECK_EQ(rt.get32(kInfo + 0x14), 0x200);
    CHECK_EQ(fs.query_volume_information_file(rt, file, kStatusBlock, kInfo, 64, 5).status, status::success);
    CHECK_EQ(rt.get32(kInfo + 0), 0);
    CHECK_EQ(rt.get32(kInfo + 4), 40);
    CHECK_EQ(rt.get32(kInfo + 8), 10);
    CHECK(std::memcmp(rt.translate(kInfo + 12), "NullDevice", 10) == 0);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 22);
    CHECK_EQ(fs.query_volume_information_file(rt, file, kStatusBlock, kInfo, 16, 5).status, status::buffer_overflow);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 12);
    CHECK_EQ(fs.query_volume_information_file(rt, file, kStatusBlock, kInfo, 24, 1).status, status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 17);
    CHECK_EQ(fs.query_volume_information_file(rt, file, kStatusBlock, kInfo, 8, 4).status, status::success);
    CHECK_EQ(rt.get32(kInfo), 0x22);

    // An entry has no children: a listing ends at once.
    CHECK_EQ(fs.query_directory_file(rt, file, 0, 0, 0, kStatusBlock, kInfo, 0x100, 0, 0).status,
             status::no_such_file);
    const u32 pattern = 0x2100;
    rt.put_ansi(pattern, "*.*");
    CHECK_EQ(fs.query_directory_file(rt, file, 0, 0, 0, kStatusBlock, kInfo, 0x100, pattern, 0).status,
             status::no_such_file);

    CHECK_EQ(fs.flush_buffers_file(rt, file, kStatusBlock).status, status::success);

    // Duplicate, close, wait: the same as for a host file. The reads and writes above signalled the file.
    u32 copy = 0;
    CHECK_EQ(fs.duplicate(file, &copy, 0), status::success);
    const int64_t poll = 0;
    CHECK_EQ(fs.wait(copy, &poll), status::success);
    CHECK_EQ(fs.wait(copy, &poll), status::timeout);
    CHECK_EQ(fs.close(copy), status::success);
    CHECK_EQ(fs.close(file), status::success);
}

void test_null_device(const std::filesystem::path &game)
{
    FileSystem fs;
    fs.mount_reborn(game, true);
    TestRuntime rt;

    // Before the null device is registered such a path has no device.
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition0"), status::object_path_not_found);
    CHECK_EQ(fs.query_full_attributes_file(rt, rt.attributes("\\Device\\Harddisk0\\Cache0"), kInfo).status,
             status::object_path_not_found);

    fs.add_reborn_null_device();

    // The spellings the game uses (strings at 0x8207277C, 0x820727C4 and 0x820727E0 of the image), and others.
    test_null_entry(fs, rt, "\\Device\\Harddisk0\\partition0", "\\Partition0");
    test_null_entry(fs, rt, "\\Device\\Harddisk0\\Partition0", "\\Partition0");
    test_null_entry(fs, rt, "\\Device\\Harddisk0\\Cache0", "\\Cache0");
    test_null_entry(fs, rt, "\\DEVICE\\HARDDISK0\\CACHE1", "\\Cache1");
    test_null_entry(fs, rt, "\\Device\\Harddisk0\\.\\x\\..\\Cache1", "\\Cache1");

    // Access the open did not ask for: NullFile checks read_data, write_data and append_data, and write_data
    // for a length change.
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Cache0", kWriteData), status::success);
    u32 file = rt.get32(kHandleOut);
    CHECK_EQ(fs.read_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 4, 0).status, status::access_denied);
    CHECK_EQ(rt.get32(kStatusBlock), status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 1);
    // A zero length read checks nothing.
    CHECK_EQ(fs.read_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 0, 0).status, status::success);
    CHECK_EQ(fs.write_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 4, 0).status, status::success);
    CHECK_EQ(fs.close(file), status::success);
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Cache0", kGenericRead), status::success);
    file = rt.get32(kHandleOut);
    CHECK_EQ(fs.write_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 4, 0).status, status::access_denied);
    CHECK_EQ(rt.get32(kStatusBlock), status::success);
    rt.put64(kInfo, 4);
    CHECK_EQ(fs.set_information_file(rt, file, kStatusBlock, kInfo, 8, 20).status, status::access_denied);
    CHECK_EQ(fs.close(file), status::success);
    // append_data alone writes but cannot change the length.
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Cache0", 0x4), status::success);
    file = rt.get32(kHandleOut);
    CHECK_EQ(fs.write_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 4, 0).status, status::success);
    CHECK_EQ(fs.set_information_file(rt, file, kStatusBlock, kInfo, 8, 20).status, status::access_denied);
    CHECK_EQ(fs.close(file), status::success);

    // Asynchronous: the read is done and answers pending, sets the event and queues the APC.
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition0", kGenericRead | kGenericWrite, 0), status::success);
    file = rt.get32(kHandleOut);
    rt.events.insert(kEvent);
    rt.events_set.clear();
    rt.apcs.clear();
    Answer a = fs.read_file(rt, file, kEvent, 0x82001234, 0x4000, kStatusBlock, kBuffer, 64, 0);
    CHECK_EQ(a.status, status::success);
    CHECK_EQ(rt.get32(kStatusBlock), status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 0);
    CHECK_EQ(rt.events_set.size(), 1);
    CHECK_EQ(rt.apcs.size(), 1);
    CHECK_EQ(fs.write_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 4, 0).status, status::success);

    // Opened again as the root of a relative open: an entry has no children.
    CHECK_EQ(open(fs, rt, "x", kGenericRead, kSynchronous, 1, file), status::object_path_not_found);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 5);
    CHECK_EQ(fs.close(file), status::success);

    // The dispositions on an entry that is there.
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition0", kGenericRead, kSynchronous, 3), status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 1);
    CHECK_EQ(fs.close(rt.get32(kHandleOut)), status::success);
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition0", kGenericRead, kSynchronous, 2),
             status::object_name_collision);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 4);
    CHECK_EQ(rt.get32(kHandleOut), 0xFFFFFFFF);
    // Supersede and overwrite: an entry can be neither deleted nor truncated. ReXGlue leaves its action unset.
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition0", kGenericWrite, kSynchronous, 0), status::access_denied);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 5);
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition0", kGenericWrite, kSynchronous, 4), status::access_denied);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 5);
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition0", kGenericWrite, kSynchronous, 5), status::access_denied);
    // A directory open of an entry still opens it; a non directory open too.
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Cache1", kGenericRead, kSynchronous | kDirectory), status::success);
    CHECK_EQ(fs.close(rt.get32(kHandleOut)), status::success);
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Cache1", kGenericRead, kSynchronous | kNonDirectory),
             status::success);
    CHECK_EQ(fs.close(rt.get32(kHandleOut)), status::success);

    // A name the root does not hold: no such file, and nothing is made (CreatePath finds no device for "Device").
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition2"), status::object_name_not_found);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 5);
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition2", kGenericWrite, kSynchronous, 3), status::access_denied);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 5);
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition2", kGenericWrite, kSynchronous, 2), status::access_denied);
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition2"), status::object_name_not_found);
    // Without an update folder, PartitionUpdate lands on the null device too, and is not there.
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\PartitionUpdate\\default.xex"), status::object_path_not_found);

    // Paths below an entry: the entry has no children, and NullDevice::ResolvePath finds nothing below one.
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition0\\file.bin"), status::object_path_not_found);
    CHECK_EQ(rt.get32(kStatusBlock), status::object_path_not_found);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 5);
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition0\\file.bin", kGenericWrite, kSynchronous, 5),
             status::object_path_not_found);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 5);
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Cache0\\a\\b.bin", kGenericWrite, kSynchronous, 3),
             status::object_path_not_found);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 5);

    // Full attributes by path: the three entries, the root folder, and nothing below an entry.
    std::memset(rt.translate(kInfo), 0xCC, 64);
    a = fs.query_full_attributes_file(rt, rt.attributes("\\Device\\Harddisk0\\CACHE0"), kInfo);
    CHECK(!a.forward);
    CHECK_EQ(a.status, status::success);
    CHECK_EQ(rt.get64(kInfo + 0x00), 0);
    CHECK_EQ(rt.get64(kInfo + 0x08), 0);
    CHECK_EQ(rt.get64(kInfo + 0x10), 0);
    CHECK_EQ(rt.get64(kInfo + 0x18), 0);
    CHECK_EQ(rt.get64(kInfo + 0x20), 0);
    CHECK_EQ(rt.get64(kInfo + 0x28), 0);
    CHECK_EQ(rt.get32(kInfo + 0x30), 0x80);
    CHECK_EQ(rt.get32(kInfo + 0x34), 0xCCCCCCCC);
    CHECK_EQ(fs.query_full_attributes_file(rt, rt.attributes("\\Device\\Harddisk0\\partition0"), kInfo).status,
             status::success);
    CHECK_EQ(fs.query_full_attributes_file(rt, rt.attributes("\\Device\\Harddisk0\\Cache1\\"), kInfo).status,
             status::success);
    CHECK_EQ(fs.query_full_attributes_file(rt, rt.attributes("\\Device\\Harddisk0"), kInfo).status, status::success);
    CHECK_EQ(rt.get32(kInfo + 0x30), 0x10);
    CHECK_EQ(fs.query_full_attributes_file(rt, rt.attributes("\\Device\\Harddisk0\\Partition0\\x"), kInfo).status,
             status::object_path_not_found);
    CHECK_EQ(fs.query_full_attributes_file(rt, rt.attributes("\\Device\\Harddisk0\\Cache2"), kInfo).status,
             status::object_name_not_found);

    // The game partition, registered first, still answers from the game folder.
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Partition1\\ArcadeInfo.XML"), status::success);
    file = rt.get32(kHandleOut);
    CHECK_EQ(fs.read_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 4, 0).status, status::success);
    CHECK(std::memcmp(rt.translate(kBuffer), "<x/>", 4) == 0);
    CHECK_EQ(fs.close(file), status::success);

    // The close of the game's link leaves an entry of the null device open.
    CHECK_EQ(open(fs, rt, "\\Device\\Harddisk0\\Cache0"), status::success);
    file = rt.get32(kHandleOut);
    CHECK_EQ(fs.close_below("game:"), 0);
    CHECK_EQ(fs.close(file), status::success);
    CHECK_EQ(fs.open_handles(), 0);

    // Registration order decides: a null device registered before the game partition takes its paths, as
    // ReXGlue's note in Runtime::SetupVfs says.
    FileSystem first;
    first.add_reborn_null_device();
    first.mount_reborn(game, true);
    CHECK_EQ(open(first, rt, "\\Device\\Harddisk0\\Partition1\\ArcadeInfo.XML"), status::object_path_not_found);
    CHECK_EQ(open(first, rt, "game:\\ArcadeInfo.XML"), status::object_path_not_found);
    CHECK_EQ(open(first, rt, "\\Device\\Harddisk0\\Partition0"), status::success);
    CHECK_EQ(first.close(rt.get32(kHandleOut)), status::success);

    // Another null device with its own names, below a mount path of its own.
    FileSystem other;
    other.add_null_device("\\Device\\Mu0", {"\\Data", "\\System"});
    CHECK_EQ(open(other, rt, "\\Device\\Mu0\\system"), status::success);
    file = rt.get32(kHandleOut);
    CHECK_EQ(other.query_information_file(rt, file, kStatusBlock, kInfo, 8, 6).status, status::success);
    CHECK_EQ(rt.get64(kInfo), path_hash(0, "\\System"));
    CHECK_EQ(other.close(file), status::success);
    CHECK_EQ(open(other, rt, "\\Device\\Mu0\\Partition0"), status::object_name_not_found);
}

// A device whose files lie in the program's memory: read only, at any case, and whoever has one open keeps it.
void test_memory_device()
{
    FileSystem fs;
    TestRuntime rt;
    auto bytes = std::make_shared<std::vector<uint8_t>>(3000);
    for (size_t i = 0; i < bytes->size(); ++i)
        (*bytes)[i] = uint8_t(i * 7);
    CHECK(fs.add_memory_device("\\Device\\Kept", {{"\\wake\\level-00.fbrb", bytes}, {"\\wake\\terrain-00.fbrb", bytes}}));
    CHECK(!fs.add_memory_device("\\device\\kept", {{"\\other", bytes}}));
    fs.add_link("KEPT:", "\\Device\\Kept");
    CHECK_EQ(open(fs, rt, "KEPT:\\nothing"), status::object_name_not_found);
    CHECK_EQ(open(fs, rt, "KEPT:\\wake\\nothing"), status::object_name_not_found);
    CHECK_EQ(open(fs, rt, "KEPT:\\level-00.fbrb"), status::object_name_not_found);
    CHECK_EQ(open(fs, rt, "KEPT:\\iwo\\level-00.fbrb"), status::object_path_not_found);
    CHECK_EQ(open(fs, rt, "kept:\\Wake\\terrain-00.fbrb"), status::success);
    CHECK_EQ(fs.close(rt.get32(kHandleOut)), status::success);
    CHECK_EQ(open(fs, rt, "kept:\\Wake\\Level-00.fbrb"), status::success);
    const u32 file = rt.get32(kHandleOut);
    CHECK_EQ(fs.read_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 512, 0).status, status::success);
    CHECK_EQ(rt.get32(kStatusBlock + 4), 512);
    CHECK(std::memcmp(rt.translate(kBuffer), bytes->data(), 512) == 0);
    // The device goes, and the file stays for whoever has it.
    fs.remove_mount("\\Device\\Kept");
    bytes.reset();
    size_t all = 512;
    while (fs.read_file(rt, file, 0, 0, 0, kStatusBlock, kBuffer, 1024, 0).status == status::success)
        all += rt.get32(kStatusBlock + 4);
    CHECK_EQ(all, 3000);
    CHECK_EQ(fs.close(file), status::success);
    CHECK_EQ(open(fs, rt, "KEPT:\\wake\\level-00.fbrb"), status::object_path_not_found);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        std::printf("usage: files_test <scratch folder>\n");
        return 2;
    }
    const std::filesystem::path scratch = std::filesystem::absolute(argv[1]);
    const std::filesystem::path game = scratch / "Game";
    make_tree(game);

    test_paths();
    {
        FileSystem fs;
        fs.mount_reborn(game, true);
        TestRuntime rt;
        test_open_and_read(fs, rt);
        test_async(fs, rt);
        test_open_failures(fs, rt);
        test_information(fs, rt);
        test_directory(fs, rt);
        CHECK_EQ(fs.open_handles(), 1);
    }
    test_writable(scratch);
    test_package(game, scratch);
    test_package_rules(game, scratch);
    test_package_threads(game, scratch);
    test_null_device(game);
    test_memory_device();

#if defined(_WIN32)
    const char *platform = "windows";
#else
    const char *platform = "linux";
#endif
    std::printf("files_test %s: %d checks, %d failed\n", platform, g_checks, g_failures);
    return g_failures ? 1 : 0;
}

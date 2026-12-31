// The files group against SDK 0.12's own kernel (task T-0038): the same random calls on both, every answer, every
// byte of guest memory, every event and APC, and at the end the files on the disk compared.
//
//   sdk_diff <scratch folder> [<seed> [<steps>]]
//
// The SDK runs in this process (port/platform/tests/sdk_kernel). Both sides have a game folder of their own and two
// content packages, equal in every byte. Only the times of files made here may differ: they are compared as "now".
// Exit code 0 when all was the same. The first difference ends the run, since both file systems differ from there on.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "../files.h"
#include "../../../tests/sdk_kernel/sdk_kernel.h"

using namespace bf::platform::files;
using bf::platform::tests::SdkKernel;
namespace stdfs = std::filesystem;

namespace {

constexpr u32 kZoneSize = 0x30000;

// The parts of the guest zone.
constexpr u32 kAttributes = 0x000;
constexpr u32 kName = 0x040;     // an X_ANSI_STRING, its text behind it
constexpr u32 kPattern = 0x800;  // another
constexpr u32 kHandleOut = 0xC00;
constexpr u32 kStatusBlock = 0xC10;
constexpr u32 kOffset = 0xC20;
constexpr u32 kTimeout = 0xC30;
constexpr u32 kSegments = 0xC40;
constexpr u32 kInfo = 0x1000;
constexpr u32 kInfoSize = 0x800;
constexpr u32 kTimes = 0x1800;  // copies of what a query answered go nowhere, so this is only a mark
constexpr u32 kBuffer = 0x4000;
constexpr u32 kBufferSize = kZoneSize - kBuffer;

u32 load32(const u8 *p)
{
    return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | p[3];
}
u64 load64(const u8 *p)
{
    return u64(load32(p)) << 32 | load32(p + 4);
}
void store32(u8 *p, u32 v)
{
    p[0] = u8(v >> 24), p[1] = u8(v >> 16), p[2] = u8(v >> 8), p[3] = u8(v);
}
void store64(u8 *p, u64 v)
{
    store32(p, u32(v >> 32));
    store32(p + 4, u32(v));
}

using Call = std::array<u32, 3>;

// Our side: the zone's addresses in a plain buffer.
class OurRuntime final : public Runtime {
public:
    u32 zone = 0;
    std::vector<u8> memory = std::vector<u8>(kZoneSize);
    std::map<u32, bool> events;  // by the SDK's handles, which the test gives to both
    std::vector<Call> calls;
    u32 routine = 0;

    u8 *translate(u32 address) override { return memory.data() + (address - zone); }
    u32 read_buffer(u32 address, u32 length, u8 **host) override
    {
        // Guest address 0 is in a heap, so the SDK and the program hand it to the host's read, which cannot write there.
        if (!address) {
            *host = nullptr;
            return status::success;
        }
        if (address < zone || address - zone > kZoneSize || length > kZoneSize - (address - zone))
            return status::access_violation;
        *host = translate(address);
        return status::success;
    }
    void read_done(u32, u32) override {}
    bool is_event(u32 handle) override { return events.count(handle) != 0; }
    void set_event(u32 handle) override { events[handle] = true; }
    void queue_apc(u32 which, u32 context, u32 argument1, u32 argument2) override
    {
        if (which == routine)
            calls.push_back({context, argument1, argument2});
    }
};

struct Handle {
    u32 sdk;
    u32 ours;
};

class Test {
public:
    Test(const stdfs::path &scratch, uint64_t seed, SdkKernel &sdk)
        : random_(seed), kernel_(sdk), roots_{scratch / "sdk", scratch / "ours"}
    {
    }

    static void make_trees(const stdfs::path &scratch);
    bool run(SdkKernel::Caller &caller, int steps);

private:
    // ---- chance ----
    u32 below(u32 n) { return u32(random_() % n); }
    bool chance(u32 percent) { return below(100) < percent; }
    template <class T>
    const T &one_of(const std::vector<T> &all)
    {
        return all[below(u32(all.size()))];
    }

    std::string random_case(std::string text)
    {
        if (chance(50))
            return text;
        for (char &c : text)
            if (chance(50))
                c = char(chance(50) ? std::toupper(static_cast<unsigned char>(c))
                                    : std::tolower(static_cast<unsigned char>(c)));
        return text;
    }

    // A path below a device, of a file that is there or of one that may not be.
    std::string random_below(int which)
    {
        std::string text;
        if (chance(65)) {
            const stdfs::path root = roots_[1] / kFolders[which];
            std::vector<std::string> all;
            std::error_code error;
            for (stdfs::recursive_directory_iterator it(root, error), end; !error && it != end; it.increment(error))
                all.push_back(stdfs::relative(it->path(), root).string());
            std::sort(all.begin(), all.end());
            if (!all.empty())
                text = one_of(all);
        }
        const u32 more = text.empty() ? 1 + below(3) : chance(25) ? 1 : 0;
        for (u32 i = 0; i < more; ++i) {
            if (!text.empty())
                text += '\\';
            text += one_of(kNames);
        }
        if (chance(4))
            std::replace(text.begin(), text.end(), '\\', '/');
        if (chance(3))
            text += '\\';
        if (chance(1))
            text = "  " + text + " ";
        if (chance(1) && !text.empty())
            text[below(u32(text.size()))] = "|<>\"+,*?;=:\x01\xE9"[below(13)];
        return random_case(text);
    }

    std::string random_path(int *folder = nullptr)
    {
        const int which = chance(30) ? 0 : 1 + int(below(2));
        if (folder)
            *folder = which;
        if (chance(6))
            return random_case(one_of(kOddPaths));
        std::string path = random_case(one_of(kPrefixes[which]));
        if (chance(2))
            path = "\\??\\" + path;
        if (chance(4))
            return path;
        if (!path.ends_with('\\') && !path.ends_with(':'))
            path += '\\';
        return path + (path.ends_with(':') && chance(90) ? "\\" : "") + random_below(which);
    }

    // ---- both memories ----
    u8 *sdk(u32 at) { return sdk_zone_ + at; }
    u8 *ours(u32 at) { return runtime_.memory.data() + at; }
    u32 guest(u32 at) const { return runtime_.zone + at; }
    void put32(u32 at, u32 v) { store32(sdk(at), v), store32(ours(at), v); }
    void put64(u32 at, u64 v) { store64(sdk(at), v), store64(ours(at), v); }
    void put_string(u32 at, const std::string &text)
    {
        put32(at, u32(text.size()) << 16 | u32(text.size() + 1));
        put32(at + 4, guest(at + 8));
        std::memcpy(sdk(at + 8), text.data(), text.size());
        std::memcpy(ours(at + 8), text.data(), text.size());
    }
    void fill(u32 at, u32 bytes)
    {
        std::memset(sdk(at), 0xCC, bytes);
        std::memset(ours(at), 0xCC, bytes);
    }

    // The object attributes of a path, below an open folder at times. Its handle differs on the two sides.
    void put_attributes(const std::string &path, int root)
    {
        put_string(kName, path);
        put32(kAttributes, 0);
        put32(kAttributes + 4, guest(kName));
        put32(kAttributes + 8, 0x40);
        put_root(kAttributes, root);
    }
    void put_root(u32 at, int root)
    {
        root_at_ = 0;
        if (root == kNoRoot) {
            put32(at, 0);
        } else if (root == kDosDevices) {
            put32(at, 0xFFFFFFFD);
        } else if (root == kBadRoot) {
            put32(at, 0x00012340);
        } else {
            store32(sdk(at), handles_[size_t(root)].sdk);
            store32(ours(at), handles_[size_t(root)].ours);
            root_at_ = at + 1;
        }
    }
    static constexpr int kNoRoot = -1, kDosDevices = -2, kBadRoot = -3;
    int random_root()
    {
        if (!handles_.empty() && chance(25))
            return int(below(u32(handles_.size())));
        return chance(3) ? kDosDevices : chance(1) ? kBadRoot : kNoRoot;
    }

    // ---- comparing ----
    bool fail(const std::string &why)
    {
        std::printf("DIFFERENT at step %d: %s\n  %s\n", step_, what_.c_str(), why.c_str());
        failed_ = true;
        return false;
    }

    // A time the disk gave during this run, on both sides.
    bool same_time(u32 at)
    {
        const u64 a = load64(sdk(at)), b = load64(ours(at));
        if (a == b)
            return true;
        if (a < started_ || b < started_)
            return false;
        std::memcpy(sdk(at), ours(at), 8);
        return true;
    }

    // Checks the statuses, puts what may differ on one side, and compares the whole zone.
    bool check(u32 of_sdk, const Answer &of_ours, std::initializer_list<u32> times = {})
    {
        char text[160];
        if (of_ours.forward || of_ours.status != of_sdk) {
            std::snprintf(text, sizeof text, "SDK %08X, ours %08X%s", of_sdk, of_ours.status,
                          of_ours.forward ? " (not answered)" : "");
            return fail(text);
        }
        ++statuses_[of_sdk];
        if (root_at_) {
            std::memcpy(sdk(root_at_ - 1), ours(root_at_ - 1), 4);
            root_at_ = 0;
        }
        for (const u32 at : times)
            if (!same_time(at)) {
                std::snprintf(text, sizeof text, "a time at +%X: SDK %016llX, ours %016llX", at,
                              static_cast<unsigned long long>(load64(sdk(at))),
                              static_cast<unsigned long long>(load64(ours(at))));
                return fail(text);
            }
        if (std::memcmp(sdk(0), ours(0), kZoneSize)) {
            u32 at = 0;
            while (*sdk(at) == *ours(at))
                ++at;
            at &= ~3u;
            for (u32 row = at & ~63u; row < (at & ~63u) + 128; row += 16) {
                std::printf("%05X sdk ", row);
                for (u32 i = 0; i < 16; ++i) std::printf("%02X", *sdk(row + i));
                std::printf("\n%05X our ", row);
                for (u32 i = 0; i < 16; ++i) std::printf("%02X", *ours(row + i));
                std::printf("\n");
            }
            std::snprintf(text, sizeof text, "memory at +%X: SDK %08X %08X, ours %08X %08X", at, load32(sdk(at)),
                          load32(sdk(at + 4)), load32(ours(at)), load32(ours(at + 4)));
            return fail(text);
        }
        return check_signals();
    }

    // The events and the APCs of the call.
    bool check_signals()
    {
        for (auto &[event, set] : runtime_.events) {
            put64(kTimeout, 0);
            const bool there = caller_->kernel("NtWaitForSingleObjectEx", {event, 1, 0, guest(kTimeout)}) == 0;
            if (there != set)
                return fail(there ? "the SDK set the event" : "ours set the event");
            if (there)
                caller_->kernel("NtClearEvent", {event});
            set = false;
        }
        if (runtime_.routine) {
            put64(kTimeout, 0);
            caller_->kernel("KeDelayExecutionThread", {1, 1, guest(kTimeout)});
            const std::vector<Call> calls = caller_->routine_calls();
            if (calls != runtime_.calls)
                return fail("the APCs differ: SDK " + std::to_string(calls.size()) + ", ours " +
                            std::to_string(runtime_.calls.size()));
            apcs_ += u32(calls.size());
            runtime_.calls.clear();
        }
        return true;
    }

    // The handle a call made: both sides must have one or none. The memories get the same word.
    bool take_handle(u32 at, bool keep = true)
    {
        const Handle made{load32(sdk(at)), load32(ours(at))};
        std::memcpy(sdk(at), ours(at), 4);
        if ((made.sdk == 0xFFFFFFFF) != (made.ours == 0xFFFFFFFF))
            return fail("only one side made a handle");
        if (made.sdk == 0xCCCCCCCC || made.sdk == 0xFFFFFFFF)
            return true;
        if (!is_our_handle(made.ours))
            return fail("our handle is not in our range");
        if (keep)
            handles_.push_back(made);
        return true;
    }

    // ---- the calls ----
    bool create();
    bool transfer();
    bool query();
    bool set();
    bool query_volume();
    bool list();
    bool attributes();
    bool flush();
    bool close();
    bool duplicate();
    bool wait();
    bool other_program();
    bool devices();

    bool close_one(size_t index);
    bool same_trees();

    static const char *const kFolders[3];
    static const std::vector<std::string> kPrefixes[3];
    static const std::vector<std::string> kNames;
    static const std::vector<std::string> kOddPaths;

    std::mt19937_64 random_;
    SdkKernel &kernel_;
    const stdfs::path roots_[2];
    SdkKernel::Caller *caller_ = nullptr;
    u8 *sdk_zone_ = nullptr;
    OurRuntime runtime_;
    FileSystem files_;
    std::vector<Handle> handles_;
    u32 event_ = 0;
    u32 root_at_ = 0;
    u64 started_ = 0;
    int step_ = 0;
    u32 apcs_ = 0;
    std::string what_;
    bool failed_ = false;
    bool mounted_[3] = {true, false, false};
    std::map<u32, u32> statuses_;
    std::map<std::string, u32> counts_;
};

const char *const Test::kFolders[3] = {"game", "one", "two"};
const std::vector<std::string> Test::kPrefixes[3] = {
    {"game:\\", "game:", "d:\\", "\\Device\\Harddisk0\\Partition1\\"},
    {"sv:\\", "sv:", "\\Device\\Content\\1\\", "sv:\\"},
    {"other:\\", "\\Device\\Content\\2\\", "alias:\\"},
};
const std::vector<std::string> Test::kNames = {
    "a", "b", "c", "New.Dat", "slot", "slot.dat", "Levels", "Menu.dat", ".", "..", "", "x y.z", "long name of a file.bin",
};
const std::vector<std::string> Test::kOddPaths = {
    "", "\\", "game", "game:", "cache:\\x", "cache:", "update:\\default.xexp", "none:\\a\\b", "a.bin", "\\a", "/", "..",
    "\\Device", "\\Device\\Harddisk0", "\\Device\\Harddisk0\\", "\\Device\\Harddisk0\\Partition0",
    "\\Device\\Harddisk0\\Cache0", "\\Device\\Harddisk0\\Cache1\\", "\\Device\\Harddisk0\\Cache0\\file",
    "\\Device\\Harddisk0\\Cache0\\a\\b", "\\Device\\Harddisk0\\Partition2", "\\Device\\Harddisk0\\Partition2\\x",
    "\\Device\\Harddisk0\\Partition11", "\\Device\\Content\\1", "\\Device\\Content\\10\\x", "\\Device\\Content\\", "loop:\\x",
    "sv", "svx:\\a", "\\??\\", "\\??\\game:\\ArcadeInfo.xml", "\\Device\\Harddisk0\\.\\x\\..\\Cache1",
};

void write_text(const stdfs::path &path, const std::string &text)
{
    std::ofstream(path, std::ios::binary) << text;
}

std::string read_text(const stdfs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

void Test::make_trees(const stdfs::path &scratch)
{
    std::string big;
    for (int i = 0; i < 70000; ++i)
        big += char(i * 7 + i / 256);
    for (const stdfs::path &root : {scratch / "sdk", scratch / "ours"}) {
        for (const char *folder : kFolders) {
            const stdfs::path top = root / folder;
            stdfs::create_directories(top / "Dist" / "XeNon" / "Levels");
            stdfs::create_directories(top / "Dist" / "Empty");
            write_text(top / "Dist" / "XeNon" / "Levels" / "Wake.Bin", "0123456789ABCDEF");
            write_text(top / "Dist" / "XeNon" / "Levels" / "Iwo.BIN", "iwo");
            write_text(top / "Dist" / "XeNon" / "Levels" / "Notes.txt", "notes");
            write_text(top / "Dist" / "XeNon" / "Menu.dat", std::string(1000, 'm'));
            write_text(top / "ArcadeInfo.XML", "<x/>");
            write_text(top / "zero.bin", "");
            write_text(top / "sector.bin", std::string(512, 's'));
            write_text(top / "big.bin", big);
            write_text(top / "no dot", "nothing after it");
            write_text(top / "two.dots.ext", "..");
        }
    }
}

bool Test::same_trees()
{
    for (const char *folder : kFolders) {
        std::map<std::string, std::string> found[2];
        for (int side = 0; side < 2; ++side) {
            const stdfs::path root = roots_[side] / folder;
            for (const auto &entry : stdfs::recursive_directory_iterator(root))
                found[side][stdfs::relative(entry.path(), root).string()] =
                    entry.is_directory() ? std::string("<folder>") : "=" + read_text(entry.path());
        }
        for (int side = 0; side < 2; ++side)
            for (const auto &[name, text] : found[side]) {
                const auto it = found[1 - side].find(name);
                if (it == found[1 - side].end())
                    return fail(std::string("only ") + (side ? "ours" : "the SDK") + " has the file " + folder + "/" +
                                name);
                if (it->second != text)
                    return fail(std::string("the contents differ: ") + folder + "/" + name);
            }
    }
    return true;
}

bool Test::create()
{
    const std::vector<u32> accesses = {0x80000000, 0x40000000, 0xC0000000, 0x10000000, 0x1, 0x2, 0x4, 0x3, 0x100, 0,
                                       0x20000000, 0x120089, 0x80000000, 0xC0000000, 0x80100000, 0x10000};
    const std::vector<u32> options = {0x20, 0x10, 0, 0x8, 0x28, 0x18, 0x1, 0x21, 0x40, 0x60, 0x68, 0x48, 0x4, 0x1000};
    const int root = random_root();
    const std::string path = root >= 0 ? random_below(int(below(3))) : random_path();
    const u32 access = one_of(accesses), option = one_of(options);
    const u32 disposition = chance(55) ? 1 : below(7);
    const bool no_attributes = chance(1);
    const u32 block = chance(3) ? 0 : guest(kStatusBlock);
    fill(kHandleOut, 0x20);
    put_attributes(path, root);
    const u32 attributes = no_attributes ? 0 : guest(kAttributes);
    char text[700];
    std::snprintf(text, sizeof text, "create '%s' root %d access %08X disposition %u options %X", path.c_str(), root,
                  access, disposition, option);
    what_ = text;
    u32 a;
    Answer b;
    a = caller_->kernel("NtCreateFile", {guest(kHandleOut), access, attributes, block, 0, 0x80, below(8), disposition,
                                         option});
    b = files_.create_file(runtime_, guest(kHandleOut), access, attributes, block, 0, 0x80, 0, disposition, option);
    if (!take_handle(kHandleOut))
        return false;
    return check(a, b);
}

bool Test::transfer()
{
    if (handles_.empty())
        return true;
    const Handle handle = chance(2) ? Handle{0xF8FFFFF0, kHandleLast} : one_of(handles_);
    const bool with_offset = chance(55);
    const std::vector<u64> offsets = {0, 1, 2, 3, 15, 16, 17, 500, 512, 1000, 1001, 4096, 65536, 69999, 70000, 70001, 200000,
                                      ~0ull, ~0ull - 1, ~0ull - 2, 0x8000000000000000ull, 1ull << 33};
    const std::vector<u32> lengths = {0, 1, 2, 3, 4, 16, 17, 100, 511, 512, 513, 1000, 4095, 4096, 4097, 8192, 9000, 70000};
    const u32 kind = below(10);  // 0 to 4 read, 5 and 6 scatter, 7 to 9 write
    u64 offset = one_of(offsets);
    if (kind >= 7 && offset > 200000 && offset < ~0ull - 5)
        offset = 70002;  // no huge files
    u32 length = one_of(lengths);
    const u32 event = chance(60) ? 0 : chance(90) ? event_ : 0x00012344;
    const u32 routine = chance(70) ? 0 : caller_->routine() + (chance(20) ? 1 : 0);
    const u32 context = chance(20) ? 0 : 0x4000 + below(100);
    const u32 block = routine && chance(97) ? guest(kStatusBlock) : chance(4) ? 0 : guest(kStatusBlock);
    u32 buffer = guest(kBuffer) + below(64);
    if (kind < 5 && chance(2)) {
        buffer = chance(50) ? 0xFFFFFFF0 : 0;
        length = std::max(length, 0x20u);
    }
    put64(kOffset, offset);
    fill(kStatusBlock, 8);
    const u32 at = with_offset ? guest(kOffset) : 0;
    const char *name = kind < 5 ? "NtReadFile" : kind < 7 ? "NtReadFileScatter" : "NtWriteFile";
    char text[300];
    std::snprintf(text, sizeof text, "%s handle %08X offset %llX (%d) length %u buffer %08X event %X routine %X", name,
                  handle.ours, static_cast<unsigned long long>(offset), with_offset, length, buffer, event, routine);
    what_ = text;
    runtime_.routine = routine & ~3u;
    if (kind < 5) {
        if (buffer >= guest(0) && buffer < guest(kZoneSize))
            fill(buffer - guest(0), length);
        const u32 a =
            caller_->kernel(name, {handle.sdk, event, routine, context, block, buffer, length, at});
        const Answer b = files_.read_file(runtime_, handle.ours, event, routine, context, block, buffer, length, at);
        if (!check(a, b))
            return false;
    } else if (kind < 7) {
        for (u32 i = 0; i < 20; ++i)
            put32(kSegments + 4 * i, guest(kBuffer + 0x1000 * i));
        fill(kBuffer, length);
        const u32 a =
            caller_->kernel(name, {handle.sdk, event, routine, context, block, guest(kSegments), length, at});
        const Answer b =
            files_.read_file_scatter(runtime_, handle.ours, event, routine, context, block, guest(kSegments), length, at);
        if (!check(a, b))
            return false;
    } else {
        const u32 from = buffer - guest(0);
        for (u32 i = 0; i < length; ++i)
            *sdk(from + i) = *ours(from + i) = u8(i * 13 + step_);
        const u32 a =
            caller_->kernel(name, {handle.sdk, event, routine, context, block, buffer, length, at});
        const Answer b = files_.write_file(runtime_, handle.ours, event, routine, context, block, buffer, length, at);
        if (!check(a, b))
            return false;
    }
    // Where the position went.
    what_ += ", then its position";
    fill(kStatusBlock, 8);
    fill(kInfo, 8);
    return check(caller_->kernel("NtQueryInformationFile", {handle.sdk, guest(kStatusBlock), guest(kInfo), 8, 14}),
                 files_.query_information_file(runtime_, handle.ours, guest(kStatusBlock), guest(kInfo), 8, 14));
}

bool Test::query()
{
    if (handles_.empty())
        return true;
    const Handle handle = chance(2) ? Handle{0xF8FFFFF0, kHandleLast} : one_of(handles_);
    const std::vector<u32> classes = {4, 6, 9, 14, 16, 17, 19, 26, 27, 32, 34, 34, 34, 34, 34, 6, 14};
    const std::vector<u32> lengths = {56, 56, 56, 56, 64, 40, 8, 4, 3, 7, 55, 0, 256};
    const u32 klass = chance(6) ? below(40) : one_of(classes), length = one_of(lengths);
    const u32 block = chance(3) ? 0 : guest(kStatusBlock);
    what_ = "query class " + std::to_string(klass) + " length " + std::to_string(length);
    fill(kInfo, kInfoSize);
    fill(kStatusBlock, 8);
    const u32 a = caller_->kernel("NtQueryInformationFile", {handle.sdk, block, guest(kInfo), length, klass});
    const Answer b = files_.query_information_file(runtime_, handle.ours, block, guest(kInfo), length, klass);
    if (klass == 34 && a == 0 && b.status == 0)
        return check(a, b, {kInfo, kInfo + 8, kInfo + 16, kInfo + 24});
    return check(a, b);
}

bool Test::set()
{
    if (handles_.empty())
        return true;
    const Handle handle = chance(2) ? Handle{0xF8FFFFF0, kHandleLast} : one_of(handles_);
    const std::vector<u32> classes = {4, 10, 10, 10, 11, 13, 13, 14, 14, 16, 19, 19, 20, 20, 23, 24, 30, 32};
    const u32 klass = chance(6) ? below(40) : one_of(classes);
    u32 length = std::map<u32, u32>{{4, 40}, {10, 16}, {11, 16}, {13, 1}, {14, 8}, {16, 4}, {19, 8}, {20, 8}, {23, 8},
                                    {24, 152}, {30, 8}, {32, 4}}[klass];
    if (chance(5))
        length = length ? length - 1 : 0;
    else if (chance(10))
        length += 8;
    const u32 block = chance(3) ? 0 : guest(kStatusBlock);
    char text[700];
    std::snprintf(text, sizeof text, "set class %u length %u of %08X", klass, length, handle.ours);
    fill(kInfo, kInfoSize);
    fill(kStatusBlock, 8);
    switch (klass) {
    case 4: {
        const std::vector<u64> times = {0, 0, 0x01D0000000000000ull, 0x01DB000000000000ull, 5};
        for (u32 i = 0; i < 4; ++i)
            put64(kInfo + 8 * i, one_of(times));
        put64(kInfo + 32, one_of(std::vector<u64>{0, 0x80, 0x20, 0x01, 0x10, 0x123456789ull}));
        break;
    }
    case 10: {
        const int root = random_root();
        const std::string to = root >= 0 ? random_below(int(below(3))) : chance(30) ? one_of(kNames) : random_path();
        put_string(kInfo + 8, to);
        put32(kInfo, one_of(std::vector<u32>{0, 0, 1, 0x100, 0x01000000}));
        put_root(kInfo + 4, root);
        std::snprintf(text, sizeof text, "rename %08X to '%s' root %d replace %08X", handle.ours, to.c_str(), root,
                      load32(ours(kInfo)));
        break;
    }
    case 13:
        put32(kInfo, chance(70) ? 0x01000000 : chance(50) ? 0 : 0x00FFFFFF);
        break;
    default: {
        const std::vector<u64> sizes = {0, 0, 1, 5, 16, 511, 512, 513, 1000, 4096, 70000, 100000, ~0ull, 1ull << 63};
        put64(kInfo, one_of(sizes));
        std::snprintf(text + std::strlen(text), 60, " value %llX", static_cast<unsigned long long>(load64(ours(kInfo))));
        break;
    }
    }
    what_ = text;
    const u32 a = caller_->kernel("NtSetInformationFile", {handle.sdk, block, guest(kInfo), length, klass});
    return check(a, files_.set_information_file(runtime_, handle.ours, block, guest(kInfo), length, klass));
}

bool Test::query_volume()
{
    if (handles_.empty())
        return true;
    const Handle handle = chance(2) ? Handle{0xF8FFFFF0, kHandleLast} : one_of(handles_);
    const u32 klass = below(8), length = one_of(std::vector<u32>{8, 16, 17, 20, 22, 24, 32, 64, 7, 15, 23});
    what_ = "volume class " + std::to_string(klass) + " length " + std::to_string(length);
    fill(kInfo, kInfoSize);
    fill(kStatusBlock, 8);
    const u32 a =
        caller_->kernel("NtQueryVolumeInformationFile", {handle.sdk, guest(kStatusBlock), guest(kInfo), length, klass});
    return check(a, files_.query_volume_information_file(runtime_, handle.ours, guest(kStatusBlock), guest(kInfo), length,
                                                         klass));
}

bool Test::list()
{
    if (handles_.empty())
        return true;
    const Handle handle = chance(2) ? Handle{0xF8FFFFF0, kHandleLast} : one_of(handles_);
    const std::vector<std::string> patterns = {"*.*", "*", "*.bin", "*.BIN", "w*.b", "?.*", "", "wake.bin", "WAKE.BIN", "*.",
                                               "*.dat", "??????.bin", "*.*.*", "*.d?t", "*o*.", "*bin", "a|b", "*.b*n", "no dot"};
    const std::string pattern = one_of(patterns);
    const bool named = chance(35);
    const u32 length = chance(85) ? 0x200 : one_of(std::vector<u32>{71, 72, 73, 76, 80, 0});
    const u32 restart = chance(20) ? 1 : 0;
    const u32 event = chance(80) ? 0 : event_;
    const u32 routine = chance(85) ? 0 : caller_->routine();
    char text[300];
    std::snprintf(text, sizeof text, "list %08X '%s' (%d) length %u restart %u", handle.ours, pattern.c_str(), named, length,
                  restart);
    what_ = text;
    runtime_.routine = routine;
    fill(kInfo, kInfoSize);
    fill(kStatusBlock, 8);
    put_string(kPattern, pattern);
    const u32 name = named ? guest(kPattern) : 0;
    const u32 a = caller_->kernel("NtQueryDirectoryFile", {handle.sdk, event, routine, 0x77, guest(kStatusBlock),
                                                           guest(kInfo), length, name, restart});
    const Answer b = files_.query_directory_file(runtime_, handle.ours, event, routine, 0x77, guest(kStatusBlock),
                                                 guest(kInfo), length, name, restart);
    if (a == 0 && b.status == 0)
        return check(a, b, {kInfo + 8, kInfo + 0x10, kInfo + 0x18, kInfo + 0x20});
    return check(a, b);
}

bool Test::attributes()
{
    const int root = random_root();
    const std::string path = root >= 0 ? random_below(int(below(3))) : random_path();
    what_ = "attributes of '" + path + "' root " + std::to_string(root);
    fill(kInfo, kInfoSize);
    put_attributes(path, root);
    const u32 a = caller_->kernel("NtQueryFullAttributesFile", {guest(kAttributes), guest(kInfo)});
    const Answer b = files_.query_full_attributes_file(runtime_, guest(kAttributes), guest(kInfo));
    if (a == 0 && b.status == 0)
        return check(a, b, {kInfo, kInfo + 8, kInfo + 16, kInfo + 24});
    return check(a, b);
}

bool Test::flush()
{
    if (handles_.empty())
        return true;
    const Handle handle = chance(5) ? Handle{0xF8FFFFF0, kHandleLast} : one_of(handles_);
    what_ = "flush";
    fill(kStatusBlock, 8);
    const u32 block = chance(10) ? 0 : guest(kStatusBlock);
    const u32 a = caller_->kernel("NtFlushBuffersFile", {handle.sdk, block});
    return check(a, files_.flush_buffers_file(runtime_, handle.ours, block));
}

bool Test::close_one(size_t index)
{
    const Handle handle = handles_[index];
    handles_.erase(handles_.begin() + std::ptrdiff_t(index));
    what_ = "close";
    return check(caller_->kernel("NtClose", {handle.sdk}), Answer{false, files_.close(handle.ours)});
}

bool Test::close()
{
    return handles_.empty() || close_one(below(u32(handles_.size())));
}

bool Test::duplicate()
{
    if (handles_.empty())
        return true;
    const size_t index = below(u32(handles_.size()));
    const Handle handle = handles_[index];
    const u32 options = below(4);
    what_ = "duplicate options " + std::to_string(options);
    fill(kHandleOut, 4);
    const u32 a = caller_->kernel("NtDuplicateObject", {handle.sdk, guest(kHandleOut), options});
    u32 made = 0;
    const Answer b{false, files_.duplicate(handle.ours, &made, options)};
    store32(ours(kHandleOut), made);
    if (options == 1)
        handles_.erase(handles_.begin() + std::ptrdiff_t(index));
    return take_handle(kHandleOut) && check(a, b);
}

bool Test::wait()
{
    if (handles_.empty())
        return true;
    const Handle handle = one_of(handles_);
    what_ = "wait";
    put64(kTimeout, 0);
    const int64_t none = 0;
    const u32 a = caller_->kernel("NtWaitForSingleObjectEx", {handle.sdk, 1, 0, guest(kTimeout)});
    return check(a, Answer{false, files_.wait(handle.ours, &none)});
}

// Something outside the game changes the folders, in the same way on both sides.
bool Test::other_program()
{
    const int which = int(below(3));
    const std::string below_it = random_below(which);
    for (const char c : below_it)
        if (std::strchr("|<>\"*?:\x01\xE9", c))
            return true;
    if (below_it.empty() || below_it.find("..") != std::string::npos)
        return true;
    const u32 kind = below(4);
    std::error_code errors[2];
    uintmax_t done[2];
    for (int side = 0; side < 2; ++side) {
        const stdfs::path path = roots_[side] / kFolders[which] / below_it;
        done[side] = 0;
        if (kind == 0) {
            done[side] = stdfs::remove(path, errors[side]);
        } else if (kind == 1) {
            done[side] = stdfs::create_directory(path, errors[side]);
        } else if (!stdfs::is_directory(path)) {
            std::ofstream out(path, std::ios::binary | (kind == 2 ? std::ios::app : std::ios::trunc));
            out << "from outside";
            done[side] = out.good();
        }
    }
    what_ = "another program, kind " + std::to_string(kind) + " on " + kFolders[which] + "/" + below_it;
    if (done[0] != done[1] || errors[0] != errors[1])
        return fail("it could do so on one side only");
    return true;
}

bool Test::devices()
{
    const u32 kind = below(4);
    const int which = 1 + int(below(2));
    const std::string device = "\\Device\\Content\\" + std::to_string(which) + "\\";
    bool a = true, b = true;
    if (kind == 0) {
        what_ = "mount " + device;
        a = kernel_.mount(device, roots_[0] / kFolders[which], true);
        b = files_.add_mount(Mount{device, roots_[1] / kFolders[which], false});
        mounted_[which] = mounted_[which] || b;
    } else if (kind == 1 && chance(50)) {
        what_ = "unmount " + device;
        a = kernel_.unmount(device);
        b = files_.remove_mount(device);
        mounted_[which] = false;
    } else {
        const std::vector<std::pair<std::string, std::string>> links = {
            {"sv:", "\\Device\\Content\\1\\"}, {"SV:", "\\Device\\Content\\2\\"}, {"other:", "\\Device\\Content\\2\\"},
            {"alias:", "other:"},              {"loop:", "loop:\\a"},             {"\\Device\\Mu", "sv:"},
            {"d:", "\\Device\\Content\\1"},
        };
        const auto &link = one_of(links);
        if (chance(70)) {
            what_ = "link " + link.first + " to " + link.second;
            kernel_.link(link.first, link.second);
            files_.add_link(link.first, link.second);
        } else if (link.first != "d:") {
            what_ = "unlink " + link.first;
            a = kernel_.unlink(link.first);
            b = files_.remove_link(link.first);
        }
    }
    return a == b || fail(std::string("done by ") + (a ? "the SDK" : "ours") + " only");
}

bool Test::run(SdkKernel::Caller &caller, int steps)
{
    caller_ = &caller;
    runtime_.zone = caller.allocate(kZoneSize);
    sdk_zone_ = caller.memory(runtime_.zone);
    // A time a little before now, as the disk counts: hundreds of nanoseconds since 1601.
    started_ = u64(std::chrono::duration_cast<std::chrono::nanoseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count()) /
                   100 +
               116444736000000000ull - 600ull * 10000000;
    const std::string update = "\\Device\\Harddisk0\\PartitionUpdate";
    files_.mount_reborn(roots_[1] / "game", true);
    files_.add_reborn_null_device();
    for (int which = 1; which < 3; ++which) {
        const std::string device = "\\Device\\Content\\" + std::to_string(which) + "\\";
        kernel_.mount(device, roots_[0] / kFolders[which], true);
        files_.add_mount(Mount{device, roots_[1] / kFolders[which], false});
        mounted_[which] = true;
        kernel_.link(which == 1 ? "sv:" : "other:", device);
        files_.add_link(which == 1 ? "sv:" : "other:", device);
    }
    caller.kernel("NtCreateEvent", {guest(kHandleOut), 0, 0, 0});
    event_ = load32(sdk(kHandleOut));
    runtime_.events[event_] = false;
    std::memset(sdk(0), 0, kZoneSize);

    struct Kind {
        const char *name;
        u32 weight;
        bool (Test::*call)();
    };
    const std::vector<Kind> kinds = {
        {"create", 30, &Test::create},  {"transfer", 30, &Test::transfer}, {"query", 12, &Test::query},
        {"set", 14, &Test::set},        {"volume", 2, &Test::query_volume}, {"list", 14, &Test::list},
        {"attributes", 10, &Test::attributes}, {"flush", 2, &Test::flush}, {"close", 12, &Test::close},
        {"duplicate", 2, &Test::duplicate},    {"wait", 3, &Test::wait},   {"another program", 3, &Test::other_program},
        {"devices", 1, &Test::devices},
    };
    u32 total = 0;
    for (const Kind &kind : kinds)
        total += kind.weight;
    for (step_ = 1; step_ <= steps && !failed_; ++step_) {
        runtime_.routine = 0;
        root_at_ = 0;
        u32 at = below(total);
        for (const Kind &kind : kinds) {
            if (at < kind.weight) {
                ++counts_[kind.name];
                (this->*kind.call)();
                break;
            }
            at -= kind.weight;
        }
        if (std::getenv("BF_FILES_TRACE"))
            std::printf("%d %s\n", step_, what_.c_str());
        // Not more open files than a game has.
        while (!failed_ && handles_.size() > 24)
            close_one(below(u32(handles_.size())));
        if (!failed_ && step_ % 1000 == 0)
            same_trees();
    }
    while (!failed_ && !handles_.empty())
        close_one(handles_.size() - 1);
    if (!failed_) {
        what_ = "the end";
        same_trees();
    }
    if (!failed_ && files_.open_handles())
        fail("handles of ours are left");
    std::printf("%d steps:", step_ - 1);
    for (const auto &[name, count] : counts_)
        std::printf(" %s %u,", name.c_str(), count);
    std::printf(" %u APCs\n  answers:", apcs_);
    for (const auto &[status, count] : statuses_)
        std::printf(" %08X %u,", status, count);
    std::printf("\n");
    return !failed_;
}

}  // namespace

int main(int argc, char **argv)
{
    if (argc < 2) {
        std::printf("usage: sdk_diff <scratch folder> [<seed> [<steps>]]\n");
        return 2;
    }
    const uint64_t seed = argc > 2 ? std::strtoull(argv[2], nullptr, 0) : 1;
    const int steps = argc > 3 ? std::atoi(argv[3]) : 20000;
    const stdfs::path scratch = stdfs::absolute(argv[1]) / ("seed-" + std::to_string(seed));
    std::error_code error;
    stdfs::remove_all(scratch, error);
    stdfs::create_directories(scratch / "sdk" / "game");
    // Before the SDK's kernel starts: it lists a folder whole when it mounts it, and game: is mounted at its start. A
    // file made later comes into its tree only when it is asked for, so in another order than in ours.
    Test::make_trees(scratch);
    SdkKernel sdk(scratch / "sdk" / "game", scratch / "work");
    if (!sdk.started()) {
        std::printf("the SDK's kernel did not start: %s\n", sdk.error().c_str());
        return 2;
    }
    bool same = false;
    sdk.run([&](SdkKernel::Caller &caller) { same = Test(scratch, seed, sdk).run(caller, steps); });
    std::printf("files against SDK 0.12, seed %llu: %s\n", static_cast<unsigned long long>(seed),
                same ? "the same" : "DIFFERENT");
    std::fflush(stdout);
    return same ? 0 : 1;
}

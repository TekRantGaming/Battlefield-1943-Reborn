// The recorder of Level 2 (tasks T-0011 and T-0179, docs/verify/levels.md). record.py generates the glue for the
// functions it records into the ignored build folder. The glue keeps the game's generated body and sees each access
// to guest memory first, so a file holds exactly the memory the original read, as it was when the original first
// read it. Each call out (a direct call, a call through a pointer, a tail call, an import) goes through before()
// and after(): the file gets its target, its reply in r3, f1 and v1, and the bytes it wrote that the function sees.
// This header needs the standard library only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace bf_record {

// The registers at the entry of a call, in the guest's order.
struct Entry {
    uint32_t function = 0;
    uint32_t stack = 0; // the lowest address of the thread's stack
    uint32_t stack_top = 0;
    uint64_t lr = 0;
    uint64_t r[32] = {};
    uint64_t f[32] = {};
    uint8_t v[128][16] = {};
};

// One recorded call of a function.
//
// What a call out wrote is found in two ways. The frame of the function (from r1 at the call up to r1 at the entry) is
// kept before each call out and compared after it. The harness can place a write in the frame when a pointer argument
// of that call into the frame (above the linkage and home words) lies at or below it. From each such argument up to the
// last byte the call changed above it, every byte is written at once, except a byte the function set itself that did
// not change: a callee can store the value a byte already had. This holds as written (task T-0190): only a byte the
// function stored since a call out last wrote it is left out. A byte the function only read, or one an earlier call out
// wrote, is written, so a second result in a reused local is written whole. The write goes on to the end of the aligned
// word that holds the last changed byte (task T-0195), with the same rule, but there only over bytes the function or a
// call out already knows: so a second result whose end equals the first's end inside that word is written whole too.
// In an aligned word that holds a byte the call changed, a byte the function stored itself is written as well (task
// T-0198): the harness moves a pointer into the frame only as a whole word, such as the end of a vector whose buffer
// is a local, of which an append changes only the low byte.
// A whole word after the last changed byte is still not written then. When the function later reads such a byte of
// the frame unchanged, and an earlier call out wrote it, it is written for the latest later call out that was handed
// the argument the byte is placed by and wrote a result from there below the byte. Still not covered (a limit): such a
// word that the function never reads itself but hands to a later call out, which reads it, and the end of a second
// result placed by another argument than the first. Any other changed byte of the frame is written only when the
// function reads it later, and so is a byte of the frame the function first reads after a call out with such an
// argument below it. When no call out changed that byte, it is written for the call whose such argument lies
// closest below it, the latest of those (task T-0205): the harness places it by that argument. Outside the frame, a byte the function saw before and finds changed when it reads it again is
// written for the last call out before. A byte the function first touches after a call out goes into the memory at the
// entry, which gives the same value.
class Call {
public:
    // A call that keeps more than this many bytes is dropped: a file of part of the memory would show nothing.
    static constexpr size_t kMaxBytes = 1u << 16;
    // The harness takes at most this many calls out in a file.
    static constexpr size_t kMaxCalls = 4096;
    // A frame larger than this is not kept before a call out: the call is dropped.
    static constexpr uint32_t kMaxFrame = 1u << 20;
    // The linkage and the eight home words at r1 of a call. The harness ignores what a call out writes there.
    static constexpr uint32_t kOutgoing = 80;

    // The host address of a guest byte.
    using Translate = const uint8_t *(*)(uint8_t *base, uint32_t address);

    Call(uint8_t *base, Translate translate) : base_(base), translate_(translate) {}

    Entry entry;

    // Called before each access, a store too, with the bytes it covers. The first time a byte outside the frame is
    // touched, the byte found is kept as memory at the entry. `store` is true for a store that writes all of them:
    // then nothing it overwrites needs to be known.
    void touch(uint32_t address, uint32_t size, bool store = false);

    // Called right before a call out to `target`, with r1 and r3 to r10 at the call.
    void before(uint32_t target, uint32_t r1, const uint32_t (&args)[8]);

    // Called right after the call out returns, with r3, f1 and v1 (the bytes of v1 in the guest's order).
    void after(uint64_t r3, uint64_t f1, const uint8_t (&v1)[16]);

    // This call cannot be recorded (an access the file cannot hold, such as a device register): no file.
    void drop() { dropped_ = true; }

    // Writes the file of docs/verify/README.md, "A recorded call". False when the call was dropped or the file
    // could not be written. No file is left then.
    bool write(const char *path) const;

    size_t bytes() const { return kept_; }
    size_t calls() const { return calls_.size(); }
    bool dropped() const { return dropped_; }

private:
    struct Out {
        uint32_t target = 0;
        uint32_t low = 0; // r1 at the call: the frame of the function is [low, r1 at the entry)
        uint32_t args[8] = {};
        uint64_t r3 = 0, f1 = 0;
        uint8_t v1[16] = {};
        bool replied = false;
        std::map<uint32_t, uint8_t> changed; // what it changed in the frame
        std::map<uint32_t, uint8_t> writes;  // what the file says it wrote
    };

    uint8_t byte(uint32_t address) const { return *translate_(base_, address); }
    bool in_frame(uint32_t address) const { return address >= entry.stack && address < uint32_t(entry.r[1]); }
    // The pointer argument of the call into the frame that the harness places a write at `address` by: the highest
    // one at or below it, above the linkage and home words. 0 when there is none.
    uint32_t nearest(const Out &out, uint32_t address) const;
    void later_result(uint32_t address, uint8_t value);
    void refresh();
    void keep_write(Out &out, uint32_t address, uint8_t value);
    void count(size_t more);

    uint8_t *base_;
    Translate translate_;
    std::map<uint32_t, uint8_t> memory_; // the bytes at the entry, outside the frame
    std::map<uint32_t, uint8_t> seen_;   // every byte the function knows, as it knows it now
    std::set<uint32_t> own_;             // the bytes of the frame the function stored since a call out wrote them
    std::vector<std::pair<uint32_t, uint32_t>> pending_; // the last access: read again at the next event
    std::vector<Out> calls_;
    std::map<uint32_t, size_t> writer_;  // the last call out whose writes hold the byte
    std::map<uint32_t, size_t> scanned_; // the calls out later_result already looked at for the byte
    std::vector<uint8_t> frame_; // the frame before the current call out
    size_t kept_ = 0;
    bool dropped_ = false;
};

// True when this call of the function in `slot` is one to record: the first calls, then calls further and further
// apart, so that a file comes from all over the route. `seen` is the slot's counter.
bool sampled(uint64_t seen);

// The path of the next file of the function, or false when nothing is to be recorded (BF_RECORD_DIR is not set,
// or the function has BF_RECORD_MAX files, 64 by default).
bool next_file(int slot, uint32_t function, char *path, size_t size);

constexpr int kMaxSlots = 4096;

} // namespace bf_record

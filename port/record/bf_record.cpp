// The recorder of Level 2 (tasks T-0011 and T-0179). See bf_record.h.
#include "bf_record.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>

#if defined(_WIN32)
#include <process.h>
#define BF_RECORD_PID() static_cast<unsigned>(_getpid())
#else
#include <unistd.h>
#define BF_RECORD_PID() static_cast<unsigned>(getpid())
#endif

namespace bf_record {

namespace {

constexpr uint32_t kPage = 4096;

void put_hex(std::string &out, uint64_t value, int digits)
{
    static const char hex[] = "0123456789ABCDEF";
    for (int i = digits - 1; i >= 0; --i)
        out += hex[(value >> (4 * i)) & 15];
}

// One line for each run of bytes next to each other: "<key> <address> <bytes>". `skip` leaves a byte out.
template <typename Skip>
void put_runs(std::string &out, const char *key, const std::map<uint32_t, uint8_t> &bytes, Skip skip)
{
    auto it = bytes.begin();
    while (it != bytes.end()) {
        if (skip(it->first)) {
            ++it;
            continue;
        }
        out += key;
        out += " ";
        put_hex(out, it->first, 8);
        out += " ";
        uint32_t at = it->first;
        while (it != bytes.end() && it->first == at && !skip(at)) {
            put_hex(out, it->second, 2);
            ++it;
            ++at;
        }
        out += "\n";
    }
}

std::atomic<int> g_files[kMaxSlots];

} // namespace

void Call::count(size_t more)
{
    kept_ += more;
    if (kept_ > kMaxBytes)
        dropped_ = true;
}

void Call::refresh()
{
    // The access before this event has happened now: a store there is what the function knows of those bytes. A
    // byte of the frame the access changed was stored by the function, also through a vector access, which does not
    // say whether it stores.
    for (const auto &range : pending_)
        for (uint32_t i = 0; i < range.second; ++i) {
            const uint32_t at = range.first + i;
            const uint8_t now = byte(at);
            auto &known = seen_[at];
            if (known != now && in_frame(at))
                own_.insert(at);
            known = now;
        }
    pending_.clear();
}

void Call::keep_write(Out &out, uint32_t address, uint8_t value)
{
    const auto placed = out.writes.emplace(address, value);
    if (placed.second)
        count(1);
    else
        placed.first->second = value;
    writer_[address] = size_t(&out - calls_.data());
}

uint32_t Call::nearest(const Out &out, uint32_t address) const
{
    // The harness moves a write in the frame of the original to our frame by the nearest pointer argument of that
    // call at or below it. Without one the file gives no result, so such a byte is only written when it is used.
    const uint32_t top = uint32_t(entry.r[1]);
    const uint32_t floor = out.low + kOutgoing;
    uint32_t best = 0;
    if (address < floor || address >= top)
        return 0;
    for (uint32_t arg : out.args)
        if (arg >= floor && arg < top && arg <= address && arg > best)
            best = arg;
    return best;
}

void Call::later_result(uint32_t address, uint8_t value)
{
    // A byte of the frame an earlier call out wrote, that the function did not store since and now reads unchanged.
    // When a later call out was handed the same argument, the one this byte is placed by, and returned a result there
    // below the byte, the byte is the end of that second result: its value did not change, so after() did not reach
    // it. It is written for the latest such call. Compiled code does not read the end of an object it no longer has,
    // so the byte belongs to the object behind that argument, and the harness places it there for both calls.
    if (own_.count(address))
        return;
    const auto writer = writer_.find(address);
    if (writer == writer_.end())
        return;
    const uint32_t base = nearest(calls_[writer->second], address);
    // Only the calls out since the last look can be new candidates.
    size_t &scanned = scanned_[address];
    const size_t from = scanned > writer->second + 1 ? scanned : writer->second + 1;
    scanned = calls_.size();
    if (!base)
        return;
    for (size_t k = calls_.size(); k-- > from;) {
        Out &out = calls_[k];
        if (!out.replied || nearest(out, address) != base)
            continue;
        const auto first = out.writes.lower_bound(base);
        if (first == out.writes.end() || first->first >= address)
            continue;
        keep_write(out, address, value);
        return;
    }
}

void Call::touch(uint32_t address, uint32_t size, bool store)
{
    if (dropped_)
        return;
    refresh();
    for (uint32_t i = 0; i < size && !dropped_; ++i) {
        const uint32_t at = address + i;
        const uint8_t now = byte(at);
        if (store && in_frame(at))
            own_.insert(at);
        const auto known = seen_.find(at);
        if (known != seen_.end()) {
            if (known->second == now) {
                if (!store && in_frame(at))
                    later_result(at, now);
                continue;
            }
            // Changed since the function last saw it. A store writes over it, so then nothing needs to be known.
            // Without a call out before, another thread changed it: the file keeps what the function first saw.
            if (!store && !calls_.empty()) {
                Out *by = &calls_.back();
                for (size_t k = calls_.size(); k-- > 0;) {
                    const auto changed = calls_[k].changed.find(at);
                    if (changed != calls_[k].changed.end() && changed->second == now) {
                        by = &calls_[k];
                        break;
                    }
                }
                keep_write(*by, at, now);
            }
            known->second = now;
            continue;
        }
        if (in_frame(at)) {
            // The frame below r1 is this thread's history, which the harness fills, unless a call out wrote it: the
            // last one that changed the byte, else the one whose argument the byte is placed by lies closest below
            // it, the latest of those (task T-0205). A callee can write a byte with the value it had, and compiled
            // code does not read a local it never wrote. The harness places the write by that argument of its call,
            // so the call handed the object that holds the byte is the one to name. The last call with any argument
            // below the byte can have been handed only an object far below, and the byte then lands in the wrong
            // place of our frame (0x826982F0, task T-0204).
            if (!store) {
                Out *by = nullptr;
                for (size_t k = calls_.size(); k-- > 0 && !by;) {
                    const auto changed = calls_[k].changed.find(at);
                    if (changed != calls_[k].changed.end() && changed->second == now)
                        by = &calls_[k];
                }
                if (!by) {
                    uint32_t best = 0;
                    for (size_t k = calls_.size(); k-- > 0;) {
                        const uint32_t arg = nearest(calls_[k], at);
                        if (arg > best) {
                            best = arg;
                            by = &calls_[k];
                        }
                    }
                }
                if (by)
                    keep_write(*by, at, now);
            }
        } else {
            // First seen after a call out or not, this is the value the function finds: as memory at the entry it
            // gives the same.
            memory_.emplace(at, now);
            count(1);
        }
        seen_.emplace(at, now);
        if (seen_.size() > kMaxBytes)
            dropped_ = true;
    }
    pending_.emplace_back(address, size);
}

void Call::before(uint32_t target, uint32_t r1, const uint32_t (&args)[8])
{
    if (dropped_)
        return;
    refresh();
    if (calls_.size() >= kMaxCalls) {
        dropped_ = true;
        return;
    }
    const uint32_t top = uint32_t(entry.r[1]);
    frame_.clear();
    if (r1 < top) {
        if (top - r1 > kMaxFrame) {
            dropped_ = true;
            return;
        }
        frame_.resize(top - r1);
        for (uint32_t i = 0; i < top - r1; ++i)
            frame_[i] = byte(r1 + i);
    }
    calls_.emplace_back();
    Out &out = calls_.back();
    out.target = target;
    out.low = r1;
    for (int i = 0; i < 8; ++i)
        out.args[i] = args[i];
}

void Call::after(uint64_t r3, uint64_t f1, const uint8_t (&v1)[16])
{
    if (dropped_ || calls_.empty())
        return;
    Out &out = calls_.back();
    out.r3 = r3;
    out.f1 = f1;
    for (int i = 0; i < 16; ++i)
        out.v1[i] = v1[i];
    out.replied = true;
    for (uint32_t i = 0; i < frame_.size(); ++i) {
        const uint32_t at = out.low + i;
        const uint8_t now = byte(at);
        if (now != frame_[i]) {
            out.changed.emplace(at, now);
            own_.erase(at); // the call wrote over what the function stored
        }
    }
    // What the harness can place is written now: from each pointer argument into the frame up to the last byte the
    // call changed above it, and on to the end of the aligned word that holds that byte (task T-0195). A byte in
    // between that did not change is written too, since a callee can store the value a byte had, unless the function
    // itself stored it since a call out last wrote it (then the value is the function's own, not the call's). A byte
    // the function only read, or one an earlier call out wrote, is written: our code can keep each result in a local
    // of its own, and the harness puts this write at this call's argument. So a second result in the same local whose
    // last bytes equal the first's is written whole up to the end of that word. A byte after the last changed one is
    // written only when the function or a call out already knows it, so a byte nobody touched stays history until the
    // function reads it. A whole word after the last changed byte is not reached here. It is written when the
    // function reads it later (later_result), not when only a later call out reads it.
    //
    // In an aligned word that holds a byte the call changed, a byte the function stored itself is written too (task
    // T-0198). It holds the value the function stored, so the write is true. Such a word is often a pointer into the
    // frame, as the end of a vector whose buffer is a local: a call that appends changes only its low byte. The
    // harness moves only a whole word that points into the frame to our frame. A single byte lands on the low byte of
    // our own pointer, whose upper bytes are our own frame address, and our pointer is then wrong.
    const uint32_t top = uint32_t(entry.r[1]);
    const uint32_t floor = out.low + kOutgoing;
    // True when the call changed a byte of the aligned word that holds `at`, at or above the argument `arg`.
    const auto changed_word = [&](uint32_t arg, uint32_t at) {
        const uint32_t word = at & ~3u;
        for (uint32_t i = 0; i < 4; ++i)
            if (word + i >= arg && out.changed.count(word + i))
                return true;
        return false;
    };
    for (uint32_t arg : out.args) {
        if (arg < floor || arg >= top)
            continue;
        // The last changed byte this argument is the nearest one at or below.
        uint32_t last = 0;
        bool any = false;
        for (auto it = out.changed.lower_bound(arg); it != out.changed.end(); ++it)
            if (nearest(out, it->first) == arg) {
                last = it->first;
                any = true;
            }
        if (!any)
            continue;
        const uint32_t end = (last | 3u) < top ? (last | 3u) : top - 1;
        for (uint32_t at = arg; at <= end && !dropped_; ++at) {
            const bool changed = out.changed.find(at) != out.changed.end();
            if (at > last && nearest(out, at) != arg)
                break; // the rest of the word is placed by another argument
            if (!changed && own_.count(at) && !changed_word(arg, at))
                continue;
            if (at > last && !seen_.count(at))
                continue;
            const uint8_t now = byte(at);
            keep_write(out, at, now);
            seen_[at] = now;
        }
    }
}

bool Call::write(const char *path) const
{
    if (dropped_)
        return false;
    const uint32_t r1 = uint32_t(entry.r[1]);
    // The file format wants a page at most 16 MB below r1. A thread without stack bounds gives no file.
    if (!entry.stack || (entry.stack & (kPage - 1)) || entry.stack >= r1 || r1 - entry.stack > (16u << 20))
        return false;
    if (entry.stack_top && r1 >= entry.stack_top)
        return false;
    for (const Out &out : calls_)
        if (!out.replied)
            return false;

    std::string out = "# bf_call 1\n";
    out += "function ";
    put_hex(out, entry.function, 8);
    out += "\nstack ";
    put_hex(out, entry.stack, 8);
    out += "\n";
    for (int i = 0; i < 32; ++i) {
        out += "r " + std::to_string(i) + " ";
        put_hex(out, entry.r[i], 16);
        out += "\n";
    }
    for (int i = 0; i < 32; ++i) {
        out += "f " + std::to_string(i) + " ";
        put_hex(out, entry.f[i], 16);
        out += "\n";
    }
    for (int i = 0; i < 128; ++i) {
        out += "v " + std::to_string(i) + " ";
        for (uint8_t byte : entry.v[i])
            put_hex(out, byte, 2);
        out += "\n";
    }
    out += "lr ";
    put_hex(out, uint32_t(entry.lr), 8);
    out += "\n";

    // The stack below r1 is this thread's history: the harness fills it.
    const uint32_t stack = entry.stack;
    put_runs(out, "mem", memory_, [&](uint32_t at) { return at >= stack && at < r1; });
    for (const Out &call : calls_) {
        out += "call ";
        put_hex(out, call.target, 8);
        out += "\nreply ";
        put_hex(out, call.r3, 16);
        out += " ";
        put_hex(out, call.f1, 16);
        out += " ";
        for (uint8_t byte : call.v1)
            put_hex(out, byte, 2);
        out += "\n";
        put_runs(out, "write", call.writes, [](uint32_t) { return false; });
    }
    out += "end " + std::to_string(calls_.size()) + "\n";

    const std::string temporary = std::string(path) + ".part";
    std::FILE *file = std::fopen(temporary.c_str(), "wb");
    if (!file)
        return false;
    const bool written = std::fwrite(out.data(), 1, out.size(), file) == out.size();
    if (std::fclose(file) != 0 || !written || std::rename(temporary.c_str(), path) != 0) {
        std::remove(temporary.c_str());
        return false;
    }
    return true;
}

bool sampled(uint64_t seen)
{
    if (seen < 8)
        return true;
    // Eight calls in each doubling: 8, 9 ... 15, then 16, 18 ... 30, then 32, 36 and so on.
    int shift = 0;
    while ((seen >> shift) >= 16)
        ++shift;
    return (seen & ((uint64_t(1) << shift) - 1)) == 0;
}

bool next_file(int slot, uint32_t function, char *path, size_t size)
{
    static const char *const folder = std::getenv("BF_RECORD_DIR");
    static const int most = [] {
        const char *text = std::getenv("BF_RECORD_MAX");
        const int value = text ? std::atoi(text) : 0;
        return value > 0 ? value : 64;
    }();
    if (!folder || !*folder || slot < 0 || slot >= kMaxSlots || g_files[slot].load(std::memory_order_relaxed) >= most)
        return false;
    const int number = g_files[slot].fetch_add(1);
    if (number >= most)
        return false;
    const int length = std::snprintf(path, size, "%s/%08X_%u_%04d.txt", folder, unsigned(function), BF_RECORD_PID(),
                                     number);
    return length > 0 && size_t(length) < size;
}

} // namespace bf_record

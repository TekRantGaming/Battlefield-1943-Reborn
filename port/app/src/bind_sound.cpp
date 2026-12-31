#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS // getenv
#endif
// The game's sounds, decoded by the program itself (port/platform/audio/sounds).
//
// EA's mixer knows each kind of coded sound by a description in the game's data: how big a decoder object is, and the
// functions that make, free, feed and ask one. The game brings one for the Xbox 360's sound chip ("EXm0", at 82AE60A4),
// which held 256 of the chip's contexts and 2.6 MB of buffers for it. Its functions are ours here, so there is no chip to
// play the part of:
//   821AFA10  gives the description. It started the chip's side the first time; there is nothing to start.
//   821AFC70  makes a decoder in the object the mixer gives.
//   821AFE98  frees it.
//   821B0F00  a chunk was queued. The chip was fed at once; ours reads a chunk when it is played.
//   821B0F08  gives samples.
//
// 827E86B8 is of the console's sound library: at its start it asks the chip where the contexts lie. There are none.
//
// The mixer's object (all numbers in the game's byte order; 82183DF0 fills what is not said to be ours):
//   +0   a table whose first word is the function to call when a chunk was queued: ours to set
//   +36  where the queue is, from the object
//   +46  the channels (8 bits), +49 the slot of the queue that is played, +50 the slots there are
//   +52  the number of our decoder: this and what follows belongs to the class
// and a slot of the queue, 24 bytes:
//   +0 the chunk, +4 its seek table or 0, +8 the first sample to play, +12 the one after the last (0: the slot is free),
//   +20 1 where the chunk goes on with the one before it (8 bits)
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>

#include <bf/runtime/hook.h>
#include <bf/runtime/log.h>

#include "bind_common.h"
#include "platform/audio/output/thread_priority.h"
#include "platform/audio/sounds/sound_decoder.h"
#include "platform/core/thread_name.h"
#include "reborn_audio.h"
#include "sound_capture.h"

namespace
{

namespace sounds = bf::audio::sounds;
using bf::runtime::LogLevel;
using bf::runtime::write_log;
using std::uint32_t;
using std::uint8_t;

constexpr uint32_t kDescription = 0x82AE60A4;
constexpr uint32_t kFeedTable = 0x8210F01C; // holds 821B0F00
constexpr uint32_t kContexts = 0x82CCB9DC;  // of the console's sound library: where the chip's contexts lie
constexpr uint32_t kQueue = 36, kChannels = 46, kSlot = 49, kSlots = 50, kNumber = 52;
constexpr uint32_t kSlotBytes = 24;

uint32_t load(const uint8_t *base, uint32_t address)
{
    const uint8_t *p = base + address;
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

void store(uint8_t *base, uint32_t address, uint32_t value)
{
    uint8_t *p = base + address;
    p[0] = uint8_t(value >> 24), p[1] = uint8_t(value >> 16), p[2] = uint8_t(value >> 8), p[3] = uint8_t(value);
}

sounds::Chunk chunk_in(const uint8_t *base, uint32_t object, uint32_t slot)
{
    const uint32_t at = object + load(base, object + kQueue) + slot * kSlotBytes;
    sounds::Chunk chunk;
    chunk.end = std::int32_t(load(base, at + 12));
    if (!chunk.end)
        return chunk;
    const uint32_t table = load(base, at + 4);
    chunk.data = base + load(base, at);
    chunk.seek_table = table ? base + table : nullptr;
    chunk.start = std::int32_t(load(base, at + 8));
    chunk.goes_on = base[at + 20] != 0;
    return chunk;
}

// The thread that decodes each sound's next frame. BF_SOUND_AHEAD=0: none, the mixer's thread decodes every frame itself.
sounds::FramesAhead *frames_ahead()
{
    static sounds::FramesAhead *const ahead = [] {
        const char *wanted = std::getenv("BF_SOUND_AHEAD");
        return wanted && std::strcmp(wanted, "0") == 0 ? nullptr : new sounds::FramesAhead([] {
            bf::name_this_thread("BF Sounds");
            bf::platform::audio::raise_audio_thread_priority("the thread that decodes sounds ahead");
        });
    }(); // never destroyed, as the decoders
    return ahead;
}

// Our decoders by the number in the game's object. The mixer makes and frees them on more than one thread; it asks one
// only between the two.
class Decoders
{
public:
    // 0: none is free, or there is no decoder of frames (the host test).
    uint32_t make(uint32_t object, uint32_t channels)
    {
        auto *frames = bf::app::reborn_audio().sound_frames;
        if (!frames)
            return 0;
        std::lock_guard<std::mutex> lock(mutex_);
        for (Entry &entry : all_)
            if (entry.object == object) // the memory of one that was never freed
                clear(entry);
        for (uint32_t i = 0; i < all_.size(); ++i)
        {
            const uint32_t at = (next_ + i) % uint32_t(all_.size());
            if (all_[at].object)
                continue;
            next_ = at + 1;
            all_[at].decoder = std::make_unique<sounds::SoundDecoder>(frames(), channels, frames_ahead());
            all_[at].object = object;
            return at + 1;
        }
        return 0;
    }

    void free(uint32_t object, uint32_t number)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (Entry *entry = find(object, number))
            clear(*entry);
    }

    sounds::SoundDecoder *get(uint32_t object, uint32_t number)
    {
        Entry *entry = find(object, number);
        return entry ? entry->decoder.get() : nullptr;
    }

private:
    struct Entry
    {
        std::atomic<uint32_t> object{0}; // the game's, 0: free
        std::unique_ptr<sounds::SoundDecoder> decoder;
    };

    static void clear(Entry &entry)
    {
        entry.object = 0;
        entry.decoder.reset();
    }

    Entry *find(uint32_t object, uint32_t number)
    {
        return number && number <= all_.size() && all_[number - 1].object == object ? &all_[number - 1] : nullptr;
    }

    std::mutex mutex_;
    uint32_t next_ = 0;
    std::array<Entry, 1024> all_;
};

Decoders &decoders()
{
    static Decoders *all = new Decoders; // never destroyed: the mixer runs until the process ends
    return *all;
}

} // namespace

REX_HOOK_RAW(sub_821AFA10)
{
    write_log(LogLevel::info, "BF audio: the game's sounds are decoded by the program itself, as the mixer asks for them");
    ctx.r3.u64 = kDescription;
}

REX_HOOK_RAW(sub_821AFC70)
{
    const uint32_t object = ctx.r3.u32, channels = base[object + kChannels];
    if (bf::app::SoundCapture *capture = bf::app::SoundCapture::get())
        capture->created(object, channels);
    const uint32_t number = decoders().make(object, channels);
    store(base, object, kFeedTable);
    store(base, object + kNumber, number);
    ctx.r3.u64 = number != 0;
}

REX_HOOK_RAW(sub_821AFE98)
{
    decoders().free(ctx.r3.u32, load(base, ctx.r3.u32 + kNumber));
    store(base, ctx.r3.u32 + kNumber, 0);
}

REX_HOOK_RAW(sub_821B0F00) {}

REX_HOOK_RAW(sub_827E86B8)
{
    store(base, kContexts, 0);
}

// (the object, the mixer's buffer, how many samples): all of them are given, silent where there is no sound.
REX_HOOK_RAW(sub_821B0F08)
{
    const uint32_t object = ctx.r3.u32, buffer = ctx.r4.u32, count = ctx.r5.u32, slot = base[object + kSlot];
    const auto begin = std::chrono::steady_clock::now();
    if (sounds::SoundDecoder *decoder = decoders().get(object, load(base, object + kNumber)))
    {
        const uint32_t next = slot + 1 < base[object + kSlots] ? slot + 1 : 0;
        // The buffer: +4 its floats, +14 the samples there are for each channel.
        const uint32_t stride = load(base, buffer + 12) & 0xFFFF;
        decoder->decode(chunk_in(base, object, slot), next == slot ? sounds::Chunk{} : chunk_in(base, object, next),
                        count, base + load(base, buffer + 4), stride * 4);
        const sounds::SoundDecoder::Faults faults = decoder->take_faults();
        const bf::app::RebornAudio &notes = bf::app::reborn_audio();
        if (faults.frames && notes.sound_bad_frame)
            notes.sound_bad_frame();
        if (faults.gap_ms >= 50 && notes.sound_gap)
            notes.sound_gap(faults.gap_ms);
        if (notes.sound_work)
            notes.sound_work(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() -
                                                                                  begin)
                                 .count());
    }
    if (bf::app::SoundCapture *capture = bf::app::SoundCapture::get())
        capture->decoded(base, object, slot, buffer, count);
    ctx.r3.u64 = count;
}

// The chip's own calls. Two parts of the game's code still name them, so the program needs an answer to link: the functions
// above as they were, and a player of coded voices in the console's library, which no run of any map, mode or menu has ever
// called. The answers are those of a console whose contexts are all taken, and the log tells the first call of each.
#define BF_NO_SOUND_CHIP(name, result)                                                                                 \
    BF_APP_IMPORT(name)                                                                                                \
    {                                                                                                                  \
        bf::app::not_answered(#name, ctx, result, ctx.r3.u32);                                                         \
    }
constexpr uint32_t kNoContext = 0xC0000017u; // STATUS_NO_MEMORY

BF_NO_SOUND_CHIP(XMACreateContext, kNoContext)
BF_NO_SOUND_CHIP(XMAReleaseContext, 0)
BF_NO_SOUND_CHIP(XMAInitializeContext, 0)
BF_NO_SOUND_CHIP(XMASetInputBuffer0, 0)
BF_NO_SOUND_CHIP(XMASetInputBuffer1, 0)
BF_NO_SOUND_CHIP(XMAIsInputBuffer0Valid, 0)
BF_NO_SOUND_CHIP(XMAIsInputBuffer1Valid, 0)
BF_NO_SOUND_CHIP(XMASetInputBuffer0Valid, 0)
BF_NO_SOUND_CHIP(XMASetInputBuffer1Valid, 0)
BF_NO_SOUND_CHIP(XMASetInputBufferReadOffset, 0)
BF_NO_SOUND_CHIP(XMAIsOutputBufferValid, 0)
BF_NO_SOUND_CHIP(XMASetOutputBufferValid, 0)
BF_NO_SOUND_CHIP(XMAGetOutputBufferReadOffset, 0)
BF_NO_SOUND_CHIP(XMASetOutputBufferReadOffset, 0)
BF_NO_SOUND_CHIP(XMAGetOutputBufferWriteOffset, 0)
BF_NO_SOUND_CHIP(XMAEnableContext, 0)
BF_NO_SOUND_CHIP(XMADisableContext, 0)

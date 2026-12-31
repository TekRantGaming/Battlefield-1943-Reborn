// The file port/app/src/sound_capture.cpp writes (BF_DEV_SOUND_CAPTURE): what the game asked of its sound decoder in a
// run and what it got. The numbers are in this machine's byte order, the chunks as they lie in the game's memory.
//
// It is a row of events, each of 8 numbers, some with bytes behind them. Where `a` is no blob's number, its upper 16 bits
// say which thread called, counted from 0 in the order they came.
#pragma once

#include <cstdint>

namespace bf::audio::sounds::capture {

struct Event {
    std::uint32_t kind;
    std::uint32_t decoder;  // the decoder's address in the game's memory
    std::uint32_t a, b, c, d, e;
    std::uint32_t bytes;    // how many bytes follow
};
static_assert(sizeof(Event) == 32);

// A decoder begins at this address (one that was there before is gone). a: its channels.
constexpr std::uint32_t kCreate = 1;
// A piece of the game's sound data. a: its number. The bytes are the piece.
constexpr std::uint32_t kBlob = 2;
// A chunk goes into a decoder's queue. a: the slot, and 256 where the chunk goes on with the one before it. b: the
// first sample to play, c: the one after the last, d: the chunk's blob, e: the seek table's, or 0.
constexpr std::uint32_t kQueue = 3;
// Samples were given. a: the slot of their chunk, b: the count asked for, c: the count given, e: the channels. d is 1
// only in captures of the sound chip's stand in (542ed1ab, BF_DEV_SOUND_OLD=1), where it had given the chunk up and gave
// silence. The bytes are 16 bit samples, channel after channel.
constexpr std::uint32_t kDecode = 4;

}  // namespace bf::audio::sounds::capture

// The thread that plays the stream into the session (docs/app-render.md, "The stream").
//
// The thread that has the main device writes commands (program_stream) and publishes them. The reader, one thread of
// ours, plays them into the session in their order, submits, and shows the frame at a Present. A place in the stream
// is a number of bytes.
//
// The game's fences are such places (bind_frame.cpp), and what it waits for the graphics card to do is done once the
// stream is played up to there: a draw reads all it needs of guest memory when it is played, so the game may use that
// memory again from then on, and nothing of the card's work comes back into guest memory. The card itself holds the
// reader back at the present, two frames behind (features/present).
//
// BF_RENDER_THREAD=0   no thread of ours: publish plays the commands on the thread that calls it.
#pragma once

#include <cstdint>

#include "bind_stream.h"

namespace bf::app::render
{

// With the session attached, before the game's first call. `raise_priority`: the reader's thread runs one step above
// normal. `spin_cores`: with fewer processor cores than that it sleeps at once when it has nothing to play, and leaves
// the core to the game. And the end: what is written is played, or dropped when the reader does not answer.
void play_start(bool raise_priority = false, u32 spin_cores = 4);
void play_stop();

// The writer of the device that draws for the program.
stream::Writer &program_stream();
// What the stream holds may be played. Returns its place. On the thread that writes.
u64 publish();
// Up to where the stream was played, and until it is played up to a place that was published. Any thread.
u64 played();
void wait_played(u64 place);
// Waits until everything published is played. After it the caller may use the session under its lock.
void drain();

// The game's Swaps written so far, and those played. Any thread.
u64 stream_frame();
void next_stream_frame();
u64 swaps_played();

// What the reader must know before it plays what is published after the call. Any thread, no lock of the session.
void tell_range(u32 gpu_address, u32 size, u32 source);
void tell_microcode(u32 type, u64 hash, const void *microcode, u32 size);

// BF_RENDER_SAME=check (bind_record.h): the groups of constants and the vertex streams that draws left out and the reader
// compared, and how many of them it did not have.
struct SameCounts
{
    u64 looked = 0, wrong = 0;
};
SameCounts same_counts();

struct PlayCounts
{
    u64 listed = 0;      // draws of recorded lists played
    u64 runs = 0;        // lists run
    u64 skipped = 0;     // recorded commands whose predicate failed
    u64 slept = 0;       // times the reader had nothing to play
    u64 bytes = 0;       // of the stream
};
PlayCounts play_counts(); // under the session's lock

} // namespace bf::app::render

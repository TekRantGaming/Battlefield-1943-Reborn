// An include name of Reborn's code, on our layer (SDK 0.12's name, Reborn 0.4.8.7). No ReXGlue header is behind it.
// The sound's counters for Reborn's diagnostics (Settings > Diagnostics > Audio). The platform's sound output and its
// sound decoder note what happens (port/app/reborn_side/audio_reborn.cpp); Reborn reads the totals. Defined by
// port/reborn/src/audio_diagnostics.cpp (task T-0243).
#pragma once

#include <cstddef>
#include <cstdint>

namespace rex::apu::diag
{

bool On();
void SetOn(bool on);
// The output.
void NoteDevice(const char *name, int channels, int rate, int buffer_frames, std::uint32_t game_frame_samples);
void NoteFrameIn(std::size_t queued);
void NoteFrameOut(std::size_t queued_after, std::int64_t chunk_us);
void NoteSilentChunk();
// The decoder of the game's sounds: one that went on after a gap (its next piece came late), and a frame that cannot
// be read.
void NoteSoundGap(std::int64_t ms);
void NoteBadFrame();
// The render callback's wait for the game's mixer.
void NoteMixerWait(bool ready, std::int64_t waited_us);
// Where the player is ("playing", "loading"): a string that lives for the whole run.
void SetScene(const char *scene);

struct Totals
{
    std::int64_t underruns = 0, silent_chunks = 0, starved = 0 /* sounds with a gap */, bad_frames = 0, mixer_late = 0;
};
Totals RunTotals();

enum class Timed : int
{
    kRenderCallback,
    kXmaWork, // the decoder of the game's sounds
    kCount
};
void NoteTime(Timed what, std::int64_t ns);
struct TimeTotals
{
    std::int64_t count = 0, total_ns = 0, max_ns = 0;
};
void TakeTimes(TimeTotals out[int(Timed::kCount)]);

} // namespace rex::apu::diag

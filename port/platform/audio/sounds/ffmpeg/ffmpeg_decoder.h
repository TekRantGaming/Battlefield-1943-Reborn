// FFmpeg's decoder for single XMA frames ("xmaframes" of port/third_party/FFmpeg, LGPL 2.1) as the FrameDecoder of the
// game's sounds. Built only where FFmpeg's headers are on the include path: BF_SOUND_FFMPEG is defined there
// (port/app/build/app_build.py for the program, port/platform/audio/sounds/tests/run.py for the test of a capture).
#pragma once

#include "../frame_decoder.h"

namespace bf::audio::sounds {

// The program's one store of opened decoders. Any thread may take and give back.
FrameDecoders &ffmpeg_frame_decoders();

// Where FFmpeg's errors and warnings go, line by line. Null: nowhere.
void set_ffmpeg_log(void (*log)(bool error, const char *line));

}  // namespace bf::audio::sounds

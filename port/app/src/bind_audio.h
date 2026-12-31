// The audio output's part of the host's setup (bind_audio.cpp).
#pragma once

namespace bf::app
{

// Opens the sound device and starts the mix. Once.
void bind_audio_setup();

} // namespace bf::app

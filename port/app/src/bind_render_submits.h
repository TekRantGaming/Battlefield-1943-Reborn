// BF_RENDER_SUBMIT_TIMES=<file>,<seconds after the start>,<seconds>, for a measurement: when each submit of ours began
// and ended on the graphics card, by the card's own clock, beside the time when it was handed to the driver. It says
// whether a frame waits for the card in the middle of its work (another program has it), or in front of the submit that
// needs the window's next image. Everything stays in memory until the seconds are over; then a thread of its own writes
// the file. Nothing is done without the switch.
#pragma once

namespace bf::render::backend
{
class Device;
}

namespace bf::app::render
{

// Before time_driver, so that a submit's time holds the stamps.
void clock_submits(bf::render::backend::Device &device);

} // namespace bf::app::render

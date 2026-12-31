// Another card, for tests on a PC that has one card only (docs/renderer-backend.md, "Another card"): the driver's
// answers made smaller, as a card of AMD or Intel or an old one would give them, and every call that such a card would
// not take is told in the log and counted. It proves our fallbacks. It does not prove another driver.
#pragma once

#include "vk.h"

#include <cstdint>
#include <string>

namespace bf::render::backend {

// `words`, with commas: no_d24, no_formats, one_queue, one_family, no_sparse, no_extensions, no_options,
// no_timestamps, limits, parts (the game's memory in four storage buffers), api=1.1, api=1.2, memory=<MB>,
// memory_asked=<ms>: the answer how much of it is used takes so long, as when Windows' part of the graphics stands.
// memory_full=<s>: so many seconds after the device was made another program takes the card: from then on ours may have nine tenths of what it uses then.
// samplers=<n> (for one stage), or a whole card: amd and intel (with their maker's driver by its name), old. broken=<n>: n more cards in front of the real one
// whose driver makes no device. lost=<seconds>: the window's surface is lost so long after it was made, again and
// again. image_never=<n>: every n-th image of the window never comes, though the driver says which one it is.
// image_late=<ms>: every image comes so late, where a fence tells of it (SwapchainConfig::image_fence).
// wait_early: with image_late, a wait with an end for such an image comes back at once and says that the time is over, as on
// a player's Intel Arc under Windows (log of 31 December 2026: 254 of 254 waits gave the image up, most within 30 ms and not 0.25 to 2 s).
// signal_lost=<n>: every n-th signal that the program gives a semaphore is lost, and those of the next 400 ms with it,
// or of signal_deaf=<ms>. bind_deaf=<n>: every n-th bind of memory is done and its semaphore does not say so.
// bind_gone=<seconds>: the first bind so long after the start is taken and never made, and with bind_gone_ms=<ms> so are all
// others for that long after it (binder.h).
// image_sizes: a device without maintenance4 says that a picture needs 64 KB more, as AMD's driver may (a player's RX 6700 XT, 31
// December 2026); a part of amd. window_sizes: the one that has a window says so, whatever it asked for.
// driver=<n>: the driver says that it is this one (VkDriverId: 1 AMD's own, 2 AMD's open one, 3 Mesa's for AMD).
// submit_stands=<n>, present_stands=<n>, acquire_stands=<n>: the n-th vkQueueSubmit, vkQueuePresentKHR or
// vkAcquireNextImageKHR never comes back (not before pretend_comes_back). The driver does not get it. stands_ms=<ms>: it
// comes back after so long, and the driver gets it then. seen: every window
// counts as one that somebody can see (window_is_seen), for a game on a desktop that is not shown. screen_off: the PC's screen is
// off (screen_is_on). no_watch: nobody looks after a card that stands (watch.h), to measure what the looking costs.
// store: a thread that a frame waits for (BF Draw, BF Calls, BF Present, the game's own) calls something that waits
// while NVIDIA's driver writes its store to the disk: it is told in the log and counted. store=<ms>: each new pipeline
// is such a write and takes so long, so the game shows what a slow disk costs.
// Changes the questions in `fn`, the instance's table, for the rest of the process. False for a word that it does not
// know.
bool pretend(Functions& fn, const std::string& words, std::string* error);
constexpr uint64_t kFarAhead = uint64_t(1) << 20;  // a semaphore's value that ends a stop (Queue::let_go): always heard
// The device's part, once its functions are there. Nothing without `pretend` before it.
void pretend_device(Functions& fn);
// Calls that the card would not have taken.
uint64_t pretend_refused();
// Calls that wait for the driver's store, by a thread that a frame waits for.
uint64_t pretend_waits();
// The images that never came. And for a test's own time, after one of the two words for images: the next `never` do not
// come, and the `late` after them come `late_ms` late.
uint64_t pretend_images_lost();
void pretend_images(uint32_t never, uint32_t late_ms, uint32_t late = UINT32_MAX);
// Every call that stands comes back, and none stands from now on. For a test's end.
void pretend_comes_back();
bool pretend_seen();
void pretend_seen(bool seen);
bool pretend_screen_off();
void pretend_screen_off(bool off);
bool pretend_no_watch();

}  // namespace bf::render::backend

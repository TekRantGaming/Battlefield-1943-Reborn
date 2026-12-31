// A pipeline, a pipeline's layout, a cache and the card's memory go back to the driver on threads of their own.
//
// NVIDIA's driver (621.47) writes what it compiled into a file and holds a lock meanwhile. vkDestroyPipeline,
// vkDestroyPipelineLayout and vkDestroyPipelineCache wait for that lock. At the first start of a new install every
// pipeline is compiled and every one brings some writes, so on a disk that is busy or slow the thread that draws stood
// in one vkDestroyPipeline for 7.8 s (24 Dec 2026, docs/r2d/platform.md, "The driver's lock"), and in one
// vkDestroyPipelineLayout for 34.8 s, at the end of the card's benchmark, until the server had given the player up (the
// same day, docs/r2d/pc.md). `pretend.h`, "store", finds a call of a frame's thread that waits like that.
//
// vkFreeMemory goes through Windows' own management of the card's memory. In the first seconds of a level, when what
// the loading screen held goes back, the thread that draws stood in it for 7 to 181 ms at a time (24 Dec 2026,
// docs/r2d/core.md, "Memory that goes back"). It has a thread of its own, since an end of a pipeline may stand for seconds
// and an allocation may need the memory that waits behind it.
#pragma once

#include "vk.h"

namespace bf::render::backend {

// Puts its own three functions into the device's table. They return at once. What is given is out of use by then, as the
// driver's own functions ask, and nobody may use its handle again.
void destroy_pipelines_later(VkDevice device, Functions& fn);
// The same for vkFreeMemory. What is mapped in it is no longer used by then either.
void free_memory_later(VkDevice device, Functions& fn);
// Waits until all memory that was freed is back with the driver. True when some of it was still on its way: an allocation
// that the driver refused may be granted now.
bool wait_for_freed_memory(VkDevice device);
// From now on nothing is given back: the card stands for good (Device::mark_stuck), and the driver would wait for it.
void keep_the_rest(VkDevice device);
// Waits until everything is given back, and ends the threads. Before the device goes.
void end_destroying(VkDevice device);

}  // namespace bf::render::backend

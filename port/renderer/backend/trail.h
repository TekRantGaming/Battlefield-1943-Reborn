// What a card was at when it was lost, for a player's report. Of a card that we do not have, the log said until 0.4.9 that it
// is lost and nothing more (AMD's Radeon RX 6000 series on Windows, 30 Dec 2026).
//
// Three things, each where the driver has it, and all of them behind DeviceConfig::tell_fault:
// 1. The steps (VK_AMD_buffer_marker). Around every draw, pass, dispatch, copy and clear the card writes the step's number into
//    memory of the PC: when it comes to it, and when all up to it is done. What lies between the two numbers of a command buffer
//    was under way. When every buffer that began is done, the card never got what it was lost over: the driver refused a submit.
// 2. The address of a wrong access (VK_EXT_device_fault, Device::tell_fault).
// 3. What lies or lay there (VK_EXT_device_address_binding_report): the messenger of the instance says it for each object.
//
// It costs two small writes for each draw, so no release has it on by itself.
#pragma once

#include <cstdint>

#include "backend.h"

namespace bf::render::backend {

// Puts its own functions into the device's table, below all others. `get`: the driver's. `uncached`: memory that the card
// writes past its cache may be taken (VK_AMD_device_coherent_memory). False without the extension.
bool start_trail(Device& device, PFN_vkGetDeviceProcAddr get, bool uncached);
// No more steps; the memory goes back unless the card stands. Before the device goes.
void end_trail(Device& device, bool stays);
// A message of the driver: this object has this address now, or no longer.
void trail_bound(const VkDebugUtilsMessengerCallbackDataEXT* data);
void trail_named(VkObjectType type, uint64_t object, const char* name);
// Into the log, once the device is lost.
void tell_trail();
void tell_address(uint64_t address, uint64_t precision);

}  // namespace bf::render::backend

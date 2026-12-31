// The points where the host program plugs into the runtime.
//
// No type of the generated code's interface is defined here, so a file that reads the headers of port/reborn can
// include it. Set these before the first guest thread starts.
#pragma once

#include <cstdint>

struct PPCContext;

namespace bf::runtime
{

using GuestFunction = void(PPCContext &, std::uint8_t *);

// Replaces the lookup of a call through a pointer that missed the table. Null goes back to ours. The
// resolver must not return null.
using IndirectResolver = GuestFunction *(*)(std::uint32_t target);
void set_indirect_resolver(IndirectResolver resolver);

// Replaces the guest time base (mftb). Null goes back to ours, 50 MHz from the start of the process.
using TimeBaseSource = std::uint64_t (*)();
void set_time_base_source(TimeBaseSource source);

// Answers for the registers of the Xbox 360's chips, which nobody does in the program (devices.h). For the tests.
using DeviceLoad = bool (*)(std::uint32_t address, std::uint32_t *value);
using DeviceStore = bool (*)(std::uint32_t address, std::uint32_t value);
void set_device_fallback(DeviceLoad load, DeviceStore store);

enum class LogLevel : int
{
    debug,
    info,
    warn,
    error,
    fatal,
};

// text is not ended by a zero. Null goes back to standard error.
using LogSink = void (*)(LogLevel level, const char *text, std::uint64_t length);
void set_log_sink(LogSink sink);
void set_log_level(LogLevel lowest);

// A guest call to an address without a function: false stops the program, true logs it and returns zero
// (Reborn's guest_invalid_call_skip).
void set_invalid_call_skip(bool skip);

} // namespace bf::runtime

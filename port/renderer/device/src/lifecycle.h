// The life of a device (task T-0040).
#pragma once
#include "context.h"

namespace bf::device {

void register_defaults(Context& c);
void state_defaults(Context& c);
void reset_bindings(Context& c);
uint32_t create_device(Context& c, const Args& a);
uint32_t release_device(Context& c);
void acquire_thread(Context& c);
void release_thread(Context& c);
// Sets the state from a guest device as the XDK keeps it: for a device the native side meets for the first
// time, and for the tests.
void adopt(State& s, const Guest& g);

}  // namespace bf::device

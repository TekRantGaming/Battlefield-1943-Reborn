// The fixed route of Level 3 (task T-0011, docs/verify/levels.md): the header that route.py forces onto the
// recompiled code in the bf-route build of the private copy. No generated file is changed.
//
// It gives the guest a clock that moves with the frames, and random bytes that come from a counter.
#pragma once

extern "C" unsigned long long bf_route_timebase();
REX_EXTERN(bf_route_random);
REX_EXTERN(bf_route_system_time);

#undef REX_QUERY_TIMEBASE
#define REX_QUERY_TIMEBASE() bf_route_timebase()
// Only the calls in the generated code take these names. The imports themselves stay as they are.
#define __imp__NetDll_XNetRandom bf_route_random
#define __imp__KeQuerySystemTime bf_route_system_time

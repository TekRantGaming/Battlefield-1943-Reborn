// The two files of the hook test of runtime_test.cpp.
#pragma once

#include "../include/bf/runtime/context.h"
#include "../include/bf/runtime/function.h"

REX_EXTERN(bf_test_hooked);
REX_EXTERN(__imp__bf_test_hooked);

PPCFunc *bf_test_hooked_address();

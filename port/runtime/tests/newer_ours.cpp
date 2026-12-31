// newer_test.cpp's side on our runtime.

#include "../include/rex/ppc/context.h"
#include "../include/rex/ppc/fpu.h"
#include "../include/rex/ppc/recompiled_code.h"
#include "../include/rex/ppc/vmx.h"

#define BF_SIDE bf_newer_ours
#include "newer_body.h"

// helpers_test.cpp's side on our runtime.

#include "../include/rex/ppc.h"
#include "../include/rex/image_info.h"

#include "helpers_side.h"

#define BF_SIDE bf_test_ours
#define BF_WRAP(function) bf::runtime::host_to_guest<&bf_test::function>(ctx, base)
#include "helpers_hooks.h"

#include "helpers_body.h"

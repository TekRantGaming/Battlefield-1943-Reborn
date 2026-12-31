// helpers_test.cpp's reference side, on the SDK's headers.

#include <rex/ppc.h>
#include <rex/image_info.h>

#include "helpers_side.h"

#define BF_SIDE bf_test_sdk
#define BF_WRAP(function) rex::ppc::HostToGuestFunction<&bf_test::function>(ctx, base)
#include "helpers_hooks.h"

#include "helpers_body.h"

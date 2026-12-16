// NativeXRenderer (D184): the Vulkan backend's interface table names the frame generation swap chain's function
// (sdk/src/backends/vk/FrameInterpolationSwapchain, not built: only the upscaler is). The upscaler never calls it.
#include <FidelityFX/host/backends/vk/ffx_vk.h>

FFX_API FfxErrorCode ffxSetFrameGenerationConfigToSwapchainVK(FfxFrameGenerationConfig const* config)
{
    (void)config;
    return FFX_ERROR_INVALID_ARGUMENT;
}

// NativeXRenderer - Apple MetalFX's spatial scaler (see metalfx.h). Built with ARC.

#include "metalfx.h"

#import <Metal/Metal.h>
#import <MetalFX/MetalFX.h>

// DiligentCore's Vulkan interfaces take Vulkan's types from the includer (its functions are loaded by volk); Metal's
// interop types come with the Metal platform's header.
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#ifndef VK_USE_PLATFORM_METAL_EXT
#define VK_USE_PLATFORM_METAL_EXT
#endif
#include <vulkan/vulkan.h>
#include "../thirdparty/diligent-core/ThirdParty/volk/volk.h"  // vkGetDeviceProcAddr, as DiligentCore loaded it

#include "CommandQueueVk.h"
#include "DeviceContextVk.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDeviceVk.h"
#include "TextureVk.h"

#include <rex/logging.h>

namespace native_x_renderer {

using namespace Diligent;

namespace {

// MoltenVK's vkExportMetalObjectsEXT for the device, or null (a device made without VK_EXT_metal_objects).
PFN_vkExportMetalObjectsEXT ExportFunction(IRenderDevice* device) {
  RefCntAutoPtr<IRenderDeviceVk> vk(device, IID_RenderDeviceVk);
  if (!vk || !vkGetDeviceProcAddr) return nullptr;
  return reinterpret_cast<PFN_vkExportMetalObjectsEXT>(vkGetDeviceProcAddr(vk->GetVkDevice(), "vkExportMetalObjectsEXT"));
}

// The Metal texture behind a texture's Vulkan image.
id<MTLTexture> MetalTexture(PFN_vkExportMetalObjectsEXT export_objects, VkDevice device, ITexture* texture) {
  RefCntAutoPtr<ITextureVk> vk(texture, IID_TextureVk);
  if (!vk) return nil;
  VkExportMetalTextureInfoEXT info{VK_STRUCTURE_TYPE_EXPORT_METAL_TEXTURE_INFO_EXT};
  info.image = vk->GetVkImage();
  info.plane = VK_IMAGE_ASPECT_PLANE_0_BIT;
  VkExportMetalObjectsInfoEXT objects{VK_STRUCTURE_TYPE_EXPORT_METAL_OBJECTS_INFO_EXT, &info};
  export_objects(device, &objects);
  return info.mtlTexture;
}

}  // namespace

struct MetalFxSpatial::State {
  PFN_vkExportMetalObjectsEXT export_objects = nullptr;
  id<MTLFXSpatialScaler> scaler = nil;
  NSUInteger input[2] = {}, output[2] = {};
  MTLPixelFormat color_format = MTLPixelFormatInvalid, output_format = MTLPixelFormatInvalid;
};

MetalFxSpatial::MetalFxSpatial() = default;
MetalFxSpatial::~MetalFxSpatial() = default;

bool MetalFxSpatial::Supported(IRenderDevice* device) {
  RefCntAutoPtr<IRenderDeviceVk> vk(device, IID_RenderDeviceVk);
  const PFN_vkExportMetalObjectsEXT export_objects = ExportFunction(device);
  if (!vk || !export_objects) {
    REXLOG_WARN("[native_x_renderer] MetalFX: the Vulkan device hands out no Metal objects (VK_EXT_metal_objects)");
    return false;
  }
  VkExportMetalDeviceInfoEXT info{VK_STRUCTURE_TYPE_EXPORT_METAL_DEVICE_INFO_EXT};
  VkExportMetalObjectsInfoEXT objects{VK_STRUCTURE_TYPE_EXPORT_METAL_OBJECTS_INFO_EXT, &info};
  export_objects(vk->GetVkDevice(), &objects);
  if (!info.mtlDevice) {
    REXLOG_WARN("[native_x_renderer] MetalFX: no Metal device behind the Vulkan one");
    return false;
  }
  if (![MTLFXSpatialScalerDescriptor supportsDevice:info.mtlDevice]) {
    REXLOG_WARN("[native_x_renderer] MetalFX: its spatial scaler does not run on {}", info.mtlDevice.name.UTF8String);
    return false;
  }
  return true;
}

bool MetalFxSpatial::Scale(IRenderDevice* device, IDeviceContext* context, ITexture* color, uint32_t width,
                           uint32_t height, ITexture* output) {
  if (failed_) return false;
  auto fail = [this](const char* why) {
    REXLOG_ERROR("[native_x_renderer] MetalFX: {}", why);
    failed_ = true;
    return false;
  };
  if (!state_) {
    state_ = std::make_unique<State>();
    state_->export_objects = ExportFunction(device);
  }
  State& s = *state_;
  RefCntAutoPtr<IRenderDeviceVk> device_vk(device, IID_RenderDeviceVk);
  if (!s.export_objects || !device_vk) return fail("the Vulkan device hands out no Metal objects");
  const VkDevice vk_device = device_vk->GetVkDevice();
  id<MTLTexture> in = MetalTexture(s.export_objects, vk_device, color);
  id<MTLTexture> out = MetalTexture(s.export_objects, vk_device, output);
  if (!in || !out) return fail("no Metal texture behind the picture or the scaled image");

  if (!s.scaler || s.input[0] != in.width || s.input[1] != in.height || s.output[0] != out.width ||
      s.output[1] != out.height || s.color_format != in.pixelFormat || s.output_format != out.pixelFormat) {
    MTLFXSpatialScalerDescriptor* desc = [MTLFXSpatialScalerDescriptor new];
    desc.colorTextureFormat = in.pixelFormat;
    desc.outputTextureFormat = out.pixelFormat;
    desc.inputWidth = in.width;
    desc.inputHeight = in.height;
    desc.outputWidth = out.width;
    desc.outputHeight = out.height;
    desc.colorProcessingMode = MTLFXSpatialScalerColorProcessingModePerceptual;  // the picture as shown, in its gamma
    s.scaler = [desc newSpatialScalerWithDevice:in.device];
    if (!s.scaler) return fail("its spatial scaler could not be made for these sizes and formats");
    if ((in.usage & s.scaler.colorTextureUsage) != s.scaler.colorTextureUsage ||
        (out.usage & s.scaler.outputTextureUsage) != s.scaler.outputTextureUsage)
      return fail("the picture or the scaled image lacks a use MetalFX needs");
    s.input[0] = in.width, s.input[1] = in.height, s.output[0] = out.width, s.output[1] = out.height;
    s.color_format = in.pixelFormat, s.output_format = out.pixelFormat;
    REXLOG_INFO("[native_x_renderer] MetalFX: spatial scaler for {}x{} into {}x{} (Metal formats {} to {})", in.width,
                in.height, out.width, out.height, int(in.pixelFormat), int(out.pixelFormat));
  }

  // The states MetalFX leaves them in, as DiligentCore will next see them; then the frame's work so far submitted, so
  // the scale's command buffer comes after it on the queue.
  StateTransitionDesc barriers[] = {
      {color, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_SHADER_RESOURCE, STATE_TRANSITION_FLAG_UPDATE_STATE},
      {output, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_UNORDERED_ACCESS, STATE_TRANSITION_FLAG_UPDATE_STATE}};
  context->TransitionResourceStates(2, barriers);
  context->Flush();
  // The queue held while the scale is committed: nothing else is submitted between the frame's work and it.
  bool committed = false;
  RefCntAutoPtr<ICommandQueueVk> queue(context->LockCommandQueue(), IID_CommandQueueVk);
  if (queue) {
    VkExportMetalCommandQueueInfoEXT info{VK_STRUCTURE_TYPE_EXPORT_METAL_COMMAND_QUEUE_INFO_EXT};
    info.queue = queue->GetVkQueue();
    VkExportMetalObjectsInfoEXT objects{VK_STRUCTURE_TYPE_EXPORT_METAL_OBJECTS_INFO_EXT, &info};
    s.export_objects(vk_device, &objects);
    if (info.mtlCommandQueue) {
      id<MTLCommandBuffer> commands = [info.mtlCommandQueue commandBuffer];
      commands.label = @"NativeXRenderer MetalFX";
      s.scaler.colorTexture = in;
      s.scaler.outputTexture = out;
      s.scaler.inputContentWidth = width;
      s.scaler.inputContentHeight = height;
      [s.scaler encodeToCommandBuffer:commands];
      [commands commit];
      committed = true;
    }
  }
  queue.Release();
  context->UnlockCommandQueue();
  return committed || fail("no Metal command queue behind the Vulkan queue");
}

}  // namespace native_x_renderer

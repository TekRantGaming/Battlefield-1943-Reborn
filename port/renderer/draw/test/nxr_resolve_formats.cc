// The reference of the host formats of the resolve registry (task T-0041): NativeXRenderer's HostTextureFormat
// through DiligentCore's TexFormatToVkFormat, with DiligentCore's own GraphicsTypes.h. Built only by run.py: it
// includes files run.py takes from local/reborn into the ignored build folder (never committed):
//   nxr_host_texture_format.inc  HostTextureFormat (targets.cpp)
//   diligent_tex_format_vk.inc   DiligentCore's TexFormatToVkFormatMapper and TexFormatToVkFormat
//                                (VulkanTypeConversions.cpp, with NativeXRenderer's patches as the tree has them)
// A .cc file and not a .cpp, because the compile check cannot reach that folder.
#include "reference_resolved_textures.h"

#include <rex/graphics/xenos.h>
#include <vulkan/vulkan_core.h>

#include "GraphicsTypes.h"

#define VERIFY_EXPR(...) ((void)0)
#ifndef _countof
#define _countof(a) (sizeof(a) / sizeof((a)[0]))
#endif
namespace Diligent {
#include "diligent_tex_format_vk.inc"
}  // namespace Diligent

namespace nxr_formats {
using namespace Diligent;
namespace xenos = rex::graphics::xenos;
#include "nxr_host_texture_format.inc"
}  // namespace nxr_formats

namespace ref_resolved {
uint32_t host_vk_format(uint32_t format) {
  const Diligent::TEXTURE_FORMAT f = nxr_formats::HostTextureFormat(format);
  return f == Diligent::TEX_FORMAT_UNKNOWN ? uint32_t(VK_FORMAT_UNDEFINED) : uint32_t(Diligent::TexFormatToVkFormat(f));
}
}  // namespace ref_resolved

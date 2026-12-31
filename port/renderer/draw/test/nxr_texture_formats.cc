// The reference side of the test of the texture host formats (task T-0041). Built only by run.py: it includes files
// run.py takes from the trees in local/ into the ignored build folder (never committed):
//   nxr_host_format_helpers.inc  the swizzle names guest_textures.cpp uses and its SwapRedBlue
//   nxr_host_format_struct.inc   GuestTextures::HostFormat (guest_textures.h)
//   nxr_host_formats.inc         GuestTextures::kHostFormats and GetHostFormat (guest_textures.cpp). The one change:
//                                GetHostFormat's head takes the member block_compression_ as an argument of the same
//                                name, so that it runs without an object of the class. Its body is as it is.
//   diligent_tex_format_vk.inc   DiligentCore's TexFormatToVkFormatMapper and TexFormatToVkFormat
//                                (VulkanTypeConversions.cpp, with NativeXRenderer's patches as the tree has them)
//   sdk_guest_to_host_swizzle.inc the SDK's TextureCache::GuestToHostSwizzle (cache.cpp)
//   nxr_create_texture.inc       GuestTextures::CreateTexture (guest_textures.cpp) from its first line to its call of
//                                the device, which is replaced by keeping the TextureDesc. Its GetHostFormat(key) takes
//                                block_compression_ as above, and its return nullptr is a return false.
//   diligent_image_ci.inc        the part of DiligentCore's TextureDescToVkImageCreateInfo (TextureVkImpl.cpp) that
//                                fills the type, flags, format, size, levels and layers. Its stand ins below: the
//                                format attributes' IsTypeless, 2D views of 3D textures supported, and the default
//                                shader resource view format of the typeless formats (GraphicsAccessories.cpp's table).
// SwizzleSigns is the SDK's texture_util.cpp, linked. A .cc file and not a .cpp, because the compile check cannot
// reach that folder.
#include "reference_texture_formats.h"

#include <cstring>

#include <rex/graphics/pipeline/texture/cache.h>
#include <rex/graphics/pipeline/texture/info.h>
#include <rex/graphics/pipeline/texture/util.h>
#include <rex/graphics/xenos.h>
#include <vulkan/vulkan_core.h>

#include "GraphicsTypes.h"
#include "Texture.h"

namespace rex {
// The SDK declares it in math.h and defines it in a file the test does not build.
uint8_t lzcnt(uint32_t v) { return v ? uint8_t(__builtin_clz(v)) : 32; }
}  // namespace rex

namespace rex::graphics {
#include "sdk_guest_to_host_swizzle.inc"
}  // namespace rex::graphics

#define VERIFY_EXPR(...) ((void)0)
#ifndef _countof
#define _countof(a) (sizeof(a) / sizeof((a)[0]))
#endif
namespace Diligent {
#include "diligent_tex_format_vk.inc"
}  // namespace Diligent

namespace Diligent {
namespace {
// The typeless formats NativeXRenderer makes (CreateTexture's switch).
bool BfIsTypeless(TEXTURE_FORMAT format) {
  switch (format) {
    case TEX_FORMAT_R8_TYPELESS:
    case TEX_FORMAT_RG8_TYPELESS:
    case TEX_FORMAT_RGBA8_TYPELESS:
    case TEX_FORMAT_R16_TYPELESS:
    case TEX_FORMAT_RG16_TYPELESS:
    case TEX_FORMAT_RGBA16_TYPELESS:
      return true;
    default:
      return false;
  }
}
// GraphicsAccessories.cpp's shader resource view format of those (INIT_TEX_VIEW_FORMAT_INFO), else the format.
TEXTURE_FORMAT GetDefaultTextureViewFormat(const TextureDesc& Desc, TEXTURE_VIEW_TYPE) {
  switch (Desc.Format) {
    case TEX_FORMAT_R8_TYPELESS: return TEX_FORMAT_R8_UNORM;
    case TEX_FORMAT_RG8_TYPELESS: return TEX_FORMAT_RG8_UNORM;
    case TEX_FORMAT_RGBA8_TYPELESS: return TEX_FORMAT_RGBA8_UNORM;
    case TEX_FORMAT_R16_TYPELESS: return TEX_FORMAT_R16_FLOAT;
    case TEX_FORMAT_RG16_TYPELESS: return TEX_FORMAT_RG16_FLOAT;
    case TEX_FORMAT_RGBA16_TYPELESS: return TEX_FORMAT_RGBA16_FLOAT;
    default: return Desc.Format;
  }
}
}  // namespace

VkImageCreateInfo BfImageCreateInfo(const TextureDesc& Desc) {
  const struct {
    bool IsTypeless;
  } FmtAttribs{BfIsTypeless(Desc.Format)};
  const bool ImageView2DSupported = true;
#define LOG_ERROR_AND_THROW(...) return {}
#include "diligent_image_ci.inc"
#undef LOG_ERROR_AND_THROW
  return ImageCI;
}
}  // namespace Diligent

namespace native_x_renderer {

using namespace Diligent;
namespace rg = rex::graphics;
namespace xenos = rex::graphics::xenos;
namespace texture_util = rex::graphics::texture_util;

namespace {
#include "nxr_host_format_helpers.inc"
}  // namespace

// Only for its types and the table: never made.
class GuestTextures : public rg::TextureCache {
 public:
#include "nxr_host_format_struct.inc"
  static const HostFormat kHostFormats[64];
  static const HostFormat& GetHostFormat(TextureKey key, bool block_compression_);

  static ref::HostFormat Probe(uint32_t format, uint32_t width, uint32_t height, bool block_compression) {
    TextureKey key;
    key.format = xenos::TextureFormat(format);
    key.width_minus_1 = width - 1;
    key.height_minus_1 = height - 1;
    const HostFormat& host = GetHostFormat(key, block_compression);
    ref::HostFormat out;
    out.format = uint32_t(TexFormatToVkFormat(host.format));
    out.load = int32_t(host.load_shader);
    out.block_compressed = host.block_compressed;
    out.swizzle = host.swizzle;
    out.signed_format = uint32_t(TexFormatToVkFormat(host.signed_format));
    return out;
  }

  // CreateTexture up to its call of the device: the TextureDesc it makes, or false.
  static bool CreateTextureDesc(TextureKey key, bool block_compression_, TextureDesc& out) {
    struct {
      uint64_t unsupported = 0;
    } stats_;
    struct {
      bool pso = true;  // GUESS: every load shader NativeXRenderer names has its pipeline
    } load_pipelines_[kLoadShaderCount];
#include "nxr_create_texture.inc"
  }

  static ref::ImageDesc Image(uint32_t format, uint32_t dimension, uint32_t width, uint32_t height, uint32_t depth,
                              uint32_t mip_max_level, bool block_compression) {
    TextureKey key;
    key.format = xenos::TextureFormat(format);
    key.dimension = xenos::DataDimension(dimension);
    key.width_minus_1 = width - 1;
    key.height_minus_1 = height - 1;
    key.depth_or_array_size_minus_1 = depth - 1;
    key.mip_max_level = mip_max_level;
    ref::ImageDesc out{};
    TextureDesc desc;
    out.ok = CreateTextureDesc(key, block_compression, desc);
    if (!out.ok) return out;
    const VkImageCreateInfo ci = BfImageCreateInfo(desc);
    out.type = ci.imageType;
    out.flags = ci.flags;
    out.format = ci.format;
    out.width = ci.extent.width;
    out.height = ci.extent.height;
    out.depth = ci.extent.depth;
    out.mips = ci.mipLevels;
    out.layers = ci.arrayLayers;
    // HostTexture: the default view of the texture's dimension; with a typeless format the unsigned view of the host
    // format is the one bound, and the signed view has the signed format.
    out.view_type = desc.Type == RESOURCE_DIM_TEX_3D     ? VK_IMAGE_VIEW_TYPE_3D
                    : desc.Type == RESOURCE_DIM_TEX_CUBE ? VK_IMAGE_VIEW_TYPE_CUBE
                                                         : VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    const HostFormat& host = GetHostFormat(key, block_compression);
    const bool typeless = desc.Format != host.format;
    out.view_format = TexFormatToVkFormat(typeless ? host.format : desc.Format);
    out.signed_view_format = typeless ? TexFormatToVkFormat(host.signed_format) : VK_FORMAT_UNDEFINED;
    return out;
  }

  static int32_t LoadIndex(const char* name) {
#define BF_LOAD(n) {#n, int32_t(kLoadShaderIndex##n)}
    static const struct {
      const char* name;
      int32_t index;
    } kNames[] = {
        BF_LOAD(8bpb), BF_LOAD(16bpb), BF_LOAD(32bpb), BF_LOAD(64bpb), BF_LOAD(128bpb), BF_LOAD(R5G5B5A1ToB5G5R5A1),
        BF_LOAD(R5G6B5ToB5G6R5), BF_LOAD(R5G6B5ToRGBA8), BF_LOAD(R5G5B6ToB5G6R5WithRBGASwizzle), BF_LOAD(RGBA4ToBGRA4),
        BF_LOAD(RGBA4ToARGB4), BF_LOAD(RGBA4ToRGBA8), BF_LOAD(GBGR8ToGRGB8), BF_LOAD(GBGR8ToRGB8), BF_LOAD(BGRG8ToRGBG8),
        BF_LOAD(BGRG8ToRGB8), BF_LOAD(R10G11B11ToRGBA16), BF_LOAD(R10G11B11ToRGBA16SNorm), BF_LOAD(R11G11B10ToRGBA16),
        BF_LOAD(R11G11B10ToRGBA16SNorm), BF_LOAD(R16UNormToFloat), BF_LOAD(R16SNormToFloat), BF_LOAD(RG16UNormToFloat),
        BF_LOAD(RG16SNormToFloat), BF_LOAD(RGBA16UNormToFloat), BF_LOAD(RGBA16SNormToFloat), BF_LOAD(DXT1ToRGBA8),
        BF_LOAD(DXT3ToRGBA8), BF_LOAD(DXT5ToRGBA8), BF_LOAD(DXNToRG8), BF_LOAD(DXT3A), BF_LOAD(DXT3AAs1111ToBGRA4),
        BF_LOAD(DXT3AAs1111ToARGB4), BF_LOAD(DXT5AToR8), BF_LOAD(CTX1), BF_LOAD(DepthUnorm), BF_LOAD(DepthFloat),
        BF_LOAD(Unknown),
    };
#undef BF_LOAD
    for (const auto& n : kNames) {
      if (!std::strcmp(n.name, name)) return n.index;
    }
    return -1;
  }
};

#include "nxr_host_formats.inc"

}  // namespace native_x_renderer

namespace ref {

HostFormat host_format(uint32_t format, uint32_t width, uint32_t height, bool block_compression) {
  return native_x_renderer::GuestTextures::Probe(format, width, height, block_compression);
}

int32_t load_index(const char* name) { return native_x_renderer::GuestTextures::LoadIndex(name); }

uint32_t guest_to_host_swizzle(uint32_t guest_swizzle, uint32_t host_format_swizzle) {
  return rex::graphics::TextureCache::GuestToHostSwizzle(guest_swizzle, host_format_swizzle);
}

ImageDesc image_desc(uint32_t format, uint32_t dimension, uint32_t width, uint32_t height, uint32_t depth_or_array_size,
                     uint32_t mip_max_level, bool block_compression) {
  return native_x_renderer::GuestTextures::Image(format, dimension, width, height, depth_or_array_size, mip_max_level,
                                                 block_compression);
}

uint8_t swizzle_signs(const uint32_t fetch[6]) {
  rex::graphics::xenos::xe_gpu_texture_fetch_t f;
  std::memcpy(&f, fetch, sizeof(f));
  return rex::graphics::texture_util::SwizzleSigns(f);
}

}  // namespace ref

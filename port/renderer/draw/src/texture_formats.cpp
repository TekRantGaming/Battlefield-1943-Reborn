// The host formats of the guest textures and the swizzles (task T-0041). texture_formats.h says where the rules
// come from.
#include "texture_formats.h"

namespace bf::render::draw {

namespace {

// Swizzle components: red, green, blue, alpha, then the constants 0 and 1.
enum : uint32_t { R = 0, G = 1, B = 2, A = 3 };
constexpr uint32_t swizzle(uint32_t x, uint32_t y, uint32_t z, uint32_t w) { return x | y << 3 | z << 6 | w << 9; }
constexpr uint32_t kRRRR = swizzle(R, R, R, R);
constexpr uint32_t kRGGG = swizzle(R, G, G, G);
constexpr uint32_t kRGBB = swizzle(R, G, B, B);
constexpr uint32_t kRGBA = swizzle(R, G, B, A);
// NativeXRenderer's SwapRedBlue of RGBA and of RBGG: formats whose Vulkan format holds red and blue the other way
// round to the format the load writes.
constexpr uint32_t kBGRA = swizzle(B, G, R, A);
constexpr uint32_t kBRGG = swizzle(B, R, G, G);

using L = TextureLoad;
constexpr VkFormat kNone = VK_FORMAT_UNDEFINED;

// Indexed by the format. VERIFIED against NativeXRenderer's kHostFormats through DiligentCore's TexFormatToVkFormat by
// test_texture_formats.
const TextureHostFormat kHostFormats[64] = {
    {kNone, L::kUnknown, false, kRRRR},                                                          // k_1_REVERSE
    {kNone, L::kUnknown, false, kRRRR},                                                          // k_1
    {VK_FORMAT_R8_UNORM, L::k8bpb, false, kRRRR, VK_FORMAT_R8_SNORM},                            // k_8
    {VK_FORMAT_A1R5G5B5_UNORM_PACK16, L::kR5G5B5A1ToB5G5R5A1, false, kRGBA},                     // k_1_5_5_5
    {VK_FORMAT_R8G8B8A8_UNORM, L::kR5G6B5ToRGBA8, false, kRGBB},                                 // k_5_6_5
    {VK_FORMAT_B5G6R5_UNORM_PACK16, L::kR5G5B6ToB5G6R5WithRBGASwizzle, false, kBRGG},            // k_6_5_5
    {VK_FORMAT_R8G8B8A8_UNORM, L::k32bpb, false, kRGBA, VK_FORMAT_R8G8B8A8_SNORM},               // k_8_8_8_8
    {VK_FORMAT_A2R10G10B10_UNORM_PACK32, L::k32bpb, false, kBGRA},                               // k_2_10_10_10
    {VK_FORMAT_R8_UNORM, L::k8bpb, false, kRRRR, VK_FORMAT_R8_SNORM},                            // k_8_A
    {kNone, L::kUnknown, false, kRRRR},                                                          // k_8_B
    {VK_FORMAT_R8G8_UNORM, L::k16bpb, false, kRGGG, VK_FORMAT_R8G8_SNORM},                       // k_8_8
    {VK_FORMAT_R8G8B8A8_UNORM, L::kGBGR8ToRGB8, false, kRGBB},                                   // k_Cr_Y1_Cb_Y0_REP
    {VK_FORMAT_R8G8B8A8_UNORM, L::kBGRG8ToRGB8, false, kRGBB},                                   // k_Y1_Cr_Y0_Cb_REP
    {kNone, L::kUnknown, false, kRGGG},                                                          // k_16_16_EDRAM
    {kNone, L::kUnknown, false, kRGBA},                                                          // k_8_8_8_8_A
    {VK_FORMAT_R8G8B8A8_UNORM, L::kRGBA4ToRGBA8, false, kRGBA},                                  // k_4_4_4_4
    {VK_FORMAT_R16G16B16A16_UNORM, L::kR11G11B10ToRGBA16, false, kRGBB},                         // k_10_11_11
    {VK_FORMAT_R16G16B16A16_UNORM, L::kR10G11B11ToRGBA16, false, kRGBB},                         // k_11_11_10
    {VK_FORMAT_BC1_RGBA_UNORM_BLOCK, L::k64bpb, true, kRGBA},                                    // k_DXT1
    {VK_FORMAT_BC2_UNORM_BLOCK, L::k128bpb, true, kRGBA},                                        // k_DXT2_3
    {VK_FORMAT_BC3_UNORM_BLOCK, L::k128bpb, true, kRGBA},                                        // k_DXT4_5
    {kNone, L::kUnknown, false, kRGBA},                                                          // k_16_16_16_16_EDRAM
    {VK_FORMAT_R32_SFLOAT, L::kDepthUnorm, false, kRRRR},                                        // k_24_8
    {VK_FORMAT_R32_SFLOAT, L::kDepthFloat, false, kRRRR},                                        // k_24_8_FLOAT
    {VK_FORMAT_R16_UNORM, L::k16bpb, false, kRRRR, VK_FORMAT_R16_SNORM},                         // k_16
    {VK_FORMAT_R16G16_UNORM, L::k32bpb, false, kRGGG, VK_FORMAT_R16G16_SNORM},                   // k_16_16
    {VK_FORMAT_R16G16B16A16_UNORM, L::k64bpb, false, kRGBA, VK_FORMAT_R16G16B16A16_SNORM},       // k_16_16_16_16
    {VK_FORMAT_R16_SFLOAT, L::k16bpb, false, kRRRR},                                             // k_16_EXPAND
    {VK_FORMAT_R16G16_SFLOAT, L::k32bpb, false, kRGGG},                                          // k_16_16_EXPAND
    {VK_FORMAT_R16G16B16A16_SFLOAT, L::k64bpb, false, kRGBA},                                    // k_16_16_16_16_EXPAND
    {VK_FORMAT_R16_SFLOAT, L::k16bpb, false, kRRRR},                                             // k_16_FLOAT
    {VK_FORMAT_R16G16_SFLOAT, L::k32bpb, false, kRGGG},                                          // k_16_16_FLOAT
    {VK_FORMAT_R16G16B16A16_SFLOAT, L::k64bpb, false, kRGBA},                                    // k_16_16_16_16_FLOAT
    {kNone, L::kUnknown, false, kRRRR},                                                          // k_32
    {kNone, L::kUnknown, false, kRGGG},                                                          // k_32_32
    {kNone, L::kUnknown, false, kRGBA},                                                          // k_32_32_32_32
    {VK_FORMAT_R32_SFLOAT, L::k32bpb, false, kRRRR},                                             // k_32_FLOAT
    {VK_FORMAT_R32G32_SFLOAT, L::k64bpb, false, kRGGG},                                          // k_32_32_FLOAT
    {VK_FORMAT_R32G32B32A32_SFLOAT, L::k128bpb, false, kRGBA},                                   // k_32_32_32_32_FLOAT
    {kNone, L::kUnknown, false, kRRRR},                                                          // k_32_AS_8
    {kNone, L::kUnknown, false, kRGGG},                                                          // k_32_AS_8_8
    {kNone, L::kUnknown, false, kRRRR},                                                          // k_16_MPEG
    {kNone, L::kUnknown, false, kRGGG},                                                          // k_16_16_MPEG
    {kNone, L::kUnknown, false, kRRRR},                                                          // k_8_INTERLACED
    {kNone, L::kUnknown, false, kRRRR},                                                          // k_32_AS_8_INTERLACED
    {kNone, L::kUnknown, false, kRGGG},                                                          // k_32_AS_8_8_INTERLACED
    {kNone, L::kUnknown, false, kRRRR},                                                          // k_16_INTERLACED
    {kNone, L::kUnknown, false, kRRRR},                                                          // k_16_MPEG_INTERLACED
    {kNone, L::kUnknown, false, kRGGG},                                                          // k_16_16_MPEG_INTERLACED
    {VK_FORMAT_BC5_UNORM_BLOCK, L::k128bpb, true, kRGGG},                                        // k_DXN
    {VK_FORMAT_R8G8B8A8_UNORM, L::k32bpb, false, kRGBA, VK_FORMAT_R8G8B8A8_SNORM},               // k_8_8_8_8_AS_16_16_16_16
    {VK_FORMAT_BC1_RGBA_UNORM_BLOCK, L::k64bpb, true, kRGBA},                                    // k_DXT1_AS_16_16_16_16
    {VK_FORMAT_BC2_UNORM_BLOCK, L::k128bpb, true, kRGBA},                                        // k_DXT2_3_AS_16_16_16_16
    {VK_FORMAT_BC3_UNORM_BLOCK, L::k128bpb, true, kRGBA},                                        // k_DXT4_5_AS_16_16_16_16
    {VK_FORMAT_A2R10G10B10_UNORM_PACK32, L::k32bpb, false, kBGRA},                               // k_2_10_10_10_AS_16_16_16_16
    {VK_FORMAT_R16G16B16A16_UNORM, L::kR11G11B10ToRGBA16, false, kRGBB},                         // k_10_11_11_AS_16_16_16_16
    {VK_FORMAT_R16G16B16A16_UNORM, L::kR10G11B11ToRGBA16, false, kRGBB},                         // k_11_11_10_AS_16_16_16_16
    {kNone, L::kUnknown, false, kRGBB},                                                          // k_32_32_32_FLOAT
    {VK_FORMAT_R8_UNORM, L::kDXT3A, false, kRRRR},                                               // k_DXT3A
    {VK_FORMAT_BC4_UNORM_BLOCK, L::k64bpb, true, kRRRR},                                         // k_DXT5A
    {VK_FORMAT_R8G8_UNORM, L::kCTX1, false, kRGGG},                                              // k_CTX1
    {kNone, L::kUnknown, false, kRGBA},                                                          // k_DXT3A_AS_1_1_1_1
    {kNone, L::kUnknown, false, kRGBA},                                                          // k_8_8_8_8_GAMMA_EDRAM
    {kNone, L::kUnknown, false, kRGBA},                                                          // k_2_10_10_10_FLOAT_EDRAM
};

// The decompressed forms (GetHostFormat).
const TextureHostFormat kDXT1{VK_FORMAT_R8G8B8A8_UNORM, L::kDXT1ToRGBA8, false, kRGBA};
const TextureHostFormat kDXT2_3{VK_FORMAT_R8G8B8A8_UNORM, L::kDXT3ToRGBA8, false, kRGBA};
const TextureHostFormat kDXT4_5{VK_FORMAT_R8G8B8A8_UNORM, L::kDXT5ToRGBA8, false, kRGBA};
const TextureHostFormat kDXN{VK_FORMAT_R8G8_UNORM, L::kDXNToRG8, false, kRGGG};
const TextureHostFormat kDXT5A{VK_FORMAT_R8_UNORM, L::kDXT5AToR8, false, kRRRR};

}  // namespace

const char* texture_load_name(TextureLoad load) {
  switch (load) {
    case L::kUnknown: return "Unknown";
    case L::k8bpb: return "8bpb";
    case L::k16bpb: return "16bpb";
    case L::k32bpb: return "32bpb";
    case L::k64bpb: return "64bpb";
    case L::k128bpb: return "128bpb";
    case L::kR5G5B5A1ToB5G5R5A1: return "R5G5B5A1ToB5G5R5A1";
    case L::kR5G6B5ToRGBA8: return "R5G6B5ToRGBA8";
    case L::kR5G5B6ToB5G6R5WithRBGASwizzle: return "R5G5B6ToB5G6R5WithRBGASwizzle";
    case L::kRGBA4ToRGBA8: return "RGBA4ToRGBA8";
    case L::kGBGR8ToRGB8: return "GBGR8ToRGB8";
    case L::kBGRG8ToRGB8: return "BGRG8ToRGB8";
    case L::kR10G11B11ToRGBA16: return "R10G11B11ToRGBA16";
    case L::kR11G11B10ToRGBA16: return "R11G11B10ToRGBA16";
    case L::kDXT1ToRGBA8: return "DXT1ToRGBA8";
    case L::kDXT3ToRGBA8: return "DXT3ToRGBA8";
    case L::kDXT5ToRGBA8: return "DXT5ToRGBA8";
    case L::kDXNToRG8: return "DXNToRG8";
    case L::kDXT3A: return "DXT3A";
    case L::kDXT5AToR8: return "DXT5AToR8";
    case L::kCTX1: return "CTX1";
    case L::kDepthUnorm: return "DepthUnorm";
    case L::kDepthFloat: return "DepthFloat";
  }
  return "?";
}

const TextureHostFormat& texture_host_format(uint32_t format, uint32_t width, uint32_t height, bool block_compression) {
  const TextureHostFormat& host = kHostFormats[format & 63];
  if (!host.block_compressed) return host;
  // Every block compressed format of the table has 4x4 blocks.
  if (block_compression && !(width & 3) && !(height & 3)) return host;
  switch (format & 63) {
    case 18:  // k_DXT1
    case 51:  // k_DXT1_AS_16_16_16_16
      return kDXT1;
    case 19:  // k_DXT2_3
    case 52:  // k_DXT2_3_AS_16_16_16_16
      return kDXT2_3;
    case 20:  // k_DXT4_5
    case 53:  // k_DXT4_5_AS_16_16_16_16
      return kDXT4_5;
    case 49:  // k_DXN
      return kDXN;
    case 59:  // k_DXT5A
      return kDXT5A;
    default:
      return host;
  }
}

uint32_t guest_to_host_swizzle(uint32_t guest_swizzle, uint32_t host_format_swizzle) {
  uint32_t host = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t component = (guest_swizzle >> (3 * i)) & 7;
    // 4 and 5 are the constants 0 and 1; 6 and 7 become 4 and 5.
    const uint32_t out = component >= 4 ? component & 5 : (host_format_swizzle >> (3 * component)) & 7;
    host |= out << (3 * i);
  }
  return host;
}

uint8_t swizzle_signs(const uint32_t fetch[6]) {
  // The signs of the four data components are dword 0 bits 2 to 9; the swizzle is dword 3 bits 1 to 12.
  const uint32_t signs_word = fetch[0], swizzle_word = (fetch[3] >> 1) & 0xFFF;
  enum : uint32_t { kSigned = 1 };  // xenos::TextureSign::kSigned
  uint8_t signs = 0;
  bool any_not_signed = false, any_signed = false;
  uint8_t constant_mask = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t component = (swizzle_word >> (i * 3)) & 7;
    if (component & 4) {
      constant_mask |= uint8_t(1u << (i * 2));
    } else {
      const uint32_t sign = (signs_word >> (2 + component * 2)) & 3;
      signs |= uint8_t(sign << (i * 2));
      if (sign == kSigned) any_signed = true;
      else any_not_signed = true;
    }
  }
  uint32_t constants_sign = 0;
  if (constant_mask == 0b01010101) {
    // Only constants: signed when all four data components are signed.
    if (((signs_word >> 2) & 0xFF) == kSigned * 0b01010101) constants_sign = kSigned;
  } else if (any_signed && !any_not_signed) {
    constants_sign = kSigned;
  }
  signs |= uint8_t(constants_sign * constant_mask);
  return signs;
}

}  // namespace bf::render::draw

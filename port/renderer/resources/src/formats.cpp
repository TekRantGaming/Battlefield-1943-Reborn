// The Xenos texture format table (task T-0042). See formats.h.
#include "formats.h"

namespace bf::resources {

namespace {

constexpr LoadKind N = LoadKind::kNone;
constexpr LoadKind C = LoadKind::kCopy;
constexpr LoadKind V = LoadKind::kConvert;

struct Row {
  const char* name;
  FormatInfo info;
};

// Block width, block height, bits per texel, load kind. The order is the format number.
constexpr Row kRows[64] = {
    {"k_1_REVERSE", {1, 1, 1, N}},
    {"k_1", {1, 1, 1, N}},
    {"k_8", {1, 1, 8, C}},
    {"k_1_5_5_5", {1, 1, 16, V}},
    {"k_5_6_5", {1, 1, 16, V}},
    {"k_6_5_5", {1, 1, 16, V}},
    {"k_8_8_8_8", {1, 1, 32, C}},
    {"k_2_10_10_10", {1, 1, 32, C}},
    {"k_8_A", {1, 1, 8, C}},
    {"k_8_B", {1, 1, 8, N}},
    {"k_8_8", {1, 1, 16, C}},
    {"k_Cr_Y1_Cb_Y0_REP", {2, 1, 16, V}},
    {"k_Y1_Cr_Y0_Cb_REP", {2, 1, 16, V}},
    {"k_16_16_EDRAM", {1, 1, 32, N}},
    {"k_8_8_8_8_A", {1, 1, 32, N}},
    {"k_4_4_4_4", {1, 1, 16, V}},
    {"k_10_11_11", {1, 1, 32, V}},
    {"k_11_11_10", {1, 1, 32, V}},
    {"k_DXT1", {4, 4, 4, C}},
    {"k_DXT2_3", {4, 4, 8, C}},
    {"k_DXT4_5", {4, 4, 8, C}},
    {"k_16_16_16_16_EDRAM", {1, 1, 64, N}},
    {"k_24_8", {1, 1, 32, V}},
    {"k_24_8_FLOAT", {1, 1, 32, V}},
    {"k_16", {1, 1, 16, C}},
    {"k_16_16", {1, 1, 32, C}},
    {"k_16_16_16_16", {1, 1, 64, C}},
    {"k_16_EXPAND", {1, 1, 16, C}},
    {"k_16_16_EXPAND", {1, 1, 32, C}},
    {"k_16_16_16_16_EXPAND", {1, 1, 64, C}},
    {"k_16_FLOAT", {1, 1, 16, C}},
    {"k_16_16_FLOAT", {1, 1, 32, C}},
    {"k_16_16_16_16_FLOAT", {1, 1, 64, C}},
    {"k_32", {1, 1, 32, N}},
    {"k_32_32", {1, 1, 64, N}},
    {"k_32_32_32_32", {1, 1, 128, N}},
    {"k_32_FLOAT", {1, 1, 32, C}},
    {"k_32_32_FLOAT", {1, 1, 64, C}},
    {"k_32_32_32_32_FLOAT", {1, 1, 128, C}},
    {"k_32_AS_8", {4, 1, 8, N}},
    {"k_32_AS_8_8", {2, 1, 16, N}},
    {"k_16_MPEG", {1, 1, 16, N}},
    {"k_16_16_MPEG", {1, 1, 32, N}},
    {"k_8_INTERLACED", {1, 1, 8, N}},
    {"k_32_AS_8_INTERLACED", {4, 1, 8, N}},
    {"k_32_AS_8_8_INTERLACED", {1, 1, 16, N}},
    {"k_16_INTERLACED", {1, 1, 16, N}},
    {"k_16_MPEG_INTERLACED", {1, 1, 16, N}},
    {"k_16_16_MPEG_INTERLACED", {1, 1, 32, N}},
    {"k_DXN", {4, 4, 8, C}},
    {"k_8_8_8_8_AS_16_16_16_16", {1, 1, 32, C}},
    {"k_DXT1_AS_16_16_16_16", {4, 4, 4, C}},
    {"k_DXT2_3_AS_16_16_16_16", {4, 4, 8, C}},
    {"k_DXT4_5_AS_16_16_16_16", {4, 4, 8, C}},
    {"k_2_10_10_10_AS_16_16_16_16", {1, 1, 32, C}},
    {"k_10_11_11_AS_16_16_16_16", {1, 1, 32, V}},
    {"k_11_11_10_AS_16_16_16_16", {1, 1, 32, V}},
    {"k_32_32_32_FLOAT", {1, 1, 96, N}},
    {"k_DXT3A", {4, 4, 4, V}},
    {"k_DXT5A", {4, 4, 4, C}},
    {"k_CTX1", {4, 4, 4, V}},
    {"k_DXT3A_AS_1_1_1_1", {4, 4, 4, N}},
    {"k_8_8_8_8_GAMMA_EDRAM", {1, 1, 32, N}},
    {"k_2_10_10_10_FLOAT_EDRAM", {1, 1, 32, N}},
};

}  // namespace

const FormatInfo& format_info(Format format) { return kRows[uint32_t(format) & 63].info; }

const char* format_name(Format format) { return kRows[uint32_t(format) & 63].name; }

Format base_format(Format format) {
  switch (format) {
    case Format::k_16_EXPAND:
      return Format::k_16_FLOAT;
    case Format::k_16_16_EXPAND:
      return Format::k_16_16_FLOAT;
    case Format::k_16_16_16_16_EXPAND:
      return Format::k_16_16_16_16_FLOAT;
    case Format::k_8_8_8_8_AS_16_16_16_16:
      return Format::k_8_8_8_8;
    case Format::k_DXT1_AS_16_16_16_16:
      return Format::k_DXT1;
    case Format::k_DXT2_3_AS_16_16_16_16:
      return Format::k_DXT2_3;
    case Format::k_DXT4_5_AS_16_16_16_16:
      return Format::k_DXT4_5;
    case Format::k_2_10_10_10_AS_16_16_16_16:
      return Format::k_2_10_10_10;
    case Format::k_10_11_11_AS_16_16_16_16:
      return Format::k_10_11_11;
    case Format::k_11_11_10_AS_16_16_16_16:
      return Format::k_11_11_10;
    case Format::k_8_8_8_8_GAMMA_EDRAM:
      return Format::k_8_8_8_8;
    default:
      return format;
  }
}

}  // namespace bf::resources

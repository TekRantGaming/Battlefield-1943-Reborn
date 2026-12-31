// The render state setters (task T-0040). Each one stores into the native state and sets the dirty bits that the
// original sets. The original bodies are src/d3d/c1079 to c1083. test/differential.py runs both on the same
// inputs.
#include "render_states.h"

namespace bf::device::render {
namespace {

using dirty::bit;

constexpr uint32_t kBlendEnable = 0x80000000u;
constexpr uint32_t kSeparateAlpha = 0x40000000u;
constexpr uint32_t kBlendOff = 0x00010001u;  // one and zero
constexpr double kByteScale = double(0x1.010102p-8f);  // the original's 1 / 255

template <uint32_t O>
void field(Context& c, Word<O>& word, uint32_t value, uint32_t shift, uint32_t mask, uint64_t bits) {
  c.put(word, insert(word.value, value << shift, mask));
  c.mark(bits);
}

// Four bits are cleared and the whole value is ored in: a value over 15 reaches the fields above.
void wrap(Context& c, uint32_t set, uint32_t value) {
  const uint32_t index = set >> 3, shift = 4 * (set & 7);
  auto& words = c.state.programs.wrapping;
  c.put(words, index, (words.value[index] & ~(0xFu << shift)) | (value << shift));
  c.mark(index ? bit(12) : bit(13));
}

// Separate alpha off: the alpha half is made from the color half.
uint32_t mirrored(uint32_t word) {
  uint32_t high = (word & 0x1010u) | ((word << 4) & 0x000FFFF0u);
  high = (high << 12) & 0xFFFF0000u;
  high &= ~0x00100000u;
  high &= ~0x10000000u;
  return high | (word & 0xFFFFu);
}

void apply_blend(Context& c, uint32_t word) {
  auto& b = c.state.blend;
  c.put(b.target0, word);
  for (uint32_t i = 0; i < 3; ++i) c.put(b.target, i, word);
  c.mark(dirty::kBlend);
}

void color_blend(Context& c, uint32_t value, uint32_t shift, uint32_t mask) {
  const uint32_t flags = c.state.options.packed.value;
  uint32_t word = insert(c.state.blend.packed.value, value << shift, mask);
  c.put(c.state.blend.packed, word);
  if (!(flags & kBlendEnable)) return;
  if (!(flags & kSeparateAlpha)) word = mirrored(word);
  apply_blend(c, word);
}

void alpha_blend(Context& c, uint32_t value, uint32_t shift, uint32_t mask) {
  const uint32_t flags = c.state.options.packed.value;
  const uint32_t word = insert(c.state.blend.packed.value, value << shift, mask);
  c.put(c.state.blend.packed, word);
  if ((flags & kBlendEnable) && (flags & kSeparateAlpha)) apply_blend(c, word);
}

void depth_field(Context& c, uint32_t value, uint32_t shift, uint32_t mask, bool early) {
  field(c, c.state.depth.control, value, shift, mask, dirty::kDepthControl | (early ? dirty::kEarlyDepth : 0));
}

void color_write(Context& c, uint32_t target, uint32_t value) {
  auto& t = c.state.targets;
  const uint32_t shift = 4 * target;
  const uint32_t used = t.surface.value[target] ? value : 0u;
  c.put(t.color_write, target, value);
  c.put(t.color_mask, insert(t.color_mask.value, used << shift, 0xFu << shift));
  c.mark(bit(37));
}

// The format of a target swaps between 2 and 10 and between 3 and 12 by the choice.
void format_choice(Context& c, uint32_t target, uint32_t value) {
  static constexpr uint32_t kBit[] = {56, 54, 53, 52};
  auto& t = c.state.targets;
  c.put(t.format_choice, target, value);
  if (!t.surface.value[target]) return;
  const uint32_t index = target ? target + 1 : 0;
  const uint32_t word = t.info.value[index];
  const uint32_t format = (word >> 16) & 0xF;
  if (format != 2 && format != 3 && format != 10 && format != 12) return;
  if (((word >> 19) & 1) == value) return;
  const uint32_t below = value - 1;
  const uint32_t low = ((format >> 1) - 3) & below;
  const uint32_t high = ((format + 3) << 17) & (~below << 16);
  c.put(t.info, index, insert(word, high | (low << 16), 0x000F0000));
  c.mark(bit(kBit[target]));
}

void guard_band(Context& c, uint32_t index, uint32_t value, uint32_t dirty_bit) {
  c.put(c.state.raster.guard_band, index, value);
  c.mark_misc(bit(dirty_bit));
}

// The size times a scale, cut to an integer. The register takes its low 16 bits.
uint32_t fixed16(uint32_t value, double scale) {
  return uint32_t(truncate32(fmuls(widen(value), scale))) & 0xFFFF;
}

}  // namespace

#define BF_SET(name, ...) \
  uint64_t name(Context& c, [[maybe_unused]] const Args& a) { \
    [[maybe_unused]] const uint32_t v = a.w(1); \
    __VA_ARGS__; \
    return 0; \
  }

BF_SET(CullMode, field(c, c.state.raster.control, v, 0, 7, dirty::kModeControl))
BF_SET(FillMode, field(c, c.state.raster.control, v, 3, 0x7F8, dirty::kModeControl))
BF_SET(MultiSampleAntiAlias, field(c, c.state.raster.control, v, 15, 0x8000, dirty::kModeControl))
BF_SET(PrimitiveResetEnable, field(c, c.state.raster.control, v, 21, 0x00200000, dirty::kModeControl))
BF_SET(AlphaTestEnable, field(c, c.state.blend.color_control, v, 3, 8, dirty::kColorControl | dirty::kShaderControl))
BF_SET(AlphaFunc, field(c, c.state.blend.color_control, v, 0, 7, dirty::kColorControl))
BF_SET(AlphaToMaskEnable, field(c, c.state.blend.color_control, v, 4, 0x10, dirty::kColorControl))
BF_SET(AlphaToMaskOffsets, field(c, c.state.blend.color_control, v, 24, 0xFF000000u, dirty::kColorControl))

BF_SET(BlendOp, color_blend(c, v, 5, 0xE0))
BF_SET(SrcBlend, color_blend(c, v, 0, 0x1F))
BF_SET(DestBlend, color_blend(c, v, 8, 0x1F00))
BF_SET(BlendOpAlpha, alpha_blend(c, v, 21, 0x00E00000))
BF_SET(SrcBlendAlpha, alpha_blend(c, v, 16, 0x001F0000))
BF_SET(DestBlendAlpha, alpha_blend(c, v, 24, 0x1F000000))

BF_SET(ZWriteEnable, depth_field(c, v, 2, 4, false))
BF_SET(ZFunc, depth_field(c, v, 4, 0x70, true))
BF_SET(TwoSidedStencil, depth_field(c, v, 7, 0x80, true))
BF_SET(StencilFunc, depth_field(c, v, 8, 0x700, false))
BF_SET(StencilFail, depth_field(c, v, 11, 0x3800, true))
BF_SET(StencilPass, depth_field(c, v, 14, 0x0001C000, false))
BF_SET(StencilZFail, depth_field(c, v, 17, 0x000E0000, true))
BF_SET(BackStencilFunc, depth_field(c, v, 20, 0x00700000, false))
BF_SET(BackStencilFail, depth_field(c, v, 23, 0x03800000, true))
BF_SET(BackStencilPass, depth_field(c, v, 26, 0x1C000000, false))
BF_SET(BackStencilZFail, depth_field(c, v, 29, 0xE0000000u, true))

BF_SET(StencilRef, field(c, c.state.depth.reference, v, 0, 0xFF, bit(28)))
BF_SET(StencilMask, field(c, c.state.depth.reference, v, 8, 0xFF00, bit(28)))
BF_SET(StencilWriteMask, field(c, c.state.depth.reference, v, 16, 0x00FF0000, bit(28)))
BF_SET(BackStencilRef, field(c, c.state.depth.reference_back, v, 0, 0xFF, bit(29)))
BF_SET(BackStencilMask, field(c, c.state.depth.reference_back, v, 8, 0xFF00, bit(29)))
BF_SET(BackStencilWriteMask, field(c, c.state.depth.reference_back, v, 16, 0x00FF0000, bit(29)))

BF_SET(EarlyDepthEnable, field(c, c.state.options.packed, v, 20, 0x00700000, dirty::kEarlyDepth))
BF_SET(EarlyStencilEnable, field(c, c.state.depth.early, v, 3, 8, dirty::kHiz))
BF_SET(EarlyStencilWriteEnable, field(c, c.state.depth.early, v, 2, 4, dirty::kHiz))
BF_SET(EarlyStencilFunc, field(c, c.state.depth.early, v, 5, 0x20, dirty::kHiz))
BF_SET(EarlyStencilRef, field(c, c.state.depth.early, v, 8, 0xFF00, dirty::kHiz))

BF_SET(ColorWriteEnable0, color_write(c, 0, v))
BF_SET(ColorWriteEnable1, color_write(c, 1, v))
BF_SET(ColorWriteEnable2, color_write(c, 2, v))
BF_SET(ColorWriteEnable3, color_write(c, 3, v))
BF_SET(TargetFormatChoice0, format_choice(c, 0, v))
BF_SET(TargetFormatChoice1, format_choice(c, 1, v))
BF_SET(TargetFormatChoice2, format_choice(c, 2, v))
BF_SET(TargetFormatChoice3, format_choice(c, 3, v))

BF_SET(Wrap0, wrap(c, 0, v))
BF_SET(Wrap1, wrap(c, 1, v))
BF_SET(Wrap2, wrap(c, 2, v))
BF_SET(Wrap3, wrap(c, 3, v))
BF_SET(Wrap4, wrap(c, 4, v))
BF_SET(Wrap5, wrap(c, 5, v))
BF_SET(Wrap6, wrap(c, 6, v))
BF_SET(Wrap7, wrap(c, 7, v))
BF_SET(Wrap8, wrap(c, 8, v))
BF_SET(Wrap9, wrap(c, 9, v))
BF_SET(Wrap10, wrap(c, 10, v))
BF_SET(Wrap11, wrap(c, 11, v))
BF_SET(Wrap12, wrap(c, 12, v))
BF_SET(Wrap13, wrap(c, 13, v))
BF_SET(Wrap14, wrap(c, 14, v))
BF_SET(Wrap15, wrap(c, 15, v))

BF_SET(GuardBandX, guard_band(c, 2, v, 32))
BF_SET(GuardBandY, guard_band(c, 0, v, 34))
BF_SET(DiscardBandX, guard_band(c, 3, v, 31))
BF_SET(DiscardBandY, guard_band(c, 1, v, 33))

BF_SET(PointSpriteEnable, c.put(c.state.raster.point_sprite, v))
BF_SET(PresentInterval, c.put(c.state.options.present_interval, v))
BF_SET(PresentImmediateThreshold,
       c.put(c.state.options.packed, insert(c.state.options.packed.value, v << 23, 0x3F800000)))

BF_SET(AlphaBlendEnable, {
  const uint32_t flags = (c.state.options.packed.value & ~kBlendEnable) | (v << 31);
  c.put(c.state.options.packed, flags);
  uint32_t word = c.state.blend.packed.value;
  if (!(flags & kSeparateAlpha)) word = mirrored(word);
  if (v == 0) word = kBlendOff;
  apply_blend(c, word);
})

BF_SET(SeparateAlphaBlendEnable, {
  const uint32_t flags = insert(c.state.options.packed.value, v << 30, kSeparateAlpha);
  c.put(c.state.options.packed, flags);
  uint32_t word = c.state.blend.packed.value;
  if (v == 0) word = mirrored(word);
  if (!(flags & kBlendEnable)) word = kBlendOff;
  apply_blend(c, word);
})

BF_SET(AlphaRef, {
  c.put(c.state.blend.alpha_reference, narrow(fmuls(double(float(v)), kByteScale)));
  c.mark(bit(27));
})

BF_SET(BlendFactor, {
  auto& factor = c.state.blend.factor;
  auto part = [&](uint32_t index, uint32_t shift) {
    c.put(factor, index, narrow(fmuls(double(float((v >> shift) & 0xFF)), kByteScale)));
  };
  part(0, 16);
  part(1, 8);
  part(2, 0);
  part(3, 24);
  c.mark(0x1E00000000ull);
})

BF_SET(LineSmooth, {
  auto& word = c.state.raster.line_control;
  c.put(word, insert(word.value, v << 10, 0x400));
  c.mark_misc(bit(37));
})

BF_SET(LineWidth, {
  auto& word = c.state.raster.line_width;
  c.put(word, insert(word.value, uint32_t(truncate64(fmuls(widen(v), 8.0))), 0xFFFF));
  c.mark_fetch(bit(52));
})

BF_SET(BufferedPresent, {
  const uint32_t word = c.state.options.creation.value;
  c.put(c.state.options.creation, v ? word | 1u : word & ~1u);
})

BF_SET(ZEnable, {
  c.put(c.state.depth.depth_enable, v);
  depth_field(c, c.state.targets.surface.value[kDepthSurface] ? v : 0u, 1, 2, true);
})

BF_SET(StencilEnable, {
  c.put(c.state.depth.stencil_enable, v);
  depth_field(c, c.state.targets.surface.value[kDepthSurface] ? v : 0u, 0, 1, true);
})

BF_SET(ClipPlaneEnable, {
  auto& r = c.state.raster;
  c.put(r.clip_coherency, v ? 0x1000u : 0u);
  c.put(r.clip_control, (r.clip_control.value & ~0x3Fu) | v);
  c.mark(dirty::kClipControl | bit(44));
})

BF_SET(ScissorTestEnable, {
  auto& view = c.state.view;
  c.put(view.scissor_enable, v);
  const auto& rect = view.scissor.value;
  set_scissor(c, rect[0], rect[1], rect[2], rect[3]);
})

BF_SET(SlopeScaleDepthBias, {
  auto& r = c.state.raster;
  const double scale = fmuls(widen(v), 16.0);
  const bool front = scale != 0.0 || widen(r.depth_offset.value[1]) != 0.0;
  uint32_t mode = insert(r.control.value, front ? ~0u : 0u, 1u << 11);
  const bool back = scale != 0.0 || widen(r.depth_offset.value[3]) != 0.0;
  c.put(r.depth_offset, 0, narrow(scale));
  c.put(r.depth_offset, 2, narrow(scale));
  mode = insert(mode, back ? ~0u : 0u, 1u << 12);
  c.put(r.control, mode);
  c.mark_misc(bit(45) | bit(43));
  c.mark(dirty::kModeControl);
})

BF_SET(DepthBias, {
  auto& r = c.state.raster;
  const double bias = widen(v);
  const bool front = widen(r.depth_offset.value[0]) != 0.0 || bias != 0.0;
  uint32_t mode = insert(r.control.value, front ? ~0u : 0u, 1u << 11);
  const bool back = widen(r.depth_offset.value[2]) != 0.0 || bias != 0.0;
  c.put(r.depth_offset, 1, v);
  c.put(r.depth_offset, 3, v);
  mode = insert(mode, back ? ~0u : 0u, 1u << 12);
  c.put(r.control, mode);
  c.mark_misc(bit(44) | bit(42));
  c.mark(dirty::kModeControl);
})

BF_SET(MultiSampleMask, {
  c.put(c.state.raster.sample_mask, v & 0xFFFF);
  c.mark_misc(bit(19));
})

BF_SET(PointSize, {
  auto& r = c.state.raster;
  const uint32_t size = fixed16(v, 8.0);
  c.put(r.point_given, 0, v);
  c.put(r.point_size, (size << 16) | size);
  c.mark_fetch(bit(54));
})

BF_SET(PointSizeMin, {
  auto& r = c.state.raster;
  c.put(r.point_given, 1, v);
  c.put(r.point_limits, insert(r.point_limits.value, fixed16(v, 16.0), 0xFFFF));
  c.mark_fetch(bit(53));
})

BF_SET(PointSizeMax, {
  auto& r = c.state.raster;
  c.put(r.point_given, 2, v);
  c.put(r.point_limits, insert(r.point_limits.value, fixed16(v, 16.0) << 16, 0xFFFF0000u));
  c.mark_fetch(bit(53));
})

BF_SET(ViewportEnable, {
  auto& r = c.state.raster;
  c.put(r.transform_control, v ? 1087u : 1024u);
  c.put(r.clip_control, insert(r.clip_control.value, v ? 0u : 0x00010000u, 0x00010000u));
  c.mark(bit(5) | dirty::kClipControl);
})

BF_SET(MinTessellationLevel, {
  c.put(c.state.tessellation.minimum, v);
  c.mark_fetch(bit(47));
})

BF_SET(MaxTessellationLevel, {
  c.put(c.state.tessellation.maximum, v);
  c.mark_fetch(bit(48));
})

BF_SET(TessellationMode, {
  auto& word = c.state.tessellation.control;
  c.put(word, insert(word.value, v, 3));
  c.mark_fetch(bit(49));
})

BF_SET(HalfPixelOffset, {
  auto& word = c.state.raster.vertex_control;
  c.put(word, insert(word.value, v, 1));
  c.mark_misc(bit(35));
})

BF_SET(PrimitiveResetIndex, {
  c.put(c.state.geometry.restart_index, v);
  c.mark(bit(38));
})

BF_SET(EarlyDepthWriteEnable, {
  auto& word = c.state.options.packed;
  const uint32_t changed = insert(word.value, v << 17, 0x000E0000);
  c.put(word, changed);
  const uint8_t flags = c.guest.load8(c.device() + at::kFlags3);  // tiling's bit 5
  const uint32_t address = c.device() + at::kTileDependentDirty;
  const uint64_t pending = c.guest.load64(address);
  const bool clear = !(flags & 0x20) && (changed & 0x000E0000) == 0x00040000;
  c.guest.store64(address, clear ? pending & ~dirty::kHiz : pending | dirty::kHiz);
  c.mark(dirty::kHiz);
})

#undef BF_SET

}  // namespace bf::device::render

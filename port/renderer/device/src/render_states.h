// The render state setters of the state table at 0x82AEF990 (task T-0040). The names follow the field each one
// changes. That each is the D3DRS state of that name is not proven.
#pragma once
#include "context.h"

#define BF_DEVICE_RENDER_STATES(X) \
  X(82161700, CullMode) \
  X(82161730, FillMode) \
  X(82161760, AlphaTestEnable) \
  X(82161798, AlphaBlendEnable) \
  X(82161828, BlendOp) \
  X(821618B8, SrcBlend) \
  X(82161948, DestBlend) \
  X(821619D8, BlendOpAlpha) \
  X(82161A48, SrcBlendAlpha) \
  X(82161AB8, DestBlendAlpha) \
  X(82161B28, SeparateAlphaBlendEnable) \
  X(82161BC0, AlphaRef) \
  X(82161C20, AlphaFunc) \
  X(82161C50, BlendFactor) \
  X(82161D58, LineSmooth) \
  X(82161D90, LineWidth) \
  X(82161E08, BufferedPresent) \
  X(82161E38, ZEnable) \
  X(82161E78, ZWriteEnable) \
  X(82161EA8, ZFunc) \
  X(82161EE0, StencilEnable) \
  X(82161F20, TwoSidedStencil) \
  X(82161F58, StencilFunc) \
  X(82161F88, StencilFail) \
  X(82161FC0, StencilZFail) \
  X(82161FF8, StencilPass) \
  X(82162028, BackStencilFunc) \
  X(82162058, BackStencilFail) \
  X(82162090, BackStencilZFail) \
  X(821620C8, BackStencilPass) \
  X(821620F8, StencilRef) \
  X(82162118, StencilMask) \
  X(82162138, StencilWriteMask) \
  X(82162158, BackStencilRef) \
  X(82162178, BackStencilMask) \
  X(82162198, BackStencilWriteMask) \
  X(821621B8, ClipPlaneEnable) \
  X(82162210, ScissorTestEnable) \
  X(82162228, SlopeScaleDepthBias) \
  X(821622F0, DepthBias) \
  X(821623A0, MultiSampleAntiAlias) \
  X(821623D0, MultiSampleMask) \
  X(821623F0, ColorWriteEnable0) \
  X(82162430, ColorWriteEnable1) \
  X(82162470, ColorWriteEnable2) \
  X(821624B0, ColorWriteEnable3) \
  X(821624F0, PointSpriteEnable) \
  X(82162500, PointSize) \
  X(82162560, PointSizeMin) \
  X(821625B8, PointSizeMax) \
  X(82162610, Wrap0) \
  X(82162630, Wrap1) \
  X(82162658, Wrap2) \
  X(82162680, Wrap3) \
  X(821626A8, Wrap4) \
  X(821626D0, Wrap5) \
  X(821626F8, Wrap6) \
  X(82162720, Wrap7) \
  X(82162740, Wrap8) \
  X(82162760, Wrap9) \
  X(82162788, Wrap10) \
  X(821627B0, Wrap11) \
  X(821627D8, Wrap12) \
  X(82162800, Wrap13) \
  X(82162828, Wrap14) \
  X(82162850, Wrap15) \
  X(82162970, ViewportEnable) \
  X(821629C0, TargetFormatChoice0) \
  X(82162A58, TargetFormatChoice1) \
  X(82162AF0, TargetFormatChoice2) \
  X(82162B88, TargetFormatChoice3) \
  X(82162C20, MinTessellationLevel) \
  X(82162C58, MaxTessellationLevel) \
  X(82162C90, TessellationMode) \
  X(82162CC8, HalfPixelOffset) \
  X(82162D00, PrimitiveResetEnable) \
  X(82162D30, PrimitiveResetIndex) \
  X(82162D58, AlphaToMaskEnable) \
  X(82162D88, AlphaToMaskOffsets) \
  X(82162DB0, GuardBandX) \
  X(82162DE0, GuardBandY) \
  X(82162E10, DiscardBandX) \
  X(82162E38, DiscardBandY) \
  X(82162E68, EarlyDepthEnable) \
  X(82162E98, EarlyDepthWriteEnable) \
  X(82162F00, EarlyStencilEnable) \
  X(82162F30, EarlyStencilWriteEnable) \
  X(82162F60, EarlyStencilFunc) \
  X(82162F90, EarlyStencilRef) \
  X(82162FB0, PresentInterval) \
  X(82162FC0, PresentImmediateThreshold)

namespace bf::device::render {

#define BF_DEVICE_DECLARE(address, name) uint64_t name(Context& c, const Args& a);
BF_DEVICE_RENDER_STATES(BF_DEVICE_DECLARE)
#undef BF_DEVICE_DECLARE

}  // namespace bf::device::render

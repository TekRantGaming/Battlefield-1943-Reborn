// The sampler state setters of the state table at 0x82AEFE50 (task T-0040).
#pragma once
#include "context.h"

#define BF_DEVICE_SAMPLER_STATES(X) \
  X(82162FE0, MinFilter) \
  X(821630E0, MinFilterMode) \
  X(82163188, MagFilter) \
  X(82163288, MagFilterMode) \
  X(82163328, MipFilter) \
  X(82163380, ForcedFilterMode) \
  X(82163428, MaxAnisotropy) \
  X(821634A0, AnisotropyBias) \
  X(82163548, MipMapLodBias) \
  X(821635F0, MaxMipLevel) \
  X(82163670, MinMipLevel) \
  X(821636F0, BorderColor) \
  X(82163760, AddressU) \
  X(821637B0, AddressV) \
  X(82163800, AddressW) \
  X(82163850, TrilinearThreshold) \
  X(821638A8, GradientBiasH) \
  X(82163900, GradientBiasV) \
  X(82163958, WhiteBorderW) \
  X(821639B0, ClampPolicy)

namespace bf::device::sampler {

#define BF_DEVICE_DECLARE(address, name) uint64_t name(Context& c, const Args& a);
BF_DEVICE_SAMPLER_STATES(BF_DEVICE_DECLARE)
#undef BF_DEVICE_DECLARE

}  // namespace bf::device::sampler

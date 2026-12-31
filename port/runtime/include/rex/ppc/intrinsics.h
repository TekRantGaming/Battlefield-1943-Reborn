// An include name of the generated code and of the hooks, on our runtime. No SDK header is behind it.
#pragma once

// The generated code names std::fma, std::isnan, INT_MAX and the string functions, and takes them from here.
#include <climits>
#include <cmath>
#include <cstring>

#include "../../bf/runtime/vector.h"

namespace rex::ppc
{
using bf::runtime::vector::simde_mm_adds_epu32;
using bf::runtime::vector::simde_mm_avg_epi16;
using bf::runtime::vector::simde_mm_avg_epi8;
using bf::runtime::vector::simde_mm_cmpgt_epu16;
using bf::runtime::vector::simde_mm_cvtepu32_ps_;
using bf::runtime::vector::simde_mm_perm_epi8_;
using bf::runtime::vector::simde_mm_sllv_epi16;
using bf::runtime::vector::simde_mm_sllv_epi8;
using bf::runtime::vector::simde_mm_vctsxs;
using bf::runtime::vector::simde_mm_vctuxs;
using bf::runtime::vector::simde_mm_vsr;
} // namespace rex::ppc

// The generated code takes the tables at global scope.
inline constexpr const u8 (&VectorMaskL)[256] = bf::runtime::vector::mask_left.bytes;
inline constexpr const u8 (&VectorMaskR)[256] = bf::runtime::vector::mask_right.bytes;
inline constexpr const u8 (&VectorShiftTableL)[256] = bf::runtime::vector::shift_left.bytes;
inline constexpr const u8 (&VectorShiftTableR)[256] = bf::runtime::vector::shift_right.bytes;

// The part of DiligentCore's interface (GraphicsTypes.h, BlendState.h, DepthStencilState.h, RasterizerState.h) the
// reference of the fixed function state uses: the enum values and the defaults of the description structs, as read.
// DiligentCore lives only in local/ (never committed), so the reference does not include it; run.py builds a check
// with DiligentCore's own headers that every value and default here is theirs, before the test runs.
#pragma once
#include <cstdint>

namespace dl {

enum BLEND_FACTOR : int8_t {
  BLEND_FACTOR_UNDEFINED = 0, BLEND_FACTOR_ZERO, BLEND_FACTOR_ONE, BLEND_FACTOR_SRC_COLOR, BLEND_FACTOR_INV_SRC_COLOR,
  BLEND_FACTOR_SRC_ALPHA, BLEND_FACTOR_INV_SRC_ALPHA, BLEND_FACTOR_DEST_ALPHA, BLEND_FACTOR_INV_DEST_ALPHA,
  BLEND_FACTOR_DEST_COLOR, BLEND_FACTOR_INV_DEST_COLOR, BLEND_FACTOR_SRC_ALPHA_SAT, BLEND_FACTOR_BLEND_FACTOR,
  BLEND_FACTOR_INV_BLEND_FACTOR,
};
enum BLEND_OPERATION : int8_t {
  BLEND_OPERATION_UNDEFINED = 0, BLEND_OPERATION_ADD, BLEND_OPERATION_SUBTRACT, BLEND_OPERATION_REV_SUBTRACT,
  BLEND_OPERATION_MIN, BLEND_OPERATION_MAX,
};
enum COLOR_MASK : uint8_t {
  COLOR_MASK_RED = 1, COLOR_MASK_GREEN = 2, COLOR_MASK_BLUE = 4, COLOR_MASK_ALPHA = 8,
};
enum STENCIL_OP : int8_t {
  STENCIL_OP_UNDEFINED = 0, STENCIL_OP_KEEP, STENCIL_OP_ZERO, STENCIL_OP_REPLACE, STENCIL_OP_INCR_SAT,
  STENCIL_OP_DECR_SAT, STENCIL_OP_INVERT, STENCIL_OP_INCR_WRAP, STENCIL_OP_DECR_WRAP,
};
enum COMPARISON_FUNCTION : uint8_t {
  COMPARISON_FUNC_UNKNOWN = 0, COMPARISON_FUNC_NEVER, COMPARISON_FUNC_LESS, COMPARISON_FUNC_EQUAL,
  COMPARISON_FUNC_LESS_EQUAL, COMPARISON_FUNC_GREATER, COMPARISON_FUNC_NOT_EQUAL, COMPARISON_FUNC_GREATER_EQUAL,
  COMPARISON_FUNC_ALWAYS,
};
enum FILL_MODE : int8_t { FILL_MODE_UNDEFINED = 0, FILL_MODE_WIREFRAME, FILL_MODE_SOLID };
enum CULL_MODE : int8_t { CULL_MODE_UNDEFINED = 0, CULL_MODE_NONE, CULL_MODE_FRONT, CULL_MODE_BACK };

// The defaults NativeXRenderer leaves in place: the stencil faces of a draw without stencil, and the factors of a
// target that does not blend. The other fields it always sets.
struct StencilOpDesc {
  STENCIL_OP StencilFailOp = STENCIL_OP_KEEP;
  STENCIL_OP StencilDepthFailOp = STENCIL_OP_KEEP;
  STENCIL_OP StencilPassOp = STENCIL_OP_KEEP;
  COMPARISON_FUNCTION StencilFunc = COMPARISON_FUNC_ALWAYS;
};
struct RenderTargetBlendDesc {
  bool BlendEnable = false;
  BLEND_FACTOR SrcBlend = BLEND_FACTOR_ONE;
  BLEND_FACTOR DestBlend = BLEND_FACTOR_ZERO;
  BLEND_OPERATION BlendOp = BLEND_OPERATION_ADD;
  BLEND_FACTOR SrcBlendAlpha = BLEND_FACTOR_ONE;
  BLEND_FACTOR DestBlendAlpha = BLEND_FACTOR_ZERO;
  BLEND_OPERATION BlendOpAlpha = BLEND_OPERATION_ADD;
  uint8_t RenderTargetWriteMask = 15;
};

}  // namespace dl

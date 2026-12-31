// The fields of the guest Direct3D device that the native device knows (task T-0040). The layout is the XDK's,
// read from the decompiled library (src/d3d/c1079 to c1095). Nothing from the game is in this file.
#pragma once
#include <cstdint>

namespace bf::device::at {

// Kept in guest memory: the engine reads or writes them (docs/renderer-device.md).
constexpr uint32_t kVertexConstantsDirty = 0;  // a bit for each four vectors, group 0 in bit 63
constexpr uint32_t kPixelConstantsDirty = 8;
constexpr uint32_t kStateDirty = 16;
constexpr uint32_t kFetchDirty = 24;  // slot 0 in bit 31, the rest of the word is other state
constexpr uint32_t kMiscDirty = 32;
constexpr uint32_t kTileDependentDirty = 40;
constexpr uint32_t kWritePointer = 48;
constexpr uint32_t kWriteLimit = 56;  // of the segment that the write pointer is in
constexpr uint32_t kReferences = 60;
constexpr uint32_t kStateSetters = 64;
constexpr uint32_t kSamplerSetters = 468;
constexpr uint32_t kStateGetters = 548;
constexpr uint32_t kSamplerGetters = 952;
constexpr uint32_t kFetchConstants = 1152;   // 32 slots of 24 bytes
constexpr uint32_t kVertexConstants = 1920;  // 256 vectors
constexpr uint32_t kPixelConstants = 6016;
constexpr uint32_t kBoolLoopConstants = 10112;  // 8 words of bools, then 32 words of loops
constexpr uint32_t kOwnerThread = 10888;
constexpr uint32_t kSystemProcess = 10892;
constexpr uint32_t kBuiltInDeclaration = 12200;
constexpr uint32_t kBlockCallback = 13436;
constexpr uint32_t kSwapCallback = 16544;
constexpr uint32_t kDisplay = 21544;  // width, height, width again and the refresh rate, as whole numbers
constexpr uint32_t kParameters = 13544;  // those of CreateDevice, as the game gave them
constexpr uint32_t kLocks = 14944;  // two critical sections of 28 bytes, which guard the objects' lists

// Set at the start to "none", and only read by what counts from there.
constexpr uint32_t kNoneYet[] = {16708, 21560, 21564};
constexpr uint32_t kRecordNoneYet[] = {14936, 21560, 21564};
constexpr uint32_t kCaptureMarks = 23380;
constexpr uint32_t kCaptureMarkCount = 41;

// The fields of the tiled passes, the fences and the command buffers.
constexpr uint32_t kTimeBase = 10880;
constexpr uint32_t kFence = 10908;
constexpr uint32_t kPendingMask = 10912;
constexpr uint32_t kMiscControl = 10916;
constexpr uint32_t kPredication = 10932;
constexpr uint32_t kFlags0 = 10940;  // bit 0 draws per tile, bits 4 and 5 tiled, bit 7 a command buffer device
constexpr uint32_t kFlags2 = 10942;  // bit 5 early depth allowed, bit 7 the vertex program is linked
constexpr uint32_t kFlags3 = 10943;  // bit 3 a color format that depth only draws turn off
constexpr uint32_t kPendingRange = 11832;
constexpr uint32_t kStreamState = 11840;
constexpr uint32_t kDrawFlagsIndex = 12195;
constexpr uint32_t kStreamChanged = 12536;
constexpr uint32_t kBinMask = 12716;
constexpr uint32_t kPredicatedPackets = 12724;
constexpr uint32_t kTiledSurfaces = 12736;
constexpr uint32_t kTiledPitch = 13180;
constexpr uint32_t kTiledWidth = 13188;
constexpr uint32_t kTiledHeight = 13192;
constexpr uint32_t kPredicatedBuffer = 13504;
constexpr uint32_t kRecordCursor = 13524;
constexpr uint32_t kRecordLimit = 13528;
constexpr uint32_t kOwnDepthSurface = 14824;
constexpr uint32_t kOwnFrontBuffer = 14828;
constexpr uint32_t kOwnBackBuffer = 14832;

constexpr uint32_t kDeviceBytes = 24064;

}  // namespace bf::device::at

// The parameters of CreateDevice (D3DPRESENT_PARAMETERS).
namespace bf::device::given {

constexpr uint32_t kWidth = 0;
constexpr uint32_t kHeight = 4;
constexpr uint32_t kBackFormat = 8;
constexpr uint32_t kSamples = 16;
constexpr uint32_t kMakeDepth = 36;
constexpr uint32_t kDepthFormat = 40;
constexpr uint32_t kNoBackBuffer = 56;
constexpr uint32_t kNoFrontBuffer = 60;
constexpr uint32_t kFrontFormat = 64;
constexpr uint32_t kBytes = 124;

}  // namespace bf::device::given

namespace bf::device::dirty {

constexpr uint64_t bit(uint32_t n) { return uint64_t(1) << n; }

// The top bit shifted right by the low seven bits of n, as srd does it.
constexpr uint64_t from_top(uint32_t n) { return (n & 64) ? 0 : (uint64_t(1) << 63) >> (n & 63); }

// Bits of the mask at +16.
constexpr uint64_t kBlend = 1024 | 4 | 2 | 1;
constexpr uint64_t kModeControl = bit(6);
constexpr uint64_t kClipControl = bit(7);
constexpr uint64_t kHiz = bit(8);
constexpr uint64_t kColorControl = bit(9);
constexpr uint64_t kDepthControl = bit(11);
constexpr uint64_t kEarlyDepth = bit(17);  // the early depth word follows from other states
constexpr uint64_t kShaderControl = bit(18);
constexpr uint64_t kVertexProgram = bit(19);
constexpr uint64_t kPixelProgram = bit(20);
constexpr uint64_t kProgramWork = kEarlyDepth | kShaderControl | kVertexProgram | kPixelProgram;
// Bit of the mask at +32.
constexpr uint64_t kBoolLoop = bit(56);

}  // namespace bf::device::dirty

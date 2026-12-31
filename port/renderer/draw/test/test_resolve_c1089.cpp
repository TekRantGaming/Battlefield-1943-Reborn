// Stand ins for the callees of the decompiled texture level code (src/d3d/c1089) that the resolve test builds
// (task T-0041). Its own translation unit: chunk c1089 declares the format table at 820C3260 as pairs of bytes,
// chunk c1086 as half words. run.py renames c1089's reference to it, and this file defines that copy, in c1089's
// layout, from the image's table (resolve_tables.h, written by run.py into the ignored build folder).
#include <cstdio>
#include <cstdlib>

#include "d3d/c1089/views.h"
#include "d3d/c1089/callees.h"
// run.py writes this header into the ignored build folder from the image; the syntax check has none.
#if __has_include("resolve_tables.h")
#include "resolve_tables.h"
#else
#define BF_TEST_FORMAT_TABLE {}
#endif

namespace {
constexpr unsigned short kTable[64] = BF_TEST_FORMAT_TABLE;
constexpr FormatInfo_view_c1089 entry(unsigned short v) { return {u8(v >> 8), u8(v & 0xFF)}; }
}  // namespace

extern const FormatInfo_view_c1089 g_formats_c1089[64] __asm__("g_0x820C3260_c1089");
const FormatInfo_view_c1089 g_formats_c1089[64] = {
    entry(kTable[0]),  entry(kTable[1]),  entry(kTable[2]),  entry(kTable[3]),  entry(kTable[4]),
    entry(kTable[5]),  entry(kTable[6]),  entry(kTable[7]),  entry(kTable[8]),  entry(kTable[9]),
    entry(kTable[10]), entry(kTable[11]), entry(kTable[12]), entry(kTable[13]), entry(kTable[14]),
    entry(kTable[15]), entry(kTable[16]), entry(kTable[17]), entry(kTable[18]), entry(kTable[19]),
    entry(kTable[20]), entry(kTable[21]), entry(kTable[22]), entry(kTable[23]), entry(kTable[24]),
    entry(kTable[25]), entry(kTable[26]), entry(kTable[27]), entry(kTable[28]), entry(kTable[29]),
    entry(kTable[30]), entry(kTable[31]), entry(kTable[32]), entry(kTable[33]), entry(kTable[34]),
    entry(kTable[35]), entry(kTable[36]), entry(kTable[37]), entry(kTable[38]), entry(kTable[39]),
    entry(kTable[40]), entry(kTable[41]), entry(kTable[42]), entry(kTable[43]), entry(kTable[44]),
    entry(kTable[45]), entry(kTable[46]), entry(kTable[47]), entry(kTable[48]), entry(kTable[49]),
    entry(kTable[50]), entry(kTable[51]), entry(kTable[52]), entry(kTable[53]), entry(kTable[54]),
    entry(kTable[55]), entry(kTable[56]), entry(kTable[57]), entry(kTable[58]), entry(kTable[59]),
    entry(kTable[60]), entry(kTable[61]), entry(kTable[62]), entry(kTable[63]),
};

// The packed mip tail's offset: the test does not need where a level in the tail lies, only that both sides use
// the same answer.
u32 fn_82170E08(u32, u32, u32, u32, u32, u32, u32, u32 *x, u32 *y, u32 *z) {
  *x = *y = *z = 0;
  return 0;
}
// The resource's type: a plain texture.
u32 fn_82176528(const Texture_view_c1089 *) { return 17; }
u32 fn_82175EB8(Texture_view_c1089 *, u32, u32, u32, u32, u32, u32) {
  std::fprintf(stderr, "a lock was called\n");
  std::abort();
}
void fn_821761B0(Texture_view_c1089 *, u32, u32) {
  std::fprintf(stderr, "an unlock was called\n");
  std::abort();
}

// The loop over one list of draws, on the host: 0x825B8ED0 with the functions it calls for each draw.
//
// The setting bf_own_draw_list=false gives the game's own function, and BF_DRAW_LIST=game or =ours goes before it. BF_DEV_DRAW_LIST=check:<n> runs both for one of n lists, each
// apart from the game (bind_apart.h), and says in the log what differs. BF_DEV_DRAW_LIST=keep:<from>,<lists> keeps so many lists,
// from so many seconds after the first one on, in draw-lists.bin beside the log: port/app/tests/host_test.cpp runs both over them.
// BF_DEV_DRAW_LIST=time says in the log how long a draw takes, the game's way and ours. All three may stand together, with a +.
#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS // getenv
#endif
#include "bind_library_list.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include <smmintrin.h>

#include <bf/runtime/dispatch.h>
#include <bf/runtime/hook.h>
#include <bf/runtime/log.h>

#include "bind_apart.h"
#include "bind_library.h"
#include "bind_render_draw.h"
#include "reborn_net.h"
#include "renderer/device/src/broken_bones.h"
#include "renderer/device/src/entries.h"
#include "renderer/device/src/layout.h"

REX_EXTERN(__imp__sub_825B8ED0);
REX_EXTERN(sub_8259CAB8);
REX_EXTERN(sub_825B79B0);
REX_EXTERN(sub_82164460);

namespace
{

using namespace bf::app::render;
using bf::runtime::LogLevel;
using bf::runtime::write_log;
using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using Clock = std::chrono::steady_clock;

// BF_DEV_DRAW_LIST: its words, with a + between them.
struct Watch
{
    u32 one_of = 0;  // check
    double from = 0; // keep
    u32 lists = 0;   // keep
    bool time = false;
    bool looks() const { return one_of || lists; }
};

const Watch &watched()
{
    static const Watch watch = []
    {
        Watch w;
        const char *text = std::getenv("BF_DEV_DRAW_LIST");
        for (; text && *text; text = std::strchr(text, '+') ? std::strchr(text, '+') + 1 : nullptr)
        {
            if (std::strncmp(text, "check", 5) == 0)
                w.one_of = text[5] == ':' ? std::max(1, std::atoi(text + 6)) : 1;
            else if (std::strncmp(text, "keep:", 5) == 0)
            {
                w.from = std::atof(text + 5);
                const char *const comma = std::strchr(text, ',');
                w.lists = comma ? u32(std::max(1, std::atoi(comma + 1))) : 400;
            }
            else if (std::strncmp(text, "time", 4) == 0)
                w.time = true;
        }
        return w;
    }();
    return watch;
}

// Two runs apart, one list after the other.
struct Runs
{
    std::mutex mutex;
    std::unique_ptr<Apart> game, ours;
    Clock::time_point first = Clock::now();
    std::atomic<u32> kept{0};
    u64 checked = 0, wrong = 0;

    bool ready(u8 *base)
    {
        if (!game)
        {
            game = std::make_unique<Apart>(base);
            ours = std::make_unique<Apart>(base);
        }
        return game->ready() && ours->ready();
    }
};

Runs &runs()
{
    static Runs all;
    return all;
}

[[gnu::noinline]] void look(const PPCContext &ctx, u8 *base)
{
    const Watch &watch = watched();
    Runs &r = runs();
    if (r.kept < watch.lists && std::chrono::duration<double>(Clock::now() - r.first).count() >= watch.from)
    {
        std::lock_guard<std::mutex> hold(r.mutex);
        if (r.kept >= watch.lists || !r.ready(base))
            return;
        r.game->run(__imp__sub_825B8ED0, ctx, nullptr);
        const std::string path = bf::app::beside_log("draw-lists.bin");
        const bool ok = keep_call(path, ctx, *r.game);
        if (++r.kept == watch.lists || !ok)
        {
            write_log(ok ? LogLevel::info : LogLevel::error, "draw list: {} lists kept in {}", r.kept.load(), path);
            r.kept = watch.lists;
        }
        return;
    }
    static std::atomic<u32> turn{0};
    if (!watch.one_of || turn.fetch_add(1, std::memory_order_relaxed) % watch.one_of)
        return;
    std::unique_lock<std::mutex> hold(r.mutex, std::try_to_lock);
    if (!hold || !r.ready(base))
        return;
    r.game->run(__imp__sub_825B8ED0, ctx, nullptr);
    r.ours->run(draw_list, ctx, r.game.get());
    const std::string wrong = differences(*r.game, *r.ours, ctx.r1.u32);
    if (!wrong.empty() && r.wrong++ < 20)
        write_log(LogLevel::error, "draw list: {} draws of kind {}: {}", ctx.r4.u32, ctx.r6.u32, wrong);
    if (++r.checked % 1000 == 0)
        write_log(LogLevel::info, "draw list: {} lists done by both, {} of them differ", r.checked, r.wrong);
}

std::atomic<bool> &games_own()
{
    static std::atomic<bool> own = []
    {
        const char *const text = std::getenv("BF_DRAW_LIST");
        return text && std::strcmp(text, "game") == 0;
    }();
    return own;
}

// How long the draws take on the threads that record them, the game's way and ours.
[[gnu::noinline]] void timed(PPCFunc *function, bool own, PPCContext &ctx, u8 *base)
{
    struct Sum
    {
        std::atomic<u64> draws{0}, ns{0};
    };
    static Sum sums[2];
    constexpr u64 kEach = 1000000; // draws between two lines of the log
    Sum &sum = sums[own];
    const u32 draws = ctx.r4.u32;
    const Clock::time_point begin = Clock::now();
    function(ctx, base);
    const u64 ns = sum.ns += u64(std::chrono::nanoseconds(Clock::now() - begin).count());
    const u64 all = sum.draws += draws;
    if (all / kEach != (all - draws) / kEach)
        write_log(LogLevel::info, "draw list: {} million draws {}, {} ns each", all / kEach, own ? "the game's way" : "our way", ns / all);
}

} // namespace

namespace bf::app::render
{

namespace
{

namespace at_device = bf::device::at;
using bf::device::Args;
using bf::device::Guest;

// Where things lie: the render context, what it draws with, what is set on its device and the settings.
namespace render
{
constexpr u32 kSamplers = 0, kBound = 640, kLastConstants = 656, kSamplerLists = 664, kSetup = 672;
constexpr u32 kBlocks = 680, kOverrides = 717, kTextures = 718;      // the blocks of the draw, how many merged values
constexpr u32 kValues = 712;                                         // the merged states
constexpr u32 kOwnBlock = 896, kLeft = 1080;                         // what no block sets, the states still to merge
constexpr u32 kSource = 1792, kInstance = 1840, kStates = 1872, kConstants = 1888;
constexpr u32 kChanged = 6008, kPass = 6016, kMayBlend = 6020, kMayTestDepth = 6021;
} // namespace render
namespace value
{
constexpr u32 kInstances = 68, kWorld = 72, kProjection = 76, kVector = 80, kNumber = 84, kViews = 92, kColorMode = 96,
              kViewport = 100, kScissor = 104, kCount = 116, kBones = 118, kBoneVectors = 120, kElements = 124, kLights = 128,
              kFirst = 132, kSecond = 136, kPlanes = 144, kDepthStencil = 156, kQuad = 160, kBits = 168, kBits172 = 172,
              kBits173 = 173, kTextureTable = 176, kOverrideTable = 180;
} // namespace value
namespace setup
{
constexpr u32 kDevice = 0, kMode = 8, kView = 12, kCount = 16, kWidth = 28, kHeight = 32, kCache = 36, kSettings = 44, kTexture = 48;
}
namespace cache
{
constexpr u32 kDevice = 0, kSamplers = 1632, kSampler = 320, kTextures = 11872, kTextureFlags = 12000, kPixelShader = 12060,
              kVertexShader = 12064, kIndices = 12068, kViewport = 12092, kScissor = 12128;
}
// What a draw is: an item of the list, its pass and the two shaders of that.
namespace item
{
constexpr u32 kPass = 0, kGeometry = 4, kStreams = 8, kBlocks = 12, kInstances = 36, kStart = 40, kPrimitives = 44, kSource = 48,
              kTopology = 49, kBlockCount = 50, kStride = 51, kVertices = 52;
}
namespace pass
{
constexpr u32 kFlags = 16, kAlphaReference = 20, kVertexShader = 32, kPixelShader = 36, kVertexValues = 40, kPixelValues = 44;
}
namespace shader
{
constexpr u32 kConstants = 16, kTextures = 20, kBindings = 24, kObject = 28;
}

// The game's variables.
constexpr u32 kRenderer = 0x82AF7CFC, kGlobalDevice = 0x82AF7D00, kCutsViews = 0x82ABC870, kSplits = 0x82ABC83E;
constexpr u32 kKindStates = 0x82AF7ED0, kKindStatesBuilt = 0x82AF8080, kPrimitiveVertices = 0x820C3140;
constexpr u32 kNoLight[4] = {0x82038F80, 0x82038F90, 0x82038FA0, 0x8201F450};
constexpr u32 kNoColor = 5; // the color mode that writes none

// How a value of a block goes into the merged states: up to two whole words, and bits of three more.
struct Way
{
    u8 one = 0, other = 0;                // offsets, 0: none
    u32 bits116 = 0, bits168 = 0, bits172 = 0;
};
constexpr u32 kIds = 64;
constexpr std::array<Way, kIds> kWays = []
{
    std::array<Way, kIds> w{};
    const auto words = [&](u32 id, u32 one, u32 other = 0) { w[id].one = u8(one), w[id].other = u8(other); };
    words(1, 96), words(2, 60), words(3, 64), words(7, 120), words(9, 164), words(10, 112), words(11, 80), words(13, 68);
    words(14, 72), words(15, 76), words(17, 124), words(18, 128), words(21, 132), words(22, 136), words(23, 156);
    words(26, 108), words(29, 100), words(30, 104), words(32, 160), words(34, 140), words(35, 144, 148), words(36, 152);
    words(38, 84, 88), words(40, 92);
    w[7].bits116 = 0x0000FFFF, w[13].bits116 = 0xFFFF0000;
    w[6].bits168 = 0x3C000000, w[17].bits168 = 0xC0000000, w[33].bits168 = 0x03C00000;
    w[35].bits168 = 0x00380000, w[36].bits168 = 0x00060000;
    constexpr std::pair<u32, u32> kFlags[] = {{4, 0x2000}, {5, 0x1000}, {8, 0x0800}, {12, 0x0400}, {16, 0x0200}, {19, 0x0100}, {37, 0x8000},
                                              {20, 0x80},  {24, 0x40},  {25, 0x20},  {27, 0x10},   {28, 0x08},   {31, 0x04}};
    for (const auto &[id, bit] : kFlags)
        w[id].bits172 = bit << 16;
    return w;
}();

const __m128i kSwapWords = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);

struct Matrix
{
    __m128 rows[4];
};

// A row times a matrix, in the game's order and not fused.
[[gnu::always_inline]] inline __m128 times(__m128 row, const Matrix &m)
{
    __m128 sum = _mm_mul_ps(_mm_shuffle_ps(row, row, 0x00), m.rows[0]);
    sum = _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(row, row, 0x55), m.rows[1]), sum);
    sum = _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(row, row, 0xAA), m.rows[2]), sum);
    return _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(row, row, 0xFF), m.rows[3]), sum);
}
[[gnu::always_inline]] inline Matrix times(const Matrix &a, const Matrix &b)
{
    return {{times(a.rows[0], b), times(a.rows[1], b), times(a.rows[2], b), times(a.rows[3], b)}};
}
[[gnu::always_inline]] inline Matrix transposed(Matrix m)
{
    _MM_TRANSPOSE4_PS(m.rows[0], m.rows[1], m.rows[2], m.rows[3]);
    return m;
}

// One list being drawn.
class List
{
public:
    List(PPCContext &ctx, u8 *base)
        : ctx_(ctx), base_(base), self_(ctx.r3.u32), setup_(w(self_ + render::kSetup)), cache_(w(setup_ + setup::kCache)),
          settings_(w(setup_ + setup::kSettings)), device_(w(cache_ + cache::kDevice)), values_(self_ + render::kValues),
          known_(met_device(device_, base)), guest_(guest_of(base)), game_(ctx, known_),
          context_{known_.state, guest_, game_, bf::device::Mode::kMirror}
    {
    }

    // Whether the settings are the ones that this code knows: the console's own path into the command buffer is off, every
    // draw has its states set and is drawn, no tiles and no split screen.
    static bool knows(u8 *base, u32 self)
    {
        const Guest g = guest_of(base);
        const u32 setup = g.load32(self + render::kSetup), settings = g.load32(setup + setup::kSettings);
        const u32 mode = g.load32(setup + setup::kMode);
        return !g.load8(settings + 200) && g.load8(settings + 182) && g.load8(settings + 205) && !g.load8(settings + 184) && mode != 2 &&
               !(mode == 1 && g.load32(setup + setup::kCount) == 2 && g.load8(kSplits)) && (g.load32(kKindStatesBuilt) & 1) &&
               g.load32(setup + setup::kDevice) == g.load32(g.load32(setup + setup::kCache) + cache::kDevice);
    }

    void draw(u32 count, u32 items, u32 kind);

private:
    // ---- memory ----
    template <class T> T raw(u32 address) const
    {
        T value;
        std::memcpy(&value, base_ + address, sizeof(T));
        return value;
    }
    template <class T> void put_raw(u32 address, T value) const { std::memcpy(base_ + address, &value, sizeof(T)); }
    u32 w(u32 address) const { return __builtin_bswap32(raw<u32>(address)); }
    u32 h(u32 address) const { return __builtin_bswap16(raw<std::uint16_t>(address)); }
    u32 b(u32 address) const { return base_[address]; }
    void put(u32 address, u32 value) const { put_raw(address, __builtin_bswap32(value)); }
    u32 state(u32 offset) const { return w(values_ + offset); }

    // Sixteen bytes. The game's vector loads and stores leave out the lowest four bits of an address.
    __m128i load(u32 address) const { return _mm_load_si128(reinterpret_cast<const __m128i *>(base_ + (address & ~15u))); }
    __m128i load_any(u32 address) const { return _mm_loadu_si128(reinterpret_cast<const __m128i *>(base_ + address)); }
    void store(u32 address, __m128i value) const { _mm_store_si128(reinterpret_cast<__m128i *>(base_ + (address & ~15u)), value); }
    void copy(u32 to, u32 from, u32 vectors) const
    {
        for (u32 i = 0; i < vectors; ++i)
            store(to + 16 * i, load(from + 16 * i));
    }
    __m128 numbers(u32 address) const { return _mm_castsi128_ps(_mm_shuffle_epi8(load(address), kSwapWords)); }
    Matrix matrix(u32 address) const { return {{numbers(address), numbers(address + 16), numbers(address + 32), numbers(address + 48)}}; }
    void store(u32 address, const Matrix &m) const
    {
        for (u32 i = 0; i < 4; ++i)
            store(address + 16 * i, _mm_shuffle_epi8(_mm_castps_si128(m.rows[i]), kSwapWords));
    }

    // ---- calls ----
    void call(PPCFunc *function, u32 a, u32 b = 0, u32 c = 0) const
    {
        ctx_.r3.u64 = a, ctx_.r4.u64 = b, ctx_.r5.u64 = c;
        function(ctx_, base_);
    }
    u32 virtual_call(u32 object, u32 slot, u32 a = 0, u32 b = 0) const
    {
        const u32 address = w(w(object) + 4 * slot);
        const bf::runtime::FunctionTable &all = *bf::runtime::FunctionTable::current();
        PPCFunc *function = raw<PPCFunc *>(all.layout.table_address() + 2 * (address - all.layout.code_base));
        if (!function) [[unlikely]]
            function = all.get(address);
        ctx_.r3.u64 = object, ctx_.r4.u64 = a, ctx_.r5.u64 = b;
        ctx_.ctr.u64 = address;
        function(ctx_, base_);
        return ctx_.r3.u32;
    }
    template <u32 kAddress> void entry(u32 a, u32 b = 0)
    {
        static constexpr bf::device::Entry kEntry = bf::device::entry_at(kAddress);
        kEntry.run(context_, Args{{device_, a, b}});
    }
    // A state of the device, when it has another one now.
    template <u32 kAddress> void set(u32 slot, u32 wanted)
    {
        const u32 swapped = __builtin_bswap32(wanted);
        if (raw<u32>(cache_ + slot) == swapped)
            return;
        entry<kAddress>(wanted);
        put_raw(cache_ + slot, swapped);
    }

    // ---- the parts of a draw, in their order ----
    void take_blocks(u32 item, bool first);
    void merge_states(u64 left, u32 count);
    void merge_lists(u32 count);
    bool other_view() const;
    void streams(u32 item);
    void states(u32 item, u32 instance);
    void viewport();
    void scissor();
    void clip_planes();
    void stencil();
    void color_blend(u32 flags);
    void alpha_blend(u32 flags);
    void samplers(u32 bindings);
    void textures(u32 bindings);
    void textures_by_key(u32 bindings);
    void shader_textures(u32 list, u32 side);
    void texture(u32 sampler, u32 texture, u32 second);
    void shader_values(u32 bindings, u32 values, bool pixel);
    void constants(u32 list, bool pixel);
    void constant(u32 out, u32 kind, u32 index);
    void look_at_bones(u32 out, u32 from, u32 vectors) const;
    void send_constants(u32 first, u32 count, bool pixel, u64 dirty);
    void draw_instances(u32 item, u32 single);
    void draw_one(u32 item, u32 single);

    PPCContext &ctx_;
    u8 *const base_;
    const u32 self_, setup_, cache_, settings_, device_, values_;
    Device &known_;
    Guest guest_;
    GameHost game_;
    bf::device::Context context_;
    u32 blocks_[256]; // as the game's own on its stack: the count, then the blocks, as they lie in memory
};

// 825B8ED0
void List::draw(u32 count, u32 items, u32 kind)
{
    // The game leaves the words behind the last block as its stack has them, and copies them too.
    std::memcpy(blocks_, base_ + ctx_.r1.u32 - 224 + 80, 28);
    call(sub_8259CAB8, self_); // the constants of the tiles
    put(self_ + render::kPass, kind);
    const u32 anisotropy = w(settings_ + (kind == 0 ? 32 : 36));
    for (u32 sampler = 0; sampler < 26; ++sampler)
    {
        const u32 slot = cache_ + cache::kSamplers + 144 + cache::kSampler * sampler;
        if (w(slot) == anisotropy)
            continue;
        entry<0x82163428>(sampler, anisotropy);
        put(slot, anisotropy);
    }
    const u32 single = b(settings_ + 187);
    for (u32 i = 0; i < count; ++i)
    {
        const u32 item = w(items + 4 * i);
        take_blocks(item, i == 0);
        if (other_view())
            continue;
        streams(item);
        const u32 instances = h(values_ + value::kCount);
        if (instances == 1)
        {
            states(item, 0);
            draw_one(item, single);
        }
        else if (b(settings_ + 204) && state(value::kColorMode) != 9)
        {
            states(item, 0);
            draw_instances(item, single);
        }
        else
        {
            for (u32 instance = 0; instance < h(values_ + value::kCount); ++instance)
            {
                states(item, instance);
                draw_one(item, single);
            }
        }
    }
}

// 8259BFD0: the blocks of this draw, and which states change with them. 8259C0B8 and 8259C188 merge them, not needed for a draw
// with the blocks of the one before it.
void List::take_blocks(u32 item, bool first)
{
    const u32 blocks = self_ + render::kBlocks, count = b(item + item::kBlockCount), had = w(blocks);
    std::memcpy(blocks_ + 1, base_ + item + item::kBlocks, 4 * std::min(count, 6u));
    if (count > 6)
        std::memcpy(blocks_ + 7, base_ + item + item::kBlocks + 24, 4 * (count - 6));
    blocks_[0] = __builtin_bswap32(count);
    const u32 both = std::min(count, had);
    u32 same = 0;
    while (same < both && blocks_[1 + same] == raw<u32>(blocks + 4 + 4 * same))
        ++same;
    u64 changed = 0;
    for (u32 i = same; i < had; ++i)
        changed |= raw<u64>(w(blocks + 4 + 4 * i) + 8);
    for (u32 i = same; i < count; ++i)
        changed |= raw<u64>(__builtin_bswap32(blocks_[1 + i]) + 8);
    std::memcpy(base_ + blocks, blocks_, 28);
    put_raw(self_ + render::kChanged, changed);
    put_raw(self_ + render::kLeft, u64(0));
    if (changed)
        merge_states(__builtin_bswap64(changed), count);
    if (first || same != count || same != had)
        merge_lists(count);
}

// 8259C0B8 and 82597B90: each state from the last block that sets it, else from the context's own block.
void List::merge_states(u64 left, u32 count)
{
    alignas(16) u32 to[48]; // the words from +0 on, of which 60 to 175 are values
    u8 *const merged = base_ + values_;
    std::memcpy(to + 15, merged + 60, 116);
    const auto merge = [&](u32 block, u64 wanted)
    {
        const u8 *const from = base_ + block;
        u64 ids = 0;
        for (u32 i = 0, n = from[7]; i < n; ++i)
            ids |= u64(!(from[16 + i] & 64)) << (from[16 + i] & 63);
        u32 bits116 = 0, bits168 = 0, bits172 = 0;
        for (ids &= wanted; ids; ids &= ids - 1)
        {
            const Way &way = kWays[u32(__builtin_ctzll(ids))];
            std::memcpy(&to[way.one / 4], from + way.one, 4);
            std::memcpy(&to[way.other / 4], from + way.other, 4);
            bits116 |= way.bits116, bits168 |= way.bits168, bits172 |= way.bits172;
        }
        const auto insert = [&](u32 offset, u32 bits)
        {
            u32 word;
            std::memcpy(&word, from + offset, 4);
            bits = __builtin_bswap32(bits);
            to[offset / 4] = (word & bits) | (to[offset / 4] & ~bits);
        };
        insert(116, bits116), insert(168, bits168), insert(172, bits172);
    };
    for (u32 i = count; i-- > 0 && left;)
    {
        const u32 block = w(self_ + render::kBlocks + 4 + 4 * i);
        const u64 sets = __builtin_bswap64(raw<u64>(block + 8));
        if (!(sets & left))
            continue;
        merge(block, left);
        left &= ~sets;
    }
    if (left)
        merge(self_ + render::kOwnBlock, left);
    std::memcpy(merged + 60, to + 15, 116);
}

// 8259C188: the values that take a constant's place and the textures by their keys, from the last block to the first.
void List::merge_lists(u32 count)
{
    const auto merge = [&](u32 values, u32 much, u32 list, u32 &have)
    {
        for (u32 i = 0; i < much; ++i)
        {
            const u64 one = raw<u64>(values + 8 * i);
            u32 at = 0;
            while (at < have && raw<u32>(list + 8 * at) != u32(one))
                ++at;
            put_raw(list + 8 * at, one);
            if (at == have)
                have = u8(have + 1);
        }
    };
    const u32 overrides = w(values_ + value::kOverrideTable), textures = w(values_ + value::kTextureTable);
    u32 override_count = 0, texture_count = 0;
    for (u32 i = count; i-- > 0;)
    {
        const u32 block = w(self_ + render::kBlocks + 4 + 4 * i);
        merge(w(block + value::kOverrideTable), b(block + 5), overrides, override_count);
        merge(w(block + value::kTextureTable), b(block + 6), textures, texture_count);
    }
    base_[self_ + render::kOverrides] = u8(override_count);
    base_[self_ + render::kTextures] = u8(texture_count);
}

bool List::other_view() const
{
    if (w(setup_ + setup::kMode) != 1 || !b(kCutsViews))
        return false;
    const u32 views = state(value::kViews), shift = w(setup_ + setup::kView) << 1;
    return views && !((shift & 0x20 ? 0 : 3u << (shift & 31)) & views);
}

// 825981B8
void List::streams(u32 item)
{
    const u32 source = b(item + item::kSource), geometry = w(item + item::kGeometry);
    if (source == 2)
        return;
    if (source == 0)
    {
        const u32 buffer = virtual_call(w(geometry + 4), 9);
        if (w(cache_ + cache::kIndices) != buffer)
        {
            bf::device::set_indices(context_, buffer);
            put(cache_ + cache::kIndices, buffer);
        }
    }
    for (u32 i = 0, n = b(geometry); i < n; ++i)
    {
        const u32 buffer = virtual_call(w(geometry + 8 + 4 * i), 8);
        bf::device::set_stream(context_, i, buffer, w(geometry + 24 + 4 * i));
    }
}

// 825A8FC0: every state of the draw that the device does not have yet, then the shaders, their textures and constants.
void List::states(u32 item, u32 instance)
{
    const u32 pass = w(item + item::kPass), flags = w(pass + pass::kFlags);
    const u32 vertex = w(pass + pass::kVertexShader), pixel = w(pass + pass::kPixelShader);
    put(self_ + render::kStates, values_);
    put(self_ + render::kInstance, state(value::kInstances) + (instance << 6));

    viewport();
    scissor();
    clip_planes();
    const u32 bits = state(value::kBits), color_mode = state(value::kColorMode);
    const u32 bits172 = b(values_ + value::kBits172), bits173 = b(values_ + value::kBits173);
    set<0x821623F0>(864, color_mode == kNoColor ? 0 : (bits >> 26) & 15);
    set<0x82161730>(224, bits173 & 0x40 ? 37 : 0); // lines, or the whole triangle
    set<0x82161700>(240, flags & 0x40 ? 0 : (((bits172 & 4 ? bits172 : ~bits172) << 1) & 4) | 2);
    stencil();

    u32 alpha_test = flags >> 4 & 1, pixel_object = w(pixel + shader::kObject);
    if (b(self_ + render::kMayBlend) & (flags & 0xFFFC00 ? 1 : 0))
    {
        color_blend(flags);
        const bool separate = (flags ^ flags >> 7) & 0x1FC00;
        set<0x82161B28>(272, separate);
        if (separate)
            alpha_blend(flags);
        set<0x82161760>(400, alpha_test);
        set<0x82161BC0>(416, 0);
        set<0x82161798>(256, 1);
        set<0x82162D58>(1360, 0);
    }
    else
    {
        set<0x82161798>(256, 0);
        const u32 to_mask = flags >> 5 & 1;
        if (color_mode == kNoColor && !alpha_test && !to_mask)
            pixel_object = 0;
        set<0x82162D58>(1360, to_mask);
        alpha_test |= to_mask;
        set<0x82161760>(400, alpha_test);
        if (alpha_test)
            set<0x82161BC0>(416, to_mask ? 0 : w(pass + pass::kAlphaReference));
    }

    const u32 test = b(self_ + render::kMayTestDepth) & flags >> 7 & 1;
    set<0x82161E38>(176, test);
    set<0x82162E68>(1552, test);
    set<0x82161E78>(208, flags & 4 ? bits173 >> 2 & 1 : !(flags & 1) && bits173 & 4 && flags & 0x100);

    set<0x8217B198>(cache::kPixelShader, pixel_object);
    set<0x8217B540>(cache::kVertexShader, w(vertex + shader::kObject));

    const u32 vertex_bindings = w(vertex + shader::kBindings), pixel_bindings = w(pixel + shader::kBindings);
    const u32 vertex_values = w(pass + pass::kVertexValues), pixel_values = w(pass + pass::kPixelValues);
    for (const u32 bindings : {vertex_bindings, pixel_bindings, pixel_values})
    {
        samplers(bindings);
        textures(bindings);
        textures_by_key(bindings);
    }
    shader_values(vertex_bindings, vertex_values, false);
    shader_values(pixel_bindings, pixel_values, true);
    put(self_ + render::kBound, vertex_bindings);
    put(self_ + render::kBound + 4, pixel_bindings);
    put(self_ + render::kBound + 8, vertex_values);
    put(self_ + render::kBound + 12, pixel_values);
    constants(w(vertex + shader::kConstants), false);
    constants(w(pixel + shader::kConstants), true);
    shader_textures(w(vertex + shader::kTextures), 0);
    shader_textures(w(pixel + shader::kTextures), 1);
}

void List::viewport()
{
    const u32 now = cache_ + cache::kViewport;
    u32 wanted = state(value::kViewport);
    if (w(setup_ + setup::kMode) == 1)
    {
        // It begins at 0, 0 and is cut to the size of the view. The library reads it from memory: below the stack.
        const u32 room = ctx_.r1.u32 - 0x200;
        std::memcpy(base_ + room, base_ + wanted, 24);
        put_raw(room, u64(0));
        put(room + 8, std::min(w(room + 8), w(setup_ + setup::kWidth)));
        put(room + 12, std::min(w(room + 12), w(setup_ + setup::kHeight)));
        wanted = room;
    }
    if (std::memcmp(base_ + wanted, base_ + now, 24) == 0)
        return;
    bf::device::set_viewport(context_, wanted);
    std::memmove(base_ + now, base_ + wanted, 24);
}

void List::scissor()
{
    const u32 wanted = state(value::kScissor), now = cache_ + cache::kScissor;
    set<0x82162210>(816, wanted != 0);
    if (!wanted || raw<u64>(wanted) == raw<u64>(now))
        return;
    const u32 x = h(wanted), y = h(wanted + 2);
    bf::device::set_scissor(context_, x, y, x + h(wanted + 4), y + h(wanted + 6));
    std::memmove(base_ + now, base_ + wanted, 16);
}

void List::clip_planes()
{
    const u32 count = state(value::kBits) >> 19 & 7;
    for (u32 i = 0; i < count; ++i)
        call(sub_82164460, w(kGlobalDevice), i, state(value::kPlanes) + 16 * i);
    set<0x821621B8>(704, (1u << count) - 1);
}

void List::stencil()
{
    const u32 from = state(value::kDepthStencil);
    const auto what = [&](u32 offset)
    {
        const u32 value = w(from + offset);
        return value <= 7 ? value : 0;
    };
    set<0x82161EE0>(448, b(from));
    set<0x82161F58>(528, what(4));
    set<0x82161F88>(480, what(8));
    set<0x82161FF8>(512, what(16));
    set<0x82161FC0>(496, what(12));
    set<0x821620F8>(544, b(from + 22));
    set<0x82162118>(560, b(from + 20));
    set<0x82162138>(576, b(from + 21));
}

// The ways to blend, by the bits of the pass: the color's from bit 10 on, the alpha's from bit 17 on.
struct Blend
{
    u32 op, source, dest;
};
constexpr Blend kColorBlends[] = {{0, 1, 7}, {0, 1, 1}, {1, 1, 1}, {4, 1, 1}, {0, 8, 0}, {2, 1, 1}, {3, 1, 1}};

void List::color_blend(u32 flags)
{
    const u32 bits = flags >> 10 & 127;
    if (!bits)
        return;
    const Blend &blend = kColorBlends[__builtin_ctz(bits)];
    set<0x82161828>(336, blend.op);
    set<0x821618B8>(304, blend.source);
    set<0x82161948>(320, blend.dest);
}

// The game asks for the color's bits of the last three kinds here, not for the alpha's. Kept.
void List::alpha_blend(u32 flags)
{
    const u32 bits = (flags >> 17 & 15) | (flags >> 10 & 0x70);
    if (!bits)
        return;
    const u32 kind = u32(__builtin_ctz(bits));
    const Blend &blend = kColorBlends[kind];
    set<0x821619D8>(384, blend.op);
    set<0x82161A48>(352, kind == 4 ? 10 : blend.source);
    set<0x82161AB8>(368, blend.dest);
}

// 825987B8: how the samplers read. Two states go through the library, four into the device's fetch constants.
void List::samplers(u32 bindings)
{
    const u32 entries = w(bindings + 20);
    for (u32 i = 0, n = b(bindings + 30); i < n; ++i)
    {
        const u32 from = entries + 8 * i, sampler = b(from), kept = self_ + render::kSamplers + 8 * sampler;
        const u64 all = raw<u64>(from);
        if (raw<u64>(kept) == all)
            continue;
        const u32 slots = cache_ + cache::kSamplers + cache::kSampler * sampler;
        const u32 fetch = device_ + at_device::kFetchConstants + 24 * sampler;
        const u32 min = b(from + 1), mag = b(from + 2);
        if (w(slots + 80) != min)
        {
            entry<0x82162FE0>(sampler, min);
            put(slots + 80, min);
        }
        if (w(slots + 64) != mag)
        {
            entry<0x82163188>(sampler, mag);
            put(slots + 64, mag);
        }
        const auto patch = [&](u32 slot, u32 word, u32 value, u32 shift, u32 mask)
        {
            if (w(slots + slot) == value)
                return;
            put(fetch + 4 * word, bf::device::insert(w(fetch + 4 * word), value << shift, mask));
            context_.mark_fetch(bf::device::dirty::from_top(sampler + 32));
            put(slots + slot, value);
        };
        patch(96, 3, b(from + 3), 23, 0x01800000);
        patch(0, 0, b(from + 4), 10, 0x1C00);
        patch(16, 0, b(from + 5), 13, 0xE000);
        patch(32, 0, b(from + 6), 16, 0x70000);
        put_raw(kept, all);
    }
}

// A texture for a sampler. A texture has two headers of 52 bytes: the second one reads it as linear.
void List::texture(u32 sampler, u32 texture, u32 second)
{
    const u32 slot = cache_ + cache::kTextures + 4 * sampler, flag = cache_ + cache::kTextureFlags + sampler;
    if (w(slot) == texture && b(flag) == second) [[likely]]
        return;
    u32 header;
    if (texture)
    {
        const bool has = second && (virtual_call(texture, 12) & 0xFF);
        header = texture + (has ? 104 : 52);
    }
    else
    {
        const u32 stand_in = virtual_call(w(kRenderer), 17);
        header = stand_in ? virtual_call(stand_in, 13) : 0;
    }
    bf::device::set_texture(context_, sampler, header, bf::device::dirty::from_top(sampler + 32));
    put(slot, texture);
    base_[flag] = u8(second);
}

// 825A4F08
void List::textures(u32 bindings)
{
    const u32 second = b(values_ + value::kBits173) & 8 && !b(settings_ + 206), list = w(bindings + 8);
    for (u32 i = 0, n = b(bindings + 27); i < n; ++i)
        texture(b(list + 140 * i), w(list + 140 * i + 132), second);
}

// 82598A68
void List::textures_by_key(u32 bindings)
{
    const u32 have = b(self_ + render::kTextures), table = w(values_ + value::kTextureTable), list = w(bindings + 16);
    const u32 second = b(values_ + value::kBits173) & 8 && !b(settings_ + 206);
    for (u32 i = 0, n = have ? b(bindings + 29) : 0; i < n; ++i)
    {
        const u32 wanted = list + 40 * i, key = raw<u32>(wanted + 32);
        for (u32 k = 0; k < have; ++k)
        {
            if (raw<u32>(table + 8 * k) != key)
                continue;
            texture(h(wanted + 36), w(table + 8 * k + 4), second);
            break;
        }
    }
}

// 8259D0B0
void List::shader_textures(u32 list, u32 side)
{
    if (!list)
        return;
    const u32 second = b(values_ + value::kBits173) & 8 && !b(settings_ + 206), lights = state(value::kLights);
    for (u32 i = 0, n = w(list) & 0x3FFFFFFF; i < n; ++i)
    {
        const u32 use = list + 4 + 4 * i, kind = b(use);
        texture(b(use + 2), kind == 36 ? w(lights + 392) : kind == 49 ? w(setup_ + setup::kTexture) : w(lights + 388), second);
    }
    put(self_ + render::kSamplerLists + 4 * side, list);
}

void List::send_constants(u32 first, u32 count, bool pixel, u64 dirty)
{
    const u32 area = pixel ? at_device::kPixelConstants : at_device::kVertexConstants;
    std::memcpy(base_ + device_ + area + 16 * first, base_ + self_ + render::kConstants, 16 * count);
    guest_.or64(device_ + (pixel ? at_device::kPixelConstantsDirty : at_device::kVertexConstantsDirty), dirty);
}

// 8259D290: the constants that the material gives: the fixed ones of `values`, then the named ones of it or of the shader.
void List::shader_values(u32 bindings, u32 values, bool pixel)
{
    const u32 named = b(values + 28) ? values : bindings, fixed = b(values + 26), count = b(named + 28), total = fixed + count;
    if (!total)
        return;
    const u32 first = b(bindings + 25);
    u32 out = self_ + render::kConstants;
    copy(out, w(values + 4), fixed);
    out += 16 * fixed;
    const u32 overrides = b(self_ + render::kOverrides), table = w(values_ + value::kOverrideTable), list = w(named + 12);
    for (u32 i = 0; i < count; ++i, out += 16)
    {
        const u32 one = list + 56 * i, id = raw<u32>(one + 32);
        u32 k = 0;
        while (k < overrides && raw<u32>(table + 8 * k) != id)
            ++k;
        store(out, k < overrides ? load(w(table + 8 * k + 4)) : load_any(one + 40));
    }
    const u32 group = first >> 2, span = std::min(((first + total - 1) >> 2) - group, 63u);
    send_constants(first, total, pixel, u64(std::int64_t(u64(1) << 63) >> span) >> group);
}

// 825A7E10: what a shader wants to know of the draw. The same list as last time is left out while no state changed that it
// depends on.
void List::constants(u32 list, bool pixel)
{
    if (!list)
        return;
    const u32 last = self_ + render::kLastConstants + (pixel ? 4 : 0), entries = h(list);
    if (w(last) == list && b(settings_ + (pixel ? 212 : 207)))
    {
        u64 needed = 0;
        for (u32 i = 0; i < entries; ++i)
            needed |= raw<u64>(kKindStates + 8 * b(list + 4 + 4 * i));
        if (!(raw<u64>(self_ + render::kChanged) & needed))
            return;
    }
    u32 registers = h(list + 2);
    // A list that ends with the bones takes as many as there are.
    if (b(settings_ + 201) && b(list + 4 * entries) == 21)
        registers += h(values_ + value::kBones) - 180;
    for (u32 i = 0; i < entries; ++i)
    {
        const u32 one = list + 4 + 4 * i;
        constant(self_ + render::kConstants + 16 * b(one + 1), b(one), b(one + 2));
    }
    const u32 span = std::min(((registers - 1) >> 2) & 127, 63u);
    send_constants(0, registers, pixel, u64(std::int64_t(u64(1) << 63) >> span));
    put(last, list);
}

// BF_RENDER_BONES=1: the draw that takes these bones is told when its shader is known (bind_record.cpp).
[[gnu::noinline]] void List::look_at_bones(u32 out, u32 from, u32 vectors) const
{
    if (bf::device::break_these_bones())
        for (u32 i = 0; i < 4 * vectors; ++i)
            put(out + 4 * i, 0xDE831234u);
    bf::device::t_broken_bones = bf::device::find_broken(base_ + out, from, vectors);
}

// 825A5AA8: one constant by its kind.
void List::constant(u32 out, u32 kind, u32 index)
{
    const auto one = [&](u32 from) { store(out, load(from)); };
    const auto matrix_of = [&](const Matrix &m, bool turned) { store(out, turned ? transposed(m) : m); };
    // A sum of the vector unit takes numbers close to nothing as 0. Whatever was called last may have switched that off.
    const auto sums = [&] { ctx_.fpscr.EnableFlushMode(); };
    // The first words of sixteen bytes at any address, the rest 0.
    const auto words = [&](u32 from, u32 count)
    {
        const __m128i all = load_any(from);
        store(out, count == 2 ? _mm_move_epi64(all) : _mm_srli_si128(_mm_slli_si128(all, 4), 4));
    };
    const u32 view = w(self_ + render::kInstance);
    switch (kind)
    {
    case 0: return matrix_of(matrix(state(value::kWorld)), true);
    case 1: return copy(out, state(value::kWorld), 4);
    case 2:
    case 3: return sums(), matrix_of(times(matrix(state(value::kWorld)), matrix(state(value::kProjection))), kind == 2);
    case 4:
    case 5: return sums(), matrix_of(times(times(matrix(view), matrix(state(value::kWorld))), matrix(state(value::kProjection))), kind == 4);
    case 6: return matrix_of(matrix(view), true);
    case 7: return copy(out, view, 4);
    case 20: return words(state(value::kViewport) + 16, 2);
    case 21:
        copy(out, state(value::kBoneVectors), h(values_ + value::kBones));
        if (bf::device::look_at_bones()) [[unlikely]]
            look_at_bones(out, state(value::kBoneVectors), h(values_ + value::kBones));
        return;
    case 22: return one(state(value::kVector));
    case 23: return one(self_ + render::kSource);
    case 24: return one(self_ + render::kSource + 16);
    case 51: return one(self_ + render::kSource + 32);
    case 25: return one(state(value::kElements) + 64 * index);
    case 26: return one(state(value::kElements) + 64 * index + 16);
    case 27: return one(state(value::kLights) + 256);
    case 28: return one(state(value::kLights) + 272);
    case 29: return one(state(value::kLights) + 320);
    case 30: return one(state(value::kLights) + 336);
    case 31: return one(state(value::kLights) + 288);
    case 32: return one(state(value::kLights) + 304);
    case 33:
        if (w(state(value::kLights) + 388))
            return matrix_of(matrix(state(value::kLights) + 64 * index), true);
        for (u32 i = 0; i < 4; ++i)
            store(out + 16 * i, load(kNoLight[i]));
        return;
    case 34: return one(state(value::kLights) + 352);
    case 37: return one(state(value::kLights) + 368);
    case 38: return words(state(value::kFirst) + 48, 2);
    case 39: return one(state(value::kFirst));
    case 40: return one(state(value::kFirst) + 16);
    case 41: return one(state(value::kFirst) + 32);
    case 42: return words(state(value::kFirst) + 60, 3);
    case 43: return one(state(value::kSecond));
    case 44: return one(state(value::kSecond) + 16);
    case 45: return one(state(value::kSecond) + 32);
    case 46:
    {
        const u32 from = state(value::kSecond), last = raw<u32>(from + 64);
        one(from + 48);
        return put_raw(out + 12, last);
    }
    case 47: return words(state(value::kSecond) + 68, 3);
    case 48: return store(out, load_any(state(value::kSecond) + 80));
    case 50: return store(out, load_any(values_ + value::kQuad));
    case 52: return store(out, _mm_cvtsi32_si128(int(raw<u32>(values_ + value::kNumber))));
    default: return;
    }
}

// 825B79B0: a draw for each instance, of which only the constants of its matrix are new (8259B928).
void List::draw_instances(u32 item, u32 single)
{
    const u32 list = w(w(w(item + item::kPass) + pass::kVertexShader) + shader::kConstants), entries = h(list);
    u32 kinds[4], many = 0, first = ~0u;
    for (u32 i = 0; i < entries; ++i)
    {
        const u32 one = list + 4 + 4 * i, kind = b(one);
        if (kind < 4 || kind > 7)
            continue;
        if (many == 4)
            return call(sub_825B79B0, self_, 0, item); // it makes room for more
        if (!many)
            first = b(one + 1);
        kinds[many++] = kind;
    }
    const u32 registers = 4 * many, group = first >> 2;
    const u32 span = std::min((((registers + first - 1) >> 2) - group) & 127, 63u);
    const u64 dirty = group & 64 ? 0 : u64(std::int64_t(u64(1) << 63) >> span) >> (group & 63);
    const Matrix world = matrix(state(value::kWorld)), projection = matrix(state(value::kProjection));
    const u32 matrices = state(value::kInstances);
    for (u32 instance = 0, n = h(values_ + value::kCount); instance < n; ++instance)
    {
        const u32 from = matrices + 64 * instance;
        ctx_.fpscr.EnableFlushMode(); // as in constant()
        for (u32 i = 0; i < many; ++i)
        {
            const u32 out = self_ + render::kConstants + 64 * i;
            switch (kinds[i])
            {
            case 4: store(out, transposed(times(times(matrix(from), world), projection))); break;
            case 5: store(out, times(times(matrix(from), world), projection)); break;
            case 6: store(out, transposed(matrix(from))); break;
            default: copy(out, from, 4); break;
            }
        }
        if (many)
            send_constants(first, registers, false, dirty);
        draw_one(item, single);
    }
}

// 82598298
void List::draw_one(u32 item, u32 single)
{
    static constexpr u8 kTypes[8] = {1, 2, 3, 4, 4, 6, 8, 13};
    const u32 topology = b(item + item::kTopology), type = topology < 8 ? kTypes[topology] : 4;
    const u32 each = w(kPrimitiveVertices + 8 * type), more = w(kPrimitiveVertices + 8 * type + 4);
    const u32 instances = single ? 1 : w(item + item::kInstances), source = b(item + item::kSource);
    const u32 vertices = each * h(item + item::kPrimitives) * instances + more;
    ctx_.r3.u64 = device_;
    ctx_.r4.u64 = type;
    if (source == 0)
    {
        ctx_.r5.u64 = 0;
        ctx_.r6.u64 = w(item + item::kStart);
        ctx_.r7.u64 = vertices;
        return drawing_call(library::kDrawIndexedVertices, ctx_, base_);
    }
    if (source == 1)
    {
        // A stream may begin where the draw begins.
        const u32 kinds = w(item + item::kStreams) + 89;
        bool begins = false;
        for (u32 i = 0, n = b(w(item + item::kGeometry)); i < n; ++i)
            begins |= b(kinds + i) == 1;
        ctx_.r5.u64 = begins ? 0 : w(item + item::kStart);
        ctx_.r6.u64 = vertices;
        return drawing_call(library::kDrawVertices, ctx_, base_);
    }
    ctx_.r5.u64 = each * instances + more;
    ctx_.r6.u64 = w(item + item::kVertices);
    ctx_.r7.u64 = b(item + item::kStride);
    drawing_call(library::kDrawVerticesUP, ctx_, base_);
}

} // namespace

void draw_lists_ours(bool ours) { games_own() = !ours; }

void draw_lists_start(bool ours)
{
    const char *const text = std::getenv("BF_DRAW_LIST");
    if (!text || !*text)
        draw_lists_ours(ours);
    write_log(LogLevel::info, "render: the lists of draws go through {} loop", games_own() ? "the game's" : "our");
}

bool knows_list(const PPCContext &ctx, u8 *base) { return List::knows(base, ctx.r3.u32); }

void draw_list(PPCContext &ctx, u8 *base)
{
    if (!List::knows(base, ctx.r3.u32))
        return __imp__sub_825B8ED0(ctx, base);
    const u32 count = ctx.r4.u32, items = ctx.r5.u32, kind = ctx.r6.u32;
    List list(ctx, base);
    list.draw(count, items, kind);
}

} // namespace bf::app::render

// 825B8ED0(context, count, items, kind). Reborn's hook of it calls this (patch 0075).
REX_EXTERN(bf_draw_list);
REX_FUNC(bf_draw_list)
{
    const bool own = games_own().load(std::memory_order_relaxed);
    PPCFunc *const function = own ? __imp__sub_825B8ED0 : draw_list;
    if (watched().looks()) [[unlikely]]
        look(ctx, base);
    if (watched().time) [[unlikely]]
        return timed(function, own, ctx, base);
    function(ctx, base);
}

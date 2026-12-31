// What the views of a frame see of a level's static instances (trees, houses, rocks), on the host: the walk of their
// tree (0x825C3A80) and the check of each instance that a walk found (0x825CBAF8 with 0x825CA8C8).
//
// THE GAME'S WAY
//
// One job for each view (the player's, the shadows', the water's) walks a tree of spheres over all instances and sets
// a bit for each one that lies in its frustum and is not too far away. A few jobs then take the instances 32 at a time,
// turn the bits of all views into one mask for each instance and check it once more: its size on the screen, the depth
// of what stands before it, the side of the water it is on. What is left goes to the list that the renderer draws.
//
// The console's code has both written out for its 128 vector registers, the second one for 128 instances after each
// other: 17,800 lines of generated code, and 5,000 instructions for one instance. Measured on Guadalcanal on 24 Dec
// 2026 (docs/r2d/speed.md): 0.87 of 8.5 ms of processor time a frame, a tenth of all.
//
// Here the same sums are done in the same order, so the same instances come out, bit for bit: for eight corners at
// once where the game does one after the other, and for an instance only what is asked of it. A sum that the game does
// twice is done once. port/app/tests/host_test.cpp runs both over random levels.
//
// Left to the game's own code: an instance that only shadows are left for while there is a depth to test against. The
// game follows its shadow down to the ground then (0x825C5C50). And a view with more than 16 frustums, which would read
// past its own table in the game as well.
//
// BF_VISIBILITY=game gives the game's own functions, to compare. BF_DEV_VISIBILITY=check runs both for each view and
// each instance and says in the log what differs. BF_DEV_VISIBILITY=count writes how many there are and what became of
// them.
//
// WHERE THINGS LIE
//
// A node of the tree, 16 bytes: +0 how many nodes further the second child lies (the first one is the next node), or
// the highest bit and the instance; +4 the distance from which on it is not drawn; +8 its sphere, the center in
// sixteenths and the radius in quarters, half a word each. A box, 40 bytes: nine half floats of its three axes, half a
// word of its height in thirty seconds, three half floats for each of its two ends in its own space, two floats of its
// place.
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>

#include <smmintrin.h>

#include <bf/reborn/log.h>
#include <bf/runtime/context.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

#include "visibility.h"

REX_EXTERN(__imp__sub_825C3A80); // (walk): the game's walk for one view
REX_EXTERN(__imp__sub_825CBAF8); // (job): the game's check of all instances
REX_EXTERN(__imp__sub_825CA8C8); // (job, views, instance, list): the game's check of one

namespace bf::visibility
{

Counts g_counts;
std::atomic<float> g_farther{1.0f};

Watch watched()
{
    static const Watch watch = []
    {
        const char *value = std::getenv("BF_DEV_VISIBILITY");
        if (!value)
            return Watch::nothing;
        return std::strcmp(value, "check") == 0   ? Watch::check
               : std::strcmp(value, "count") == 0 ? Watch::count
                                                  : Watch::nothing;
    }();
    return watch;
}

bool games_own()
{
    static const bool games = []
    {
        const char *value = std::getenv("BF_VISIBILITY");
        return value && std::strcmp(value, "game") == 0;
    }();
    return games;
}

void say_counts()
{
    using Clock = std::chrono::steady_clock;
    static std::mutex mutex;
    static Clock::time_point last = Clock::now();
    static u64 ticks = __builtin_ia32_rdtsc();
    const std::unique_lock lock(mutex, std::try_to_lock);
    if (!lock || Clock::now() - last < std::chrono::seconds(10))
        return;
    const double seconds = std::chrono::duration<double>(Clock::now() - last).count();
    const u64 now = __builtin_ia32_rdtsc();
    const double per_ms = double(now - ticks) / (seconds * 1000.0);
    const auto rate = [&](std::atomic<u64> &count) { return double(count.exchange(0)) / seconds; };
    const double walks = rate(g_counts.walks), walk_ms = rate(g_counts.walk_ticks) / per_ms;
    const double jobs = rate(g_counts.jobs), job_ms = rate(g_counts.job_ticks) / per_ms;
    const double instances = rate(g_counts.instances), seen = rate(g_counts.seen), asked = rate(g_counts.asked);
    const double pictures = rate(g_counts.pictures), picture_ms = rate(g_counts.picture_ticks) / per_ms;
    const double triangles = rate(g_counts.triangles);
    REXLOG_INFO("Visibility, a second: {:.0f} walks in {:.2f} ms, {:.0f} jobs in {:.2f} ms, {:.0f} instances, "
                "{:.0f} seen, {:.0f} asked of the game; {:.0f} pictures of distances with {:.0f} triangles in {:.2f} ms; "
                "wrong until now: {} walks, {} instances, {} places",
                walks, walk_ms, jobs, job_ms, instances, seen, asked, pictures, triangles, picture_ms,
                g_counts.wrong_walks.load(), g_counts.wrong_instances.load(), g_counts.wrong_places.load());
    last = Clock::now();
    ticks = now;
}

} // namespace bf::visibility

namespace
{

using namespace bf::visibility;

constexpr u32 kLeaf = 0x80000000u;
constexpr u32 kNodeSize = 16, kBoxSize = 40, kItemSize = 12, kSeenSize = 16;
constexpr u32 kBitsSize = 8192;
constexpr u32 kInFront = 0x40000000u, kBehind = 0x80000000u; // the sides of the plane

u32 load16(const u8 *at) { return u32(at[0]) << 8 | at[1]; }

template <int Lane>
float lane(__m128 v)
{
    return _mm_cvtss_f32(all_of<Lane>(v));
}

// The game's sum of three products: the first two, then the third.
float dot3(__m128 a, __m128 b)
{
    const __m128 each = _mm_mul_ps(a, b);
    return _mm_cvtss_f32(_mm_add_ss(_mm_add_ss(each, _mm_movehdup_ps(each)), _mm_movehl_ps(each, each)));
}

bool is_below(float value) { return std::signbit(value); }

// The distances to planes, in each lane one: the game's sum of four products is that of the first two and the last two.
__m128 distances(__m128 plane_x, __m128 plane_y, __m128 plane_z, __m128 plane_w, __m128 x, __m128 y, __m128 z)
{
    return _mm_add_ps(_mm_add_ps(_mm_mul_ps(plane_x, x), _mm_mul_ps(plane_y, y)),
                      _mm_add_ps(_mm_mul_ps(plane_z, z), plane_w));
}

int which(__m128 mask) { return _mm_movemask_ps(mask); }

// Half floats, one in the lower half of each lane and nothing above it. The console's have no infinity: the largest
// exponent is a number like the others. The smallest one is zero: denormals count as zero here (the flush mode).
__m128 from_halves(__m128i halves)
{
    const __m128i sign = _mm_slli_epi32(_mm_and_si128(halves, _mm_set1_epi32(0x8000)), 16);
    const __m128i size = _mm_slli_epi32(_mm_and_si128(halves, _mm_set1_epi32(0x7FFF)), 13);
    return _mm_or_ps(_mm_mul_ps(_mm_castsi128_ps(size), _mm_set1_ps(0x1p112f)), _mm_castsi128_ps(sign));
}

// Half words of the game to the lower halves of the lanes: where each lies in the sixteen bytes, -1 for none.
template <int A, int B, int C, int D>
__m128i pick(__m128i bytes)
{
    constexpr auto low = [](int at) { return char(at < 0 ? -1 : at + 1); };
    constexpr auto high = [](int at) { return char(at < 0 ? -1 : at); };
    return _mm_shuffle_epi8(bytes, _mm_setr_epi8(low(A), high(A), -1, -1, low(B), high(B), -1, -1, //
                                                 low(C), high(C), -1, -1, low(D), high(D), -1, -1));
}

__m128i load_bytes(const u8 *at) { return _mm_loadu_si128(reinterpret_cast<const __m128i *>(at)); }

float box_height(const u8 *box) { return float(i16(load16(box + 18))) * (1.0f / 32.0f); }

// ---------------------------------------------------------------------------------------------------------------------
// The walk

// A box with its axes and its place in the world, one of them in each vector.
struct Box
{
    __m128 x_axis, y_axis, z_axis, place;
    __m128 low, high; // its ends in its own space

    explicit Box(const u8 *at)
    {
        const __m128i first = load_bytes(at), middle = load_bytes(at + 12), last = load_bytes(at + 16);
        x_axis = from_halves(pick<0, 2, 4, -1>(first));
        y_axis = from_halves(pick<6, 8, 10, -1>(first));
        z_axis = from_halves(pick<0, 2, 4, -1>(middle));
        low = from_halves(pick<8, 10, 12, -1>(middle));
        high = from_halves(pick<10, 12, 14, -1>(last));
        place = _mm_setr_ps(load_float(at + 32), box_height(at), load_float(at + 36), 0.0f);
    }
};

// The box's bounds along the world's axes, for ends of it in its own space.
void bounds(const Box &box, __m128 low, __m128 high, __m128 &least, __m128 &most)
{
    const __m128 size = _mm_sub_ps(high, low);
    __m128 corner = _mm_add_ps(_mm_mul_ps(all_of<2>(low), box.z_axis), box.place);
    corner = _mm_add_ps(_mm_mul_ps(all_of<1>(low), box.y_axis), corner);
    corner = _mm_add_ps(_mm_mul_ps(all_of<0>(low), box.x_axis), corner);
    least = most = corner;
    const auto along = [&](__m128 axis, __m128 length)
    {
        const __m128 whole = _mm_mul_ps(length, axis), back = _mm_cmplt_ps(axis, _mm_setzero_ps());
        least = _mm_add_ps(least, _mm_and_ps(back, whole));
        most = _mm_add_ps(most, _mm_andnot_ps(back, whole));
    };
    along(box.x_axis, all_of<0>(size));
    along(box.y_axis, all_of<1>(size));
    along(box.z_axis, all_of<2>(size));
}

// The game's frustum, 384 bytes: +0 three axes, +64 its bounds in the world, +224 the eye, +240 six planes (outside is
// above zero), +336 for each plane the corner of a box that lies deepest inside (1 for the high end of x, 2 of y, 4 of
// z), +368 whether it looks along the third axis or against it.
struct Frustum
{
    __m128 axes[3], eye, low, high, planes[6], turn;
    __m128 x[2], y[2], z[2], w[2];             // the planes by their numbers: the first four, then the last two twice
    __m128 high_x[2], high_y[2], high_z[2];    // whether that corner has the high end
    bool usable = true;

    explicit Frustum(const u8 *at)
    {
        for (int i = 0; i < 3; ++i)
            axes[i] = load_words(at + 16 * i);
        low = load_words(at + 64);
        high = load_words(at + 80);
        eye = load_words(at + 224);
        turn = _mm_castsi128_ps(_mm_set1_epi32(int(u32(at[368] & 1) << 31)));
        alignas(16) u32 corners[8];
        for (int i = 0; i < 6; ++i)
        {
            planes[i] = load_words(at + 240 + 16 * i);
            corners[i] = load32(at + 336 + 4 * i);
            usable = usable && corners[i] < 8;
        }
        corners[6] = corners[4];
        corners[7] = corners[5];
        for (int half = 0; half < 2; ++half)
        {
            __m128 a = planes[4 * half], b = planes[4 * half + 1];
            __m128 c = planes[half ? 4 : 2], d = planes[half ? 5 : 3];
            _MM_TRANSPOSE4_PS(a, b, c, d);
            x[half] = a, y[half] = b, z[half] = c, w[half] = d;
            const __m128i corner = _mm_load_si128(reinterpret_cast<const __m128i *>(corners + 4 * half));
            const auto has = [corner](int bit)
            {
                const __m128i asked = _mm_set1_epi32(bit);
                return _mm_castsi128_ps(_mm_cmpeq_epi32(_mm_and_si128(corner, asked), asked));
            };
            high_x[half] = has(1), high_y[half] = has(2), high_z[half] = has(4);
        }
    }

    // Whether a box may be seen: not outside of the three planes that face it, and its bounds meet those of the frustum
    // (0x82620860).
    bool sees(const Box &box) const
    {
        const __m128 x_low = _mm_mul_ps(box.x_axis, all_of<0>(box.low));
        const __m128 y_low = _mm_mul_ps(box.y_axis, all_of<1>(box.low));
        const __m128 z_low = _mm_mul_ps(box.z_axis, all_of<2>(box.low));
        const __m128 x_high = _mm_mul_ps(box.x_axis, all_of<0>(box.high));
        const __m128 y_high = _mm_mul_ps(box.y_axis, all_of<1>(box.high));
        const __m128 z_high = _mm_mul_ps(box.z_axis, all_of<2>(box.high));
        const __m128 both = _mm_add_ps(_mm_add_ps(_mm_add_ps(x_high, y_high), z_high),
                                       _mm_add_ps(_mm_add_ps(x_low, y_low), z_low));
        const __m128 middle = _mm_add_ps(_mm_mul_ps(_mm_set1_ps(0.5f), both), _mm_sub_ps(box.place, eye));
        const __m128 facing[3] = {planes[4 + is_below(dot3(middle, axes[1]))],
                                  planes[2 + is_below(dot3(middle, axes[0]))],
                                  planes[0 + is_below(dot3(_mm_xor_ps(middle, turn), axes[2]))]};
        for (const __m128 &plane : facing)
        {
            __m128 corner = _mm_add_ps(box.place, is_below(dot3(plane, box.x_axis)) ? x_high : x_low);
            corner = _mm_add_ps(corner, is_below(dot3(plane, box.y_axis)) ? y_high : y_low);
            corner = _mm_add_ps(corner, is_below(dot3(plane, box.z_axis)) ? z_high : z_low);
            const __m128 each = _mm_mul_ps(plane, corner);
            if ((lane<0>(each) + lane<1>(each)) + (lane<2>(each) + lane<3>(plane)) > 0.0f)
                return false;
        }
        __m128 least, most;
        bounds(box, box.low, box.high, least, most);
        const __m128 apart = _mm_max_ps(_mm_sub_ps(low, most), _mm_sub_ps(least, high));
        return (which(_mm_cmplt_ps(apart, _mm_setzero_ps())) & 7) == 7;
    }

    // Whether the bounds of the box's part above its own ground meet the frustum (in 0x825C2F20).
    bool sees_bounds(const Box &box) const
    {
        const auto above = [](__m128 end) { return _mm_max_ps(end, _mm_blend_ps(end, _mm_setzero_ps(), 2)); };
        __m128 least, most;
        bounds(box, above(box.low), above(box.high), least, most);
        int inside = 0xF;
        for (int half = 0; half < 2; ++half)
        {
            const __m128 deepest = distances(x[half], y[half], z[half], w[half],
                                             _mm_blendv_ps(all_of<0>(least), all_of<0>(most), high_x[half]),
                                             _mm_blendv_ps(all_of<1>(least), all_of<1>(most), high_y[half]),
                                             _mm_blendv_ps(all_of<2>(least), all_of<2>(most), high_z[half]));
            inside &= which(_mm_cmplt_ps(deepest, _mm_setzero_ps()));
        }
        return inside == 0xF;
    }
};

struct Walk
{
    const u8 *base;
    u32 nodes, boxes;
    u8 *bits;
    __m128 eye;
    bool bounds_too; // a shadow's view: the bounds of a box count as well
    float nearer = 0.0125f / g_farther.load(std::memory_order_relaxed); // the game's 1/80, and the menu's distance
    Frustum frustum;

    Walk(const u8 *memory, const u8 *at, u8 *to)
        : base(memory), nodes(load32(at + 804)), boxes(load32(at + 808)), bits(to), eye(load_words(at + 768)),
          bounds_too(load32(at + 864) != ~0u), frustum(at)
    {
    }
};

struct Node
{
    __m128 sphere; // the center and the radius
    float farthest;
    u32 next;

    Node(const Walk &walk, u32 index)
    {
        const __m128i all = load_bytes(walk.base + u32(walk.nodes + index * kNodeSize));
        // Half words in the upper halves of the lanes, so that they keep their sign.
        const __m128i to_lanes = _mm_setr_epi8(-1, -1, 9, 8, -1, -1, 11, 10, -1, -1, 13, 12, -1, -1, 15, 14);
        sphere = _mm_mul_ps(_mm_cvtepi32_ps(_mm_shuffle_epi8(all, to_lanes)),
                            _mm_setr_ps(0x1p-20f, 0x1p-20f, 0x1p-20f, 0x1p-18f));
        const __m128i two_words = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, -1, -1, -1, -1, -1, -1, -1, -1);
        const __m128i words = _mm_shuffle_epi8(all, two_words);
        next = u32(_mm_cvtsi128_si32(words));
        farthest = _mm_cvtss_f32(_mm_castsi128_ps(_mm_shuffle_epi32(words, 1)));
    }

    bool is_leaf() const { return (next & kLeaf) != 0; }

    // Whether it lies past its own distance (in 0x825C3368).
    bool too_far(const Walk &walk) const
    {
        const __m128 away = _mm_sub_ps(walk.eye, sphere);
        const float square = dot3(away, away), radius = lane<3>(sphere);
        if (!(square > radius + 1.0f))
            return false;
        const float root = _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(square)));
        return walk.nearer * (square * (1.0f / root)) - radius > farthest;
    }
};

// The nodes that are left to visit. A tree of the game is some twenty deep.
class Later
{
public:
    bool empty() const { return m_count == 0; }
    bool full() const { return m_count == std::size(m_nodes); }
    void add(u32 node) { m_nodes[m_count++] = node; }
    u32 take() { return m_nodes[--m_count]; }

private:
    u32 m_nodes[64];
    u32 m_count = 0;
};

void set_bit(const Walk &walk, u32 instance)
{
    walk.bits[(instance >> 3) & (kBitsSize - 1)] |= u8(1u << (instance & 7));
}

// A leaf that the walk came to. `crosses`: its sphere is not wholly inside of the planes.
void visit_leaf(const Walk &walk, u32 instance, bool crosses)
{
    if (crosses || walk.bounds_too)
    {
        const Box box(walk.base + u32(walk.boxes + instance * kBoxSize));
        if (crosses && !walk.frustum.sees(box))
            return;
        if (walk.bounds_too && !walk.frustum.sees_bounds(box))
            return;
    }
    set_bit(walk, instance);
}

// A part of the tree that lies wholly inside of the planes (0x825C3368, 0x825C2F20).
void walk_inside(const Walk &walk, u32 index)
{
    Later later;
    for (;;)
    {
        const Node node(walk, index);
        if (!node.too_far(walk))
        {
            if (!node.is_leaf())
            {
                if (later.full())
                    walk_inside(walk, index + node.next);
                else
                    later.add(index + node.next);
                ++index;
                continue;
            }
            visit_leaf(walk, node.next & ~kLeaf, false);
        }
        if (later.empty())
            return;
        index = later.take();
    }
}

// The whole tree (0x825C38C8, 0x825C3730).
void walk_tree(const Walk &walk, u32 index)
{
    const Frustum &f = walk.frustum;
    Later later;
    for (;;)
    {
        const Node node(walk, index);
        const __m128 x = all_of<0>(node.sphere), y = all_of<1>(node.sphere), z = all_of<2>(node.sphere);
        const __m128 radius = all_of<3>(node.sphere), inner = _mm_sub_ps(_mm_setzero_ps(), radius);
        const __m128 first = distances(f.x[0], f.y[0], f.z[0], f.w[0], x, y, z);
        const __m128 last = distances(f.x[1], f.y[1], f.z[1], f.w[1], x, y, z);
        // Both only where the planes hold no numbers. The game takes such a node for one that crosses them, and such a
        // leaf for one that lies inside.
        const bool outside = which(_mm_or_ps(_mm_cmpnle_ps(first, radius), _mm_cmpnle_ps(last, radius))) != 0;
        const bool inside = which(_mm_and_ps(_mm_cmpnge_ps(first, inner), _mm_cmpnge_ps(last, inner))) == 0xF;
        if (inside && (!outside || node.is_leaf()))
            walk_inside(walk, index);
        else if (inside == outside)
        {
            if (!node.is_leaf())
            {
                if (later.full())
                    walk_tree(walk, index + node.next);
                else
                    later.add(index + node.next);
                ++index;
                continue;
            }
            if (!node.too_far(walk))
                visit_leaf(walk, node.next & ~kLeaf, true);
        }
        if (later.empty())
            return;
        index = later.take();
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// The check of the instances

constexpr u32 kMostViews = 16;
constexpr u32 kTaken = 32;     // instances at a time, as in the game
constexpr u32 kGiveFrom = 128; // as many go to the renderer's list at once

// In a job, 63,552 bytes. The game's stack frame of 0x825CBAF8 is kept for the calls of its own check.
constexpr u32 kViewBits = 528, kItems = 592, kEnabled = 596, kSeenList = 600, kKeep = 604, kViewCount = 612,
              kItemCount = 616, kBoxes = 63356, kThreshold = 63364, kSeenCount = 63376, kDepth = 63380, kWidth = 63384,
              kHeight = 63386, kCounters = 63396, kCursor = 63464, kTimes = 63472, kPlane = 63520, kPlaneTest = 63536;
constexpr u32 kFrame = 5552, kFrameList = 1264, kFrameRoom = 1280;

enum class Found
{
    nothing,
    seen,
    ask // the game's own code has to say
};

// The cube that the game makes of a box: from the least number of one end to the largest of the other.
struct Cube
{
    __m128 low, high;
    __m128 y, z; // for four corners: y changes slower than z
};

// One number for each corner: x is low for the first four and high for the others.
struct Corners
{
    __m128 first, last;
};

// The corners in the world or on the screen, one number of them: `axes` has that number of the three axes and of the
// place.
Corners corners(__m128 axes, const Cube &cube)
{
    const __m128 x = all_of<0>(axes), place = all_of<3>(axes);
    const __m128 y = _mm_mul_ps(all_of<1>(axes), cube.y), z = _mm_mul_ps(all_of<2>(axes), cube.z);
    const auto sum = [&](__m128 end)
    { return _mm_add_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(x, end), y), z), place); };
    return {sum(cube.low), sum(cube.high)};
}

struct Job
{
    u8 *base;
    u32 items, boxes, enabled, keep, count;
    float threshold;
    __m128 screen[3][4]; // x, y and w of the four rows of the view times the projection
    __m128 eye;
    u32 depth, width; // of the depth picture: its address or 0, and its width
    __m128 cells;
    __m128i last_cells;
    __m128 plane[4];
    bool plane_test;
    __m128 stale[8]; // what the game takes for the corners with the eye inside of the instance
    u32 flags, groups;
    // The game's counts of its depth tests: none, one to three columns, more, those that begin at a multiple of four,
    // others.
    std::array<u32, 7> counters{};

    Job(const PPCContext &ctx, u8 *memory, const u8 *at)
        : base(memory), items(load32(at + kItems)), boxes(load32(at + kBoxes)), enabled(load32(at + kEnabled)),
          keep(load32(at + kKeep)), count(load32(at + kViewCount)), threshold(load_float(at + kThreshold)),
          eye(load_words(at + 64)), plane_test(at[kPlaneTest] != 0)
    {
        for (int row = 0; row < 4; ++row)
        {
            const __m128 numbers = load_words(at + 16 * row);
            screen[0][row] = all_of<0>(numbers);
            screen[1][row] = all_of<1>(numbers);
            screen[2][row] = all_of<3>(numbers);
        }
        for (auto &row : screen)
            row[3] = _mm_and_ps(row[3], _mm_castsi128_ps(_mm_setr_epi32(0, 0, 0, -1))); // for the place alone
        const u32 height = load16(at + kHeight);
        depth = load32(at + kDepth);
        width = load16(at + kWidth);
        cells = _mm_setr_ps(float(width), float(height), float(width), float(height));
        last_cells = _mm_setr_epi32(int(width - 1), int(height - 1), int(width - 1), int(height - 1));
        const __m128 side = load_words(at + kPlane);
        plane[0] = all_of<0>(side), plane[1] = all_of<1>(side);
        plane[2] = all_of<2>(side), plane[3] = all_of<3>(side);
        const PPCVRegister *const left_behind[8] = {&ctx.v121, &ctx.v120, &ctx.v119, &ctx.v118,
                                                    &ctx.v117, &ctx.v115, &ctx.v114, &ctx.v116};
        for (int i = 0; i < 8; ++i)
        {
            const __m128 turned = _mm_load_ps(left_behind[i]->f32); // the last word is in the lowest lane there
            stale[i] = _mm_shuffle_ps(turned, turned, _MM_SHUFFLE(0, 1, 2, 3));
        }
        flags = 15u << count;
        groups = (1u << count) - 1;
    }

    // Whether nothing in the rectangle (left, top, right, bottom, from 0 to 1) lies as far away as `nearest`, so that
    // the instance is hidden (0x825C3B70). An empty rectangle hides nothing.
    bool hidden(__m128 rectangle, float nearest)
    {
        const __m128i at = _mm_min_epu32(_mm_cvttps_epi32(_mm_mul_ps(rectangle, cells)), last_cells);
        const u32 left = u32(_mm_cvtsi128_si32(at)), top = u32(_mm_extract_epi32(at, 1));
        const u32 columns = u32(_mm_extract_epi32(at, 2)) - left, rows = u32(_mm_extract_epi32(at, 3)) - top;
        if (columns == 0 || rows == 0)
            return false;
        const u8 *row = base + u32(depth + (top * width + left) * 4);
        const u32 to_next = width * 4;
        if (columns <= 3)
        {
            ++counters[columns];
            const u32 limit = std::bit_cast<u32>(nearest);
            for (u32 y = 0; y < rows; ++y, row += to_next)
                for (u32 x = 0; x < columns; ++x)
                    if (limit < load32(row + 4 * x))
                        return false;
            return true;
        }
        const u32 lead = left & 3, tail = (left + columns) & 3;
        ++counters[4];
        ++counters[lead == 0 ? 5 : 6];
        // Whole fours from the one that holds `left`. The game counts one too many where `left` begins one: kept.
        const u32 whole = (columns - ((0 - left) & 3)) >> 2;
        const __m128i lanes = _mm_setr_epi32(0, 1, 2, 3);
        const __m128 after_lead = _mm_castsi128_ps(_mm_cmpgt_epi32(lanes, _mm_set1_epi32(int(lead) - 1)));
        const __m128 before_tail = _mm_castsi128_ps(_mm_cmplt_epi32(lanes, _mm_set1_epi32(int(tail))));
        const __m128 near = _mm_set1_ps(nearest);
        row -= lead * 4;
        for (u32 y = 0; y < rows; ++y, row += to_next)
        {
            const u8 *four = row - (reinterpret_cast<std::uintptr_t>(row) & 15); // as the console loads
            __m128 farther = _mm_and_ps(_mm_cmpgt_ps(load_words(four), near), after_lead);
            four += 16;
            for (u32 i = 0; i < whole; ++i, four += 16)
                farther = _mm_or_ps(farther, _mm_cmpgt_ps(load_words(four), near));
            farther = _mm_or_ps(farther, _mm_and_ps(_mm_cmpgt_ps(load_words(four), near), before_tail));
            if (which(farther) != 0)
                return false;
        }
        return true;
    }

    // One instance for the views asked. What the renderer gets of it goes to `out` (0x825CA8C8).
    Found check(u32 index, u32 views, u8 *out)
    {
        const u8 *const item = base + u32(items + index * kItemSize);
        const u32 tail = load32(item + 8);
        if ((tail & 0xFFFF & enabled) == 0)
            return Found::nothing;
        const u8 *const box = base + u32(boxes + index * kBoxSize);

        // The three axes and the place by their numbers.
        const __m128i first = load_bytes(box), last = load_bytes(box + 16);
        const __m128 place = load_words(box + 24); // the last two
        __m128 x = from_halves(pick<0, 6, 12, -1>(first));
        __m128 y = from_halves(pick<2, 8, 14, -1>(first));
        __m128 z = from_halves(pick<2, 8, 14, -1>(load_bytes(box + 2)));
        x = _mm_insert_ps(x, place, 2 << 6 | 3 << 4);
        y = _mm_insert_ps(y, _mm_set_ss(box_height(box)), 0 << 6 | 3 << 4);
        z = _mm_blend_ps(z, place, 8);

        const __m128 a = from_halves(pick<4, 6, 8, -1>(last)), b = from_halves(pick<10, 12, 14, -1>(last));
        const __m128 least = _mm_min_ss(_mm_min_ss(a, _mm_movehdup_ps(a)), _mm_movehl_ps(a, a));
        const __m128 most = _mm_max_ss(_mm_max_ss(b, _mm_movehdup_ps(b)), _mm_movehl_ps(b, b));
        Cube cube;
        cube.low = all_of<0>(least);
        cube.high = all_of<0>(most);
        cube.y = _mm_movelh_ps(cube.low, cube.high);
        cube.z = _mm_unpacklo_ps(cube.low, cube.high);

        // How far the eye is from the sphere around the cube.
        const __m128 half = _mm_set1_ps(0.5f), one = _mm_set1_ps(1.0f);
        const __m128 center = _mm_mul_ps(_mm_add_ps(cube.low, cube.high), half);
        const __m128 xy = _mm_unpacklo_ps(x, y), xy_last = _mm_unpackhi_ps(x, y);
        const __m128 rows[4] = {
            _mm_shuffle_ps(xy, z, _MM_SHUFFLE(0, 0, 1, 0)), _mm_shuffle_ps(xy, z, _MM_SHUFFLE(1, 1, 3, 2)),
            _mm_shuffle_ps(xy_last, z, _MM_SHUFFLE(2, 2, 1, 0)), _mm_shuffle_ps(xy_last, z, _MM_SHUFFLE(3, 3, 3, 2))};
        __m128 middle = _mm_add_ps(_mm_mul_ps(center, rows[0]), _mm_mul_ps(center, rows[1]));
        middle = _mm_add_ps(_mm_add_ps(middle, _mm_mul_ps(center, rows[2])), rows[3]);
        const __m128 away = _mm_sub_ps(middle, eye), size = _mm_sub_ss(cube.high, cube.low);
        const __m128 size_square = _mm_mul_ss(size, size);
        const __m128 squares = _mm_unpacklo_ps(_mm_set_ss(dot3(away, away)),
                                               _mm_add_ss(_mm_add_ss(size_square, size_square), size_square));
        const __m128 lengths = _mm_and_ps(_mm_mul_ps(_mm_div_ps(one, _mm_sqrt_ps(squares)), squares),
                                          _mm_cmpgt_ps(squares, _mm_setzero_ps()));
        const __m128 distance = _mm_sub_ss(lengths, _mm_mul_ss(_mm_movehdup_ps(lengths), half));
        const bool eye_inside = _mm_comigt_ss(_mm_setzero_ps(), distance) != 0;

        // Its rectangle on the screen: left, top, right, bottom, from -1 to 1.
        __m128 rectangle = _mm_setr_ps(-1.0f, -1.0f, 1.0f, 1.0f);
        __m128 screen_size = one;
        bool all_on_screen = true;
        if (!eye_inside)
        {
            __m128 numbers[3];
            for (int i = 0; i < 3; ++i)
            {
                const __m128 sum = _mm_add_ps(_mm_mul_ps(x, screen[i][0]), _mm_mul_ps(y, screen[i][1]));
                numbers[i] = _mm_add_ps(_mm_add_ps(sum, _mm_mul_ps(z, screen[i][2])), screen[i][3]);
            }
            const Corners across = corners(numbers[0], cube), down = corners(numbers[1], cube);
            const Corners w = corners(numbers[2], cube);
            const __m128 a_little = _mm_set1_ps(std::bit_cast<float>(0x33D6BF95u)); // 1e-7
            const __m128 inverse_first = _mm_div_ps(one, _mm_add_ps(w.first, a_little));
            const __m128 inverse_last = _mm_div_ps(one, _mm_add_ps(w.last, a_little));
            // A corner that is no number does not count: the second operand is the answer then.
            const __m128 far = _mm_set1_ps(1e9f), far_back = _mm_set1_ps(-1e9f);
            const __m128 x_first = _mm_mul_ps(across.first, inverse_first);
            const __m128 x_last = _mm_mul_ps(across.last, inverse_last);
            const __m128 y_first = _mm_mul_ps(down.first, inverse_first);
            const __m128 y_last = _mm_mul_ps(down.last, inverse_last);
            const __m128 x_low = _mm_min_ps(x_last, _mm_min_ps(x_first, far));
            const __m128 y_low = _mm_min_ps(y_last, _mm_min_ps(y_first, far));
            const __m128 x_high = _mm_max_ps(x_last, _mm_max_ps(x_first, far_back));
            const __m128 y_high = _mm_max_ps(y_last, _mm_max_ps(y_first, far_back));
            const __m128 low_two = _mm_min_ps(_mm_unpacklo_ps(x_low, y_low), _mm_unpackhi_ps(x_low, y_low));
            const __m128 high_two = _mm_max_ps(_mm_unpacklo_ps(x_high, y_high), _mm_unpackhi_ps(x_high, y_high));
            const __m128 whole = _mm_movelh_ps(_mm_min_ps(low_two, _mm_movehl_ps(low_two, low_two)),
                                               _mm_max_ps(high_two, _mm_movehl_ps(high_two, high_two)));
            const __m128 minus_one = _mm_set1_ps(-1.0f);
            rectangle = _mm_min_ps(one, _mm_max_ps(minus_one, whole));
            all_on_screen = (which(_mm_cmpge_ps(whole, minus_one)) & 3) == 3 && //
                            (which(_mm_cmple_ps(whole, one)) & 12) == 12;
            const __m128 extent = _mm_mul_ps(_mm_sub_ps(_mm_movehl_ps(rectangle, rectangle), rectangle), half);
            const __m128 larger = _mm_max_ss(extent, _mm_movehdup_ps(extent));
            screen_size = _mm_min_ss(one, _mm_max_ss(_mm_setzero_ps(), larger));
        }

        u32 mask = views & 0xFFFF;
        const float own = load_float(item + 4);
        if ((0.0f > own ? threshold : own) > _mm_cvtss_f32(screen_size))
        {
            if (all_on_screen)
                return Found::nothing;
            mask &= keep;
        }
        if (mask == 0)
            return Found::nothing;
        if (depth && !eye_inside)
        {
            if ((~keep & mask) == 0)
                return Found::ask;
            const auto before = counters;
            const float nearest = _mm_cvtss_f32(_mm_max_ss(distance, _mm_setzero_ps()));
            if (hidden(_mm_mul_ps(_mm_add_ps(rectangle, one), half), nearest))
            {
                if ((keep & mask) == 0)
                    return Found::nothing;
                counters = before; // the game's own code tests it once more and counts it
                return Found::ask;
            }
        }

        u32 result = mask | flags;
        if (plane_test)
        {
            const auto are_behind = [this](__m128 wx, __m128 wy, __m128 wz)
            {
                const __m128 from_plane = distances(plane[0], plane[1], plane[2], plane[3], wx, wy, wz);
                return which(_mm_cmplt_ps(from_plane, _mm_setzero_ps()));
            };
            int behind = 0; // a bit for each corner. One that is no number counts as in front
            if (!eye_inside)
            {
                const Corners wx = corners(x, cube), wy = corners(y, cube), wz = corners(z, cube);
                behind = are_behind(wx.first, wy.first, wz.first) | are_behind(wx.last, wy.last, wz.last) << 4;
            }
            else
            {
                // The game did not make the corners then and reads what another function left in the registers: kept.
                for (int i = 0; i < 8; ++i)
                {
                    __m128 at = _mm_mul_ps(all_of<0>(stale[i]), rows[0]);
                    at = _mm_add_ps(at, _mm_mul_ps(all_of<1>(stale[i]), rows[1]));
                    at = _mm_add_ps(at, _mm_mul_ps(all_of<2>(stale[i]), rows[2]));
                    at = _mm_add_ps(at, _mm_mul_ps(all_of<3>(stale[i]), rows[3]));
                    behind |= (are_behind(all_of<0>(at), all_of<1>(at), all_of<2>(at)) & 1) << i;
                }
            }
            result |= (behind != 0 ? kBehind : 0) | (behind != 0xFF ? kInFront : 0);
        }
        const u32 seen_by = result & groups;
        std::memcpy(out, item, 4);
        out[4] = u8(seen_by >> 8);
        out[5] = u8(seen_by);
        std::memcpy(out + 6, item + 8, 2);
        store32(out + 8, result);
        store32(out + 12, std::bit_cast<u32>(_mm_cvtss_f32(screen_size)));
        return Found::seen;
    }
};

// The masks of 32 instances from the bits of all views. Returns the instances that any view has.
u32 masks_of(const u8 *base, const u32 *view_bits, u32 count, u32 from, u16 *masks)
{
    alignas(16) u32 rows[kMostViews] = {};
    u32 any = 0;
    for (u32 view = 0; view < count; ++view)
    {
        std::memcpy(&rows[view], base + u32(view_bits[view] + (from >> 3)), 4); // the first instance is the lowest bit
        any |= rows[view];
    }
    if (any == 0)
        return 0;
    // By bytes: the first one of all sixteen views, then the second.
    __m128i four[4];
    const __m128i by_bytes = _mm_setr_epi8(0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
    for (int i = 0; i < 4; ++i)
        four[i] = _mm_shuffle_epi8(_mm_load_si128(reinterpret_cast<const __m128i *>(rows) + i), by_bytes);
    const __m128i low_a = _mm_unpacklo_epi32(four[0], four[1]), low_b = _mm_unpacklo_epi32(four[2], four[3]);
    const __m128i high_a = _mm_unpackhi_epi32(four[0], four[1]), high_b = _mm_unpackhi_epi32(four[2], four[3]);
    const __m128i bytes[4] = {_mm_unpacklo_epi64(low_a, low_b), _mm_unpackhi_epi64(low_a, low_b),
                              _mm_unpacklo_epi64(high_a, high_b), _mm_unpackhi_epi64(high_a, high_b)};
    for (u32 left = any; left != 0; left &= left - 1)
    {
        const u32 at = u32(std::countr_zero(left));
        masks[at] = u16(_mm_movemask_epi8(_mm_sll_epi16(bytes[at >> 3], _mm_cvtsi32_si128(int(7 - (at & 7))))));
    }
    return any;
}

// ---------------------------------------------------------------------------------------------------------------------
// The game's own check of one instance. Its stack frame is set up, and the registers that it takes from its caller.
bool ask_game(PPCContext &ctx, u8 *base, u32 job, u32 views, u32 index, u8 *out)
{
    const u32 list = ctx.r1.u32 + kFrameList, room = ctx.r1.u32 + kFrameRoom;
    store32(base + list, room);
    store32(base + list + 4, room);
    store32(base + list + 8, room + 256 * kSeenSize);
    ctx.r3.u64 = job;
    ctx.r4.u64 = views;
    ctx.r5.u64 = index;
    ctx.r6.u64 = list;
    ctx.lr = 0x825CC7B0;
    __imp__sub_825CA8C8(ctx, base);
    ctx.fpscr.EnableFlushMode();
    if (load32(base + list + 4) == room)
        return false;
    std::memcpy(out, base + room, kSeenSize);
    return true;
}

void compare(PPCContext &ctx, u8 *base, u32 job, u32 views, u32 index, bool seen, const u8 *ours)
{
    u8 games[kSeenSize] = {};
    const bool game_sees = ask_game(ctx, base, job, views, index, games);
    if (game_sees == seen && (!seen || std::memcmp(games, ours, kSeenSize) == 0))
        return;
    if (g_counts.wrong_instances.fetch_add(1) < 20)
        REXLOG_ERROR("Visibility: instance {} for views {:04X}: ours {} {:08X} {:08X} {:08X} {:08X}, the game's {} "
                     "{:08X} {:08X} {:08X} {:08X}",
                     index, views, seen, load32(ours), load32(ours + 4), load32(ours + 8), load32(ours + 12), game_sees,
                     load32(games), load32(games + 4), load32(games + 8), load32(games + 12));
}

} // namespace

// (walk): sets the bits of the instances that one view may see.
REX_HOOK_RAW(sub_825C3A80)
{
    const u32 at = ctx.r3.u32;
    ctx.fpscr.EnableFlushMode(); // the game's vector code runs so
    u8 *const bits = base + load32(base + at + 812);
    const Walk walk(base, base + at, bits);
    if (games_own() || !walk.frustum.usable)
    {
        __imp__sub_825C3A80(ctx, base);
        return;
    }
    const Watch watch = watched();
    const u64 begun = watch != Watch::nothing ? __builtin_ia32_rdtsc() : 0;
    std::memset(bits, 0, kBitsSize);
    walk_tree(walk, 0);
    if (watch == Watch::nothing)
        return;
    g_counts.walk_ticks += __builtin_ia32_rdtsc() - begun;
    ++g_counts.walks;
    if (watch == Watch::check)
    {
        const auto ours = std::make_unique<u8[]>(kBitsSize);
        std::memcpy(ours.get(), bits, kBitsSize);
        __imp__sub_825C3A80(ctx, base);
        if (std::memcmp(ours.get(), bits, kBitsSize) != 0 && g_counts.wrong_walks.fetch_add(1) < 20)
        {
            u32 more = 0, fewer = 0;
            for (u32 i = 0; i < kBitsSize; ++i)
            {
                more += u32(std::popcount(u8(ours[i] & ~bits[i])));
                fewer += u32(std::popcount(u8(bits[i] & ~ours[i])));
            }
            REXLOG_ERROR("Visibility: a walk of ours has {} instances that the game's has not, and lacks {}", more,
                         fewer);
        }
    }
}

// (job): checks the instances that the walks found, until none is left for it.
REX_HOOK_RAW(sub_825CBAF8)
{
    const u32 at = ctx.r3.u32;
    const u8 *const memory = base + at;
    const u32 count = load32(memory + kViewCount);
    if (games_own() || count == 0 || count > kMostViews)
    {
        __imp__sub_825CBAF8(ctx, base);
        return;
    }
    const Watch watch = watched();
    const u64 begun = watch != Watch::nothing ? __builtin_ia32_rdtsc() : 0;
    ctx.fpscr.EnableFlushMode();
    std::memset(base + at + kTimes, 0, 48); // the game's times of its steps, which nobody reads

    // The frame of the game's function, for the calls of its own check, with the registers that this one takes from it.
    const u64 back = ctx.lr;
    const PPCVRegister saved[5] = {ctx.v67, ctx.v68, ctx.v69, ctx.v70, ctx.v71};
    store32(base + ctx.r1.u32 - 8, u32(back));
    store32(base + ctx.r1.u32 - kFrame, ctx.r1.u32);
    ctx.r1.u32 -= kFrame;
    const auto controls = [](PPCVRegister &to, u32 a, u32 b, u32 c, u32 d)
    { to.u32[3] = a, to.u32[2] = b, to.u32[1] = c, to.u32[0] = d; };
    controls(ctx.v67, 0x1C1D1E1F, 0x00010203, 0x04050607, 0x08090A0B);
    controls(ctx.v68, 0x08090A0B, 0x0C0D0E0F, 0x10111213, 0x14151617);
    controls(ctx.v69, 0x00010203, 0x14151617, 0x04050607, 0x04050607);
    controls(ctx.v70, 0x08090A0B, 0x0C0D0E0F, 0x10111213, 0x10111213);
    const u32 threshold = load32(memory + kThreshold);
    controls(ctx.v71, threshold, threshold, threshold, threshold);

    Job job(ctx, base, memory);
    u32 view_bits[kMostViews];
    for (u32 view = 0; view < count; ++view)
        view_bits[view] = load32(memory + kViewBits + 4 * view);
    const u32 items = load32(memory + kItemCount), seen_list = load32(memory + kSeenList);
    u8 *const cursor = base + load32(memory + kCursor);
    u8 *const seen_count = base + load32(memory + kSeenCount);
    alignas(16) u8 found[(kGiveFrom + kTaken) * kSeenSize];
    u32 found_count = 0;
    u64 instances = 0, asked = 0, seen_all = 0;
    const auto give = [&]
    {
        const u64 first = add_shared<u64>(seen_count, found_count);
        std::memcpy(base + u32(seen_list + u32(first) * kSeenSize), found, std::size_t(found_count) * kSeenSize);
        seen_all += found_count;
        found_count = 0;
    };
    for (u32 from; (from = add_shared<u32>(cursor, kTaken)) < items;)
    {
        u16 masks[kTaken];
        for (u32 left = masks_of(base, view_bits, count, from, masks); left != 0; left &= left - 1)
        {
            const u32 bit = u32(std::countr_zero(left)), index = from + bit, views = masks[bit];
            u8 *const out = found + std::size_t(found_count) * kSeenSize;
            const Found what = job.check(index, views, out);
            const bool seen = what == Found::ask ? ask_game(ctx, base, at, views, index, out) : what == Found::seen;
            if (watch != Watch::nothing)
            {
                ++instances;
                asked += what == Found::ask;
                if (watch == Watch::check && what != Found::ask)
                    compare(ctx, base, at, views, index, seen, out);
            }
            found_count += seen;
        }
        if (found_count > kGiveFrom)
            give();
    }
    if (found_count != 0)
        give();
    for (u32 i = 1; i < job.counters.size(); ++i)
        if (job.counters[i] != 0)
            add_shared<u32>(base + load32(memory + kCounters + 4 * i), job.counters[i]);

    ctx.v67 = saved[0], ctx.v68 = saved[1], ctx.v69 = saved[2], ctx.v70 = saved[3], ctx.v71 = saved[4];
    ctx.r1.u32 += kFrame;
    ctx.lr = back;
    if (watch == Watch::nothing)
        return;
    g_counts.job_ticks += __builtin_ia32_rdtsc() - begun;
    ++g_counts.jobs;
    g_counts.instances += instances;
    g_counts.asked += asked;
    g_counts.seen += seen_all;
    say_counts();
}

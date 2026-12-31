// The picture of distances of what stands before the rest (hills, walls, houses), on the host: 0x825E41B0. The search
// for what is in view (visibility.cpp) holds each instance against it and leaves out what is hidden.
//
// THE GAME'S WAY
//
// Four jobs a frame. Each clears a picture of its own, 256 x 114 distances, takes sixteen triangles at a time and draws
// them one after the other. Then it puts its picture into the common one under a lock: the first job copies it, each
// later one keeps the smaller distance of each place.
//
// In matches on all four maps there were 2,570 triangles a frame, and on average one had less than two rows (counted on
// 24 Dec 2026). So the time goes into what comes before a triangle's first row, into four times 117 KB to clear, and
// into three times two pictures to read and one to write, one job after the other.
//
// Here one job draws all of them straight into the common picture, and what comes before the first row is done for four
// triangles at once. The game starts one job then and not four (0x825E7440). The same sums are done in the same order,
// so the same picture comes out, bit for bit: port/app/tests/host_test.cpp draws random triangles with both. The game
// draws the first sixteen of each job twice, which changes nothing.
//
// BF_VISIBILITY and BF_DEV_VISIBILITY switch and check this as they do the search (visibility.cpp).
#include <algorithm>
#include <cstring>

#include <smmintrin.h>

#include <bf/reborn/log.h>
#include <bf/runtime/context.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>
#include <bf/runtime/vector.h>

#include "visibility.h"

REX_EXTERN(__imp__sub_825E41B0); // (a picture of its own, job): the game's drawing
REX_EXTERN(__imp__sub_825E7440); // (occlusion, after, matrix): starts the jobs

namespace
{

using namespace bf::visibility;

constexpr i32 kWidth = 256, kHeight = 114;
constexpr u32 kPlaces = u32(kWidth) * u32(kHeight), kRowSize = u32(kWidth) * 4;
constexpr u32 kTriangleSize = 48; // three corners of four floats
constexpr float kFar = 1000000.0f;

// Where things lie in a job (128 bytes): its first 64 are the rows of the matrix from the world to the screen.
constexpr u32 kEye = 64, kAcross = 80, kDown = 84, kPicture = 88, kTriangles = 92, kCount = 96, kTaken = 100,
              kFinished = 104, kMostTriangles = 108, kJobSize = 128;

// Where they lie in the object that all jobs belong to. The number of taken triangles tells where it is.
constexpr u32 kTakenOfAll = 2048, kSettings = 10764, kOwnPictures = 10824, kJobCount = 16;

// Cut to whole numbers, as the console does it.
__m128i whole(__m128 v) { return bf::runtime::vector::simde_mm_vctsxs(v); }

// One corner of four triangles: its place on the screen and its distance from the eye.
struct Corner
{
    __m128 x, y, away;
};

// For each of the four `b` where the mask is set, else `a`.
Corner choose(const Corner &a, const Corner &b, __m128 mask)
{
    return {_mm_blendv_ps(a.x, b.x, mask), _mm_blendv_ps(a.y, b.y, mask), _mm_blendv_ps(a.away, b.away, mask)};
}

Corner operator-(const Corner &a, const Corner &b)
{
    return {_mm_sub_ps(a.x, b.x), _mm_sub_ps(a.y, b.y), _mm_sub_ps(a.away, b.away)};
}

// 1 / v, made better twice as for the console's first guess. That one is exact here already, and what the two steps make
// of its last bit is the game's result.
__m128 inverse_of(__m128 v)
{
    const __m128 one = _mm_set1_ps(1.0f);
    const auto better = [&](__m128 guess)
    { return _mm_add_ps(_mm_mul_ps(guess, _mm_sub_ps(one, _mm_mul_ps(v, guess))), guess); };
    const __m128 guess = _mm_div_ps(one, v), once = better(guess);
    return _mm_blendv_ps(guess, better(once), _mm_cmpeq_ps(once, once));
}

class Drawing
{
public:
    Drawing(const u8 *job, u8 *picture)
        : m_picture(picture), m_half_width(_mm_set1_ps(float(load32(job + kAcross)) * 0.5f)),
          m_half_height(_mm_set1_ps(float(load32(job + kDown)) * 0.5f))
    {
        for (u32 row = 0; row < 4; ++row)
        {
            const __m128 all = load_words(job + 16 * row);
            m_matrix[row][0] = all_of<0>(all), m_matrix[row][1] = all_of<1>(all), m_matrix[row][2] = all_of<3>(all);
        }
        const __m128 eye = load_words(job + kEye);
        m_eye = {all_of<0>(eye), all_of<1>(eye), all_of<2>(eye)};
    }

    // Four triangles, of which those are drawn whose bit is set.
    void draw(const u8 *triangles, u32 wanted) const
    {
        const Corner a = corner(triangles), b = corner(triangles + 16), c = corner(triangles + 32);

        // By their height. What is no number is not above anything, as in the game.
        const __m128 b_above_a = _mm_cmpgt_ps(a.y, b.y);
        const Corner upper = choose(a, b, b_above_a), lower = choose(b, a, b_above_a);
        const __m128 c_on_top = _mm_cmpgt_ps(upper.y, c.y);
        const Corner other = choose(c, upper, c_on_top), top = choose(upper, c, c_on_top);
        const __m128 turned = _mm_cmpgt_ps(lower.y, other.y);
        const Corner middle = choose(lower, other, turned), bottom = choose(other, lower, turned);

        // The part above the middle corner and the part below it: which of them has rows on the screen?
        const __m128i first = whole(top.y), second = whole(middle.y), last = whole(bottom.y);
        const __m128i height = _mm_set1_epi32(kHeight), zero = _mm_setzero_si128();
        const auto has_rows = [&](__m128i from, __m128i to)
        {
            const __m128i end = _mm_min_epi32(to, height);
            return _mm_and_si128(_mm_cmpgt_epi32(end, from), _mm_cmpgt_epi32(end, zero));
        };
        const __m128i above = has_rows(first, second), below = has_rows(second, last);
        // One that begins a million rows above the picture would keep a thread for a millisecond and more. The game cuts
        // its triangles where the view begins, so there is none. Without it only less would be hidden.
        const __m128i too_far_up = _mm_cmpgt_epi32(_mm_set1_epi32(-1000000), first);
        wanted &= u32(_mm_movemask_ps(_mm_castsi128_ps(_mm_andnot_si128(too_far_up, _mm_or_si128(above, below)))));
        if (wanted == 0)
            return;

        // How the distance grows from one place to the next, and from one row to the next.
        const Corner long_side = bottom - top, upper_side = middle - top, lower_side = bottom - middle;
        const auto crossed = [](__m128 a, __m128 b, __m128 c, __m128 d)
        { return _mm_sub_ps(_mm_mul_ps(a, b), _mm_mul_ps(c, d)); };
        const __m128 area = inverse_of(crossed(long_side.x, upper_side.y, long_side.y, upper_side.x));
        const __m128 right = _mm_mul_ps(crossed(upper_side.y, long_side.away, long_side.y, upper_side.away), area);
        const __m128 down = _mm_mul_ps(crossed(long_side.x, upper_side.away, upper_side.x, long_side.away), area);

        // The three sides: how far each goes to the right in a row, and by how much the distance grows along it.
        const auto slope_of = [](const Corner &side)
        { return _mm_mul_ps(side.x, inverse_of(_mm_add_ps(side.y, _mm_set1_ps(std::bit_cast<float>(0x3727C5ACu))))); };
        const auto along = [&](__m128 slope) { return _mm_add_ps(_mm_mul_ps(slope, right), down); };
        const __m128 long_slope = slope_of(long_side), upper_slope = slope_of(upper_side);
        const __m128 lower_slope = slope_of(lower_side), lower_growth = along(lower_slope);
        const __m128 long_growth = along(long_slope), upper_growth = along(upper_slope);

        // Whether the middle corner is on the left of the long side.
        __m128 on_left = _mm_cmpgt_ps(lower_slope, long_slope);
        on_left = _mm_blendv_ps(on_left, _mm_cmpgt_ps(top.x, middle.x), _mm_cmpeq_ps(top.y, middle.y));
        on_left = _mm_blendv_ps(on_left, _mm_cmpgt_ps(bottom.x, middle.x), _mm_cmpeq_ps(middle.y, bottom.y));

        // Both parts begin in the first whole row below their corner.
        const auto to_row = [](__m128 y, __m128i row)
        { return _mm_sub_ps(_mm_set1_ps(1.0f), _mm_sub_ps(y, _mm_cvtepi32_ps(row))); };
        const auto from = [](__m128 corner, __m128 rows, __m128 step)
        { return _mm_add_ps(_mm_mul_ps(rows, step), corner); };
        const __m128 to_first = to_row(top.y, first), to_second = to_row(middle.y, second);
        const __m128 left_step = _mm_blendv_ps(long_slope, upper_slope, on_left);
        const __m128 right_step = _mm_blendv_ps(upper_slope, long_slope, on_left);
        const __m128 growth = _mm_blendv_ps(long_growth, upper_growth, on_left);

        // An edge: the left end, the right end, the distance at the left one, and how it grows to the right.
        Edges start{from(top.x, to_first, left_step), from(top.x, to_first, right_step),
                    from(top.away, to_first, growth), right};
        Edges step{left_step, right_step, growth, _mm_setzero_ps()};
        Edges turn{from(middle.x, to_second, lower_slope), from(middle.x, to_second, lower_slope),
                   from(middle.away, to_second, lower_growth), right};
        Edges new_step{lower_slope, lower_slope, lower_growth, _mm_setzero_ps()};
        start.turn(), step.turn(), turn.turn(), new_step.turn();

        alignas(16) i32 rows[3][4];
        _mm_store_si128(reinterpret_cast<__m128i *>(rows[0]), first);
        _mm_store_si128(reinterpret_cast<__m128i *>(rows[1]), second);
        _mm_store_si128(reinterpret_cast<__m128i *>(rows[2]), last);
        const u32 below_too = u32(_mm_movemask_ps(_mm_castsi128_ps(below))), left = u32(_mm_movemask_ps(on_left));
        for (; wanted != 0; wanted &= wanted - 1)
        {
            const u32 i = u32(std::countr_zero(wanted));
            const __m128 reached = part(rows[0][i], rows[1][i], start.of[i], step.of[i]);
            if (!(below_too >> i & 1))
                continue;
            // One end goes on where it is, the other one turns at the middle corner.
            constexpr int kRight = 2;
            const bool turns_left = left >> i & 1;
            const __m128 edge = turns_left ? _mm_blend_ps(turn.of[i], reached, kRight)
                                           : _mm_blend_ps(reached, turn.of[i], kRight);
            const __m128 by = turns_left ? _mm_blend_ps(new_step.of[i], step.of[i], kRight)
                                         : _mm_blend_ps(step.of[i], new_step.of[i], kRight);
            part(rows[1][i], rows[2][i], edge, by);
        }
    }

private:
    // Four numbers of four triangles, by number and after turn() by triangle.
    struct Edges
    {
        __m128 of[4];

        void turn() { _MM_TRANSPOSE4_PS(of[0], of[1], of[2], of[3]); }
    };

    Corner corner(const u8 *at) const
    {
        __m128 x = load_words(at), y = load_words(at + kTriangleSize), z = load_words(at + 2 * kTriangleSize),
               w = load_words(at + 3 * kTriangleSize);
        _MM_TRANSPOSE4_PS(x, y, z, w);
        const auto on_screen = [&](int column)
        {
            __m128 sum = _mm_mul_ps(x, m_matrix[0][column]);
            sum = _mm_add_ps(_mm_mul_ps(y, m_matrix[1][column]), sum);
            sum = _mm_add_ps(_mm_mul_ps(z, m_matrix[2][column]), sum);
            return _mm_add_ps(_mm_mul_ps(w, m_matrix[3][column]), sum);
        };
        const __m128 one = _mm_set1_ps(1.0f), half = _mm_set1_ps(0.5f), by_depth = _mm_div_ps(one, on_screen(2));
        const auto place = [&](int column, __m128 size)
        { return _mm_add_ps(_mm_mul_ps(_mm_add_ps(_mm_mul_ps(on_screen(column), by_depth), one), size), half); };

        const __m128 dx = _mm_sub_ps(x, m_eye.x), dy = _mm_sub_ps(y, m_eye.y), dz = _mm_sub_ps(z, m_eye.away);
        const __m128 squared = _mm_add_ps(_mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy)), _mm_mul_ps(dz, dz));
        const __m128 root = _mm_mul_ps(_mm_div_ps(one, _mm_sqrt_ps(squared)), squared);
        return {place(0, m_half_width), place(1, m_half_height),
                _mm_and_ps(root, _mm_cmpgt_ps(squared, _mm_setzero_ps()))};
    }

    // The rows from `row` to before `end`. Returns the edge behind them.
    __m128 part(i32 row, i32 end, __m128 edge, __m128 step) const
    {
        end = std::min(end, kHeight);
        if (row >= end)
            return edge;
        // The ends of a row are counted on in whole numbers, with sixteen bits behind the point.
        const auto fine = [](__m128 v) { return whole(_mm_mul_ps(v, _mm_set1_ps(65536.0f))); };
        const __m128i ends = fine(edge), steps = fine(step);
        u32 left = u32(_mm_cvtsi128_si32(ends)), right = u32(_mm_extract_epi32(ends, 1));
        const u32 left_step = u32(_mm_cvtsi128_si32(steps)), right_step = u32(_mm_extract_epi32(steps, 1));
        if (row < 0)
        {
            const u32 above = u32(std::min(end, 0)) - u32(row);
            for (u32 i = 0; i < above; ++i)
                edge = _mm_add_ps(edge, step);
            left += left_step * above, right += right_step * above;
            row += i32(above);
        }
        const __m128 growth = all_of<3>(edge), ahead = _mm_mul_ps(growth, _mm_setr_ps(0, 1, 2, 3));
        const __m128 four_ahead = _mm_mul_ps(growth, _mm_set1_ps(4.0f));
        for (u8 *at = m_picture + u32(std::max(row, 0)) * kRowSize; row < end; ++row, at += kRowSize)
        {
            const i32 x = std::max(i32(left) >> 16, 0), count = std::min(i32(right) >> 16, kWidth) - x;
            if (count > 0)
                draw_row(at, u32(x), u32(count), _mm_add_ps(all_of<2>(edge), ahead), four_ahead);
            edge = _mm_add_ps(edge, step);
            left += left_step, right += right_step;
        }
        return edge;
    }

    // `count` places from `x` on. As the game does it, so with its small fault: the first four are drawn from `x` on,
    // the others in blocks of four at a multiple of four, and the first block has the distance of `x` again.
    static void draw_row(u8 *row, u32 x, u32 count, __m128 away, __m128 four_ahead)
    {
        alignas(16) static constexpr u32 kFirst[4][4] = {
            {0, 0, 0, 0}, {~0u, 0, 0, 0}, {~0u, ~0u, 0, 0}, {~0u, ~0u, ~0u, 0}};
        const auto draw_some = [&](u8 *at, __m128 old, __m128 nearer, u32 some)
        { store_words(at, _mm_blendv_ps(old, nearer, _mm_load_ps(reinterpret_cast<const float *>(kFirst[some])))); };
        u8 *at = row + 4 * x;
        if (count < 4)
        {
            if (x + 4 <= u32(kWidth))
            {
                const __m128 old = load_words(at);
                draw_some(at, old, _mm_min_ps(old, away), count);
                return;
            }
            alignas(16) float each[4];
            _mm_store_ps(each, away);
            for (u32 i = 0; i < count; ++i, at += 4)
                if (const float old = load_float(at); !(old < each[i]))
                    store32(at, std::bit_cast<u32>(each[i]));
            return;
        }
        store_words(at, _mm_min_ps(load_words(at), away));
        const u32 lead = 4 - (x & 3), rest = count - lead;
        at += 4 * lead;
        for (u32 blocks = rest / 4; blocks != 0; --blocks, at += 16)
        {
            store_words(at, _mm_min_ps(away, load_words(at)));
            away = _mm_add_ps(away, four_ahead);
        }
        if (rest & 3)
        {
            const __m128 old = load_words(at);
            draw_some(at, old, _mm_min_ps(away, old), rest & 3);
        }
    }

    u8 *const m_picture;
    // Its rows, of each the numbers for x, for y and for the depth. (No std::array: on Windows clang gives one of __m128
    // the alignment of eight bytes, and then reads it as if it had sixteen.)
    __m128 m_matrix[4][3];
    Corner m_eye;
    const __m128 m_half_width, m_half_height;
};

u32 draw_all(u8 *base, const u8 *job)
{
    u8 *const picture = base + load32(job + kPicture);
    std::fill_n(reinterpret_cast<u32 *>(picture), kPlaces, __builtin_bswap32(std::bit_cast<u32>(kFar)));
    const u32 count = std::min(load32(base + load32(job + kCount)), load32(job + kMostTriangles));
    const u8 *const triangles = base + load32(job + kTriangles);
    const Drawing drawing(job, picture);
    for (u32 i = 0; i < count; i += 4)
        drawing.draw(triangles + std::size_t(i) * kTriangleSize, count - i >= 4 ? 15 : (1u << (count - i)) - 1);
    return count;
}

// Lets the game draw the same triangles into the pictures that its jobs have of their own, and compares.
void compare(PPCContext &ctx, u8 *base, const u8 *job)
{
    const u32 all = load32(job + kTaken) - kTakenOfAll, stack = ctx.r1.u32;
    const u32 games = load32(base + all + kOwnPictures), copy = load32(base + all + kOwnPictures + 4);
    const u32 frame = (stack - 1024) & ~127u, own = frame + 256, taken = own + kJobSize, finished = taken + 4,
              picture = finished + 4;
    std::memcpy(base + own, job, kJobSize);
    store32(base + own + kPicture, copy);
    store32(base + own + kTaken, taken);
    store32(base + own + kFinished, finished);
    store32(base + taken, 0);
    store32(base + finished, 0);
    store32(base + picture, games);
    store32(base + frame, stack);
    ctx.r1.u32 = frame;
    ctx.r3.u64 = picture;
    ctx.r4.u64 = own;
    __imp__sub_825E41B0(ctx, base);
    ctx.r1.u32 = stack;
    ctx.fpscr.EnableFlushMode();

    const u8 *const ours = base + load32(job + kPicture), *const theirs = base + games;
    for (u32 i = 0; i < kPlaces; ++i)
    {
        const float a = load_float(ours + 4 * i), b = load_float(theirs + 4 * i);
        if (std::bit_cast<u32>(a) == std::bit_cast<u32>(b) || (a != a && b != b))
            continue;
        if (g_counts.wrong_places.fetch_add(1) < 20)
            REXLOG_ERROR("Visibility: the distance at {}, {} is {} in ours and {} in the game's", i % kWidth, i / kWidth,
                         a, b);
    }
}

} // namespace

// (a picture of its own, job): draws the triangles. The first job draws all, a second one finds none left.
REX_HOOK_RAW(sub_825E41B0)
{
    if (games_own())
    {
        __imp__sub_825E41B0(ctx, base);
        return;
    }
    const u8 *const job = base + ctx.r4.u32;
    ctx.fpscr.EnableFlushMode(); // the game's vector code runs so
    if (add_shared<u32>(base + load32(job + kTaken), load32(job + kMostTriangles)) == 0)
    {
        const Watch watch = watched();
        const u64 begun = watch != Watch::nothing ? __builtin_ia32_rdtsc() : 0;
        const u32 count = draw_all(base, job);
        if (watch != Watch::nothing)
        {
            g_counts.picture_ticks += __builtin_ia32_rdtsc() - begun;
            ++g_counts.pictures;
            g_counts.triangles += count;
        }
        if (watch == Watch::check)
            compare(ctx, base, job);
    }
    add_shared<u32>(base + load32(job + kFinished), 1);
}

// (occlusion, after, matrix): starts the jobs that draw, as many as its settings say. One is enough.
REX_HOOK_RAW(sub_825E7440)
{
    if (!games_own())
    {
        u8 *const jobs = base + load32(base + ctx.r3.u32 + kSettings) + kJobCount;
        if (load32(jobs) > 1)
            store32(jobs, 1);
    }
    __imp__sub_825E7440(ctx, base);
}

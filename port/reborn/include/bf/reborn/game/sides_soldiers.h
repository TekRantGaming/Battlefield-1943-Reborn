// The soldiers on the Isle of Arran (docs/r2d/sides.md): British on the United States' bodies, Germans on Japan's with the heads of
// the other side. Everything is made on the player's PC out of the game's own files: cloth, leather and helmets in other colours,
// helmets and caps bent, and pictures of ours (port/reborn/data/sides/make_soldiers.py) for camouflage, bracken, net and signs.
//
// A model keeps its parts, their surfaces and its bones' numbers. Which pictures a surface has stands in the level's list of
// programs, so that is where a German's head takes the European pictures and where each scout takes a uniform of his own.
#pragma once


#include <map>
#include <set>
#include <unordered_map>

#include "own_things.h"
#include "sides_files.h"
#include "sides_mesh.h"
#include "sides_picture.h"

#include "reborn/data/sides/soldiers.h"

BF_SIDES_PACK(soldiers, BF_SIDES_SOLDIERS_MADE)

namespace bf::reborn::sides::soldiers
{

inline constexpr int kRecipe = 1; // counts up whenever this file makes something else of the same pack
inline std::string word() { return std::to_string(kRecipe) + " " BF_SIDES_SOLDIERS_MADE; }

inline const std::string kThird = "characters/beach/3p/";

// ------------------------------------------------------------------------------------------------ colours

struct Colour { float r, g, b; };
using Mask = std::vector<float>; // 0 to 1, one a point

struct Sheet // a picture to work on, three numbers a point
{
    int w = 0, h = 0;
    std::vector<float> c;
    explicit Sheet(const Picture &p) : w(p.w), h(p.h), c(std::size_t(p.w) * std::size_t(p.h) * 3)
    {
        for (std::size_t k = 0; k < c.size() / 3; ++k) for (std::size_t q = 0; q < 3; ++q) c[k * 3 + q] = float(p.rgba[k * 4 + q]);
    }
    std::size_t many() const { return std::size_t(w) * std::size_t(h); }
    float light(std::size_t k) const { return c[k * 3] * .3f + c[k * 3 + 1] * .59f + c[k * 3 + 2] * .11f; }
    void into(Picture &p) const // the fourth number of the picture stays
    {
        for (std::size_t k = 0; k < many(); ++k) for (std::size_t q = 0; q < 3; ++q) p.rgba[k * 4 + q] = std::uint8_t(std::clamp(c[k * 3 + q] + .5f, 0.f, 255.f));
    }
};

// For every point, on several of the PC's threads.
template <class F> void each(const Sheet &s, const F &one)
{
    picture::rows(s.h, [&](int y) { for (std::size_t k = std::size_t(y) * std::size_t(s.w), x = 0; x < std::size_t(s.w); ++x, ++k) one(k, int(x), y); });
}

// Softer by r points: three running means each way, which come close to a bell.
inline void blur(std::vector<float> &a, int w, int h, int lanes, float r)
{
    const int n = std::max(1, int(std::lround((std::sqrt(4 * r * r + 1) - 1) / 2)));
    const std::size_t L = std::size_t(lanes), W = std::size_t(w);
    picture::rows(h, [&](int y) {
        std::vector<float> line(W);
        for (std::size_t q = 0; q < L; ++q)
            for (int pass = 0; pass < 3; ++pass)
            {
                float *row = &a[std::size_t(y) * W * L + q];
                for (std::size_t x = 0; x < W; ++x) line[x] = row[x * L];
                const auto at = [&](int x) { return double(line[std::size_t(std::clamp(x, 0, w - 1))]); };
                double sum = 0;
                for (int x = -n; x <= n; ++x) sum += at(x);
                for (int x = 0; x < w; ++x) row[std::size_t(x) * L] = float(sum / (2 * n + 1)), sum += at(x + n + 1) - at(x - n);
            }
    });
    constexpr int kWide = 48; // columns at a time
    picture::rows((w * lanes + kWide - 1) / kWide, [&](int part) {
        const std::size_t from = std::size_t(part) * kWide, many = std::min<std::size_t>(kWide, W * L - from);
        std::vector<float> was(std::size_t(h) * many);
        std::vector<double> sum(many);
        for (int pass = 0; pass < 3; ++pass)
        {
            for (std::size_t y = 0; y < std::size_t(h); ++y) std::copy_n(&a[y * W * L + from], many, &was[y * many]);
            const auto at = [&](int y) { return &was[std::size_t(std::clamp(y, 0, h - 1)) * many]; };
            std::fill(sum.begin(), sum.end(), 0.);
            for (int y = -n; y <= n; ++y) for (std::size_t x = 0; x < many; ++x) sum[x] += at(y)[x];
            for (int y = 0; y < h; ++y)
            {
                float *to = &a[std::size_t(y) * W * L + from];
                const float *in = at(y + n + 1), *out = at(y - n);
                for (std::size_t x = 0; x < many; ++x) to[x] = float(sum[x] / (2 * n + 1)), sum[x] += double(in[x]) - out[x];
            }
        }
    });
}
inline Sheet blurred(Sheet s, float r) { blur(s.c, s.w, s.h, 3, r); return s; }

struct Shape // in the units of a recipe: a box, an oval in a box, or a field of corners
{
    enum Kind { box, oval, field } kind;
    std::vector<float> at;
};
inline Shape box(float x0, float y0, float x1, float y1) { return {Shape::box, {x0, y0, x1, y1}}; }
inline Shape oval(float x0, float y0, float x1, float y1) { return {Shape::oval, {x0, y0, x1, y1}}; }
inline Shape field(std::vector<float> at) { return {Shape::field, std::move(at)}; }

// Where the shapes lie on a picture that is `units` wide, with a soft edge.
struct Field
{
    int w, h;
    float units;
    Mask operator()(const std::vector<Shape> &shapes, float soft = 1.2f) const
    {
        Mask m(std::size_t(w) * std::size_t(h));
        const float k = float(w) / units;
        for (const Shape &s : shapes)
        {
            float top = 1e9f, end = -1e9f;
            for (std::size_t q = 1; q < s.at.size(); q += 2) top = std::min(top, s.at[q] * k), end = std::max(end, s.at[q] * k);
            for (int y = std::max(0, int(top)); y < std::min(h, int(end) + 2); ++y)
            {
                const float v = float(y) + .5f;
                std::vector<float> cross;
                if (s.kind != Shape::field && (v < top || v > end)) continue;
                if (s.kind == Shape::box) cross = {s.at[0] * k, s.at[2] * k};
                else if (s.kind == Shape::oval)
                {
                    const float mx = (s.at[0] + s.at[2]) / 2 * k, rx = (s.at[2] - s.at[0]) / 2 * k, my = (top + end) / 2, t = (v - my) / ((end - top) / 2), half = rx * std::sqrt(std::max(0.f, 1 - t * t));
                    cross = {mx - half, mx + half};
                }
                else
                    for (std::size_t q = 0, n = s.at.size(); q < n; q += 2)
                    {
                        const float x0 = s.at[q] * k, y0 = s.at[q + 1] * k, x1 = s.at[(q + 2) % n] * k, y1 = s.at[(q + 3) % n] * k;
                        if ((y0 <= v) != (y1 <= v)) cross.push_back(x0 + (v - y0) * (x1 - x0) / (y1 - y0));
                    }
                std::sort(cross.begin(), cross.end());
                for (std::size_t q = 0; q + 1 < cross.size(); q += 2)
                    for (int x = std::max(0, int(std::lround(cross[q]))); x < std::min(w, int(std::lround(cross[q + 1]))); ++x) m[std::size_t(y) * std::size_t(w) + std::size_t(x)] = 1;
            }
        }
        if (soft > 0) blur(m, w, h, 1, soft);
        return m;
    }
};
template <class F> Mask with(Mask a, const F &change) // change(value, number of the point)
{
    for (std::size_t k = 0; k < a.size(); ++k) a[k] = change(a[k], k);
    return a;
}
inline Mask times(Mask a, const Mask &b) { return with(std::move(a), [&](float v, std::size_t k) { return v * b[k]; }); }
inline Mask without(Mask a, const Mask &b) { return with(std::move(a), [&](float v, std::size_t k) { return v * (1 - b[k]); }); }

// One of the game's masks in the size that is asked for.
inline Mask mask_of(const Files &files, const std::string &name, int w, int h)
{
    const Picture p = read_picture(files.read(name));
    Mask m(std::size_t(w) * std::size_t(h));
    picture::rows(h, [&](int y) {
        for (int x = 0; x < w; ++x)
        {
            const float u = std::clamp((float(x) + .5f) * float(p.w) / float(w) - .5f, 0.f, float(p.w - 1)), v = std::clamp((float(y) + .5f) * float(p.h) / float(h) - .5f, 0.f, float(p.h - 1));
            const int x0 = int(u), y0 = int(v), x1 = std::min(x0 + 1, p.w - 1), y1 = std::min(y0 + 1, p.h - 1);
            const float fx = u - float(x0), fy = v - float(y0);
            m[std::size_t(y) * std::size_t(w) + std::size_t(x)] = ((float(p.at(x0, y0)[1]) * (1 - fx) + float(p.at(x1, y0)[1]) * fx) * (1 - fy) + (float(p.at(x0, y1)[1]) * (1 - fx) + float(p.at(x1, y1)[1]) * fx) * fy) / 255;
        }
    });
    return m;
}

// The same folds, dirt and seams in another colour. keep: how much of the old one stays; low: how much of the large stains goes.
inline void tone(Sheet &s, const Mask &m, const Colour &to, float keep = .15f, float contrast = 1, float low = 0)
{
    std::vector<float> light(s.many());
    each(s, [&](std::size_t k, int, int) { light[k] = s.light(k) + 1; });
    double sum = 0, n = 0, was[3] = {};
    for (std::size_t k = 0; k < light.size(); ++k)
        if (m[k] > .5f) { sum += light[k], ++n; for (std::size_t q = 0; q < 3; ++q) was[q] += s.c[k * 3 + q]; }
    need(n > 0, "a soldier's picture is not as known");
    const float mean = float(sum / n), c0[3] = {float(was[0] / n) + 1, float(was[1] / n) + 1, float(was[2] / n) + 1}, c1[3] = {to.r, to.g, to.b};
    if (low > 0)
    {
        std::vector<float> wide = light;
        blur(wide, s.w, s.h, 1, 40);
        each(s, [&](std::size_t k, int, int) { light[k] = light[k] / mean / std::pow(wide[k] / mean, low); });
    }
    else each(s, [&](std::size_t k, int, int) { light[k] /= mean; });
    sum = 0;
    for (std::size_t k = 0; k < light.size(); ++k) if (m[k] > .5f) sum += light[k];
    const float all = float(sum / n);
    each(s, [&](std::size_t k, int, int) {
        if (m[k] < .002f) return;
        const float l = std::pow(light[k] / all, contrast);
        for (std::size_t q = 0; q < 3; ++q) s.c[k * 3 + q] = s.c[k * 3 + q] * (1 - m[k]) + ((1 - keep) * c1[q] * l + keep * s.c[k * 3 + q] * c1[q] / c0[q]) * m[k];
    });
}
// A number between about -3 and 3, always the same at the same point, most of them small.
inline float chance(std::size_t k, std::uint32_t row)
{
    std::uint64_t z = (std::uint64_t(k) + 1) * 0x9E3779B97F4A7C15ull + row * 0xD1B54A32D192ED03ull;
    z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9ull, z = (z ^ z >> 27) * 0x94D049BB133111EBull, z ^= z >> 31;
    float sum = 0;
    for (int q = 0; q < 4; ++q, z >>= 16) sum += float(z & 0xFFFF) / 65535;
    return (sum - 2) * 1.732f;
}
inline void weave(Sheet &s, const Mask &m, float f, float p, std::uint32_t row) // threads that lie p points apart
{
    std::vector<float> wave(std::size_t(std::max(s.w, s.h)));
    for (std::size_t k = 0; k < wave.size(); ++k) wave[k] = std::sin(float(k) * 6.2831853f / p);
    each(s, [&](std::size_t k, int x, int y) {
        if (m[k] < .002f) return;
        const float t = 1 + m[k] * (f * wave[std::size_t(x)] * wave[std::size_t(y)] + f * .6f * chance(k, row));
        for (std::size_t q = 0; q < 3; ++q) s.c[k * 3 + q] *= t;
    });
}
template <class F> void over(Sheet &s, const Mask &m, const F &colour) // colour(point, x, y, lane)
{
    each(s, [&](std::size_t k, int x, int y) {
        if (m[k] < .002f) return;
        float c[3];
        for (std::size_t q = 0; q < 3; ++q) c[q] = colour(k, x, y, q);
        for (std::size_t q = 0; q < 3; ++q) s.c[k * 3 + q] = s.c[k * 3 + q] * (1 - m[k]) + c[q] * m[k];
    });
}
inline void smooth(Sheet &s, const Mask &m, float r, float keep)
{
    const Sheet b = blurred(s, r);
    over(s, m, [&](std::size_t k, int, int, std::size_t q) { return b.c[k * 3 + q] * (1 - keep) + s.c[k * 3 + q] * keep; });
}
inline std::array<float, 3> mean_of(const Sheet &s, const Mask &m)
{
    std::array<double, 4> a{};
    for (std::size_t k = 0; k < s.many(); ++k) if (m[k] > .5f) { ++a[3]; for (std::size_t q = 0; q < 3; ++q) a[q] += s.c[k * 3 + q]; }
    need(a[3] > 0, "a soldier's picture is not as known");
    return {float(a[0] / a[3]), float(a[1] / a[3]), float(a[2] / a[3])};
}
// A flag sewn on.
inline void sewn(Sheet &s, const Map &flag, int x0, int y0, int x1, int y1)
{
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            for (std::size_t q = 0, k = std::size_t(y) * std::size_t(s.w) + std::size_t(x); q < 3; ++q)
                s.c[k * 3 + q] = flag.at((float(x - x0) + .5f) / float(x1 - x0), (float(y - y0) + .5f) / float(y1 - y0), int(q)) * .82f * (1 + .05f * chance(k, 9));
}
// The camouflage of a scout where his smock is, with its folds.
inline void camouflage(Sheet &s, const Mask &top, const Map &what, float dark, float contrast, float low, std::uint32_t row)
{
    tone(s, top, {128, 128, 128}, 0, contrast, low);
    over(s, top, [&](std::size_t k, int x, int y, std::size_t q) { return what.at((float(x) + .5f) / float(s.w), (float(y) + .5f) / float(s.h), int(q)) * dark * s.c[k * 3 + q] / 128; });
    weave(s, top, .03f, 6, row);
}

inline constexpr Colour kWeb{132, 124, 94}, kBattledress{92, 80, 60}, kFieldGrey{76, 83, 74}, kDarkGreen{38, 48, 40}, kBlack{27, 26, 26};

struct Two { Bytes soldier, scout; };
inline Bytes picture_of(const Bytes &like, const Sheet &s)
{
    Picture p = read_picture(like);
    s.into(p);
    return write_picture(like, std::move(p));
}

inline Two british(const Files &files, const Pack &pack)
{
    const Bytes &file = files.read(kThird + "us_shared/us_body_color.res");
    const Sheet b(read_picture(file));
    need(b.w == 2048 && b.h == 2048, "a soldier's picture is not as known");
    Sheet g = b;
    const Field at{b.w, b.h, 1400};
    const float k = float(b.w) / 1400;
    const auto px = [&](float v) { return int(v * k); };
    const Mask cloth = mask_of(files, kThird + "us_shared/us_body_camo_mask.res", b.w, b.h);
    tone(g, cloth, kBattledress, .06f, 1.05f, .45f), weave(g, cloth, .035f, 6, 1);
    // The sergeant's stripes: the British ones point down
    tone(g, with(at({box(286, 0, 376, 114)}), [&](float v, std::size_t q) { return b.c[q * 3 + 1] > b.c[q * 3] * .98f ? v : 0.f; }), kBattledress, .1f);
    for (int y0 = px(8), y1 = px(98) - 1; y0 < y1; ++y0, --y1)
        std::swap_ranges(&g.c[(std::size_t(y0) * 2048 + std::size_t(px(288))) * 3], &g.c[(std::size_t(y0) * 2048 + std::size_t(px(372))) * 3], &g.c[(std::size_t(y1) * 2048 + std::size_t(px(288))) * 3]);
    const Mask belts = at({box(0, 0, 112, 378), box(112, 322, 266, 378), box(0, 756, 296, 1046), box(160, 740, 296, 1332), box(0, 1326, 1400, 1400), box(268, 572, 1131, 630)});
    smooth(g, belts, 5, .35f), tone(g, belts, kWeb, .05f, .5f), weave(g, belts, .07f, 7, 2);
    const Mask pad = at({box(112, 0, 284, 322)});
    tone(g, pad, {124, 112, 78}, .05f, .9f), weave(g, pad, .05f, 7, 3);
    {   // the army's name goes: cloth from above it, in the light of the place
        const int x0 = px(1044), x1 = px(1092), y0 = px(50), y1 = px(80), up = y0 - px(20);
        Sheet patch = g;
        const Sheet wide = blurred(g, 14), near = blurred(g, 6);
        over(patch, at({box(1048, 54, 1088, 76)}, 5), [&](std::size_t q, int x, int y, std::size_t c) {
            if (x < x0 || x >= x1 || y < y0 || y >= y1) return g.c[q * 3 + c];
            const std::size_t from = (q - std::size_t(up) * 2048) * 3 + c;
            return wide.c[q * 3 + c] * g.c[from] / std::max(near.c[from], 1.f);
        });
        g = std::move(patch);
    }
    tone(g, at({box(952, 0, 1400, 110)}), kWeb, .1f), tone(g, at({box(1112, 1060, 1400, 1328)}), {124, 116, 88}, .1f);
    tone(g, with(at({box(0, 1046, 233, 1328)}, 2), [&](float v, std::size_t q) { return v * (1 - std::clamp((b.c[q * 3 + 2] - b.c[q * 3]) / 12, 0.f, 1.f)); }), {52, 45, 40}, .1f, .9f);
    tone(g, at({box(0, 640, 242, 756)}), {60, 54, 48}, .1f, .8f);
    const Map pocket(pack["pocket"]), jack(pack["jack"]);
    for (int y = 0, x0 = int(std::lround(765 * k)), y0 = int(std::lround(920 * k)); y < pocket.h; ++y)
        for (int x = 0; x < pocket.w; ++x)
            for (std::size_t c = 0; c < 3; ++c) g.c[(std::size_t(y0 + y) * 2048 + std::size_t(x0 + x)) * 3 + c] *= float(pocket.data[y * pocket.w + x]) / 128;
    sewn(g, jack, px(1190), px(510), px(1227), px(554));
    Two out;
    out.soldier = picture_of(file, g);
    camouflage(g, times(at({box(240, 0, 1160, 690), box(0, 376, 256, 642), box(1146, 376, 1400, 642)}), cloth), Map(pack["brush"]), .72f, 1.05f, .45f, 4);
    out.scout = picture_of(file, g);
    return out;
}

// What the German body has of its own: the patch of leather behind, its normals and its colours.
inline Mask seat(const Field &at) { return without(at({field({385, 985, 1012, 985, 1012, 1232, 385, 1232})}, 3), at({box(522, 985, 624, 1232), box(624, 1132, 724, 1232)})); }
inline Two german(const Files &files, const Pack &pack)
{
    const Bytes &file = files.read(kThird + "jap_shared/jap_body_color.res");
    const Sheet b(read_picture(file));
    need(b.w == 2048 && b.h == 2048, "a soldier's picture is not as known");
    Sheet g = b;
    const Field at{b.w, b.h, 1400};
    const Mask cloth = mask_of(files, kThird + "jap_shared/jap_body_camo_mask.res", b.w, b.h), skin = mask_of(files, kThird + "jap_shared/jap_body_skinmask.res", b.w, b.h);
    const Mask leather = seat(at), cans = at({box(52, 466, 276, 557), box(1122, 464, 1346, 557), box(52, 560, 288, 962), box(1122, 564, 1342, 806), box(1292, 1048, 1350, 1102)});
    const Mask helmet = without(at({box(0, 1064, 342, 1400), box(264, 1000, 521, 1242)}), leather), feet = at({box(335, 1232, 1064, 1400)}), metal = at({box(624, 1132, 724, 1232)}), others = at({box(1000, 985, 1400, 1400)});
    const Mask belts = at({box(522, 985, 622, 1232), box(1112, 806, 1352, 1092), box(1140, 1102, 1400, 1143), box(300, 403, 1102, 449)});
    const Mask rest = with(cloth, [&](float v, std::size_t k) { return std::max(std::clamp(1 - v - skin[k] - leather[k] - cans[k] - helmet[k] - feet[k] - metal[k] - others[k], 0.f, 1.f), belts[k] * (1 - skin[k])); });
    tone(g, cloth, kFieldGrey, .06f, 1.1f, .5f), tone(g, times(at({box(290, 562, 1110, 982)}), cloth), {74, 77, 72}, .06f, 1.05f, .5f), weave(g, cloth, .03f, 6, 5);
    tone(g, rest, kBlack, .06f, .85f), tone(g, feet, kBlack, .06f, .9f);
    {   // black leather with its creases
        std::vector<float> light(b.many()), grain(b.many());
        each(b, [&](std::size_t k, int, int) { light[k] = b.light(k), grain[k] = chance(k, 6); });
        blur(light, b.w, b.h, 1, 26), blur(grain, b.w, b.h, 1, 2.2f);
        double sum = 0, n = 0, rough = 0;
        for (std::size_t k = 0; k < light.size(); ++k) if (leather[k] > .5f) sum += light[k], ++n, rough += double(grain[k]) * grain[k];
        const float mean = float(sum / n), even = .128f / std::max(1e-6f, float(std::sqrt(rough / n)));
        over(g, leather, [&](std::size_t k, int x, int y, std::size_t q) {
            float crease = 0;
            for (const auto &[w, u, p] : {std::array<float, 3>{17, 60, 0}, {29, 90, 2}, {41, 70, 4}}) crease += std::sin(float(y) / w + 2.2f * std::sin(float(x) / u + p) + p) / 3;
            return (q == 0 ? kBlack.r : q == 1 ? kBlack.g : kBlack.b) * 1.08f * (std::clamp(light[k] / mean, .5f, 1.5f) * (1 + .16f * crease) + .5f * even * grain[k]);
        });
    }
    tone(g, cans, {88, 90, 74}, .1f), tone(g, at({box(52, 466, 276, 557), box(1122, 464, 1346, 557)}), kDarkGreen, .05f, .9f);
    const Sheet wide = blurred(b, 26);
    over(g, at({oval(145, 1338, 203, 1376)}, 4), [&](std::size_t k, int, int, std::size_t q) { return wide.c[k * 3 + q] * .9f; }); // the star on the helmet
    tone(g, helmet, {66, 73, 66}, .08f);
    const Mask collar = at({field({414, 5, 988, 5, 1000, 46, 402, 46})});
    tone(g, collar, kDarkGreen, .05f, .9f);
    tone(g, at({field({470, 172, 485, 150, 530, 141, 575, 150, 588, 172, 575, 166, 530, 158, 485, 166}), field({812, 172, 825, 150, 868, 141, 912, 150, 926, 172, 912, 166, 868, 158, 825, 166})}, 2), kDarkGreen, .05f, .8f);
    for (const float x : {414.f, 934.f}) // the bars on the collar
        for (const float y : {13.f, 28.f})
        {
            over(g, at({box(x, y, x + 54, y + 10)}), [](std::size_t, int, int, std::size_t q) { return q == 2 ? 122.f : 134.f; });
            over(g, at({box(x, y + 4, x + 54, y + 6)}, 0), [](std::size_t, int, int, std::size_t q) { return q == 1 ? 68.f : 59.f; });
        }
    const Sheet us(read_picture(files.read(kThird + "us_shared/us_body_color.res")));
    const auto hers = mean_of(us, mask_of(files, kThird + "us_shared/us_body_skinmask.res", us.w, us.h)), his = mean_of(b, skin);
    over(g, skin, [&](std::size_t k, int, int, std::size_t q) { return b.c[k * 3 + q] * hers[q] / his[q]; }); // hands as his face is
    Two out;
    out.soldier = picture_of(file, g);
    camouflage(g, without(times(at({box(290, 46, 1114, 558), box(50, 0, 314, 462), box(1086, 0, 1350, 462)}), cloth), collar), Map(pack["splinter"]), .74f, 1.05f, .5f, 7);
    out.scout = picture_of(file, g);
    return out;
}
inline Bytes german_folds(const Files &files) // the leather behind is flat
{
    const Bytes &file = files.read(kThird + "jap_shared/jap_body_normal.res");
    Sheet s(read_picture(file));
    const Field at{s.w, s.h, 1};
    const auto flat = mean_of(s, at({box(.45f, .2f, .5f, .25f)}, 0));
    over(s, with(seat({s.w, s.h, 1400}), [](float v, std::size_t) { return v * .9f; }), [&](std::size_t, int, int, std::size_t q) { return flat[q]; });
    return picture_of(file, s);
}
inline Bytes british_things(const Files &files, const Pack &pack) // pack, helmet and cap
{
    const Bytes &file = files.read(kThird + "us_shared/us_items_color.res");
    const Sheet a(read_picture(file));
    need(a.w == 1024 && a.h == 1024, "a soldier's picture is not as known");
    Sheet h = a;
    const Field at{a.w, a.h, 600};
    {   // the letters on the pack and on the helmet
        const Sheet wide = blurred(h, 16);
        over(h, at({box(132, 436, 206, 482), box(428, 236, 518, 280)}, 5), [&](std::size_t k, int, int, std::size_t q) { const float w = wide.c[k * 3 + q]; return w * std::clamp(h.c[k * 3 + q] / std::max(w, 1.f), .96f, 1.04f); });
    }
    tone(h, at({box(0, 0, 336, 600)}), kWeb, .12f), tone(h, at({box(340, 300, 530, 372), box(338, 372, 416, 410), box(338, 412, 410, 600)}), kWeb, .05f, .7f);
    {   // the packet of cigarettes
        const Sheet wide = blurred(a, 9);
        const Mask m = at({box(282, 0, 380, 80)});
        const auto mean = mean_of(wide, m);
        const float light = mean[0] * .3f + mean[1] * .59f + mean[2] * .11f;
        over(h, m, [&](std::size_t k, int, int, std::size_t q) { return (q == 0 ? kWeb.r : q == 1 ? kWeb.g : kWeb.b) * .95f * wide.light(k) / light; });
    }
    tone(h, at({box(386, 4, 594, 30)}), {120, 106, 74}, .05f, .8f), tone(h, at({box(400, 340, 600, 600), box(526, 262, 600, 354)}), kBattledress, .1f, 1.05f);
    const Mask helmet = at({oval(338, 36, 598, 298)});
    smooth(h, helmet, 2.5f, .6f), tone(h, helmet, {74, 74, 54}, .1f, .9f, .3f);
    const Map net(pack["net"]);
    const int x0 = int(std::lround(336 * 1024 / 600.)), y0 = int(std::lround(34 * 1024 / 600.));
    const auto cord = [&](std::size_t k, int lane) {
        const int x = int(k % 1024) - x0, y = int(k / 1024) - y0;
        return x < 0 || y < 0 || x >= net.w || y >= net.h ? 0.f : float(net.data[(y * net.w + x) * 2 + lane]) / 255;
    };
    over(h, with(helmet, [&](float v, std::size_t k) { return v * cord(k, 1) * .3f; }), [](std::size_t, int, int, std::size_t) { return 0.f; });
    over(h, with(helmet, [&](float v, std::size_t k) { return v * cord(k, 0) * .85f; }), [](std::size_t k, int, int, std::size_t q) { return (q == 0 ? 122.f : q == 1 ? 108.f : 70.f) * (1 + .08f * chance(k, 8)); });
    return picture_of(file, h);
}
inline Bytes german_cap(const Files &files)
{
    const Bytes &file = files.read(kThird + "jap_scout/textures/jap_hat_diffuse.res");
    Sheet s(read_picture(file));
    const Mask all(s.many(), 1.f);
    tone(s, all, {78, 85, 75}, .06f, 1.1f, .3f), weave(s, all, .04f, 5, 10);
    return picture_of(file, s);
}
inline Bytes british_arm(const Files &files, const Pack &pack) // what one sees of oneself
{
    const Bytes &file = files.read(kThird + "us_shared/us_1pbody_color.res");
    const Sheet b(read_picture(file));
    need(b.w == 512 && b.h == 512, "a soldier's picture is not as known");
    Sheet g = b;
    const Field at{b.w, b.h, 600};
    const Mask sleeve = with(at({field({432, 262, 480, 262, 480, 244, 600, 244, 600, 600, 462, 600, 470, 486, 451, 486, 451, 398, 432, 398})}), [&](float v, std::size_t k) { return v * std::clamp((b.c[k * 3 + 1] - b.c[k * 3] + 6) / 8, 0.f, 1.f); });
    const Mask flag = at({box(470, 349, 504, 414)});
    Mask all = sleeve;
    for (std::size_t k = 0; k < all.size(); ++k) all[k] = std::max(all[k], flag[k]);
    tone(g, all, kBattledress, .06f, 1.05f, .3f), weave(g, all, .035f, 5, 11);
    const float k = 512 / 600.f;
    sewn(g, Map(pack["jack small"]), int(471 * k), int(351 * k), int(503 * k), int(412 * k));
    return picture_of(file, g);
}
inline Bytes sign(const Files &files, const std::string &name, const Map &ours)
{
    const Bytes &file = files.read(name);
    Picture p = read_picture(file);
    picture::rows(p.h, [&](int y) { for (int x = 0; x < p.w; ++x) for (int q = 0; q < 3; ++q) p.at(x, y)[q] = std::uint8_t(ours.at((float(x) + .5f) / float(p.w), (float(y) + .5f) / float(p.h), q) + .5f); });
    return write_picture(file, std::move(p));
}

// ------------------------------------------------------------------------------------------------ models

struct V
{
    double x = 0, y = 0, z = 0;
    V operator+(const V &o) const { return {x + o.x, y + o.y, z + o.z}; }
    V operator-(const V &o) const { return {x - o.x, y - o.y, z - o.z}; }
    V operator*(double f) const { return {x * f, y * f, z * f}; }
};
inline double dot(const V &a, const V &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V cross(const V &a, const V &b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

inline V unpacked(std::uint32_t u) // a direction in 11, 11 and 10 bits
{
    const auto f = [&](int at, int bits) { const int v = int(u >> at & ((1u << bits) - 1)); return double(v >= 1 << (bits - 1) ? v - (1 << bits) : v) / ((1 << (bits - 1)) - 1); };
    return {f(0, 11), f(11, 11), f(22, 10)};
}
inline std::uint32_t packed(V v)
{
    v = v * (1 / std::max(std::sqrt(dot(v, v)), 1e-9));
    const auto f = [](double a, int bits) { return std::uint32_t(int(std::lround(a * ((1 << (bits - 1)) - 1)))) & ((1u << bits) - 1); };
    return f(v.x, 11) | f(v.y, 11) << 11 | f(v.z, 10) << 22;
}

// Where a corner has what: the two kinds of corner of these models. Places are halves here although a corner has 36 bytes and more.
struct Layout { std::size_t size, normal, tangent, picture; };
inline Layout layout(const std::string &model, int lod)
{
    const std::string name = model.substr(model.rfind('/') + 1);
    if (name.starts_with("us_rifle")) return {40, 16, 20, 24};
    if (name.starts_with("us_")) return lod == 0 ? Layout{36, 16, 20, 24} : Layout{36, 24, 28, 32};
    if (name.starts_with("jap_infantry") || lod) return {48, 24, 28, 32};
    return {48, 16, 20, 24};
}

struct Corner
{
    V p, n, t;
    std::array<std::uint8_t, 2> side{};           // which way the picture goes round
    std::array<std::uint8_t, 4> weight{}, where{}; // `where`: the place on the picture, two halves
    std::array<std::uint16_t, 4> bone{};           // by the skeleton's number
    std::array<std::uint8_t, 48> raw{};
    bool foreign = false;                          // of another soldier's part: `raw` has another form
    std::uint16_t main() const { return bone[std::size_t(std::max_element(weight.begin(), weight.end()) - weight.begin())]; }
    double u() const { return half_of(be16(&where[0])); }
    double v() const { return half_of(be16(&where[2])); }
};
struct Skin // a part taken apart
{
    std::vector<Corner> corners;
    std::vector<std::uint32_t> faces;
};
inline std::string small(const Mesh::Part &p) { return bf1943::lvl::Lower(p.name); }
inline bool is_depth(const Mesh::Part &p) { return small(p).find("zonly") != std::string::npos; }
inline Skin apart(const Mesh::Part &p, const Layout &l)
{
    need(!p.pieces.empty() && (p.stride == 16 || p.stride == l.size) && p.kind == 3, "a soldier's model is not as known");
    Skin s;
    s.faces = p.faces, s.corners.resize(p.many());
    for (std::size_t k = 0; k < s.corners.size(); ++k)
    {
        Corner &c = s.corners[k];
        const std::uint8_t *r = &p.corners[k * p.stride];
        std::copy_n(r, p.stride, c.raw.begin());
        c.p = {half_of(be16(r)), half_of(be16(r + 2)), half_of(be16(r + 4))};
        for (std::size_t q = 0; q < 4; ++q) c.weight[q] = r[12 + q], c.bone[q] = c.weight[q] ? p.pieces[std::min<std::size_t>(r[8 + q], p.pieces.size() - 1)] : 0;
        if (p.stride == 16) continue;
        std::copy_n(r + 6, 2, c.side.begin()), std::copy_n(r + l.picture, 4, c.where.begin());
        c.n = unpacked(be32(r + l.normal)), c.t = unpacked(be32(r + l.tangent));
    }
    return s;
}

// The directions of the surface at every corner, as if it had no seams.
inline std::vector<V> round(const std::vector<V> &at, const std::vector<V> &seams, const std::vector<std::uint32_t> &faces)
{
    std::map<std::array<long, 3>, std::size_t> known;
    std::vector<std::size_t> which;
    for (const V &p : seams) which.push_back(known.emplace(std::array<long, 3>{std::lround(p.x * 1e4), std::lround(p.y * 1e4), std::lround(p.z * 1e4)}, known.size()).first->second);
    std::vector<V> sum(known.size()), out;
    for (std::size_t f = 0; f + 2 < faces.size(); f += 3)
    {
        const V n = cross(at[faces[f + 1]] - at[faces[f]], at[faces[f + 2]] - at[faces[f]]);
        for (std::size_t q = 0; q < 3; ++q) sum[which[faces[f + q]]] = sum[which[faces[f + q]]] + n;
    }
    for (const std::size_t w : which) out.push_back(sum[w] * (1 / std::max(std::sqrt(dot(sum[w], sum[w])), 1e-12)));
    return out;
}
// Corners go to other places: move(corner) says where. What light falls on turns as much as the surface does.
template <class F> void bend(Skin &s, const F &move)
{
    std::vector<V> was, now;
    for (const Corner &c : s.corners) was.push_back(c.p), now.push_back(move(c));
    const std::vector<V> a = round(was, was, s.faces), b = round(now, was, s.faces);
    for (std::size_t k = 0; k < s.corners.size(); ++k)
    {
        Corner &c = s.corners[k];
        const V way = now[k] - c.p, ax = cross(a[k], b[k]);
        const double co = dot(a[k], b[k]);
        c.p = now[k];
        if (std::fabs(way.x) + std::fabs(way.y) + std::fabs(way.z) < 1e-7 || co < -.9) continue;
        const auto turned = [&](const V &v) { return v * co + cross(ax, v) + ax * (dot(ax, v) / std::max(1 + co, .05)); };
        c.n = turned(c.n), c.t = turned(c.t);
    }
}
template <class F> void keep(Skin &s, const F &stays) // the faces whose three corners stay
{
    Skin out;
    std::unordered_map<std::uint32_t, std::uint32_t> at;
    for (std::size_t f = 0; f + 2 < s.faces.size(); f += 3)
    {
        if (!stays(s.corners[s.faces[f]]) || !stays(s.corners[s.faces[f + 1]]) || !stays(s.corners[s.faces[f + 2]])) continue;
        for (std::size_t q = 0; q < 3; ++q)
        {
            const auto [it, fresh] = at.emplace(s.faces[f + q], std::uint32_t(out.corners.size()));
            if (fresh) out.corners.push_back(s.corners[s.faces[f + q]]);
            out.faces.push_back(it->second);
        }
    }
    s = std::move(out);
}
inline void join(Skin &s, const Skin &more)
{
    const std::uint32_t from = std::uint32_t(s.corners.size());
    s.corners.insert(s.corners.end(), more.corners.begin(), more.corners.end());
    for (const std::uint32_t f : more.faces) s.faces.push_back(f + from);
}

// A helmet hangs on a joint of its own (46), which each body's own small pose (<body>_skeletonpose) turns about x and moves: so it
// lies in the model, and so on the head.
struct Hang { V at; double turn; V by; };
inline Hang hang(bool german) { return german ? Hang{{0, 1.72, -.03}, .3645, {.0047, .0325, -.0063}} : Hang{{.006, 1.73, -.064}, .3395, {.0004, .0531, .0542}}; }
inline V on(const Hang &h, const V &p) { const V d = p - h.at; const double c = std::cos(h.turn), s = std::sin(h.turn); return V{d.x, d.y * c - d.z * s, d.y * s + d.z * c} + h.at + h.by; }
inline V off(const Hang &h, const V &p) { const V d = p - h.at - h.by; const double c = std::cos(h.turn), s = std::sin(h.turn); return V{d.x, d.y * c + d.z * s, d.z * c - d.y * s} + h.at; }

inline V slim_neck(const V &p) { const double k = 1 - .5 * std::clamp((1.64 - p.y) / .07, 0., 1.); return {p.x * k, p.y, (p.z + .03) * k - .03}; }
inline V low_skull(const V &p) // what is above the brows fits under a helmet
{
    const double t = std::clamp((p.y - 1.765) / .05, 0., 1.);
    return {p.x * (1 - .13 * t), p.y - .05 * std::clamp((p.y - 1.765) / .1, 0., 1.), (p.z + .03) * (1 - .20 * t) - .03};
}
inline V wider(const V &p, double s, double up, double front) { return {p.x * s, (p.y - 1.78) * s + 1.78 + up, (p.z + .02) * s - .02 + front}; }

// The Japanese helmet gets the German one's brim, low over the ears and the neck. The American one becomes the flat British one.
inline constexpr std::uint16_t kHelmet = 46; // the joint
inline void helmet(Skin &s, bool german)
{
    const Hang h = hang(german);
    const auto his = [&](const Corner &c) { return c.main() == kHelmet; };
    const auto shell = [&](const Corner &c) { return his(c) && (german ? c.u() < .245 && c.v() > .76 : c.u() > .55 && c.v() < .5); };
    const auto place = [&](const Corner &c) { return german ? c.p : wider(on(h, c.p), 1.02, -.014, .009); }; // the German one is measured as it lies in the model
    std::vector<double> high;
    double x0 = 1e9, x1 = -1e9, z0 = 1e9, z1 = -1e9;
    for (const Corner &c : s.corners)
        if (shell(c)) { const V p = place(c); high.push_back(p.y), x0 = std::min(x0, p.x), x1 = std::max(x1, p.x), z0 = std::min(z0, p.z), z1 = std::max(z1, p.z); }
    need(high.size() > 7, "a soldier's helmet is not as known");
    std::sort(high.begin(), high.end());
    const double at = .06 * double(high.size() - 1), top = high.back(), rim = high[std::size_t(at)] + (high[std::size_t(at) + 1] - high[std::size_t(at)]) * (at - std::floor(at)), cx = (x0 + x1) / 2, cz = (z0 + z1) / 2;
    const V middle = on(h, {cx, rim, cz});
    bend(s, [&](const Corner &c) {
        if (!his(c)) return c.p;
        const V p = place(c);
        const double t = std::clamp((top - p.y) / (top - rim), 0., 1.1), dx = p.x - cx, dz = p.z - cz;
        if (german)
        {
            const V q = on(h, c.p);
            if (!shell(c)) return off(h, {q.x * 1.05, q.y, q.z}); // its straps
            const double back = (1 - dz / (std::hypot(dx, dz) + 1e-6)) / 2, e = std::pow(std::clamp((t - .5) / .5, 0., 1.1), 1.4); // back: 0 at the brow, 1 at the neck
            const double low = .004 + .040 * std::clamp((back - .24) / .18, 0., 1.) * (1 - .6 * std::clamp((back - .6) / .4, 0., 1.)), out = 1.07 + (back < .3 ? .07 : .09) * std::clamp((t - .78) / .22, 0., 1.);
            return off(h, {middle.x + (q.x - middle.x) * out, middle.y + (q.y - middle.y) * 1.05 - low * e, middle.z + (q.z - middle.z) * out + .004});
        }
        const double e = std::clamp((t - .62) / .38, 0., 1.1), f = 1 + .30 * std::pow(e, 1.1);
        return off(h, {cx + dx * f, t < .62 ? rim + (p.y - rim) * .80 + .022 : rim + (top - rim) * .38 * .80 + .022 - e * .030, cz + dz * f});
    });
}
// The list of a soldier's distances: names, sizes, and the bones that each takes, by number and by the sum of their name.
struct Distances
{
    struct One { Bytes front; std::uint32_t size, after; std::map<std::uint32_t, std::uint32_t> bones; };
    Bytes head, rest;
    std::vector<One> all;
    explicit Distances(const Bytes &b)
    {
        std::size_t at = 0;
        const auto take = [&](std::size_t n) { need(at + n <= b.size(), "a soldier's model is not as known"); at += n; return &b[at - n]; };
        const auto text = [&] { while (*take(1)) {} };
        take(5), text();
        const std::uint32_t many = be32(take(4));
        head.assign(b.begin(), b.begin() + std::ptrdiff_t(at));
        need(many == 4, "a soldier's model is not as known");
        for (std::uint32_t k = 0; k < many; ++k)
        {
            One o;
            const std::size_t from = at;
            take(1);
            const int per = *take(1), sets = *take(1);
            for (int q = 0; q < (per + 1) * sets; ++q) text();
            take(24), o.front.assign(b.begin() + std::ptrdiff_t(from), b.begin() + std::ptrdiff_t(at));
            o.size = be32(take(4)), o.after = be32(take(4));
            const std::uint32_t n = be32(take(4));
            need(n < 256, "a soldier's model is not as known");
            const std::uint8_t *r = take(n * 8);
            for (std::uint32_t q = 0; q < n; ++q) o.bones[be32(r + q * 4)] = be32(r + (n + q) * 4);
            all.push_back(std::move(o));
        }
        rest.assign(b.begin() + std::ptrdiff_t(at), b.end());
    }
    Bytes write() const
    {
        Bytes o = head;
        const auto add = [&](std::uint32_t v) { o.resize(o.size() + 4), put32(&o[o.size() - 4], v); };
        for (const One &a : all)
        {
            o.insert(o.end(), a.front.begin(), a.front.end()), add(a.size), add(a.after), add(std::uint32_t(a.bones.size()));
            for (const auto &[id, sum] : a.bones) add(id);
            for (const auto &[id, sum] : a.bones) add(sum);
        }
        o.insert(o.end(), rest.begin(), rest.end());
        return o;
    }
};

// One distance of a soldier: which parts are changed, and the whole written again. Its depth is drawn by parts of their own, which are
// made anew from all that is solid.
struct Body
{
    Mesh mesh;
    Layout form;
    std::map<std::size_t, Skin> changed;
    Body(const Bytes &file, const std::string &model, int lod) : mesh(file), form(layout(model, lod)) {}
    int find(std::initializer_list<const char *> ends) const
    {
        for (std::size_t k = 0; k < mesh.parts.size(); ++k)
            for (const char *e : ends) if (!is_depth(mesh.parts[k]) && small(mesh.parts[k]).ends_with(e)) return int(k);
        return -1;
    }
    Skin skin(int k) const { need(k >= 0, "a soldier's model is not as known"); const auto c = changed.find(std::size_t(k)); return c != changed.end() ? c->second : apart(mesh.parts[std::size_t(k)], form); }

    Bytes write(std::set<std::uint32_t> &bones)
    {
        Skin solid;
        std::vector<std::size_t> depth;
        for (std::size_t k = 0; k < mesh.parts.size(); ++k)
        {
            const std::string n = small(mesh.parts[k]);
            if (is_depth(mesh.parts[k])) depth.push_back(k);
            else if (n.find("hair") == n.npos && n.find("alpha") == n.npos && n.find("leaf") == n.npos)
                if (const Skin s = skin(int(k)); s.faces.size() > 3) join(solid, s);
        }
        const std::vector<Mesh::Part> deep = deepen(solid, depth);
        for (std::size_t k = 0, d = 0; k < mesh.parts.size(); ++k)
        {
            if (d < depth.size() && depth[d] == k) mesh.parts[k] = deep[d++];
            else if (const auto c = changed.find(k); c != changed.end()) put(mesh.parts[k], c->second);
            Mesh::Part &p = mesh.parts[k];
            need(p.pieces.size() <= 60, "a soldier's part has too many bones");
            p.b = std::uint8_t(p.pieces.size()), bones.insert(p.pieces.begin(), p.pieces.end());
        }
        return mesh.write();
    }

  private:
    void put(Mesh::Part &p, const Skin &s) const
    {
        const std::array<std::uint8_t, 48> like = [&] { std::array<std::uint8_t, 48> r{}; std::copy_n(p.corners.begin(), std::min<std::size_t>(36, p.stride), r.begin()); return r; }();
        std::map<std::uint16_t, std::uint8_t> at;
        for (std::size_t k = 0; k < p.pieces.size(); ++k) at.emplace(p.pieces[k], std::uint8_t(k));
        int most = 1;
        for (const Corner &c : s.corners)
        {
            int n = 0;
            for (std::size_t q = 0; q < 4; ++q)
                if (c.weight[q]) { ++n; if (at.emplace(c.bone[q], std::uint8_t(p.pieces.size())).second) p.pieces.push_back(c.bone[q]); }
            most = std::max(most, n);
        }
        p.a = most > 1 ? 4 : 1, p.faces = s.faces, p.corners.assign(s.corners.size() * p.stride, 0);
        for (std::size_t k = 0; k < s.corners.size(); ++k)
        {
            const Corner &c = s.corners[k];
            std::uint8_t *r = &p.corners[k * p.stride];
            std::copy_n(c.foreign ? like.begin() : c.raw.begin(), p.stride, r);
            put16(r, to_half(float(c.p.x))), put16(r + 2, to_half(float(c.p.y))), put16(r + 4, to_half(float(c.p.z))), std::copy_n(c.side.begin(), 2, r + 6);
            // A corner with one bone names it four times: the programs for one bone do not read the first
            for (std::size_t q = 0; q < 4; ++q) r[8 + q] = c.weight[q] ? at.at(c.bone[q]) : c.weight[1] ? 0 : at.at(c.bone[0]), r[12 + q] = c.weight[q];
            put32(r + form.normal, packed(c.n)), put32(r + form.tangent, packed(c.t)), std::copy_n(c.where.begin(), 4, r + form.picture);
        }
    }
    std::vector<Mesh::Part> deepen(const Skin &solid, const std::vector<std::size_t> &which) const
    {
        using Key = std::array<std::uint8_t, 16>;
        std::map<Key, std::uint32_t> known;
        std::vector<Key> corners;
        std::vector<std::uint32_t> at;
        for (const Corner &c : solid.corners)
        {
            Key k{};
            put16(&k[0], to_half(float(c.p.x))), put16(&k[2], to_half(float(c.p.y))), put16(&k[4], to_half(float(c.p.z))), put16(&k[6], 0x3C00);
            for (std::size_t q = 0; q < 4; ++q) k[8 + q] = std::uint8_t(c.bone[q]), k[12 + q] = c.weight[q];
            const auto [it, fresh] = known.emplace(k, std::uint32_t(corners.size()));
            if (fresh) corners.push_back(k);
            at.push_back(it->second);
        }
        struct Share { std::map<std::uint8_t, std::uint8_t> bones; std::unordered_map<std::uint32_t, std::uint32_t> has; };
        std::vector<Mesh::Part> out;
        std::vector<Share> shares(which.size());
        for (const std::size_t k : which)
        {
            Mesh::Part p = mesh.parts[k];
            need(p.stride == 16, "a soldier's model is not as known");
            p.pieces.clear(), p.corners.clear(), p.faces.clear(), out.push_back(std::move(p));
        }
        const std::size_t most = which.size() > 1 ? 55 : 58;
        for (std::size_t f = 0; f + 2 < solid.faces.size(); f += 3)
        {
            const std::uint32_t three[3] = {at[solid.faces[f]], at[solid.faces[f + 1]], at[solid.faces[f + 2]]};
            if (three[0] == three[1] || three[1] == three[2] || three[0] == three[2]) continue;
            std::set<std::uint8_t> wants;
            for (const std::uint32_t t : three) for (std::size_t q = 0; q < 4; ++q) if (corners[t][12 + q]) wants.insert(corners[t][8 + q]);
            bool placed = false;
            for (std::size_t g = 0; g < out.size() && !placed; ++g)
            {
                Share &s = shares[g];
                if (s.bones.size() + std::size_t(std::count_if(wants.begin(), wants.end(), [&](std::uint8_t b) { return !s.bones.count(b); })) > most) continue;
                placed = true;
                for (const std::uint8_t b : wants) if (s.bones.emplace(b, std::uint8_t(s.bones.size())).second) out[g].pieces.push_back(b);
                for (const std::uint32_t t : three)
                {
                    const auto [it, fresh] = s.has.emplace(t, out[g].many());
                    if (fresh)
                    {
                        Key k = corners[t];
                        for (std::size_t q = 0; q < 4; ++q) k[8 + q] = k[12 + q] ? s.bones.at(k[8 + q]) : 0;
                        out[g].corners.insert(out[g].corners.end(), k.begin(), k.end());
                    }
                    out[g].faces.push_back(it->second);
                }
            }
            need(placed, "a soldier's depth has too many bones");
        }
        for (const Mesh::Part &p : out) need(!p.faces.empty(), "a soldier's depth is not as known");
        return out;
    }
};
// A part of another soldier takes the place of one: what a corner has beyond the known comes from the part it replaces.
inline Skin foreign(Skin s) { for (Corner &c : s.corners) c.foreign = true; return s; }

struct Kind { const char *us, *jap; };
inline constexpr Kind kKinds[] = {{"us_infantry/us_infantry_mesh_mesh", "jap_infantry/jap_infantry_mesh"}, {"us_rifelman/us_rifleman_mesh", "jap_rifleman/jap_rifleman_mesh_mesh"}, {"us_scout/us_scout_mesh", "jap_scout/jap_scout_mesh"}};

using Made = std::vector<std::pair<std::string, Bytes>>;
inline void models(const Files &files, Made &out)
{
    std::map<std::uint32_t, std::uint32_t> sums; // what every bone is called, by its number
    for (const Kind &k : kKinds)
        for (const char *m : {k.us, k.jap})
            for (const Distances::One &o : Distances(files.read(kThird + m + ".res")).all) sums.insert(o.bones.begin(), o.bones.end());
    const auto finish = [&](const std::string &model, const auto &change) {
        Distances all(files.read(kThird + model + ".res"));
        for (int lod = 0; lod < 4; ++lod)
        {
            const std::string name = kThird + model + "_lod" + std::to_string(lod) + "_data.res";
            const Bytes &was = files.read(name);
            Body body(was, model, lod);
            change(body, lod);
            std::set<std::uint32_t> bones;
            Bytes now = body.write(bones);
            Distances::One &one = all.all[std::size_t(lod)];
            one.size += std::uint32_t(now.size()) - std::uint32_t(was.size()), one.bones.clear();
            for (const std::uint32_t b : bones) need(sums.count(b) > 0, "a soldier's bone is not known"), one.bones[b] = sums.at(b);
            out.emplace_back(name, std::move(now));
        }
        out.emplace_back(kThird + model + ".res", all.write());
    };
    for (std::size_t kind = 0; kind < 3; ++kind)
    {
        const std::string us = kKinds[kind].us;
        finish(kKinds[kind].jap, [&](Body &b, int lod) {
            const Body other(files.read(kThird + us + "_lod" + std::to_string(lod) + "_data.res"), us, lod);
            Skin head = other.skin(other.find({"_head"}));
            bend(head, [&](const Corner &c) { const V p = slim_neck(c.p); return kind == 1 ? low_skull(p) : p; });
            const int face = b.find({"_head", "_jap_head1"}), eyes = b.find({"eyeball"}), hair = b.find({"_hair"}), band = b.find({"headband"});
            need(face >= 0, "a soldier's model is not as known");
            if (kind == 2 && hair >= 0)
            {
                const auto of_head = [](const Corner &c) { return c.bone[0] == 28 && c.weight[0] > 250; };
                Skin h = other.skin(other.find({"pasted__hair"})), straps;
                keep(h, of_head), h = foreign(std::move(h));
                if (lod == 0) straps = b.skin(hair), keep(straps, [&](const Corner &c) { return !of_head(c); });
                join(straps, h), b.changed[std::size_t(hair)] = std::move(straps);
            }
            if (band >= 0) // nobody wears one: a face without a size is left of it
            {
                Skin n = b.skin(band);
                n.corners.resize(1), n.faces = {0, 0, 0}, b.changed[std::size_t(band)] = std::move(n);
            }
            b.changed[std::size_t(face)] = foreign(std::move(head));
            if (eyes >= 0) b.changed[std::size_t(eyes)] = foreign(other.skin(other.find({"eyeball"})));
            if (kind == 0)
            {
                const int hat = b.find({"head_hat"});
                Skin h = b.skin(hat);
                bend(h, [](const Corner &c) { V p = wider(c.p, 1.13, .024, .012); p.y -= .30 * std::max(0., p.y - 1.835); return p; });
                b.changed[std::size_t(hat)] = std::move(h);
            }
            if (kind == 1)
                for (std::size_t k = 0; k < b.mesh.parts.size(); ++k)
                {
                    if (is_depth(b.mesh.parts[k]) || small(b.mesh.parts[k]).find("body") == std::string::npos) continue;
                    Skin s = b.skin(int(k));
                    if (std::count_if(s.corners.begin(), s.corners.end(), [](const Corner &c) { return c.main() == kHelmet; }) < 8) continue;
                    helmet(s, true), b.changed[k] = std::move(s);
                }
        });
    }
    finish(kKinds[1].us, [&](Body &b, int) {
        for (std::size_t k = 0; k < b.mesh.parts.size(); ++k)
            if (!is_depth(b.mesh.parts[k]) && small(b.mesh.parts[k]).find("hat_bag") != std::string::npos) { Skin s = b.skin(int(k)); helmet(s, false), b.changed[k] = std::move(s); }
        const int face = b.find({"_head"});
        Skin s = b.skin(face);
        bend(s, [](const Corner &c) { return low_skull(c.p); }), b.changed[std::size_t(face)] = std::move(s);
    });
    // The British infantry's cap is the American one in khaki, and the scout's head is bare: their models stay as they are
}

// ------------------------------------------------------------------------------------------------ the shared file

inline const std::string kOurs[] = {"Characters/Beach/3P/Us_Scout/US_Scout_Color", "Characters/Beach/3P/Jap_Scout/Jap_Scout_Color", "Characters/Beach/3P/Us_Scout/Bracken", "Characters/Beach/3P/Us_Shared/No_Camo"};
// Pictures that nothing on the island asks for any more, and four that nothing in the game ever did.
inline constexpr const char *kGone[] = {"jap_shared/jap_infantry_head_normal", "jap_shared/jap_rifleman_head_normal", "jap_shared/jap_scout_head_normal", "jap_shared/jap_head_ao", "jap_shared/jap_head_color", "jap_shared/jap_head_skinmask",
    "jap_shared/jap_head_spec", "jap_shared/jap_headband_diffuse", "jap_shared/jap_headband_normal", "us_infantry/textures/us_infantry_head_diffuse", "us_infantry/textures/us_infantry_head_spec", "us_rifelman/textures/hat_bag_diffuse",
    "us_rifelman/textures/hat_bag_normal", "us_rifelman/textures/hat_bag_spec", "us_shared/us_body_camo_mask", "jap_shared/jap_body_camo_mask", "us_shared/us_camo_pattern"};

inline void common(Files &files)
{
    const Pack pack(bf_sides_soldiers_pack, bf_sides_soldiers_pack_end);
    Made put, add;
    models(files, put);
    Two gb = british(files, pack), de = german(files, pack);
    put.emplace_back(kThird + "us_shared/us_body_color.res", std::move(gb.soldier)), put.emplace_back(kThird + "jap_shared/jap_body_color.res", std::move(de.soldier));
    put.emplace_back(kThird + "jap_shared/jap_body_normal.res", german_folds(files)), put.emplace_back(kThird + "us_shared/us_items_color.res", british_things(files, pack));
    put.emplace_back(kThird + "jap_scout/textures/jap_hat_diffuse.res", german_cap(files)), put.emplace_back(kThird + "us_shared/us_1pbody_color.res", british_arm(files, pack));
    const std::string signs = "objects/vehicles/beach/gen_parachute/textures/decalsymbol_";
    put.emplace_back(signs + "us.res", sign(files, signs + "us.res", Map(pack["roundel"]))), put.emplace_back(signs + "jp.res", sign(files, signs + "jp.res", Map(pack["cross"])));
    // Faces move by the other side's movements: lids and lips lie elsewhere on a European head
    for (const auto &[jap, us] : {std::pair<std::string, std::string>{"animations/faces/beach/japinfantry/", "animations/faces/beach/usinfantry/"}, {"animations/faces/beach/japgeneric/", "animations/faces/generic/"}})
        for (const std::string &n : files.names(jap, ".res")) put.emplace_back(n, files.read(us + n.substr(jap.size())));

    const auto palms = files.names("", "/palmtreefrond_01.res");
    need(palms.size() == 1, "the palm's leaf is not as known");
    const Map frond(pack["bracken"]);
    Picture leaf, none;
    leaf.w = frond.w, leaf.h = frond.h, leaf.rgba.assign(frond.data, frond.data + std::size_t(frond.w) * std::size_t(frond.h) * 4);
    none.w = none.h = 32, none.rgba.assign(32 * 32 * 4, 0);
    for (std::size_t k = 3; k < none.rgba.size(); k += 4) none.rgba[k] = 255;
    add.emplace_back(kOurs[0], std::move(gb.scout)), add.emplace_back(kOurs[1], std::move(de.scout));
    add.emplace_back(kOurs[2], write_picture(files.read(palms[0]), std::move(leaf))), add.emplace_back(kOurs[3], write_picture(files.read(kThird + "us_shared/us_body_camo_mask.res"), std::move(none)));
    const std::string type = files.type(kThird + "us_shared/us_body_color.res");
    for (const auto &[name, bytes] : put) need(files.has(name), name + " is missing");
    for (const char *n : kGone) need(files.has(kThird + n + ".res"), std::string(n) + " is missing");

    for (auto &[name, bytes] : put) files.put(name, std::move(bytes));
    for (auto &[name, bytes] : add) files.add(name + ".res", type, std::move(bytes));
    for (const char *n : kGone) files.drop(kThird + n + ".res");
}

// ------------------------------------------------------------------------------------------------ the level

// Another picture for a soldier's surface, by the end of its name; empty: it keeps the one it has.
inline std::string instead(const std::string &picture, bool german, bool scout)
{
    const std::string n = bf1943::lvl::Lower(picture.substr(picture.rfind('/') + 1)), shared = "Characters/Beach/3P/Us_Shared/";
    static const std::map<std::string, std::string> heads = {{"jap_infantry_head_normal", "US_Infantry_Head_Normal"}, {"jap_rifleman_head_normal", "US_Rifleman_Head_Normal"}, {"jap_scout_head_normal", "US_Scout_Head_Normal"},
        {"jap_head_ao", "US_Head_AO"}, {"jap_head_color", "US_Head_Color"}, {"jap_head_skinmask", "US_Head_Skinmask"}, {"jap_head_spec", "US_Head_Spec"}, {"jap_headband_normal", "US_Scout_Head_Normal"}};
    if (const auto h = heads.find(n); h != heads.end()) return shared + h->second;
    if (n.ends_with("_camo_mask") || n == "us_camo_pattern" || n == "jap_headband_diffuse") return kOurs[3];
    if (scout && (n == "us_body_color" || n == "jap_body_color")) return kOurs[german];
    if (scout && (n == "palmtreefrond_01" || n == "jungleleaf_2")) return kOurs[2];
    return {};
}
inline Bytes surfaces(const Bytes &file, int &changed)
{
    bf::reborn::large::own::Shaders all(file);
    std::map<bf::reborn::large::own::Key, const bf::reborn::large::own::Shaders::Owner *> owner;
    for (const auto &o : all.owners) owner[o.key] = &o;
    std::map<std::pair<std::uint32_t, Bytes>, std::uint32_t> made;
    for (const auto &name : all.names[0])
    {
        const std::string low = bf1943::lvl::Lower(name.text);
        const auto o = owner.find(name.key);
        if (!low.starts_with(kThird) || o == owner.end()) continue;
        const bool german = low.starts_with(kThird + "jap_"), scout = low.substr(0, low.find("_mesh/")).find("_scout/") != std::string::npos;
        for (const std::uint16_t e : o->second->entries)
        {
            need(e < all.entries.size(), "the level's surfaces are not as known");
            Bytes &entry = all.entries[e];
            const std::uint32_t was = be32(&entry[44]);
            need(was < all.bindings.size() && all.bindings[was].size() > 24, "the level's surfaces are not as known");
            Bytes b = all.bindings[was];
            const std::size_t first = be32(&b[4]) - 4, many = b[23];
            need(first + many * 140 <= b.size(), "the level's surfaces are not as known");
            for (std::size_t k = 0; k < many; ++k)
            {
                std::uint8_t *at = &b[first + k * 140 + 4];
                const std::string has(reinterpret_cast<const char *>(at), strnlen(reinterpret_cast<const char *>(at), 127));
                if (const std::string now = instead(has, german, scout); !now.empty()) std::memset(at, 0, 128), std::memcpy(at, now.data(), now.size());
            }
            if (b == all.bindings[was]) continue;
            const auto [it, fresh] = made.emplace(std::pair{was, b}, std::uint32_t(all.bindings.size())); // one of its own: plants and others use the same
            if (fresh) all.bindings.push_back(std::move(b));
            put32(&entry[44], it->second), ++changed;
        }
    }
    return all.write();
}
inline void level(Files &files)
{
    int changed = 0, lists = 0;
    Made put;
    for (const std::string &n : files.names("levels/", "/shaders/single.res"))
    {
        int here = 0;
        Bytes now = surfaces(files.read(n), here);
        if (here) put.emplace_back(n, std::move(now)), changed += here;
    }
    need(changed > 0, "the level has no surfaces of the soldiers");
    for (const std::string &n : files.names("levels/", "/levelreferencedassetsdata.dbx"))
    {
        std::vector<bf1943::lvl::Node> roots;
        need(bf1943::lvl::ParseDbx(files.read(n), roots) && !roots.empty() && !roots[0].children.empty(), "the list of what the level loads is not as known");
        std::vector<bf1943::lvl::Node> &names = bf::reborn::large::own::field(roots[0].children[0], "ReferencedAssets").children;
        std::set<std::string> gone;
        for (const char *g : kGone) gone.insert(kThird + g);
        if (std::erase_if(names, [&](const bf1943::lvl::Node &x) { return gone.count(bf1943::lvl::Lower(x.text)) > 0; }) == 0) continue;
        for (const std::string &o : kOurs) { bf1943::lvl::Node x; x.tag = "item", x.kind = 2, x.text = o; names.push_back(std::move(x)); }
        put.emplace_back(n, bf1943::lvl::WriteDbx(roots)), ++lists;
    }
    need(lists == 1, "the list of what the level loads is not as known");
    for (auto &[name, bytes] : put) files.put(name, std::move(bytes));
}

} // namespace bf::reborn::sides::soldiers

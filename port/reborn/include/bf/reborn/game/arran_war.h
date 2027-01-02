// The war on the Isle of Arran (docs/r2d/arran.md): columns of smoke and fires that never end, and shot down vehicles that stay where
// the layout puts them. Both are words for a layout's `put`. The game has all of it, but only for a moment: a fire lasts as long as the
// wreck it burns in, and a wreck goes after 45 seconds. So here are copies with ids of ours: an effect that is seen from further away,
// and a wreck that is a still thing like a house, made of the pieces that the game's wreck shows, with its collision, for ever. It wears
// the vehicle's paint as a fire leaves it, so nobody runs to a wreck and wants to drive it.
// Nothing of the game is in here, all of it comes out of the player's own files while the level is made.
#pragma once

#include "large_vehicles.h"
#include "own_things.h"

#include <bit>
#include <set>

namespace bf::reborn::large::arran::war
{

inline constexpr int kRecipe = 6; // counts up whenever this file makes something else
inline constexpr const char *kSpace = "arran war", *kPrograms = "Levels/Arran_War/Shaders/Single";

// Smoke that rises higher than the game's, whose columns end at 25 m: whose puffs it takes, how many come in a second, how long each
// lives (seconds), how large it gets, how wide the place is that they come from (metres), and how much the wind takes them along.
// `lift`: how fast they set out (metres a second); none: as the game's, which rise with the square of their life. `cover`: how much one puff
// hides of what is behind it, half of the most it does; none: as the game's. `pale`: how light they are; none: as the game's.
// `tall`: how high the place is that they come from (none: they come from the ground). `rough`: how much they stray; none: as the game's.
// `opens`: a puff grows as long as it lives and fades slowly, so that the head of a column is wide and soft and no single balls fly there.
struct Plume { const char *emitter; float rate, life, size, foot, wind, lift, cover, pale, tall, rough; bool opens; };
// `far`: from how far away one sees it, in metres (none: as the game has it).
struct Lasting { const char *name, *like; float far; Plume smoke; };
inline constexpr std::array<Lasting, 7> kLasting{{
    {"smoke_column", "effects/firesmoke/heavyfire/effect_heavyfire_m_01", 1700, {"emitters/firesmoke/smokepillardense/emitter_smokepillardense_m_01", 4.3f, 26, 18, 2.4f, .15f, 0, 0, 0, 0, .03f, true}},
    {"smoke_soft", "fx/firesmoke/smokepillarsoft/fx_smokepillarsoft_l", 900, {"fx/firesmoke/smokepillarsoft/emitter_l/em_smokepillarsoft_smoke_l_01", 3, 20, 13, 0, .2f, 2.4f, .95f, .26f, 0, 0, true}},
    {"fire_big", "fx/firesmoke/heavyfire/fx_heavyfire_l", 0, {}},
    {"fire_small", "fx/firesmoke/heavyfire/fx_heavyfire_m", 600, {}}, // (with the game's own column of 25 m, and our flames as the column has them)
    {"haze", "effects/tests/effect_smokeambienttest_01", 150, {}},
    {"fog", "effects/gameplay/effect_ambient_fog_medium", 110, {"emitters/gameplay/emitter_ambient_fog_m_01", 3.5f, 14, 7, 24, 0, 0, .05f, .34f, .5f, 0, false}}, // low mist, a man stands out of it. With .74 and .08 it shone like a lamp in the evening
    {"cloud", "effects/gameplay/effect_clouds_01", 2200, {"emitters/gameplay/emitter_clouds_01", 1, 48, 42, 110, 0, 0, .15f, .60f, 12, 0, false}}, // a bank of mist on a mountain
}};
// The ball round it, by which the game knows whether the camera can see it: its height and how far it reaches. `shapes`: of those that
// soldiers and vehicles meet, how many stay (none: all). A plane's second and third are its wings, and the wreck has none. `soot`: how much
// of it is black, from 0 to 1.
struct Wreck { const char *name, *like; double high, reach; uint32_t shapes; double soot; };
inline constexpr std::array<Wreck, 7> kWrecks{{
    {"wreck_sherman", "objects/vehicles/beach/m4-sherman/m4-sherman_wreck", 1.3, 3.9, 0, .62},
    {"wreck_type97", "objects/vehicles/beach/type97-chiha/type97-chiha_wreck", 1.1, 3.6, 0, .62},
    {"wreck_jeep", "objects/vehicles/beach/willys-mb/willys-mb_wreck", .8, 2.6, 0, .6},
    {"wreck_kurogane", "objects/vehicles/beach/kurogane/kurogane_wreck", .8, 2.7, 0, .6},
    {"wreck_boat", "objects/vehicles/beach/lcvp-landingcraft/lcvp-landingcraft_wreck", 1.2, 5.6, 0, .3},
    {"wreck_corsair", "objects/vehicles/beach/us_corsair/us_corsair_wreck", .6, 7.5, 1, .5},
    {"wreck_zero", "objects/vehicles/beach/jap_zero_fighter/zero_fighter_wreck", .6, 7.5, 1, .5},
}};
inline constexpr const char *kStill = "objects/street_objects/shed_t01v01/shed_t01v01"; // whose still thing is the pattern

inline std::string path_of(const std::string &name, bool effect) { return (effect ? "Effects/Arran/" : "Objects/Arran/") + name + "/" + name; }
inline std::string id_of(const std::string &name, bool effect) { return lvl::Guid(kSpace, name + (effect ? "/EffectAsset 1" : "/ObjectBlueprint 1")); }
inline bool lasts(const Node &n) { return lvl::RefOf(n, "ReferencedObject").rfind("effects/arran/", 0) == 0; }

// What burns in our houses when they are shot: the game's own tiny things, as its beach houses have them, one fire, one small fire and the
// dust of a broken room in each. Nobody sees them or falls over them: each is a dark little square that lies a hand under the floor. Places in
// the house's own metres (right, up, front), each fire behind a window and beside the ways.
struct Inside { const char *house, *what; double x, y, z; };
inline constexpr const char *kBurns = "houseeffects_fire_t01", *kBurnsSmall = "houseeffect_fire_t02_small", *kDust = "houseeffects_fog_t01";
inline constexpr std::array<Inside, 19> kInside{{
    {"cottage_a", kBurns, -3, .1, .6}, {"cottage_a", kBurnsSmall, 3.4, .1, 1.4}, {"cottage_a", kDust, -1, .1, -.5},
    {"cottage_b", kBurns, -3.4, .1, 1.5}, {"cottage_b", kBurnsSmall, 3.9, .1, 1.8}, {"cottage_b", kDust, -1, .1, .5},
    {"barn", kBurns, -4.4, .03, .8}, {"barn", kBurnsSmall, 4.4, .03, -1.2}, {"barn", kDust, 0, .03, 0},
    {"church", kBurns, -1.9, .1, -6.4}, {"church", kBurnsSmall, 1.9, .1, 2.6}, {"church", kDust, 0, .1, -3},
    {"boathouse", kBurns, -2.5, .03, 3.2}, {"boathouse", kBurnsSmall, 2.6, .03, -3.2}, {"boathouse", kDust, 0, .03, -2.5},
    {"castle", kBurns, -2.5, .1, -3.2}, {"castle", kBurnsSmall, 6.4, .1, 1.8}, {"castle", kBurnsSmall, -10.4, .1, 4.4}, {"castle", kDust, 0, .1, -1},
}};

// How much room a thing of ours takes, in which nothing grows; below nought: it is none of ours.
inline double room(const std::string &what)
{
    for (const Lasting &e : kLasting) if (what == e.name) return 2;
    for (const Wreck &w : kWrecks) if (what == w.name) return w.reach;
    return -1;
}

// The collision of a wreck, standing still: the body that soldiers and vehicles meet gets what makes the other one, which only bullets
// meet, a fixed one. No mass, no movement, nothing that wakes it.
inline Bytes still(const Bytes &file, uint32_t shapes)
{
    Packed p(file);
    const std::vector<uint32_t> bodies = p.of("hkRigidBody");
    need(bodies.size() == 2, "a wreck's collision is not as known");
    const auto letter = [&](uint32_t o) { return p.data.at(o + 0x200); };
    const uint32_t fixed = letter(bodies[0]) == 'e' ? bodies[0] : bodies[1], moves = fixed == bodies[0] ? bodies[1] : bodies[0];
    need(letter(fixed) == 'e' && letter(moves) == 'h' && be32(&p.data.at(fixed + 0x17C)) == 0 && be32(&p.data.at(moves + 0x17C)) != 0, "a wreck's collision is not as known");
    for (uint32_t o = 0x20; o < 0x200; o += 4)
        if (o != 0x48 && o != 0x150 && !(o >= 0x90 && o < 0xA0)) std::copy_n(p.data.begin() + fixed + o, 4, p.data.begin() + moves + o);
    std::erase_if(p.global, [&](const auto &g) { return g[0] == moves + 0x90; });
    if (shapes)
    {
        const uint32_t list = p.to(moves + 16), rows = p.to(list + 0x18), first = p.to(rows);
        need(shapes == 1 && be32(&p.data.at(list + 0x1C)) == 3 && be32(&p.data.at(rows + 12)) == 3, "a wreck's collision is not as known");
        set32(&p.data[list + 0x1C], 1), set32(&p.data[rows + 12], 1);
        for (uint32_t c = 0; c < 12; c += 4) setf(&p.data.at(list + 0x30 + c), bef(&p.data.at(first + 32 + c)) + .05f), setf(&p.data.at(list + 0x40 + c), bef(&p.data.at(first + 48 + c)));
    }
    return p.write(Bytes(file.begin(), file.begin() + ptrdiff_t(p.pack)));
}

// ---- its paint

// Where each size of one of the game's pictures lies in its file: where its room begins, how many blocks a row of the room has, where in the
// room it begins, and how many blocks it has across and down. The sizes of 16 points and less share one room.
struct Size { size_t at; int row, x, y, wide, high; };
inline std::vector<Size> sizes_of(int w, int h, int many, int each, size_t &all)
{
    const int across = std::countr_zero(unsigned(w)), down = std::countr_zero(unsigned(h)), small = std::max(0, std::min(across, down) - 4);
    std::vector<Size> out;
    size_t shared = 0;
    int row = 0;
    all = 0;
    for (int n = 0; n < many; ++n)
    {
        const int wide = (std::max(1, w >> n) + 3) / 4, high = (std::max(1, h >> n) + 3) / 4, r = (wide + 31) & ~31;
        const size_t room = size_t(r) * size_t((high + 31) & ~31) * size_t(each);
        if (n < small || many == 1) { out.push_back({all, r, 0, 0, wide, high}), all += room; continue; }
        if (!row) shared = all, row = r, all += room;
        const int k = n - small, off = (k < 3 ? 16 >> k : (1 << ((across > down ? across : down) - small)) >> (k - 2)) / 4;
        const bool below = (k < 3) == (across > down);
        out.push_back({shared, row, below ? 0 : off, below ? off : 0, wide, high});
    }
    return out;
}

// Soft patches with no order in them, from 0 to 1: `cell` is how large they are.
inline double patches(double u, double v, double cell, uint32_t which)
{
    const auto at = [&](double i, double j) {
        uint32_t h = uint32_t(int(i)) * 0x9E3779B1u ^ uint32_t(int(j)) * 0x85EBCA77u ^ which * 0xC2B2AE3Du;
        h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12, h *= 0x297A2D39u, h ^= h >> 15;
        return double(h & 255) / 255;
    };
    const double i = std::floor(u / cell), j = std::floor(v / cell), x = u / cell - i, y = v / cell - j, a = x * x * (3 - 2 * x), b = y * y * (3 - 2 * y);
    return (at(i, j) * (1 - a) + at(i + 1, j) * a) * (1 - b) + (at(i, j + 1) * (1 - a) + at(i + 1, j + 1) * a) * b;
}

using Rgb = std::array<float, 3>;
inline Rgb colour(uint32_t v) { return {float(v >> 11) / 31, float(v >> 5 & 63) / 63, float(v & 31) / 31}; }
inline uint32_t number(const Rgb &c)
{
    const auto part = [](float x, float most) { return uint32_t(std::lround(std::clamp(x, 0.f, 1.f) * most)); };
    return part(c[0], 31) << 11 | part(c[1], 63) << 5 | part(c[2], 31);
}
inline float light(const Rgb &c) { return .3f * c[0] + .59f * c[1] + .11f * c[2]; }

// The 16 points of a block of 4 x 4: a picture keeps two colours for them, and for each point two bits that say where between the two it lies.
// `four`: a kind of picture whose blocks always have four such places. In the other kind the smaller number first says that there are three.
inline void opened(const uint8_t *c, bool four, std::array<Rgb, 16> &p)
{
    const uint32_t a = be16(c), b = be16(c + 2), bits = uint32_t(be16(c + 6)) << 16 | be16(c + 4);
    const Rgb u = colour(a), v = colour(b);
    for (size_t k = 0; k < 16; ++k)
    {
        const uint32_t i = bits >> 2 * k & 3;
        const float f = i < 2 ? 1 - float(i) : four || a > b ? float(4 - i) / 3 : .5f;
        for (size_t q = 0; q < 3; ++q) p[k][q] = u[q] * f + v[q] * (1 - f);
    }
}

// And back: the ends of the line along which the 16 colours lie, each point at the nearest of the four places on it, and then once more the
// ends that suit those places best.
inline void closed(const std::array<Rgb, 16> &p, uint8_t *c)
{
    const auto dot = [](const Rgb &a, const Rgb &b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    Rgb mean{}, along{1, 1, 1}, ends[2];
    for (const Rgb &x : p) for (size_t q = 0; q < 3; ++q) mean[q] += x[q] / 16;
    std::array<Rgb, 3> spread{};
    for (const Rgb &x : p) for (size_t i = 0; i < 3; ++i) for (size_t j = 0; j < 3; ++j) spread[i][j] += (x[i] - mean[i]) * (x[j] - mean[j]);
    for (int n = 0; n < 4; ++n)
    {
        const Rgb w{dot(spread[0], along), dot(spread[1], along), dot(spread[2], along)};
        const float most = std::max({std::abs(w[0]), std::abs(w[1]), std::abs(w[2])});
        if (most < 1e-9f) break;
        for (size_t q = 0; q < 3; ++q) along[q] = w[q] / most;
    }
    float low = 0, high = 0;
    for (const Rgb &x : p) { const float s = (dot(x, along) - dot(mean, along)) / dot(along, along); low = std::min(low, s), high = std::max(high, s); }
    for (size_t q = 0; q < 3; ++q) ends[0][q] = mean[q] + along[q] * high, ends[1][q] = mean[q] + along[q] * low;
    uint32_t one = 0, two = 0, bits = 0;
    for (int pass = 0; pass < 2; ++pass)
    {
        one = number(ends[0]), two = number(ends[1]);
        if (one < two) std::swap(one, two);
        const Rgb u = colour(one), v = colour(two), d{u[0] - v[0], u[1] - v[1], u[2] - v[2]};
        const float all = dot(d, d), from = dot(v, d);
        float aa = 0, ab = 0, bb = 0;
        Rgb pa{}, pb{};
        bits = 0;
        for (size_t k = 0; k < 16; ++k)
        {
            const uint32_t n = all > 0 ? uint32_t(std::clamp((dot(p[k], d) - from) / all, 0.f, 1.f) * 3 + .5f) : 3;
            constexpr uint32_t kBits[4]{1, 3, 2, 0};
            bits |= kBits[n] << 2 * k;
            const float f = float(n) / 3;
            aa += f * f, ab += f * (1 - f), bb += (1 - f) * (1 - f);
            for (size_t q = 0; q < 3; ++q) pa[q] += p[k][q] * f, pb[q] += p[k][q] * (1 - f);
        }
        const float whole = aa * bb - ab * ab;
        if (pass || whole < 1e-4f) break;
        for (size_t q = 0; q < 3; ++q) ends[0][q] = (pa[q] * bb - pb[q] * ab) / whole, ends[1][q] = (pb[q] * aa - pa[q] * ab) / whole;
    }
    set16(c, one), set16(c + 2, two), set16(c + 4, bits & 0xffff), set16(c + 6, bits >> 16);
}

// What a fire leaves of a vehicle's paint: black soot in large patches, rust and pale ash beside it, and here and there the old paint, dirty.
// The lines and shadows that are drawn in the picture stay. Each loses its largest size, and one that is over 1,024 points wide the next one
// too: soot has no fine lines, and the game has 512 MB for a whole level. `signs`: a picture of stars, suns and numbers, one kind in its red,
// one in its green and one in its blue, for the program to choose: they only fade, and keep all sizes.
inline Bytes burnt(const Bytes &f, double soot, uint32_t seed, bool signs)
{
    const char *const other = "a wreck's picture is not as known";
    need(f.size() > 92 && be32(&f[4]) == 0 && (be32(&f[8]) == 0 || be32(&f[8]) == 2), other);
    const int w = int(be32(&f[16])), h = int(be32(&f[20])), many = int(be32(&f[28])), each = be32(&f[8]) ? 16 : 8, less = (w > 1024) + !signs;
    need(w >= 16 && h >= 16 && w <= 4096 && h <= 4096 && std::has_single_bit(unsigned(w)) && std::has_single_bit(unsigned(h)) && many > less && many < 14, other);
    size_t had = 0, has = 0;
    const std::vector<Size> from = sizes_of(w, h, many, each, had), to = sizes_of(w >> less, h >> less, many - less, each, has);
    need(f.size() == 92 + had, other);
    Bytes o(f.begin(), f.begin() + 92);
    o.resize(92 + has);
    set32(&o[16], uint32_t(w >> less)), set32(&o[20], uint32_t(h >> less)), set32(&o[28], uint32_t(many - less)), set32(&o[32], uint32_t(has));
    const auto source = [&](const Size &s, int x, int y) { return &f[92 + s.at + tiled(s.x + x, s.y + y, s.row, each) * size_t(each)]; };
    // How light the paint is, where it is not in the shade: a fifth of the picture is lighter.
    std::array<int, 256> how{};
    const Size &first = from[size_t(less)];
    for (int y = 0; y < first.high; ++y) for (int x = 0; x < first.wide; ++x) { const uint8_t *c = source(first, x, y) + each - 8; ++how[size_t(127.5f * (light(colour(be16(c))) + light(colour(be16(c + 2)))))]; }
    int top = 255;
    for (int k = first.high * first.wide / 5; top > 5 && (k -= how[size_t(top)]) > 0; --top) {}
    const auto step = [](float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.f, 1.f); return t * t * (3 - 2 * t); };
    const float s = float(soot) / 2;
    const auto burn = [&](const Rgb &c, float one, float two) {
        const float black = .86f * step(.60f - s, .80f - s, one), rust = .85f * step(.42f, .62f, two), ash = .7f * step(.60f, .74f, 1 - one) * step(.4f, .6f, 1 - two), r = .14f + .76f * std::min(1.6f, light(c) * 255 / float(top));
        constexpr Rgb kRust{.30f, .16f, .088f}, kAsh{.40f, .385f, .355f}, kSoot{.135f, .128f, .12f};
        Rgb p;
        for (size_t q = 0; q < 3; ++q)
        {
            if (signs) { p[q] = c[q] * (.5f - .45f * black); continue; }
            p[q] = c[q] * .62f;
            p[q] += (kRust[q] * r - p[q]) * rust, p[q] += (kAsh[q] * r - p[q]) * ash, p[q] += (kSoot[q] * (r * 1.05f - .03f) - p[q]) * black;
        }
        return p;
    };
    // The patches are worked out at the corners of the blocks and go over softly between them. So every point has a colour of its own.
    const double k = 256. / std::max(first.wide, first.high);
    std::vector<std::array<float, 2>> at;
    for (int y = 0; y <= first.high; ++y)
        for (int x = 0; x <= first.wide; ++x)
        {
            const double u = x * k, v = y * k;
            at.push_back({float(.5 * patches(u, v, 26, seed) + .3 * patches(u, v, 9, seed + 1) + .2 * patches(u, v, 3, seed + 2)),
                          float(.5 * patches(u, v, 15, seed + 3) + .3 * patches(u, v, 5, seed + 4) + .2 * patches(u, v, 2, seed + 5))});
        }
    int wide = w >> less, high = h >> less;
    std::vector<Rgb> now(size_t(wide) * size_t(high));
    std::array<Rgb, 16> p;
    for (int y = 0; y < first.high; ++y)
        for (int x = 0; x < first.wide; ++x)
        {
            opened(source(first, x, y) + each - 8, each == 16, p);
            const auto *a = &at[size_t(y * (first.wide + 1) + x)], *b = a + first.wide + 1;
            for (int n = 0; n < 16; ++n)
            {
                const float i = (float(n % 4) + .5f) / 4, j = (float(n / 4) + .5f) / 4;
                const auto here = [&](size_t q) { return (a[0][q] * (1 - i) + a[1][q] * i) * (1 - j) + (b[0][q] * (1 - i) + b[1][q] * i) * j; };
                now[size_t((y * 4 + n / 4) * wide + x * 4 + n % 4)] = burn(p[size_t(n)], here(0), here(1));
            }
        }
    for (size_t n = 0; n < to.size(); ++n)
    {
        const Size &b = to[n];
        for (int y = 0; y < b.high; ++y)
            for (int x = 0; x < b.wide; ++x)
            {
                for (int q = 0; q < 16; ++q) p[size_t(q)] = now[size_t(std::min(y * 4 + q / 4, high - 1) * wide + std::min(x * 4 + q % 4, wide - 1))];
                uint8_t *c = &o[92 + b.at + tiled(b.x + x, b.y + y, b.row, each) * size_t(each)];
                std::copy_n(source(from[n + size_t(less)], x, y), each - 8, c); // (how much one sees through it, where the picture says that)
                closed(p, c + each - 8);
            }
        // The next size: each point out of four.
        const int nw = std::max(1, wide / 2), nh = std::max(1, high / 2);
        std::vector<Rgb> next(size_t(nw) * size_t(nh));
        for (int y = 0; y < nh; ++y)
            for (int x = 0; x < nw; ++x)
                for (int q = 0; q < 4; ++q)
                    for (size_t i = 0; i < 3; ++i) next[size_t(y * nw + x)][i] += now[size_t(std::min(y * 2 + q / 2, high - 1) * wide + std::min(x * 2 + q % 2, wide - 1))][i] / 4;
        now = std::move(next), wide = nw, high = nh;
    }
    return o;
}

// A wreck's shape is the vehicle's, under a name of ours: that is what can have a paint of its own.
struct Shape { std::string was, now; double soot; };
template <class Find> std::string shape_of(const Wreck &w, const std::string &like, const Find &find, std::vector<lvl::OutEntry> &out, std::vector<Shape> &shapes)
{
    const std::string file = like.substr(0, like.rfind('/')), path = path_of(w.name, false) + "_Mesh", low = lvl::Lower(path);
    own::Copy c(find(file + ".dbx").first, kSpace, std::string(w.name) + " mesh");
    Node &a = c.one("CompositeMeshAsset");
    const std::string was = lvl::TextOf(a, "Name"), key = was + "/";
    lvl::SetAttr(a, "id", own::last(path)), own::set_text(a, "Name", path), own::set_text(a, "SootType", "StDisabled");
    for (Node &n : c.roots[0].children) if (own::kind(n) == "MeshShaderSetAsset") own::set_text(n, "Name", path);
    // The file that says what the shape is made of names it with each of its sets of surfaces.
    const auto sets = find(file + ".res");
    const std::string text(sets.first.begin(), sets.first.end());
    std::string now;
    size_t at = 0, many = 0;
    for (size_t k; (k = text.find(key, at)) != std::string::npos; ++many)
    {
        const size_t id = k + key.size();
        const auto it = id + 36 < text.size() ? c.now.find(lvl::Lower(text.substr(id, 36))) : c.now.end();
        need(it != c.now.end(), "a vehicle's shape is not as known");
        now += text.substr(at, k - at) + path + "/" + lvl::Upper(it->second), at = id + 36;
    }
    need(many > 0, "a vehicle's shape is not as known");
    now += text.substr(at);
    out.push_back({low + ".res", sets.second, Bytes(now.begin(), now.end())});
    for (int k = 0; k < own::number_of(a, "LodCount"); ++k)
    {
        const std::string step = "_lod" + std::to_string(k) + "_data.res";
        auto data = find(file + step);
        out.push_back({low + step, data.second, std::move(data.first)});
    }
    shapes.push_back({was, path, w.soot});
    const std::string to = low + "/" + lvl::IdOf(a);
    out.push_back({low + ".dbx", "<non-resource>", c.write()});
    return to;
}

// The programs that draw the vehicles draw the wrecks too, with the burnt pictures in the places of the others.
template <class Find> void paint(const std::vector<lvl::OutEntry> &entries, const std::vector<Shape> &shapes, const Find &find, std::vector<lvl::OutEntry> &out)
{
    for (const lvl::OutEntry &e : entries)
    {
        if (e.type != "Dx9ShaderDatabase") continue;
        const own::Shaders s(e.bytes);
        std::vector<own::Look> looks;
        std::vector<own::Pair> forms;
        std::map<std::string, std::string> ours; // the game's picture -> ours; none: it stays
        size_t known = 0;
        for (const Shape &p : shapes)
        {
            const std::string low = lvl::Lower(p.was);
            const size_t before = looks.size();
            for (const own::Shaders::Name &n : s.names[0]) if (lvl::Lower(n.text).rfind(low + "/", 0) == 0) looks.push_back({p.now + n.text.substr(p.was.size()), n.text, {}});
            known += looks.size() > before;
            for (const own::Shaders::Name &n : s.names[2])
                if (lvl::Lower(n.text).rfind(low + "_lod", 0) == 0) { char x[9]; std::snprintf(x, sizeof(x), "%02x%02x%02x%02x", n.key[0], n.key[1], n.key[2], n.key[3]); forms.push_back({p.now + n.text.substr(p.was.size()), x}); }
        }
        if (known < shapes.size()) continue; // the level has more lists than one
        for (own::Look &l : looks)
        {
            const double soot = std::find_if(shapes.begin(), shapes.end(), [&](const Shape &p) { return l.surface.rfind(p.now + "/", 0) == 0; })->soot;
            std::set<std::string> seen;
            for (const uint16_t k : s.owner_of(l.like)->entries)
            {
                const uint32_t binding = be32(&s.entries.at(k).at(44));
                if (binding >= s.bindings.size()) continue;
                const Bytes &b = s.bindings[binding];
                need(b.size() > 24 && be32(&b[4]) >= 4 && be32(&b[4]) - 4 + size_t(b[23]) * 140 <= b.size(), "a surface's programs are not as known");
                for (size_t q = 0; q < b[23]; ++q)
                {
                    const char *name = reinterpret_cast<const char *>(&b[be32(&b[4]) - 4 + q * 140 + 4]);
                    const std::string was(name, strnlen(name, 128)), low = lvl::Lower(was);
                    if (!seen.insert(low).second) continue;
                    const auto [it, fresh] = ours.try_emplace(low);
                    if (fresh && low.find("rotor") == std::string::npos) // (the disc of a turning propeller)
                    {
                        const auto picture = find(low + ".res");
                        if (picture.first.size() > 92 && be32(&picture.first[4]) == 0 && (be32(&picture.first[8]) == 0 || be32(&picture.first[8]) == 2)) // colours; not what makes it rough, nor the sky in it
                            it->second = "Objects/Arran/Burnt/" + own::last(was), out.push_back({lvl::Lower(it->second) + ".res", picture.second, burnt(picture.first, soot, uint32_t(ours.size() * 7), low.find("decal") != std::string::npos)});
                    }
                    if (!it->second.empty()) l.pictures.push_back({was, it->second});
                }
            }
        }
        out.push_back({std::string(kPrograms) + ".res", "Dx9ShaderDatabase", own::programs(s, looks, forms)});
        return;
    }
    need(false, "the level has no programs for our wrecks");
}

// The wreck's partition: of the loose thing that the game drops, the pieces alone, each at its place, on a thing that stands still.
inline void wreck_of(const Wreck &w, const Node &pattern, const std::function<std::pair<Bytes, std::string>(const std::string &)> &find, std::vector<lvl::OutEntry> &out, std::vector<Shape> &painted)
{
    const std::string path = path_of(w.name, false), low = lvl::Lower(path);
    own::Copy c(find(std::string(w.like) + ".dbx").first, kSpace, w.name);
    std::unordered_map<std::string, const Node *> by;
    for (const Node &n : c.roots[0].children) by[lvl::IdOf(n)] = &n;
    const Node banger = c.one("BangerEntityData");
    Node body = c.one("PhysicsEntityData"), blueprint = c.one("ObjectBlueprint"), s = pattern;
    // Its collision, under a name of its own.
    const std::string was = lvl::RefOf(body, "Asset"), file = was.substr(0, was.rfind('/'));
    own::Copy h(find(file + ".dbx").first, kSpace, std::string(w.name) + " havok");
    lvl::SetAttr(h.one("HavokAsset"), "id", std::string(w.name) + "_Havok"), own::set_text(h.one("HavokAsset"), "Name", path + "_Havok");
    out.push_back({low + "_havok.dbx", "<non-resource>", h.write()});
    const auto shapes = find(file + ".res");
    out.push_back({low + "_havok.res", shapes.second, still(shapes.first, w.shapes)});
    own::set_ref(body, "Asset", low + "_havok/" + h.first()), own::field(body, "Mass"), lvl::SetFloat(body, "Mass", -1);
    // Its pieces.
    std::vector<Node> parts, states;
    std::vector<std::string> mine;
    const Node *piece = nullptr;
    for (const Node &n : c.roots[0].children) if (!piece && own::kind(n) == "PartComponentData") piece = &n;
    need(piece != nullptr, "a wreck of the game's is not as known");
    const std::function<void(const std::string &, const lvl::Tf &)> go = [&](const std::string &ref, const lvl::Tf &m) {
        const auto it = by.find(lvl::Lower(ref));
        need(it != by.end(), "a wreck of the game's is not as known");
        const bool turns = own::kind(*it->second) == "ChildComponentData"; // (a tank's turret and the shield of its gun)
        if (!turns && own::kind(*it->second) != "PartComponentData") return; // (its fire)
        Node q = *it->second;
        if (turns) // a piece like the others: both begin with the same fields, and what makes it turn comes after them
        {
            need(q.children.size() > piece->children.size(), "a wreck of the game's is not as known");
            q.children.resize(piece->children.size());
            for (size_t k = 0; k < q.children.size(); ++k) need(lvl::AttrOr(q.children[k], "name") == lvl::AttrOr(piece->children[k], "name"), "a wreck of the game's is not as known");
            lvl::SetAttr(q, "type", lvl::AttrOr(*piece, "type"));
        }
        const lvl::Tf own_ = lvl::GetTf(q);
        lvl::Tf to{};
        for (size_t r = 0; r < 4; ++r) for (size_t k = 0; k < 3; ++k)
            to[r * 4 + k] = own_[r * 4] * m[k] + own_[r * 4 + 1] * m[4 + k] + own_[r * 4 + 2] * m[8 + k] + (r == 3 ? m[12 + k] : 0);
        const std::vector<Node> below = own::field(q, "Components").children;
        for (const Node &x : own::field(q, "HealthStates").children)
        {
            const auto z = by.find(lvl::Lower(lvl::AttrOr(x, "ref")));
            need(z != by.end(), "a wreck of the game's is not as known");
            Node state = *z->second;
            own::field(state, "Effects").children.clear(), own::set_ref(state, "Explosion", "null"), own::set_ref(state, "SpawnedBanger", "null");
            own::field(state, "Health"), lvl::SetFloat(state, "Health", 0); // (as the ruin of a house: what has no health can lose none)
            states.push_back(std::move(state));
        }
        own::field(q, "Components").children.clear(), lvl::SetTf(q, to), own::field(q, "IsSupported"), lvl::SetByte(q, "IsSupported", true);
        mine.push_back(lvl::IdOf(q)), parts.push_back(std::move(q));
        for (const Node &x : below) go(lvl::AttrOr(x, "ref"), to);
    };
    const Node *list = banger.Field("Components");
    need(list && !list->children.empty(), "a wreck of the game's is not as known");
    for (const Node &x : list->children) go(lvl::AttrOr(x, "ref"), lvl::TfAt(0, 0, 0));
    lvl::SetAttr(s, "guid", lvl::AttrOr(banger, "guid")), own::set_text(s, "Name", path), lvl::SetItems(s, "Components", mine), own::set_ref(s, "PhysicsData", lvl::IdOf(body));
    own::set_ref(s, "Mesh", shape_of(w, lvl::RefOf(banger, "Mesh"), find, out, painted)), own::field(s, "ObjectSets").children.clear(), own::field(s, "PartLinks").children.clear();
    lvl::SetAttr(blueprint, "id", w.name), own::set_text(blueprint, "Name", path), own::field(blueprint, "Objects").children.clear(), own::set_ref(blueprint, "Object", lvl::IdOf(s));
    std::vector<Node> all;
    all.push_back(std::move(blueprint)), all.push_back(std::move(s)), all.push_back(std::move(body));
    for (auto *l : {&parts, &states}) for (Node &n : *l) all.push_back(std::move(n));
    c.roots[0].children = std::move(all);
    out.push_back({low + ".dbx", "<non-resource>", c.write()});
}

// As the houses' (arran_models.h): a pattern of each, as if the islands had one. An effect has no number, as the game's own have none.
template <class Leaf> void known(std::vector<Node> &stock, std::unordered_map<int, Leaf> &leaf_of)
{
    const auto like = [&](const char *folder) {
        const auto it = std::find_if(stock.begin(), stock.end(), [&](const Node &n) { return lvl::RefOf(n, "ReferencedObject").rfind(folder, 0) == 0; });
        need(it != stock.end(), "the level has no thing that the war's could follow");
        return *it;
    };
    const Node effect = like("effects/gameplay/"), thing = like("objects/");
    int number = 0x20000001; // over every number of the level's and of the houses: they are only patterns
    const auto add = [&](Node n, const std::string &name, bool lasting) {
        lvl::SetAttr(n, "guid", lvl::Upper(lvl::Guid(kSpace, name + " pattern")));
        own::set_ref(n, "ReferencedObject", lvl::Lower(path_of(name, lasting)) + "/" + id_of(name, lasting)), own::set_ref(n, "MeshShaderSet", "null"), own::set_ref(n, "PhysicsMaterialSet", "null");
        own::set_int(n, "Enumeration", lasting ? 0 : number), lvl::SetTf(n, lvl::TfAt(0, 0, 0));
        if (Node *f = lvl::Field(n, "ObjectSets")) f->children.clear();
        stock.push_back(std::move(n));
    };
    for (const Lasting &e : kLasting) add(effect, e.name, true);
    for (const Wreck &w : kWrecks)
    {
        add(thing, w.name, false);
        for (const int k : {0, 1}) leaf_of[number + k] = Leaf{number + k, 0, w.high, 0, w.reach};
        number += 2;
    }
}

// The game draws the thick inside of a dark puff into the depth as well, as if it were a thing. The sun's rays lie only on what is as far as
// the sky, so against the sun they end at that inside's outline, and the smoke looks like burnt paper. Mist has no such table, and ours none.
inline void no_depth(own::Copy &c) { own::field(c.one("EmitterTemplateData"), "ZOcclusionLookup").bytes.clear(); }

// The puffs of a column of ours, a copy of the game's with other numbers, among the level's own emitters, where the game looks for them.
// Returns their address.
template <class Find> std::string plume(const Lasting &e, const lvl::Archive &base, const Find &find, std::vector<lvl::OutEntry> &out)
{
    const std::string tail = std::string("/") + e.smoke.emitter + ".dbx";
    std::string folder;
    for (const lvl::Entry &x : base.entries) if (const std::string n = lvl::Lower(x.name); n.rfind("levels/", 0) == 0 && n.ends_with(tail)) folder = n.substr(0, n.size() - tail.size());
    need(!folder.empty(), "the level has no smoke that ours could follow");
    own::Copy c(find(folder + tail).first, kSpace, std::string(e.name) + " smoke");
    const std::string name = std::string("Emitters/Arran/") + e.name;
    const auto one = [&](const char *what, const char *field, float v) { Node &n = c.one(what); own::field(n, field), lvl::SetFloat(n, field, v); };
    lvl::SetAttr(c.one("EmitterTemplateData"), "id", e.name), own::set_text(c.one("EmitterDocument"), "Name", name), own::set_text(c.one("EmitterTemplateData"), "Name", name);
    // Of an emitter that is small on the screen the game makes only 35 of 100 puffs (src/emitter/c0724/emitter.cpp), and a column far away
    // falls apart into balls. With so small a share of the screen as its most it is always 35 of 100, so they come as thick near and far.
    one("SpawnRateData", "SpawnRate", e.smoke.rate / .35f), one("SpawnRateData", "DynamicFrequencyAreaClamp", .1f);
    one("UpdateAgeData", "Lifetime", e.smoke.life), one("SpawnSizeData", "Size", e.smoke.size);
    no_depth(c);
    // The game counts how many there are at once. With too few it makes none until the first ones go, and the smoke has a gap.
    Node &all = c.one("EmitterTemplateData");
    if (const int most = int(std::ceil(e.smoke.rate * e.smoke.life)) + 12; own::number_of(all, "MaxCount") < most) own::set_int(all, "MaxCount", most);
    if (e.smoke.rough > 0) one("TurbulanceData", "Intensity", e.smoke.rough);
    if (e.smoke.lift > 0) one("SpawnSpeedData", "Speed", e.smoke.lift), one("GravityData", "Gravity", -.04f);
    const auto several = [&](Node &n, const char *field, std::initializer_list<float> v) {
        Node &f = own::field(n, field);
        need(f.bytes.size() >= v.size() * 4, "a smoke of the game's is not as known");
        size_t at = 0;
        for (const float x : v) setf(&f.bytes[at], x), at += 4;
    };
    if (e.smoke.pale > 0) several(c.one("UpdateColorData"), "Color", {e.smoke.pale, e.smoke.pale, e.smoke.pale});
    if (e.smoke.foot > 0) several(c.one("BoxEvaluatorData"), "Dimensions", {e.smoke.foot, e.smoke.tall > 0 ? e.smoke.tall : .3f, e.smoke.foot});
    const std::string bends = lvl::Lower(lvl::RefOf(c.one("LocalForceData"), "Pre")), covers = lvl::Lower(lvl::RefOf(c.one("UpdateTransparencyData"), "Pre"));
    const std::string sizes = e.smoke.opens ? lvl::Lower(lvl::RefOf(c.one("UpdateSizeData"), "Pre")) : std::string();
    for (Node &n : c.roots[0].children)
        if (e.smoke.wind > 0 && lvl::IdOf(n) == bends) several(n, "Coefficients", {0, 0, 1, .1f}), lvl::SetFloat(n, "ScaleValue", e.smoke.wind), lvl::SetFloat(n, "MinClamp", 0);
        else if (e.smoke.opens && lvl::IdOf(n) == sizes) several(n, "Coefficients", {0, 0, .76f, .24f});
        else if (lvl::IdOf(n) == covers)
        {
            if (e.smoke.opens) several(n, "Coefficients", {6.14f, -12.01f, 5.57f, .3f});
            if (e.smoke.cover > 0) lvl::SetFloat(n, "ScaleValue", e.smoke.cover);
        }
    // The game cuts each puff's square off where its own thin mist has faded. Ours hides four times as much, so there it still shows, and the
    // cut is a straight edge in the dark. A quarter further out nothing is left of it.
    if (e.smoke.cover > 0 && !e.smoke.opens)
    {
        Node &corners = own::field(c.one("UpdateClipScaleData"), "Lookup");
        need(corners.bytes.size() == 33 * 4 * 4, "a mist of the game's is not as known");
        for (size_t at = 0; at < corners.bytes.size(); at += 4) setf(&corners.bytes[at], std::min(1.f, bef(&corners.bytes[at]) * 1.25f));
    }
    out.push_back({folder + "/" + lvl::Lower(name) + ".dbx", "<non-resource>", c.write()});
    return lvl::Lower(name) + "/" + lvl::IdOf(c.one("EmitterDocument"));
}

// The fire at a column's foot and the small one: of the two that the game has the one that is as orange as a burning tank's, the other is
// pink. It is 9 m high and hides a road from a whole squad, so ours is three fifths as high and as wide. Its flames live shorter, because
// small ones are quicker.
inline constexpr const char *kPink = "emitters/firesmoke/heavyfire/m/", *kOrange = "fx/firesmoke/heavyfire/emitter_m/em_heavyfire_fire_m_01";
inline constexpr float kFlames = .6f;
template <class Find> std::string flames(const lvl::Archive &base, const Find &find, std::vector<lvl::OutEntry> &out)
{
    const std::string tail = std::string("/") + kOrange + ".dbx", name = "Emitters/Arran/flames";
    std::string folder;
    for (const lvl::Entry &x : base.entries) if (const std::string n = lvl::Lower(x.name); n.rfind("levels/", 0) == 0 && n.ends_with(tail)) folder = n.substr(0, n.size() - tail.size());
    need(!folder.empty(), "the level has no fire that ours could follow");
    own::Copy c(find(folder + tail).first, kSpace, "flames");
    lvl::SetAttr(c.one("EmitterTemplateData"), "id", "flames"), own::set_text(c.one("EmitterDocument"), "Name", name), own::set_text(c.one("EmitterTemplateData"), "Name", name);
    const auto less = [&](const char *what, const char *field, float by, std::initializer_list<size_t> which) {
        Node &f = own::field(c.one(what), field);
        for (const size_t k : which) need(f.bytes.size() >= k * 4 + 4, "a fire of the game's is not as known"), setf(&f.bytes[k * 4], bef(&f.bytes[k * 4]) * by);
    };
    const float quick = std::sqrt(kFlames);
    less("SpawnSizeData", "Size", kFlames, {0}), less("BoxEvaluatorData", "Dimensions", kFlames, {0, 2});
    less("UpdateAgeData", "Lifetime", quick, {0}), less("SpawnSpeedData", "Speed", quick, {0});
    out.push_back({folder + "/" + lvl::Lower(name) + ".dbx", "<non-resource>", c.write()});
    return lvl::Lower(name) + "/" + lvl::IdOf(c.one("EmitterDocument"));
}

// The smoke of the small fire: the game's own, but for the depth.
inline constexpr const char *kDark = "fx/firesmoke/heavyfire/emitter_m/em_heavyfire_smoke_m_01";
template <class Find> std::string dark(const lvl::Archive &base, const Find &find, std::vector<lvl::OutEntry> &out)
{
    const std::string tail = std::string("/") + kDark + ".dbx", name = "Emitters/Arran/smoke_small";
    std::string folder;
    for (const lvl::Entry &x : base.entries) if (const std::string n = lvl::Lower(x.name); n.rfind("levels/", 0) == 0 && n.ends_with(tail)) folder = n.substr(0, n.size() - tail.size());
    need(!folder.empty(), "the level has no dark smoke that ours could follow");
    own::Copy c(find(folder + tail).first, kSpace, "smoke_small");
    lvl::SetAttr(c.one("EmitterTemplateData"), "id", "smoke_small"), own::set_text(c.one("EmitterDocument"), "Name", name), own::set_text(c.one("EmitterTemplateData"), "Name", name);
    no_depth(c);
    out.push_back({folder + "/" + lvl::Lower(name) + ".dbx", "<non-resource>", c.write()});
    return lvl::Lower(name) + "/" + lvl::IdOf(c.one("EmitterDocument"));
}

// The files of all that a layout puts somewhere, into the finished level.
inline void put(std::vector<lvl::OutEntry> &entries, const std::vector<Put> &puts, const lvl::Archive &base, const lvl::Archive &common)
{
    std::unordered_set<std::string> wanted;
    for (const Put &q : puts) wanted.insert(q.what);
    const auto find = [&](const std::string &name) {
        for (const lvl::Archive *a : {&base, &common}) if (const lvl::Entry *e = a->Find(lvl::Lower(name))) return std::pair<Bytes, std::string>(a->Bytes(*e), e->type);
        throw std::runtime_error("the game's files have no " + name);
    };
    std::vector<lvl::OutEntry> made;
    std::string fire, smoke; // ours, as soon as something burns
    for (const Lasting &e : kLasting)
    {
        if (!wanted.count(e.name)) continue;
        own::Copy c(find(std::string(e.like) + ".dbx").first, kSpace, e.name);
        const std::string path = path_of(e.name, true);
        lvl::SetAttr(c.one("EffectAsset"), "id", e.name), own::set_text(c.one("EffectAsset"), "Name", path);
        Node &all = c.one("EffectEntityData");
        own::field(all, "CullDistance");
        if (e.far > 0) lvl::SetFloat(all, "CullDistance", e.far);
        const std::string ours = e.smoke.emitter ? plume(e, base, find, made) : std::string();
        for (Node &n : c.roots[0].children)
        {
            if (own::kind(n) != "EmitterEntityData") continue;
            const std::string emits = lvl::RefOf(n, "Emitter");
            if (e.smoke.emitter && emits.rfind(e.smoke.emitter, 0) == 0) own::set_ref(n, "Emitter", ours);
            else if (emits.rfind(std::string(kDark) + "/", 0) == 0)
            {
                if (smoke.empty()) smoke = dark(base, find, made);
                own::set_ref(n, "Emitter", smoke);
            }
            else if (emits.rfind(kPink, 0) == 0 || emits.rfind(std::string(kOrange) + "/", 0) == 0)
            {
                if (fire.empty()) fire = flames(base, find, made);
                own::set_ref(n, "Emitter", fire);
            }
        }
        made.push_back({lvl::Lower(path) + ".dbx", "<non-resource>", c.write()});
    }
    std::optional<Node> pattern;
    std::vector<Shape> painted;
    for (const Wreck &w : kWrecks)
    {
        if (!wanted.count(w.name)) continue;
        if (!pattern) { own::Copy still_(find(std::string(kStill) + ".dbx").first, kSpace, "still"); pattern = still_.one("StaticModelEntityData"); }
        wreck_of(w, *pattern, find, made, painted);
    }
    if (!painted.empty()) paint(entries, painted, find, made);
    if (!made.empty()) own::put_in(entries, std::move(made), painted.empty() ? "" : kPrograms);
}

} // namespace bf::reborn::large::arran::war

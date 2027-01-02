// The large map's things: what stands on Guadalcanal and Iwo Jima set down in the first island's level, and everything of all
// three moved to its island's new place (large_level.h has the ground and the layout).
//
// The game knows a level's things by numbers in one row: first the members of its four groups (trees, bushes, boulders, walls
// and fences: positions in a physics file of each group), then what is placed one by one. Two trees of spheres over the same
// numbers tell it what the camera can see. So the three rows are put behind each other and the two trees are made again.
//
// A layout can also be a sea without the three islands (Layout::alone): they are brought in all the same, since most of what stands
// on the small islands is a copy of one of their things, and at the end everything of theirs goes again.
#pragma once

#include <optional>

#include "arran_models.h"
#include "arran_war.h"
#include "large_physics.h"
#include "large_picture.h"
#include "large_shaders.h"
#include "large_vehicles.h"

namespace bf::reborn::large
{

struct Leaf { int number; double x, y, z, r; };

// The game's tree of spheres: a node's left child is the next one, `Right` says how many nodes further the other child is,
// or it is the thing's number with the highest bit. The middle in sixteenths of a metre, the reach in quarters, rounded outwards.
struct SphereTree
{
    struct Out { int32_t right; float most; int16_t key[4]; };
    std::vector<Out> nodes;
    static std::vector<Leaf> read(const Node &tree)
    {
        std::vector<Leaf> out;
        for (const Node &n : tree.Field("Nodes")->children)
        {
            int32_t right = 0, v[4];
            float most = 0;
            need(n.Field("Right") && n.Field("Right")->Int(right) && n.Field("Max") && n.Field("Max")->Float(most), "the tree of spheres is not as known");
            if (right >= 0) continue;
            const char *keys[4] = {"SphereKeyX", "SphereKeyY", "SphereKeyZ", "SphereKeyW"};
            for (int k = 0; k < 4; ++k) { const Node *f = n.Field(keys[k]); need(f && f->bytes.size() == 2, "the tree of spheres is not as known"); v[k] = int16_t(be16(f->bytes.data())); }
            out.push_back({right & 0x7FFFFFFF, v[0] / 16.0, v[1] / 16.0, v[2] / 16.0, double(most)});
        }
        return out;
    }
    std::array<double, 5> make(std::vector<Leaf> &l, size_t a, size_t b) // the sphere, and the largest leaf in it
    {
        const size_t me = nodes.size();
        nodes.push_back({});
        std::array<double, 5> s{};
        if (b - a == 1)
            s = {l[a].x, l[a].y, l[a].z, l[a].r, l[a].r}, nodes[me].right = int32_t(0x80000000u | uint32_t(l[a].number));
        else
        {
            double lo[3] = {1e9, 1e9, 1e9}, hi[3] = {-1e9, -1e9, -1e9};
            for (size_t k = a; k < b; ++k) { const double p[3] = {l[k].x, l[k].y, l[k].z}; for (int q = 0; q < 3; ++q) lo[q] = std::min(lo[q], p[q]), hi[q] = std::max(hi[q], p[q]); }
            int axis = 0;
            for (int q = 1; q < 3; ++q) if (hi[q] - lo[q] > hi[axis] - lo[axis]) axis = q;
            const size_t half = (a + b) / 2;
            std::nth_element(l.begin() + ptrdiff_t(a), l.begin() + ptrdiff_t(half), l.begin() + ptrdiff_t(b), [&](const Leaf &p, const Leaf &q) {
                const double u = axis == 0 ? p.x : axis == 1 ? p.y : p.z, v = axis == 0 ? q.x : axis == 1 ? q.y : q.z;
                return u != v ? u < v : p.number < q.number; });
            const auto left = make(l, a, half);
            nodes[me].right = int32_t(nodes.size() - me);
            const auto right = make(l, half, b);
            const double d = std::sqrt((left[0] - right[0]) * (left[0] - right[0]) + (left[1] - right[1]) * (left[1] - right[1]) + (left[2] - right[2]) * (left[2] - right[2]));
            if (left[3] >= d + right[3]) s = left;
            else if (right[3] >= d + left[3]) s = right;
            else
            {
                s[3] = (d + left[3] + right[3]) / 2;
                const double t = d > 0 ? (s[3] - left[3]) / d : 0;
                for (int q = 0; q < 3; ++q) s[q] = left[q] + (right[q] - left[q]) * t;
            }
            s[4] = std::max(left[4], right[4]);
        }
        auto word = [](double v) { return int16_t(std::clamp(std::lround(v), -32767L, 32767L)); };
        nodes[me].most = float(s[4]);
        for (int q = 0; q < 3; ++q) nodes[me].key[q] = word(s[q] * 16);
        nodes[me].key[3] = word(std::ceil((s[3] + .1) * 4) + 1);
        return s;
    }
    void write(Node &tree)
    {
        Node *list = lvl::Field(tree, "Nodes");
        need(list && !list->children.empty(), "the tree of spheres is not as known");
        const Node form = list->children.front();
        list->children.clear();
        for (size_t k = 0; k < nodes.size() + 256; ++k) // the game's own end with 256 empty ones
        {
            const Out o = k < nodes.size() ? nodes[k] : Out{};
            Node n = form;
            lvl::SetInt(n, "Right", o.right), lvl::SetFloat(n, "Max", o.most);
            const char *keys[4] = {"SphereKeyX", "SphereKeyY", "SphereKeyZ", "SphereKeyW"};
            for (int q = 0; q < 4; ++q) set16(lvl::Field(n, keys[q])->bytes.data(), uint16_t(o.key[q]));
            list->children.push_back(std::move(n));
        }
    }
};

// The picture of an island's light (2,048 x 2,048, 8 bytes for 4 x 4 points) turned and moved with its island. It covers the
// middle 1,024 m of a level, which hold every island whole, and repeats beyond: so nothing of it is lost by moving. The small
// copies of 32 points and less stay as they are: nobody sees those from the map.
inline void move_picture(Bytes &res, const Island &i)
{
    need(res.size() == 2818140 && be32(&res[16]) == 2048 && be32(&res[20]) == 2048, "an island's light picture is not as known");
    size_t at = 92;
    for (int w = 512, sx = i.x / 2, sz = i.z / 2; w >= 16; at += std::max<size_t>(8192, size_t(w) * w * 8), w /= 2, sx /= 2, sz /= 2)
    {
        const Bytes was(res.begin() + ptrdiff_t(at), res.begin() + ptrdiff_t(at + std::max<size_t>(8192, size_t(w) * w * 8)));
        for (int y = 0; y < w; ++y)
            for (int x = 0; x < w; ++x)
            {
                int c = (x - sx) & (w - 1), r = (y - sz) & (w - 1);
                for (int k = 0; k < i.turn; ++k) { const int t = r; r = c, c = w - 1 - t; }
                const uint8_t *from = &was[tiled(c, r, w, 8) * 8];
                uint8_t *to = &res[at + tiled(x, y, w, 8) * 8];
                std::memcpy(to, from, 4); // the two colours; then two bits for each point, a row a byte, bytes in pairs the other way round
                for (int v = 0; v < 4; ++v)
                {
                    uint8_t row = 0;
                    for (int u = 0; u < 4; ++u)
                    {
                        int a = u, b = v;
                        for (int k = 0; k < i.turn; ++k) { const int t = b; b = a, a = 3 - t; }
                        row |= uint8_t((from[(4 + b) ^ 1] >> (a * 2) & 3) << (u * 2));
                    }
                    to[(4 + v) ^ 1] = row;
                }
            }
    }
}

// And the light of the small islands taken from it, at their new places too, where the island itself has no land in the picture.
inline int stamp_picture(Bytes &res, const Sea &sea, int island)
{
    int lost = 0;
    size_t at = 92;
    for (int w = 512, metres = 2; w >= 16; at += std::max<size_t>(8192, size_t(w) * w * 8), w /= 2, metres *= 2)
        for (size_t k = 0; k < sea.places.pieces.size(); ++k)
        {
            const Piece &p = sea.places.pieces[k];
            if (p.of != island) continue;
            const Shore &body = sea.part[kIslands + k].shore, &whole = sea.part[size_t(island)].shore;
            const int x0 = int(std::floor((p.x + p.by_x - p.reach) / metres)) - 6, z0 = int(std::floor((p.z + p.by_z - p.reach) / metres)) - 6, n = int(p.reach * 2 / metres) + 12;
            for (int z = z0; z <= z0 + n; ++z)
                for (int x = x0; x <= x0 + n; ++x)
                {
                    const double mx = (x + .5) * metres, mz = (z + .5) * metres;
                    if (body.at(mx + 1024, mz + 1024) > std::max(10, metres)) continue;
                    bool taken = false;
                    for (int a = -1; a <= 1; ++a)
                        for (int b = -1; b <= 1; ++b)
                            if (const double u = mx + a * 1024, v = mz + b * 1024; std::abs(u) < 1024 && std::abs(v) < 1024 && whole.at(u + 1024, v + 1024) < 4) taken = true;
                    if (taken) { lost += metres == 2; continue; }
                    const int m = w - 1, fx = (x - p.by_x / metres) & m, fz = (z - p.by_z / metres) & m;
                    std::memcpy(&res[at + tiled(x & m, z & m, w, 8) * 8], &res[at + tiled(fx, fz, w, 8) * 8], 8);
                }
        }
    return lost;
}

// The light of a sea without the islands. Wake Island's and Guadalcanal's pictures are the same land seen from high up, with the shade
// of each island's own houses and trees painted on it, at half a metre a point; a place of the world is at its metres + 512. So where
// one of them is shaded the other is not, and the brighter of the two is that land without any. (Iwo Jima's is another land.) On it
// goes the shade of what stands on the small islands, as the game has it: dark under a roof and under a tree, and a little of it to
// one side.
inline void alone_picture(Bytes &res, const Sea &sea, const std::array<const Bytes *, 2> &of)
{
    using Colours = std::array<std::array<int, 3>, 4>;
    auto word = [](const uint8_t *b, int k) { return int(b[k * 2]) << 8 | b[k * 2 + 1]; };
    auto colours = [&](const uint8_t *b) {
        Colours c{};
        const int w[2] = {word(b, 0), word(b, 1)};
        for (size_t k = 0; k < 2; ++k) c[k] = {(w[k] >> 11 & 31) * 255 / 31, (w[k] >> 5 & 63) * 255 / 63, (w[k] & 31) * 255 / 31};
        for (size_t k = 0; k < 3; ++k) c[2][k] = w[0] > w[1] ? (2 * c[0][k] + c[1][k]) / 3 : (c[0][k] + c[1][k]) / 2, c[3][k] = w[0] > w[1] ? (c[0][k] + 2 * c[1][k]) / 3 : 0;
        return c;
    };
    auto which = [](const uint8_t *b, int u, int v) { return size_t(b[(4 + v) ^ 1] >> (u * 2) & 3); };
    auto bright = [&](const uint8_t *b) {
        const Colours c = colours(b);
        int all = 0;
        for (int v = 0; v < 4; ++v) for (int u = 0; u < 4; ++u) all += c[which(b, u, v)][1];
        return all;
    };
    struct Shade { double x, z, half_x, half_z, c, s, r, far_, reach = 0; };
    std::vector<Shade> shades;
    for (const Put &q : sea.places.puts)
    {
        const double t = q.heading * 3.14159265358979 / 180, cs = std::cos(t), sn = std::sin(t);
        bool house = false;
        for (const Floor &f : kFloors)
            if (q.what == f.kind) house = true, shades.push_back({q.x + cs * f.mid_x + sn * f.mid_z, q.z - sn * f.mid_x + cs * f.mid_z, f.half_x + .3, f.half_z + .3, cs, sn, 0, std::min(f.half_x, f.half_z) > 2 ? 2.5 : 1.0});
        auto is = [&](const char *w) { return q.what.rfind(w, 0) == 0; };
        const double r = house ? 0 : is("acacia") ? 3.4 : is("palmtreesmall") ? 1.4 : is("palmtree") ? 2.2 : is("mebush") ? 1.1 : is("boulder_1") ? 1.5 : is("container") || is("tank") ? 1.8 : 0;
        if (r > 0) shades.push_back({q.x, q.z, 0, 0, 1, 0, r, .8});
    }
    for (Shade &q : shades) q.x -= std::floor((q.x + 512) / 1024) * 1024, q.z -= std::floor((q.z + 512) / 1024) * 1024; // (the picture repeats)
    for (Shade &q : shades) q.reach = std::max({q.r * 1.4, q.half_x, q.half_z}) * 1.42 + q.far_ * 2;
    // How dark a place is, 0 to 1: `soft` is how far a point reaches.
    auto dark = [&](const std::vector<const Shade *> &near_, double x, double z, double soft) {
        double most = 0;
        for (const Shade *q : near_)
        {
            auto out = [&](double px, double pz) { // how far outside
                if (q->r > 0)
                {
                    const double a = std::atan2(px, pz);
                    return std::hypot(px, pz) - q->r * (1 + .18 * std::sin(a * 3 + q->x) + .12 * std::sin(a * 7 + q->z));
                }
                return std::max(std::abs(px * q->c - pz * q->s) - q->half_x, std::abs(px * q->s + pz * q->c) - q->half_z);
            };
            const double here = std::clamp(.5 - out(x - q->x, z - q->z) / soft, 0.0, 1.0);
            const double side = std::clamp(.5 - out(x - q->x - q->far_, z - q->z - q->far_ * .3) / (q->far_ * 1.6), 0.0, 1.0) * .8;
            most = std::max({most, here, side});
        }
        return most;
    };
    for (const Bytes *b : of) need(b && b->size() == 2818140 && be32(&(*b)[16]) == 2048 && be32(&(*b)[20]) == 2048, "an island's light picture is not as known");
    size_t at = 92;
    for (int w = 512, metres = 2; w >= 16; at += std::max<size_t>(8192, size_t(w) * w * 8), w /= 2, metres *= 2)
        for (int z = 0; z < w; ++z)
        {
            std::vector<const Shade *> row; // who is near this row at all
            for (const Shade &q : shades) if (std::abs(q.z - (z * metres - 512.0) - metres / 2.0) < q.reach + metres) row.push_back(&q);
            for (int x = 0; x < w; ++x)
            {
                const size_t to = at + tiled(x, z, w, 8) * 8;
                const uint8_t *best = &(*of[0])[to];
                for (size_t i = 1; i < of.size(); ++i) if (bright(&(*of[i])[to]) > bright(best)) best = &(*of[i])[to];
                std::memcpy(&res[to], best, 8);
                const double mx = x * metres - 512.0, mz = z * metres - 512.0, point = metres / 4.0;
                std::vector<const Shade *> near_;
                for (const Shade *q : row)
                    if (std::abs(q->x - mx - metres / 2.0) < q->reach + metres) near_.push_back(q);
                if (near_.empty()) continue;
                const Colours c = colours(best);
                std::array<std::array<int, 3>, 16> px{};
                bool any = false;
                int low = 0, high = 0;
                for (int k = 0; k < 16; ++k)
                {
                    const double d = dark(near_, mx + (k % 4 + .5) * point, mz + (k / 4 + .5) * point, std::max(.7, point));
                    any |= d > .02;
                    for (size_t q = 0; q < 3; ++q) px[size_t(k)][q] = int(std::lround(c[which(best, k % 4, k / 4)][q] * (1 - .54 * d)));
                    if (px[size_t(k)][1] < px[size_t(low)][1]) low = k;
                    if (px[size_t(k)][1] > px[size_t(high)][1]) high = k;
                }
                if (!any) continue;
                auto packed = [&](const std::array<int, 3> &q) { return (q[0] * 31 + 127) / 255 << 11 | (q[1] * 63 + 127) / 255 << 5 | (q[2] * 31 + 127) / 255; };
                const int hi = packed(px[size_t(high)]), lo = packed(px[size_t(low)]), first = std::max(hi, lo), second = std::min(hi, lo);
                uint8_t *b = &res[to];
                b[0] = uint8_t(first >> 8), b[1] = uint8_t(first), b[2] = uint8_t(second >> 8), b[3] = uint8_t(second);
                const Colours is = colours(b);
                for (int v = 0; v < 4; ++v)
                {
                    uint8_t row = 0;
                    for (int u = 0; u < 4 && first != second; ++u)
                    {
                        size_t near_one = 0;
                        for (size_t q = 1; q < 4; ++q) if (std::abs(is[q][1] - px[size_t(v * 4 + u)][1]) < std::abs(is[near_one][1] - px[size_t(v * 4 + u)][1])) near_one = q;
                        row |= uint8_t(near_one << (u * 2));
                    }
                    b[(4 + v) ^ 1] = row;
                }
            }
        }
}

inline const std::array<const char *, 4> kGroups{"forestentity", "middlegrowthmodelgroupentity", "rigidmodelgroupentity", "staticmodelgroupentity"};

// A thing's way to its new place: turned round a point, then moved. An island's is one of whole quarter turns.
struct Way
{
    double c = 1, s = 0, at_x = 0, at_z = 0, x = 0, y = 0, z = 0;
    static Way of(const Island &i)
    {
        constexpr double C[4] = {1, 0, -1, 0}, S[4] = {0, 1, 0, -1};
        return {C[i.turn & 3], S[i.turn & 3], 0, 0, double(i.x), up_of(i), double(i.z)};
    }
    void turn(double &px, double &pz) const { const double t = px * c + pz * s; pz = pz * c - px * s, px = t; }
    void go(double &px, double &py, double &pz) const { px -= at_x, pz -= at_z, turn(px, pz), px += x, py += y, pz += z; }
    void go(lvl::Tf &m) const { for (int r = 0; r < 3; ++r) turn(m[size_t(r) * 4], m[size_t(r) * 4 + 2]); go(m[12], m[13], m[14]); }
};
inline lvl::Tf standing(double x, double y, double z, double heading) // upright, its front to `heading`
{
    const double a = heading * 3.14159265358979 / 180, c = std::cos(a), s = std::sin(a);
    return {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, x, y, z, 0};
}

inline lvl::Tf leaning(double x, double y, double z, double heading, std::array<double, 3> up) // its feet along a slope
{
    const double a = heading * 3.14159265358979 / 180, l = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    for (double &v : up) v /= l;
    std::array<double, 3> f{std::sin(a), 0, std::cos(a)};
    const double d = f[0] * up[0] + f[2] * up[2];
    for (size_t k = 0; k < 3; ++k) f[k] -= up[k] * d;
    const double m = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (double &v : f) v /= m;
    return {up[1] * f[2] - up[2] * f[1], up[2] * f[0] - up[0] * f[2], up[0] * f[1] - up[1] * f[0], 0, up[0], up[1], up[2], 0, f[0], f[1], f[2], 0, x, y, z, 0};
}

// The trees, bushes, small rocks, sandbags, wire and fences lie in groups, with a fixed number of each kind. So a fourth level of
// the game, the training on Wake Island, gives a set of its own: each of its members goes wherever the layout wants it, and those
// that nobody wants lie under the sea's floor and are never drawn.
inline constexpr const char *kStore = "wake_island_tutorial";
inline constexpr int kSets = kIslands + 1;
// What belongs to a building and never lacks beside it in the game's own levels: its foundation, its ladder, its aerials. Where they
// lie as the building has it: to its right, up, to its front, and turned by.
struct Belongs { const char *to, *what; double x, y, z, heading; };
inline constexpr std::array<Belongs, 12> kBelongs{{
    {"beachhouse_t01", "stoneground", 0, 0, 0, 0}, {"guardtower_t01", "airtowerladder_t01", 0, -3.8, 2.3, 0}, {"airtower_t01", "airtowerladder_t01", 0, .2, 2.8, 0},
    {"airtower_t01", "antenna_01", 0, 15.7, -.3, 0}, {"airtower_t01", "antenna_02", -3.4, 13.1, -3.6, 0}, {"airtower_t01", "antenna_02", 3.6, 13.1, .9, -90},
    {"mil_bunker_t01v01", "laddermetal_t03v01", -3.9, -.3, 2, -90}, {"shed_t01v01", "shed_objectset_threewall_t01v01", 0, 0, 0, 0},
    {"radarbunker_t01", "radar_dish_2", 0, 3.4, 0, -120}, {"radarbunker_t01", "radar_dish_invisible_collision", 0, 3.4, 0, -120}, {"radarbunker_t01", "bomb_lamp", .8, 3.4, 3.1, 124},
    {"lighthouse_t01", "lighthouseladder_t01", 0, 0, 0, 0},
}};
inline const char *folder_of(int i) { return i < kIslands ? kLayout[size_t(i)].folder : kStore; }

// `base` is the first island's level of Conquest, under whatever name; the others' archives are the game's own. The new level's
// files, in their order.
// Metres from the middle, on each side: how far planes may fly out. At 2,040 m a plane hangs in the air, since the physics' world ends
// and positions go over the network only up to 2,048 m. A fighter that flies straight out and turns at the warning goes 244 m further.
inline constexpr double kPlanesEdge = 1750;
inline std::vector<lvl::OutEntry> make_level(const Sea &sea, const lvl::Archive &base, const std::filesystem::path &levels, Report &said, Bytes *chart = nullptr)
{
    const std::string home = kLayout[0].folder;
    std::string main;
    for (const lvl::Entry &e : base.entries)
        if (const std::string n = lvl::Lower(e.name); n.rfind("levels/", 0) == 0 && n.find('/', 7) == std::string::npos && n.size() > 4 &&
                                                        n.find("_description") == std::string::npos && n.compare(n.size() - 4, 4, ".dbx") == 0) main = n;
    lvl::Partition P;
    need(!main.empty() && P.Load(base.Bytes(main)) && P.level, "the first island's level is not as known");
    std::array<lvl::Archive, kSets> own;
    std::array<lvl::Partition, kSets> part;
    for (int i = 1; i < kSets; ++i) // the first island's is `base`
    {
        need(own[i].Load(levels / folder_of(i) / "reduced-level-00.fbrb"), "an island's level could not be read");
        need(part[i].Load(own[i].Bytes("levels/" + std::string(folder_of(i)) + ".dbx")) && part[i].level, "an island's level is not as known");
    }

    const Layout &places = sea.places;
    const bool alone = places.alone;
    const bool whole_store = places.land != nullptr; // a land of our own sets down what stands in groups in all four levels: trees, rocks, sandbags, wire
    auto berth = [&](bool us, int slot) -> const Berth & {
        for (const Berth &b : places.berths) if (b.us == us && b.slot == slot) return b;
        throw std::runtime_error("the layout has no place for a carrier");
    };
    // Where something of an island's goes: with its carrier, or with the island when it is on it or by its beach; false: it is neither.
    bool aboard = false; // whether what was asked for last is a carrier's
    auto way_of = [&](int i, double x, double z, bool corner, Way &w) {
        aboard = false;
        for (const Ship &from : kShips)
            if (from.island == i && (!alone || from.slot == 0)) // (a sea of the small islands alone has the first two)
            {
                const Berth &to = berth(from.us, from.slot);
                const double a = from.bow * 3.14159265358979 / 180, dx = x - from.x, dz = z - from.z;
                const double along = dx * std::sin(a) + dz * std::cos(a), across = dx * std::cos(a) - dz * std::sin(a);
                if (std::abs(along) > (corner ? 240 : 135) || std::abs(across) > (corner ? 115 : 60)) continue;
                const double by = (to.bow - from.bow) * 3.14159265358979 / 180;
                w = {std::cos(by), std::sin(by), from.x, from.z, to.x, up_of(kLayout[i]), to.z};
                return aboard = true;
            }
        w = Way::of(kLayout[i]);
        double y = 0;
        w.go(x, y, z);
        return (alone ? sea.lenders[size_t(i)] : sea.part[size_t(i)].shore).at(x + 1024, z + 1024) < 160;
    };
    // A box that lies along the axes has other sides after a turn, and a sound's area a height of its own.
    auto turned_too = [](Node &n, const Way &w) {
        if (Node *f = lvl::Field(n, "Extents"); f && f->bytes.size() >= 12)
        {
            const double a = bef(&f->bytes[0]), b = bef(&f->bytes[8]);
            setf(&f->bytes[0], float(std::abs(w.c) * a + std::abs(w.s) * b)), setf(&f->bytes[8], float(std::abs(w.c) * b + std::abs(w.s) * a));
        }
        if (Node *f = lvl::Field(n, "MinY"); f && f->bytes.size() == 4) setf(f->bytes.data(), float(bef(f->bytes.data()) + w.y));
    };
    auto type_of = [](const Node &n) { const std::string t = lvl::AttrOr(n, "type"); return t.substr(t.rfind('.') + 1); };
    std::array<std::unordered_map<int, Way>, kIslands> gone; // by number
    // The members of the groups: each kind's, in the order of their numbers, with their places. The islands' lie where they always
    // did on their island; the store's are free.
    struct Member { std::string kind; int number; size_t group, row; lvl::Tf was, now; bool set = false; };
    std::array<std::vector<Member>, kSets> members;
    for (int i = 0; i < kSets; ++i)
    {
        std::unordered_map<int, std::string> kind_of;
        for (const Node &n : (i ? part[i] : P).part->children)
            if (const Node *d = n.Field("SpawnDatas"); d && n.Field("MemberType"))
            {
                std::string kind = lvl::RefOf(n, "MemberType");
                kind = kind.substr(0, kind.rfind('/')), kind = kind.substr(kind.rfind('/') + 1);
                std::function<void(const Node &)> look = [&](const Node &x) {
                    if (int32_t e = 0; lvl::AttrOr(x, "name") == "Enumeration" && x.Int(e) && e > 0) kind_of[e] = kind;
                    for (const Node &c : x.children) look(c);
                };
                look(*d);
            }
        if (places.land && places.land->names) places.land->names(i ? part[i] : P, folder_of(i), kind_of);
        for (size_t g = 0; g < kGroups.size(); ++g)
        {
            const lvl::Archive &a = i ? own[i] : base;
            const lvl::Entry *list = a.Find("levels/" + std::string(folder_of(i)) + "/" + kGroups[g] + "_havokasset.dbx");
            if (!list) continue;
            lvl::Partition q;
            need(q.Load(a.Bytes(*list)), "a group's list could not be read");
            const Node *t = q.part->children.at(0).Field("Transforms"), *e = q.part->children.at(0).Field("Enums");
            need(t && e && t->bytes.size() / 64 == e->bytes.size() / 4, "a group's list is not as known");
            for (size_t k = 0; k < e->bytes.size() / 4; ++k)
            {
                Member m{{}, int(be32(&e->bytes[k * 4])), g, k, {}, {}};
                for (size_t w = 0; w < 16; ++w) m.was[w] = bef(&t->bytes[k * 64 + w * 4]);
                m.now = m.was;
                if (auto it = kind_of.find(m.number); it != kind_of.end()) m.kind = it->second;
                if (i < kIslands) Way::of(kLayout[size_t(i)]).go(m.now);
                members[size_t(i)].push_back(std::move(m));
            }
        }
    }
    size_t buoy = 0, buoys = 0;
    auto is_buoy = [](const Node &n) { return lvl::RefOf(n, "ReferencedObject").find("/buoylarge") != std::string::npos; };
    for (const Node &n : P.part->children) buoys += is_buoy(n);
    std::unordered_set<std::string> border;
    // How the deploy screen's map looks at the level. Wake Island's view is turned by 20 degrees and shows 1,100 m from north to
    // south: here north is up, and all carriers are in the frame.
    for (Node *t : P.OfType("CombatAreaTriggerEntityData"))
        if (Node *c = lvl::Field(*t, "Camera"); c && (c = lvl::Field(*c, "Data")))
        {
            lvl::SetFloat(*c, "CameraDistance", float(places.view[2])), lvl::SetFloat(*c, "CameraLookDistance", float(places.view[2])), lvl::SetFloat(*c, "CameraRotation", 180);
            if (Node *f = lvl::Field(*c, "CameraPosition")) std::fill(f->bytes.begin(), f->bytes.end(), uint8_t(0)), setf(&f->bytes.at(0), float(places.view[0])), setf(&f->bytes.at(8), float(places.view[1]));
        }
    for (Node *t : P.OfType("CombatAreaTriggerEntityData"))
        if (Node *f = lvl::Field(*t, "Geometry"))
        {
            // Six points in a ring, from the north against the clock: the whole square of the sea.
            const double corner[6][2] = {{0, 1015}, {-1015, 1015}, {-1015, -1015}, {0, -1015}, {1015, -1015}, {1015, 1015}};
            if (f->children.size() != 1) throw std::runtime_error("the battlefield's border is not one ring");
            std::string at = lvl::AttrOr(f->children[0], "ref");
            for (int k = 0; k < 6; ++k)
            {
                Node *p = P.Get(at);
                if (!p || border.count(lvl::IdOf(*p))) throw std::runtime_error("the battlefield's border has another form");
                lvl::Tf m = lvl::GetTf(*p);
                m[12] = corner[k][0], m[14] = corner[k][1];
                lvl::SetTf(*p, m), border.insert(lvl::IdOf(*p));
                at = lvl::RefOf(*p, "Next");
            }
        }
    // The second ring is for planes alone. It stayed as Wake Island has it, 1,336 to 1,621 m from the middle, and a plane that turned
    // behind the carriers left it (TekRantGaming, 1 January 2027). The game's own four maps have it as far out as 2,003 m.
    for (Node *t : P.OfType("CombatAreaTriggerEntityData"))
        if (Node *f = lvl::Field(*t, "SurroundingGeometry"))
        {
            const double corner[4][2] = {{kPlanesEdge, kPlanesEdge}, {-kPlanesEdge, kPlanesEdge}, {-kPlanesEdge, -kPlanesEdge}, {kPlanesEdge, -kPlanesEdge}};
            need(f->children.size() == 1, "the planes' border is not one ring");
            std::string at = lvl::AttrOr(f->children[0], "ref");
            for (const auto &c : corner)
            {
                Node *p = P.Get(at);
                need(p && !border.count(lvl::IdOf(*p)), "the planes' border has another form");
                lvl::Tf m = lvl::GetTf(*p);
                m[12] = c[0], m[14] = c[1];
                lvl::SetTf(*p, m), border.insert(lvl::IdOf(*p));
                at = lvl::RefOf(*p, "Next");
            }
        }
    // Of a sea without the three islands: what goes again at the end. The level's own workings stay, its flags too: a mode takes from
    // them what it needs (rush_level.inc). So does an area that one of them names.
    std::unordered_set<std::string> lent, areas;
    auto lends = [](const std::string &t) {
        for (const char *k : {"ReferenceObjectData", "VehicleSpawnEntityData", "RepairStationEntityData", "GameEffectEntityData", "GameSoundEntityData", "AnimationEntityData", "StaticModelTriggerEntityData", "ForestEntityData", "ModelGroupEntityData"})
            if (t.size() >= std::strlen(k) && t.compare(t.size() - std::strlen(k), std::string::npos, k) == 0) return true;
        return false;
    };
    for (Node &n : P.part->children)
    {
        if (alone && !whole_store && n.tag == "instance") if (const std::string t = type_of(n); t == "ForestEntityData" || t.find("ModelGroupEntityData") != std::string::npos) lent.insert(lvl::IdOf(n));
        if (alone && n.tag == "instance" && type_of(n) == "SpectateEntityData")
        {   // what the level itself looks at: the islands from the air
            const std::array<double, 6> &e = places.eye;
            const double dx = e[3] - e[0], dy = e[4] - e[1], dz = e[5] - e[2], l = std::sqrt(dx * dx + dy * dy + dz * dz), f = std::hypot(dx, dz);
            lvl::SetTf(n, {dz / f, 0, -dx / f, 0, -dx * dy / (l * f), f / l, -dz * dy / (l * f), 0, dx / l, dy / l, dz / l, 0, e[0], e[1], e[2], 0});
            continue;
        }
        if (n.tag != "instance" || !n.Field("Transform") || border.count(lvl::IdOf(n))) continue;
        lvl::Tf m = lvl::GetTf(n);
        if (m[12] == 0 && m[14] == 0) continue;
        Way w;
        if (is_buoy(n)) // the line of buoys round the whole sea
        {
            const double along = double(buoy++) * 4 / double(buoys), side = 1010, t = (along - std::floor(along)) * 2 * side - side;
            const int s = int(along) & 3;
            w.x = (s == 0 ? t : s == 1 ? side : s == 2 ? -t : -side) - m[12], w.z = (s == 0 ? -side : s == 1 ? t : s == 2 ? side : -t) - m[14];
        }
        else if (!way_of(0, m[12], m[14], type_of(n).rfind("AreaGeometry", 0) == 0, w)) continue;
        else if (alone && !aboard && lends(type_of(n))) lent.insert(lvl::IdOf(n));
        else if (alone && !aboard && type_of(n).find("GeometryEntityData") != std::string::npos) areas.insert(lvl::IdOf(n));
        w.go(m);
        lvl::SetTf(n, m), turned_too(n, w);
        if (int32_t e = 0; lvl::IntOf(n, "Enumeration", e) && e > 0) gone[0][e] = w;
    }

    // The numbers. An island's own: groups from 1, then the placed things behind them.
    std::array<std::vector<Leaf>, kSets> grouped, placed;
    std::array<int, kSets> groups{}, things{}, group_first{}, thing_first{};
    std::array<lvl::Partition, 2> trees;
    const char *tree_names[2] = {"staticculltree_client.dbx", "staticculltree_exclusive.dbx"};
    for (int i = 0; i < kSets; ++i)
        for (int t = 0; t < 2; ++t)
        {
            lvl::Partition q;
            need(q.Load((i ? own[i] : base).Bytes("levels/" + std::string(folder_of(i)) + "/" + tree_names[t])), "an island's tree of spheres is missing");
            Node &root = q.part->children.at(0);
            auto leaves = SphereTree::read(root);
            if (t == 1) { int32_t o = 0; need(lvl::IntOf(root, "EnumOffset", o), "the tree of spheres is not as known"); groups[i] = o; if (i < kIslands) for (Leaf &l : leaves) things[i] = std::max(things[i], l.number); }
            (t ? placed : grouped)[i] = std::move(leaves);
            if (i == 0) trees[t] = std::move(q), trees[t].part = &trees[t].roots[0];
        }
    for (const Node &n : P.part->children) if (int32_t e = 0; n.tag == "instance" && n.Field("ReferencedObject") && lvl::IntOf(n, "Enumeration", e)) things[0] = std::max(things[0], e - groups[0] + 1);
    int all_groups = 0;
    for (int i = 0; i < kSets; ++i) group_first[i] = all_groups, all_groups += alone && !whole_store && i < kIslands ? 0 : groups[i];
    for (int i = 0, k = 0; i < kSets; ++i) thing_first[i] = k, k += (things[i] + 2) & ~1;
    auto renumbered = [&](int i, int e) { return e <= 0 ? e : e <= groups[i] ? e + group_first[i] : all_groups + (e - groups[i]) + thing_first[i]; };
    std::function<void(Node &, int)> renumber = [&](Node &n, int i) {
        if (int32_t e = 0; lvl::AttrOr(n, "name") == "Enumeration" && n.Int(e) && e > 0) set32(n.bytes.data(), uint32_t(renumbered(i, e)));
        for (Node &c : n.children) renumber(c, i);
    };
    for (Node &n : P.part->children) if (n.tag == "instance") renumber(n, 0);

    // The other islands' things. First what stands there, then what makes it a battle: the flags, spawns and vehicles, and what hangs on them.
    std::array<std::unordered_set<std::string>, kSets> needs;
    std::array<std::unordered_map<std::string, std::string>, kSets> ours; // an island's ids -> the new ones
    std::array<std::unordered_set<std::string>, kSets> groups_need; // what the groups alone ask for, when they are in the store
    for (int i = 1; i < kSets; ++i)
    {
        lvl::Partition &Q = part[i];
        const std::string space = std::string("large/") + folder_of(i);
        std::vector<std::string> tops;
        std::unordered_set<std::string> top;
        for (const Node &item : lvl::Field(*Q.level, "Objects")->children) tops.push_back(lvl::Lower(lvl::AttrOr(item, "ref")));
        top.insert(tops.begin(), tops.end());
        auto stays_out = [&](const Node &n) {
            const std::string what = lvl::RefOf(n, "ReferencedObject");
            for (const char *w : {"weather/", "skydome", "effect_clouds", "buoylarge"}) if (what.find(w) != std::string::npos) return true;
            const lvl::Tf m = lvl::GetTf(n);
            Way w;
            return !way_of(i, m[12], m[14], false, w);
        };
        std::function<std::string(const std::string &)> bring = [&](const std::string &id) -> std::string {
            if (auto it = ours[i].find(id); it != ours[i].end()) return it->second;
            const Node *was = Q.Get(id);
            if (!was) return "null";
            const std::string type = type_of(*was);
            if (type == "ReferenceObjectData" && stays_out(*was)) { ++said.left_out; return ours[i][id] = "null"; }
            Node n = *was;
            const std::string now = lvl::Guid(space, id);
            ours[i][id] = lvl::Lower(now);
            lvl::SetAttr(n, "guid", lvl::Upper(now));
            if (Node *f = lvl::Field(n, "ObjectSets")) f->children.clear();
            lvl::SetByte(n, "IsInObjectSet", false);
            std::function<void(Node &)> refs = [&](Node &x) {
                if (const std::string *r = x.Attr("ref"); r && *r != "null" && !r->empty())
                {
                    if (r->find('/') == std::string::npos) lvl::SetAttr(x, "ref", bring(lvl::Lower(*r)));
                    else needs[i].insert(lvl::Lower(r->substr(0, r->rfind('/'))));
                }
                for (Node &c : x.children) refs(c);
            };
            refs(n);
            renumber(n, i);
            const bool group = type == "ForestEntityData" || type.find("ModelGroup") != std::string::npos;
            if (Node *f = lvl::Field(n, "Transform"); f && !group && i < kIslands) // what comes from the store has no island to turn with
            {
                lvl::Tf m = lvl::GetTf(n);
                Way w;
                way_of(i, m[12], m[14], type.rfind("AreaGeometry", 0) == 0, w);
                w.go(m);
                lvl::SetTf(n, m), turned_too(n, w);
                if (int32_t e = 0; lvl::IntOf(*was, "Enumeration", e) && e > 0) gone[i][e] = w;
                ++said.placed[i];
            }
            P.Add(std::move(n), top.count(id) > 0);
            return ours[i][id];
        };
        auto kind = [&](const std::string &id) { const Node *n = Q.Get(id); return n ? type_of(*n) : std::string(); };
        std::unordered_set<std::string> of_groups;
        if (whole_store && i < kIslands)
        {
            for (const std::string &id : tops) if (const std::string t = kind(id); t == "ForestEntityData" || t.find("ModelGroupEntityData") != std::string::npos) bring(id);
            for (const auto &[was, now] : ours[i]) of_groups.insert(now);
            groups_need[i] = needs[i];
        }
        for (const std::string &id : tops)
            if (const std::string t = kind(id); (t == "ForestEntityData" || t.find("ModelGroupEntityData") != std::string::npos) ? !alone || whole_store || i >= kIslands : t == "ReferenceObjectData" && i < kIslands) bring(id);
        if (i >= kIslands) continue;
        if (alone) // the pattern of a gun or a vehicle that only this one has
        {
            for (const std::string &id : tops) if (kind(id) == "VehicleSpawnEntityData") bring(id);
            for (const auto &[was, now] : ours[i]) if (!of_groups.count(now)) lent.insert(now);
            continue;
        }
        // Guadalcanal's two camps on land are nobody's home here: their planes and tanks are for whoever comes.
        auto wanted = [&](const Node &n, const std::string &t) {
            if (t == "CapturePointEntityData") { const Node *f = n.Field("UnableToChangeTeam"); return i != 1 || !(f && !f->bytes.empty() && f->bytes.back()); }
            if (t == "StaticModelTriggerEntityData") return ours[i].count(lvl::RefOf(n, "StaticModel")) && ours[i][lvl::RefOf(n, "StaticModel")] != "null";
            return t == "VehicleSpawnEntityData" || t == "RepairStationEntityData" || (t == "DmzEntityData" && i != 1) || t == "SoundAreaEntityData";
        };
        for (const std::string &id : tops)
            if (const Node *n = Q.Get(id); n && wanted(*n, type_of(*n))) bring(id);
        // What happens then: from all that came, on to what it sets off, as long as that has no meaning for the whole match.
        const std::unordered_set<std::string> follows{"TeamFilterEntityData", "MessageEntityData", "GameSoundEntityData", "GameEffectEntityData", "AnimationEntityData",
                                                      "DelayTriggerEntityData", "MultipleTriggerEntityData", "VehicleStateTriggerEntityData", "MapMarkerEntityData"};
        std::multimap<std::string, std::string> on; // in the file's order: an unordered one differs between Windows and Linux
        for (const Node &c : Q.Connections()) on.emplace(lvl::RefOf(c, "Source"), lvl::RefOf(c, "Target"));
        std::vector<std::string> todo;
        for (const auto &[was, now] : ours[i]) if (now != "null") todo.push_back(was);
        std::sort(todo.begin(), todo.end());
        while (!todo.empty())
        {
            const std::string id = todo.back();
            todo.pop_back();
            for (auto [a, b] = on.equal_range(id); a != b; ++a)
                if (!ours[i].count(a->second) && follows.count(kind(a->second))) bring(a->second), todo.push_back(a->second);
        }
        for (const Node &c : Q.Connections())
        {
            const auto a = ours[i].find(lvl::RefOf(c, "Source")), b = ours[i].find(lvl::RefOf(c, "Target"));
            if (a == ours[i].end() || b == ours[i].end() || a->second == "null" || b->second == "null") continue;
            Node n = c;
            lvl::SetRef(n, "Source", a->second), lvl::SetRef(n, "Target", b->second);
            P.Connections().push_back(std::move(n));
            ++said.links;
        }
    }

    // ---- the flags, in one row
    const std::string mine = "large/";
    auto add = [&](Node n, const std::string &label) { lvl::SetAttr(n, "guid", lvl::Upper(lvl::Guid(mine, label))); const std::string id = lvl::IdOf(n); P.Add(std::move(n), true); return id; };
    std::unordered_set<std::string> of_other[kIslands];
    for (int i = 1; i < kIslands; ++i) for (const auto &[was, now] : ours[i]) of_other[i].insert(now);
    auto island_of = [&](const std::string &id) { return of_other[1].count(id) ? 1 : of_other[2].count(id) ? 2 : 0; };
    std::string village;
    std::array<std::string, kFlags.size()> flag_ids;
    int found = 0;
    const int all_flags = int(kFlags.size() + places.flags.size());
    std::array<std::string, 2> base_flag; // each side's: Wake Island's, for all its carriers
    std::array<std::vector<std::string>, 2> decks_vehicles;
    std::array<std::vector<lvl::Tf>, 2> decks;
    std::unordered_set<std::string> gone_ids;
    auto spawners = [&](Node &flag) { std::vector<Node *> o; for (const Node &q : lvl::Field(flag, "Spawners")->children) if (Node *n = P.Get(lvl::Lower(lvl::AttrOr(q, "ref")))) o.push_back(n); return o; };
    auto soldiers_of = [&](Node &flag) { for (Node *q : spawners(flag)) if (type_of(*q) == "SoldierSpawnEntityData") return q; throw std::runtime_error("a flag has no start"); };
    // A flag that is none here: with its marker, its start places and what it says when it is taken. Its vehicles stay.
    auto drop = [&](Node &n) {
        gone_ids.insert(lvl::IdOf(n)), gone_ids.insert(lvl::RefOf(n, "MapMarker"));
        for (Node *q : spawners(n))
            if (type_of(*q) == "SoldierSpawnEntityData")
            {
                gone_ids.insert(lvl::IdOf(*q));
                for (const Node &o : lvl::Field(*q, "AlternativeSpawnPoints")->children) gone_ids.insert(lvl::Lower(lvl::AttrOr(o, "ref")));
            }
    };
    struct Left { std::vector<std::string> vehicles; int heir; };
    std::vector<Left> left;
    if (!alone) for (Node *n : P.OfType("CapturePointEntityData"))
    {
        const std::string name = lvl::TextOf(*n, "LocationName"), id = lvl::IdOf(*n);
        if (const Node *f = n->Field("UnableToChangeTeam"); f && !f->bytes.empty() && f->bytes.back())
        {
            const bool us = lvl::TextOf(*n, "InitialOwnerTeam") == "Team1";
            Node *start = soldiers_of(*n);
            decks[us ? 0 : 1].push_back(lvl::GetTf(*start));
            for (const Node &o : lvl::Field(*start, "AlternativeSpawnPoints")->children) if (Node *q = P.Get(lvl::Lower(lvl::AttrOr(o, "ref")))) decks[us ? 0 : 1].push_back(lvl::GetTf(*q));
            if (island_of(id) == 0) base_flag[us ? 0 : 1] = id, lvl::SetInt(*n, "Index", us ? 0 : 2 + all_flags + 1);
            else
            {
                for (Node *q : spawners(*n)) if (type_of(*q) != "SoldierSpawnEntityData") decks_vehicles[us ? 0 : 1].push_back(lvl::IdOf(*q));
                drop(*n);
            }
            continue;
        }
        if (const auto d = std::find_if(kDropped.begin(), kDropped.end(), [&](const Dropped &d) { return d.island == island_of(id) && name == d.name; }); d != kDropped.end())
        {
            Left l{{}, d->heir};
            for (Node *q : spawners(*n)) if (type_of(*q) != "SoldierSpawnEntityData") l.vehicles.push_back(lvl::IdOf(*q));
            left.push_back(std::move(l)), drop(*n);
            continue;
        }
        for (size_t k = 0; k < kFlags.size(); ++k)
            if (kFlags[k].island == island_of(id) && name == kFlags[k].name)
            {
                lvl::SetInt(*n, "Index", int(k) + 2), flag_ids[k] = id, ++found;
                if (!kFlags[k].shown) continue;
                lvl::SetText(*n, "LocationName", kFlags[k].shown), lvl::SetText(*n, "ControlPointName", kFlags[k].shown);
                if (Node *m = P.Get(lvl::RefOf(*n, "MapMarker"))) lvl::SetText(*m, "Sid", kFlags[k].shown);
                for (const Node &s : lvl::Field(*n, "Spawners")->children) if (Node *q = P.Get(lvl::Lower(lvl::AttrOr(s, "ref")))) lvl::SetText(*q, "LocationNameSid", kFlags[k].shown);
                std::vector<std::string> filters;
                for (const Node &c : P.Connections()) if (lvl::RefOf(c, "Source") == id) filters.push_back(lvl::RefOf(c, "Target"));
                for (const Node &c : P.Connections())
                    if (std::find(filters.begin(), filters.end(), lvl::RefOf(c, "Source")) != filters.end())
                        if (Node *q = P.Get(lvl::RefOf(c, "Target")); q && type_of(*q) == "MessageEntityData" && lvl::TextOf(*q, "SecondMessageSid") == name) lvl::SetText(*q, "SecondMessageSid", kFlags[k].shown);
            }
        if (name == "CQ_MP_BASE_WAKE_NORTH_VILLAGE") village = id;
    }
    if (!alone) need(found == int(kFlags.size()) && !base_flag[0].empty() && !base_flag[1].empty() && left.size() == kDropped.size() && !village.empty(), "the flags of the islands are not as known");
    for (const Left &l : left)
        for (const std::string &v : l.vehicles) lvl::Field(*P.Get(flag_ids[size_t(l.heir)]), "Spawners")->children.push_back(lvl::Item(v));
    for (size_t side = 0; side < 2 && !alone; ++side)
        for (const std::string &v : decks_vehicles[side]) lvl::Field(*P.Get(base_flag[side]), "Spawners")->children.push_back(lvl::Item(v));
    auto ground = [&](double x, double z) { return sea.height(x, z); };
    auto link = [&](Node c, const std::string &from, const std::string &to) { lvl::SetRef(c, "Source", from), lvl::SetRef(c, "Target", to); P.Connections().push_back(std::move(c)); };
    // A tank and a jeep that come for the side that holds a flag, as the islands have them.
    auto ride_of = [&](const std::string &what) -> const Node & {
        const char *const two[2] = {what == "tank" ? "sherman" : "willys", what == "tank" ? "type97" : "kurogane"};
        for (const Node &n : P.part->children)
            if (type_of(n) == "VehicleSpawnEntityData")
                if (const Node *v = n.Field("Vehicles"); v && v->children.size() == 2)
                {
                    int right = 0;
                    for (size_t k = 0; k < 2; ++k) right += lvl::TextOf(v->children[k], "Team") == (k ? "Team2" : "Team1") && lvl::RefOf(v->children[k], "Vehicle").find(two[k]) != std::string::npos;
                    if (right == 2) return n;
                }
        throw std::runtime_error("no island has a " + what + " for each side");
    };
    std::vector<std::array<double, 2>> rides;
    for (size_t f = 0; f < places.flags.size() && !alone; ++f)
    {   // the layout's own: as Wake Island's village has it, without its vehicles
        const NewFlag &own_flag = places.flags[f];
        const std::string tag = "flag" + std::to_string(f) + "/";
        const Node flag = *P.Get(village), marker = *P.Get(lvl::RefOf(flag, "MapMarker"));
        std::optional<Node> spawn;
        for (const Node &s : flag.Field("Spawners")->children) if (const Node *q = P.Get(lvl::Lower(lvl::AttrOr(s, "ref"))); q && type_of(*q) == "SoldierSpawnEntityData") spawn = *q;
        need(spawn && !spawn->Field("AlternativeSpawnPoints")->children.empty(), "a flag's spawns are not as known");
        const Node beside = *P.Get(lvl::Lower(lvl::AttrOr(spawn->Field("AlternativeSpawnPoints")->children.front(), "ref")));
        const double a = own_flag.along * 3.14159265358979 / 180;
        std::vector<std::string> others;
        lvl::Tf first{};
        for (size_t k = 0; k < own_flag.starts.size(); ++k) // where the layout says
        {
            const Start &s = own_flag.starts[k];
            const lvl::Tf m = standing(s.x, ground(s.x, s.z) + .1, s.z, s.heading);
            if (k == 0) { first = m; continue; }
            Node n = beside;
            lvl::SetTf(n, m);
            others.push_back(add(std::move(n), tag + "beside" + std::to_string(k)));
        }
        need(own_flag.starts.empty() || (own_flag.starts.size() >= 2 && own_flag.starts.size() <= 12), "a flag has 2 to 12 start places, or none for the usual six");
        for (int k = 0; k < 6 && own_flag.starts.empty(); ++k) // along the island, both ways, each looking at the flag
        {
            const double along = (k & 1 ? -1 : 1) * (own_flag.radius + 5.0 + 9 * (k / 2)), across = k % 3 == 0 ? 4 : k % 3 == 1 ? -4 : 0;
            const double x = own_flag.x + std::sin(a) * along + std::cos(a) * across, z = own_flag.z + std::cos(a) * along - std::sin(a) * across;
            const lvl::Tf m = standing(x, ground(x, z) + .1, z, own_flag.along + (k & 1 ? 0 : 180));
            if (k == 0) { first = m; continue; }
            Node n = beside;
            lvl::SetTf(n, m);
            others.push_back(add(std::move(n), tag + "beside" + std::to_string(k)));
        }
        Node n = *spawn;
        lvl::SetTf(n, first), lvl::SetItems(n, "AlternativeSpawnPoints", others), lvl::SetText(n, "LocationNameSid", own_flag.name), lvl::SetText(n, "Name", "MP_XX_Large" + std::to_string(f) + "_SS01");
        std::vector<std::string> hang{add(std::move(n), tag + "spawn")};
        for (size_t k = 0; k < own_flag.rides.size(); ++k)
        {
            const Ride &r = own_flag.rides[k];
            Node v = ride_of(r.what);
            lvl::SetTf(v, standing(r.x, ground(r.x, r.z) + .3, r.z, r.heading)), lvl::SetText(v, "Name", "Large_Ride" + std::to_string(f) + "_" + std::to_string(k));
            lvl::SetInt(v, "MaxVehicles", 1);
            hang.push_back(add(std::move(v), tag + "ride" + std::to_string(k)));
            rides.push_back({r.x, r.z}), ++said.vehicles;
        }
        const double y = ground(own_flag.x, own_flag.z);
        n = marker;
        lvl::SetTf(n, lvl::TfAt(own_flag.x, y + 7.4, own_flag.z)), lvl::SetText(n, "Sid", own_flag.name);
        const std::string mark = add(std::move(n), tag + "marker");
        n = flag;
        lvl::SetTf(n, lvl::TfAt(own_flag.x, y, own_flag.z)), lvl::SetText(n, "LocationName", own_flag.name), lvl::SetText(n, "ControlPointName", own_flag.name), lvl::SetText(n, "Name", "MP_XX_Large" + std::to_string(f));
        lvl::Field(n, "Geometry")->children.clear();
        lvl::SetFloat(n, "CaptureRadius", float(own_flag.radius)), lvl::SetInt(n, "Index", int(kFlags.size() + f) + 2), lvl::SetRef(n, "MapMarker", mark), lvl::SetItems(n, "Spawners", hang);
        const std::string cp = add(std::move(n), tag + "flag");
        const std::vector<Node> links = P.Connections();
        int k = 0;
        for (const Node &c : links)
        {
            if (lvl::RefOf(c, "Source") != village) continue;
            const std::string to = lvl::RefOf(c, "Target");
            if (to == lvl::RefOf(flag, "MapMarker")) { link(c, cp, mark); continue; }
            const Node *f = P.Get(to);
            if (!f || type_of(*f) != "TeamFilterEntityData") continue;
            const std::string filter = add(Node(*f), tag + "filter" + std::to_string(k++));
            link(c, cp, filter);
            for (const Node &d : links)
                if (lvl::RefOf(d, "Source") == to)
                    if (const Node *m = P.Get(lvl::RefOf(d, "Target")); m && type_of(*m) == "MessageEntityData")
                    {
                        Node t = *m;
                        lvl::SetText(t, "SecondMessageSid", own_flag.name);
                        link(d, filter, add(std::move(t), tag + "message" + std::to_string(k++)));
                    }
        }
    }
    for (Node *n : P.OfType("TicketCounterEntityData")) if (lvl::Field(*n, "InitialTicketCount")) lvl::SetInt(*n, "InitialTicketCount", kTickets);

    // ---- what is set down once more: with its leaves in the tree of what the camera sees
    std::vector<Leaf> leaves[2];
    std::unordered_set<int> number_of_thing;
    for (const Node &n : P.part->children) if (int32_t e = 0; n.Field("ReferencedObject") && lvl::IntOf(n, "Enumeration", e) && e > 0) number_of_thing.insert(e);
    for (int t = 0; t < 2; ++t)
        for (int i = 0; i < kIslands; ++i) // (the store's come at the end)
            for (Leaf l : (t ? placed : grouped)[i])
            {
                if (alone && !t) break; // (their trees do not come)
                Way by = Way::of(kLayout[i]);
                if (t)
                {   // a thing that went elsewhere takes its leaves along (a thing may have two numbers)
                    const int e = l.number + groups[i];
                    auto it = gone[i].find(e);
                    if (it == gone[i].end()) it = gone[i].find(e - 1);
                    if (it != gone[i].end()) by = it->second;
                    else if (i == 0) by = Way{};
                    else continue; // it did not come
                }
                by.go(l.x, l.y, l.z);
                l.number = t ? l.number + thing_first[i] : l.number + group_first[i];
                leaves[t].push_back(l);
            }
    std::unordered_map<int, Leaf> leaf_of;
    for (const Leaf &l : leaves[1]) leaf_of[l.number + all_groups] = l;
    int next = all_groups + thing_first[kSets - 1] + ((things[kSets - 1] + 2) & ~1);
    next += 1 - (next & 1); // (as the originals: odd numbers for the things)
    int copies = 0;
    std::vector<std::array<double, 3>> built; // where nothing grows and no rock lies: x, z, how far
    auto again = [&](const Node &from, const lvl::Tf &to) {
        Node n = from;
        const lvl::Tf m = lvl::GetTf(from);
        int32_t e = 0;
        lvl::IntOf(from, "Enumeration", e);
        for (int k = 0; k < 2; ++k)
            if (auto it = leaf_of.find(e + k); it != leaf_of.end() && (k == 0 || !number_of_thing.count(e + 1)))
            {
                Leaf l = it->second;
                const double d[3] = {l.x - m[12], l.y - m[13], l.z - m[14]};
                double q[3] = {0, 0, 0};
                for (int r = 0; r < 3; ++r)
                {
                    const double part_of = d[0] * m[size_t(r) * 4] + d[1] * m[size_t(r) * 4 + 1] + d[2] * m[size_t(r) * 4 + 2];
                    for (int c = 0; c < 3; ++c) q[c] += part_of * to[size_t(r) * 4 + size_t(c)];
                }
                l.x = to[12] + q[0], l.y = to[13] + q[1], l.z = to[14] + q[2], l.number = next + k - all_groups;
                leaves[1].push_back(l);
            }
        if (!arran::war::lasts(from)) lvl::SetInt(n, "Enumeration", next), next += 2; // (a smoke of ours has no number, as the game's own have none)
        if (Node *f = lvl::Field(n, "ObjectSets")) f->children.clear();
        lvl::SetByte(n, "IsInObjectSet", false);
        lvl::SetTf(n, to);
        add(std::move(n), "copy" + std::to_string(copies++));
    };
    // One of each kind to take copies of: the first in the order of the islands and their things.
    std::vector<Node> stock;
    for (const Node &n : P.part->children) if (type_of(n) == "ReferenceObjectData" && n.Field("ReferencedObject")) stock.push_back(n);
    std::optional<arran::models::Things> own_models; // the houses, walls and small things of our own land
    if (places.land) own_models.emplace(base), own_models->known(stock, leaf_of), arran::war::known(stock, leaf_of);
    std::vector<std::string> stock_of;
    for (const Node &n : stock) stock_of.push_back(lvl::RefOf(n, "ReferencedObject") + "/");
    std::unordered_map<std::string, const Node *> asked; // a layout asks for the same few kinds thousands of times
    auto one_of = [&](const std::string &what) -> const Node & {
        const Node *&one = asked[what];
        for (const std::string &path : {"/" + what + "/" + what + "/", "/" + what + "/"}) // its own file first: a folder can hold more
            for (size_t k = 0; !one && k < stock.size(); ++k) if (stock_of[k].find(path) != std::string::npos) one = &stock[k];
        if (!one) throw std::runtime_error("no island has a " + what);
        return *one;
    };
    auto place = [&](const lvl::Tf &m) { return std::abs(m[12]) < 1010 && std::abs(m[14]) < 1010; };
    auto slope_at = [&](double x, double z) { return std::array<double, 3>{(ground(x - 1, z) - ground(x + 1, z)) / 2, 1, (ground(x, z - 1) - ground(x, z + 1)) / 2}; };
    // Something of the layout: out of the store when it has that kind, else a copy of one that stands on an island.
    std::unordered_map<std::string, std::vector<Member *>> store;
    for (int i = whole_store ? 0 : kIslands; i < kSets; ++i) for (Member &m : members[size_t(i)]) store[m.kind].push_back(&m);
    for (auto &[k, v] : store) std::reverse(v.begin(), v.end());
    if (places.land) // well mixed: two looks of one name stand side by side
        for (auto &[k, v] : store) std::stable_sort(v.begin(), v.end(), [](const Member *a, const Member *b) { return uint32_t(a->number) * 2654435761u > uint32_t(b->number) * 2654435761u; });
    auto set_down = [&](const std::string &what, const lvl::Tf &m) {
        if (!place(m)) { said.lacking.push_back(what + " outside the sea"); return; }
        if (auto it = store.find(what); it != store.end())
        {
            if (it->second.empty()) { said.lacking.push_back(what); return; }
            Member &x = *it->second.back();
            it->second.pop_back();
            x.now = m, x.set = true, ++said.plants;
            return;
        }
        again(one_of(what), m);
        for (const Belongs &b : kBelongs)
            if (what == b.to)
            {
                const double a = b.heading * 3.14159265358979 / 180;
                lvl::Tf own_{std::cos(a), 0, -std::sin(a), 0, 0, 1, 0, 0, std::sin(a), 0, std::cos(a), 0, b.x, b.y, b.z, 0}, to{};
                if (what[0] == 'l') // the lighthouse's ladder, from the one lighthouse there is
                {
                    const lvl::Tf h = lvl::GetTf(one_of(what)), l = lvl::GetTf(one_of(b.what));
                    for (size_t r = 0; r < 4; ++r) for (size_t c = 0; c < 3; ++c)
                        own_[r * 4 + c] = r < 3 ? l[r * 4] * h[c * 4] + l[r * 4 + 1] * h[c * 4 + 1] + l[r * 4 + 2] * h[c * 4 + 2] : (l[12] - h[12]) * h[c * 4] + (l[13] - h[13]) * h[c * 4 + 1] + (l[14] - h[14]) * h[c * 4 + 2];
                }
                for (size_t r = 0; r < 4; ++r) for (size_t c = 0; c < 3; ++c)
                    to[r * 4 + c] = own_[r * 4] * m[c] + own_[r * 4 + 1] * m[4 + c] + own_[r * 4 + 2] * m[8 + c] + (r == 3 ? m[12 + c] : 0);
                again(one_of(b.what), to);
            }
        if (places.land)
            for (const arran::war::Inside &b : arran::war::kInside)
                if (what == b.house)
                {
                    lvl::Tf to = m;
                    for (size_t c = 0; c < 3; ++c) to[12 + c] += b.x * m[c] + b.y * m[4 + c] + b.z * m[8 + c];
                    again(one_of(b.what), to);
                }
    };
    for (const NewFlag &f : places.flags) built.push_back({f.x, f.z, 14});
    for (const auto &r : rides) built.push_back({r[0], r[1], 12});
    for (const Put &q : places.puts)
    {
        const double y = (q.sea ? kWater : ground(q.x, q.z)) + q.up;
        try { set_down(q.what, q.lean ? leaning(q.x, y, q.z, q.heading, slope_at(q.x, q.z)) : standing(q.x, y, q.z, q.heading)); }
        catch (const std::exception &) { said.lacking.push_back(q.what + " unknown"); continue; }
        const double room = places.land ? arran::war::room(q.what) : -1;
        built.push_back({q.x, q.z, room >= 0 ? room : q.what[0] == 'w' && q.what[1] == 'r' ? 22.0 : 9.0});
    }
    // Lines of poles with wires between them. A wire is 20.19 or 10.31 m long and hangs 6.43 m over the poles' feet; the pole's arm
    // lies along the line, as on the islands. So the corners behind the first one move by up to 5 m, until every wire ends at a pole.
    for (const Wires &line : places.wires)
    {
        struct Span { const char *what; double from, length; };
        static constexpr Span kSpans[2] = {{"wire_13m", 9.984, 20.187}, {"wire_8m", 5.070, 10.309}};
        static constexpr double kHang = 6.43;
        std::vector<std::array<double, 3>> poles{{line.way[0][0], ground(line.way[0][0], line.way[0][1]), line.way[0][1]}};
        for (size_t c = 1; c < line.way.size(); ++c)
            for (bool more = true; more;)
            {
                const std::array<double, 3> a = poles.back();
                const double dx = line.way[c][0] - a[0], dz = line.way[c][1] - a[2], far_ = std::hypot(dx, dz);
                if (far_ < 5.2) break;
                const Span &s = far_ < 15.2 ? kSpans[1] : kSpans[0]; // a long wire while it brings the pole nearer than a short one
                double flat = s.length, y = a[1];
                for (int k = 0; k < 8; ++k) y = ground(a[0] + dx / far_ * flat, a[2] + dz / far_ * flat), flat = std::sqrt(std::max(1.0, s.length * s.length - (y - a[1]) * (y - a[1])));
                const std::array<double, 3> b{a[0] + dx / far_ * flat, y, a[2] + dz / far_ * flat};
                poles.push_back(b);
                more = std::hypot(line.way[c][0] - b[0], line.way[c][1] - b[2]) < far_;
                // The wire along its own x, tilted from arm to arm.
                const double u[3] = {(b[0] - a[0]) / s.length, (b[1] - a[1]) / s.length, (b[2] - a[2]) / s.length}, level_ = std::hypot(u[0], u[2]);
                const double w[3] = {-u[2] / level_, 0, u[0] / level_}, v[3] = {w[1] * u[2] - w[2] * u[1], w[2] * u[0] - w[0] * u[2], w[0] * u[1] - w[1] * u[0]};
                again(one_of(s.what), lvl::Tf{u[0], u[1], u[2], 0, v[0], v[1], v[2], 0, w[0], w[1], w[2], 0, a[0] + u[0] * s.from, a[1] + kHang + u[1] * s.from, a[2] + u[2] * s.from, 0});
            }
        for (size_t k = 0; k < poles.size(); ++k)
        {
            const auto &a = poles[k ? k - 1 : 0], &b = poles[std::min(k + 1, poles.size() - 1)]; // between its two wires' ways
            again(one_of("lamppost_01"), standing(poles[k][0], poles[k][1], poles[k][2], std::atan2(b[0] - a[0], b[2] - a[2]) * 180 / 3.14159265358979 - 90));
            built.push_back({poles[k][0], poles[k][2], 3});
        }
    }
    // What stands round a place, once more elsewhere: turned and moved, each thing as high over its ground as it was.
    auto copy_round = [&](double ox, double oz, double reach, double x, double z, double heading, const std::function<bool(double, double)> &fits) {
        const double t = heading * 3.14159265358979 / 180;
        const Way w{std::cos(t), std::sin(t), ox, oz, x, 0, z};
        auto moved = [&](lvl::Tf m) { const double over = m[13] - sea.lent(m[12], m[14]); w.go(m), m[13] = ground(m[12], m[14]) + over; return m; };
        for (const Node &n : stock)
        {
            const lvl::Tf m = lvl::GetTf(n);
            if (std::hypot(m[12] - ox, m[14] - oz) > reach) continue;
            if (const std::string what = lvl::RefOf(n, "ReferencedObject"); what.find("/houseeffect") != std::string::npos || what.find("_carrier") != std::string::npos || what.find("/wire_") != std::string::npos) continue;
            if (const lvl::Tf to = moved(m); place(to) && fits(to[12], to[14])) again(n, to), built.push_back({to[12], to[14], 5});
        }
        for (int i = 0; i < kIslands; ++i)
            for (const Member &m : members[size_t(i)])
                if (std::hypot(m.now[12] - ox, m.now[14] - oz) <= reach)
                    if (const lvl::Tf to = moved(m.now); place(to) && fits(to[12], to[14]))
                    {
                        if (store.count(m.kind)) set_down(m.kind, to), built.push_back({to[12], to[14], 5});
                        else said.lacking.push_back(m.kind + " not in the store");
                    }
    };
    for (const Scene &c : places.scenes) copy_round(c.ox, c.oz, c.reach, c.x, c.z, c.heading, [](double, double) { return true; });
    // The small islands bring what stands on theirs.
    for (size_t k = 0; k < places.pieces.size(); ++k)
        if (const Piece &p = places.pieces[k]; !p.bare)
            copy_round(p.x, p.z, p.cut ? p.reach : p.reach + 30, p.x + p.by_x, p.z + p.by_z, 0, [&](double x, double z) { return sea.part[kIslands + k].shore.at(x + 1024, z + 1024) < (p.cut ? 0 : 8); });

    // Each side's third carrier: the first once more, with all that is on it and what makes its boats go down to the water.
    for (int side = 0; side < 2 && !alone; ++side)
    {
        const Berth &a = berth(side == 0, 0), &b = berth(side == 0, 2);
        const double by = (b.bow - a.bow) * 3.14159265358979 / 180, bow = a.bow * 3.14159265358979 / 180;
        const Way w{std::cos(by), std::sin(by), a.x, a.z, b.x, 0, b.z};
        std::vector<Node> on_it;
        std::unordered_map<std::string, std::string> twin;
        const std::string space = std::string("large/third") + (side ? "japan" : "us");
        for (const Node &n : P.part->children)
        {
            const std::string t = type_of(n);
            if (n.tag != "instance" || !n.Field("Transform") || border.count(lvl::IdOf(n)) || gone_ids.count(lvl::IdOf(n))) continue;
            if (t == "CapturePointEntityData" || t == "MapMarkerEntityData" || t.find("SoldierSpawn") != std::string::npos || t == "AlternateSpawnEntityData") continue;
            const lvl::Tf m = lvl::GetTf(n);
            const double dx = m[12] - a.x, dz = m[14] - a.z, along = std::abs(dx * std::sin(bow) + dz * std::cos(bow)), across = std::abs(dx * std::cos(bow) - dz * std::sin(bow));
            const bool corner = t.rfind("AreaGeometry", 0) == 0;
            if (along > (corner ? 240 : 135) || across > (corner ? 115 : 60)) continue;
            on_it.push_back(n), twin[lvl::IdOf(n)] = lvl::Lower(lvl::Guid(space, lvl::IdOf(n)));
        }
        std::function<void(Node &)> refs = [&](Node &x) {
            if (const std::string *q = x.Attr("ref"); q) if (auto it = twin.find(lvl::Lower(*q)); it != twin.end()) lvl::SetAttr(x, "ref", it->second);
            for (Node &c : x.children) refs(c);
        };
        std::vector<Node> links;
        for (const Node &c : P.Connections()) if (twin.count(lvl::RefOf(c, "Source")) || twin.count(lvl::RefOf(c, "Target"))) links.push_back(c);
        for (Node &c : links) refs(c);
        for (Node &c : links) P.Connections().push_back(std::move(c));
        Node *flag = P.Get(base_flag[size_t(side)]);
        std::vector<std::string> more;
        for (const Node &q : lvl::Field(*flag, "Spawners")->children) if (auto it = twin.find(lvl::Lower(lvl::AttrOr(q, "ref"))); it != twin.end()) more.push_back(it->second);
        for (const std::string &id : more) lvl::Field(*flag, "Spawners")->children.push_back(lvl::Item(id));
        for (Node &n : on_it)
        {
            const std::string id = twin[lvl::IdOf(n)];
            lvl::Tf m = lvl::GetTf(n);
            w.go(m);
            if (type_of(n) == "ReferenceObjectData")
            {
                again(n, m);
                Node &q = P.part->children.back(); // under the name that the boats' triggers know it by
                const std::string was = lvl::IdOf(q);
                lvl::SetAttr(q, "guid", lvl::Upper(id)), P.by.erase(was), P.by[id] = P.part->children.size() - 1;
                for (Node &o : lvl::Field(*P.level, "Objects")->children) if (lvl::Lower(lvl::AttrOr(o, "ref")) == was) lvl::SetAttr(o, "ref", id);
                continue;
            }
            refs(n);
            lvl::SetAttr(n, "guid", lvl::Upper(id)), lvl::SetTf(n, m), turned_too(n, w);
            P.Add(std::move(n), true);
        }
        // Whoever starts at home starts on any of the three: the game goes through a base's start places in turn, so here the
        // places of the three ships alternate.
        Node *start = soldiers_of(*P.Get(base_flag[size_t(side)]));
        const std::string start_id = lvl::IdOf(*start);
        const Node beside = *P.Get(lvl::Lower(lvl::AttrOr(lvl::Field(*start, "AlternativeSpawnPoints")->children.front(), "ref")));
        const std::vector<lvl::Tf> &two = decks[size_t(side)];
        std::array<std::vector<lvl::Tf>, 3> ship;
        for (const lvl::Tf &m : two)
            if (std::hypot(m[12] - a.x, m[14] - a.z) < 140) { lvl::Tf q = m; w.go(q), ship[0].push_back(m), ship[2].push_back(q); }
            else ship[1].push_back(m);
        need(ship[0].size() == ship[1].size(), "the carriers' start places are not as known");
        std::vector<std::string> list;
        for (size_t k = 0; k < ship[0].size(); ++k)
            for (const auto &of : ship)
            {
                Node n = beside;
                lvl::SetTf(n, of[k]), list.push_back(add(std::move(n), space + "/start" + std::to_string(list.size())));
            }
        lvl::SetItems(*P.Get(start_id), "AlternativeSpawnPoints", list);
        said.starts[side] = int(list.size());
    }
    // Of a carrier's four boats two stay, those at the stern, one on each side: more lie about than anybody takes.
    if (!alone) for (const Berth &b : places.berths)
    {
        int left = 0;
        for (Node *n : P.OfType("VehicleSpawnEntityData"))
        {
            const lvl::Tf m = lvl::GetTf(*n);
            if (lvl::RefOf(*n, "Vehicle").find("lcvp") == std::string::npos || std::hypot(m[12] - b.x, m[14] - b.z) > 140) continue;
            const double bow = b.bow * 3.14159265358979 / 180;
            if ((m[12] - b.x) * std::sin(bow) + (m[14] - b.z) * std::cos(bow) > -82) gone_ids.insert(lvl::IdOf(*n));
            else ++left;
        }
        need(left == 2, "a carrier's boats are not as known");
    }
    // The docks, and boats at their ends and at the jetties that were there.
    std::vector<Node> spawns;
    for (Node *n : P.OfType("VehicleSpawnEntityData")) spawns.push_back(*n), lvl::SetInt(*n, "MaxVehiclesPerMap", lvl::RefOf(*n, "Vehicle").find("airraidbunker") != std::string::npos ? 1 : 96); // of one kind at once
    auto vehicle = [&](const std::string &what, const lvl::Tf &m, const std::string &label) {
        // One with a list of teams belongs to a flag and waits until somebody holds it. One without is there from the start.
        for (const bool any : {false, true}) for (const Node &s : spawns)
            if (const Node *teams = s.Field("Vehicles"); lvl::RefOf(s, "Vehicle").find("/" + what + "/") != std::string::npos && (any || !teams || teams->children.empty()))
            {
                Node n = s;
                lvl::SetTf(n, m), lvl::SetInt(n, "MaxVehiclesPerMap", 96), lvl::SetText(n, "Name", "Large_" + label), lvl::SetInt(n, "MaxVehicles", 1);
                add(std::move(n), "vehicle/" + label);
                ++said.vehicles;
                return;
            }
        throw std::runtime_error("no island has a " + what);
    };
    const double level = kWater;
    int docks = 0, boats = 0;
    for (const Dock &d : places.docks)
    {   // its deck lies .95 m over the sea and begins inside the beach, where that is as high
        const double a = d.heading * 3.14159265358979 / 180, s = std::sin(a), c = std::cos(a);
        auto over = [&](double along, double across) { return ground(d.x + s * along + c * across, d.z + c * along - s * across) - level; };
        double from = 0;
        while (from < 40 && over(from, 0) > .8) from += .25;
        if (from == 0) for (double back = -.25; back >= -10; back -= .25) if (over(back, 0) > .8) { from = back + .25; break; } // begun too low: further up the beach
        int pieces = std::max(1, d.parts);
        auto end_of = [&] { return from - 1 + pieces * 6.97; };
        while (pieces < 14 && std::max({over(end_of() - 11, -4), over(end_of() - 11, 4), over(end_of() + 3, -4), over(end_of() + 3, 4)}) > -1.9) ++pieces;
        for (int k = 0; k < pieces; ++k)
        {
            const double along = from - 1 - 6.52 + k * 6.97;
            again(one_of("jettysmall_1"), standing(d.x + s * along, level - 2.9 - (k & 1 ? .02 : 0), d.z + c * along, d.heading));
        }
        for (int k = 0; k < (alone ? 0 : d.boats); ++k) // moored at its end, one on each side, the bow to the open sea
        {
            const double along = end_of() - 4, across = k ? -4.3 : 4.3;
            vehicle("lcvp-landingcraft", standing(d.x + s * along + c * across, level + .2, d.z + c * along - s * across, d.heading), "Boat" + std::to_string(boats++));
            said.boats_at.push_back({d.x + s * along + c * across, d.z + c * along - s * across, d.heading});
        }
        said.docks_at.push_back({d.x + s * from, d.z + c * from, d.x + s * end_of(), d.z + c * end_of(), over(from, 0), over(end_of(), 0), double(pieces)});
        for (double along = -12; along < 170; along += 14) built.push_back({d.x + s * along, d.z + c * along, 26}); // the way out stays free
        ++docks;
    }
    for (const Boat &b : places.boats)
    {
        const double a = b.heading * 3.14159265358979 / 180;
        vehicle("lcvp-landingcraft", standing(b.x, level + .2, b.z, b.heading), "Boat" + std::to_string(boats++));
        said.boats_at.push_back({b.x, b.z, b.heading});
        for (double along = 0; along < 170; along += 14) built.push_back({b.x + std::sin(a) * along, b.z + std::cos(a) * along, 26});
    }
    for (const Node &s : spawns)
        if (const lvl::Tf m = lvl::GetTf(s); lvl::RefOf(s, "Vehicle").find("lcvp") != std::string::npos)
            for (double along = 0; along < 170; along += 14) built.push_back({m[12] + m[8] * along, m[14] + m[10] * along, 26});
    int guns = 0;
    for (const Keep &k : places.keeps) built.push_back({k.x, k.z, k.reach});
    for (const Gun &g : places.guns) vehicle(g.what, standing(g.x, ground(g.x, g.z) + .1 + g.up, g.z, g.heading), "Gun" + std::to_string(guns++)), built.push_back({g.x, g.z, 6});

    // The new vehicles, each by a spawn like those of its kind.
    NewVehicles fresh;
    if (!alone)
    {
        lvl::Archive common;
        need(common.Load(levels / "levels-common-00.fbrb"), "the levels' common files could not be read");
        fresh = make_vehicles(base, own[2], common);
        for (Node *t : P.OfType("CombatAreaTriggerEntityData")) // a bomber is a plane too
            if (Node *f = lvl::Field(*t, "AllowedVehicles"))
                for (const std::string &b : fresh.bomber) f->children.push_back(lvl::Item(b));
    }
    int news = 0;
    if (!alone) for (const New &w : kNew)
    {
        const bool flies = w.what == 'b';
        if (!flies && !kNewBoats) continue;
        const std::string label = "New" + std::to_string(news++);
        const lvl::Tf at = standing(w.x, flies ? ground(w.x, w.z) + 3 : level + .1, w.z, w.heading);
        Node *there = nullptr; // the fighter whose place it takes
        if (w.instead)
        {
            for (const Node &s : lvl::Field(*P.Get(flag_ids[size_t(w.flag)]), "Spawners")->children)
                if (Node *q = P.Get(lvl::Lower(lvl::AttrOr(s, "ref"))); q && type_of(*q) == "VehicleSpawnEntityData")
                {
                    const std::string kind = lvl::RefOf(*q, "Vehicle");
                    const lvl::Tf m = lvl::GetTf(*q);
                    if ((kind.find("/us_corsair/") != std::string::npos || kind.find("/jap_zero_fighter/") != std::string::npos) && std::hypot(m[12] - w.x, m[14] - w.z) < 30) there = q;
                }
            need(there != nullptr, "a flag's fighter is not where it was");
            lvl::SetTf(*there, at);
        }
        else vehicle(flies ? "us_corsair" : "lcvp-landingcraft", at, label);
        Node &n = there ? *there : P.part->children.back();
        lvl::SetRef(n, "Vehicle", flies ? fresh.bomber[0] : (w.what == 'r' ? fresh.rowing_boat : fresh.carrier)[0]);
        Node *sides = lvl::Field(n, "Vehicles");
        need(sides != nullptr, "a vehicle's spawn is not as known");
        if (w.flag < 0) sides->children.clear();
        else
        {   // the flag that it hangs on lets it come, for the side that holds it: as with the fighters of an airfield
            const auto pair = std::find_if(spawns.begin(), spawns.end(), [](const Node &s) { const Node *f = s.Field("Vehicles"); return f && f->children.size() == 2 && lvl::TextOf(f->children[0], "Team") == "Team1" && lvl::TextOf(f->children[1], "Team") == "Team2"; });
            need(pair != spawns.end(), "no airfield has a plane for each side");
            sides->children = pair->Field("Vehicles")->children;
            for (size_t k = 0; k < 2; ++k) lvl::SetRef(sides->children[k], "Vehicle", fresh.bomber[k]);
            const std::string id = lvl::IdOf(n);
            Node *flag = P.Get(flag_ids[size_t(w.flag)]);
            need(flag != nullptr, "a flag is missing");
            if (!there) lvl::Field(*flag, "Spawners")->children.push_back(lvl::Item(id));
        }
        lvl::SetText(n, "Team", "TeamNeutral"), lvl::SetByte(n, "ApplyDamageToAbandondedVehicles", false);
        if (!flies)
        {   // its model, which is carried to where it is. A server never moves it: it lies on the ground below
            again(one_of("gascylinder_large"), standing(w.x, ground(w.x, w.z) + .1, w.z, w.heading));
            Node &m = P.part->children.back();
            lvl::SetRef(m, "ReferencedObject", (w.what == 'r' ? fresh.rowing_boat : fresh.carrier)[1]);
        }
        built.push_back({w.x, w.z, w.what == 'c' ? 170.0 : 22.0});
    }

    // Rocks in the shallows and green on the small islands: the same on every PC, by a number made from the place.
    auto dice = [](int x, int z, uint32_t what) {
        uint32_t v = uint32_t(x) * 0x9E3779B1u ^ uint32_t(z) * 0x85EBCA77u ^ what * 0xC2B2AE3Du;
        v ^= v >> 15, v *= 0x2C1B3C6Du, v ^= v >> 12, v *= 0x297A2D39u, v ^= v >> 15;
        return v / 4294967296.0;
    };
    auto free_at = [&](double x, double z, double reach) {
        for (const auto &b : built) if (std::hypot(x - b[0], z - b[1]) < b[2] + reach) return false;
        return true;
    };
    for (int j = -72; j <= 72; ++j)
        for (int i = -72; i <= 72; ++i)
        {
            const double x = i * 14 + (dice(i, j, 1) - .5) * 10, z = j * 14 + (dice(i, j, 2) - .5) * 10, depth = level - ground(x, z);
            if (depth < .4 || depth > 8.5) continue;
            // Outcrops of a shore, two or three together. Whole stretches have none.
            if (sea.shore(x, z) > 26 || dice(int(std::floor(x / 84)), int(std::floor(z / 84)), 3) < .6 || dice(i, j, 4) > .16) continue;
            const double turn = dice(i, j, 5) * 360, pick = dice(i, j, 6), sink = dice(i, j, 7);
            const bool granite = places.land != nullptr; // Scotland's shores have stones of every size, not the round rock of the islands alone
            const int many = pick < .25 ? 1 : pick < .7 ? 2 : granite && pick > .85 ? 4 : 3;
            for (int k = 0; k < many; ++k)
            {
                const double a = (turn + k * 137 + (granite ? 70 * dice(i, j, 20u + k) : 0)) * 3.14159265358979 / 180, off = !k ? 0 : granite ? 4.2 + 4.5 * dice(i, j, 30u + k) : 5.5 + 2 * sink, u = x + std::sin(a) * off, v = z + std::cos(a) * off;
                // It stands in the ground with its whole foot, also where that slopes, and its top is out of the water, where a boat sees it.
                double low = 1e9, high = -1e9;
                for (int q = 0; q < 12; ++q) for (const double far_ : {0.0, 1.8, 3.4}) { const double y = ground(u + std::sin(q * .5236) * far_, v + std::cos(q * .5236) * far_) - level; low = std::min(low, y), high = std::max(high, y); }
                double y = low + .1 - (k ? .8 + .6 * k : 0) - .5 * sink, tall = 5.48, out = 1.1;
                const char *rock = "boulder_10";
                if (granite)
                {
                    const double which = dice(i, j, 40u + k);
                    if (low > -.9 && which < .55) rock = "boulder_granite_b", tall = 2.4, out = .5, y = low - .1 - .4 * sink;
                    else if (low > -2.2 && which < .9) rock = "boulder_granite_c", tall = 3.6, out = .5, y = low - .1 - .6 * sink;
                    else y -= 1.8 * which;
                }
                if (low < -3.2 || high > .3 || y + tall < out || (!k && !free_at(u, v, 10))) { if (k) continue; break; }
                again(one_of(rock), standing(u, level + y, v, turn + k * 95));
                built.push_back({u, v, k + 1 == many ? 9.0 : 1.0}), ++said.rocks, said.rocks_at.push_back({u, y, v, turn + k * 95});
            }
        }
    // The store's members at their places, with their leaves; the others deep down, where nobody's view goes.
    {
        int idle = 0;
        const int wide = whole_store ? 128 : 64;
        for (int i = whole_store ? 0 : kIslands; i < kSets; ++i)
        {
            std::unordered_map<int, Leaf> of_number;
            for (const Leaf &l : grouped[size_t(i)]) of_number[l.number] = l;
            for (Member &m : members[size_t(i)])
            {
                if (!m.set) m.now = lvl::TfAt((idle % wide - wide / 2) * 8.0, 120, (idle / wide - wide / 2) * 8.0), ++idle;
                auto it = of_number.find(m.number);
                if (it == of_number.end()) continue;
                Leaf l = it->second;
                const double d[3] = {l.x - m.was[12], l.y - m.was[13], l.z - m.was[14]};
                double q[3] = {0, 0, 0};
                for (size_t w = 0; w < 3; ++w)
                {
                    const double part_of = d[0] * m.was[w * 4] + d[1] * m.was[w * 4 + 1] + d[2] * m.was[w * 4 + 2];
                    for (size_t c = 0; c < 3; ++c) q[c] += part_of * m.now[w * 4 + c];
                }
                l.x = m.now[12] + q[0], l.y = m.now[13] + q[1] - (m.set ? 0 : 3000), l.z = m.now[14] + q[2], l.number += group_first[size_t(i)];
                leaves[0].push_back(l);
            }
        }
        for (const auto &[k, v] : store) said.left_in_store[k] = int(v.size());
    }
    // Out of the level's list: the flags that are none here, and what hangs on them alone.
    {
        if (alone)
        {
            std::function<void(const Node &)> named = [&](const Node &x) { if (const std::string *r = x.Attr("ref")) areas.erase(lvl::Lower(*r)); for (const Node &c : x.children) named(c); };
            for (const Node &n : P.part->children) if (n.tag == "instance" && !lent.count(lvl::IdOf(n)) && !areas.count(lvl::IdOf(n))) named(n);
            for (const Node &c : P.Connections()) named(c);
            lent.insert(areas.begin(), areas.end());
        }
        gone_ids.insert(lent.begin(), lent.end());
        gone_ids.erase("null"), gone_ids.erase("");
        std::unordered_map<std::string, std::pair<int, int>> asked; // by those that go, by all
        for (int again_ = 0; again_ < 3; ++again_)
        {
            asked.clear();
            for (const Node &c : P.Connections()) { auto &q = asked[lvl::RefOf(c, "Target")]; ++q.second, q.first += int(gone_ids.count(lvl::RefOf(c, "Source"))); }
            for (const auto &[id, q] : asked)
                if (const Node *n = P.Get(id); n && q.first == q.second && q.first)
                    if (const std::string t = type_of(*n); t == "TeamFilterEntityData" || t == "MessageEntityData") gone_ids.insert(id);
        }
        std::erase_if(lvl::Field(*P.level, "Objects")->children, [&](const Node &n) { return gone_ids.count(lvl::Lower(lvl::AttrOr(n, "ref"))) > 0; });
        std::erase_if(P.Connections(), [&](const Node &c) { return gone_ids.count(lvl::RefOf(c, "Source")) || gone_ids.count(lvl::RefOf(c, "Target")); });
        for (Node *n : P.OfType("CapturePointEntityData"))
            if (gone_ids.count(lvl::IdOf(*n))) lvl::Field(*n, "Spawners")->children.clear();
            else std::erase_if(lvl::Field(*n, "Spawners")->children, [&](const Node &q) { return gone_ids.count(lvl::Lower(lvl::AttrOr(q, "ref"))) > 0; });
    }
    said.docks = docks, said.boats = boats, said.copies = copies;
    if (alone)
    {   // Nothing that stays may name what went, and the things that stay get one row of numbers without the holes.
        std::unordered_set<std::string> listed;
        for (const Node &n : lvl::Field(*P.level, "Objects")->children) listed.insert(lvl::Lower(lvl::AttrOr(n, "ref")));
        std::unordered_map<int, int> number;
        int row = all_groups + 1 + (all_groups & 1); // (odd numbers for the things)
        std::function<void(Node &)> count = [&](Node &n) {
            if (int32_t e = 0; lvl::AttrOr(n, "name") == "Enumeration" && n.Int(e) && e > all_groups)
            {
                const auto [it, fresh_] = number.try_emplace(e, row);
                if (fresh_) row += 2;
                set32(n.bytes.data(), uint32_t(it->second));
            }
            for (Node &c : n.children) count(c);
        };
        std::function<void(Node &)> clear = [&](Node &x) {
            for (Node &c : x.children) if (const std::string *r = c.Attr("ref"); r && lent.count(lvl::Lower(*r)) && c.tag != "item") lvl::SetAttr(c, "ref", "null");
            std::erase_if(x.children, [&](const Node &c) { const std::string *r = c.Attr("ref"); return c.tag == "item" && r && lent.count(lvl::Lower(*r)); });
            for (Node &c : x.children) clear(c);
        };
        for (Node &n : P.part->children) if (n.tag == "instance" && listed.count(lvl::IdOf(n))) count(n), clear(n);
        std::vector<Leaf> kept;
        for (Leaf l : leaves[1])
        {
            const int e = l.number + all_groups;
            auto it = number.find(e);
            const int second = it == number.end();
            if (second) it = number.find(e - 1);
            if (it != number.end()) l.number = it->second + second - all_groups, kept.push_back(l);
        }
        leaves[1].swap(kept), next = row;
        for (int i = 1; i < kIslands; ++i) needs[size_t(i)] = groups_need[size_t(i)]; // what they lent is asked for by what stays
        std::function<void(const Node &)> asks = [&](const Node &x) {
            if (const std::string *r = x.Attr("ref"); r && r->find('/') != std::string::npos)
            {
                const std::string of = lvl::Lower(r->substr(0, r->rfind('/')));
                if (!base.Find(of + ".dbx"))
                    for (int i = 1; i < kSets; ++i) if (own[size_t(i)].Find(of + ".dbx")) { needs[size_t(i)].insert(of); break; }
            }
            for (const Node &c : x.children) asks(c);
        };
        if (places.land && places.land->light) places.land->light(P, needs[2]);
        for (const Node &n : P.part->children) if (n.tag == "instance" && listed.count(lvl::IdOf(n))) asks(n);
        // Off the list the game makes none of it. But whoever reads the whole file finds it all the same: the street lamps and the lit
        // rooms of a night (night_lamps.cpp) hung over the open sea. So what stood there goes out of the file as well. The patterns of
        // vehicles and flags stay, a mode copies them.
        for (Node &n : P.part->children) if (n.tag == "instance" && !listed.count(lvl::IdOf(n))) clear(n);
        std::erase_if(P.part->children, [&](const Node &n) { return n.tag == "instance" && lent.count(lvl::IdOf(n)) && !listed.count(lvl::IdOf(n)) && type_of(n) == "ReferenceObjectData"; });
    }

    // The trees of spheres, everybody's leaves together.
    for (int t = 0; t < 2; ++t)
    {
        SphereTree tree;
        tree.make(leaves[t], 0, leaves[t].size());
        Node &root = trees[t].part->children.at(0);
        tree.write(root);
        if (t) lvl::SetInt(root, "EnumOffset", all_groups);
        said.leaves[t] = int(leaves[t].size());
    }
    said.numbers = next;

    // ---- the archive
    std::vector<lvl::OutEntry> entries;
    std::unordered_set<std::string> have;
    for (const lvl::Entry &e : base.entries) have.insert(lvl::Lower(e.name));
    auto put = [&](const std::string &name, const std::string &type, Bytes b) { have.insert(lvl::Lower(name)), entries.push_back({name, type, std::move(b)}); };
    // A group's physics: every member moved, in the list and in the baked file, and the list's numbers.
    auto physics = [&](int i, const lvl::Archive &a) {
        for (size_t which = 0; which < kGroups.size(); ++which)
        {
            const char *const g = kGroups[which];
            const std::string stem = "levels/" + std::string(folder_of(i)) + "/" + g + "_havokasset";
            const lvl::Entry *list = a.Find(stem + ".dbx"), *file = a.Find(stem + ".res");
            if (!list || !file) continue;
            lvl::Partition q;
            need(q.Load(a.Bytes(*list)), "a group's list could not be read");
            Node &x = q.part->children.at(0);
            Node *t = lvl::Field(x, "Transforms"), *e = lvl::Field(x, "Enums");
            need(t && e && t->bytes.size() % 64 == 0 && t->bytes.size() / 64 == e->bytes.size() / 4, "a group's list is not as known");
            std::vector<lvl::Tf> was(t->bytes.size() / 64), now(was.size());
            for (const Member &m : members[size_t(i)]) if (m.group == which) was.at(m.row) = m.was, now.at(m.row) = m.now;
            for (size_t k = 0; k < now.size(); ++k) for (size_t w = 0; w < 16; ++w) setf(&t->bytes[k * 64 + w * 4], float(now[k][w]));
            for (size_t k = 0; k < e->bytes.size(); k += 4) set32(&e->bytes[k], uint32_t(renumbered(i, int(be32(&e->bytes[k])))));
            Bytes b = a.Bytes(*file);
            said.moved_in_physics += place_physics(b, was, now, [&](int n) { return renumbered(i, n); });
            put(list->name, list->type, lvl::WriteDbx(q.roots)), put(file->name, file->type, std::move(b));
        }
    };
    if (!alone || whole_store) physics(0, base);
    for (lvl::OutEntry &e : fresh.files) put(e.name, e.type, std::move(e.bytes));
    std::unordered_set<std::string> done;
    for (const lvl::OutEntry &e : entries) done.insert(lvl::Lower(e.name));
    if (alone && !whole_store) for (const char *g : kGroups) for (const char *end : {"_havokasset.dbx", "_havokasset.res"}) done.insert("levels/" + home + "/" + g + end);
    std::array<std::vector<std::string>, kSets> material_refs;
    for (const lvl::Entry &e : base.entries)
    {
        const std::string n = lvl::Lower(e.name);
        if (done.count(n)) continue;
        Bytes b;
        if (n == main) b = lvl::WriteDbx(P.roots);
        else if (n == "levels/" + home + "/" + tree_names[0]) b = lvl::WriteDbx(trees[0].roots);
        else if (n == "levels/" + home + "/" + tree_names[1]) b = lvl::WriteDbx(trees[1].roots);
        else if (n == "levels/" + home + "/materials_xenon.dbx")
        {
            b = base.Bytes(e);
            for (int i = 1; i < kSets; ++i)
            {
                Bytes joined;
                need(lvl::MergeMaterials(b, own[i].Bytes("levels/" + std::string(folder_of(i)) + "/materials_xenon.dbx"), joined, material_refs[i]), "the physics materials could not be joined");
                b = std::move(joined);
            }
        }
        else if (n.rfind("levels/", 0) == 0 && n.size() > 12 && n.compare(n.size() - 12, 12, "/shaders.dbx") == 0 && (n != "levels/" + home + "/shaders.dbx" || main == "levels/" + home + ".dbx"))
        {   // the level's shaders: a group of each island's
            lvl::Partition s;
            need(s.Load(base.Bytes(e)), "the level's shaders could not be read");
            for (int i = 1; i < kSets; ++i)
            {
                lvl::Partition q;
                need(q.Load(own[i].Bytes("levels/" + std::string(folder_of(i)) + "/shaders.dbx")), "an island's shaders could not be read");
                lvl::Field(s.part->children.at(0), "Groups")->children.push_back(lvl::Field(q.part->children.at(0), "Groups")->children.at(0));
            }
            b = lvl::WriteDbx(s.roots);
        }
        else if (n.rfind("textures/ui/minimap/beach/", 0) == 0 && n.size() > 4 && n.compare(n.size() - 4, 4, ".res") == 0)
        {   // the map picture
            std::array<Bytes, kIslands> each;
            each[0] = base.Bytes(e);
            for (int i = 1; i < kIslands; ++i)
                for (const lvl::Entry &x : own[i].entries)
                    if (const std::string m = lvl::Lower(x.name); m.rfind("textures/ui/minimap/beach/", 0) == 0 && m.compare(m.size() - 4, 4, ".res") == 0) each[i] = own[i].Bytes(x);
            b = each[0];
            said.picture = draw_picture(sea, said.docks_at, std::move(each), b);
            if (chart) *chart = b;
        }
        else if (n == "terrains/" + home + "/textures/wake_intensitymap.res") 
        {
            b = base.Bytes(e);
            if (places.land) places.land->picture(b, sea);
            else if (alone)
            {
                const Bytes canal = own[1].Bytes("terrains/guadal_canal/textures/guadal_canal_intensitymap.res"), wake = b;
                alone_picture(b, sea, {&wake, &canal});
            }
            else move_picture(b, kLayout[0]), said.dark += stamp_picture(b, sea, 0);
        }
        else if (!alone && n == "levels/" + home + "/shaders/single.res") b = base.Bytes(e), name_models(b, fresh.models);
        else if (places.land && n == "levels/" + home + "/shaders/single.res") b = base.Bytes(e), places.land->programs(b);
        else b = base.Bytes(e);
        entries.push_back({e.name, e.type, std::move(b)});
    }
    Shaders shades;
    for (int i = 1; i < kSets; ++i)
    {
        const lvl::Archive &a = own[i];
        const std::string f = folder_of(i);
        const bool lends = alone && i < kIslands; // things of its are there, but nothing of its ground
        if (!lends || whole_store) physics(i, a);
        std::vector<std::string> roots(needs[i].begin(), needs[i].end());
        roots.insert(roots.end(), material_refs[i].begin(), material_refs[i].end());
        std::sort(roots.begin(), roots.end());
        std::vector<std::string> list = lvl::Closure(a, have, roots);
        std::unordered_set<std::string> got(list.begin(), list.end());
        for (const lvl::Entry &e : a.entries)
        {
            const std::string n = lvl::Lower(e.name);
            if (have.count(n) || got.count(n)) continue;
            const bool grounds_own = !lends && n.rfind("terrains/", 0) == 0 && e.type == "XenonTexture", ground_picture = n.rfind("textures/terrain/", 0) == 0;
            const bool picture = e.type == "XenonTexture" && n.rfind("textures/", 0) == 0 && n.rfind("textures/sky/", 0) != 0 && n.rfind("textures/ui/", 0) != 0;
            if (n == "levels/" + f + "/shaders/single.res" || grounds_own || ground_picture || picture) list.push_back(n), got.insert(n);
        }
        std::sort(list.begin(), list.end());
        for (const std::string &n : list)
        {
            const lvl::Entry *e = a.Find(n);
            Bytes b = a.Bytes(*e);
            if (i < kIslands && n.find("_intensitymap.res") != std::string::npos) move_picture(b, kLayout[i]), said.dark += stamp_picture(b, sea, i);
            if (i < kIslands && !lends && n == "levels/" + f + "/shaders/single.res") shades.lift(b, kLayout[i]);
            put(e->name, e->type, std::move(b));
        }
    }
    said.heights = shades.moved, said.places = shades.places, said.borrowed = shades.borrowed, said.unlike = shades.unlike;
    if (places.land && places.land->plants && places.land->light_files)
    {
        for (int i = 1; i < kSets; ++i) if (i != 2) own[size_t(i)] = {}; // read to the end: their room is better used for the next file
        lvl::Archive common;
        need(common.Load(levels / "levels-common-00.fbrb"), "the levels' common files could not be read");
        places.land->plants(entries, common), places.land->light_files(entries, own[2], common);
        arran::war::put(entries, places.puts, base, common);
    }
    if (own_models) own_models->put(entries, places.puts);
    said.entries = int(entries.size());
    return entries;
}

inline void build_level(const Sea &sea, const std::filesystem::path &made, const std::filesystem::path &levels, const std::filesystem::path &out, Report &said, Bytes *chart = nullptr)
{
    lvl::Archive base;
    need(base.Load(made), "the first island's level could not be read");
    need(lvl::WriteArchive(out, make_level(sea, base, levels, said, chart)), "the level could not be written");
}

} // namespace bf::reborn::large

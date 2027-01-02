// The six soldiers of the kit choice on the Isle of Arran (docs/r2d/sides.md), drawn on the player's PC from the player's own files: the
// soldiers and guns as they are on the island. The pack has only how each one stands: a place for every bone, and the camera.
#pragma once

#include "sides_mesh.h"
#include "sides_picture.h"

namespace bf::reborn::sides::portraits
{

struct V { float x = 0, y = 0, z = 0; };
inline V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V operator*(V a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline V unit(V a) { return a * (1 / std::max(std::sqrt(dot(a, a)), 1e-9f)); }

// Who stands where in the atlas. The surfaces' pictures are named in the level and not in the shared file, so they are named here.
struct Who
{
    int x, y, w, h;
    const char *body, *gun, *gun_picture;
};
inline constexpr Who kAll[] = {
    {0, 470, 133, 198, "us_rifelman/us_rifleman_mesh", "m1garand/m1garand_mesh", "m1garand/textures/us_garand_cm"},
    {133, 470, 132, 198, "us_infantry/us_infantry_mesh_mesh", "thompson/thompson_mesh", "thompson/textures/us_thompson_cm"},
    {265, 470, 128, 198, "us_scout/us_scout_mesh", "us_springfield1903/springfield_mesh", "us_springfield1903/textures/springfield_cm"},
    {393, 470, 95, 224, "jap_rifleman/jap_rifleman_mesh_mesh", "jap_type5/jap_type5_mesh", "jap_type5/textures/jap_type5_d"},
    {0, 668, 107, 198, "jap_infantry/jap_infantry_mesh", "nambu100/nambu100_mesh3p", "nambu100/textures/t_jap_nambu100_smg_d"},
    {320, 0, 135, 205, "jap_scout/jap_scout_mesh", "k98/k98_mesh", "k98/textures/k98_cm"},
};
inline const std::string kSoldiers = "characters/beach/3p/", kGuns = "objects/weapons/handheld/beach/";

// The pictures of one surface of a soldier: colours and folds. The scouts have colours of their own on the island.
inline std::pair<std::string, std::string> surface(const std::string &body, const std::string &part)
{
    const bool british = body.starts_with("us_"), scout = body.find("scout") != body.npos;
    const auto has = [&](const char *t) { return part.find(t) != part.npos; };
    if (has("leaf")) return {"us_scout/bracken", ""};
    if (has("hair") || has("alpha")) return {"us_shared/us_alpha_color", ""};
    if (has("headband")) return {};
    if (has("hat_bag") || (has("head_hat") && british)) return {"us_shared/us_items_color", "us_shared/us_items_normal"};
    if (has("head_hat")) return {"jap_scout/textures/jap_hat_diffuse", "jap_scout/textures/jap_hat_normal"};
    if (has("eyeball")) return {"us_shared/us_head_color", ""};
    if (has("headshape")) return {"us_shared/us_head_color", std::string("us_shared/us_") + (scout ? "scout" : body.find("infantry") != body.npos ? "infantry" : "rifleman") + "_head_normal"};
    if (british) return {scout ? "us_scout/us_scout_color" : "us_shared/us_body_color", "us_shared/us_body_normal"};
    return {scout ? "jap_scout/jap_scout_color" : "jap_shared/jap_body_color", "jap_shared/jap_body_normal"};
}

struct Corner { V p, n; float u = 0, v = 0; };
struct Skin
{
    std::vector<Corner> corners;
    std::vector<std::uint32_t> faces;
    const Picture *colour = nullptr, *folds = nullptr; // no colour: glass
    bool gun = false;
};

// How one stands: 4 numbers of the camera, then three rows of four for every bone.
struct Stand
{
    float turn, middle, high, side;
    std::vector<float> bones;
    explicit Stand(const Bytes &b)
    {
        need(b.size() > 16 && (b.size() - 16) % 48 == 0, "a soldier's stand is broken");
        turn = float_at(&b[0]), middle = float_at(&b[4]), high = float_at(&b[8]), side = float_at(&b[12]);
        for (std::size_t k = 16; k < b.size(); k += 4) bones.push_back(float_at(&b[k]));
    }
    void put(Corner &c, const std::uint8_t *places, const std::uint8_t *weights, const std::vector<std::uint16_t> &pieces) const
    {
        V p, n;
        int sum = 0;
        for (std::size_t k = 0; k < 4; ++k) sum += weights[k];
        for (std::size_t k = 0; k < 4; ++k)
        {
            const float w = sum ? float(weights[k]) / float(sum) : k == 0 ? 1.f : 0.f;
            if (w <= 0) continue;
            need(!pieces.empty(), "a model has no bones");
            const std::size_t bone = std::size_t(pieces[std::min<std::size_t>(places[k], pieces.size() - 1)]) * 12;
            need(bone + 12 <= bones.size(), "a model has a bone that is not known");
            const float *m = &bones[bone];
            p = p + V{m[0] * c.p.x + m[1] * c.p.y + m[2] * c.p.z + m[3], m[4] * c.p.x + m[5] * c.p.y + m[6] * c.p.z + m[7], m[8] * c.p.x + m[9] * c.p.y + m[10] * c.p.z + m[11]} * w;
            n = n + V{m[0] * c.n.x + m[1] * c.n.y + m[2] * c.n.z, m[4] * c.n.x + m[5] * c.n.y + m[6] * c.n.z, m[8] * c.n.x + m[9] * c.n.y + m[10] * c.n.z} * w;
        }
        c.p = p, c.n = unit(n);
    }
};
inline V direction(std::uint32_t d)
{
    const auto part = [](std::uint32_t v, int bits) { const int s = int(v) >= 1 << (bits - 1) ? int(v) - (1 << bits) : int(v); return float(s) / float((1 << (bits - 1)) - 1); };
    return {part(d & 0x7FF, 11), part(d >> 11 & 0x7FF, 11), part(d >> 22, 10)};
}

// A picture at a place between its points, 0 to 1, as it repeats.
inline std::array<float, 4> taken(const Picture &p, float u, float v)
{
    const float x = (u - std::floor(u)) * float(p.w) - .5f, y = (v - std::floor(v)) * float(p.h) - .5f;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float fx = x - float(x0), fy = y - float(y0);
    std::array<float, 4> out{};
    for (int k = 0; k < 4; ++k)
    {
        const std::uint8_t *a = p.at((x0 + (k & 1) + p.w) % p.w, (y0 + (k >> 1) + p.h) % p.h);
        const float w = (k & 1 ? fx : 1 - fx) * (k >> 1 ? fy : 1 - fy) / 255;
        for (std::size_t c = 0; c < 4; ++c) out[c] += float(a[c]) * w;
    }
    return out;
}

// Every point that three corners cover: one(x, y, share of the second, share of the third). at: x and y on the picture.
template <class F> void cover(const std::array<std::array<float, 2>, 3> &at, int w, int h, const F &one)
{
    const float area = (at[1][0] - at[0][0]) * (at[2][1] - at[0][1]) - (at[2][0] - at[0][0]) * (at[1][1] - at[0][1]);
    if (!(std::fabs(area) > 1e-6f)) return;
    const auto [x0, x1] = std::minmax({at[0][0], at[1][0], at[2][0]});
    const auto [y0, y1] = std::minmax({at[0][1], at[1][1], at[2][1]});
    if (x1 < 0 || y1 < 0 || x0 > float(w) || y0 > float(h)) return;
    for (int y = std::max(0, int(y0)); y <= std::min(h - 1, int(y1)); ++y)
        for (int x = std::max(0, int(x0)); x <= std::min(w - 1, int(x1)); ++x)
        {
            const float px = float(x) + .5f - at[0][0], py = float(y) + .5f - at[0][1];
            const float b = (px * (at[2][1] - at[0][1]) - (at[2][0] - at[0][0]) * py) / area, c = ((at[1][0] - at[0][0]) * py - px * (at[1][1] - at[0][1])) / area;
            if (b >= 0 && c >= 0 && b + c <= 1) one(x, y, b, c);
        }
}

// The picture itself: four times as large, then made small, so that its edge is soft. Light from the left above, as in the game's six.
inline Picture drawn(const std::vector<Skin> &skins, const Stand &stand, int w, int h)
{
    constexpr int kTimes = 4, kShade = 1024;
    constexpr float kFar = 5;
    const int W = w * kTimes, H = h * kTimes;
    const float turn = stand.turn * 3.14159265f / 180;
    const V back = unit({std::sin(turn), .02f, std::cos(turn)}), right = unit(cross({0, 1, 0}, back)), up = cross(back, right);
    const V middle = V{0, stand.middle, 0} + right * stand.side;
    const float scale = float(H) * kFar / stand.high;
    const auto seen = [&](V p) { const V q = p - middle; const float far = kFar - dot(q, back); return std::array<float, 3>{float(W) / 2 + dot(q, right) * scale / far, float(H) / 2 - dot(q, up) * scale / far, far}; };

    const V key = unit(right * -.80f + up * .52f + back * .42f), rim = unit(right * .8f + up * .35f - back * .55f), fill = unit(right * .5f + up * .05f + back * .8f);
    const V lx = unit(cross({0, 1, 0}, key)), ly = cross(key, lx);
    const float across = float(kShade) / 2.4f;
    std::vector<float> shade(std::size_t(kShade) * kShade, 9.f);
    const auto lit = [&](V p) { const V q = p - middle; return std::array<float, 3>{float(kShade) / 2 + dot(q, lx) * across, float(kShade) / 2 - dot(q, ly) * across, -dot(q, key)}; };

    struct Point { float far = 1e9f; V n, colour, p; float gloss = 0; };
    std::vector<Point> points(std::size_t(W) * std::size_t(H));
    for (const Skin &s : skins)
        for (std::size_t f = 0; f + 2 < s.faces.size(); f += 3)
        {
            const Corner &a = s.corners[s.faces[f]], &b = s.corners[s.faces[f + 1]], &c = s.corners[s.faces[f + 2]];
            const auto between = [&](float i, float j) { return std::pair{a.u + (b.u - a.u) * i + (c.u - a.u) * j, a.v + (b.v - a.v) * i + (c.v - a.v) * j}; };
            const bool holes = s.colour && !s.folds && !s.gun;
            {
                const auto A = lit(a.p), B = lit(b.p), C = lit(c.p);
                cover({{{A[0], A[1]}, {B[0], B[1]}, {C[0], C[1]}}}, kShade, kShade, [&](int x, int y, float i, float j) {
                    float &z = shade[std::size_t(y) * kShade + std::size_t(x)];
                    const float now = A[2] + (B[2] - A[2]) * i + (C[2] - A[2]) * j;
                    if (now >= z) return;
                    if (holes) { const auto [u, v] = between(i, j); if (taken(*s.colour, u, v)[3] < .5f) return; }
                    z = now;
                });
            }
            // Which way the picture of the folds lies on this face
            const float du = b.u - a.u, dv = b.v - a.v, eu = c.u - a.u, ev = c.v - a.v, det = du * ev - eu * dv;
            V along, down;
            if (std::fabs(det) > 1e-12f) along = unit(((b.p - a.p) * ev - (c.p - a.p) * dv) * (1 / det)), down = unit(((c.p - a.p) * du - (b.p - a.p) * eu) * (1 / det));
            const auto A = seen(a.p), B = seen(b.p), C = seen(c.p);
            cover({{{A[0], A[1]}, {B[0], B[1]}, {C[0], C[1]}}}, W, H, [&](int x, int y, float i, float j) {
                Point &to = points[std::size_t(y) * std::size_t(W) + std::size_t(x)];
                const float far = A[2] + (B[2] - A[2]) * i + (C[2] - A[2]) * j;
                if (far >= to.far) return;
                const auto [u, v] = between(i, j);
                const std::array<float, 4> t = s.colour ? taken(*s.colour, u, v) : std::array<float, 4>{.05f, .06f, .07f, 1};
                if (holes && t[3] < .5f) return;
                V n = unit(a.n * (1 - i - j) + b.n * i + c.n * j);
                if (s.folds)
                {
                    const std::array<float, 4> d = taken(*s.folds, u, v);
                    const float q = d[0] * 2 - 1, r = d[1] * 2 - 1;
                    n = unit(n * std::sqrt(std::max(.05f, 1 - q * q - r * r)) + along * q + down * r);
                }
                if (dot(n, back) < 0 && holes) n = n * -1;
                to.far = far, to.n = n, to.p = a.p * (1 - i - j) + b.p * i + c.p * j, to.gloss = s.colour ? (s.gun ? .13f : .04f) : .8f;
                to.colour = V{std::pow(t[0], 2.2f), std::pow(t[1], 2.2f), std::pow(t[2], 2.2f)} * (s.gun ? .65f : 1.f);
            });
        }

    // How much of the sky a point sees: less where something near stands before it
    const auto open = [&](int x, int y, const Point &p) {
        float closed = 0;
        for (int k = 0; k < 16; ++k)
        {
            const float angle = float(k) * 2.39996f + float((x * 7 + y * 13) % 16) * .39f, r = .004f + .085f * std::sqrt((float(k) + .5f) / 16);
            const int qx = x + int(std::cos(angle) * r * scale / kFar), qy = y + int(std::sin(angle) * r * scale / kFar);
            if (qx < 0 || qy < 0 || qx >= W || qy >= H) continue;
            const Point &q = points[std::size_t(qy) * std::size_t(W) + std::size_t(qx)];
            if (q.far > 1e8f) continue;
            const V to = q.p - p.p;
            const float far = std::sqrt(dot(to, to));
            closed += std::max(0.f, dot(to, p.n) / std::max(far, 1e-5f) - .12f) * std::max(0.f, 1 - far / .2f);
        }
        return std::clamp(1 - closed / 16 * 2.6f, .12f, 1.f);
    };
    Picture out{w, h, Bytes(std::size_t(w) * std::size_t(h) * 4)};
    picture::rows(h, [&](int oy) {
        for (int ox = 0; ox < w; ++ox)
        {
            V sum;
            int many = 0;
            for (int k = 0; k < kTimes * kTimes; ++k)
            {
                const int x = ox * kTimes + k % kTimes, y = oy * kTimes + k / kTimes;
                const Point &p = points[std::size_t(y) * std::size_t(W) + std::size_t(x)];
                if (p.far > 1e8f) continue;
                const auto l = lit(p.p + p.n * .004f);
                float free = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                    {
                        const int sx = std::clamp(int(l[0]) + dx * 2, 0, kShade - 1), sy = std::clamp(int(l[1]) + dy * 2, 0, kShade - 1);
                        free += l[2] < shade[std::size_t(sy) * kShade + std::size_t(sx)] + .008f ? 1.f / 9 : 0.f;
                    }
                const float sky = open(x, y, p), lk = std::max(0.f, dot(p.n, key)) * free, lr = std::pow(std::max(0.f, dot(p.n, rim)), 1.5f), lf = std::max(0.f, dot(p.n, fill)) * sky;
                const float shine = std::pow(std::max(0.f, dot(p.n, unit(key + back))), 24.f) * p.gloss * free;
                const float high = (.55f + .45f * p.n.y) * sky;
                const float low = .62f + .38f * std::clamp(float(H - y) / (float(H) * .55f), 0.f, 1.f); // darker to the legs, as the game's are
                V c{p.colour.x * (lk * 2.9f + lr * .5f + lf * .17f + high * .17f) + shine, p.colour.y * (lk * 2.35f + lr * .47f + lf * .145f + high * .165f) + shine, p.colour.z * (lk * 1.72f + lr * .5f + lf * .15f + high * .18f) + shine * .9f};
                const auto soft = [&](float v) { v *= low; return v / (1 + v * .45f); };
                sum = sum + V{soft(c.x), soft(c.y), soft(c.z)}, ++many;
            }
            std::uint8_t *to = out.at(ox, oy);
            if (!many) { std::fill_n(to, 4, std::uint8_t(0)); continue; }
            sum = sum * (1 / float(many));
            const auto tone = [](float v) { v = std::pow(std::clamp(v, 0.f, 1.f), 1 / 2.2f); return v + (v * v * (3 - 2 * v) - v) * .55f; }; // more between light and dark, as the game's have
            float r = tone(sum.x), g = tone(sum.y), b = tone(sum.z);
            const float grey = r * .3f + g * .59f + b * .11f;
            for (std::size_t k = 0; k < 3; ++k) to[k] = std::uint8_t(std::clamp((grey + ((k == 0 ? r : k == 1 ? g : b) - grey) * 1.12f) * 255 + .5f, 0.f, 255.f));
            to[3] = std::uint8_t(many * 255 / (kTimes * kTimes));
        }
    });
    return out;
}

inline Picture soldier(const Who &who, const Stand &stand, Files &files)
{
    std::unordered_map<std::string, Picture> pictures;
    const auto picture = [&](const std::string &name) -> const Picture * {
        if (name.empty()) return nullptr;
        auto it = pictures.find(name);
        if (it == pictures.end())
        {
            const Bytes &b = files.read(name + ".res");
            need(b.size() > 24, name + " is not as known");
            it = pictures.emplace(name, read_picture(b, be32(&b[16]) >= 2048 ? 1 : 0)).first; // half the size is enough here
        }
        return &it->second;
    };
    std::vector<Skin> skins;
    const auto take = [&](const Mesh::Part &p, bool gun, std::size_t at, std::size_t normal, std::size_t uv, const Picture *colour, const Picture *folds) {
        need(p.stride >= uv + 4, "a model of the kit choice is not as known");
        Skin s;
        s.faces = p.faces, s.colour = colour, s.folds = folds, s.gun = gun;
        for (std::uint32_t k = 0; k < p.many(); ++k)
        {
            const std::uint8_t *r = &p.corners[std::size_t(k) * p.stride];
            Corner c;
            c.p = gun && p.wide() ? V{float_at(r), float_at(r + 4), float_at(r + 8)} : V{half_of(be16(r)), half_of(be16(r + 2)), half_of(be16(r + 4))};
            c.n = direction(be32(r + normal)), c.u = half_of(be16(r + uv)), c.v = half_of(be16(r + uv + 2));
            stand.put(c, r + at, r + at + 4, p.pieces);
            s.corners.push_back(c);
        }
        skins.push_back(std::move(s));
    };
    const std::string body = who.body;
    const Mesh man(files.read(kSoldiers + body + "_lod0_data.res"));
    // Where direction and picture place stand in a corner, by the body
    const std::size_t normal = body.starts_with("jap_infantry") ? 24 : 16;
    for (const Mesh::Part &p : man.parts)
    {
        const std::string name = bf1943::lvl::Lower(p.name);
        if (name.find("zonly") != name.npos) continue;
        const auto [colour, folds] = surface(body, name);
        if (colour.empty()) continue;
        take(p, false, 8, normal, normal + 8, picture(kSoldiers + colour), folds.empty() ? nullptr : picture(kSoldiers + folds));
    }
    const Mesh gun(files.read(kGuns + who.gun + "_lod0_data.res"));
    for (const Mesh::Part &p : gun.parts)
    {
        const std::string name = bf1943::lvl::Lower(p.name);
        if (name.find("zonly") != name.npos || name.find("jntwpn_6") != name.npos || name.find("jntwpn_7") != name.npos) continue; // no bayonet, no grenade
        take(p, true, p.wide() ? 12 : 8, p.wide() ? 20 : 16, p.stride - 4u, name.find("glass") != name.npos ? nullptr : picture(kGuns + who.gun_picture), nullptr);
    }
    return drawn(skins, stand, who.w, who.h);
}

} // namespace bf::reborn::sides::portraits

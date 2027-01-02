// Things of our own in a level that is made on the player's PC (arran_plants.h): copies of the game's partitions with ids of ours, the
// game's programs drawing our surfaces with our pictures, and the lists in which a level names what it loads. Knows archives alone and
// no game memory, so a small tool can make and check a level without the game.
#pragma once

#include "large_level.h"

#include <map>

namespace bf::reborn::large::own
{

inline constexpr int kRecipe = 1; // counts up whenever this file makes something else

using Key = std::array<uint8_t, 16>;
using Pair = std::array<std::string, 2>;

template <class F> void each(Node &n, const F &f)
{
    f(n);
    for (Node &c : n.children) each(c, f);
}
inline std::string kind(const Node &n) { const std::string t = lvl::AttrOr(n, "type"); return t.substr(t.rfind('.') + 1); }
inline std::string last(const std::string &name) { return name.substr(name.rfind('/') + 1); }
// Fields that must be there: the level's helpers pass over a name that is not.
inline Node &field(Node &n, const char *name)
{
    Node *f = lvl::Field(n, name);
    need(f != nullptr, "a thing of the game's has other fields than known");
    return *f;
}
inline void set_text(Node &n, const char *name, const std::string &v) { field(n, name), lvl::SetText(n, name, v); }
inline void set_int(Node &n, const char *name, int v) { field(n, name), lvl::SetInt(n, name, v); }
inline void set_ref(Node &n, const char *name, const std::string &to) { lvl::SetAttr(field(n, name), "ref", to); }
inline int number_of(const Node &n, const char *name)
{
    int32_t v = 0;
    need(lvl::IntOf(n, name, v), "a thing of the game's lacks a number");
    return v;
}

// A copy of one of the game's partitions whose things have ids of our own.
struct Copy
{
    std::vector<Node> roots;
    std::unordered_map<std::string, std::string> now; // the game's ids -> ours, in small letters

    Copy(const Bytes &file, const std::string &space, const std::string &label)
    {
        need(!file.empty() && lvl::ParseDbx(file, roots) && !roots.empty(), "a pattern of the game's was not found");
        Node &part = roots[0];
        std::map<std::string, int> many;
        for (const Node &n : part.children)
            if (n.tag == "instance")
            {
                const std::string k = kind(n);
                now[lvl::IdOf(n)] = lvl::Guid(space, label + "/" + k + " " + std::to_string(++many[k]));
            }
        const auto first = now.find(lvl::Lower(lvl::AttrOr(part, "primaryInstance")));
        need(first != now.end(), "a pattern of the game's is not as known");
        each(part, [&](Node &x) { if (const auto it = now.find(lvl::Lower(lvl::AttrOr(x, "ref"))); it != now.end()) lvl::SetAttr(x, "ref", it->second); });
        for (Node &n : part.children) if (n.tag == "instance") lvl::SetAttr(n, "guid", lvl::Upper(now.at(lvl::IdOf(n))));
        lvl::SetAttr(part, "guid", lvl::Upper(lvl::Guid(space, label + "/partition"))), lvl::SetAttr(part, "primaryInstance", lvl::Upper(first->second));
    }
    Node *any(const char *what)
    {
        for (Node &n : roots[0].children) if (n.tag == "instance" && kind(n) == what) return &n;
        return nullptr;
    }
    Node &one(const char *what)
    {
        Node *n = any(what);
        need(n != nullptr, "a pattern of the game's has other things than known");
        return *n;
    }
    std::string first() const { return lvl::Lower(lvl::AttrOr(roots[0], "primaryInstance")); }
    Bytes write() const { return lvl::WriteDbx(roots); }
};

// ---- the programs

// The whole of a level's list of programs (Dx9ShaderDatabase), as the game's levels have it. (The stations of Rush read the same file by
// themselves, rush_station_level.cpp.)
struct Shaders
{
    struct Half { uint16_t n; Bytes b; };
    struct Program { Key key; Bytes code; uint32_t binding, half, word; Bytes corners, strides; }; // the last two of vertex programs
    struct Name { std::string text; Key key; };
    struct Owner { Key key; std::vector<uint16_t> entries; };
    uint32_t version = 0;
    uint8_t flag = 0;
    std::vector<Bytes> bindings, words, entries, records;
    std::vector<Half> halves;
    std::vector<Program> vertex, pixel;
    std::vector<std::pair<Key, Bytes>> corners;
    std::vector<Name> names[3];
    std::vector<Owner> owners;

    Shaders() = default;
    explicit Shaders(const Bytes &b)
    {
        size_t at = 0;
        const auto raw = [&](size_t n) { need(n <= b.size() && at <= b.size() - n, "the level's shaders end early"); at += n; return b.data() + (at - n); };
        const auto bytes = [&](size_t n) { const uint8_t *p = raw(n); return Bytes(p, p + n); };
        const auto u32 = [&] { return be32(raw(4)); };
        const auto u16 = [&] { return be16(raw(2)); };
        const auto key = [&] { Key k; std::memcpy(k.data(), raw(16), 16); return k; };
        const auto text = [&] { const size_t from = at; while (*raw(1) != 0) {} return std::string(reinterpret_cast<const char *>(b.data() + from), at - 1 - from); };
        const auto many = [&](const auto &f) { const uint32_t n = u32(); need(n < 200000, "the level's shaders are not as known"); for (uint32_t k = 0; k < n; ++k) f(); };
        const auto sized = [&](uint32_t with) { const uint32_t n = u32(); need(n >= with, "the level's shaders are not as known"); return bytes(n - with); };
        version = u32(), flag = *raw(1);
        need(version == 117, "the level's shaders have another version");
        many([&] { bindings.push_back(sized(4)); });
        many([&] { const uint16_t n = u16(); halves.push_back({n, bytes((size_t(n) + 1) * 4 - 2)}); });
        many([&] { const uint32_t n = u32(); words.push_back(bytes(size_t(n) * 4)); });
        const auto program = [&] { Program p; p.key = key(), p.code = sized(0), p.binding = u32(), p.half = u32(), p.word = u32(); return p; };
        many([&] { Program p = program(); const uint32_t n = u32(); p.corners = bytes(size_t(n) * 12), p.strides = bytes(16); vertex.push_back(std::move(p)); });
        many([&] { pixel.push_back(program()); });
        many([&] { entries.push_back(bytes(48)); });
        many([&] { records.push_back(bytes(92)); });
        many([&] { const Key k = key(); corners.push_back({k, bytes(73)}); });
        for (auto &list : names) many([&] { std::string t = text(); list.push_back({std::move(t), key()}); });
        many([&] { Owner o{key(), {}}; many([&] { o.entries.push_back(u16()); }); owners.push_back(std::move(o)); });
    }
    Bytes write() const
    {
        Bytes o;
        const auto count = [&](const auto &list) { put32(o, uint32_t(list.size())); };
        const auto put = [&](const auto &more) { o.insert(o.end(), more.begin(), more.end()); };
        put32(o, version), o.push_back(flag);
        count(bindings);
        for (const Bytes &b : bindings) put32(o, uint32_t(b.size() + 4)), put(b);
        count(halves);
        for (const Half &h : halves) put16(o, h.n), put(h.b);
        count(words);
        for (const Bytes &b : words) put32(o, uint32_t(b.size() / 4)), put(b);
        const auto program = [&](const Program &p) { put(p.key), put32(o, uint32_t(p.code.size())), put(p.code), put32(o, p.binding), put32(o, p.half), put32(o, p.word); };
        count(vertex);
        for (const Program &p : vertex) program(p), put32(o, uint32_t(p.corners.size() / 12)), put(p.corners), put(p.strides);
        count(pixel);
        for (const Program &p : pixel) program(p);
        count(entries);
        for (const Bytes &b : entries) put(b);
        count(records);
        for (const Bytes &b : records) put(b);
        count(corners);
        for (const auto &[k, b] : corners) put(k), put(b);
        for (const auto &list : names)
        {
            count(list);
            for (const Name &n : list) put(n.text), o.push_back(0), put(n.key);
        }
        count(owners);
        for (const Owner &w : owners)
        {
            put(w.key), count(w.entries);
            for (const uint16_t e : w.entries) put16(o, e);
        }
        return o;
    }
    const Owner *owner_of(const std::string &surface) const // the entries of a surface, by its name
    {
        const std::string low = lvl::Lower(surface);
        for (const Name &n : names[0])
            if (lvl::Lower(n.text) == low) { for (const Owner &o : owners) if (o.key == n.key) return &o; }
        return nullptr;
    }
};

// A surface of ours (a mesh and its surface's name; of a far picture the surface's name alone) that is drawn as one of the game's is, with
// our pictures in the places of the game's. `bright`: not 0 for a plant of the ground that has colours of its own (own_colours below), in
// thousandths of its picture's. `behind`: not below 0 for a far picture that takes the light as the near tree does (near_light below), `sun`:
// how much of the sun falls on it, in thousandths.
struct Look { std::string surface, like; std::vector<Pair> pictures; int bright = 0, behind = -1, sun = 1000; };

// The key of a text, of its two halves as the ids of ours are made.
inline Key key_of(const std::string &text)
{
    Key k{};
    const std::string id = lvl::Guid("own surface", text);
    size_t at = 0;
    for (size_t c = 0; c + 1 < id.size() && at < 16; ++c) if (id[c] != '-') k[at++] = uint8_t(std::stoi(id.substr(c, 2), nullptr, 16)), ++c;
    return k;
}

// What the ground itself grows (grass, ferns) has no colour in the game: its programs take the colour of the ground under the plant and only
// the light and dark out of the plant's own picture, the green of it. Here such a program takes the colour from the plant's picture too,
// `bright` thousandths of it: the ground's picture is read no more, the plant's is read in its place, and where its green went a one goes.
inline Bytes own_colours(Bytes b, int bright)
{
    need(b.size() > 48 && be32(&b[0]) == 0x102A1100, "a plant's program is not as known");
    const size_t head = be32(&b[4]), table = be32(&b[16]), shader = be32(&b[24]);
    need(table && table + 32 < head && shader + 8 <= head && head < b.size(), "a plant's program is not as known");
    const size_t code = head + be32(&b[shader]), size = be32(&b[shader + 4]), list = table + 4;
    need(code + size <= b.size() && size >= 24 && be32(&b[list + 12]) < 64, "a plant's program is not as known");
    int ground = -1, plant = -1; // the pictures' numbers, by their names
    for (uint32_t k = 0; k < be32(&b[list + 12]); ++k)
    {
        const size_t row = list + be32(&b[list + 16]) + k * 20;
        need(row + 20 <= head && list + be32(&b[row]) < head, "a plant's program is not as known");
        const char *name = reinterpret_cast<const char *>(&b[list + be32(&b[row])]);
        if (!std::strncmp(name, "sampler_ugCacheColormap", 24)) ground = be16(&b[row + 6]);
        if (!std::strncmp(name, "sampler_Texture", 16)) plant = be16(&b[row + 6]);
    }
    if (ground < 0) return b; // (the one that only draws shadows and depth)
    uint8_t *of_ground = nullptr, *of_plant = nullptr;
    bool end = false;
    for (size_t at = 0; !end && at + 12 <= size; at += 12) // the steps of the program stand in front, two in twelve bytes
    {
        const uint32_t w[3] = {be32(&b[code + at]), be32(&b[code + at + 4]), be32(&b[code + at + 8])};
        for (const auto &[low, high] : {std::pair<uint32_t, uint32_t>{w[0], w[1] & 0xFFFF}, {w[1] >> 16 | w[2] << 16, w[2] >> 16}})
        {
            const uint32_t kind = high >> 12;
            if (end || kind < 1 || kind > 6) continue;
            for (uint32_t k = 0; k < (low >> 12 & 7); ++k)
                if (low >> (16 + 2 * k) & 1)
                {
                    const size_t f = ((low & 0xFFF) + k) * 12;
                    need(f + 12 <= size, "a plant's program is not as known");
                    uint8_t *of = &b[code + f];
                    if ((be32(of) & 31) != 1) continue;
                    if (int(be32(of) >> 20 & 31) == ground) need(!of_ground, "a plant's program is not as known"), of_ground = of;
                    if (int(be32(of) >> 20 & 31) == plant) need(!of_plant, "a plant's program is not as known"), of_plant = of;
                }
            end = kind == 2 || kind == 4 || kind == 6;
        }
    }
    need(of_ground && of_plant, "a plant's program is not as known");
    constexpr uint32_t kFrom = 0x3Fu << 5 | 0x1Fu << 20 | 0x3Fu << 26; // where a picture is read: the register, the picture, its two lanes
    set32(of_ground, (be32(of_ground) & ~kFrom) | (be32(of_plant) & kFrom));
    uint32_t to = be32(of_plant + 4);
    for (uint32_t lane = 0; lane < 4; ++lane) if ((to >> (3 * lane) & 7) == 1) to = (to & ~(7u << (3 * lane))) | 5u << (3 * lane);
    set32(of_plant + 4, to);
    int fours = 0; // the program takes the ground's colour four times
    for (size_t at = head; at + 4 <= code; at += 4) if (be32(&b[at]) == 0x40800000) set32(&b[at], std::bit_cast<uint32_t>(float(bright) / 1000)), ++fours;
    need(fours == 1, "a plant's program is not as known");
    return b;
}

// The far pictures of the game's trees take half of the sun and add a good third of the light that falls on the tree from behind. That suits
// the game's high sun. Under a low one the dark side of a wood shines while the near trees beside it are dark. Here such a program takes the
// light as the near leaves and the bark do: `sun` thousandths of the sun, which is what a crown's own shade leaves of it, and `behind`
// thousandths of the light from behind. The sun is halved by a product of the normal and a half, which becomes a product with a number of ours
// in the program's first row of numbers, the one that it has and never reads.
inline Bytes near_light(Bytes b, int behind, int sun)
{
    const char *const other = "a far picture's program is not as known";
    need(b.size() > 48 && be32(&b[0]) == 0x102A1100, other);
    const size_t head = be32(&b[4]), numbers = be32(&b[20]), shader = be32(&b[24]);
    need(shader + 8 <= head && head < b.size() && numbers + 24 <= head, other);
    const size_t code = head + be32(&b[shader]), size = be32(&b[shader + 4]);
    need(code + size <= b.size() && size >= 24, other);
    std::array<size_t, 256> at_number{}; // where the program keeps its own numbers, four by four
    size_t third = 0, unread = 0;        // (a row of zeros)
    int thirds = 0;
    for (size_t at = numbers + 20; at + 8 <= head; at += 8)
    {
        const size_t first = be16(&b[at]) & 255, count = be16(&b[at + 2]) / 4, from = head + be32(&b[at + 4]);
        if (!count) break;
        need(first + count <= 256 && from + count * 16 <= b.size(), other);
        for (size_t k = 0; k < count; ++k)
        {
            at_number[first + k] = from + k * 16;
            if (bool empty = true; !unread) { for (size_t at4 = 0; at4 < 16; ++at4) empty = empty && b[from + k * 16 + at4] == 0; if (empty) unread = first + k; }
            for (size_t lane = 0; lane < 4; ++lane) if (be32(&b[from + k * 16 + lane * 4]) == 0x3EB33333) third = from + k * 16 + lane * 4, ++thirds;
        }
    }
    const auto all = [](uint32_t lane) { uint32_t s = 0; for (uint32_t i = 0; i < 4; ++i) s |= ((lane - i) & 3) << (2 * i); return s; }; // one lane for all four
    uint8_t *half = nullptr;
    int halves = 0;
    bool end = false;
    for (size_t at = 0; !end && at + 12 <= size; at += 12) // (as in own_colours)
    {
        const uint32_t w[3] = {be32(&b[code + at]), be32(&b[code + at + 4]), be32(&b[code + at + 8])};
        for (const auto &[low, high] : {std::pair<uint32_t, uint32_t>{w[0], w[1] & 0xFFFF}, {w[1] >> 16 | w[2] << 16, w[2] >> 16}})
        {
            const uint32_t kind = high >> 12;
            if (end || kind < 1 || kind > 6) continue;
            for (uint32_t k = 0; k < (low >> 12 & 7); ++k)
            {
                if (low >> (16 + 2 * k) & 1) continue;
                const size_t f = ((low & 0xFFF) + k) * 12;
                need(f + 12 <= size, other);
                uint8_t *of = &b[code + f];
                const uint32_t to = be32(of), lanes = be32(of + 4) >> 8 & 255, from = be32(of + 8);
                if ((from >> 24 & 31) != 1 || (to >> 16 & 15) != 7 || from >> 30 != 2 || lanes != all(lanes & 3)) continue; // a product of a register and one number, three lanes
                const size_t number = at_number[from >> 8 & 255];
                if (!number || be32(&b[number + (lanes & 3) * 4]) != 0x3F000000) continue;
                for (uint32_t lane = 0; lane < 4; ++lane) if (be32(&b[number + lane * 4]) == 0x3F800000) { half = of, ++halves; break; }
            }
            end = kind == 2 || kind == 4 || kind == 6;
        }
    }
    if (!thirds && !halves) return b; // (the one that only draws shadows and depth)
    need(thirds == 1 && halves == 1 && unread, other);
    set32(&b[third], std::bit_cast<uint32_t>(float(behind) / 1000)), set32(&b[at_number[unread]], std::bit_cast<uint32_t>(float(sun) / 1000));
    set32(half + 4, (be32(half + 4) & ~0xFF00u) | all(0) << 8), set32(half + 8, (be32(half + 8) & ~0xFF00u) | uint32_t(unread) << 8);
    return b;
}

// The pictures' names in a block of bindings (without the word of its size): ours for the game's.
inline Bytes with_pictures(Bytes b, const std::vector<Pair> &pictures)
{
    need(b.size() > 24 && be32(&b[4]) >= 4, "a surface's programs are not as known");
    const size_t from = be32(&b[4]) - 4, n = b[23];
    need(from + n * 140 <= b.size(), "a surface's programs are not as known");
    for (size_t k = 0; k < n; ++k)
    {
        char *name = reinterpret_cast<char *>(&b[from + k * 140 + 4]);
        const std::string was = lvl::Lower(std::string(name, strnlen(name, 128)));
        for (const auto &[old, ours] : pictures)
            if (was == lvl::Lower(old)) need(ours.size() < 128, "a picture's name is too long"), std::memset(name, 0, 128), std::memcpy(name, ours.data(), ours.size());
    }
    return b;
}

// One more list of programs for a level: every look's entries, with what they need of the level's own list. `forms`: how the corners of our
// mesh parts are kept, a part's name and the first eight letters of the corner's key.
inline Bytes programs(const Shaders &level, const std::vector<Look> &looks, const std::vector<Pair> &forms)
{
    Shaders s;
    s.version = level.version, s.flag = level.flag;
    std::map<std::pair<std::string, uint32_t>, uint32_t> had;
    const auto once = [&](const std::string &what, uint32_t of, const auto &make) {
        const auto [it, fresh] = had.try_emplace({what, of}, 0u);
        if (fresh) { const uint32_t v = make(); had[{what, of}] = v; return v; }
        return it->second;
    };
    const auto put = [](auto &list, auto x) { list.push_back(std::move(x)); return uint32_t(list.size() - 1); };
    const auto binding = [&](uint32_t i) { return i >= level.bindings.size() ? i : once("b", i, [&] { return put(s.bindings, level.bindings[i]); }); }; // (none: a program without a picture)
    const auto program = [&](const std::string &what, const std::vector<Shaders::Program> &from, std::vector<Shaders::Program> &to, uint32_t i, int bright = 0, int behind = -1, int sun = 1000) {
        if (i >= from.size()) return i;
        return once(what + std::to_string(bright) + " " + std::to_string(behind) + " " + std::to_string(sun), i, [&] {
            Shaders::Program p = from[i];
            if (bright > 0)
                if (Bytes ours = own_colours(p.code, bright); ours != p.code)
                    p.key = key_of("own colours " + std::to_string(bright) + std::string(reinterpret_cast<const char *>(p.key.data()), p.key.size())), p.code = std::move(ours);
            if (behind >= 0)
                if (Bytes ours = near_light(p.code, behind, sun); ours != p.code)
                    p.key = key_of("near light " + std::to_string(behind) + " " + std::to_string(sun) + " " + std::string(reinterpret_cast<const char *>(p.key.data()), p.key.size())), p.code = std::move(ours);
            p.binding = binding(p.binding);
            p.half = once("h", p.half, [&] { return put(s.halves, level.halves.at(p.half)); });
            p.word = once("w", p.word, [&] { return put(s.words, level.words.at(p.word)); });
            return put(to, std::move(p));
        });
    };
    std::unordered_set<std::string> done;
    for (const Look &l : looks)
    {
        if (!done.insert(lvl::Lower(l.surface)).second) continue;
        const Shaders::Owner *like = level.owner_of(l.like);
        need(like != nullptr, "the level does not know a surface of the game's that ours follow");
        const Key key = key_of(lvl::Lower(l.surface));
        std::string tag = "p";
        for (const auto &[old, ours] : l.pictures) tag += "|" + old + "|" + ours;
        Shaders::Owner mine{key, {}};
        for (const uint16_t e : like->entries)
        {
            Bytes entry = level.entries.at(e), record = level.records.at(e);
            std::copy(key.begin(), key.end(), record.begin());
            uint32_t of[4]; // vertex program, pixel program, their two blocks of bindings
            for (size_t k = 0; k < 4; ++k) of[k] = be32(&entry[32 + k * 4]);
            of[0] = program("v", level.vertex, s.vertex, of[0]), of[1] = program("f", level.pixel, s.pixel, of[1], l.bright, l.behind, l.sun), of[2] = binding(of[2]);
            if (of[3] < level.bindings.size()) of[3] = once(tag, of[3], [&] { return put(s.bindings, with_pictures(level.bindings[of[3]], l.pictures)); });
            for (size_t k = 0; k < 4; ++k) set32(&entry[32 + k * 4], of[k]);
            const Key own = key_of(std::string(reinterpret_cast<const char *>(record.data()), record.size()));
            std::copy(own.begin(), own.end(), entry.begin());
            mine.entries.push_back(uint16_t(s.entries.size()));
            s.entries.push_back(std::move(entry)), s.records.push_back(std::move(record));
        }
        s.names[0].push_back({l.surface, key}), s.owners.push_back(std::move(mine));
    }
    std::unordered_set<std::string> parts, used;
    for (const auto &[part, form] : forms)
    {
        if (!parts.insert(part).second) continue;
        const auto hex = [](const Key &k) { char x[9]; std::snprintf(x, sizeof(x), "%02x%02x%02x%02x", k[0], k[1], k[2], k[3]); return std::string(x); };
        const auto it = std::find_if(level.corners.begin(), level.corners.end(), [&](const auto &c) { return hex(c.first) == form; });
        need(it != level.corners.end(), "the level does not know the corners of our models");
        s.names[2].push_back({part, it->first}), used.insert(form);
    }
    for (const auto &c : level.corners) { char x[9]; std::snprintf(x, sizeof(x), "%02x%02x%02x%02x", c.first[0], c.first[1], c.first[2], c.first[3]); if (used.count(x)) s.corners.push_back(c); }
    for (auto &list : s.names) std::sort(list.begin(), list.end(), [](const Shaders::Name &a, const Shaders::Name &b) { return lvl::Lower(a.text) < lvl::Lower(b.text); });
    return s.write();
}

// ---- into the level

// Files of ours go into a level: behind its own, and onto its list of what the game loads (names without their endings, a mesh twice, as the
// game's own list has them). `group`: the name of our list of programs, one more of the level's groups.
inline void put_in(std::vector<lvl::OutEntry> &entries, std::vector<lvl::OutEntry> made, const std::string &group)
{
    std::unordered_set<std::string> have;
    for (const lvl::OutEntry &e : entries) have.insert(lvl::Lower(e.name));
    for (const lvl::OutEntry &f : made) need(have.insert(lvl::Lower(f.name)).second, "the level has a file of ours already");
    int lists = 0, groups = 0;
    for (lvl::OutEntry &e : entries)
    {
        const std::string n = lvl::Lower(e.name);
        if (n.ends_with("/levelreferencedassetsdata.dbx"))
        {
            std::vector<Node> loaded;
            need(lvl::ParseDbx(e.bytes, loaded) && !loaded.empty() && !loaded[0].children.empty(), "the list of what the level loads is not as known");
            std::vector<Node> &names = field(loaded[0].children[0], "ReferencedAssets").children;
            const auto say = [&](const std::string &name) { Node x; x.tag = "item", x.kind = 2, x.text = name; names.push_back(std::move(x)); };
            for (const lvl::OutEntry &f : made) if (f.type == "XenonTexture") say(f.name.substr(0, f.name.size() - 4));
            for (const lvl::OutEntry &f : made)
            {
                if (f.type != "<non-resource>") continue;
                std::vector<Node> roots;
                need(lvl::ParseDbx(f.bytes, roots) && !roots.empty() && !roots[0].children.empty(), "a file of ours is broken");
                const std::string name = lvl::TextOf(roots[0].children[0], "Name");
                say(name);
                if (name.ends_with("_Mesh")) say(name);
            }
            e.bytes = lvl::WriteDbx(loaded), ++lists;
        }
        else if (!group.empty() && n.rfind("levels/", 0) == 0 && n.ends_with("/shaders.dbx"))
        {
            std::vector<Node> shaders;
            need(lvl::ParseDbx(e.bytes, shaders) && !shaders.empty() && !shaders[0].children.empty(), "the list of the level's shaders is not as known");
            std::vector<Node> &all = field(shaders[0].children[0], "Groups").children;
            need(!all.empty(), "the level has no shaders");
            Node one = all[0];
            set_text(one, "Name", group), all.push_back(std::move(one));
            e.bytes = lvl::WriteDbx(shaders), ++groups;
        }
    }
    need(lists == 1 && (group.empty() || groups > 0), "the level's lists are not where they were");
    for (lvl::OutEntry &f : made) entries.push_back(std::move(f));
}

} // namespace bf::reborn::large::own

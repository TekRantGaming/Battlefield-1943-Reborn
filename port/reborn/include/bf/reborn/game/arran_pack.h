// The land of the Isle of Arran inside the program (docs/r2d/arran.md): its heights and what its ground is made of, as
// port/reborn/data/arran/make_land.py packs them. All of it is our own work, made of open data of Scotland.
//
// One file of a program has the pack itself: the one that reads this header without BF_ARRAN_PACK_ELSEWHERE.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include <bf/reborn/unpack.h>

#include "../../../../data/arran/land.h" // its text changes with the pack, so this is compiled again

#if !defined(BF_ARRAN_PACK_ELSEWHERE)
// The assembler reads the pack from the checkout's own folder, where every compiler run of the build stands.
#if defined(_WIN32)
#define BF_ARRAN_SECTION ".section .rdata,\"dr\"\n"
#else
#define BF_ARRAN_SECTION ".section .rodata,\"a\"\n"
#endif
__asm__(BF_ARRAN_SECTION ".balign 16\n.globl bf_arran_land_pack\nbf_arran_land_pack:\n"
                         ".incbin \"port/reborn/data/arran/land.pack\" # " BF_ARRAN_LAND_MADE "\n"
                         ".globl bf_arran_land_pack_end\nbf_arran_land_pack_end:\n.byte 0\n.balign 4\n.text\n");
#undef BF_ARRAN_SECTION
#endif
extern "C" const std::uint8_t bf_arran_land_pack[], bf_arran_land_pack_end[];

namespace bf::reborn::large::arran
{

// The pack unpacked, 29 MB. Only while a level is made (shared_pack).
struct Pack
{
    static constexpr int N = 2048; // places of 1 m
    std::vector<std::uint16_t> heights;     // in the ground's own units (1000 m / 65535), the sea at 215 m, the first row in the north
    std::vector<std::uint8_t> first, second, deep; // the painted kinds of ground, and how deep a blast may cut
    std::vector<std::uint8_t> tone, redder, bluer; // the ground's colour: how light, each metre, a number in `steps`; how much redder and bluer than that, each 2 m, in 64ths of it, 64 for none
    std::vector<std::uint16_t> steps;       // sixteenths of a screen's 255 steps
    std::vector<std::uint8_t> grows;        // what grows in each patch of 16 m (arran_ground.h, kGrowing)
    std::vector<std::uint8_t> tracks[3];    // the pictures of the ways (arran_ways.h): how they are packed, width, height, how many sizes, and their bytes as a level has them

#if defined(BF_DEV_TOOLS)
    // For developers: another pack in the program's place, so that a colour is tried without building the program again.
    static const std::vector<std::uint8_t> &tried()
    {
        static const std::vector<std::uint8_t> file = [] {
            std::vector<std::uint8_t> b;
            const char *name = std::getenv("BF_DEV_ARRAN_PACK");
            if (std::FILE *f = name && *name ? std::fopen(name, "rb") : nullptr)
            {
                std::uint8_t some[65536];
                for (std::size_t n; (n = std::fread(some, 1, sizeof some, f)) > 0;) b.insert(b.end(), some, some + n);
                std::fclose(f);
            }
            return b;
        }();
        return file;
    }
    static std::string word()
    {
        if (tried().empty()) return BF_ARRAN_LAND_MADE;
        std::uint64_t h = 0xCBF29CE484222325;
        for (std::uint8_t c : tried()) h = (h ^ c) * 0x100000001B3;
        return "tried " + std::to_string(h);
    }
#else
    static std::string word() { return BF_ARRAN_LAND_MADE; }
#endif

    static void need(bool ok) { if (!ok) throw std::runtime_error("the land of the Isle of Arran cannot be read"); }
    Pack()
    {
        std::vector<std::uint8_t> raw;
        const std::uint8_t *from = bf_arran_land_pack;
        std::size_t bytes = std::size_t(bf_arran_land_pack_end - bf_arran_land_pack);
#if defined(BF_DEV_TOOLS)
        if (!tried().empty()) from = tried().data(), bytes = tried().size();
#endif
        need(unpack_gzip(from, bytes, raw) && raw.size() > 12);
        std::size_t at = 0;
        auto u32 = [&] { need(at + 4 <= raw.size()); const std::uint8_t *p = &raw[at]; at += 4; return std::uint32_t(p[0]) << 24 | std::uint32_t(p[1]) << 16 | std::uint32_t(p[2]) << 8 | p[3]; };
        need(u32() == 0x4C414E44 && u32() == 3);
        for (std::uint32_t k = u32(); k > 0; --k)
        {
            need(at + 8 <= raw.size());
            const std::string name(reinterpret_cast<const char *>(&raw[at]), 4);
            at += 4;
            const std::size_t size = u32();
            need(at + size <= raw.size());
            const std::uint8_t *p = raw.data() + at;
            at += size;
            constexpr std::size_t all = std::size_t(N) * N;
            if (name == "HITE")
            {   // each height is what is missing to (left + above - left above)
                need(size == all * 2);
                heights.resize(all);
                std::vector<std::uint16_t> none(N + 1, 0);
                for (int r = 0; r < N; ++r)
                {
                    std::uint16_t *row = &heights[std::size_t(r) * N], left = 0, over = 0;
                    const std::uint16_t *above = r ? row - N : none.data();
                    for (int c = 0; c < N; ++c)
                    {
                        const std::size_t k2 = std::size_t(r) * N + std::size_t(c);
                        const std::uint32_t z = std::uint32_t(p[k2]) | std::uint32_t(p[all + k2]) << 8;
                        const std::uint16_t d = std::uint16_t(z & 1 ? ~(z >> 1) : z >> 1);
                        left = row[c] = std::uint16_t(d + left + above[c] - over), over = above[c];
                    }
                }
            }
            else if (name == "TONE" || name == "HUE1" || name == "HUE2")
            {   // each value is what is missing to the middle one of left, above and (left + above - left above)
                const int n = name == "TONE" ? N : N / 2;
                need(size == std::size_t(n) * std::size_t(n));
                std::vector<std::uint8_t> &to = name == "TONE" ? tone : name == "HUE1" ? redder : bluer;
                to.resize(size);
                for (int r = 0; r < n; ++r)
                    for (int c = 0; c < n; ++c)
                    {
                        const std::size_t k2 = std::size_t(r) * std::size_t(n) + std::size_t(c);
                        const int a = c ? to[k2 - 1] : 0, b = r ? to[k2 - std::size_t(n)] : 0, d = c && r ? to[k2 - std::size_t(n) - 1] : 0, z = p[k2];
                        const int guess = d >= std::max(a, b) ? std::min(a, b) : d <= std::min(a, b) ? std::max(a, b) : a + b - d;
                        to[k2] = std::uint8_t(guess + (z & 1 ? -(z + 1) / 2 : z / 2));
                    }
            }
            else if (name == "STEP") for (std::size_t q = 0; q + 1 < size; q += 2) steps.push_back(std::uint16_t(p[q] << 8 | p[q + 1]));
            else if (name == "TRKN" || name == "TRKD" || name == "TRKM") need(size > 16), tracks[name == "TRKN" ? 0 : name == "TRKD" ? 1 : 2].assign(p, p + size);
            else if (name == "GROW") need(size == std::size_t(N / 16) * (N / 16)), grows.assign(p, p + size);
            else if (name == "ONE_" || name == "TWO_" || name == "DEEP") need(size == all), (name == "ONE_" ? first : name == "TWO_" ? second : deep).assign(p, p + size);
        }
        need(!heights.empty() && !first.empty() && !second.empty() && !deep.empty() && !tone.empty() && !redder.empty() && !bluer.empty() && !grows.empty() && !steps.empty() && !tracks[0].empty() && !tracks[1].empty() && !tracks[2].empty());
        for (std::uint8_t v : tone) need(v < steps.size());
    }
};

// One for all that read it while a level is made, on whatever thread: it goes with the last who holds it.
using SharedPack = std::shared_ptr<const Pack>;
inline SharedPack shared_pack()
{
    static std::mutex lock;
    static std::weak_ptr<const Pack> last;
    const std::lock_guard hold(lock);
    SharedPack pack = last.lock();
    if (!pack) last = pack = std::make_shared<const Pack>();
    return pack;
}

} // namespace bf::reborn::large::arran

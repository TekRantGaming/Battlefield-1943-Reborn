// The two sides on the Isle of Arran (docs/r2d/sides.md): the British in the place of the United States and the Germans in the
// place of Japan. What a part of it works on: the files of one of the game's archives, read from the player's own disk.
//
// Every file keeps its name, every part of a model its name and its surface, every piece its number. Only what one sees changes.
// So the rules, the movements, the physics and the network stay the game's own.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <bf/reborn/unpack.h>

#include "level_build.h"

namespace bf::reborn::sides
{

using Bytes = std::vector<std::uint8_t>;

inline void need(bool ok, const std::string &what) { if (!ok) throw std::runtime_error(what); }
inline std::uint32_t be32(const std::uint8_t *p) { return std::uint32_t(p[0]) << 24 | std::uint32_t(p[1]) << 16 | std::uint32_t(p[2]) << 8 | p[3]; }
inline std::uint32_t be16(const std::uint8_t *p) { return std::uint32_t(p[0]) << 8 | p[1]; }
inline void put32(std::uint8_t *p, std::uint32_t v) { p[0] = std::uint8_t(v >> 24), p[1] = std::uint8_t(v >> 16), p[2] = std::uint8_t(v >> 8), p[3] = std::uint8_t(v); }
inline void put16(std::uint8_t *p, std::uint32_t v) { p[0] = std::uint8_t(v >> 8), p[1] = std::uint8_t(v); }

// Names are asked for in small letters. What was put is what is read from then on.
class Files
{
  public:
    explicit Files(std::vector<bf1943::lvl::OutEntry> &entries) : entries_(entries)
    {
        for (std::size_t k = 0; k < entries.size(); ++k) by_[bf1943::lvl::Lower(entries[k].name)] = k;
    }
    bool has(const std::string &name) const { return by_.count(name) && !gone_.count(name); }
    const Bytes &read(const std::string &name) const
    {
        need(has(name), name + " is missing");
        return entries_[by_.at(name)].bytes;
    }
    const std::string &type(const std::string &name) const
    {
        need(has(name), name + " is missing");
        return entries_[by_.at(name)].type;
    }
    // In the place of a file that is there, which keeps its name and kind.
    void put(const std::string &name, Bytes bytes)
    {
        need(has(name), name + " is missing");
        entries_[by_.at(name)].bytes = std::move(bytes);
    }
    // One that is not there yet: `name` as the game writes names, `type` its kind ("XenonTexture", "MeshData", "RigidMeshSet").
    void add(const std::string &name, const std::string &type, Bytes bytes)
    {
        const std::string low = bf1943::lvl::Lower(name);
        need(!by_.count(low), name + " is there already");
        by_[low] = entries_.size();
        entries_.push_back({name, type, std::move(bytes)});
    }
    void drop(const std::string &name)
    {
        need(has(name), name + " is missing");
        gone_.insert(name);
    }
    // All names that begin and end like this.
    std::vector<std::string> names(const std::string &begin, const std::string &end = {}) const
    {
        std::vector<std::string> out;
        for (const bf1943::lvl::OutEntry &e : entries_)
            if (const std::string low = bf1943::lvl::Lower(e.name); low.starts_with(begin) && low.ends_with(end) && !gone_.count(low)) out.push_back(low);
        return out;
    }
    // The lead's, at the end: what was dropped goes.
    void finish()
    {
        if (gone_.empty()) return;
        std::erase_if(entries_, [&](const bf1943::lvl::OutEntry &e) { return gone_.count(bf1943::lvl::Lower(e.name)) > 0; });
        by_.clear(), gone_.clear();
        for (std::size_t k = 0; k < entries_.size(); ++k) by_[bf1943::lvl::Lower(entries_[k].name)] = k;
    }

  private:
    std::vector<bf1943::lvl::OutEntry> &entries_;
    std::unordered_map<std::string, std::size_t> by_;
    std::unordered_set<std::string> gone_;
};

// What is ours, packed in the program (port/reborn/data/sides/pack.py): bytes by name.
class Pack
{
  public:
    Pack(const std::uint8_t *from, const std::uint8_t *to)
    {
        Bytes raw;
        need(unpack_gzip(from, std::size_t(to - from), raw) && raw.size() >= 8 && be32(&raw[0]) == 0x53494445, "a pack of the two sides is broken");
        std::size_t at = 8;
        for (std::uint32_t k = be32(&raw[4]); k > 0; --k)
        {
            const std::size_t end = std::size_t(std::find(raw.begin() + std::ptrdiff_t(at), raw.end(), std::uint8_t(0)) - raw.begin());
            need(end + 5 <= raw.size(), "a pack of the two sides is broken");
            std::string name(raw.begin() + std::ptrdiff_t(at), raw.begin() + std::ptrdiff_t(end));
            const std::size_t size = be32(&raw[end + 1]);
            at = end + 5;
            need(at + size <= raw.size(), "a pack of the two sides is broken");
            all_[std::move(name)].assign(raw.begin() + std::ptrdiff_t(at), raw.begin() + std::ptrdiff_t(at + size));
            at += size;
        }
    }
    const Bytes &operator[](const std::string &name) const
    {
        const auto it = all_.find(name);
        need(it != all_.end(), name + " is not in the pack");
        return it->second;
    }
    bool has(const std::string &name) const { return all_.count(name) > 0; }
    const std::unordered_map<std::string, Bytes> &all() const { return all_; }

  private:
    std::unordered_map<std::string, Bytes> all_;
};

// The assembler reads a pack from the checkout's own folder, where every compiler run of the build stands. MADE: the text in the
// header beside the pack, which changes with it, so this is compiled again.
#if defined(_WIN32)
#define BF_SIDES_SECTION ".section .rdata,\"dr\"\n"
#else
#define BF_SIDES_SECTION ".section .rodata,\"a\"\n"
#endif
#define BF_SIDES_PACK(part, MADE)                                                                                                            \
    __asm__(BF_SIDES_SECTION ".balign 16\n.globl bf_sides_" #part "_pack\nbf_sides_" #part "_pack:\n"                                        \
                             ".incbin \"port/reborn/data/sides/" #part ".pack\" # " MADE "\n"                                                \
                             ".globl bf_sides_" #part "_pack_end\nbf_sides_" #part "_pack_end:\n.byte 0\n.balign 4\n.text\n");               \
    extern "C" const std::uint8_t bf_sides_##part##_pack[], bf_sides_##part##_pack_end[];

} // namespace bf::reborn::sides

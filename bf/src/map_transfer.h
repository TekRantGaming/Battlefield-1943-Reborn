// Custom maps from the match's host (the map editor's maps, custom_maps.cpp): a player's game that joins a server
// playing a custom map it lacks, or has in another version, gets the map file from that server's host on the UDP port
// players already reach (gm_host.cpp in a match a player's game hosts, server/gmhost.py in the server package), and
// checks it by its SHA-256 before building the level.
//
//   ask     "BF43MAPQ", version 1, the map's id (a length byte and text), the chunk wanted (u32; 0xFFFFFFFF: only what
//           the host has)
//   answer  "BF43MAPR", version 1, found (a byte: 1 yes, 0 no), the id, the file's SHA-256 (64 hex characters, a
//           length byte first), the file's size (u32), the chunk (u32), its length (u16), its bytes (at most 1024)
// Big endian. A map file is a few kilobytes: a few chunks.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bf1943::maps {

constexpr size_t kChunk = 1024;
constexpr size_t kMaxMapFile = 4 * 1024 * 1024;

// The host's answer to an ask (empty: not one; the file found by FindMapFile).
std::string AnswerMapRequest(const std::string& ask);
// Whether a map answer may go to this address now (IPv4, network order): 200 a second to one address, 2000 in all
// (a download asks its chunks one after another, well under it). Map answers are larger than the asks: without a
// limit a stream of asks could load the host or send its answers where they were not asked for.
bool MapAnswerAllowed(uint32_t ipv4);

// Asks the host (address "ip:port") for map `id`: its SHA-256 and, when `want_file`, the whole file (checked against
// it). False with the reason (no answer, no such map there, a bad file).
bool FetchMap(const std::string& host, const std::string& id, bool want_file, std::string& sha256,
              std::vector<uint8_t>& file, std::string* why);

}  // namespace bf1943::maps

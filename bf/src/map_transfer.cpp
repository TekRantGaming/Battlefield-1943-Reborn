// Custom maps from the match's host: map_transfer.h.

#include "map_transfer.h"

#include <map>
#include <mutex>
#include <unordered_map>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <thread>

#include <fmt/format.h>
#include <rex/logging.h>

#include "custom_maps.h"
#include "update_sha256.h"

namespace bf1943::maps {
namespace {

void Put32(std::string& s, uint32_t v) {
  s += char(v >> 24), s += char(v >> 16), s += char(v >> 8), s += char(v);
}
uint32_t Get32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
void PutText(std::string& s, const std::string& t) {
  s += char(std::min<size_t>(t.size(), 255));
  s += t.substr(0, 255);
}
bool GetText(const std::string& s, size_t& at, std::string& out) {
  if (at >= s.size()) return false;
  const size_t n = uint8_t(s[at++]);
  if (at + n > s.size()) return false;
  out = s.substr(at, n), at += n;
  return true;
}

std::string Hex(const std::vector<uint8_t>& d) {
  update::Sha256 sha;
  sha.Update(d.data(), d.size());
  return sha.HexDigest();
}

#if defined(_WIN32)
using Socket = SOCKET;
const Socket kNoSocket = INVALID_SOCKET;
void CloseSocket(Socket s) { closesocket(s); }
#else
using Socket = int;
const Socket kNoSocket = -1;
void CloseSocket(Socket s) { close(s); }
#endif

}  // namespace

bool MapAnswerAllowed(uint32_t ipv4) {
  struct Bucket {
    double tokens;
    std::chrono::steady_clock::time_point at;
  };
  static std::mutex mutex;
  static std::unordered_map<uint32_t, Bucket> by_address;
  static Bucket total{2000, std::chrono::steady_clock::now()};
  const auto now = std::chrono::steady_clock::now();
  auto take = [&](Bucket& b, double rate) {
    const double gone = std::max(0.0, std::chrono::duration<double>(now - b.at).count());
    b.tokens = std::min(rate, b.tokens + gone * rate), b.at = now;
    if (b.tokens < 1) return false;
    b.tokens -= 1;
    return true;
  };
  std::lock_guard lock(mutex);
  if (by_address.size() > 4096)  // the idle ones forgotten (spoofed sources must not grow this without end)
    for (auto it = by_address.begin(); it != by_address.end();)
      it = now - it->second.at > std::chrono::seconds(10) ? by_address.erase(it) : std::next(it);
  auto [it, fresh] = by_address.try_emplace(ipv4, Bucket{200, now});
  return take(it->second, 200) && take(total, 2000);
}

std::string AnswerMapRequest(const std::string& ask) {
  if (ask.size() < 8 + 1 + 1 + 4 || ask.compare(0, 8, "BF43MAPQ") != 0 || uint8_t(ask[8]) != 1) return {};
  size_t at = 9;
  std::string id;
  if (!GetText(ask, at, id) || at + 4 > ask.size()) return {};
  const uint32_t chunk = Get32(reinterpret_cast<const uint8_t*>(ask.data()) + at);
  std::string reply = "BF43MAPR";
  reply += char(1);
  std::vector<uint8_t> file;
  const std::filesystem::path path = ValidId(id) ? FindMapFile(id) : std::filesystem::path();
  bool found = false;
  std::string sha;
  if (!path.empty()) {
    // Read and hashed once while the file stays the same (not a 4 MB read and SHA-256 at every ask).
    struct Known {
      std::filesystem::file_time_type when;
      uintmax_t size = 0;
      std::vector<uint8_t> bytes;
      std::string sha;
    };
    static std::mutex mutex;
    static std::map<std::filesystem::path, Known> known;
    std::error_code ec;
    const auto when = std::filesystem::last_write_time(path, ec);
    const uintmax_t size = ec ? 0 : std::filesystem::file_size(path, ec);
    std::lock_guard lock(mutex);
    auto it = known.find(path);
    if (!ec && (it == known.end() || it->second.when != when || it->second.size != size)) {
      Known k;
      k.when = when, k.size = size;
      std::ifstream in(path, std::ios::binary);
      k.bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
      if (!k.bytes.empty() && k.bytes.size() <= kMaxMapFile) k.sha = Hex(k.bytes);
      if (known.size() > 256) known.clear();
      it = known.insert_or_assign(path, std::move(k)).first;
    }
    if (!ec && it != known.end() && !it->second.sha.empty()) file = it->second.bytes, sha = it->second.sha, found = true;
  }
  reply += char(found ? 1 : 0);
  PutText(reply, id);
  if (!found) return reply;
  PutText(reply, sha);
  Put32(reply, uint32_t(file.size()));
  Put32(reply, chunk);
  size_t n = 0;
  if (chunk != 0xFFFFFFFFu && size_t(chunk) * kChunk < file.size()) n = std::min(kChunk, file.size() - size_t(chunk) * kChunk);
  reply += char(n >> 8), reply += char(n);
  if (n) reply.append(reinterpret_cast<const char*>(file.data()) + size_t(chunk) * kChunk, n);
  return reply;
}

bool FetchMap(const std::string& host, const std::string& id, bool want_file, std::string& sha256,
              std::vector<uint8_t>& file, std::string* why) {
  auto fail = [&](const std::string& w) {
    if (why) *why = w;
    return false;
  };
#if defined(_WIN32)
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
  const size_t colon = host.rfind(':');
  if (colon == std::string::npos) return fail("no server address");
  addrinfo hints{}, *found = nullptr;
  hints.ai_family = AF_INET, hints.ai_socktype = SOCK_DGRAM;
  if (getaddrinfo(host.substr(0, colon).c_str(), host.substr(colon + 1).c_str(), &hints, &found) != 0 || !found)
    return fail("the server's address could not be read");
  sockaddr_in to{};
  std::memcpy(&to, found->ai_addr, sizeof(to));
  freeaddrinfo(found);
  const Socket sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock == kNoSocket) return fail("no network socket");
#if defined(_WIN32)
  DWORD timeout = 400;
  setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#else
  timeval tv{0, 400000};
  setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
  // One chunk (or the information), asked up to 8 times. A server that answers late or only after retries cannot hold
  // the game's level load for hours (4096 chunks each at its 8th try took 3.6 hours): the whole download has 200
  // lost tries and 3 minutes (a map is tens of kilobytes; the 4 MB most is 4096 chunks).
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(3);
  int lost_left = 200;
  struct Answer {
    bool found = false;
    std::string sha;
    uint32_t size = 0, chunk = 0;
    std::string bytes;
  };
  auto ask = [&](uint32_t chunk, Answer& a) {
    std::string q = "BF43MAPQ";
    q += char(1);
    PutText(q, id);
    Put32(q, chunk);
    for (int attempt = 0; attempt < 8; ++attempt) {
      if (attempt > 0 && --lost_left < 0) return false;
      if (std::chrono::steady_clock::now() > deadline) return false;
      sendto(sock, q.data(), int(q.size()), 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
      char buf[2048];
      sockaddr_in from{};
#if defined(_WIN32)
      int from_size = sizeof(from);
#else
      socklen_t from_size = sizeof(from);
#endif
      const int n = int(recvfrom(sock, buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &from_size));
      if (n <= 0) continue;
      // Only the server asked (another host that found the port could otherwise answer first, with its own file
      // and the checksum to match it).
      if (from.sin_addr.s_addr != to.sin_addr.s_addr || from.sin_port != to.sin_port) continue;
      const std::string r(buf, size_t(n));
      if (r.size() < 11 || r.compare(0, 8, "BF43MAPR") != 0 || uint8_t(r[8]) != 1) continue;
      a.found = r[9] == 1;
      size_t at = 10;
      std::string rid;
      if (!GetText(r, at, rid) || rid != id) continue;
      if (!a.found) return true;
      if (!GetText(r, at, a.sha) || at + 10 > r.size()) continue;
      const uint8_t* p = reinterpret_cast<const uint8_t*>(r.data()) + at;
      a.size = Get32(p), a.chunk = Get32(p + 4);
      const size_t len = size_t(p[8]) << 8 | p[9];
      if (at + 10 + len > r.size() || a.chunk != chunk) continue;
      a.bytes = r.substr(at + 10, len);
      return true;
    }
    return false;
  };
  Answer info;
  bool ok = ask(0xFFFFFFFFu, info);
  if (!ok) {
    CloseSocket(sock);
    return fail("the server did not answer about its maps");
  }
  if (!info.found) {
    CloseSocket(sock);
    return fail("the server does not have the map " + id);
  }
  // A SHA-256 as 64 lower case hex digits, nothing else (it names the cache's file).
  if (info.sha.size() != 64 ||
      info.sha.find_first_not_of("0123456789abcdef") != std::string::npos) {
    CloseSocket(sock);
    return fail("the server's answer about the map is not as this game reads it");
  }
  sha256 = info.sha;
  if (!want_file) {
    CloseSocket(sock);
    return true;
  }
  if (info.size == 0 || info.size > kMaxMapFile) {
    CloseSocket(sock);
    return fail("the server's map file has a size this game does not take");
  }
  file.clear();
  file.reserve(info.size);
  const uint32_t chunks = uint32_t((info.size + kChunk - 1) / kChunk);
  for (uint32_t c = 0; c < chunks; ++c) {
    Answer a;
    if (!ask(c, a) || !a.found || a.sha != info.sha) {
      CloseSocket(sock);
      return fail(fmt::format("the map's download stopped at part {} of {}", c + 1, chunks));
    }
    file.insert(file.end(), a.bytes.begin(), a.bytes.end());
  }
  CloseSocket(sock);
  if (file.size() != info.size || Hex(file) != info.sha) return fail("the downloaded map did not match its checksum");
  return true;
}

}  // namespace bf1943::maps

// Guest structures of the net and XAM imports: offsets and sizes in guest memory.
//
// Each layout is the one ReXGlue declares (`src/kernel/xam/xam_net.cpp`, `xam_user.cpp`,
// `include/rex/system/xsocket.h` of the SDK copy in local/reborn) and Reborn writes (`bf/src/socket_fixes.cpp`,
// `socket_overlapped.cpp`, `online_services.cpp`, `live_layers.cpp` at 96ff0b1f). Where the two agree the
// layout is taken as proven by the game running on it. Fields named `unknown` are not used by either.
#pragma once

#include <cstdint>

namespace bf::net::layout {

// sockaddr_in: family (big endian u16, 2 for IPv4), port and address in network order, 8 zero bytes.
namespace sockaddr_in {
constexpr uint32_t family = 0;
constexpr uint32_t port = 2;
constexpr uint32_t address = 4;
constexpr uint32_t zero = 8;
constexpr uint32_t size = 16;
constexpr uint16_t af_inet = 2;
}  // namespace sockaddr_in

// fd_set of the Xbox Winsock: a count, then up to 64 socket handles (all big endian u32).
namespace fd_set {
constexpr uint32_t count = 0;
constexpr uint32_t handles = 4;
constexpr uint32_t capacity = 64;
constexpr uint32_t size = 4 + 4 * capacity;
}  // namespace fd_set

// WSABUF: length, then the guest pointer to the data.
namespace wsabuf {
constexpr uint32_t length = 0;
constexpr uint32_t pointer = 4;
constexpr uint32_t size = 8;
}  // namespace wsabuf

// WSAOVERLAPPED: status, bytes moved, offset (two words), event handle.
namespace overlapped {
constexpr uint32_t internal = 0;
constexpr uint32_t internal_high = 4;
constexpr uint32_t offset = 8;
constexpr uint32_t offset_high = 12;
constexpr uint32_t event = 0x10;
constexpr uint32_t size = 20;
}  // namespace overlapped

// XNADDR: the IPv4 address, the online address and port, the Ethernet address, the online id.
namespace xnaddr {
constexpr uint32_t ina = 0;
constexpr uint32_t ina_online = 4;
constexpr uint32_t port_online = 8;
constexpr uint32_t enet = 10;
constexpr uint32_t online = 16;
constexpr uint32_t size = 36;
}  // namespace xnaddr

// XNKID: the 8 byte key id of a session.
namespace xnkid {
constexpr uint32_t size = 8;
}  // namespace xnkid

// XNDNS: status, number of addresses, up to 8 IPv4 addresses.
namespace xndns {
constexpr uint32_t status = 0;
constexpr uint32_t count = 4;
constexpr uint32_t addresses = 8;
constexpr uint32_t size = 8 + 8 * 4;
}  // namespace xndns

// XNQOS: count, count pending, then XNQOSINFO entries of 24 bytes.
namespace xnqos {
constexpr uint32_t count = 0;
constexpr uint32_t count_pending = 4;
constexpr uint32_t info = 8;
constexpr uint32_t info_size = 24;
}  // namespace xnqos

// XONLINE_SERVICE_INFO: service id, IPv4 address (network order), port (big endian), reserved.
namespace service_info {
constexpr uint32_t id = 0;
constexpr uint32_t address = 4;
constexpr uint32_t port = 8;
constexpr uint32_t reserved = 10;
constexpr uint32_t size = 12;
}  // namespace service_info

// X_USER_SIGNIN_INFO: XUID (big endian u64), flags, sign in state, two unknown words, the name (16 chars).
namespace signin_info {
constexpr uint32_t xuid = 0;
constexpr uint32_t flags = 8;
constexpr uint32_t state = 12;
constexpr uint32_t unknown_10 = 16;
constexpr uint32_t unknown_14 = 20;
constexpr uint32_t name = 24;
constexpr uint32_t name_size = 16;
constexpr uint32_t size = 40;
}  // namespace signin_info

// X_WSADATA of ReXGlue's WSAStartup (`xam_net.cpp`): two big endian versions, the description (257 chars) and
// the system status (129 chars), two big endian counts, the vendor pointer (aligned to 4). ReXGlue copies 0x100
// bytes of the description and 0x80 of the status.
namespace wsadata {
constexpr uint32_t version = 0;
constexpr uint32_t version_high = 2;
constexpr uint32_t description = 4;
constexpr uint32_t description_copied = 0x100;
constexpr uint32_t system_status = 261;
constexpr uint32_t system_status_copied = 0x80;
constexpr uint32_t max_sockets = 390;
constexpr uint32_t max_udpdg = 392;
constexpr uint32_t vendor_info = 396;
constexpr uint32_t size = 400;
}  // namespace wsadata

// The guest's timeval of select: seconds and microseconds, big endian signed words.
namespace timeval {
constexpr uint32_t seconds = 0;
constexpr uint32_t micros = 4;
constexpr uint32_t size = 8;
}  // namespace timeval

// XNetStartupParams: 13 configuration bytes, the first one the size of the structure.
namespace startup_params {
constexpr uint32_t size = 13;
}  // namespace startup_params

// Where an import finds its arguments past the eighth register: the caller's frame, as Reborn reads
// WSARecvFrom's overlapped pointer and completion routine (`socket_overlapped.cpp`).
namespace stack_args {
constexpr uint32_t ninth = 0x54;
constexpr uint32_t tenth = 0x5C;
}  // namespace stack_args

}  // namespace bf::net::layout

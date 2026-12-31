// The settings and functions of Reborn's code that the net groups read (task T-0166).
//
// The net groups' answers already hold Reborn's change (docs/reborn-on-runtime.md, point 5), so Reborn's files
// that defined those imports are left out (port/reborn/src/compat_files.tsv). What they read from the rest of Reborn
// (the settings `server`, `bf_net_only_from_server` and `bf_online_host`, private_match.cpp's self hosted
// match, the achievements) comes in here, set by port/app/reborn_side/net_reborn.cpp, which is linked only
// with Reborn's code. The host test has no
// Reborn code: there the defaults below hold (a player's game, the filter on, no match hosted on this PC, no
// backend setting, no achievements).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bf::net::xam_user
{
struct Achievement;
}

namespace bf::app
{

struct RebornNet
{
    bool developer = false; // a developers' build (BF_DEV_TOOLS)
    // `server` on, or `bf_net_only_from_server` off.
    bool (*accept_all_senders)() = nullptr;
    // private_match.cpp: a match this PC hosts, reached through 127.0.0.1.
    bool (*self_hosted_send)(std::uint32_t &ip, std::uint16_t port) = nullptr;
    bool (*self_hosted_receive)(std::uint32_t &ip, std::uint16_t port) = nullptr;
    // diagnostics.cpp: a datagram was sent to this address and port (network order, as the guest gave them).
    void (*sent)(std::uint32_t ip, std::uint16_t port, int bytes) = nullptr;
    // game_menu.cpp's setting bf_online_host: the main backend (the XNet group's OnlineConfig).
    std::string (*online_host)() = nullptr;
    // The achievement manager of Reborn's layer: an unlock with its notification (ReXGlue's
    // KernelState::UnlockAchievement), for XGI 0x000B0008.
    void (*unlock_achievement)(std::uint32_t id) = nullptr;
    // The title's achievements with their unlock times, as ReXGlue's enumerator lists its store.
    void (*achievements)(std::vector<bf::net::xam_user::Achievement> &out) = nullptr;
    // The settings video_mode_width, video_mode_height and video_mode_refresh_rate (shared_settings.cpp).
    void (*video_mode)(std::uint32_t &width, std::uint32_t &height, float &refresh_rate) = nullptr;
    // The setting license_mask (shared_settings.cpp).
    std::uint32_t (*license_mask)() = nullptr;
    // The setting log_file: where this program's log is (bind_render_watch.cpp writes beside a server's).
    std::string (*log_file)() = nullptr;
};

RebornNet &reborn_net();

// Where a file of this name lies beside the program's log.
inline std::string beside_log(const char *name)
{
    const std::string log = reborn_net().log_file ? reborn_net().log_file() : std::string();
    const std::size_t folder = log.find_last_of("/\\");
    return (folder == std::string::npos ? std::string() : log.substr(0, folder + 1)) + name;
}

} // namespace bf::app

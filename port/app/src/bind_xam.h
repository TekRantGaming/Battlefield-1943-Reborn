// The XAM groups on the host (task T-0166, bind_xam.cpp).
#pragma once

#include <cstdint>
#include <string>

namespace bf::net::xam_user
{
struct Identity;
}

namespace bf::app
{

// The player of the XAM users group.
bf::net::xam_user::Identity &xam_identity();
// Gives the player another name and number (Reborn's SetPlayerIdentity). The name of before stays readable.
void set_xam_player(const std::string &name, std::uint32_t id);

// NtClose of an enumerator of the XAM groups (0xF3000000 to 0xF3FFFFFC, and the achievement enumerators at
// 0xF2800000 to 0xF2FFFFFC). False for any other handle.
bool close_xam_handle(std::uint32_t handle, std::uint32_t *status);

// A notice for every listener of the game that takes its kind (XNotifyGetNext). Any thread.
void broadcast_xam_notice(std::uint32_t id, std::uint32_t data);

} // namespace bf::app

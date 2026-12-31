// The net and audio groups the host owns (task T-0166).
#pragma once

#include <cstdint>

#include <bf/runtime/context.h>

namespace bf::net::sockets
{
class Sockets;
}

namespace bf::app
{

// The sockets group (T-0049), made at its first use. Its table is the one AppHost::sockets gives Reborn's layer.
bf::net::sockets::Sockets &sockets_group();

// Shuts the game's connections to its backend down when a switch to another backend waits for it (online_backend.h).
// On a guest thread: the game's calls of XNotifyGetNext, which come all the time.
void end_backend_connections(PPCContext &ctx, std::uint8_t *base);

} // namespace bf::app

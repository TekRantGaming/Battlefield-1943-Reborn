# Platform net (task T-0018)

Our PC code that answers the game's calls into the Xbox network stack and XAM in place of ReXGlue. The plan and its
design rules are in `docs/platform-net.md`. Nothing here is game code. `port/app/src/bind_sockets.cpp`, `bind_xnet.cpp`
and `bind_xam.cpp` bind the groups to the game's imports.

## Folders

- `common/`: the parts every group shares and that need neither the game nor the build. Each file names the
  Reborn 0.4.8 source it reproduces.
  - `guest.h`: big endian loads and stores on guest memory.
  - `layout.h`: offsets and sizes of the guest structures (sockaddr_in, fd_set, WSABUF, WSAOVERLAPPED,
    XNADDR, XNKID, XNDNS, XNQOS, XONLINE_SERVICE_INFO, X_USER_SIGNIN_INFO).
  - `wsa_error.h`: the Winsock codes and the two errno tables of Reborn.
  - `sockaddr.h`: guest IPv4 addresses as raw network order bytes, the loopback test, the unattended bind.
  - `ports.h`: the move of ports below 1024 on Linux.
  - `sender_filter.h`: packets only from where the game sent.
  - `wsa_wait.h`: the arguments and the result of WSAWaitForMultipleEvents.
  - `overlapped.h`: the guest side of WSARecvFrom and WSAGetOverlappedResult.
  - `secure_address.h`: XNetXnAddrToInAddr and XNetInAddrToXnAddr.
  - `online_answers.h`: the Xbox LIVE answers (XLive base messages, link, title address, connect status).
- `common/tests/`: host tests. `python -I port/platform/net/common/tests/run.py` builds them into
  `build/net_common_tests/` and runs them. On Linux (WSL) the same command uses g++.

The groups: `sockets/` (T-0049), `xnet/` (T-0050), `xam_user/` (T-0051) and `xam_system/` (T-0052).

## Handles

Socket handles are 0xF7800000 to 0xF7FFFFFC (`sockets/socket_table.h`), a block of the handle table in
`port/platform/core/README.md` ("The handle range"), which lists the block of every group. A net group
that gives handles of its own later takes a new block there.

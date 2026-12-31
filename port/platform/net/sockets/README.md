# Platform net: the sockets group (task T-0049)

Our PC code for the game's 31 socket and Winsock imports (`NetDll_` of `xam.xex`), in place of ReXGlue's
`src/xam/xam_net.cpp` and `src/xam/socket_object.cpp` (SDK 0.12) and of Reborn's `bf/src/socket_fixes.cpp`. Plan and
design rules: `docs/platform-net.md`. Nothing here is game code.

## Files

| File | What |
|---|---|
| `sockets.h`, `sockets.cpp` | The 31 entries on guest memory, the overlapped receive workers (one for each socket), the trace. No ReXGlue. |
| `socket_table.h`, `socket_table.cpp` | Host sockets by guest handle. |
| `host_net.h`, `host_net.cpp` | The host's sockets: the native type, close, ReXGlue's ioctl, the wait for a set of sockets, the host error as a Winsock code. |
| `tests/sockets_tests.cpp`, `tests/run.py` | Host tests without the game, on loopback sockets. |

The shared parts (guest structures, address bytes, ports, errors, the sender filter, the wait, the overlapped
writes) are in `../common/`.

Until 23 December 2026 the same entries could also be linked into Reborn's own build on ReXGlue, behind a switch
(`rexglue_binding.cpp`, `*.cmake`). That glue is gone (docs/r2d/sweep.md, "Old glue"). Where this page still speaks of a
switch, of the binding or of what goes to ReXGlue, it speaks of that build. In our program every switch is on.

## Socket handles

Our handles are 0xF7800000 to 0xF7FFFFFC, multiples of 4, never 0 and never 0xFFFFFFFF: the upper half of the block that
the timers were to have (`port/platform/core/README.md`, "The handle range").

Handles are given in rising order and wrap at the end, skipping live ones. A closed handle comes back only after
about two million other sockets, so a stale handle (a double close) gets WSAENOTSOCK. In ReXGlue the slot went
to the next kernel object of any kind (Reborn's run ded5). `NtClose` knows no socket handle.

## The entries

r3 is the caller id where ReXGlue's entry takes one (every entry but the WSA events, `WSAGetLastError`,
`WSASetLastError`, `__WSAFDIsSet` and `inet_addr`), then the Winsock arguments. Until 23 December 2026 most of them
answered as SDK 0.10 did, which Reborn 0.4.8 was built on. Now they answer as SDK 0.12 does, on which Reborn 0.4.8.12
runs (read beside `xam_net.cpp` and `socket_object.cpp`, entry by entry). What a failed call leaves as the last error is
always the host's own Winsock code, on Linux from `errno` by SDK 0.12's table, and WSAEINTR when the socket was closed
under the call. A handle that is no socket of ours is WSAENOTSOCK in every entry.

| Import | What it does |
|---|---|
| `WSAStartup` | Windows: the host's WSAStartup, its WSADATA copied (0x100 bytes of the description, 0x80 of the status). Linux: version, two empty strings, 100 and 1024. |
| `WSACleanup` | 0, nothing else. |
| `socket` | A host socket; VDP (254) is UDP. A stream socket sends at once, also small pieces (TCP_NODELAY). A family, type or protocol over 255: WSAEAFNOSUPPORT, WSAESOCKTNOSUPPORT, WSAEPROTONOSUPPORT. |
| `closesocket` | The handle is gone, a receive that waits is cancelled, a call of another thread on it ends. |
| `shutdown` | An i32 result (a 64 bit -1 in r3). |
| `ioctlsocket` | On Windows the host's with the guest's word as it is, on Linux FIONBIO by fcntl and FIONREAD big endian. |
| `setsockopt`, `getsockopt` | The console's 12 options with their host counterparts, each value one big endian word: SO_ACCEPTCONN, SO_REUSEADDR, SO_BROADCAST, SO_LINGER, SO_DONTLINGER, SO_EXCLUSIVEADDRUSE, SO_SNDBUF, SO_RCVBUF, SO_SNDTIMEO, SO_RCVTIMEO, SO_TYPE, TCP_NODELAY (always on). Any other: WSAENOPROTOOPT. 0x5801 and 0x5802 only clear a flag. |
| `getsockname` | The port as the guest knows it; the address is always 0.0.0.0. No port yet: WSAEINVAL. |
| `getpeername` | The host's answer, the Linux port move undone. |
| `bind` | Reborn's rules (`BF_LOOPBACK_ONLY`, the Linux port move) and its two log lines. An address of less than 16 bytes: WSAEFAULT. |
| `connect` | A connection that a non blocking socket has only begun is WSAEWOULDBLOCK. |
| `listen` | The host's. |
| `accept` | No address pointer: WSAEFAULT. The new socket blocks or not as its listener does. |
| `select` | i32 result. A handle that is no socket: WSAENOTSOCK. No socket at all: WSAEINVAL. Written back with the ready handles only. The timeout goes through ReXGlue's time scale. |
| `__WSAFDIsSet` | 1 when the handle is among the first (at most 64) entries. |
| `recv`, `recvfrom` | A datagram socket that was never bound: WSAEINVAL, also on Linux. `recvfrom` drops datagrams of senders the game never sent to. |
| `send`, `sendto` | `sendto`: a match this PC hosts goes through 127.0.0.1; the destination is noted. |
| `WSARecv` | ReXGlue's stub: a warning, r3 left as it was. |
| `WSARecvFrom` | The first buffer only. Data now: 0. Would block with an overlapped: the overlapped says WSA_IO_INCOMPLETE, its event is cleared, WSA_IO_PENDING, and the socket's worker completes it. |
| `WSAGetOverlappedResult` | 1 when done or not ours; 0 with WSA_IO_INCOMPLETE while pending. |
| `inet_addr` | The host's, in the guest's order; empty text 0, no pointer -1. |
| `WSAGetLastError`, `WSASetLastError` | The thread's last error. Set leaves r3 as it was. |
| `WSACreateEvent` | A manual reset event, not signaled. |
| `WSACloseEvent`, `WSASetEvent`, `WSAResetEvent` | 1, or 0 with the DOS error of the status. |
| `WSAWaitForMultipleEvents` | Wait type "any" unless wait_all, timeout as relative ticks, the kernel's status as the result. |

What the game does with these errors (its own code, sub_82495B88): WSAEWOULDBLOCK and WSA_IO_PENDING are "not yet",
WSAEINVAL of a bind is "bound already, go on" (sub_82496710), WSAENOTCONN, WSAECONNREFUSED, WSAECONNRESET and the two
"unreachable" have a meaning each, and any other is a failure. With SDK 0.10's 31 for all of them a second connect of a
socket and a connect that waits (sub_8280A900) failed at once.

Where ours differs from SDK 0.12, on purpose:

- A receive that waits reads past WSAECONNRESET (on Windows the sign that an earlier datagram found no listener), as
  Reborn 0.4.8 had it. SDK 0.12 hands it to the game, whose receive then stands until the game asks for the next one.
- The host's sockets block or not as the guest's do. SDK 0.12 makes every host socket non blocking and waits itself.
  What the guest gets is the same; a wait of ours is not ended by a kernel APC.
- On Windows `select` is Winsock's; SDK 0.12 asks WSAPoll. On Linux both use poll with the same rules: a connection
  that failed is an exception, as Winsock has it.
- `accept` writes no more of the address than the room that the guest names.
- `WSAWaitForMultipleEvents` of an alertable caller that is alerted returns -1 with an error (Reborn's), not
  WSA_WAIT_IO_COMPLETION.
- `select` reads at most 64 handles of a set. A null address in `bind` or `connect` goes to the host as null (an error)
  instead of being read.

## The kernel side

`Platform` in `sockets.h` is what the entries need of the kernel: the last error, the WSA events, the wait and the worker's
event. `port/app/src/bind_sockets.cpp` gives it: the last error is the word at +0x160 of the guest thread's block, which r13's
processor control region names at +0x100, and the events and waits are the sync group's (`NtCreateEvent`, `NtClose`,
`NtSetEvent`, `NtClearEvent`, `NtWaitForMultipleObjectsEx`).

## Trace

- `BF_NET_SOCKETS_TRACE=1`: one line for every call of every entry: the caller, r3 to r10 in, r3 out, the last
  error. Every call, not only the first 30 as Reborn's `net_trace.cpp` did.
- `BF_NET_TRACE=1`: Reborn's own lines of the data calls (sendto, recvfrom, recv, send, WSARecvFrom), with
  `BF_NET_DUMP=1` for whole datagrams. `run_dedicated_test.ps1` sets it.
- Always: a line at the 1st, 10th, 100th and so on call of each entry, "answered by our entry (T-0049)".
- Developer builds: `BF_DEV_SENDS=1`, Reborn's count of sends per address every 5 s.

## Tests

`python -I port/platform/net/sockets/tests/run.py` (Windows, llvm mingw clang) and
`python3 -I port/platform/net/sockets/tests/run.py` in WSL `Ubuntu-24.04` (g++ 13). The entries on a 1 MB guest
buffer with a test `Platform`, against loopback UDP and TCP sockets: the table, every error path, UDP and VDP
send and receive, the sender filter, MSG_PEEK of a dropped datagram, the options, the Linux port move, the
unattended bind, a self hosted match, overlapped receives (now, pending, the first buffer only), the workers of
two sockets and the cancel at close, the waits, TCP connect (also one that is refused),
accept, select, send, recv and shutdown, a receive that another thread's close ends, and the trace.
On 23 December 2026: 231 checks on Windows, 232 on Linux, 0 failed.

## SDK 0.12 of Reborn 0.4.8.7 (task T-0246)

The base is Reborn 0.4.8.7 (DECISIONS.md, 3 Dec 2026). Its `socket_overlapped.cpp` and `socket_fixes.cpp` are out
of the build: SDK 0.12's `xam/xam_net.cpp` and `xam/socket_object.cpp` answer the imports, with Reborn's filter on
`rex::xam::SetNetHooks`. Rows of docs/move-0487.md section 4, checked against those files (read, VERIFIED):

| Row | SDK 0.12 | Ours |
|---|---|---|
| K01 | Reborn 0.4.8.7 leaves out v0.12.0's move of a bind below 1024 to 10000 up; Linux moves it 30000 up | the same (`../common/ports.cpp`, 30000 on Linux only) |
| K02 | Linux: `ioctlsocket(FIONREAD)` with Winsock's 0x4004667F, the count big endian | the same (`host_net.cpp`) |
| K03 | overlapped receives and the close in the SDK | below |
| K16 | one receive worker for each socket (`ReceiveWorker`), made at its first receive that waits | the same since T-0246 (Reborn 0.4.8 had one worker for all sockets) |

What T-0246 changed to follow SDK 0.12, each with its host test:

- One worker thread for each socket with a receive that waited (`Sockets::receive_threads`). The close of the
  socket ends it. Before, one worker selected on every socket and saw a receive of another socket only at its next
  20 ms timeout.
- `closesocket` ends the socket's pending receive as SDK 0.12's `CancelReceive`: WSAECANCELLED (0x2777) in the
  overlapped, 0 bytes, the event set. The worker ends before the host socket closes.
- A PC that gives no more threads: the receive that would wait is refused with WSAENOBUFS, in the overlapped too, with a line in
  the log. Until 25 December 2026 the program ended there.
- `WSAGetOverlappedResult` of an overlapped we do not hold: 0 with the overlapped's status as the error when the
  status is not 0 (so the cancelled receive reads as WSAECANCELLED). A status of 0 gives 1, as before.
- `WSARecvFrom` that waits writes WSA_IO_INCOMPLETE and 0 bytes into the overlapped and clears its event first.
- `WSARecvFrom` receives into the first buffer only; the count is not read.

Left as before, with the reason:

- A second receive on a socket that has one pending: SDK 0.12 refuses it (WSAEWOULDBLOCK), ours holds both. The
  game's DirtySock thread posts the next receive only after the last completed (GUESS from the SDK's comment on
  `ReceiveWorker`), so it does not reach this.
- `WSAGetOverlappedResult` with wait on a receive we hold polls every 5 ms (Reborn 0.4.8); SDK 0.12 waits on the
  overlapped's event. The result is the same; only the wake up differs by up to 5 ms.
## In the game

See `swarm/reports/T-0049.md` for the runs of the T-0001 scenario `two_clients`.

# The Project-Official Servers

The Project-Official Servers are TekRantGaming's: the main backend everyone logs in to, and the servers in the Official list
of the game's server browser. They run on a hosted Windows Server from a private build of the same
[server package](SERVER.md) that everyone can download, with the same manager; what makes a server official is a key
that only the official machine holds, which is never in a download.

## What runs

- **The main backend**: login, the list of every server (official and community), stats. Players' games find it
  through one setting, `bf_online_host`, which the release packages carry.
- **Thirteen servers** in EU Central, 24 players each: eight with Wake Island, Guadalcanal and Iwo Jima in turn, one
  each for Wake Island, Guadalcanal and Iwo Jima around the clock, Air Superiority on Coral Sea, and an experimental
  60 Hz test server with all four maps in turn.

## Versions

The main backend lets in only players on the newest release: it reads this repository's latest release every few
minutes. An older game gets a pop-up with **Update now** (0.4.0 and newer), or one line in its server list telling
the player to restart the game, which updates itself at the start (0.2.0 to 0.3.0).

The Project-Official Servers are updated by hand, on the owner's word, when a release changes what a server runs.

## Messages and promoted servers

The owner can send a message to every official server or to every server on the main backend, and can show chosen
community servers on the Reborn tab, marked TRUSTED COMMUNITY SERVER: [NETWORK-BROADCASTS-AND-PROMOTED-SERVERS.md](NETWORK-BROADCASTS-AND-PROMOTED-SERVERS.md).

## Pinned servers

For an event or a community night the owner can pin any listed server, official or community, to the very top of every
game's server browser, in a Pinned group of its own with a line the players see (TekRantGaming, 18 Dec 2026; games
from 0.4.8.12). On the machine that runs the main backend:

    manager.py pinned --all                                   the pins, and every server with its game number
    manager.py pin "Wake Night" --note "Community night tonight, 8 pm UK" --hours 3
    manager.py pin 214 --until "2026-12-24 22:00"             by game number, to a UTC time
    manager.py pin "Wake Night" --hours 0                     until unpinned
    manager.py unpin "Wake Night"   |   manager.py unpin all

A pin ends by itself at its time (24 hours when none is given); pinning the same server again replaces its pin. The
backend knows the server by its host key and port (an official server by its address and port), not by its name, so a
copied name is never pinned. A pinned server still has to pass the build check, and in the game the player's filters:
the pin only lifts it to the top. Every game shows a change within a few seconds. The list is
`data/pinned_servers.json` (plasma.py `--pinned-file`, which the manager passes); `tools/test_pinned.py` tests it all
on loopback.

## Ports

TCP 18241, 18246 and 18250 (the main backend), and one UDP port for each server, 18300 and on.

MAPS AND MODES

A server plays its maps in their order and can mix the modes. On the page you tick them. In server.json they are:

  wake, guadalcanal, iwo                     Conquest
  coral                                      Coral Sea, Air Superiority
  wake-ctf, guadalcanal-ctf, iwo-ctf         Capture the Flag
  wake-air, guadalcanal-air, iwo-air         Air Superiority over the islands
  large                                      Large Conquest: one huge map, 64 players
  arran                                      Conquest on the Isle of Arran, a map of its own
  arran-large                                Large Conquest on the Isle of Arran, 64 players
  wake-rush, guadalcanal-rush, iwo-rush      Rush, 32 players
  sea-rush                                   Rush on the Gilbert Islands, a sea map of its own
  arran-rush                                 Rush on the Isle of Arran

Classic is the original game's daytime. Reborn Operations has night, dawn and weather, on the same maps and modes.
The server makes the maps of Large Conquest, of Rush, of the Isle of Arran and of Air Superiority over the islands from
your own game files, at its first round there. The players' games do the same. Nobody has to download a map.

Rush: one side attacks the bases of the other. Each map is two rounds, and the players change sides between them.
The pause between the two is always 15 seconds. "round_end_delay" is for the next map.
The attackers have 75 tickets, full again after each base. "rush_tickets" sets another number. A server with Rush has
32 places. With Large Conquest beside it, it has 64, and the attackers have 150 tickets. Every player needs version
0.4.9.2 or newer. The Isle of Arran needs it in every mode.

Bots play every mode. They come when a player is on the server, at the earliest 75 seconds after its start. They leave
their places as more players join.

A time limit ends a round for the team that is ahead. When both are equal, it goes on until the next ticket or flag.
In Rush the defenders win when the time is up. An armed M-COM Station is still decided, and a base that falls then
gives the attackers two more minutes for the next one.

An admin can skip the map: F9 in the game, then the button with the next map's name, twice. Everybody goes on to the
next map. In Rush a skip leaves both rounds of the map. Put your player ID into "admins" for that. The game shows it on
the F9 panel.

SETTINGS

The page has nearly everything. You can also write server.json yourself. Stop the manager first, change the file, look
at it with the command "check", and start the manager again. Comments are allowed.

The folder "examples" has settings for each mode. Copy one, name it server.json, and put it where server.json is:

  conquest.json, capture-the-flag.json, air-superiority.json, large-conquest.json, every-mode.json,
  reborn-operations.json, two-servers.json, rush.json
  all-settings.json                          every setting with what it does and what it can be

A wrong setting does not stop the servers. The page and "check" say what is wrong and what is used instead. A file that
cannot be read stops the manager. It names the line, and your file stays as it is.

PORTS

  UDP 18300, 18301 and so on                 one for each server. Open them in the firewall, and forward them in the
                                             router. At home tick "Open the ports on my router
                                             automatically" on the page
  TCP 18280                                  the page, on this machine alone unless you open it to others
  TCP 18241, 18246 and 18250                 only with LAN only: the players sign in at your machine then
  TCP 18290                                  the public stats page, when you turn it on

WHAT A SERVER NEEDS

One fast processor core for each busy server. More cores do not make one server faster.
Memory: 2 GB for one server and 1 GB more for each other one.
Upload: about 11 kB a second for each player, so 6 Mbit a second for 64. "update_rate": 10 halves it.

UPDATES

New releases install themselves. The players are told before. Your server.json, the game, bans and stats stay.
Players with a newer game than the server cannot join until the server has it too, so leave this on.

From 0.4.8.14: the manager updates itself, or unpack this package over the old folder. Every setting is kept. A server
that played Capture the Flag on Guadalcanal keeps it: its map is called guadalcanal-ctf now.

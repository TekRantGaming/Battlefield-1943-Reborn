MAPS AND MODES

A server plays its maps in their order and can mix the modes. On the page you tick them. In server.json they are:

  wake, guadalcanal, iwo                     Conquest
  coral                                      Coral Sea, Air Superiority
  wake-ctf, guadalcanal-ctf, iwo-ctf         Capture the Flag
  wake-air, guadalcanal-air, iwo-air         Air Superiority over the islands
  large                                      Large Conquest: one huge map, 64 players

Classic is the original game's daytime. Reborn Operations has night, dawn and weather, on the same maps and modes.
The server makes the maps of Large Conquest and of Air Superiority over the islands from your own game files, at its
first round there. The players' games do the same. Nobody has to download a map.

Bots play every mode. They come when a player is on the server, at the earliest 75 seconds after its start. They leave
their places as more players join.

A time limit ends a round for the team that is ahead. When both are equal, it goes on until the next ticket or flag.

An admin can skip the map: F9 in the game, then the button with the next map's name, twice. Everybody goes on to the
next map. Put your player ID into "admins" for that. The game shows it on the F9 panel.

SETTINGS

The page has nearly everything. You can also write server.json yourself. Stop the manager first, change the file, look
at it with the command "check", and start the manager again. Comments are allowed.

The folder "examples" has settings for each mode. Copy one, name it server.json, and put it where server.json is:

  conquest.json, capture-the-flag.json, air-superiority.json, large-conquest.json, every-mode.json,
  reborn-operations.json, two-servers.json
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

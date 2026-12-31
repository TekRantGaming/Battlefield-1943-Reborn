Battlefield 1943 Reborn Server {version} for Windows
github.com/TekRantGaming/Battlefield-1943-Reborn

A fan project: not made, endorsed or supported by Electronic Arts or DICE. No game files are included.

You run your own Battlefield 1943 servers with it. Players find them in the game's server browser under Community.
You need your own Battlefield 1943 (Xbox 360) package, installed once. Nothing else is to be installed.

START

1. Unpack this zip into a folder of its own, for example D:\BF1943 Server.
2. Open "BF1943 Server.bat". The server manager opens in your browser (http://127.0.0.1:18280/).
3. Game files: install the game from your package.
4. Servers: give your server a name, tick its maps and modes, and press Start all.
5. Network: pick your region. Players see it with its flag.

The manager goes on in the background and starts a server again if it stops.

  "Stop servers.bat"                 ends it all
  "Start servers (no window).bat"    is for a PC that starts its servers by itself
  "Open firewall ports.bat"          opens the ports in the Windows firewall. Run it once on a rented machine

Your settings are in server.json, in this folder. The game, the logs, bans and stats are here too.

COMMANDS

Open a command window in this folder. MANAGER stands for   python\python.exe server\manager.py

  MANAGER status                     what runs
  MANAGER check                      reads server.json and says what is wrong in it
  MANAGER settings                   prints every setting with what it can be
  MANAGER start, stop, restart, quit
  MANAGER --help                     all the others


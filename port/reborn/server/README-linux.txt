Battlefield 1943 Reborn Server {version} for Linux
github.com/TekRantGaming/Battlefield-1943-Reborn

A fan project: not made, endorsed or supported by Electronic Arts or DICE. No game files are included.

You run your own Battlefield 1943 servers with it. Players find them in the game's server browser under Community.
You need your own Battlefield 1943 (Xbox 360) package, installed once, and a 64 bit Linux with glibc 2.35 or newer
(Ubuntu 22.04, Debian 12, Linux Mint 21 and what came after them). The archive also needs Python 3.9 or newer.
The AppImage brings its own.

START

  ./bf1943-server                    the server manager. It opens its page in your browser (http://127.0.0.1:18280/)
  ./bf1943-server install <file>     the game files from your package, or use Game files on the page
  ./bf1943-server start              every server

On a machine without a desktop:

  ./bf1943-server run --no-browser   the manager in this window. Its page through an SSH tunnel:
                                     ssh -L 18280:127.0.0.1:18280 you@server
                                     then open http://127.0.0.1:18280/ on your own PC and sign in with the code that
                                     "./bf1943-server code" prints on the server

Your settings are in server.json, in this folder. The game, the logs, bans and stats are here too. Another folder for
them: set BF_SERVER_DATA=/path before the command.

THE APPIMAGE

  chmod +x BF1943-Reborn-Server-{version}-x86_64.AppImage
  ./BF1943-Reborn-Server-{version}-x86_64.AppImage run --no-browser

It knows the same commands. Its data is in the folder bf1943-server beside it. New releases go into that folder too.

A SERVICE

bf1943-reborn-server.service in this folder starts the manager with the machine. The file says how to install it.

COMMANDS

  ./bf1943-server status             what runs
  ./bf1943-server check              reads server.json and says what is wrong in it
  ./bf1943-server settings           prints every setting with what it can be
  ./bf1943-server start, stop, restart, quit
  ./bf1943-server --help             all the others


# Hosting a server

The server download runs Battlefield 1943 dedicated servers on a Windows PC, with no window and no graphics card
needed once they are set up. Your servers show in every player's in game server browser under Community, each with
its name, its map, its players, its region and its tick rate.

The same server runs on Linux (`BF1943-Reborn-Server-<version>-linux.tar.gz` or the server AppImage) and, from
0.4.8.12, in Docker (`BF1943-Reborn-Server-<version>-docker.tar.gz`, see [DOCKER.md](DOCKER.md)).

- **The server** (`bin\bf1943.exe --server`): the game itself running as a dedicated server, playing your maps in
  turn. When a round ends, the next map loads after the end of round screen, and the players stay.
- **Its host** (`server\gmhost.py`): links the players to the server, keeps it listed and passes on voice and text
  chat.
- **The server manager** (`server\manager.py`): a page in your browser. It installs the game, runs any number of
  servers and starts one again if it stops, sends messages to the players, and installs new releases.
- **The main backend** (`server\plasma.py`, the Project-Official Servers only): where every player logs in and finds the
  servers. Everyone else's servers register with the official one.

## What you need

The system requirements for one server, minimum (a Classic server, 24 players, no bots) and recommended (a Reborn
Operations server, 32 players, with bots), are in [SYSTEM-REQUIREMENTS.md](SYSTEM-REQUIREMENTS.md#servers): 4 cores,
2 GB of memory and 3 Mbit/s of upload at least; 6 cores or more, 4 GB and 5 Mbit/s recommended.

- Windows 10, 11 or Windows Server, 64 bit. Nothing else to install: the download brings its own Python.
- Your own copy of Battlefield 1943 for Xbox 360: its package file (the single file in `5841097E\000D0000` on your
  console's storage). It is installed once.
- Upload: a server sends each player about 11 kB/s (20 updates a second, from 0.4.8.6), so a full 64 player server
  needs about 6 Mbit/s of upload (32 players: about 3). If your connection's upload is short, set `"update_rate": 10`
  in `server.json` (the game's own rate, about half the traffic; the other players' movement is less smooth).
- Processor: each bot costs about what a player does, and servers full of bots need the most (see the requirements
  above). A server whose processor cannot keep its tick rate with its bots gives some up by itself (from 0.4.8.6):
  when a tick takes over 85% of its time on average, bots leave at their next death, 4 at a time, and come back when
  there is room again; the log says when (`BF bots: the tick's work ... bots at most now`). The game flag
  `--bf_bots_tick_budget=0` (BF_SERVER_GAME_ARGS) turns this off.

## Busy servers: joins, rejoins and restarts (from 0.4.8.9)

The game holds at most 64 players and bots together, whatever the server's size. These keep a busy server up:

- **A player joining a full server takes a bot's place at once**, even a bot that is still alive (log:
  `BF bots: ... leaves at once: a player joins a full player list`). With no bot left to give up its place, the
  player is told the server is full instead of the server crashing (`BF server: a connection refused as full`).
- **Bots wait 75 seconds after the server starts**, so players coming back after a restart get in first and the bots
  fill what is left. `--bf_bots_start_grace=<seconds>` changes it (0: at once).
- **A player who leaves and joins again within 30 seconds** keeps their stats record safely. Before, the server could
  free that record twice and crash minutes later (`BF game fix: a leaving player's stats record kept`).
- **A server whose crash guards had to step in restarts at the end of the round** (at once when nobody is on), so a
  crash does not drop everyone in the middle of a round. The log says why (`BF server: ending the process ...`).
  On Windows, a server that has read the null page over 256 times counts as damaged too
  (`--bf_server_damaged_null_reads=<n>`, 0 to leave it out). `--bf_server_restart_when_damaged=false` turns it off.
- **A bot that leaves while alive** gets out of its vehicle and gives up its soldier the way the game's own AI does,
  before it goes.

## Set it up

1. Unzip `BF1943-Reborn-Server-<version>-windows.zip` anywhere you can write to.
2. Open **BF1943 Server.bat**: the server manager opens in your browser (`http://127.0.0.1:18280/`).
3. **Game files**: install the game from your package. It is unpacked into `game`, once.
4. **Servers**: each has its own name, description, maps (played in that order), players and port. **Start all**.
5. **Network**: pick your region; players see it with its flag. Leave **Open the ports** on behind a home router.
   **LAN only** keeps your servers off the main list: players then join with Direct connect, by this PC's address.
6. **Messages**: tell everyone on a server about an update, a restart or maintenance, with a countdown, or type your
   own. Your players also see the rare message the Reborn team sends to every server (from v0.4.7 on).

The Reborn team can also show a community server on the **Reborn** tab, marked TRUSTED COMMUNITY SERVER
([how it works](NETWORK-BROADCASTS-AND-PROMOTED-SERVERS.md)); there is nothing to do for it on your side.

The manager keeps running in the background, with no window, and starts a server again if it stops. **Stop
servers.bat** ends everything. **Start servers (no window).bat** starts them with the saved settings, for a PC that
starts its servers by itself. The page answers only on the PC itself, unless you set a password for it and allow
other machines. On the PC itself it opens as it is. Through an SSH tunnel with no password set, sign in with the code
that `manager.py code` (Linux: `bf1943-server code`) prints on the server.

## Classic, Reborn Operations or Christmas Event

Each server is one of three kinds, the **Kind of server** choice in its settings (0.4.8.6; Christmas Event since
0.4.8.11):

- **Classic**: the original game as it was in 2009. Its world is locked: no day and night, no weather system, the
  original sky and afternoon, and admins can't change it with F9. That is what players pick a Classic server for.
- **Reborn Operations**: the Reborn experience, yours to set up (since 0.4.8.9). Its **World** choice:
  - **Reborn Operations rounds**: our rounds, below. You can still set the cloud height, wind and cloud change rate,
    which stay for every round (450 m, 30% and 33% as we set them up; **Back to the Reborn Operations values** puts
    them back).
  - **Your own world**: every setting under [Time of day and weather](#time-of-day-and-weather) is yours: day and night
    or a fixed hour, storms, light weather or none, the original game's sky (Weather off), fog, clouds and wind. The
    browser lists it under Reborn Operations. (Before 0.4.8.9 this was Classic's **Customise the world**.)
  - **Since 0.4.9** every mode can stand in a server's rotation, Capture the Flag on Wake Island, Guadalcanal and Iwo
    Jima too, and bots play for the flags. The next point is how it was in 0.4.8.11.
  - **Capture the Flag on Guadalcanal (early access, 0.4.8.11)**: tick it and Guadalcanal rounds play Capture the
    Flag instead of Conquest: 15 minutes, or the first team to 3 captures; equal captures at the end is a draw. Your
    other maps play as before. **It is in early access**: only on Reborn Operations servers, only on Guadalcanal for
    now, only on Windows servers (the Linux server package doesn't have it yet), and planned to be a full feature soon. **Bots don't play it properly yet**, so it is best with players. With
    Guadalcanal not in your maps it does nothing.
- **Christmas Event** (0.4.8.11): the same Christmas event as our official event server, on your own maps, in their
  order. A permanent option: the official event runs until 31 December 2026, and community servers can run it for
  as long as they like after that.
  - **Wake Island**: Wake Island Frozen, with the boss fight and its Christmas light show.
  - **Coral Sea**: Santa's Air Raid, a 10 minute points race in the air, at dawn.
  - **Iwo Jima**: Present Run.
  - **Guadalcanal**: Conquest with the Christmas look.

  Players see the snow, the lights, the trees and the Christmas look and hear the event's music; the browser lists the
  server under the **Christmas Event** card, not under Reborn Operations. The time of day and the weather are the
  event's own. The event's files are in the package (`server/event`: the boss fight's music and the light show's);
  a community server streams only those, never other music. The browser lists a community server as running the
  event only when its files pass the main backend's build check, as every listed server must.

Reborn Operations rounds are played as **Night Ops** (18:30, a storm building as the tickets fall), **Daybreak**
(06:10, just after sunrise, the same storm) and **Daytime (Classic)** (the original game's daytime look and sky, as on a Classic server, no storm). Each round's map and time are dealt by
  the server: a shuffled deck where every map is played at night and at dawn once before any repeats, never the same
  map twice in a row and never more than two nights or two dawns in a row. A round nobody played goes back into the
  deck. The time changes while the next map loads, so every player's game loads into the new round's light. Players
  are told the round and the next one in the chat 15 seconds into each round, and the browser shows them both.
  - **Night Ops rounds**, **Daybreak rounds** and **Daytime (Classic) rounds** (off for a new server): tick the times you want,
    one at least.
  - **Rotation**: Shuffled (the deck above), the times in turn (the maps shuffled), or **In order**: the rounds you
    list, each a map and its time, a map more than once if you like (say Wake Island at night, Iwo Jima in Daytime (Classic),
    then Wake Island in Daytime (Classic)). With no rounds listed, the maps are played in their order with the times in turn.
  - **Coral Sea in its rounds**: off by default, as Coral Sea is air only and bots sit it out. A server never starts
    on it then.

A server set up as Night Ops or Daybreak before 0.4.8.6 is a Reborn Operations server of that time only: nothing to
change. In the browser, players choose **Classic** or **Reborn Operations** before the list; on the **Reborn** tab
the Reborn team's own servers are listed first, then the trusted community servers under their own line. A trusted
community server keeps its mark on Classic as the original game and on Reborn Operations however you set it up.

The deck is kept in the server's `user\rotation_deck.txt`, so a restart carries on with it; each round's pair is in
`user\rotation_event.txt` (server cvars `bf_rotation_times`, `bf_rotation_style`, `bf_rotation_skip`,
`bf_rotation_unplayed_back`; `gmhost.py --event reborn_ops --times --event-file`).

## Time of day and weather

Each server keeps its own clock and weather, and every player on it sees the same. All of these are yours on a
Reborn Operations server with **Your own world**; with its rounds, the cloud change rate, wind and cloud height are
(each round sets the rest); a Classic server keeps the original game's. In a server's settings:

- **Day and night**: the light, the shadows and the sky follow the server's clock. Off, it is the game's own afternoon.
- **Weather** (D254): the weather system and volumetric clouds, with the rain, fog and storms below. Off (a new
  server's default), players see the game's own sky, by day and at night (graded for the hour), and the world has no
  rain or fog. Night Ops and Daybreak rounds always have it. A server saved before this switch has it on if its weather or
  fog was set over 0.
- **Time of day at the start**, and **A day lasts** (minutes for a whole day and night; 0 keeps the time still).
- **Cloud cover**, **Cloud change rate** (how fast clouds form and dissolve) and **Weather** (0 fair to 100 a storm:
  more and denser cloud; from about half, mist and far rain shafts; a little higher, rain; from about two thirds,
  lightning in the clouds).
- **Distance fog** (a haze that hides what is far; at 100 the sight is about a kilometre) and **Ground fog** (a low
  layer over the sea and the shore). Both show with either sky.
- **Wind** (0 calm to 100 a gale): how far the rain leans.
- **Cloud height** (100 to 1500 metres over the sea): where the clouds begin. Low, the planes fly through them and
  can hide in them.
- **Admin player IDs**: players who may change all of the above while the server runs, with **F9** in the game. A
  player who presses F9 in a match without the right is shown their ID to send you.

A match hosted from the game (Custom match) has the same settings under **Weather and time**, and its host is its admin.

## Custom match: game mode, maps, tickets, match time and the storm

A match hosted from the game (**Custom match**) also has:

- **Game mode**: Conquest (Wake Island, Guadalcanal, Iwo Jima), Air Superiority (Coral Sea) or All modes. Each map
  has one mode in the game, so the mode chooses the maps you can pick.
- **Map rotation**: a list of its own. Switch it on and pick the maps one by one, or **Rotate all maps** (every map of
  the mode). The match then plays them in turn, the next one after each round. Off, it plays the one map.
- **Tickets**: each team's tickets at a round's start (the map's own is 130, Coral Sea 100).
- **Match time**: how long a round lasts. When it is up, the team with fewer tickets loses; with both level, the next
  ticket lost decides. Players see the time left above the ticket bars while the HUD is up. Off, a round ends only
  when a team has no tickets left.
- **Dynamic storm** (under Weather and time): the weather builds from its setting to a full storm over each round and
  eases again (over the match time, or half an hour without one); the wind goes with it unless set apart. The admin
  panel (**F9**) shows the weather as it moves and can switch the storm.

A dedicated server takes the same as `--bf_match_tickets=<n>`, `--bf_match_time_limit=<minutes>` and
`--bf_world_dynamic_storm=true` on its command line; the server package's own host (`gmhost.py`) does not pass them
yet.

## Squads (from 0.4.8.10)

Players choose their squads as in Bad Company 2: join one, start one, ask to join a private one or invite a player,
and the leader can make the squad private, remove a member (kept out for 2 minutes) or hand over the lead. The server
decides every move; a game only asks. The whole design is in [SQUADS.md](SQUADS.md).

- On by default (`bf_squads`). The server manager passes the server and its host the files they talk through:
  `--bf_squad_inbox` and `--bf_squad_events` to the server, `--squad-inbox` and `--squad-events` to `gmhost.py`
  (a folder `squads` and a file `squads.txt` in the server's own folder).
- A server set up by hand, without the manager, needs the same four options, or its players get only the game's own
  Find an open squad and Leave squad.
- A server whose host is older than 0.4.8.10 sends no squad state, so newer players' squad pages fall back to the
  game's own two commands. Older players on a newer server see the game's squads as before, and can still join a
  private squad through the game's own squad menu (only the new pages' requests are checked).
- The manager and `gmhost.py` must be updated together: a new manager starts an older `gmhost.py` with
  `--squad-inbox`, which it does not know, and the host stops at once.

## Events: Christmas (official servers from 0.4.8.10, every server from 0.4.8.11)

The Christmas event (snowy dusk, snow, trees, snowmen, tinsel) is turned on and off by the server, never by players'
own clocks. On a community server, choose **Christmas Event** as the kind of server (above): the manager writes the
events file (`server_events.json` in the server's log folder) and starts the host with it. By hand: write
`{"christmas": true}` to `events.json` next to the server's broadcast file (or the file `gmhost.py --events-file`
names); `false`, or no file, turns it off. The host reads it every 2 s and tells every player in the match. Games
take it from official Reborn servers, and since 0.4.8.11 from community servers the main backend lists as running
the event (joined from the browser, Quick Play or Direct Connect through the main backend; never a LAN match).
Details: [CHRISTMAS-EVENT.md](CHRISTMAS-EVENT.md).

## Dashboard

The manager's Dashboard tab shows your servers live and over the last 90 days: who is playing and their ping, the map,
the round's tickets, the tick rate each server really holds, players over 6 hours, a day and a week, the busiest
hours, the maps played, a playtime leaderboard with kills and deaths, recent joins and leaves, this machine's CPU and
memory, and alerts when something needs you.

The **Community page** tab makes a website of it for your players, on its own port (TCP 18290 by default): your
server's name, description, rules, logo, theme and accent colour, links to the game's download, the Reborn Discord and
your own Discord or website, how to join (each server's address with a Copy button, or your own instructions), and the
numbers you choose to show. It shows player names if you want, never player ids or addresses. Want it your own way?
Add your own CSS to restyle it, or build your own site in the `community_site` folder (the tab makes a starter for you),
reading the live numbers from `/stats.json`. More in [DASHBOARD.md](DASHBOARD.md).

## Moderation

The manager's Moderation page lists the players on your servers, with Kick, Ban and Mute:

- **Kick** removes a player now. They can join again in 5 minutes.
- **Ban** keeps a player out, for 1 hour, 1 day, 7 days, 30 days or for good. It holds their player id, their account
  if they have one and, for up to 30 days, their address.
- **Mute** keeps a player in the match, but their voice and text chat reach nobody.

Your reason is shown to the player. Your bans hold on your servers only, all of them or the one you pick. Find a
player lets you ban someone who has already left. The page keeps a moderation log for 90 days. From the command line:
`manager.py players`, `kick`, `ban`, `mute`, `unban`, `bans`, `modlog` and `lookup`. Players banned on the Reborn
network are refused by the main backend before they reach your servers; your log shows that, and nothing more. More in
[MODERATION.md](MODERATION.md).

## Updates

Players' games are always on the newest release (the main backend lets no older one in), so keep your servers on it
too. The manager looks for a new release by itself, tells the players on your servers with a countdown, installs it
and starts the servers again. Your `server.json`, your game files and your logs stay.

Until a server has updated, players on the new release cannot join it (from 0.4.8.6): the server browser marks it
**NEEDS UPDATE**, Quick Play passes it by, and a player who picks it is told it has not updated yet and pointed to the
official Reborn servers. It can be joined again as soon as it runs the new release.

## Ports

| Port | For | Who needs it open |
|---|---|---|
| UDP 18300, 18301 and on (one for each server) | the servers (players join here) | every host |
| TCP 18241, 18246, 18250 | the main backend (login, games, server list) | the Project-Official Servers only |

Behind a home router the manager asks the router to open the servers' ports itself (UPnP). If the router does not
allow it, the page says which ports to open by hand. On a hosted server, run **Open firewall ports.bat** once, and
open the same ports in your host's own firewall.

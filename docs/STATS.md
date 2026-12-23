# Stats, progression, leaderboards and achievements

Rebuilt for 0.4.8.13 (TekRantGaming, 21 Dec 2026). The original game's own ranks, medals and medallions run on our servers
again and show on screen during play. The backend keeps every player's career, in two separate sets: **Classic** and
**Reborn**. Records of the original game (battlefield.rip) can be claimed into Classic.

## TekRantGaming's decisions

| Subject | Decision |
|---|---|
| Reset at the release | Achievements stay. Everything else starts at zero |
| Classic and Reborn | An untouched Classic server counts for Classic, any other for Reborn (community vote) |
| Which servers count | All: official, community, private, LAN and Custom Match (22 Dec 2026: "Players playing on any server must have their stats recorded. As long as that server is connected to our backend") |
| Offline play | Recorded on the PC that hosts the match, added when it is online again. A match whose stats go nowhere says so on screen |
| Points | The original's on both (a kill gives 10) |
| Bots | Kills of bots give everything a kill gives: points, rank, stamps, postcards (22 Dec 2026). Players killed and bots killed are two separate numbers |
| Protected names | Permanent. Needed to keep stats and to claim old ones |
| Old records | Classic only. First come, first served, one PS3 and one Xbox 360 record per account, can be reported and undone. The top 1,000 of each platform wait for a person |
| Classic leaderboard | Play since the reset, with a switch that includes original stats |

## How it works

```
the backend (careers.py)  --the career, with a pass-->  the server  --the engine's own values-->  the player's screen
                          <--what was added, numbered--
```

1. **The server loads the original's progression files** from its own copy of the game (`progression.cpp`): 50 ranks, 24
   postcards, 24 stamps, the points. A dedicated server never opened that archive by itself, which is why no rank or medal
   ever came before. We ship none of the data.
2. **A player joins.** The backend sends their career for this server's set, and a pass for them. `careers.cpp` puts the
   career into the engine's values, so ranks and medals go on from where the player was.
3. **The engine does its own work**: points, rank steps, medals, the messages on the player's HUD with their stings.
4. **Every 10 s the server sends what was added**, never a total. Each message has a number and waits on the server's disk
   until the backend confirms it. A message that comes twice is counted once.

| Part | File |
|---|---|
| The progression files, ranks and medals on the server | `bf/src/progression.cpp` |
| Careers in and out of the engine, messages, a LAN match's own link | `bf/src/careers.cpp` |
| Our extra counters (bots, streaks, vehicles, flags, headshots) | `bf/src/server_stats.cpp` |
| The careers' database, limits, claims, boards | `server/careers.py`, `server/career_keys.py` |
| Backups and restore | `server/career_backup.py` |
| Between the connections and the careers: passes, vouchers, menus | `server/career_desk.py` |
| The original's awards as our menus show them | `bf/src/career_book.cpp` |
| The medals of this round, read from the HUD's own messages | `bf/src/round_medals.cpp` |
| The pages | `bf/src/game_menu_career.inc`, `bf/src/game_menu_progress.inc` |

### Classic or Reborn

`career_desk.py`, `kind_of`. Classic needs a server listed as Classic, a world nobody customised, the Conquest mode, and no
Night Ops, Daybreak, Christmas or other event. Server size, tickets and bots change nothing. A match hosted from the game
says itself whether its host changed anything. The set in a count is the lower of three words (the pass, the message, what
the backend knows now), and a server that stopped being Classic never becomes it again while it is registered.

### Where stats are recorded

| Where you play | How it reaches the careers |
|---|---|
| Any server on the Reborn network, listed or not | Its link to the backend carries it, within 10 s |
| Custom Match, online | The same: the match has such a link of its own |
| Custom Match on the LAN or offline, a server manager's LAN server | Its server asks the main backend itself. No answer: it waits on that PC's disk, see below |
| A server on somebody else's backend | Not at all. The game says so a few seconds into the match |
| The tutorial, the benchmark, the map editor | Not meant to count |

A server blocked by TekRantGaming does not count. One whose files were changed does (it stays off the list, as before): what it
makes up is limited, and can be taken back.

A manager's LAN server cannot know by itself whether its world counts as Classic. Its LAN backend tells it (`tell_kind` in `plasma.py`,
`career_kind`): when it registers, when that changes, and every minute. Until then the server does not link to the main backend.

**Without the internet.** A match hosted on this PC goes on from this PC's copy of the player's career
(`user/private_match/user/careers/kept_<key>_<set>.json`), so ranks and medals continue. The copy is what the servers said last,
and grows as matches here are played. The service record and the medals show it too, under a header that says so. What was
earned waits in `waiting.jsonl` beside it, as numbered messages for up to half an hour each. The game sends them as soon as the backend
answers, at the next start or while it runs (`StartCareerKeeper`), each counted once and on the day it was played. The host's own never expire:
their game signs for them again. A guest's note and pass are good for 30 days. Results older than 90 days count on the first of those days.

The copy only decides what the player sees offline. The servers never take a total from it.

**On screen.** `CareerNotice` in `game_menu.cpp` uses the box of the server's messages: not recorded here, saved on this PC for
later, or kept by the host for later. Nothing is shown when all is well.

**The end of a match.** Before a server ends (its host leaves, the game closes, the manager stops it), it writes the last seconds
to disk. The file `careers/flush` in its user folder asks for that, and is gone when it is done.

**A player stays known.** The game signs in again every 30 minutes while it runs, and every 20 s while nobody answers, so a game started without a
connection, or left open for days, still counts. As soon as a sign in works, waiting results go out too. The backend remembers a sign in for 7 days, also over its own restart. A provider that
sends each connection from another address of the same network (the first two numbers) is recognised by the player id.

**Performance.** The game's tick only adds up numbers in memory, once a second. A thread of its own does all reading and writing.

### Kills of players and of bots

| | A player killed | A bot killed |
|---|---|---|
| Points, rank, stamps, postcards | Yes | Yes |
| Counted in | `kills` | `r_botkills` |
| Best streak, K/D | Yes | No |
| Headshots, kills by weapon, kit and vehicle | Yes | Yes |

A death by a bot is not in `deaths` (it is `r_botdeaths`), so K/D is between players. It does end a streak. The leaderboards have a tab for each.

**Why bots count** (TekRantGaming, 22 Dec 2026). The project preserves the game, so it has to stay whole offline and on the day no
backend is left. Points for a bot are not lowered: that would harm players who play offline by choice, and everyone who has no other
choice one day. A full retail product would have decided otherwise. In return the two are always shown apart, and bots never touch
K/D. The website explains it to players at `/stats`.

### Who a player is

A career belongs to a key, never to a name. A protected name's key comes from its recovery code. Every other installation
makes a key of its own at its first start (`career_code` in the settings, never shown, left out of reports). What an
unprotected player earns waits for 30 days after their last game, off the boards. Protecting a name with the same key keeps it.

A LAN match's players sign a note for the match (`career_voucher`), and its server hands it to the main backend. When somebody
else joins under the name of a player who left, the key says so: each keeps their own (`WhoIsIt` in `careers.cpp`).

### What keeps it honest

- A server can only add to players whose pass it holds, and only so much a minute (`A_MINUTE`). More is kept aside (`held`),
  and `release` counts it after all. Results that come late have an allowance of their own for each server, by the time they
  cover (an hour a message at most), so they never meet what was played since.
- When something was earned is worked out by the backend's clock. A server's wrong clock does no harm. A player's PC with a wrong
  clock signs its LAN note again by the time the backend gives (`now`), and results of its own are never thrown away over a refused note.
- Only the names in `KNOWN` and `OURS` (`careers.py`) are taken. **A new counter in `server_stats.cpp` must be added to `OURS`**;
  `test_careers.py` compares the two. Best values have a highest (`MOST_AT_ONCE`), award dates cannot lie in the future, and points
  taken away have the same limit as points earned.
- One address can have 120 LAN notes checked a minute, and at most 2,000 messages of a server are kept aside.
- The ledger remembers server and day for every count, so one server's counts can be taken out of every career.
- A server can be blocked from counting.
- Nothing a player's own game says about its totals counts. That was the main reason the old boards were wrong.
- Two friends farming each other on a quiet server cannot be prevented fully.

```
python -I tools/careers_admin.py <careers.db> state | servers | held | claims
python -I tools/careers_admin.py <careers.db> block <server> <why>
python -I tools/careers_admin.py <careers.db> forget <server> --yes
python -I tools/careers_admin.py <careers.db> release <server>
python -I tools/careers_admin.py <careers.db> decide ps3|xbox <record> yes|no
```

### The values

Career values keep the original's names. Those worth knowing: `kills`, `deaths`, `time`, `wins`, `losses`, `rank`, `sc_*`
(the parts of the score), `c_<weapon>__kw_g` (kills with it), `<medal>_00` (how often) and `<medal>_01` (when last, in days
since 1 January 2008). Ours start with `r_`: `r_botkills`, `r_captures`, `r_headshots`, `r_streak`,
`r_vk_plane`, `r_rounds`.

| Kit in the values | Kit |
|---|---|
| `ass` | Rifleman |
| `sup` | Infantry |
| `spe` | Scout |

### Dog tags

Reborn has them since 0.4.8.13, Classic has none (TekRantGaming, 22 Dec 2026). The original has the whole of it, and never gave
one: a melee kill of a player gives the killer the victim's dog tag, bronze, silver from rank 10, gold from rank 20, spinning on
the screen over the victim's name, with a sting, a count for both (`dogt` taken, `dogr` lost) and 3 points plus the victim's
rank. Its rule asks whether the weapon is in the "melee" category, and that category lists no weapon itself, only smaller
categories (knife, bayonets, sword, wrenches). None of 65,000 original players has a tag.

- `server_stats.cpp`, `MeleeTags`: while a kill is handled in a Reborn match, the rule looks in those smaller categories.
- Tags by metal are counted by us (`r_tag_bronze`, `r_tag_silver`, `r_tag_gold`), from the original's own message (sub_8239DD30).
- A bot has no record, so the original gives nothing for one but the 3 points. `GiveBotTag` sends the same message, always
  bronze, and counts it apart (`r_bottags`): kills of bots count for everything, with numbers of their own.
- No tag for a team mate, or for a kill from inside one's own base (the original's rule against camping).
- What a server counts for is the backend's to know: it says so with each career ("BF careers: this server counts for Reborn").

In the menus: Medals has a tab Dog tags in the Reborn set, Stats & Rewards counts them under Collected, and the pause menu's
Medals page lists this round's (`round_medals.cpp` `DogTag`).

### Old records

`tools/stats_archive_import.py` makes our copy of the battlefield.rip archive from its dump. The dump is only read as text,
never run as SQL. The copy (1.6 GB) goes beside the backend as `originals.db` and never into git or a package. A player
finds a record by its exact old name only: there is no list. Thirty lookups an hour for one address. A player who wants
their old record gone: `stats_archive_import.py remove`.

A claimed record is stored beside the career and joined for the player's own totals, so it comes out again exactly. A
report freezes it until a person decides. Once decided for its holder, a later report no longer freezes it.

### Backend requests

`career_board`, `career_card` (anyone's with a protected name) and, signed, `career_me`, `career_look`, `career_claim` and
`career_report`. They are written out with the registry's other requests in `server/plasma.py`. Games from before 0.4.8.13 still ask
for `leaderboard` and get the Classic board.

### Storage and backups

The database is our own, on the main backend's machine: SQL, with SQLite (one file, `careers.db`, no database server to
install or keep up to date). Each change is written whole or not at all, so a crash or a power cut leaves no half career.
The protected names and their keys are in `accounts.json` beside it, as before. A server gets its confirmation only once the change is on
the disk itself, so a power cut there loses nothing a server believes delivered. That write runs on a thread of its own, one for every
message that waits (`careers_on_disk` in `plasma.py`, `sync` in `careers.py`): a busy disk delays confirmations and nobody's game.

**The database in trouble** (a full disk, a damaged file) never ends a connection and never stops a join: every question to it goes
through `careers()` in `plasma.py`. The menus get "busy", messages are not confirmed and come again, and the upkeep makes a checked backup within
half a minute (at most every 10 minutes), which restores a damaged file. A database that does not open at the start is tried again every minute, and the backend runs meanwhile.
An `originals.db` made for other values turns the old records off, with a line in the log.

`server/career_backup.py` keeps both safe:

- **A backup at every start and every hour**, while everyone plays: one zip in `stats-backups` with the whole database, the
  accounts and a note of checksums and counts. It is read back and checked before it counts as made.
- **Kept**: all of the last 2 days, one a day for 30 days, one a week for 12 weeks. If most careers vanish from one
  backup to the next, the last full one is kept too.
- **A second copy** of each goes to another folder, best on another disk or machine: `"stats_second"` in the manager's
  `server.json` (`--careers-second` for `plasma.py`). A copy on the same disk does not survive that disk.
- **A damaged or missing file** (database or accounts) is put back from the newest good backup by the backend itself, at its start or
  when the hourly backup finds it. The damaged one is kept as `careers.db.damaged-<time>`. At most an hour of play is lost.
- **A restore by a person** takes seconds, and nobody is disconnected. What was there is backed up first, so it can be
  undone. Only what players earned since that backup is taken out.

On the server manager's page: Network, "Player stats". Or on the command line of the backend's machine:

```
python server/manager.py stats                       every backup
python server/manager.py stats backup                one more now
python server/manager.py stats restore [name]        back to the newest, or to that one
```

Without the manager: `python -I server/career_backup.py <careers.db> list | make | check | restore [name]`. The accounts come back only with
`--accounts-too` and the backend stopped, because names protected since would be lost.

A backup from before a reset is never put back by itself, only by its name.

## The reset

`tools/stats_reset.py`, on the backend's machine with the backend stopped, only at the release:

```
python -I tools/stats_reset.py look  --accounts accounts.json --leaderboard leaderboard.json --careers careers.db
python -I tools/stats_reset.py reset --accounts ... --leaderboard ... --careers ... --kept <new folder>
python -I tools/stats_reset.py back  --kept <that folder>
```

It copies and checks every file first. Accounts keep their name, key and achievements. `back` puts every file back byte
for byte and keeps what was made since. A game updated to 0.4.8.13 takes its old totals out of its own settings once
(`career_begun`) and keeps a copy beside them, `stats-before-0.4.8.13.txt`. Totals from older games are ignored.

## The pages

- **Service record**: the soldier, their rank and the next one, the numbers, kills by kit and vehicle, the latest medals.
- **Medals**: 24 postcards, 24 stamps, weapons and vehicles, with how far along each postcard is.
- **Leaderboards**: Classic and Reborn, all time, month and week. In Classic, "Include original stats".
- **Add your old stats**: from the first start once a name is protected, and from the service record.
- **The playtest's note** (TekRantGaming, 22 Dec 2026): until the playtest ends, stats are not final and can be reset at any
  time, for testing or to fix problems. The game says so in full screen each time the stats, medals or leaderboards are
  opened (not again when moving between them), and in one line at the top right of each of those pages and of "Your old
  stats". No text of ours promises that stats are kept for good. `bf_playtest_stats_notice`; off in a build made with
  `BF_NO_PLAYTEST_WATERMARK`, together with the playtest stamp.
- **Medals in the pause menu**: this round's medals, the rank and what is near. The original kept the same list
  (`awardInRoundList`), on a screen our menus replace.

### Achievements (M1)

- The game's 12 achievements and Reborn's own 3 in two columns. Unlocked ones are first, with when they were unlocked.
  With more than 12 the columns scroll (the chosen row stays in sight; the mouse wheel scrolls too). Ours are marked
  REBORN.
- Locked ones are grey with a padlock. Where our counts can tell, they show how far along you are. These are our own
  counts: the game decides the unlock.
- Each one shows how many players have it.
- X filters all, unlocked or locked. Y shows a test popup.
- It works on Home before the game runs too. The SDK only has its catalog once the game starts, at the first join on
  a normal start, so each run with the game keeps a copy of the game's list in
  `user/cache/extracted/achievements/catalog.txt` (beside the pictures). Before the game runs, the page reads that copy,
  Reborn's own 3 and the SDK's unlock file. Until the game has run once on a user folder, only Reborn's own 3 show,
  with a note. The popup is made with the menus at startup (not at the game's launch), so Y works there as well.

## Achievements and the popup

The game unlocks an achievement through XGIUserWriteAchievements, which the SDK's AchievementManager handles: it saves
the unlock to `user/achievements/5841097E.toml` and tells the app. `bf/src/achievement_toast.cpp` replaces the SDK's
toast and copies King Kong's behaviour:

- A paper slip slides in at the top right in 0.35 s, holds for 5 s, then slides out.
- It shows the achievement's own picture, its name in the game's headline font, its words and its gamerscore.
- Several unlocks queue one after another.
- A chime plays through SDL: the Battlefield theme's hook, made from the player's own game files (below). King
  Kong's plain chime, made at run time, plays when those give none. A player's own `user/sounds/achievement.wav`
  (16 bit PCM) plays in place of either.

### The chime from the Battlefield theme

TekRantGaming, 18 Nov 2026: "the iconic Battlefield tone play as like a kind of esque achievement kind of sound ...
when the user provides the game files, we can still accurately recreate this on everyone's systems". No sound
ships: `bf/src/theme_chime.h` holds a recipe, and the chime is made on the player's PC from the menu music the
first start extracts from their game files (`user/cache/extracted/music/menu.wav`).

- The cut is the theme's first bar, its hook "Da, da, da-daaa" (0.25 to 2.30 s), played a whole tone up.
- Before it, a reversed reverb of its first hit swells in, with a run of bells; a bell chord marks the hit.
- After it, bells play the hook again on the same rhythm over a softer, darker echo of the orchestra's bar. The
  last note rings into a longer hall and fades out. 5.7 s in all, as long as the popup shows.
- Everything in `theme_chime.cpp` is integer arithmetic (its own sine, filters, reverbs and bells; no floating
  point, no libm), so the same game files give the same bytes on every PC, compiler and system.
- The first start's worker makes it once, after the menu music, into `user/cache/extracted/sounds/achievement-1.wav`
  (`MakeAchievementChime`); an unlock only reads that file and sets the volume. The number in the name goes up when
  the recipe changes, so the next start makes the new one.
- `tools/theme_chime_render.cpp` renders the recipe from an extracted `menu.wav` with the game's own code: to
  listen to a change, and to compare two builds or systems byte for byte.

The pictures come from the game's title data and are written once to `user/cache/extracted/achievements/<id>.png`.

There are two settings under Settings > Audio: Achievement popups (`bf_achievement_popups`) and Achievement sound volume
(`bf_achievement_volume`).

A protected name already sends its unlocked ids with its signed stats, and a recovery code brings them back on a new PC.

## Reborn's own achievements

TekRantGaming asked on 16 Nov 2026 for achievements of our own, with gamerscore and pictures of their own. There are
eight, in `bf/src/reborn_achievements.cpp`:

| Id | Name | Gamerscore | Unlocked when |
|---|---|---|---|
| 101 | I am reborn | 10 G | you load into your first multiplayer match (any server, a custom match too) |
| 102 | I am forever | 20 G | you load into a match on a community server |
| 103 | I am inevitable | 30 G | you load into a custom match that you are hosting |
| 104 | Steel Behemoth | 10 G | you get into a tank for the first time |
| 105 | Road Warrior | 10 G | you get into a jeep for the first time |
| 106 | Naval Warfare | 10 G | you get into a boat for the first time |
| 107 | Air Superiority | 10 G | you get into a fighter plane for the first time |
| 108 | Death From Above | 20 G | you call in the bombers from an airfield's air raid bunker |

TekRantGaming asked for 104 to 108 on 18 Nov 2026. With the game's 200 G the total is 320 G.

- **Ids.** The game's title data has 1 to 12. Ours are 101 and up, so they never clash, and the backend already counts
  every id from 1 to 999 (`achievement_share`), so it needs no change for them.
- **Where they live.** They are put into the SDK's own catalog (AchievementManager::RegisterAchievement, which is made
  for a recomp's own entries) once the game's 12 are loaded. So they work like the 12: the unlock is saved in the same
  user/achievements/5841097E.toml, the popup and chime show it, the Achievements page and Stats & Rewards list it, a
  protected name sends it with its signed stats, and the backend counts it for "how many players have it".
- **Loading into.** Join notes what kind of match it is. The unlock comes once the level has loaded and the soldier
  is in it (on foot or in a seat) for 1.5 s, so not when the join is picked and not on the deploy screen. A community
  server is one that is not official, not this PC's own custom match, and not a LAN match. A friend's listed custom
  match counts, as it is on the browser's Community tab. Your own custom match gives I am reborn and I am inevitable,
  not I am forever.
- **Vehicles.** Any seat counts (driver, pilot, gunner or passenger), on either side, once. Which vehicle it is comes
  from the game itself, never from the model. Each time the soldier's seat changes (`seat_info.h`), the seat's vehicle
  object is read: its data at +0x14 holds the vehicle's own name at +0xC (the name the server counts time per vehicle
  by) and its class at +0x80. `ForVehicle` in `reborn_achievements.cpp` turns the name, or else the class, into the
  achievement. The seat's own control scheme decides the planes and the air raid: a plane's pilot gives Air
  Superiority and flying the air raid's bombers gives Death From Above. Sitting in the bunker before the bombers fly
  gives nothing. Guns give none. The log says each seat once: "BF achievements: seat #n in the vehicle ...".

  | Side | Vehicle | Name | Class |
  |---|---|---|---|
  | USMC | tank | Sherman | Medium_Tank |
  | Japan | tank | chi-ha | Medium_Tank |
  | USMC | jeep | Willys | Light_Jeep |
  | Japan | jeep | Kurogane | Light_Jeep |
  | both | landing boat | LCVP | Light_Boat |
  | USMC | fighter | Corsair | Aircraft_Airframe_corsair |
  | Japan | fighter | Zero | Aircraft_Airframe |
  | both | air raid bunker | bombraid2 | Stationary_Metal |

  Tested on 18 Nov 2026 in matches on a local server: each one on both sides, a gunner's seat, each unlocking once
  (also with a profile that already had them), the popup with its picture in a boat and in the bomber view, and the
  Achievements page with all 20. Dev builds: `BF_DEV_VEHICLESCAN=1` logs the text near a seat's vehicle in memory,
  and `BF_DEV_FIND_SPAWNS=<x>,<z>,<r>` logs a server's spawn points near a place (for `BF_DEV_MOVE_SPAWNS`: Japan's
  carrier on Wake Island is -164.2, 231.0, -554.3 and its neighbours).
- **Pictures.** python tools/make_reborn_achievements.py draws them as 64 x 64 RGBA PNGs, the size and format of the
  game's own pictures, into `bf/data/achievements/<id>.png`. They ship next to the exe in data/achievements. They
  are perforated stamps like the game's, but every scene is our own drawing: a phoenix rising from its flames, a
  golden endless loop in laurel, a command flag with a star planted on a hill by the sea, a tank in its own dust, a
  jeep on a dirt road past a palm, a landing boat throwing spray, a fighter climbing over the clouds, and bombers over
  an island at dusk with their bombs falling.

## Tests

| What | How |
|---|---|
| The careers: counting once, limits, claims, reports, boards, backups | `python -I tools/test_careers.py` |
| The backend end to end: joins, passes, LAN vouchers, claims, a crash | `python -I tools/test_career_desk.py` |
| Backups and restore: a damaged, missing or half written file, a broken backup, a restore while the backend runs | `python -I tools/test_career_backup.py` |
| The same on the server manager's page (`--serve 300`: to look at it) | `python -I tools/test_manager_stats.py` |
| The reset and the way back, on made up accounts | `python -I tools/test_stats_reset.py` |
| Accounts and permanent names | `python -I tools/test_accounts.py backend` |
| The pages, with made up careers | `python -I tools/test_progression.py <folder>` makes them, with a backend database and settings |

Dev builds:

- `BF_DEV_KILLS=player` or `bot` (server): gives the first player kills with a Thompson from 25 s on, so medals and ranks come.
- `BF_DEV_KILLS=knife` (two players knife each other in turn) or `knifebot` (server): dog tags. `BF_DEV_TAG_RANKS=9,10,19,20`: the
  ranks they are of, in turn.
- `BF_DEV_LATE_CAREER=1` (server): the career comes after the engine asked for it.
- `BF_PAUSE_TEST=1,75` with `BF_PAUSE_STEPS=1:tab,2:tab`: opens the pause menu and walks to its Medals page.
- `BF_DEV_ACHIEVEMENT_TEST="<s>:<id>,..."` shows a test popup at that time.
- `BF_DEV_ACHIEVEMENT_WAV=<file>` writes the chime to that file instead of playing it, so tests stay silent.
- `BF_DEV_NO_GAME_ART=1` keeps the theme's chime from being made too: the plain chime plays.

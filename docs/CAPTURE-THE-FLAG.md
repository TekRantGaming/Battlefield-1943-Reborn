# Capture the Flag

> Since 0.4.9 it plays on Wake Island and Iwo Jima too, and bots play for the flags. This page is about Guadalcanal, where it began.

A Custom Match game mode on Guadalcanal, by ThatZaliaSGuy (pull requests 160 and 162, December 2026). It plays
Battlefield 1942's Capture the Flag as that game's manual and community pages describe the rules; nothing of
Battlefield 1942's code, data or art is used. The full design notes, with every hook and measurement, are in
NativeXRenderer's `docs/decisions.md`, D322 (and D483 for the flag cloth).

## How it plays

- **The flags** are the two airfields: the US flag at the Allied airfield, the Japanese flag at the Axis airfield
  (Guadalcanal's `CQ_MP_BASE_CANAL_ALLIED_BASE` and `_AXIS_BASE`, 790 m apart). The game's own flagpole stands at each
  airfield; the five Conquest points have no pole in this mode, are locked, and bleed no tickets.
- **Taking a flag:** walk up to the other team's flag on foot. The HUD shows "TAKE THE FLAG" (or "PICK UP" for a flag
  lying in the field) with the use key in the player's own prompt style; press it to take the flag.
- **Scoring:** bring the enemy flag to your own flag while your flag is at home.
- **The carrier** has no weapon (fire, aim, grenades, knife, reload and the weapon keys do nothing), cannot sprint, and
  carries a short pole with the flag at his side. He may ride as a gunner or passenger, not drive or fly. The weapon
  switch key (RB on a controller) drops the flag about 0.75 m in front of him; he cannot take it again for 3 s.
- **A dropped flag** lies where its carrier died, left or dropped it, with a short pole. It goes home by itself after
  30 s. Its own team sends it home sooner by standing in the painted ring round it (2 m): 10 s for one player, faster
  with more (up to 3 counted). While they stand there the enemy cannot pick it up. Its other team picks it up again
  with the use key.
- **Winning:** the first team to the captures to win (1, 2, 3, 5, 7 or 10 in Custom Match; default 3) wins the round. The game's own round timer
  still runs: when it ends, the team with more captures wins; a tie plays on to the next capture.

## On screen

- **The ticket bars** are the game's own, split into one segment for each capture that wins. Each team's bar starts
  full and loses a segment each time the other team captures. The national flag in a team's bar blinks while its flag
  is taken. Under each bar: AT BASE, TAKEN by the carrier's name, DROPPED with its countdown, or RETURNING with a bar.
- **In the world:** a marker over each flag with its distance; "Dropped!" under a lying flag, or a flashing
  "Returning!" while its team brings it home, in the flag's side colour (blue for your team's flag, red for the
  enemy's); the return ring is a turning dashed brush stroke painted on the ground.
- **On the maps:** both flags on the minimap, the deploy screen and the pause menu's map, wherever they are (at home,
  carried, or lying). Conquest's lettered flags are hidden.
- Nothing is drawn over the menus, the deploy screen or a dead player's view.

## Hosting it

- **Custom Match:** Game mode Capture the Flag; the Tickets row becomes CAPTURES TO WIN. Only Guadalcanal plays it
  for now (the other maps show "NO CTF YET").
- **A dedicated server:** start it with `--bf_match_mode=ctf` (Custom Match passes it). Only the GameManager host in
  the game (`bf/src/gm_host.cpp`) relays Capture the Flag's state; the Python host (`server/gmhost.py`) does not yet,
  so the official server packages cannot run this mode.

| Setting | Default | What it does |
|---|---|---|
| `bf_match_mode` | (empty: Conquest) | `ctf` plays Capture the Flag |
| `bf_ctf_captures` | 3 | the captures that win a round |
| `bf_ctf_return_seconds` | 30 | a dropped flag goes home by itself after this |
| `bf_ctf_return_hold_seconds` | 10 | one team mate in the ring brings it home in this time |
| `bf_ctf_return_radius` | 2 | the ring's radius in metres |
| `bf_ctf_return_speedup_percent` | 100 | how much faster each more team mate in the ring makes it |
| `bf_ctf_return_most` | 3 | the most team mates counted in the ring |
| `native_x_renderer_flag_cloth` | off | draws the flags' cloth solid instead of the game's see-through cloth |

## The messages between host and players

Capture the Flag uses three comms kinds (the Reborn side channel next to the game's own traffic):

| Kind | Direction | What |
|---|---|---|
| 21 | host to every player, twice a second and at once on a change | each flag's state, place, carrier, return countdown and ring, the captures, the last event |
| 22 | a carrier to the host | the drop key |
| 23 | a player to the host | the use key at a flag (take or pick up) |

ThatZaliaSGuy's branch numbered them 20, 21 and 22. Local 0.4.8.10 moved them to 21 to 23 on 14 Dec 2026, because
kind 20 is Present Run's state there (17 to 20 are the official servers' event kinds: events, the boss, Santa's Air
Raid and Present Run). A game built from ThatZaliaSGuy's branch and one built from 0.4.8.10 therefore cannot play
Capture the Flag together.

## Code

| Piece | Files |
|---|---|
| The rules (checked without the game by `tools/ctf_rules_test.cpp`) | `bf/src/ctf_rules.h` |
| The server's side, the carrier's input, the host's messages | `bf/src/ctf.cpp`, `bf/src/ctf.h`, `bf/src/gm_host.cpp`, `bf/src/comms.cpp` |
| The HUD, the markers, the maps' flags | `bf/src/ctf_ui.cpp`, `bf/src/hud_glyphs.cpp`, `bf/src/game_menu_map.inc`, `bf/src/shader_prep.cpp` (`icons-2.png`) |
| The poles and flags in the world | `bf/src/ctf_world.cpp` |
| The ticket hold (only captures change a team's tickets) | `bf/src/xmas_boss.cpp`'s hook of `sub_82335388` |
| The painted ring | `bf/third_party/native-x-renderer/src/ground_rings.cpp` |
| Custom Match's tab and the map list | `bf/src/game_menu.cpp`, `bf/src/match_rules.cpp` |

Test aid (developer builds): `BF_DEV_CTF_OWN_DROPPED=<m>` lays the tester's own flag that far in front of him.

## Not yet

Other maps; bots that play for the flags; the flag-holding animations (the carrier still holds his weapon, unused);
the Python host's relay for dedicated official servers.

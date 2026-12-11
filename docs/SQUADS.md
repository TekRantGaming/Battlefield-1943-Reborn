# Squad management

The user, 6 Dec 2026: "We should add a squad management system just like BC2 has." Chosen the same day: all four of
join a chosen squad, start a new squad, the leader's tools (private, remove a member, hand over the lead) and asking to
join and inviting; in our pause and beside the game's deploy screen; squads named Able, Baker, Charlie..., and for the
Japanese side the iroha order ("Appropriate naming convention for the Japanese faction squads would fit well too").

Bad Company 2's PC game is a guide only (its squad screen's names: joinSquad, leaveSquad, makeSquadLeader,
isSquadPrivate, kickPlayer, the HUD messages for joined, left, kicked, new leader, request and invite). Nothing of it
is in this code.

## What the game has

- A player's team at +48 of its player (1 the US, 2 Japan) and squad at +52 (0 to 23, 24 none); squads are numbered
  per team. The leader is bit 0x80 of +132. Four a squad (TeamData's MaxPlayersPerSquad).
- `sub_8237B320(player, squad)` puts a player in a squad (24: out); the first into an empty squad leads it.
  `sub_82375280(player, leader, r5 = +132 bit 0x10)` makes a player leader or not. Both are the server's, used by
  `bots.cpp` and `team_balance.cpp`.
- The menus' own commands: `leaveSquad`, `triggerLookingForSquad` (the game's pick, `sub_82394FE0`: a friend's squad,
  else `sub_82392718(team)`, the first squad of the team with no one in it), `makeSquadLeader`, `setSquadFilter`.
  There is no private squad in the game's data: `sub_82392718` counts players and nothing else (static study, 6 Dec).
- The squad and the leader bit reach every game with the player (the scoreboard and the squad's HUD read them).

## Decisions

| # | Decision | Why |
|---|---|---|
| S1 | Squads are named by the side: the US by the 1943 Joint Army/Navy alphabet (Able, Baker, Charlie, Dog, Easy, Fox, George, How, Item, Jig, King, Love, Mike, Nan, Oboe, Peter, Queen, Roger, Sugar, Tare, Uncle, Victor, William, X-ray: 24, one a squad number); Japan by the iroha order (I, Ro, Ha, Ni, Ho, He, To, Chi, Ri, Nu, Ru, Wo, Wa, Ka, Yo, Ta, Re, So, Tsu, Ne, Na, Ra, Mu, U), in kana in Japanese (イ, ロ, ハ ...). The names are not translated; the words around them are | The user's choice; the iroha order was the Japanese forces' own A, B, C (the Navy's I-, Ro- and Ha-class boats) |
| S2 | The server decides; a game asks. The server's host takes a request by the player's name (its comms link, as chat), the server applies it with the game's own two calls on its own thread, and every game sees the result as it sees any squad change | One owner of the squads; nothing a client says is trusted beyond its own name |
| S3 | A public squad with room is joined at once; a private one only by asking its leader or by the leader's invitation. Start a new squad: the team's first empty squad, led by its maker. Leaving hands the lead to the member longest in the squad | As BC2; the game's own first-in leads rule kept |
| S4 | The leader's tools: private or public, remove a member (who cannot come back by themselves for 2 minutes), hand over the lead | As BC2's; the block keeps a removed player from walking straight back in |
| S5 | An ask or an invitation waits 30 s for its answer; one at a time from each player. It is answered in a box at the top of the screen with two keys (Squad accept, Squad decline: F5 and F6, in Controls), or on the Squads page | Answering must not need the pause in a fight; the keys are not the game's |
| S6 | Bots never join a private squad and leave one that is made private; a private squad that comes to be led by a bot is made public again, and an empty one is public | A private squad is the players' own |
| S7 | A server without squad management (an older host) sends no squad state: the pages offer only the game's own Find and Leave, and say so | Older servers stay playable |
| S8 | The game's HUD line LOOKING FOR AN OPEN SQUAD is off while the host manages squads and the player is in a squad | The game shows it when no one else of the side is in the player's squad (`sub_8244F7C0`, extern `lookingForSquad`), from the days when its own search put a lone player into an empty squad; here a squad of one is chosen (Start a new squad), and the Squads page and the deploy strip show the squad. With no squad the game already shows nothing |
| S9 | A lead a player hands to a bot holds while that bot leads that squad | The bots' rule that a player in a bot-led squad takes the lead (`bots.cpp`, for the game's own joins) gave it straight back within a second (run mnk_squad_asks); the player's choice comes first. A private squad handed to a bot turns public (S6) |

## The wire (comms, docs/COMMS-PLAN.md)

- SQUAD (14), a game to its host: op, squad, a name (length byte and text). Ops: 1 join (squad), 2 start a new squad,
  3 leave, 4 private (squad = 1) or public (0), 5 remove (name), 6 hand over the lead (name), 7 ask to join (squad),
  8 invite (name), 9 accept (name: the asker or the inviter), 10 decline (name).
- SQUADS (15), the host to every game, every 2 s and at once on a change: a version (1), then for the US and Japan
  the private squads as 24 bits (3 bytes each).
- SQUAD_NOTE (16), the host to one game: an id (2 bytes, each sent three times), the kind, the squad, a name. Kinds:
  1 asks to join your squad, 2 invites you to theirs, 3 your ask was declined, 4 your invitation was declined,
  5 removed from your squad, 6 you lead the squad now, 7 refused: the squad is full, 8 refused: the squad is private,
  9 the ask or invitation ran out, 10 refused: you were removed from it lately.

The host in a player's own game (`gm_host.cpp`) hands the requests to `squads.cpp` in the same process; the server
package's host (`server/gmhost.py`) writes them for the server to read (`bf_squad_inbox`) and reads its answers back
(`bf_squad_events`), as it reads the team balance's.

## Where it is

- `bf/src/squads.cpp`, `squads.h`: the names (S1); the server's rules (`ServerTick`, on the dedicated server's thread
  after the team balance, `server_rotation.cpp`): the requests applied, the asks and invitations that ran out, the
  removed players' 2 minutes, and each squad kept in order (one leader, the longest member next, bots out of a private
  squad); a player's game's side (the players read at the pad read, `auto_join.cpp`; the host's state and notes).
- `bf/src/squads_ui.cpp`, `squads_ui.h`: the list both pages show, the answer box (F5 accept, F6 decline:
  `keybind_squad_accept`, `keybind_squad_decline`, in Controls with the chat keys; read as the native keys are, from
  the SDK's key state at the game's pad read, `KeysHeld`, so a test's keys press them too), the host's last notice, and the
  panel beside the deploy screen (the pointer's; drawn from `flash_mouse.cpp`'s overlay).
- `bf/src/game_menu_pause.inc`: My Squad opens the Squads card on a server that manages squads (else the old card,
  Find an open squad and Leave squad, S7); the squad's name in the pause's row and the field report.
- `bf/src/comms.cpp` (the client), `bf/src/gm_host.cpp` (the host in a player's own game), `server/gmhost.py` and
  `server/manager.py` (the server package: `--squad-inbox` and `--squad-events`, the server's `--bf_squad_inbox` and
  `--bf_squad_events`); `server/test_comms.py` tests the relay.
- `bf/src/bots.cpp`: the bots' squad filler passes over a private squad.
- `bf_squads` (true): a server's switch for all of it.

Tests: `BF_DEV_SQUAD=<s after the comms welcome>:<op>:<squad>[:<name>][;...]` (dev builds) sends requests as the
pages do. `BF_DEV_SQUAD_AS=<s>:<name>:<op>:<squad>[:<target>][;...]` (dev builds, the server's side;
names `?human`, `?mate`, `?lead`, `?bot` or a player's name) makes requests as other players would: asks, invitations,
answers, removals and hand-overs; it is in the private match server's list of passed dev variables.

## Test runs (6 Dec 2026, sdk012 bf-dev, a hosted LAN match on Wake Island with 8 bots)

| Run | What | Result |
|---|---|---|
| mnk_squads | Start, private, public, join a full squad, leave, start again (BF_DEV_SQUAD); My Squad opened from the pause | The server applied each in order (its log: from squad 24 to 1, squad 1 made private, made public, told 7 for the full Able squad, from squad 1 to 24, from 24 to 1); the game's state followed each within 0.1 s (private 000002, then 000000; the leaders). The Squads card showed BAKER SQUAD (1/4) with the leader's star, MAKE PRIVATE and LEAVE, and ABLE SQUAD (4/4) with no JOIN |
| mnk_squads_deploy | Start a squad, join the full Able squad, then the deploy screen (BF_SUICIDE_AT) | In the world the host's refusal showed in the strip under the broadcast box ("Able squad is full."). On the deploy screen the first panel, at the right, covered the map's corner and FLAG SPAWN; the panel is now a strip under the map (US SQUADS, YOUR SQUAD: BAKER, SHOW) that opens upward over the map. The game's own HUD line LOOKING FOR AN OPEN SQUAD stayed up after the squad was joined by our request (the game's own flag; not changed here) |
| mnk_squads_panel | Start Baker, try the full Able squad, then the deploy screen with the panel opened (BF_DEV_SQUAD_PANEL) | The strip opened upward over the map's lower part: BAKER SQUAD (1/4) with the leader's star, MAKE PRIVATE and LEAVE; ABLE SQUAD (4/4) with its four bots and no JOIN; the header US SQUADS, YOUR SQUAD: BAKER and HIDE. No START A NEW SQUAD row (a squad of one starts nothing new) and no invite rows (no US player was out of a squad). FLAG SPAWN and the kit cards stay clear. |

| mnk_squad_asks | As other players on the server (BF_DEV_SQUAD_AS): a bot asks to join the player's squad, the player accepts (F5) and declines; the player removes a member, hands the lead to a bot and gets it back; a bot invites the player, who accepts (F5) and declines (F6) | The server applied each (its log: "BF dev squad as ..." then the moves); the answer box showed each ask and invitation with the keys read from the bindings; the bot given the lead kept it (leaders 1:1=[player 1] for six seconds, until it handed the lead back: S9), and the player then had the note "you lead" (note 6). The HUD line LOOKING FOR AN OPEN SQUAD stayed off while the player was alone in a squad (S8) |
| mnk_squad_japan | The Japanese language, a change to the Japanese side from our pause, a squad started and made private, the deploy screen with the panel open, then the round's end (time limit 2 minutes) | The server moved the player ("from squad 24 to 0 (Japan)", "squad 0 of 2 made private"); the deploy strip read イ分隊 (1/4) • 非公開 with the leader's star, ロ分隊 (4/4) with its four bots, 日本軍の分隊 and あなたの分隊：イ. The round ended and the next one loaded; on its deploy screen, after some 40 s with no input from the player (who had not deployed since the round's start), the game left the match on its own (reason 0, the game's own disconnect, most likely its idle kick: sub_8237F1F8); no hang or crash this time |

## Still open

Found in the merge check of 9 Dec 2026. Fixed then: each player's requests are limited as chat is (5 in 5 s, in
`squads.cpp` and `gmhost.py`); the inbox is emptied at the server's start, read 64 files at a time and capped; an ask or
invitation still waiting is not shown again; a muted player's asks and invitations are dropped (the server package's
host); the squads' state goes out at most every half second on a change; `squads.txt` begins again past 1 MB; one bad
line of it skips only itself; a game forgets the notes it has seen when it joins a server. Still open:

- Private squads and the 2 minutes after a removal hold only for the new requests and the bots; the game's own squad
  join (an older game, the game's own menu) is not checked.
- S5 says one ask or invitation at a time from each player; a leader can have several invitations waiting.
- `docs/COMMS-PLAN.md`, named above and in `comms.cpp`, is not in this repository.

Open before this pull request:

- gmhost.py's inbox and events files with a dedicated server: only its unit test
  (`server/test_comms.py` test_squads_requests_out_and_answers_in) has run.
- Asks and invitations between two human players: the runs had one human, and the other side was played on the
  server by BF_DEV_SQUAD_AS.

// Rush in the game (docs/r2d/rush.md): the server's part (src/rush.cpp, src/rush_sides.cpp) and each player's (src/rush_client.cpp).
// The rules themselves are in rush_rules.h, the maps in rush_layout.h.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <bf/reborn/arran.h>
#include <bf/reborn/rush_layout.h>
#include <bf/reborn/rush_marks.h>
#include <bf/reborn/rush_state.h>
#include <bf/runtime/context.h>

namespace bf::reborn::rush
{

// The map of the level that is loaded, or nullptr: another mode's level. On the server and in a player's game alike.
const Plan *now_played();
inline bool on() { return now_played() != nullptr; }
// What Rush draws under the game's ticket bars, in lines of 720 from the picture's upper edge: the two stations' marks and the row of
// bases. The bars' frame ends at 76, and the mark of an armed station stands 21.3 over and under its middle: nothing touches another
// (TekRantGaming, 1 January 2027: "its a little to high up and can cover the other ui elements"). A server's message stands below it.
inline constexpr float kStripMark = 102, kStripRow = 127.5f, kStripEnd = kStripRow + 5;

// ---- The server's side. All but host_body on its own thread, by its tick.

// The rotation knows its next round: `map` of Rush or nullptr, the first or the second of the two rounds on it. Called while the
// round before still stands, or as the first one begins: here the players' next sides are noted (rush_sides.cpp).
void round_change(const Map *map, bool second);
void level_change(); // the level goes, whoever asked for it
void server_tick(PPCContext &ctx, uint8_t *base, uint32_t server_object);
// The game wants to set a ticket counter by itself, from the call at `from`: held, a death of an attacker is counted.
bool holds_ticket_change(uint8_t *base, uint32_t counter, uint32_t from);
bool spare_ticket(bool spare); // while a hung bot's life is ended by the server itself: that costs none. True: one was spared since the last call
bool in_a_blast(uint32_t player); // the server: a station blew up beside this player just now
void killed(PPCContext &ctx, uint8_t *base, uint32_t killer, uint32_t victim); // the server: the points for a kill at a station
std::string award_words(const std::string &label);                             // what the screen writes for those points, "" for others
int tickets_setting();         // the attackers' tickets on this server
float round_left();            // how much of the round's bases still stands, 1 to 0 (the storm of Reborn Operations goes by it)
bool time_up();                // the round's time is over: true, the mode ends the round itself
bool skip_round();             // an admin leaves the map: true, the mode ends the round itself
void point_made(uint8_t *base, uint32_t flag, uint32_t data); // the server's capture point is made
std::string host_body(uint32_t *version);                     // for the host: the state of the round; "" when nobody needs to hear of it

// What the bots may know (bots.cpp, game/bots_rush.inc). False: this round is not Rush, or it has not begun or is over.
struct ForBots
{
    const Plan *plan = nullptr;
    const Round *round = nullptr;
    double now = 0;
};
bool for_bots(ForBots *out);
bool may_be(int team, float x, float z, float room = 0); // inside this side's border now, by `room` metres
bool may_come_back(uint32_t player); // whoever was killed waits a while (Numbers::respawn). Asked by the game itself, and for the bots

// The side a player starts the next round on, once it is noted (rush_sides.cpp). 0: the game decides.
int next_side(const uint8_t *base, uint32_t player);
void sides_tick(PPCContext &ctx, uint8_t *base, uint32_t server_object);

// ---- A player's game (rush_client.cpp).

void note_from_host(const uint8_t *body, size_t size);
struct View
{
    State state;       // as the server said it, with the seconds counted down since
    double age = 1e9;  // seconds since then
    const Plan *plan = nullptr;
    bool closed = false; // the server has not said yet that the attackers' next ground is open (their own count may have run out)
    bool fresh() const { return state.on && plan && age < 6 && size_t(state.base) < plan->bases.size(); }
};
View view();
bool next_start_closed(const View &v); // this player attacks, and waits for the next base's place to start
// What this player could do now by holding the use key: 0 A, 1 B, -1 nothing. Held: they are at it.
struct Offer
{
    int station = -1;
    bool disarm = false, held = false;
};
Offer offer();
const Ring *own_ground(const View &v, int team); // where this side may be now, or nullptr: not known, or everywhere
void player_input(uint8_t *base, uint32_t state, bool on_foot); // after all of the game's own mapping
void sounds_tick(PPCContext &ctx, uint8_t *base); // after each tick of the player's game: what the stations sound like (rush_sound.inc)
// The game's maps. Each place to start from has a mark in the level: is this one of them, and is it shown to this side now? The
// stations have none, they are drawn into the same maps (ctf_ui.cpp), when and as this says.
struct MapMark
{
    bool ours = false, hidden = false;
};
MapMark map_mark(float x, float z);
bool is_mark(float x, float z);
struct MapStation
{
    float x = 0, z = 0;
    int station = 0;
    bool own = false; // the player's side guards it
    bool blown = false, armed = false;
    float strength = 1; // of its colours: weak while its ground is not open to the player's side yet, and in every other quarter second while it is armed
    MarkPlace picture{};
};
std::vector<MapStation> map_stations(bool blown_too = false);
bool dark_beat(); // an armed station's marks change every quarter second, in the world, on the HUD and on the maps at once
bool on_deploy_map(float x, float z, float at[2]); // a place of the world on the deploy screen's map, in points of 1,280 x 720 (rush_ui.inc)
void note_map_items(const uint8_t *base, const std::vector<uint32_t> &items); // the marks that a map of the game has just drawn
void hud_tick(PPCContext &ctx, uint8_t *base, uint32_t ui, bool level_loaded); // the parts of the game's own HUD film
std::string list_name(const std::string &point); // how the deploy screen's list calls a place to start from ("" when it is none of ours)
std::string start_now();                    // the point where this player's side starts now, "" while that is not known
// The wait after a death, at the deploy screen: a press of Deploy before its end is kept, and carried out when it is over.
bool own_feet(float out[3]);                       // where the player's soldier stands, on foot; false: nowhere
void note_player(const uint8_t *base, bool seated); // each tick: whether they stand in the world, and the game's own count after a death
float deploy_wait();           // seconds left, 0 when there is no wait
bool keeps_deploy();           // the screen's doSpawn: true, not now, it is kept
bool kept_deploy();            // a press is kept
bool deploy_now(int *place);   // and is to be sent now, with the number of the place first (-1: the screen has said it itself)
void place_number(const std::string &start, int number); // flash_spawn.cpp: the game knows that place to start by this number: at the end of the wait, and again until the player is in the world

} // namespace bf::reborn::rush

namespace bf1943::match_rules
{
struct RoundCounter // match_rules.cpp: the round's two ticket counters
{
    uint32_t counter = 0;
    int team = 0;
    float tickets = 0;
    bool out = false;
};
std::vector<RoundCounter> round_counters(uint8_t *base);
} // namespace bf1943::match_rules

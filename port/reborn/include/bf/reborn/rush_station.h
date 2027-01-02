// The M-COM Station of Rush as an object of the game (docs/r2d/rush.md).
//
// Every Rush level gets a crate at each station, with its letter. It has three states, which the game's own destruction shows and
// sends to every player: at rest, armed, and gone. Three smaller objects at the same place have the same states and are seen in
// one of them alone: the glasses of its lamps, dark, while it is at rest; the charge on its lid while it is armed; and the burnt
// wreck when it is gone. Nothing but the rules of Rush changes any of them.
//
// Lamps that burn, and the fire after the blast, are effects of ours in the level. A player's game starts them by their names, by
// the clock of the alarm (game/rush_look.inc).
//
// The level's part (rush_station_level.cpp) knows archives alone and no game memory. The rest is in rush_station.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include <bf/reborn/rush_layout.h>
#include <bf/reborn/rush_rules.h>
#include <bf/runtime/context.h>

namespace bf1943::lvl // level_build.h
{
struct Archive;
struct OutEntry;
} // namespace bf1943::lvl

namespace bf::reborn::rush::station
{

// ---- the objects of a station, their states and the blast ----

// The states as the game counts them, and the health at which each begins. The game counts health with seven digits, so a hit
// is lost in the rounding of such numbers, however many come: a gun's 1,000, the 1,000,000 that a tank deals to a prop with
// every touch, the 10,000,000 of a house that falls. Each object has healths of its own, by which it is known.
enum State : int { kGone = 0, kLit = 1, kWhole = 2, kStates };
enum Object : int { kCrate = 0, kGlass, kCharge, kWreck, kObjects };
constexpr double health(int object, int state) { return state * 1e30 * (1 + object / 8.0); }
constexpr bool shown(int object, int state)
{
    return object == kCrate ? state != kGone : object == kGlass ? state == kWhole : object == kCharge ? state == kLit : state == kGone;
}
// The blast. Its harm is whole up to the inner radius and falls in a straight line to nothing at the outer one (metres). Of
// it a wall takes all and a soldier three tenths (the oil drum's material, "Large_explosion"): so soldiers die up to 6 m away
// and are not hurt beyond 12 m, and the houses beside it break. The game looks for whom it can hurt by the last number.
inline constexpr double kBlastInner = 3, kBlastOuter = 12, kBlastDamage = 520, kBlastSearch = 16;
// The hole that it leaves in the ground, metres across and deep. The wreck reaches deeper than that.
inline constexpr double kCraterWide = 5, kCraterDeep = 0.8;
// Sandbags this near to the station go down with it, also where something stands between them and the blast.
inline constexpr double kBagsFall = 5.2, kBagsHarm = 600;

// ---- in a player's game ----

// Its effects, by the names that it is started by: one flash of the lamps for each pace of the alarm (1 to 4 behind the name), the
// quick lamp at the antenna's tip, the place after the blast and the same later on.
inline constexpr const char *kFlash = "Effects/Rush/Station/Flash_", *kFlicker = "Effects/Rush/Station/Flicker";
// From afar a lamp is smaller than a dot of the screen, and a real one dazzles there all the same. So each effect of the lamps is
// there once for each of these distances (metres), as large as it has to be from there on. The game takes the one for its eye.
inline constexpr std::array<int, 4> kFrom = {0, 12, 25, 55};
inline std::string seen_from(const std::string &effect, double metres)
{
    size_t k = kFrom.size() - 1;
    while (k && metres < kFrom[k]) --k;
    return effect + "_" + std::to_string(kFrom[k]) + "m";
}
inline constexpr const char *kBurning = "Effects/Rush/Station/Burning", *kSmoking = "Effects/Rush/Station/Smoking";
// How the station at this place stands in the level: a matrix with its place in the last row. False: this game has not seen it
// armed or gone yet. The thread of the player's game alone.
bool stands(const Spot &at, std::array<float, 16> &out);

// ---- on the server ----

// After the rules of each tick: every station of the level gets the state that the round says. A blast is by the player who armed
// the station, as long as they are among `players`: whom it kills counts for them.
void keep(PPCContext &ctx, std::uint8_t *base, const Plan &plan, const Round &round, const std::vector<Who> &players);
void level_change(); // the level goes, and its stations with it

// ---- into a level ----

// Counts up whenever a level with the same pack and the same places would come out different.
inline constexpr int kRecipe = 4;

struct Place // of one station
{
    double x = 0, y = 0, z = 0, heading = 0; // on the ground, metres. Degrees from north (+z) to east (+x)
    bool b = false;                          // its letter: A or B
};

// The ground's height in metres at a place of the level.
using Ground = std::function<double(double x, double z)>;
// The ground of one of the game's levels, from its terrain archive. Empty when that cannot be read.
Ground ground_of(const std::filesystem::path &terrain);

// Puts the stations into a level that is ready to be written: `entries` are all its files, `folder` is its folder's name in
// lower case. `common` are the game's common files with their data, for the patterns of ours. With a ground the crates lie as
// it does, up to a slope of 6 degrees. `japanese`: Japan defends, and the stations' small words are in its language. False:
// nothing was changed, and `why` says what was not as known.
bool put(std::vector<bf1943::lvl::OutEntry> &entries, const std::string &folder, const std::vector<Place> &places,
         const bf1943::lvl::Archive &common, const Ground &ground, bool japanese, std::string &why);

// The model, its pictures and its collision, packed (port/reborn/data/rush/make_station.py), and a word that changes with them.
std::span<const std::uint8_t> pack();
const char *pack_word();

} // namespace bf::reborn::rush::station

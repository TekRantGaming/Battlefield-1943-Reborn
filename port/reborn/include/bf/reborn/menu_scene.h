// The main menu's live picture (docs/r2d/main-menu.md): a beach of Wake Island at sunrise, a soldier on it and planes over the
// sea. A second game draws it, hidden, in a match of its own on this PC, and this program shows its picture behind the menu.
// port/platform/split has the link between the two, port/app/src/bind_render_split.cpp the pictures.
//
// Without a scene every call here is one look at a number.
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>

namespace bf::reborn::menu_scene
{

// ---- the scene itself, by the map's own metres ----

constexpr float kSea = 213.4f;                             // the water's height
constexpr float kCamera[3] = {138.6f, 215.75f, 275.6f};    // the eye, as high as a man's
constexpr float kLooksAt[3] = {238.6f, 222.8f, 311.0f};    // what is in the picture's middle: the sea right of the sun
constexpr float kSoldier[3] = {141.4f, 216.2f, 277.65f};    // the player's mark, a little above the sand
constexpr float kFaces[3] = {136.49f, 216.2f, 272.12f};      // where he looks: a little past who sits before the screen, and so does his rifle
constexpr float kHour = 6.17f;                             // Daybreak's first light

// ---- the program that draws the scene ----

bool mine();       // this program is the scene
std::uint16_t match_port(); // of its own match: one that no other match of this PC looks for
// The camera stands: from now on the pictures are for the menu. One of them is kept, and a better one as the planes pass.
void tell_ready();
void board();  // paint the billboard from now on
// The file that its match writes when the soldier stands on the sand. Taken away for a new match.
std::filesystem::path stands_file(bool anew);
int kit();     // the soldier's class
float sound(); // how loud its sea and its planes may be now, 0 to 100: nothing while another page is up

// ---- the program with the menu ----

enum class Kind : std::uint32_t
{
    kOff = 0,
    kStill, // the last picture of the scene, kept on this PC
    kLive,
};
// Each picture of the menu: whether the main menu is up now, and what the player wants. It starts the scene, lets it rest while
// another page is up, and ends it when a match begins.
struct Now
{
    Kind kind = Kind::kOff;
    bool main_menu = false; // a page of the menu that has the scene behind it is on the window
    bool in_menus = false;  // some page of the menu is, and nothing loads
    float sound = 0;        // 0 to 100, by the player's own volumes
    bool resting = false;   // nobody has touched anything for kRest: 30 pictures a second are enough
    int kit = 1;            // the player's class, which the soldier has: 0 infantry, 1 rifleman, 2 scout
};
inline constexpr std::chrono::seconds kRest{120};
void look(const Now &now);
void picture_height(std::uint32_t height); // of the window, before the scene starts
void end();             // at once, and nothing of it is left: a match needs the card and the memory
bool resting(); // in the scene's program: as Now said
// The frame of the menu in which the scene, or its kept picture, was drawn behind a page: its panels have no old sky under them.
inline int behind_frame = -1;
float shown();          // 0 the menu's old backdrop, 1 the scene alone: it goes over within a second
std::string trouble();  // why there is no scene, or empty
bool runs();
// For the loading screen before the menu (menu/loading_page.inc).
bool expected();           // a scene is on its way, or would be as soon as the menu is there
bool refused();            // this card does not show its pictures: the kept one instead, and nobody waits
bool stands();             // its camera does, whatever page is up
void expect(double seconds); // how long it took on this PC the last time
float progress();          // of its loading, 0 to 1, by that
double took();             // once after each time that it stood: how many seconds it took; else 0
std::filesystem::path still(); // the picture kept from the last time; no file before the first
bool on_battery();             // now, and not at the start: a cable is pulled
bool window_in_front();        // the player is at our window: it is not minimised, and no other program's is over it
void note_front(bool front);   // what the window's events say of it (all systems but Windows, which is asked)
Kind for_this_pc();            // what a player gets who chose nothing, by this PC's card, memory and processor

} // namespace bf::reborn::menu_scene

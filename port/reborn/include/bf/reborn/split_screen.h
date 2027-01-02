// Split screen: two to four players on one PC, each with a game of their own, in one window (docs/r2d/split-screen.md).
//
// The first game has the window. It starts the others, hidden, gives each its part of the window and its player's controller or
// the keyboard and mouse, and draws their pictures beside its own. port/platform/split has the links between them and
// port/app/src/bind_render_split.cpp the pictures. Each of the others is "the second game" where it is spoken of itself.
//
// Players are numbered as they are called: 1 is the first game's, 2 to 4 have the others.
//
// Alone every call here is one look at a number.
#pragma once

#include <cstdint>
#include <string>

union SDL_Event;
struct SDL_Window;
struct SDL_Rect;

namespace bf1943
{
bool DeployScreenAgain(); // auto_join.cpp (patch 0128): the deploy screen, if it is up, is left and opened anew
}

namespace bf::reborn::split_screen
{

constexpr int kMost = 4;

enum class Layout : std::uint32_t
{
    kTopBottom = 0, // with three: a large one above, two small ones below
    kLeftRight,     // with three: a large one at the left
    kQuarters,      // four, or three with a free place
    kScreens,       // a monitor for each
};
Layout layout_of(const std::string &setting); // "top", "side", "quarters", "screens"
Layout fitting(Layout layout, int players);   // what it comes to with so many

bool first();  // this game shows others, or waits for their players
bool second(); // this game is one of the others
int number();  // this game's player, 1 to 4
int players(); // for so many the window is divided; 1 without a split screen

// At the program's very start, before the settings are used. False: this is a second game whose first one is gone or of
// another version, and the program ends.
bool begin(std::string *why);

// ---- the first game ----

// The window is divided for two, the first player's part from the next picture on. The game's own render scale is chosen when its
// renderer starts, so this is for the pages before the game, or for a program that starts again.
bool turn_on(Layout layout, std::string *why);
void turn_off(); // the other games are closed
bool set_players(int players, std::string *why); // 2 to 4. The games of those who are no longer meant are closed
void set_layout(Layout layout);
Layout layout();
// How many monitors the window may lie over: 1 where the system places no windows for a program (Wayland).
int monitors();
// The window's thread: in a match with a monitor for each the window lies over all of theirs. Null: it is where the settings say.
bool cover(SDL_Rect &place);
bool cover_changed();   // since the last call
void monitors_changed(); // another one is there, or one has gone
// The first player's monitor in a window that lies so: the middle of it, in the window. False for any other window.
bool main_monitor(const SDL_Rect &window, int &x, int &y);
// The part of the window that is nobody's, three players in quarters: left, top, width and height, by the size of this game's own.
bool free_place(float (&out)[4]);
// Who the window is for, told in each picture: everybody only in a match. Before it the first player's menu has all of it, or
// another's, while that player looks after a name and settings.
enum class View : std::uint32_t
{
    kHalves = 0,
    kFirst,
    kSecond,
};
void show(View view, int player = 2); // `player`: whose with View::kSecond
void alone(bool on);                  // in a match, and all the others' games are gone: the first player's picture is the whole window
View shown();
void match_size(SDL_Window *window, std::uint32_t *width, std::uint32_t *height); // the first's in a match; else left alone
std::uint32_t done(int player); // higher each time that player leaves the menu that was shown

// `player` from here on: 2 to 4. A game starts on a thread of its own: its folder is made ready first.
struct Player
{
    std::string name;   // empty: the one that it had, or "Player 2" by the number
    bool guest = false; // nothing is kept: no career, no rank
};
void know(int player, const Player &who); // for the next start of that game
void is_now(int player, const Player &who); // the same, and a game that runs starts again for it
void start(int player);
std::string name_of(int player); // as its own settings have it, or empty before the first start
double age(int player);          // seconds since its last start
enum class Second : std::uint32_t
{
    kNone = 0, // none was started, or it has ended
    kStarts,
    kMenu,
    kJoins,
    kPlays,
};
Second state(int player);
std::string trouble(int player); // why the last one did not start or ended by itself, or empty

// What is free on this PC now, in MB, for whoever thinks of one more game; 0: not known.
struct Room
{
    std::uint64_t memory = 0, card = 0;
    std::uint64_t promised = 0; // of `memory` with the file for swapping: what the system still gives at all
};
Room room();

// Whose the devices are. A controller goes by SDL's number.
constexpr std::uint32_t kNothing = 0, kKeyboardAndMouse = 0xFFFFFFFF;
void give(int player, std::uint32_t device);
std::uint32_t given(int player);
std::uint32_t of_first(); // the first player's own, or kNothing for whatever is not another's
std::string device_name(std::uint32_t device);
bool guest(); // the second game, whose player keeps nothing

// A device is taken by a press on it. While another player is asked for, the first game hears its own player's device
// alone. Who presses then starts that player's game.
enum class Asks : std::uint32_t
{
    kNobody = 0,
    kFirst, // and then player 2
    kSecond,
    kThird,
    kFourth,
};
void ask(Asks who, const Player &second = {}, bool first_has_controller = false); // the last: whose press asked for the other player
Asks asks();
void ask_as_before(const Player &second); // after a restart: the players' devices are known, if they are still there

// Where the first player plays, for the second game to follow: lines of the menu's own, empty for nowhere.
void tell_place(const std::string &place);

// ---- the second game ----

void tell_state(Second state);
bool hidden();    // nobody sees this game's menu, so no press is for it
void tell_done(); // its player is through with the menu
// The team the first player is in, told when both want to be in one. 0: whatever the server says.
void tell_team(int team);
int wanted_team();
std::string place(std::uint32_t *number); // another number for each that was told

// ---- both, for whoever reads SDL's devices itself ----

bool mine(std::uint32_t controller); // it is this game's
bool keys_mine();                    // the keyboard and the mouse are

// All of this game's controllers together, as XInput has them.
struct Controller
{
    std::uint16_t buttons = 0;
    std::uint8_t left_trigger = 0, right_trigger = 0;
    std::int16_t sticks[4] = {}; // left to the right, left up, right to the right, right up
};
bool read_controllers(Controller &out); // for the window's thread, where the game itself reads none. False: there is none

// All games come out of the same speakers, so what sounds on at one place of the world, for everybody alike, sounds in one of them:
// that of the player who is nearest to it. `camera`: this player's place, or null while they are in no match. `places`: x and z of
// two such things, for all games the same two. A bit for each that this game sounds; all of them without a split screen.
std::uint32_t sounds_here(const float *camera, const float (&places)[2][2]);

// The window's loop. `pass` once in each round; `take` true: the event is the other player's and was handed over.
void pass(SDL_Window *window);
bool take(const SDL_Event &event, SDL_Window *window);
// The window's calls for the mouse, when the window is not this game's own to set. True: it was told to the first game.
bool hold_mouse(bool on);
bool show_cursor(bool on);
bool take_text(bool on);

// Before the program starts itself again. True in the second game: it has only to end, and the first starts it. The first
// comes back in a split screen when it is in one, or as `next_start` said ("top", "side", "quarters", "screens", or empty for one player).
bool starts_again();
void next_start(const std::string &layout, int players, bool by_controller); // the last: whose button is down is the first player's
// What the half height of a player's view (its tangent) is multiplied by. Beside each other a half of 960 x 1080 would show
// 50 degrees from side to side: 65 are wanted at the game's own setting, `own` being the setting's tangent. Else 1.
double taller_view(double aspect, double own);
bool asks_in_menu();    // a start that goes on where the split screen's page was left
bool to_ask_in_menu(); // once after such a start: the menu asks for the players
void start_as_asked(); // BF_SPLIT_AT_START and BF_SPLIT_PLAYERS, for a test
void end();            // the program ends

} // namespace bf::reborn::split_screen

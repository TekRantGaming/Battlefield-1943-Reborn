// Split screen: what the first game and the second one have in common (docs/r2d/split-screen.md).
//
// The first game starts the second one, hidden, and shows its picture beside its own. The two are programs of their own with a
// player's folder each. Between them there is one small block of shared memory, and a way for the second to hand its
// pictures' memory over: on Windows the first takes the handles out of the second's process, on Linux they go through a
// socket that the first made.
//
// The second never outlives the first, however that one ends: Windows ends it with a job object, and on both systems a thread
// of the second watches the first (a process handle, or the socket's end).
//
// Host C++20. Nothing of the game, of Vulkan or of Reborn.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace bf::split
{

constexpr std::uint32_t kMagic = 0x53504C54, kVersion = 8;
constexpr std::uint32_t kPictures = 4;

// What the second may do with a picture's memory, and the first.
enum class Hands : std::uint32_t
{
    kFree = 0,   // the second may draw into it
    kDrawn = 1,  // the second's card works at it
    kReady = 2,  // whole, and nobody has it
    kTaken = 3,  // the first's card reads it
};

// The pictures that the second made. They are the ones of `made` when that is even and the same before and after the read.
struct Made
{
    std::uint32_t width = 0, height = 0, format = 0, usage = 0;
    std::uint32_t kind = 0;        // how the memory is handed over (pictures.h)
    std::uint32_t memory_type = 0; // the second's choice: the same card has the same list
    std::uint64_t bytes = 0;
    std::uint64_t memory[kPictures] = {};  // Windows: a handle in the second's process. Linux: a number of `give`
    std::uint64_t semaphore = 0;           // the same, for the trial that waits on the card
    std::uint8_t device[16] = {}, driver[16] = {}; // whose memory it is
};

// The second player's controller (pads.h). The first game reads every controller of the PC, and the second one gets its own from here:
// so it needs no focus, no controller is open twice, and nobody has to find the same one in two programs.
struct PadState
{
    std::uint32_t connection = 0; // another number for each time one was given; 0: there is none
    std::uint16_t vendor = 0, product = 0, type = 0;
    std::uint8_t wireless = 0, touchpad = 0, gyro = 0, accelerometer = 0, light = 0, trigger_motors = 0;
    std::uint32_t has = 0; // its buttons, by SDL_GamepadButton
    char name[96] = {};
    std::uint32_t buttons = 0;
    std::int16_t axes[6] = {}; // by SDL_GamepadAxis, a trigger 0 to 32767
    struct Finger
    {
        std::uint32_t down = 0;
        float x = 0, y = 0, pressure = 0;
    } fingers[2];
    float turn[3] = {}, pull[3] = {}; // the gyroscope's and the accelerometer's last
    std::uint64_t turn_at = 0, pull_at = 0;
};
struct Pads
{
    std::atomic<std::uint32_t> written; // odd while `state` is written
    PadState state;
    // What the second game wants of it.
    std::atomic<std::uint32_t> rumble, trigger_rumble; // low or left in the lower half
    std::atomic<std::uint32_t> light;                  // 0x01RRGGBB, 0: nothing asked
    std::atomic<std::uint32_t> sensors;                // 1: they are wanted
    std::atomic<std::uint32_t> effects;                // goes up with each of `effect`, odd while it is written
    std::uint32_t effect_size;
    std::uint8_t effect[128]; // SDL_SendGamepadEffect: a DualSense's triggers
};

// What the window's keyboard and mouse send, while they are the second player's: an event of SDL without its pointers. One
// thread of the first writes, one of the second reads.
struct Moves
{
    static constexpr std::uint32_t kRoom = 512, kBytes = 128;
    struct Move
    {
        std::uint32_t type;
        std::uint8_t event[kBytes];
        char text[32];
    };
    std::atomic<std::uint32_t> written, read;
    Move moves[kRoom];
};

// Both programs are ours and of one build, so a plain struct will do. All numbers that both use are lock free.
struct Block
{
    std::uint32_t magic, version, size, reserved;
    // The first's.
    std::atomic<std::uint32_t> first_pid;
    std::atomic<std::uint32_t> want_width, want_height, want_format; // of the second's picture; 0: none is shown now
    std::atomic<std::uint64_t> taken;                                // the number of the newest picture it took
    std::atomic<std::uint64_t> first_beat;                           // goes up with each of its frames
    std::atomic<std::uint32_t> asks;                                 // bits of Ask
    std::atomic<std::uint32_t> focused;                              // the window has the focus
    std::atomic<std::uint32_t> mouse_given;                          // the keyboard and the mouse are the second's
    std::atomic<std::uint32_t> place; // where the first plays: odd while `where` is written, and higher with each
    char where[2048];
    std::atomic<std::uint32_t> view; // View of screen.h
    std::atomic<std::uint32_t> player, players, layout; // which one this is (1 to 3), of how many, and Layout of screen.h
    std::atomic<std::uint32_t> resting; // nobody is at the menu: its scene may be drawn at half the pace
    std::atomic<std::uint32_t> sound; // how loud the menu's scene may be, 0 to 100 (scene.h)
    std::atomic<std::uint32_t> team; // the one it wants the second in, its own there; 0: none, or not known yet
    std::atomic<std::uint32_t> scaled; // its upscaler's settings: odd while `scaling` is written, and higher with each change
    char scaling[768];
    std::atomic<std::uint32_t> sounds; // what of the world sounds in this game: a bit for each thing, and over them a number that goes up while the first's match runs
    // The second's.
    std::atomic<std::uint32_t> second_pid;
    std::atomic<std::uint32_t> state; // Second
    std::atomic<std::uint32_t> again; // the second ends to be started once more
    std::atomic<std::uint32_t> done;  // higher with each time its player leaves the menu that was shown
    std::atomic<std::uint32_t> holds_mouse, shows_cursor, takes_text; // what it asks of the window for its mouse and keyboard
    std::atomic<std::uint64_t> shown; // the number of its newest picture that is whole
    std::atomic<std::uint32_t> made;  // odd while `pictures` is written
    Made pictures;
    std::atomic<std::uint32_t> hands[kPictures]; // Hands
    std::atomic<std::uint64_t> number[kPictures];
    Pads pads;
    Moves moves;
    std::atomic<std::uint64_t> ears; // where its player hears from, x and z as two floats; 0: they are in no match
};
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);

enum Ask : std::uint32_t
{
    kAskEnd = 1, // the second closes as its window's cross would do
};

enum class Second : std::uint32_t
{
    kStarts = 0,
    kMenu,    // the game runs, no match
    kJoins,
    kPlays,
    kEnds,
};

// The environment variable in which the second program finds the first.
constexpr const char *kWord = "BF_SPLIT_LINK";

class Link
{
public:
    Link() = default;
    Link(const Link &) = delete;
    Link &operator=(const Link &) = delete;
    ~Link();

    // The first program's part. `make` before `start`.
    bool make(std::string *error);
    struct Start
    {
        std::string program;                                    // this one's own path when empty
        std::vector<std::string> words;                         // its command line behind the program
        std::vector<std::pair<std::string, std::string>> env;   // added to ours, or in the place of ours; an empty value takes it out
        std::function<bool(const std::string &)> drops;         // names of our environment that it does not get
        std::string folder;                                     // to run in; ours when empty
        bool below_normal = false;
    };
    bool start(const Start &what, std::string *error);
    bool runs();       // whether the second program is alive
    int exit_code() const { return exit_code_; } // of one that has ended, or -1
    // Asks it to close, waits so long, then ends it.
    void end(int wait_ms);

    // The second program's part: whether this program is one, and its link.
    static bool is_second();
    bool open(std::string *error);

    Block *block() const { return block_; }
    std::uint32_t second_pid() const { return pid_; }

    // A picture's memory or a semaphore, from the second to the first. `native`: a handle of Windows, or a file descriptor.
    // `give` returns the number to put into Made. The first gets a handle or descriptor of its own, which it closes or hands to
    // Vulkan.
    std::uint64_t give(std::uint64_t native);
    bool take(std::uint64_t given, std::uint64_t &native);
    static void close_native(std::uint64_t native);

private:
    void drain();
    Block *block_ = nullptr;
    std::uint32_t pid_ = 0;
    int exit_code_ = -1;
    bool first_ = false;
    [[maybe_unused]] std::uint64_t mapping_ = 0;
#if defined(_WIN32)
    void *process_ = nullptr, *job_ = nullptr;
    std::string name_;
#else
    int memory_ = -1, ours_ = -1, theirs_ = -1;
    std::uint64_t gives_ = 0;
    std::vector<std::pair<std::uint64_t, int>> got_;
#endif
};

} // namespace bf::split

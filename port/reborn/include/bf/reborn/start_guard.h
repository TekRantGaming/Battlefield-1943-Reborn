// A start in spite of a broken overlay (start_guard.cpp, docs/r2d/pc.md).
//
// Overlays and recorders (RivaTuner's, OBS', Steam's, Epic's and more) put a layer of theirs between a game and the
// graphics card's driver. One that fails there ends the game at its first picture, at every start, and the player can
// only guess why: Reborn knows of one whose game ended so 8 times out of 8.
//
// So a note goes to the disk before the first pictures, and away again when enough of them were shown. After a crash in
// between, or after two starts that just ended there:
//   1. The next start goes without the layers of other programs. When it ends early too, nothing is known, and all
//      begins anew.
//   2. The one after a good one has them again. When that is good, too, it was something else, and all is forgotten.
//   3. When it ends early once more, they stay off, until they, the game or the card's driver are another version, or
//      the player says so, or a start without them ends early.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace bf::reborn
{

class StartGuard
{
public:
    // Each has a Vulkan device and pictures of its own, one after the other.
    enum class Part
    {
        pages, // before the game
        game,
    };

    struct Layer // of another program
    {
        std::string name;   // as Vulkan's loader has it
        std::string stamp;  // another one after an update
        bool active = true; // Steam's do nothing in a game that it did not start
    };
    struct Installed
    {
        std::vector<Layer> layers;
        std::string driver; // another one after an update of the card's
    };
    // The layers, as far as Vulkan's loader can leave them out.
    struct Layers
    {
        std::function<Installed()> installed;
        // From the next Vulkan instance on. None: all are there again.
        std::function<void(const std::vector<std::string> &names)> leave_out;
    };

    // `crashes` is the folder of the crash reports, `program` tells this version of the program from another one.
    StartGuard(std::filesystem::path file, const std::filesystem::path &crashes, std::string program, Layers layers);
    ~StartGuard();

    void begins(Part part);  // its Vulkan instance is made next
    void picture(Part part); // one was shown. Any thread
    void ends(Part part);    // by our own code
    // Its device could not be made. True: once more, without the layers.
    bool refused(Part part);

    // For the player: the programs whose layers this start goes without. Once for each start that tries it, and once
    // when they stay off.
    struct News
    {
        std::string programs; // "": nothing to say
        bool stay_off = false;
    };
    News news();
    void use_again(); // the player's wish: with them from the next start on. All begins anew

private:
    enum Mode
    {
        kWith,
        kTrial, // step 1
        kAgain, // step 2
        kOff,   // step 3
    };
    struct Text // of the file
    {
        std::string words;
        std::uint64_t number;
    };

    void read();
    void look_locked();
    void judge_locked(const Installed &now);
    bool same_locked(const Installed &now) const;
    bool try_without_locked(int part, const Installed &now);
    void forget_locked();
    void leave_out_locked();
    std::string programs_locked() const;
    Text text_locked();
    void write(const Text &text);
    void write_later_locked(int part);

    const std::filesystem::path file_;
    const std::string program_;
    const Layers layers_;

    std::mutex mutex_; // for what follows, which is what the file holds
    std::array<int, 2> failed_{}; // starts in a row that ended before their pictures, for each part
    int mode_ = kWith;
    int part_ = 0;             // which one ended early with them
    bool good_ = false;        // this start showed the pictures of that part
    bool told_ = false;        // the player knows that they stay off
    bool in_use_ = false;      // this start says something about the layers
    std::vector<Layer> about_; // which ones
    std::string versions_;     // of the program and the card's driver then

    std::uint64_t texts_ = 0;
    std::atomic<bool> news_{false};

    std::mutex disk_;
    std::uint64_t written_ = 0;                 // the newest text on the disk
    std::array<std::atomic<int>, 2> missing_{}; // pictures until a part counts as good
    std::array<std::thread, 2> writers_;
};

// The one of the program, for Reborn's menu.
void set_start_guard(StartGuard *guard);
StartGuard *start_guard();
// The layer's program as the player knows it. "": it belongs to the card's driver, or the picture needs it.
std::string overlay_name(std::string_view layer);

} // namespace bf::reborn

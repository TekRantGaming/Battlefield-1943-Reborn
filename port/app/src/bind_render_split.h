// Split screen in the present (docs/r2d/split-screen.md): the first game draws itself into its own part of the window and
// copies the pictures of the others, up to three, into theirs; those have no window to show anything in, and hand their pictures
// to the first. port/platform/split/screen.h says which of them this program is, and alone none of this is made.
//
// The thread that shows, with the session's lock wherever something is recorded.
#pragma once

#include "bind_render.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "platform/split/even.h"
#include "platform/split/screen.h"
#include "renderer/features/present/src/passes.h"
#include "renderer/features/split/pictures.h"

namespace bf::app::render
{

namespace split_backend = bf::render::backend;

// The second game's picture is a page now, laid over the first game's: it begins as nothing at all.
bool split_page();
inline constexpr float kNothing[4] = {0.0f, 0.0f, 0.0f, 0.0f};

// The first game's part of a frame.
class SplitFirst
{
public:
    ~SplitFirst() { stop(); }
    void start(split_backend::Device &device);
    void stop(); // the card is through with every frame
    // The whole window becomes dark, and `target` this game's part of it, which begins at the window's first pixel.
    void before(VkCommandBuffer commands, bf::render::present::Passes &passes, bf::render::present::PassTarget &target);
    // What this game's menus are drawn into: `own`, or the whole window where `own` cannot say it (split::over_all).
    const bf::render::present::PassTarget &menus(const bf::render::present::PassTarget &own) const { return over_all_ ? target_ : own; }
    const bf::render::present::PassTarget &whole() const { return target_; }
    // This game's part of whole(), when it does not begin at the window's corner. Null: `own` is it.
    const split::Part *apart() const { return over_all_ && (mine_.x || mine_.y) ? &mine_ : nullptr; }
    // The others' pictures beside it. `image` is what `target` was a part of, whole and drawn into.
    void after(VkCommandBuffer commands, VkImage image);
    void submitted(u64 point);
    void not_shown(); // the frame has no picture: the second game goes on
    // With no lock held, after a frame: while the card owes one of the others a picture that is as old (port/platform/split/even.h).
    void let_others();
    // For the log, since the last call: the pictures of all others, how often this game waited for them, and how long in all.
    struct Share
    {
        std::array<u64, split::kMostPlayers> pictures{};
        u64 waits = 0;
        double ms = 0.0;
    };
    Share share();

private:
    struct Other
    {
        bf::render::split::Taker taker;
        bool made = false, told = false;
        int taken = -1;
        split::Even even;
        bool beaten = false; // the beat of the next frame was given
        u64 share_from = 0;
    };
    void show_other(VkCommandBuffer commands, VkImage image, Other &other, int player);
    split_backend::Device *device_ = nullptr;
    Other others_[split::kMostPlayers]; // the first is this game: unused
    bf::render::present::Passes *passes_ = nullptr; // of the frame that is recorded
    bf::render::present::PassTarget target_;        // the whole window
    u32 width_ = 0, height_ = 0;
    bool over_all_ = false;
    split::Part mine_;
    void look_at_card(); // now and then, how much of its memory is free
    u64 question_ = 0;
    std::chrono::steady_clock::time_point asked_{};
    Share share_;
};

// The second game's.
class SplitSecond
{
public:
    ~SplitSecond() { stop(); }
    bool start(split_backend::Device &device, std::string *error);
    void stop();
    // The next picture to draw into, or false: the first has them all, or it has no size for us yet.
    bool begin(VkCommandBuffer commands, bf::render::present::PassTarget &target);
    void end(VkCommandBuffer commands);
    void submitted(u64 point);
    // With no lock held: until the card is through with the picture two back, and until the first game has begun another
    // frame, but 50 ms at the longest.
    void wait();

private:
    void tell();
    void copy_still(VkCommandBuffer commands); // of the menu's scene, when it asked for one
    void give_still();
    split_backend::Device *device_ = nullptr;
    bf::render::split::Maker maker_;
    split_backend::Allocator still_memory_;
    split_backend::Buffer still_;
    bool still_made_ = false;
    u64 still_point_ = 0; // the submit that copies it; ~0 while that is still recorded
    u32 still_width_ = 0, still_height_ = 0;
    VkFormat still_format_ = VK_FORMAT_UNDEFINED;
    int drawn_ = -1;
    u64 before_ = 0, last_ = 0, beat_ = 0;
    bool told_ = false;
    std::mutex lock_;
    std::condition_variable wakes_;
    u64 given_ = 0;
    bool ends_ = false;
    std::thread teller_; // tells the first of each picture that the card is through with
};

// The main menu's live picture (port/platform/split/scene.h): the picture of the program that draws it, over the whole window
// and under the menu.
class MenuScene
{
public:
    ~MenuScene() { stop(); }
    void start(split_backend::Device &device);
    void stop(); // the card is through with every frame
    // Into a target of this size and format, whole and in VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL before and after.
    void draw(VkCommandBuffer commands, VkImage image, const bf::render::present::PassTarget &target, i32 x = 0); // so far from the left
    void submitted(u64 point);

private:
    split_backend::Device *device_ = nullptr;
    bf::render::split::Taker taker_;
    bool made_ = false, told_ = false;
    int taken_ = -1;
};

// What the second game draws its pictures with before the first has said it: no picture is made then.
VkFormat split_format();

} // namespace bf::app::render

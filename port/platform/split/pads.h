// Split screen: the second player's controller, from the first game to the second (link.h, docs/r2d/split-screen.md).
//
// The first game has the window and the focus, so it reads every controller as ever, by SDL. The one that the second player
// took it keeps out of its own game and hands on here. In the second game it is one of SDL's virtual controllers with the real one's
// name, maker and buttons, so everything that reads controllers there works as it is: buttons and sticks, the pictures of
// the buttons, rumble, the light, the touch pad, the gyroscope and a DualSense's triggers.
//
// Host C++20 with SDL 3. The thread of the window.
#pragma once

#include "link.h"

#include <SDL3/SDL.h>

namespace bf::split
{

// The first game's part.
class PadSender
{
public:
    explicit PadSender(Pads &to) : to_(to) {}
    ~PadSender() { set(0); }
    // Whose controller it is from now on, by SDL's number, 0: nobody's.
    void set(SDL_JoystickID id);
    SDL_JoystickID id() const { return id_; }
    // After SDL's events, once a frame at least: its state goes over, and what the second game wants of it comes back.
    // False when it was pulled out.
    bool pass();

private:
    Pads &to_;
    SDL_JoystickID id_ = 0;
    SDL_Gamepad *pad_ = nullptr;
    PadState state_;
    std::uint32_t connections_ = 0, rumble_ = 0, trigger_rumble_ = 0, light_ = 0, sensors_ = 0, effects_ = 0;
};

// The second game's part. `hide_real_ones` comes before SDL's controllers are started.
class PadMirror
{
public:
    explicit PadMirror(Pads &from) : from_(from) {}
    ~PadMirror() { detach(); }
    static void hide_real_ones(); // on Windows. On Linux whoever opens one asks SDL_IsJoystickVirtual
    // Once a frame: a controller given, taken away or another one. Its state follows with SDL's own events.
    void look();
    SDL_JoystickID id() const { return id_; }

private:
    bool read(PadState &out) const;
    void attach(const PadState &now);
    void detach();
    void update();
    Pads &from_;
    SDL_JoystickID id_ = 0;
    SDL_Joystick *stick_ = nullptr;
    PadState last_;
    std::uint32_t connection_ = 0;
};

} // namespace bf::split

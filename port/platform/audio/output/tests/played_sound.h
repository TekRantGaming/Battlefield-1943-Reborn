// Sound devices that a test plays, under SDL's own code: a sound driver in the place SDL keeps for one
// (SDL_AUDIO_DRIVER_PRIVATE). They come, go, refuse to open, fail and take the default's place when the test says so,
// as Windows' devices do for SDL's WASAPI driver. Nothing is heard and no device of the PC is touched.
#pragma once

#include <SDL3/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PLAYED_MOST 4

typedef struct PlayedDevice {
    char name[64];
    int freq;      // the device's own format: SDL turns the stream into it, as with WASAPI's mix format
    int channels;
    int frames;    // one buffer
    int open_ms;   // how long opening takes
    SDL_AtomicInt there;    // the system lists it
    SDL_AtomicInt refuses;  // another program holds it: it does not open
    SDL_AtomicInt opens;    // times it opened, did not open, closed
    SDL_AtomicInt refused;
    SDL_AtomicInt closes;
    SDL_AtomicInt silent;   // buffers in a row without a sound, 0 while one plays
    SDL_AtomicInt sounding; // buffers with a sound since the test set it to 0
    SDL_AtomicInt turns;    // times the first channel went from below 0 to above it, since the test set it to 0
    SDL_AtomicInt played;   // sample frames that went with them
} PlayedDevice;

extern PlayedDevice played_devices[PLAYED_MOST];
extern int played_default;  // -1: none. Read when SDL's sound starts

// A device appears or vanishes while SDL's sound runs, and the system names another default (-1: it says nothing).
void played_plug(int n, int new_default);
void played_unplug(int n, int new_default);
// The system names another default device.
void played_set_default(int n);

#ifdef __cplusplus
}
#endif

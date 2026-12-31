// The XAM apps the game talks to through XMsg, as ReXGlue answers them: the Xbox LIVE base app 0xFC
// (`src/kernel/xam/apps/xlivebase_app.cpp`), the XGI app 0xFB (`xgi_app.cpp`) and of the XMP app 0xFA (`xmp_app.cpp`)
// the one message the game sends, 0x0007001B (task T-0174). ReXGlue's app manager sends a synchronous and an
// asynchronous message to the same answer (`src/system/xam/app_manager.cpp`), so one table serves
// XMsgInProcessCall and XMsgStartIORequest.
//
// Most messages only log there and give a fixed result. What a message writes to guest memory is written here
// the same way. XGI 0x000B0008 (XGIUserWriteAchievements) unlocks achievements in ReXGlue's kernel state, which
// Reborn's achievement code watches, so it stays with ReXGlue's app (app_answer returns false). So does every
// other message of the XMP app and every message of the XAM app 0xFE: the game sends none of them in the recorded
// scenarios (swarm/reports/T-0174.md), and ReXGlue's XMP app keeps a state (playlists, the playback client) that
// they change.
#pragma once

#include <cstdint>

namespace bf::net::xnet {

constexpr uint32_t app_xmp = 0xFA;
constexpr uint32_t app_xgi = 0xFB;
constexpr uint32_t app_xlive_base = 0xFC;
constexpr uint32_t app_xam = 0xFE;
constexpr uint32_t xgi_write_achievements = 0x000B0008;
constexpr uint32_t xmp_get_playback_controller = 0x0007001B;

// ReXGlue's XMP app sleeps this long in XMPGetPlaybackController when the calling thread is not the title's main
// thread (its guard against a game that asks in a tight loop).
constexpr uint32_t xmp_poll_pause_ms = 10;

// How ReXGlue's app treats a message, for the trace and the log.
enum class AppMessage {
    known,    // a message of its switch
    unknown,  // the default case: "Unimplemented ... message", X_E_FAIL
};

// The answer of app 0xFC, 0xFB or 0xFA to `message` with `buffer` and `length`, with the writes to guest memory
// ReXGlue's app makes. False (nothing written) when the message or the app is left to ReXGlue. `pause_ms`, when
// given, gets how long ReXGlue's app then sleeps if the caller is not the title's main thread (0: no sleep); the
// caller does that sleep (Runtime::sleep_unless_main_thread) before it returns the result.
bool app_answer(uint8_t *base, uint32_t app, uint32_t message, uint32_t buffer, uint32_t length, uint32_t *result,
                AppMessage *kind, uint32_t *pause_ms = nullptr);

}  // namespace bf::net::xnet

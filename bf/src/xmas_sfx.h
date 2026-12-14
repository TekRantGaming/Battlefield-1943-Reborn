// The Christmas event's recorded sound effects (13 Dec 2026, TekRantGaming: "go online and find appropriate sound
// effects for us to use so that we're not using the placeholder made up ones"): CC0 recordings, cut and levelled by
// tools/xmas_sounds.py into data/christmas/sounds/<name>.mp3 (their sources in that folder's NOTICE.md).
//
// Each mode's sounds (xmas_boss_client.cpp, xmas_coral_client.cpp, xmas_presents_client.cpp) and the event's own
// (christmas_audio.cpp) take the recording when it is there and make their old sound in code when it is not, so a
// game without the folder sounds as before. BF_XMAS_MADE_SOUNDS=1 (tests) keeps the made ones.
#pragma once

#include <vector>

namespace bf1943::xmas_sfx {

// The recording `name` as mono 48 kHz floats with its loudest sample at `peak` (the made sound's own peak, so the mix
// stays as it was). False, and `out` left as it is, when the file is missing or unreadable (logged once a name).
bool Load(const char* name, float peak, std::vector<float>& out);

// How loud (0 to 1) a sound of the event's is heard `dist` metres from where it happens, `reach` the distance past which
// it is not heard at all (TekRantGaming's 0.4.8.10-test4 play, 14 Dec 2026: "I shouldn't be able to hear a player at
// the other side of the map popping a balloon ... I should only hear all of these sounds when I am actually close to
// the sound"). Full within an eighth of the reach (at least 10 m), then as the air carries it (half as loud each
// doubling of the distance), and faded out to nothing over its last 40%. Until then each mode's sounds fell as
// 1 / (1 + distance / (reach / 2)) and were cut only below 4% (a gift's pop past 3.6 km, Coral Sea's whole map): a
// pop at 1 km still played at 14%, and 62 bots' pops and bangs were heard all over. BF_XMAS_SOUND_REACH_OLD=1
// (tests): that fall again (`old_near` its start: 40 m for Air Raid and Present Run, 60 for the boss's; `old_reach`
// the reach it had then, when not `reach`: the boss's were all 840).
float Falloff(float dist, float reach, float old_near = 40.0f, float old_reach = 0.0f);
// BF_DEV_XMAS_SOUND_LOG=1 (tests): each mode logs each sound from a place, its distance and how loud it was heard.
bool LogSounds();

}  // namespace bf1943::xmas_sfx

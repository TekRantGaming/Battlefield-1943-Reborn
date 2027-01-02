// The names of the two sides on the Isle of Arran (docs/r2d/sides.md): what the game's own screen says there, and ours.
// The game finds each of its texts by a number (game/rush_ui.inc). Here stands which text of ours goes in the place of which; the
// other languages stand in menu/sides_words.inc.
#pragma once

#include <cstdint>

#ifndef N_
#define N_(s) s
#endif

namespace bf::reborn::sides
{

struct Word
{
    std::uint32_t number;
    const char *text;
};
inline constexpr Word kWords[] = {
    {0x423D501C, N_("BRITISH ARMY")},          // USMC, under the ticket bar until the first start
    {0xB853C0AE, N_("GERMAN ARMY")},           // IJN
    {0x46FA6E3D, N_("BRITISH ARMY HAS")},      // MARINES HAVE
    {0xE35230C7, N_("GERMAN ARMY HAS")},       // IMPERIAL NAVY HAS
    {0x470710CC, N_("BRITISH ARMY CAPTURED")}, // MARINES CAPTURED, a flag's name follows
    {0xE35ED356, N_("GERMAN ARMY CAPTURED")},  // IMPERIAL NAVY CAPTURED
    {0x49B670A3, N_("British Army:")},         // United States Marine Corps:
    {0xB82273AD, N_("German Army:")},          // Japanese Imperial Navy:
    {0x54E4594F, N_("BRITISH ARMY (blue)")},   // US MARINES (blue)
    {0xF3264159, N_("GERMAN ARMY (blue)")},    // IMPERIAL NAVY (blue)
    {0x6072011A, N_("BRITISH CARRIER")},       // USMC CARRIER
    {0xECA51224, N_("GERMAN CARRIER")},        // IJN CARRIER
    {0x890321AB, N_("BRITISH BASE")},          // ALLIED BASE; German and Japanese say there whose it is
    {0x79278F75, N_("GERMAN BASE")},           // AXIS BASE
    {0xE6618EB7, N_("BRITISH ARMY WINS!")},    // MARINE CORPS WINS!
    {0xB28D77DC, N_("BRITISH ARMY LOSES!")},   // MARINE CORPS LOSE!
    {0xFBBB2901, N_("GERMAN ARMY WINS!")},     // IMPERIAL NAVY WINS!
    {0x731A5B66, N_("GERMAN ARMY LOSES!")},    // IMPERIAL NAVY LOSES!
};
inline constexpr int kHowMany = int(sizeof(kWords) / sizeof(kWords[0]));

// Its place in kWords, or -1.
constexpr int word_of(std::uint32_t number)
{
    for (int k = 0; k < kHowMany; ++k)
        if (kWords[k].number == number) return k;
    return -1;
}

// The German squads: the letters as the German army spelled them over the radio then.
inline constexpr const char *kGermanSquads[24] = {"Anton", "Berta", "Cäsar", "Dora", "Emil", "Friedrich", "Gustav", "Heinrich", "Ida", "Julius", "Konrad", "Ludwig",
                                                  "Martha", "Nordpol", "Otto", "Paula", "Quelle", "Richard", "Siegfried", "Theodor", "Ulrich", "Viktor", "Wilhelm", "Xanthippe"};

} // namespace bf::reborn::sides

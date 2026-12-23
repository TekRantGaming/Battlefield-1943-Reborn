// The original game's ranks and awards (TekRantGaming, 21 Dec 2026: "as much of the original game that you can find that
// we haven't been utilising properly"): the 50 ranks and the points each needs, the 24 postcards and 24 stamps with the
// career values that count towards them, read from the game's own tables (gamedata pointsystemparams, mp_awards).
// Their names, requirements and pictures are the player's own game files' (build_overlay-00.fbrb has the text in our six
// languages, ondemand_awards-00.fbrb the pictures): shader_prep.cpp writes them into the user's cache with the menu art,
// career_text.tsv and award_*.png. Nothing of them ships.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace bf1943::career {

constexpr int kTopRank = 50;  // rank 0 is Recruit

int RankOf(double score);
int PointsFor(int rank);  // the score a rank starts at (0 for Recruit)
// How far `score` is from its rank to the next (0 to 1), and the points left (0 at the top).
float ToNext(double score, long long& left);
std::string RankName(int rank);  // "Private Bronze" in the menus' language; "Rank 7" while the game's text is not there

using Values = std::map<std::string, double>;  // a career's values by their own names

struct Award {
  const char* code;     // p5, s13, op2: <code>_00 is the times earned, <code>_01 when it was last
  const char* text;     // its text keys without _NAME and _REQ
  const char* picture;  // in the awards archive, after awards/images/
  int points;           // what one stamp gives (postcards: 0)
  struct Need {
    const char* value;
    int count;
  } needs[3];           // what a postcard counts, each to its own number (none: earned within a round)
  bool Stamp() const { return points > 0; }
};
std::span<const Award> Awards();

std::string AwardName(const Award& a);
std::string AwardText(const Award& a);     // what it takes
std::string AwardArt(const Award& a);      // the name of its picture in the menu art ("award_p5")
// The medal the HUD's message is about, by its code or its text's key or words; null for none of the 48 (a rank).
const Award* AwardFrom(const std::string& what);
int Times(const Award& a, const Values& v);
// How far a postcard is, over its needs together; false when nothing is counted towards it.
bool Progress(const Award& a, const Values& v, double& have, double& need);
long long LastTime(const Award& a, const Values& v);  // when it was last earned (Unix time), 0 not known

// The game's own words by their key ("STAMPS"), in the menus' language, else in English; empty while they are not there.
std::string GameWord(const char* key);
// The words above out of a language's table of the game (shader_prep.cpp): lines "code, key's number, text".
std::string WordsFrom(const std::string& code, std::span<const uint8_t> normal, std::span<const uint8_t> histogram);

}  // namespace bf1943::career

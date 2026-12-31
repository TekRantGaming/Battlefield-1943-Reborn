// Our menus in six languages (TekRantGaming, 1 Dec 2026: "Once the player picks a language, both the game and our
// launcher/menus must show that language from then on"). The six are the ones the game itself has text for
// (build_overlay-00.fbrb language_<name>_normal.bin): English, French, German, Italian, Spanish and Japanese.
//
// One setting holds the choice: the console's language as the runtime gives it to the game (the cvar user_language,
// XCONFIG_USER_LANGUAGE: English 1, Japanese 2, German 3, French 4, Spanish 5, Italian 6; 0 the PC's own). The game
// reads it when it starts; our menus follow it at once (lang::SetCurrent).
//
// Every player-facing string of ours is written in English in the source, inside TR("...") (or TRF("...", args) for
// a fmt pattern, or N_("...") where a table holds it and TR is applied where it is drawn). The English text is the
// key: bf/lang/<code>.json holds each language's text for it, tools/lang_tool.py makes lang_strings.inc from them and
// checks that every key has its five translations with the same {} fields. A key without a translation shows in
// English (and a dev build logs it once).
#pragma once

#include <string>
#include <string_view>
#include <utility>

#include <format>

namespace bf1943::lang {

enum class Lang : int { kEnglish, kFrench, kGerman, kItalian, kSpanish, kJapanese, kCount };
constexpr int kCount = int(Lang::kCount);

// The language our menus are in now.
Lang Current();
// Our menus switch at once (the next frame draws in it).
void SetCurrent(Lang l);
// user_language's value (1..6; 0 or anything else: the PC's own language, as the runtime does) and back.
Lang FromGameValue(int value);
int GameValue(Lang l);
// The PC's display language if it is one of the six, else English (Windows' user interface language; on Linux
// LC_ALL, LC_MESSAGES, LANG, LANGUAGE).
Lang SystemLanguage();
const char* Code(Lang l);         // "en", "fr", "de", "it", "es", "ja"
const char* OwnName(Lang l);      // the language's own name: "English", "Français", "Deutsch", ... "日本語"
const char* EnglishName(Lang l);  // "ENGLISH", "FRENCH", ...
Lang FromCode(std::string_view code);  // "fr" -> kFrench; unknown -> kEnglish

// The text for `english` in the current language (the same pointer when it is English or not translated).
const char* T(const char* english);
std::string T(const std::string& english);
// A fmt pattern translated, then formatted ({} fields; a translation may number them, {1} {0}, to reorder).
// A translation whose fields do not fit the arguments falls back to the English pattern (never throws).
template <class... A>
std::string F(const char* english, A&&... args) {
  try {
    return std::vformat(T(english), std::make_format_args(args...));
  } catch (const std::format_error&) {
    try {
      return std::vformat(english, std::make_format_args(args...));
    } catch (const std::format_error&) {
      return english;
    }
  }
}
// Capitals of UTF-8 text: ASCII, Latin-1's letters (é -> É), Œ and Ÿ; ß becomes SS. Anything else (Japanese) as it is.
std::string Upper(std::string_view utf8);
// Whether the text holds anything outside Latin (Japanese): such text is never drawn in the game's own lettering.
bool NeedsWideFont(std::string_view utf8);

}  // namespace bf1943::lang

#define TR(s) ::bf1943::lang::T(s)
#define TRF(s, ...) ::bf1943::lang::F(s, __VA_ARGS__)
// A string kept in a table and translated where it is drawn (TR on the table's entry): marks it for tools/lang_tool.py.
#define N_(s) s

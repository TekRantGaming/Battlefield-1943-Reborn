// Reborn Operations' rotation (TekRantGaming, 1 Dec 2026: Night Ops and Daybreak in one kind of server, "a good
// rotation", not strict day, night, day, night with only three Conquest maps): a shuffled deck of map and time pairs
// (each map at night and at dawn), dealt with three rules, checked across the join between two decks too:
//   - never the same map twice in a row;
//   - never more than max_run rounds of the same time in a row (2: "night, night, dawn" can come, "night x3" not);
//   - a pair never comes back within its last three rounds.
// Every pair is dealt once a deck before any repeats. A round nobody played (no player on the server for most of it)
// goes back into the deck, so a quiet server does not use the night rounds up while nobody is there to see them.
// Kept in the server's user folder (rotation_deck.txt), so a restart carries on with the same deck.
//
// Plain C++ (no SDK), so tools/test_rotation_deck.cpp can deal 10 000 decks and check every rule.

#pragma once

#include <algorithm>
#include <cstdint>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace bf1943::rotation {

struct Card {
  std::string level;  // the level's path (Levels/Wake_island_s)
  std::string time;   // "night", "dawn" or "plain"
  bool operator==(const Card& o) const { return level == o.level && time == o.time; }
  bool operator!=(const Card& o) const { return !(*this == o); }
};

// "night" for night, night_ops, nightops; "dawn" for dawn, daybreak, day; "plain" for plain, daytime, clear, classic
// (Community Night 1, TekRantGaming 3 Dec 2026: the tanks map's round "Daytime, plain": no event, no storm, no song);
// "" for anything else.
inline std::string TimeOf(std::string t) {
  for (char& c : t) c = char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
  t.erase(0, t.find_first_not_of(" \t"));
  t.erase(t.find_last_not_of(" \t") + 1);
  if (t == "night" || t == "night_ops" || t == "nightops") return "night";
  if (t == "dawn" || t == "daybreak" || t == "day") return "dawn";
  if (t == "plain" || t == "daytime" || t == "clear" || t == "classic") return "plain";
  return {};
}

struct Deck {
  std::vector<std::string> levels;  // the rotation's maps (each once, in the owner's order)
  std::vector<std::string> times;   // the times dealt ("night", "dawn"; one time: that one only)
  std::vector<Card> skip;           // pairs never dealt; a card with an empty time skips the map at every time
  int max_run = 2;                  // the most rounds of one time in a row (1: strict alternation)
  int recent = 3;                   // a pair not again within this many rounds
  std::vector<Card> cards;          // the deck left to deal, the next first
  std::vector<Card> history;        // the rounds dealt, the latest last (kept to 16)
  std::mt19937 rng{std::random_device{}()};

  bool Skipped(const Card& c) const {
    for (const Card& s : skip)
      if (s.level == c.level && (s.time.empty() || s.time == c.time)) return true;
    return false;
  }
  std::vector<Card> All() const {
    std::vector<Card> all, any;
    for (const std::string& l : levels)
      for (const std::string& t : times) {
        any.push_back({l, t});
        if (!Skipped({l, t})) all.push_back({l, t});
      }
    return all.empty() ? any : all;  // every pair skipped: the skips are ignored rather than no rotation at all
  }
  bool Valid(const Card& c) const {
    for (const Card& a : All())
      if (a == c) return true;
    return false;
  }
  void Shuffle(std::vector<Card>& v) { std::shuffle(v.begin(), v.end(), rng); }
  void Refill() {
    std::vector<Card> fresh = All();
    Shuffle(fresh);
    cards.insert(cards.end(), fresh.begin(), fresh.end());
  }
  int UniqueLevels() const {
    std::vector<std::string> u;
    for (const Card& c : All())
      if (std::find(u.begin(), u.end(), c.level) == u.end()) u.push_back(c.level);
    return int(u.size());
  }
  int UniqueTimes() const {
    std::vector<std::string> u;
    for (const Card& c : All())
      if (std::find(u.begin(), u.end(), c.time) == u.end()) u.push_back(c.time);
    return int(u.size());
  }

  // Does `c` keep the rules after the history? relax 0: all three; 1: the recent pairs' rule dropped; 2: the time's
  // run too; 3: anything (a rotation of one map and one time).
  bool Fits(const Card& c, int relax) const {
    if (relax >= 3) return true;
    if (!history.empty() && UniqueLevels() > 1 && history.back().level == c.level) return false;
    if (relax < 2 && UniqueTimes() > 1) {
      int run = 0;
      for (auto it = history.rbegin(); it != history.rend() && it->time == c.time; ++it) ++run;
      if (run >= std::max(1, max_run)) return false;
    }
    if (relax < 1) {
      const int pairs = int(All().size());
      const int back = std::min(recent, pairs - 1);  // fewer pairs than that: as far back as they allow
      int seen = 0;
      for (auto it = history.rbegin(); it != history.rend() && seen < back; ++it, ++seen)
        if (*it == c) return false;
    }
    return true;
  }

  // The next round's pair: the first card of the deck that keeps the rules (the deck refilled when it is empty, and once
  // more when none of what is left can: a card from the next deck then). The rules eased one by one only when no card
  // of both decks keeps them. `level` non-empty: a pair of that map (the server's first level, at its start).
  Card Deal(const std::string& level = {}) {
    // Cards of maps or times no longer in the rotation (the owner changed it) go.
    cards.erase(std::remove_if(cards.begin(), cards.end(), [&](const Card& c) { return !Valid(c); }), cards.end());
    if (cards.empty()) Refill();
    bool refilled = false;
    for (int relax = 0; relax <= 3; ++relax) {
      for (int pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < cards.size(); ++i) {
          const Card& c = cards[i];
          if (!level.empty() && c.level != level) continue;
          if (!Fits(c, relax)) continue;
          Card out = c;
          cards.erase(cards.begin() + std::ptrdiff_t(i));
          return out;
        }
        if (refilled) break;
        Refill(), refilled = true;  // nothing left in this deck keeps the rules: the next deck's cards behind it
      }
    }
    // A map not in the rotation (its own -level): a time for it alone.
    Card out{level, times.empty() ? std::string("night") : times[std::uniform_int_distribution<size_t>(0, times.size() - 1)(rng)]};
    for (int relax = 0; relax <= 2; ++relax)
      for (const std::string& t : times)
        if (Fits({level, t}, relax)) return {level, t};
    return out;
  }

  void Played(const Card& c) {
    history.push_back(c);
    if (history.size() > 16) history.erase(history.begin());
  }
  // A round nobody played: its pair back into the deck at a random place (not first, when the deck has others).
  void Unplayed(const Card& c) {
    if (!Valid(c)) return;
    const size_t at = cards.empty() ? 0 : std::uniform_int_distribution<size_t>(1, cards.size())(rng);
    cards.insert(cards.begin() + std::ptrdiff_t(at), c);
  }

  // The file: "deck <level>|<time> ..." and "history <level>|<time> ...", one line each.
  std::string Save() const {
    std::string out = "deck";
    for (const Card& c : cards) out += " " + c.level + "|" + c.time;
    out += "\nhistory";
    for (const Card& c : history) out += " " + c.level + "|" + c.time;
    return out + "\n";
  }
  void Load(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
      std::istringstream words(line);
      std::string kind, item;
      words >> kind;
      std::vector<Card>* to = kind == "deck" ? &cards : kind == "history" ? &history : nullptr;
      if (!to) continue;
      to->clear();
      while (words >> item) {
        const size_t bar = item.find('|');
        if (bar == std::string::npos) continue;
        Card c{item.substr(0, bar), TimeOf(item.substr(bar + 1))};
        if (Valid(c)) to->push_back(c);
      }
    }
    if (history.size() > 16) history.erase(history.begin(), history.end() - 16);
  }
};

}  // namespace bf1943::rotation

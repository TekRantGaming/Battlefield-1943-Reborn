// Squad management (docs/SQUADS.md): join a chosen squad, start one, the leader's tools (private, remove a member, hand
// over the lead), asking to join and inviting. The server decides (ServerTick, with the game's own calls); a player's
// game asks through its comms link and shows the squads (the Squads page of our pause, the panel beside the deploy
// screen, the answer box).
#pragma once

#include <cstdint>
#include <string>
#include <tuple>
#include <vector>

#include <rex/ppc/context.h>

namespace bf1943::squads {

constexpr int kSize = 4;    // players a squad (the game's TeamData MaxPlayersPerSquad)
constexpr int kCount = 24;  // squads a team (0 to 23; 24 is none)

// A request (SQUAD, comms kind 14).
enum Op : uint8_t {
  kJoin = 1, kStart, kLeave, kPrivate, kRemove, kPromote, kAsk, kInvite, kAccept, kDecline,
};
// What the host tells one player (SQUAD_NOTE, comms kind 16).
enum NoteKind : uint8_t {
  kAsksYou = 1,      // `name` asks to join your squad
  kInvitesYou,       // `name` invites you to squad `squad`
  kAskDeclined,      // your ask to `name`'s squad was declined
  kInviteDeclined,   // `name` declined your invitation
  kRemovedYou,       // `name` removed you from squad `squad`
  kLeadNow,          // you lead squad `squad` now
  kRefusedFull,      // squad `squad` is full
  kRefusedPrivate,   // squad `squad` is private: ask its leader
  kRanOut,           // the ask or invitation with `name` got no answer
  kRefusedRemoved,   // you were removed from squad `squad` lately
};

// S1: the squad's name for the side (1 the US, 2 Japan): Able ... X-ray, I ... U (in kana when `kana`). Empty for
// none.
bool ArranSides();  // ours: the sides are the British and the Germans here
std::string Name(int team, int squad, bool kana = false);

// ---- the server (a dedicated server's own thread; server_rotation.cpp)
void ServerTick(PPCContext& ctx, uint8_t* base);
// A player's request as its host got it (any thread): `name` the player's (its comms name), `target` a player's name.
void Request(const std::string& name, uint8_t op, int squad, const std::string& target);
struct Note {
  std::string to;  // the player told
  uint8_t kind = 0;
  int squad = 0;
  std::string name;
};
// For the host in the server's own process (gm_host.cpp): the notes since the last call, and the private squads with
// a number that changes with them. Without that host (server/gmhost.py) they go to bf_squad_events instead.
std::vector<Note> TakeNotes();
struct ServerState {
  uint32_t version = 0;   // changes with anything below
  uint32_t masks[2] = {};  // the private squads, the US's and Japan's, a bit a squad
  std::vector<std::tuple<int, int, std::string>> leaders;  // (team, squad, name) of each squad with anyone in it
};
ServerState State();
bool ServerPrivate(int team, int squad);     // bots.cpp: bots keep out of a private squad (S6)
bool ServerChosenLeader(int team, int squad);  // bots.cpp: a bot a player made leader keeps the lead (S9)

// ---- a player's game
// From the comms thread: SQUADS (the private squads) and SQUAD_NOTE.
void NoteState(uint32_t us, uint32_t japan, std::vector<std::tuple<int, int, std::string>> leaders);
void NoteFromHost(uint8_t kind, int squad, const std::string& name);
// A request to the host: queued for the comms thread (TakeAsks).
void Ask(uint8_t op, int squad, const std::string& target = "");
struct Asked {
  uint8_t op = 0;
  int squad = 0;
  std::string target;
};
std::vector<Asked> TakeAsks();
// Whether the server manages squads (its SQUADS within the last 6 s): without, only the game's own Find and Leave (S7).
bool Managed();

// The game's thread, at the pad read (auto_join.cpp): the match's players from the game's list.
void ReadPlayers(const uint8_t* base);
struct Member {
  std::string name;
  bool leader = false, me = false;
};
struct Squad {
  int number = 0;  // 0 to 23
  std::vector<Member> members;
  bool is_private = false;
};
struct View {
  int team = 0;            // the player's (0 not known)
  int squad = -1;          // the player's (-1 none)
  bool leader = false;     // the player leads it
  std::vector<Squad> squads;          // the team's with anyone in them, by number
  std::vector<std::string> unsquadded;  // the team's players in no squad (not the player)
  int first_free = -1;     // the team's first squad no one is in
};
View Current();

// The ask or invitation waiting for this player's answer (the box at the top of the screen, S5).
struct Prompt {
  uint8_t kind = 0;  // kAsksYou or kInvitesYou
  int squad = 0;
  std::string name;
  double seconds_left = 0;
};
bool CurrentPrompt(Prompt* out);
void Answer(bool accept);
// The last thing the host said that was not a question (a refusal, a removal, the lead): for a short line under the
// squads. False when none in the last 8 s.
bool LastNotice(std::string* text);

}  // namespace bf1943::squads

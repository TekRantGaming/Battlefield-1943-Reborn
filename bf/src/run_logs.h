// The logs folder (TekRantGaming, 2 Dec 2026: players sent a bf1943.log with only the main menu in it, the run that had
// the problem overwritten by the next start; "like the King Kong recompilation": a logs folder that keeps a set number of
// runs, each with its time). A player's game writes each run's log straight into <user>\logs, named by the time it
// started and the game's version (bf1943_2026-12-02_14-03-11_0.4.8.6.1.log), so a run that crashes or is killed keeps
// its log there. The last bf_log_runs runs are kept (10), at most bf_log_runs_mb (300 MB) in all; the oldest go at the
// start. bf1943.log beside the folder stays the latest run's log: a second name (hard link) of this run's file, for the
// docs, the helpers and players who know it. A log file given on the command line, in the environment or bf1943.toml
// (tests, the server package, the server manager's servers) is written where it says, as before.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace bf1943::run_logs {

namespace fs = std::filesystem;

// Before the log opens (Bf1943App::OnSettingsSettled), a player's game only. Moves the earlier logs into the folder
// (bf1943.log, bf1943.previous.log and the older parts of versions before 0.4.8.6.1), prunes the oldest runs, makes this
// run's file and bf1943.log as its second name. Returns the file for the SDK's log.file_name. `tag` is added to the
// name ("install" for an install-only start).
fs::path Prepare(const fs::path& user_dir, const std::string& tag = {});
bool On();                                  // this run logs into the logs folder (Prepare chose its file)
fs::path Folder(const fs::path& user_dir);  // <user>\logs
fs::path ThisRun();                         // this run's log, empty when !On()
const char* ThisRunName();                  // its file name, "" when !On() (read by the crash handlers: no allocation)

// The runs in the folder, newest first.
struct Run {
  fs::path file;                // the run's log (rotated parts of a long run beside it: <name>.1.log is the next older)
  std::vector<fs::path> files;  // all of its files, oldest first (its parts, then file)
  std::string when;             // "2026-12-02 14:03:11" (local time)
  std::string version;          // "0.4.8.6.1"; "older" for a log moved in from a version before the folder
  uintmax_t bytes = 0;
  bool this_run = false;
};
std::vector<Run> List(const fs::path& user_dir);
// The run before this one (the newest that is not this run), when there is one.
bool Previous(const fs::path& user_dir, Run& out);

// What a run's log shows it reached (read from the file: its banners, else the scene lines of older versions).
struct Reached {
  bool match = false;   // a map was loaded and played
  std::string map;      // the first map played
  bool crashed = false; // a crash or hang report was written in it
  bool closed = false;  // it says the game closed normally (a run without it was killed, crashed or is still running)
};
Reached Scan(const Run& run);
// "menus only", "a match on Wake Island, closed normally", "a match on Iwo Jima, crashed", for the report and the log.
std::string Describe(const Reached& r, bool this_run);

// ---- the lines in the log
// The header's first lines, as the log opens (diagnostics AfterLogOpened): the game, when, this log's file, the runs kept.
void LogHeader();
// A join (game_menu.cpp JoinReserved): the server's name, its kind and where it runs from. Never its address.
void NoteJoin(const std::string& server, const std::string& map, const std::string& kind);
// The scene now (diagnostics NoteScene, once a scene has held): a banner when the run reaches another phase.
void NoteScene(int scene, const std::string& map);  // diagnostics::Scene
// The game's end (diagnostics AtExit): the last banner, so a log without it was killed or crashed.
void NoteClosed();

}  // namespace bf1943::run_logs

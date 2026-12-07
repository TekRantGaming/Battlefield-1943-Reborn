// The pilot's test courses (docs/superpowers/specs/2026-12-04-bot-pilot-design.md): a course file's steps, the maps'
// named spots, and the runner that turns a stream of the soldier's samples into what the pilot does and the results.
// Pure logic: no game and no SDK (bf/tests/bot_pilot_tests.cpp); bot_pilot.cpp drives it from the server's tick.
//
// A course, one step a line (# comments):
//   kit <0-2>       the steps after it run in a life deployed with that class (a new life if this one is another)
//   at <spot>       a life at its side's spawn (the player deploys), walk to the spot, face its heading
//   at <spot> spawn a life at the spot itself (its side's spawn points moved there), facing its heading
//   survey          walk 25 m along the heading: the ground's height within 0.2 m and 20 m covered, else the spot's
//                   steps are skipped
//   step <name> [move=<strafe>,<forward>] [look=<x>,<y>] [hold=<buttons>] [press=<buttons>/<s>] [seconds=<s>]
//               [release_after=<s>] [crouch=1] [death=expected] [until=held] [tap=<s>]
//               [aim=mouse] [measure=<metric>,...]
// until=held ends the step once the weapon in hand changes: a switch pressed over and over (a weapon's wait for its
// timer) stops at the first that works, so the next step knows what is in hand. until=vehicle: once its seat changes
// (enter, B on foot, pressed over and over: on a gun or off it).
// Buttons (joined by +, the game's actions): jump crouch sprint reload fire ads melee next_weapon previous_weapon
// quick_switch view throttle brake alt_fire. Metrics: speed drift rise air_time yaw_rate pitch_rate
// pitch_min pitch_max time_to_speed time_to_stop sprint_time draw_time seat_time top_speed time_to_8 stop_time
// stop_distance.
// Spots, one a line: <map> <name> <x> <y> <z> <heading> [<team>] (the map as bots.cpp's MapFileName: Wake_Island,
// ...; the team whose spawns reach it: on Wake Island and Iwo Jima the US starts on its carrier and landing craft).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bf1943::pilot {

// The game's actions (its input concepts, docs/input-concepts.md): the player's game presses whatever pad input its
// bindings give each (dev_pad.cpp, native_input.cpp DevConceptInputs), never a button of its own. On foot by default:
// jump A (12), crouch RS (15), sprint LS (22), reload X (20), fire RT (7), ads LT (11), melee B (16), next_weapon RB (17:
// the gun and the kit's secondary), previous_weapon LB (18: the grenade or pack), quick_switch Y (19: the tool or blade).
enum Button : uint16_t {
  kJump = 1, kCrouch = 2, kSprint = 4, kReload = 8, kFire = 16, kAds = 32, kMelee = 64, kNextWeapon = 128,
  kPreviousWeapon = 256, kQuickSwitch = 512,
  // In a seat: view, the camera's first and third person (concept 21, the d-pad's up by default: the user, 5 Dec 2026;
  // the gun's bindings in run pilot-aa3-wake, c21=Dpad:8).
  kView = 1024,
  kMouseAim = 4096,  // not a button: aim=mouse, the step's look is the mouse's movement (the player's game: dev_pad.cpp)
  // A vehicle's throttle and brake (concepts 0 and 2, docs/input-concepts.md; the Kurogane binds them LT and LB, run
  // pilot-views4-wake: which drives forward is the drive probe's to find).
  kThrottle = 8192, kBrake = 16384,
  kAltFire = 32768  // concept 8: a tank's machine gun (RB in its bindings: the user, 6 Dec 2026)
};

struct Step {
  enum Kind { kAt, kSurvey, kAct } kind = kAct;
  std::string name, spot;  // spot: the course's last `at` (an act's and a survey's place)
  bool spawn_at = false;   // that at line said spawn: the place is reached by a life there, not a walk
  float move[2]{};         // the left stick: strafe, forward (-1..1)
  float look[2]{};         // the right stick as is (x, y)
  uint16_t hold = 0, press = 0;
  float press_every = 0, seconds = 0, release_after = 0;
  float tap = 0;  // tap=<s>: each press held this long (0: kPress, 0.2 s), shorter than press's period
  bool crouch = false, death_expected = false;
  bool mouse_aim = false;  // aim=mouse: look is the mouse (1.0 = 1000 counts a second), not the right stick
  bool until_held = false;  // until=held: the step ends once the weapon in hand changes (a wait for a weapon)
  bool until_vehicle = false;  // until=vehicle: the step ends once its seat changes (entering or leaving a gun)
  int kit = -1;  // the class its life is deployed with (the course's last `kit` line: the deploy screen's selectKit); -1 any
  std::vector<std::string> measure;
  int line = 0;
};
struct Course {
  std::vector<Step> steps;
};
bool ParseCourse(const std::string& text, Course* out, std::string* error);
// The class a primary weapon's name belongs to (each class has one, a side's own: 0 Infantry Thompson or Nambu100,
// 1 Rifleman Garand or Type5, 2 Scout m1903 or K98; any case), else -1.
int KitOfPrimary(const std::string& held);

struct Spot {
  std::string map, name;
  float pos[3]{};
  float heading = 0;  // the yaw to face (bots.cpp YawTo's convention)
  int team = 0;       // the side that can reach it from its spawns (1 the US, 2 Japan; 0 either)
};
bool ParseSpots(const std::string& text, std::vector<Spot>* out, std::string* error);
const Spot* FindSpot(const std::vector<Spot>& spots, const std::string& map, const std::string& name);

// The soldier once a server tick: game seconds, its position, the aim its input sends, alive or not.
struct Sample {
  double t = 0;
  float pos[3]{};
  float yaw = 0, pitch = 0;
  bool alive = false;
  bool crouched = false;  // its pose as the server tracks the player's presses (bots.cpp ActorTrack)
  std::string held;       // the weapon in its hands, by the server's name ("Thompson"; empty before a life's first switch)
  std::string vehicle;    // the vehicle or fixed gun it sits in ("aa_bofors"; empty on foot)
};
// What the pilot is to do this tick. raw_look: look is the right stick as is; else look[0], look[1] are the aim's yaw
// and pitch errors (radians), which the player's game steers by as it does the brain's.
struct Input {
  float move[2]{};
  float look[2]{};
  bool raw_look = false;
  uint16_t buttons = 0;
};
struct Action {
  // kRespawn: no way to the spot (no progress for 20 s, e.g. boxed in a landing craft): end this life, then kSpawnAt.
  enum Kind { kInput, kSpawnAt, kGoto, kRespawn, kWait, kDone } kind = kWait;
  Input input;
  Spot spot;      // kSpawnAt (dead: the player deploys at its side's spawn), kGoto: where
  int step = -1;  // the course's step being run (or positioned for)
  int kit = -1;   // kSpawnAt, kRespawn: the class to deploy with (-1 any)
  bool kit_change = false;  // kRespawn: for the class (else no way to the spot)
  bool spawn_at = false;    // kSpawnAt, kRespawn: the life is to start at the spot (at <spot> spawn: the server moves
                            // its side's spawn points there)
};
struct Result {
  std::string step, metric;
  double value = 0;
  std::string status;  // ok, failed, skipped, interrupted, death
  std::string note;
};

class Runner {
 public:
  Runner(Course course, std::vector<Spot> spots, std::string map);
  Action Tick(const Sample& s);
  std::vector<Result> TakeResults();
  bool Done() const;

 private:
  enum class Phase { kStart, kPosition, kSurvey, kAct };
  void Next();
  void Skip(const std::string& note);
  bool Blocked(const Step& st, std::string* note) const;
  Action Position(const Sample& s, const Spot& spot, double heading, int kit);
  void Finish(const Step& st, const std::vector<Sample>& samples);

  Course course_;
  std::vector<Spot> spots_;
  std::string map_;
  std::vector<Result> results_;
  std::vector<std::pair<std::string, std::string>> blocked_;  // spot, why its steps are skipped
  size_t index_ = 0;
  Phase phase_ = Phase::kStart;
  bool needs_position_ = false, last_alive_ = false;
  int tries_ = 0, deaths_on_way_ = 0, respawns_on_way_ = 0;
  double since_ = -1, t0_ = 0;
  double best_ = 1e9, best_err_ = 1e9, improved_at_ = 0;  // nearest, best facing, when it last got better
  double crouch_at_ = -1e9;  // the last pose press
  double straight_best_ = 1e9, straight_at_ = 0;  // walking straight to a spot: the nearest yet, when 1 m nearer
  bool straight_off_ = false;                      // no nearer that way: the brain's way for this walk
  int life_kit_ = -1, deploy_kit_ = -1;  // the class this life was deployed with (-1 not known), the one asked at a deploy
  double kit_asked_at_ = -1;             // this life: when a new life was first asked for its class (-1 not yet)
  bool fell_ = false;                    // this life fell off its step's spot (Position redeploys it)
  bool kit_respawn_ = false;             // Position's kRespawn is for a class: not a stuck walk's
  double left_at_ = -1;      // the step's time it left the surveyed strip (-1: not yet): later samples aren't measured
  double alive_at_ = -1e9;  // the last live sample's time  // walking to a spot: the nearest yet, and when it got 2 m nearer
  std::vector<Sample> samples_;
};

// The test match's server (bot_pilot.cpp, developer builds): a course is set (BF_PILOT_COURSE), and its Action for the
// pilot's sample this tick (the course and spots read on the first call; results logged and written).
bool CourseOn();
Action CourseTick(const Sample& s, const std::string& map);

// Metrics over a step's samples (gaps over 0.5 s and time standing still left out).
constexpr double kWalkSpeed = 4.0;  // the Xbox's walk, m/s
// A step's facing: the spot's heading plus kStrafeSign * atan2(strafe, forward), so its movement runs along the spot
// (a strafe faces across it). The sign is the game's: which way a yaw turns against the stick's right.
constexpr double kStrafeSign = -1.0;  // measured: facing pi, a left strafe moves -x
double GroundSpeed(const std::vector<Sample>& s);  // distance against time, least squares, the first second left out
double Drift(const std::vector<Sample>& s);        // first to last, across the ground
double Rise(const std::vector<Sample>& s);         // the median jump's top above the lowest height
double AirTime(const std::vector<Sample>& s);      // the median time above the lowest height + 0.02 m
double YawRate(const std::vector<Sample>& s);      // the median, the first 0.5 s left out
double PitchRate(const std::vector<Sample>& s);
double PitchMin(const std::vector<Sample>& s);
double PitchMax(const std::vector<Sample>& s);
double TimeToSpeed(const std::vector<Sample>& s, double release);  // to 90% of the speed before the release (0: none)
double TimeToStop(const std::vector<Sample>& s, double release);   // from the release to under 0.3 m/s
double SprintTime(const std::vector<Sample>& s);                   // the longest stretch over 1.1 x kWalkSpeed
double DrawTime(const std::vector<Sample>& s);  // the step's start to another weapon in hand (NaN: no change)

}  // namespace bf1943::pilot

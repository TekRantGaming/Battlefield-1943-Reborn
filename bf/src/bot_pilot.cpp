// The pilot's test courses on a test match's server (developer builds; docs/superpowers/specs/2026-12-04-bot-pilot-
// design.md): BF_PILOT_COURSE=<course file> and BF_PILOT_SPOTS=<spots file> (bot_pilot_course.h's formats), read
// once; each server tick bots.cpp's PilotTick hands the pilot's soldier here as a Sample and does what the Action
// says (wait for the player to deploy, walk it to a spot, or send the step's input as plan v2). Each result is a log line
// "BF pilot test: <step>.<metric> <value> <status> <note>" and a JSON line in BF_PILOT_RESULTS=<file>.
#if defined(BF_DEV_TOOLS)

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

#include <rex/logging.h>

#include "bot_pilot_course.h"

namespace bf1943::pilot {
namespace {

std::string ReadFile(const char* path) {
  std::ifstream f(path);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}
std::string JsonText(const std::string& s) {
  std::string out;
  for (char c : s) {
    if (c == '"' || c == '\\') out += '\\';
    if (c >= 0x20) out += c;
  }
  return out;
}

struct Run {
  std::unique_ptr<Runner> runner;
  bool failed = false, done_logged = false;
  int ok = 0, bad = 0, skipped = 0;
  FILE* results = nullptr;
};

void Report(Run& c, const std::string& map, const Result& r) {
  const std::string name = r.metric.empty() ? r.step : r.step + "." + r.metric;
  REXLOG_INFO("BF pilot test: {} {:.3f} {} {}", name, r.value, r.status, r.note);
  if (r.status == "ok" || r.status == "death") ++c.ok;
  else if (r.status == "skipped") ++c.skipped;
  else if (r.status != "interrupted") ++c.bad;
  if (c.results) {
    std::fprintf(c.results, "{\"map\":\"%s\",\"step\":\"%s\",\"metric\":\"%s\",\"value\":%.4f,\"status\":\"%s\",\"note\":\"%s\"}\n",
                 JsonText(map).c_str(), JsonText(r.step).c_str(), JsonText(r.metric).c_str(), r.value,
                 r.status.c_str(), JsonText(r.note).c_str());
    std::fflush(c.results);
  }
}

}  // namespace

bool CourseOn() {
  static const bool on = [] {
    const char* v = std::getenv("BF_PILOT_COURSE");
    return v && *v;
  }();
  return on;
}

Action CourseTick(const Sample& s, const std::string& map) {
  static Run c;
  Action idle;
  idle.kind = Action::kWait;
  if (c.failed) return idle;
  if (!c.runner) {
    bf1943::pilot::Course course;
    std::vector<Spot> spots;
    std::string error;
    const char* spots_file = std::getenv("BF_PILOT_SPOTS");
    if (!ParseCourse(ReadFile(std::getenv("BF_PILOT_COURSE")), &course, &error) ||
        !ParseSpots(spots_file ? ReadFile(spots_file) : std::string(), &spots, &error)) {
      REXLOG_WARN("BF pilot test: the course is not run: {}", error);
      c.failed = true;
      return idle;
    }
    if (course.steps.empty()) {
      REXLOG_WARN("BF pilot test: the course {} has no steps (or could not be read)", std::getenv("BF_PILOT_COURSE"));
      c.failed = true;
      return idle;
    }
    if (const char* f = std::getenv("BF_PILOT_RESULTS"); f && *f) c.results = std::fopen(f, "w");
    REXLOG_INFO("BF pilot test: the course {} ({} steps) on {}, {} spots", std::getenv("BF_PILOT_COURSE"),
                course.steps.size(), map, spots.size());
    c.runner = std::make_unique<Runner>(std::move(course), std::move(spots), map);
  }
  const Action a = c.runner->Tick(s);
  for (const Result& r : c.runner->TakeResults()) Report(c, map, r);
  if (a.kind == Action::kDone && !c.done_logged) {
    c.done_logged = true;
    REXLOG_INFO("BF pilot test: course done ({} ok, {} failed, {} skipped)", c.ok, c.bad, c.skipped);
  }
  return a;
}

}  // namespace bf1943::pilot

#endif  // BF_DEV_TOOLS

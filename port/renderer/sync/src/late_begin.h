// When the game begins its next frame while something behind it is the limit: the graphics card, or with V-Sync the screen.
//
// The game, our drawing thread, the card and the screen work one behind the other. When one of the last two is the slowest,
// what the others have made waits for it in line, several frames long, and a picture shows what the player did that long ago.
// Neither needs a line. The card needs the next frame to be there when it is through with the one before, and the screen
// needs a picture at its next refresh.
//
// So the game waits in front of its frame, before it reads what the player does. Until when follows from the frames that are
// on their way: when the card was through with the newest that it has done and when the newest picture came on the screen,
// which both tell, so no mistake adds up; what the last frames took the card; and how long a frame needs from its beginning
// until the card has all of it. When neither is the limit, that moment is over already and nothing waits.
//
// It is reckoned again whenever one of them tells something new, since a scene can become lighter at once: who looks from a
// base up to the sky has a card that is through with the next frame long before the time that the ones before it took.
//
// All times are milliseconds of one clock that only goes forward. Any thread may call.
#pragma once
#include <cstdint>
#include <mutex>

namespace bf::sync {

class LateBegin {
 public:
  // The frames have numbers, each one above the one before. The game began this one, or was to begin it then: when a wait
  // in front of it ended late, that is a part of the frame's way.
  void begun(uint64_t number, double at);
  // The card or the screen held our thread up before it drew this frame. That is no work of the frame.
  void held(uint64_t number, double from, double to);
  // The last commands of the frame are with the card.
  void submitted(uint64_t number, double at);
  // The card is through with the frame.
  void done(uint64_t number, double at);
  // How long the card worked at a frame, the newest that is known.
  void worked(double ms);
  // With V-Sync: the frame's picture came on the screen. Without a word of it for some frames the screen does not count.
  void shown(uint64_t number, double at);
  // The first refresh behind this moment, as far as the newest picture tells: for one that the card was not through with when
  // the driver said that it was on the screen.
  double refresh_after(double at) const;
  // For a driver that has no word for that: the screen refreshed. Then a picture counts as shown at the first refresh that it
  // surely was ready for. A picture that may have come sooner than that stands twice at the worst, while one that came later
  // without our knowledge would leave a line of pictures that nobody sees. `line`: so many pictures may be in line since
  // nobody watched it, as when V-Sync was switched on. The next frame waits until the screen has shown them.
  void refreshed(double at);
  void line(uint32_t pictures);
  // A picture is to be ready 8 ms sooner than it has to be, or a refresh when that is less. Without it one is ready just before
  // its refresh, and when the game or whoever hands it to the screen is late for once, the one before it stands twice.
  // And whole refreshes besides: `least` of them always, and when pictures are lost all the same, as on a PC that is full, as
  // few as let one of 2,000 go, up to `most`.
  static constexpr uint32_t kMoreMost = 6;
  void keep(bool wanted, uint32_t least = 0, uint32_t most = kMoreMost);
  // How often the screen refreshes in a second, as the system has it (59 for 59.94 is near enough), 0 when nobody knows. Then
  // the screen does not count either: what the pictures alone tell may be two refreshes for each, as under a limit of 60 on a
  // screen of 120, and who waited for that would hold the game there.
  void screen_rate(double hertz);
  // A frame limit of so many milliseconds for a frame, asked now, before the swap of the frame. When that is a whole number
  // of refreshes, or less than one, the pictures keep to the screen's beat, since a clock of the limit's own is never quite
  // the same: it would hold a frame up until the refresh that the frame was made for is over. The answer is the moment before
  // which the swap must not come, and the game waits for it. 0: the limit's own clock is to say it. `screen`: whether the
  // screen counts.
  double limited(uint64_t number, double now, double period, bool screen = true);

  // When the frame of this number should begin, if the game could begin it now. `now` when there is nothing to wait for or
  // too little is known. `screen`: whether the screen counts.
  double begins(uint64_t number, double now, bool screen = true) const;

  // What the rule reckons with: a frame's way to the card, the card's time for one, the time between two refreshes, how long
  // before its refresh a frame is to be ready, and how much of that is for the system. 0: not known yet.
  // `more`: the refreshes that it keeps in hand besides, `lost`: the pictures so far that came too late by its count.
  struct Known {
    double lead = 0, cost = 0, refresh = 0, spare = 0, ahead = 0;
    uint32_t more = 0, lost = 0;
  };
  Known known() const;

 private:
  static constexpr uint32_t kFrames = 16, kLeads = 32, kCosts = 16, kRefreshes = 32, kWords = 2 * kRefreshes;
  static constexpr uint32_t kLates = 512, kJudged = 64;
  struct Frame {
    uint64_t number = 0;
    double begun = 0, held = 0, submitted = 0, done = 0, shown = 0;  // 0: not yet
    // With V-Sync, when the frame began in time: the refresh that it is for, when it is to be ready, and how much sooner than it
    // has to be that is.
    double refresh = 0, ready = 0, kept = 0;
    double told = 0;  // when the word came that it is shown
  };
  Frame& of(uint64_t number) { return frames_[number % kFrames]; }
  const Frame* find(uint64_t number) const;
  double lead_locked() const;
  double cost_locked() const;
  double highest_cost_locked() const;
  double refresh_locked() const;
  double kept_locked(uint64_t number) const;  // how much sooner than it has to be this frame's picture is to be ready
  double spare_locked(double kept) const;     // and how long before its refresh it has to be
  double early_locked(uint64_t number) const;  // both together
  // For how many refreshes this frame's picture stands: the frame limit may want more than one.
  uint32_t stands_for_locked(uint64_t number) const { return number <= each_until_ ? each_ : 1; }
  // The first refresh that the picture of this frame can have, 0 when that is not known, and when the frame should begin
  // for it.
  double target_locked(uint64_t number) const;
  double place_locked(uint64_t number) const;
  void watch_place_locked(uint64_t number, double at);
  void watch_followed_locked(uint64_t number);
  void heard_locked(double at, double refreshed);
  void judge_locked(uint64_t number);
  void watch_lost_locked(uint64_t number);
  void stopped_locked(uint64_t number, uint32_t needs);
  void watch_beat_locked();
  void reckon_shown_locked(Frame& f);

  mutable std::mutex lock_;
  Frame frames_[kFrames];
  float leads_[kLeads] = {}, costs_[kCosts] = {}, lates_[kLates] = {};
  uint32_t lead_count_ = 0, cost_count_ = 0, late_count_ = 0;  // of all so far
  // The last words of the screen, a refresh each or a picture: when they came, and the refresh that they are of, with its number.
  struct Word {
    double at, refreshed;
    uint32_t refresh;
  } words_[kWords] = {};
  uint32_t word_count_ = 0;
  double measured_ = 0;  // what a refresh takes by them, 0: not known yet
  uint64_t newest_done_ = 0, newest_shown_ = 0;
  // How long before their refresh the last pictures were ready, without the time to keep, and which of them it did not show.
  struct Judged {
    float ready;
    bool missed;
  } judged_[kJudged] = {};
  uint32_t judged_count_ = 0;
  double told_ = 0;  // the time between two refreshes as the system has it, 0: not known
  double newest_cost_ = 0;  // of the frame that is `newest_done_`, when the card went over to it from the one before. 0: not so
  double ahead_ = kAheadLeast;  // so long before a refresh a picture must be ready, or the next one shows it
  double refreshed_ = 0;        // the newest refresh, when the system tells them and not the driver
  double refresh_heard_ = 0;    // and when the word of it came
  uint32_t line_ = 0;           // the pictures that are to go first
  bool draining_ = false;       // the next frame waits for that
  uint32_t drained_ = 0;        // the word of the screen at which one did last
  uint32_t follows_ = 0;        // how often it looked as if the screen followed the pictures
  bool kept_ = false;           // a picture is ready sooner than it has to be
  // Whole refreshes that it is ready sooner still, at least and at most so many. The pictures lost so far, by the refreshes that
  // went by without a new one, as the last word has it and the one before, and how many of them were counted.
  uint32_t more_ = 0, least_ = 0, most_ = kMoreMost, lost_ = 0;
  int behind_ = 0, behind_before_ = 0, counted_ = 0;
  // The last times that pictures were late: the last of them, how many refreshes were in hand, how many pictures were lost
  // with them, and how many in hand would have been enough.
  static constexpr uint32_t kStops = 64;
  struct Stop {
    uint64_t last = 0;
    uint32_t had = 0, lost = 0, needs = 0;
  } stops_[kStops] = {};
  uint32_t stop_count_ = 0;
  // The frame limit: its time for a frame, and for how many refreshes a picture stands with it, up to the frame of this
  // number. Behind that, when nobody asks for the limit any more, it is one.
  double period_ = 0;
  uint32_t each_ = 1;
  uint64_t each_until_ = 0;
  // Where a picture stands for several refreshes each frame has its place, so many refreshes behind the one before: the refresh
  // of this frame. A picture that comes late takes nothing from the next one's place. 0: none yet.
  double place_ = 0;
  uint64_t placed_ = 0;
  uint32_t between_ = 0;   // the pictures that came between two refreshes, less those that did not
  uint32_t followed_ = 0;  // those whose time went with the card's and not with the refreshes, less the others
  uint32_t on_beat_ = 0;   // the frames since the pictures keep to the screen's beat, 0: they do not
  bool off_beat_ = false;  // they came faster than that: the screen follows the pictures, or shows them at once
  static constexpr double kAheadLeast = 1.5;
};

}  // namespace bf::sync

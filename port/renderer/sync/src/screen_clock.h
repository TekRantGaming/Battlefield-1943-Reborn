// A clock that keeps to the screen, for a frame limit that stands in for V-Sync.
//
// With MAILBOX the driver waits for no screen: it shows the newest picture that is ready at each refresh. A limit of as many
// frames as the screen shows holds the game then, by a clock of its own, and two clocks are never quite the same (a screen of
// 60.00 that the system calls 59.86). So the pictures wander across the refresh. While they come out close to it, a
// millisecond of unrest decides on which side of it one lands: two before the same refresh and none before the next. On a ROG
// Ally that was two pictures dropped and two shown twice in each second.
//
// The driver tells when each picture was seen, and the card when it was through with it. So it is known where the refreshes
// lie and how long after its swap a picture is ready, the quickest and the slowest one of the last seconds. The limit's clock
// is moved by some hundredths of a millisecond a frame until both have the same room: the slowest before the refresh that it
// is made for, the quickest behind the one before, where it would push the last picture out. A card in a handheld changes
// its clock all the time: on the Ally a picture takes 0.8 ms or 4.9, and at 120 Hz that is half of a refresh. A picture is
// hardly older so than it is on average with a clock that wanders.
//
// Nothing here waits. It only gives the limit's clock a push that has a bound (kMostPush of a refresh), and none when too
// little is known, when the driver is silent or says what cannot be, and when the pushes move nothing, as on a screen that
// follows the pictures and has no beat of its own.
//
// All times are milliseconds of one clock that only goes forward. Any thread may call.
#pragma once
#include <cstdint>
#include <mutex>

namespace bf::sync {

class ScreenClock {
 public:
  // How often the screen refreshes in a second, as the system has it (1% beside the truth is near enough), 0: nobody knows.
  // Another rate than before: all is forgotten.
  void screen_rate(double hertz);
  // The card is through with the picture of this number. Each number is above the one before.
  void done(uint64_t number, double at);
  // The driver's word that the picture was seen, one after the other. A dropped one's word comes when the next replaces it.
  void shown(uint64_t number, double at);
  // At each swap, that of the picture `number`: how much later than by the limit's own clock, of `period` for a frame, it is
  // to be, in milliseconds; less than 0: sooner. By that clock it is due at `due`. `waits`: the limit holds this frame. When
  // it does not, the game is slower than the screen, and a push would do nothing.
  double push(uint64_t number, double now, double due, double period, bool waits);

  struct Known {
    double refresh = 0;  // measured by the words, 0: not known
    double least = 0;    // so long before its refresh the slowest picture is ready
    double most = 0;     // and the quickest one, which should be less than a refresh and what the system needs
    uint64_t pushed = 0, rested = 0;  // frames, and how often it gave up
  };
  Known known() const;

 private:
  struct Word {
    double at = 0;
    int64_t refresh = 0;  // counted from the first
  };
  void forget_locked();
  void take_locked(uint64_t number, double at);
  void look_locked(double left, bool missed);
  void work_locked();
  double beat_locked() const;  // one of the refreshes, by the middle of the newest words

  static constexpr uint32_t kDone = 64, kWords = 128, kWork = 128, kParts = 16;
  mutable std::mutex lock_;
  double told_ = 0;                // a refresh by the system's rate
  double refresh_ = 0;             // and by the words
  struct Picture {
    uint64_t number = 0;
    double swap = 0, done = 0;
  } pictures_[kDone];
  // From a swap until the card is through: the pictures of now, and the quickest and the slowest of each hundred before.
  float work_[kWork];
  struct Range { float quick = 0, slow = 0; } parts_[kParts], range_;
  uint32_t works_ = 0, part_ = 0;
  uint64_t held_ = 0;              // the newest word, which counts when the next one says that it was no dropped picture's
  double held_at_ = 0;
  Word words_[kWords];
  uint32_t count_ = 0;
  // So long before a refresh the system wants a picture. By how long before one the pictures were ready: those that it took
  // and those that had to wait for the next, in parts of a refresh, the older the less they count.
  static constexpr uint32_t kSteps = 32;
  float took_[kSteps] = {}, missed_[kSteps] = {};
  double lead_ = 0;
  double before_ = 0;              // so long before a refresh the last swap was, within one
  double moved_ = 0, rests_until_ = 0;
  uint64_t pushed_ = 0, rested_ = 0;
};

}  // namespace bf::sync

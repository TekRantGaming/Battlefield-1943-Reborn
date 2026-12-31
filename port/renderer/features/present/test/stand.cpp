// A frame's submits and its present alone, without the game, as fast as they go: a search for the stop for good of
// docs/r2d/platform.md. Twice in some 800 runs of the game the card never did a frame's last submit, the one that
// writes the window's image. This makes the same calls from the same threads (bind_render.cpp, show_frame;
// bind_render_show.cpp; bind_render_begin.cpp, hear_card), some thousand times a second, in a small window behind all
// others.
//
//   stand [--seconds 60] [--frames 0] [--seed 1] [--busy 0.3] [--submits 2] [--binds 40] [--cores hex] [--size 320x180]
//         [--at 0,0] [--mode immediate] [--words one_queue] [--no-fence] [--pokers 0] [--stopper] [--dump file]
//         [--hidden] [--fresh] [--rare 0] [--late 0] [--copies 0] [--pipelines] [--forget image|memory]
//         [--no-nudge] [--fps 0] [--new 0] [--load 0] [--show-when 0] [--words-late 0]
//         [--old-order] [--copy-all] [--wait-first]
//   stand --pose idle|limit|image|unbound|binding|point|long [--dump prefix]
//   stand --between [--words one_queue]
//   stand --hog 4096 [--leave 1024] [--seconds 60]
//
// The window is visible, because a program that locked with a hidden one could not be ended, and small: 640 x 360 real
// pixels at most on the desktop of who sits there, dark and without colours. Larger only on a desktop of its own.
//
// The order is the one of PresenterConfig::in_order: no submit waits for a word of ours. --old-order is the way before.
// --copy-all: every picture is copied. --wait-first: the thread that draws waits before the last pass, as in the game.
//
// --may-lock: what holds our word for a submit back while pictures are shown can stop the driver for good
// (docs/r2d/temporal.md, "Two ways to the screen"), and such a program may stay in Windows' list until the PC restarts:
// --old-order with --show-when 1 to 3 or with --words-late, --forget, --pose image, unbound, binding and point, and with
// --old-order the word signal_lost. Without this they are refused, and with a hidden window always.
//
// --busy: the card's work before a frame, in ms on average. --submits: so many small ones at most before the last.
// --binds: memory is bound in front of a submit once in so many frames, 0 never. --fresh: memory that the driver has
// just made, each time. --no-fence: the driver tells the card that an image is free, with its own semaphore. --pokers:
// so many threads more tell the card what images are free, without a pause, so that this falls into the moment of a
// submit too. --stopper: a thread stops every other one for a moment, again and again, as a profiler.
//
// --rare: binds after a pause of a tenth of so many ms to all of them, by chance, in place of --binds. --late: an
// image's fence counts as signalled only up to so many ms after it was asked for, by chance, so that the card stands
// and waits for our word. --copies: once in so many frames, and with every bind, the last submit waits for a copy on
// the other queue too. --pipelines: with every bind another thread makes a new pipeline.
//
// --new: so many new graphics pipelines a second, with a large program that no store has, made by three threads beside
// the one that draws, as the game's are. Each is drawn with for three seconds from the first frame that finds it, then
// put away. --load: so many of them at once before the first frame, and as many again every 20 s, as at a map's load.
// stand.py names a folder for them in __GL_SHADER_DISK_CACHE_PATH, so that they do not push the player's shaders out.
//
// --no-nudge: the queue tells a card that stands everything once more after 0.1 s (Queue::look_for_stop), and a lost
// wake would be over before anybody saw it. Those second words are swallowed, for images and for memory.
//
// --fps: no more than so many frames a second, to run for hours beside other work.
//
// --show-when: present::ShowWhen. With 1 to 3 the presenter holds two images, so a picture's show call can come behind
// the next picture's submit, which may still wait for our word. How often that was so is counted.
//
// --words-late: our word for an image reaches the driver so many ms after our presenter gave it, every one, while the
// presenter goes on as if it had and hands the picture over. The program itself never does that: it waits for the image
// before it shows (Presenter::show_oldest).
//
// --between: no frames. Four submits of 5 ms each go to the drawing queue, and 2 ms later a copy of a picture's size to
// the presents' queue. The card's own clock says whether the copy ran between them.
//
// --hog: no frames, but another program that takes up to so many MB of the card's memory and gives them back, piece by
// piece and all the time, as games beside ours do. It leaves --leave MB by the driver's own count, and gives back when
// others need more, or when Windows can promise less than 7 GB.
//
// --forget: to try what follows. After 2,000 frames one word for the card is swallowed, an image's or a bind's, so it
// stands.
//
// --pose: one known reason to stand, made on purpose at frame 3,000, for a look at what the driver's own threads do
// then. Dumps as the game writes them go to PREFIX-1.dmp and so on, after 1.5, 8 and 21 s, and at 22 s the program
// lets the card go on. idle: no frame and nothing to do. limit: frames as ever, eight dumps. image: no word for any
// image. unbound: the bind is never given to the driver. binding: the driver has the bind, and the bind waits. point: a
// submit waits for a value of ours. long: nothing is missing, the submit's work takes 1 s (dumps after 0.3 and 0.6 s).
//
// Code 0: no stop. 9: the frames stood, and what each semaphore is at, the last calls of every thread and what let it
// go on are in the output. 3: another fault.
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "../src/presenter.h"
#include "stand_frag.inc"  // both made by stand.py, from stand.frag and stand.vert
#include "stand_vert.inc"

#if !defined(_WIN32)
int main() { return std::puts("stand: Windows alone"), 0; }
#else
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <tlhelp32.h>

namespace {

using namespace bf::render;
using namespace bf::render::present;
using Clock = std::chrono::steady_clock;
const Clock::time_point g_begun = Clock::now();
double ms_now() { return std::chrono::duration<double, std::milli>(Clock::now() - g_begun).count(); }

struct Options {
  double seconds = 60.0, busy = 0.3;
  uint64_t frames = 0;
  uint32_t seed = 1, submits = 2, binds = 40, width = 320, height = 180, pokers = 0, hog = 0, leave = 1024, rare = 0,
           late = 0, copies = 0, fps = 0, news = 0, load = 0, words_late = 0, show_when = 0;
  int x = 0, y = 0;
  bool fence = true, stopper = false, hidden = false, fresh = false, pipelines = false, nudge = true, between = false,
       may_lock = false, old_order = false, copy_all = false, wait_first = false;
  std::string mode = "immediate", words, dump, forget, pose;
  uint64_t cores = 0;
} g_o;

// ---- the last calls of all threads, for the lines of a stop ----

backend::Functions g_given;  // the driver's
VkQueue g_graphics = VK_NULL_HANDLE;
std::atomic<VkSemaphore> g_done{VK_NULL_HANDLE}, g_bound{VK_NULL_HANDLE}, g_arrived{VK_NULL_HANDLE},
    g_copied{VK_NULL_HANDLE};
std::atomic<uint64_t> g_handed{0}, g_bound_last{0}, g_arrived_last{0}, g_signals{0}, g_in_submit{0};
std::atomic<uint64_t> g_swallowed{0};
std::atomic<int> g_code{0};
std::atomic<uint64_t> g_waits_for{0},
    g_behind{0};                     // the last image a submit waits for; presents on its queue behind it
std::atomic<uint64_t> g_waiting{0};  // the image's value of a submit that is just being handed over

struct Call {
  double from = 0.0, to = 0.0;
  uint32_t thread = 0;
  const char* what = "";
  uint64_t a = 0, b = 0, c = 0;
  int result = 1;
};
constexpr uint32_t kCalls = 256;
std::array<Call, kCalls> g_calls;
std::atomic<uint64_t> g_call{0};
struct Noting {
  Call& call;
  explicit Noting(const char* what, uint64_t a = 0, uint64_t b = 0, uint64_t c = 0) : call(g_calls[g_call++ % kCalls]) {
    call = Call{ms_now(), 0.0, uint32_t(GetCurrentThreadId()), what, a, b, c, 1};
  }
  VkResult done(VkResult r) { return call.to = ms_now(), call.result = int(r), r; }
};

std::atomic<uint64_t> g_frames{0};
std::atomic<bool> g_over{false};

// --pose: 1 while the reason stands, and what it takes to end it.
std::atomic<bool> g_poses{false};
std::atomic<uint64_t> g_held_image{0}, g_held_bind{0};
VkSemaphore g_gate = VK_NULL_HANDLE;
bool poses(const char* kind) { return g_poses.load() && g_o.pose == kind; }

// Once, for --forget.
bool forgets(const char* what) {
  static std::atomic<bool> done{false};
  if (g_o.forget != what || g_frames.load() < 2000 || done.exchange(true)) return false;
  return std::printf("%10.1f ms: the word for the %s is swallowed now\n", ms_now(), what), true;
}

const VkTimelineSemaphoreSubmitInfo* values_of(const void* next) {
  for (auto* s = static_cast<const VkBaseInStructure*>(next); s; s = s->pNext)
    if (s->sType == VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO)
      return reinterpret_cast<const VkTimelineSemaphoreSubmitInfo*>(s);
  return nullptr;
}

// Did the card stand at a submit that waits for an image when the word for it came, or was it busy before it still?
struct AtImage {
  std::atomic<uint64_t> value{0}, point{0};
  std::atomic<double> handed{0.0};
};
std::array<AtImage, 64> g_at_image;
std::atomic<uint64_t> g_stood{0}, g_busy{0}, g_long{0}, g_all_three{0};
std::atomic<double> g_longest{0.0};

void told_image(VkDevice d, uint64_t value) {
  uint64_t done = 0;
  bool asked = false;
  for (AtImage& a : g_at_image) {
    uint64_t v = a.value.load();
    if (!v || v > value || !a.value.compare_exchange_strong(v, 0)) continue;
    if (!asked) g_given.vkGetSemaphoreCounterValue(d, g_done.load(), &done), asked = true;
    const double ms = ms_now() - a.handed.load();
    if (done + 1 == a.point.load()) {
      ++g_stood, g_long += ms > 1.0;
      if (ms > g_longest.load()) g_longest.store(ms);
    } else {
      ++g_busy;
    }
  }
}

// --late: a fence of an image is not signalled before its time.
struct Late {
  std::atomic<VkFence> fence{VK_NULL_HANDLE};
  std::atomic<double> until{0.0};
};
std::array<Late, 32> g_late;

double late_until(VkFence f) {
  if (g_o.late)
    for (const Late& l : g_late)
      if (l.fence.load() == f) return l.until.load();
  return 0.0;
}
VKAPI_ATTR VkResult VKAPI_CALL late_status(VkDevice d, VkFence f) {
  return ms_now() < late_until(f) ? VK_NOT_READY : g_given.vkGetFenceStatus(d, f);
}
VKAPI_ATTR VkResult VKAPI_CALL late_wait(VkDevice d, uint32_t n, const VkFence* f, VkBool32 all, uint64_t timeout) {
  const double until = n == 1 ? late_until(f[0]) : 0.0, end = ms_now() + double(timeout) / 1e6;
  while (ms_now() < std::min(until, end)) std::this_thread::sleep_for(std::chrono::microseconds(100));
  return ms_now() < until ? VK_TIMEOUT : g_given.vkWaitForFences(d, n, f, all, timeout);
}

// What was given to the driver of each timeline: by a submit or a bind that was handed over, or by our own word. A
// submit that waits for more is open, and no picture may be shown while one is (docs/r2d/temporal.md, "Two ways to the
// screen"). The backend has a rule of its own for that. This counts beside it, from the calls alone.
class Open {
 public:
  void given(VkSemaphore s, uint64_t value) {
    const std::lock_guard<std::mutex> hold(lock_);
    uint64_t& last = given_[s];
    last = std::max(last, value);
  }
  template <typename Info>
  void handed(const Info* infos, uint32_t count) {
    const std::lock_guard<std::mutex> hold(lock_);
    for (uint32_t i = 0; i < count; ++i) {
      const auto* v = values_of(infos[i].pNext);
      if (!v) continue;
      for (uint32_t k = 0; k < infos[i].waitSemaphoreCount && k < v->waitSemaphoreValueCount; ++k)
        if (const uint64_t value = v->pWaitSemaphoreValues[k]; value > given_[infos[i].pWaitSemaphores[k]])
          open_.push_back({infos[i].pWaitSemaphores[k], value}), ++submits;
      for (uint32_t k = 0; k < infos[i].signalSemaphoreCount && k < v->signalSemaphoreValueCount; ++k) {
        uint64_t& last = given_[infos[i].pSignalSemaphores[k]];
        last = std::max(last, v->pSignalSemaphoreValues[k]);
      }
    }
  }
  void shown() {
    const std::lock_guard<std::mutex> hold(lock_);
    std::erase_if(open_, [&](const auto& wait) { return wait.second <= given_[wait.first]; });
    ++pictures, shows += !open_.empty();
  }
  uint64_t submits = 0, shows = 0, pictures = 0;

 private:
  std::mutex lock_;
  std::map<VkSemaphore, uint64_t> given_;
  std::vector<std::pair<VkSemaphore, uint64_t>> open_;
} g_open;

VKAPI_ATTR VkResult VKAPI_CALL noted_submit(VkQueue q, uint32_t n, const VkSubmitInfo* info, VkFence f) {
  uint64_t point = 0, image = 0, memory = 0, copy = 0;
  if (const auto* v = n ? values_of(info->pNext) : nullptr) {
    for (uint32_t i = 0; i < info->signalSemaphoreCount && i < v->signalSemaphoreValueCount; ++i)
      if (v->pSignalSemaphoreValues[i])
        point = v->pSignalSemaphoreValues[i], (q == g_graphics ? g_done : g_copied).store(info->pSignalSemaphores[i]);
    for (uint32_t i = 0; i < info->waitSemaphoreCount && i < v->waitSemaphoreValueCount; ++i) {
      const VkSemaphore one = info->pWaitSemaphores[i];
      (one == g_bound.load() ? memory : one == g_copied.load() ? copy : image) = v->pWaitSemaphoreValues[i];
    }
  }
  g_all_three += image && memory && copy;
  if (AtImage& a = g_at_image[image % g_at_image.size()]; q == g_graphics && image)
    a.point.store(point), a.handed.store(ms_now()), a.value.store(image);
  Noting note(q == g_graphics ? copy ? "submit behind a copy: point, waits for image, for memory"
                                     : "submit: point, waits for image, for memory"
                              : "submit on another queue",
              point, image, memory);
  if (q == g_graphics) g_waiting.store(image);
  if (q == g_graphics && image) g_waits_for.store(image);
  g_open.handed(info, n);
  const VkResult r = g_given.vkQueueSubmit(q, n, info, f);
  if (q == g_graphics) g_waiting.store(0), g_handed.store(point);
  return note.done(r);
}
VKAPI_ATTR VkResult VKAPI_CALL noted_bind(VkQueue q, uint32_t n, const VkBindSparseInfo* info, VkFence f) {
  const auto* v = n ? values_of(info->pNext) : nullptr;
  const uint64_t value = v && v->signalSemaphoreValueCount ? v->pSignalSemaphoreValues[0] : 0;
  if (value) g_bound.store(info->pSignalSemaphores[0]);
  Noting note("bind: signals for memory", value);
  if (forgets("memory")) return note.done(VK_SUCCESS);
  if (poses("unbound")) return g_held_bind.store(value), note.done(VK_SUCCESS);
  if (poses("binding")) {
    const uint64_t one = 1;
    VkTimelineSemaphoreSubmitInfo values = *v;
    VkBindSparseInfo waits = *info;
    values.waitSemaphoreValueCount = 1, values.pWaitSemaphoreValues = &one;
    waits.pNext = &values, waits.waitSemaphoreCount = 1, waits.pWaitSemaphores = &g_gate;
    g_bound_last.store(value);
    return note.done(g_given.vkQueueBindSparse(q, 1, &waits, f));
  }
  g_open.handed(info, n);
  const VkResult r = g_given.vkQueueBindSparse(q, n, info, f);
  g_bound_last.store(value);
  return note.done(r);
}
// --words-late: the words on their way to the driver, in their order, given by a thread of their own.
class LateWords {
 public:
  void add(VkDevice d, VkSemaphore s, uint64_t value) {
    const std::lock_guard<std::mutex> hold(lock_);
    if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
    words_.push_back({d, s, value, ms_now() + double(g_o.words_late)}), told_.notify_one();
  }
  void stop() {
    {
      const std::lock_guard<std::mutex> hold(lock_);
      stop_ = true;
    }
    told_.notify_one();
    if (thread_.joinable()) thread_.join();
    std::printf("%llu words were given %u ms late, the longest call took %.1f ms\n", (unsigned long long)given_,
                g_o.words_late, longest_);
  }

 private:
  struct Word {
    VkDevice device;
    VkSemaphore semaphore;
    uint64_t value;
    double due;
  };
  void run() {
    for (std::unique_lock<std::mutex> hold(lock_);;) {
      told_.wait(hold, [&] { return stop_ || !words_.empty(); });
      if (words_.empty()) return;
      const Word word = words_.front();
      words_.pop_front();
      hold.unlock();
      while (ms_now() < word.due) Sleep(1);
      const double from = ms_now();
      VkSemaphoreSignalInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
      info.semaphore = word.semaphore, info.value = word.value;
      Noting note("a late word: for image", word.value);
      g_open.given(word.semaphore, word.value);
      note.done(g_given.vkSignalSemaphore(word.device, &info));
      longest_ = std::max(longest_, ms_now() - from), ++given_;
      hold.lock();
    }
  }
  std::mutex lock_;
  std::condition_variable told_;
  std::deque<Word> words_;
  std::thread thread_;
  bool stop_ = false;
  uint64_t given_ = 0;
  double longest_ = 0.0;
} g_late_words;

VKAPI_ATTR VkResult VKAPI_CALL noted_signal(VkDevice d, const VkSemaphoreSignalInfo* info) {
  // An image's own value is a multiple of 4 (Swapchain::kPerImage), and nobody but the driver tells of memory. What the
  // queue tells far ahead, at the end of a stop, goes through.
  const bool memory = info->semaphore == g_bound.load();
  const uint64_t last = memory ? g_bound_last.load() : g_arrived_last.load();
  if (!g_o.nudge && info->value < last + 1000 && (memory || info->value % 4)) {
    Noting note("a second word, swallowed: value, for memory", info->value, memory);
    return ++g_swallowed, note.done(VK_SUCCESS);
  }
  g_arrived.store(info->semaphore);
  Noting note("signal: for image, while a submit was handed over that waits for", info->value, g_waiting.load());
  ++g_signals;
  if (forgets("image")) return note.done(VK_SUCCESS);
  if (poses("image")) return g_held_image.store(info->value), note.done(VK_SUCCESS);
  if (g_o.words_late && !memory) {
    g_late_words.add(d, info->semaphore, info->value), g_arrived_last.store(info->value);
    return note.done(VK_SUCCESS);
  }
  told_image(d, info->value);
  g_open.given(info->semaphore, info->value);
  const VkResult r = g_given.vkSignalSemaphore(d, info);
  if (const uint64_t w = g_waiting.load(); w && w <= info->value) ++g_in_submit;
  g_arrived_last.store(info->value);
  return note.done(r);
}
VKAPI_ATTR VkResult VKAPI_CALL noted_acquire(VkDevice d, VkSwapchainKHR c, uint64_t t, VkSemaphore s, VkFence f,
                                             uint32_t* i) {
  Noting note("acquire: image", 0, t);
  if (g_o.late && f) {  // one thread asks for images
    static std::minstd_rand rng(g_o.seed);
    static uint32_t last = 0;
    Late* l = nullptr;
    for (Late& one : g_late)
      if (one.fence.load() == f) l = &one;
    if (!l) l = &g_late[last++ % g_late.size()];
    l->until.store(ms_now() + double(g_o.late) * double(rng() % 1000) / 1000.0), l->fence.store(f);
  }
  const VkResult r = g_given.vkAcquireNextImageKHR(d, c, t, s, f, i);
  note.call.a = r >= 0 && r != VK_TIMEOUT && r != VK_NOT_READY ? *i : 99;
  return note.done(r);
}
VKAPI_ATTR VkResult VKAPI_CALL noted_present(VkQueue q, const VkPresentInfoKHR* info) {
  const uint64_t waits = g_waits_for.load();
  const bool behind = q == g_graphics && waits > g_arrived_last.load();
  if (behind) ++g_behind;
  g_open.shown();
  Noting note(behind ? "present behind a submit that waits: image, for" : "present: image", info->pImageIndices[0],
              behind ? waits : 0);
  return note.done(g_given.vkQueuePresentKHR(q, info));
}

void log_line(int level, const char* text) {
  static std::atomic<int> binds{0};  // the queue tells each of them, and here are thousands
  if (std::strncmp(text, "memory: bind", 12) == 0 && ++binds > 5) return;
  std::printf("%10.1f ms [%s] %s\n", ms_now(), level <= 0 ? "info" : level == 1 ? "warning" : "error", text);
}

// ---- the threads ----

// bind_render_show.cpp's thread: shows the pictures in their order.
class Shower {
 public:
  explicit Shower(Presenter& presenter)
      : thread_([this, &presenter] {
          for (uint64_t done = 0;;) {
            uint64_t asked = asked_.load(std::memory_order_acquire);
            while (asked == done) {
              asked_.wait(asked);
              asked = asked_.load(std::memory_order_acquire);
            }
            ++done;
            if (stop_.load() && done == asked) return;
            presenter.show();
          }
        }) {}
  void show() { asked_.fetch_add(1), asked_.notify_one(); }
  void stop() { stop_.store(true), show(), thread_.join(); }

 private:
  std::atomic<uint64_t> asked_{0};
  std::atomic<bool> stop_{false};
  std::thread thread_;
};

// bind_render_begin.cpp's thread "BF Card": waits for the last submit of every frame, beside the thread that draws.
class Hearer {
 public:
  explicit Hearer(backend::Queue& queue)
      : thread_([this, &queue] {
          for (uint64_t number = 0; !g_over.load();) {
            uint64_t last = last_.load(std::memory_order_acquire);
            while (last == number && !g_over.load()) {
              last_.wait(last);
              last = last_.load(std::memory_order_acquire);
            }
            number = std::max(number + 1, last > 7 ? last - 7 : 0);
            if (number > last) continue;
            queue.wait(points_[number % 16].load());
          }
        }) {}
  void submitted(uint64_t number, uint64_t point) {
    points_[number % 16].store(point), last_.store(number, std::memory_order_release), last_.notify_one();
  }
  void stop() { last_.fetch_add(1), last_.notify_one(), thread_.join(); }

 private:
  std::array<std::atomic<uint64_t>, 16> points_{};
  std::atomic<uint64_t> last_{0};
  std::thread thread_;
};

// The profiler of the first stop's run (bind_render_profile.cpp, BF_RENDER_PROFILE_ALL).
void stop_threads() {
  const DWORD own = GetCurrentThreadId();
  std::vector<HANDLE> threads;
  for (uint32_t round = 0; !g_over.load(); ++round) {
    if (round % 100 == 0) {
      for (HANDLE h : threads) CloseHandle(h);
      threads.clear();
      const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
      THREADENTRY32 e{sizeof(e)};
      for (BOOL more = Thread32First(all, &e); more; more = Thread32Next(all, &e))
        if (e.th32OwnerProcessID == GetCurrentProcessId() && e.th32ThreadID != own)
          if (HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, e.th32ThreadID))
            threads.push_back(h);
      CloseHandle(all);
    }
    for (HANDLE h : threads) {
      if (SuspendThread(h) == DWORD(-1)) continue;
      CONTEXT context{};
      context.ContextFlags = CONTEXT_FULL;
      GetThreadContext(h, &context);
      ResumeThread(h);
    }
    Sleep(1);
  }
}

// A new pipeline each time that `asked` rises, on a thread of its own as in the game. An empty program, each time with
// another size of its groups, so that no cache has it.
void make_pipelines(backend::Device& device, std::atomic<uint32_t>& asked) {
  const backend::Functions& fn = device.fn;
  VkPipelineLayoutCreateInfo none{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  VkPipelineLayout layout = VK_NULL_HANDLE;
  if (fn.vkCreatePipelineLayout(device.handle, &none, nullptr, &layout) != VK_SUCCESS) return;
  for (uint32_t done = 0; !g_over.load(); ++done) {
    while (asked.load() == done) asked.wait(done);
    if (g_over.load()) break;
    const uint32_t code[] = {0x07230203,
                             0x10000,
                             0,
                             5,
                             0,
                             2u << 16 | 17,
                             1,
                             3u << 16 | 14,
                             0,
                             1,
                             5u << 16 | 15,
                             5,
                             1,
                             0x6E69616D,
                             0,
                             6u << 16 | 16,
                             1,
                             17,
                             1 + done % 128,
                             1 + done / 128 % 8,
                             1,
                             2u << 16 | 19,
                             2,
                             3u << 16 | 33,
                             3,
                             2,
                             5u << 16 | 54,
                             2,
                             1,
                             0,
                             3,
                             2u << 16 | 248,
                             4,
                             1u << 16 | 253,
                             1u << 16 | 56};
    VkShaderModuleCreateInfo program{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    program.codeSize = sizeof(code), program.pCode = code;
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT, info.stage.pName = "main", info.layout = layout;
    VkPipeline made = VK_NULL_HANDLE;
    if (fn.vkCreateShaderModule(device.handle, &program, nullptr, &info.stage.module) != VK_SUCCESS) break;
    if (fn.vkCreateComputePipelines(device.handle, VK_NULL_HANDLE, 1, &info, nullptr, &made) != VK_SUCCESS)
      std::printf("stand: a pipeline was refused\n");
    fn.vkDestroyPipeline(device.handle, made, nullptr);
    fn.vkDestroyShaderModule(device.handle, info.stage.module, nullptr);
  }
  fn.vkDestroyPipelineLayout(device.handle, layout, nullptr);
}

// Three threads make pipelines that no store has, and the thread that draws uses each for some seconds.
class Makers {
 public:
  Makers(backend::Device& device, uint32_t a_second, uint32_t load)
      : device_(device), a_second_(a_second), load_(load) {
    const auto module = [&](const uint32_t* code, size_t bytes, VkShaderModule& out) {
      VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      info.codeSize = bytes, info.pCode = code;
      return device.fn.vkCreateShaderModule(device.handle, &info, nullptr, &out) == VK_SUCCESS;
    };
    VkPipelineLayoutCreateInfo none{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    good_ = module(kStandVert, sizeof(kStandVert), vertex_) && module(kStandFrag, sizeof(kStandFrag), pixel_) &&
            device.fn.vkCreatePipelineLayout(device.handle, &none, nullptr, &layout_) == VK_SUCCESS;
  }
  bool good() const { return good_; }
  // In the window's pass. The first call tells the makers the window's format.
  void draw(VkCommandBuffer cmd, VkFormat format, uint32_t width, uint32_t height) {
    if (threads_.empty()) {
      format_ = format;
      for (uint32_t i = 0; i < 3; ++i) threads_.emplace_back([this, i] { work(i); });
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      for (VkPipeline p : ready_) used_.push_back({p, ms_now() + 3000.0, 0});
      made_ += ready_.size(), ready_.clear();
    }
    const backend::Functions& fn = device_.fn;
    while (!used_.empty() && ms_now() > used_.front().until && device_.graphics.passed(used_.front().point)) {
      fn.vkDestroyPipeline(device_.handle, used_.front().pipeline, nullptr);
      used_.pop_front();
    }
    const uint32_t across = std::max(1u, width / 16), down = std::max(1u, height / 16);
    const VkRect2D all{{0, 0}, {width, height}};
    fn.vkCmdSetScissor(cmd, 0, 1, &all);
    for (size_t i = 0; i < used_.size(); ++i) {
      if (ms_now() > used_[i].until) continue;
      const VkViewport part{float(i % across * 16), float(i / across % down * 16), 16, 16, 0, 1};
      fn.vkCmdSetViewport(cmd, 0, 1, &part);
      fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, used_[i].pipeline);
      fn.vkCmdDraw(cmd, 3, 1, 0, 0);
      used_[i].point = ~uint64_t(0);
    }
  }
  void submitted(uint64_t point) {
    for (Used& u : used_)
      if (u.point == ~uint64_t(0)) u.point = point;
  }
  uint64_t made() const { return made_; }
  void stop() {  // the card has done all
    for (std::thread& t : threads_) t.join();
    for (VkPipeline p : ready_) device_.fn.vkDestroyPipeline(device_.handle, p, nullptr);
    for (Used& u : used_) device_.fn.vkDestroyPipeline(device_.handle, u.pipeline, nullptr);
    device_.fn.vkDestroyPipelineLayout(device_.handle, layout_, nullptr);
    device_.fn.vkDestroyShaderModule(device_.handle, vertex_, nullptr);
    device_.fn.vkDestroyShaderModule(device_.handle, pixel_, nullptr);
  }

 private:
  struct Used {
    VkPipeline pipeline;
    double until;
    uint64_t point;
  };
  void work(uint32_t which) {
    std::mt19937 rng(g_o.seed * 31 + which + uint32_t(Clock::now().time_since_epoch().count()));
    double next_load = ms_now();
    for (uint32_t left = 0; !g_over.load();) {
      if (load_ && ms_now() >= next_load) left = load_ / 3, next_load += 20000.0;
      if (left) {
        --left;
      } else if (a_second_) {
        Sleep(DWORD(3000.0 / a_second_ * 2.0 * double(rng() % 1000) / 1000.0));
      } else {
        Sleep(20);
        continue;
      }
      if (const VkPipeline p = make(rng())) {
        std::lock_guard<std::mutex> lock(mutex_);
        ready_.push_back(p);
      }
    }
  }
  VkPipeline make(uint32_t seed) {
    const uint32_t constants[2] = {seed, 6 + seed % 5};
    const VkSpecializationMapEntry entries[2] = {{0, 0, 4}, {1, 4, 4}};
    const VkSpecializationInfo special{2, entries, sizeof(constants), constants};
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (VkPipelineShaderStageCreateInfo& s : stages)
      s.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, s.pName = "main", s.pSpecializationInfo = &special;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT, stages[0].module = vertex_;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT, stages[1].module = pixel_;
    VkPipelineVertexInputStateCreateInfo vertices{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo shape{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    shape.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo view{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    view.viewportCount = view.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.cullMode = VK_CULL_MODE_NONE, raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = 15;
    VkPipelineColorBlendStateCreateInfo blends{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blends.attachmentCount = 1, blends.pAttachments = &blend;
    const VkDynamicState moving[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2, dynamic.pDynamicStates = moving;
    VkPipelineRenderingCreateInfo target{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    target.colorAttachmentCount = 1, target.pColorAttachmentFormats = &format_;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &target};
    info.stageCount = 2, info.pStages = stages, info.pVertexInputState = &vertices, info.pInputAssemblyState = &shape;
    info.pViewportState = &view, info.pRasterizationState = &raster, info.pMultisampleState = &samples;
    info.pColorBlendState = &blends, info.pDynamicState = &dynamic, info.layout = layout_;
    VkPipeline made = VK_NULL_HANDLE;
    if (device_.fn.vkCreateGraphicsPipelines(device_.handle, VK_NULL_HANDLE, 1, &info, nullptr, &made) != VK_SUCCESS)
      std::printf("stand: a pipeline was refused\n");
    return made;
  }

  backend::Device& device_;
  const uint32_t a_second_, load_;
  bool good_ = false;
  VkShaderModule vertex_ = VK_NULL_HANDLE, pixel_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkFormat format_ = VK_FORMAT_UNDEFINED;
  std::mutex mutex_;
  std::vector<VkPipeline> ready_;
  std::deque<Used> used_;
  uint64_t made_ = 0;
  std::vector<std::thread> threads_;
};

// ---- a stop ----

uint64_t value_now(VkDevice d, VkSemaphore s) {
  uint64_t v = 0;
  return s && g_given.vkGetSemaphoreCounterValue(d, s, &v) == VK_SUCCESS ? v : ~uint64_t(0);
}

void say_values(VkDevice d) {
  std::printf("  the card did %llu of %llu; memory bound %llu of %llu; images told %llu of %llu; frames %llu\n",
              (unsigned long long)value_now(d, g_done), (unsigned long long)g_handed.load(),
              (unsigned long long)(g_bound.load() ? value_now(d, g_bound) : 0), (unsigned long long)g_bound_last.load(),
              (unsigned long long)(g_arrived.load() ? value_now(d, g_arrived) : 0),
              (unsigned long long)g_arrived_last.load(), (unsigned long long)g_frames.load());
}

// `type`: the whole memory, the handles and the threads' times. Or 0x1044: what the game's own crash dump holds
// (crash_memory.cpp), and the handles.
void write_dump(const char* path, int type = 0x1806) {
  using Write = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, int, void*, void*, void*);
  const HMODULE help = LoadLibraryW(L"dbghelp.dll");
  const auto write =
      help ? reinterpret_cast<Write>(reinterpret_cast<void*>(GetProcAddress(help, "MiniDumpWriteDump"))) : nullptr;
  const HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (write && file != INVALID_HANDLE_VALUE)
    std::printf("  dump: %d, %s\n",
                int(write(GetCurrentProcess(), GetCurrentProcessId(), file, type, nullptr, nullptr, nullptr)), path);
  if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
}

// Looks at the frames ten times a second. When none came at ten looks and more, for 2 s, it writes everything down.
// That long the whole card stands now and then, for every program on it, when games fill it. After 6 s it is worth a
// dump.
void watch(backend::Device& device) {
  const VkDevice d = device.handle;
  const VkQueue presents = device.present_queue().handle;
  uint64_t seen = 0;
  uint32_t looks = 0;
  double since = ms_now(), told = since;
  uint64_t told_frames = 0;
  bool written = false, dumped = false;
  while (!g_over.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const uint64_t frames = g_frames.load();
    const double now = ms_now();
    if (now - told > 10000.0) {
      std::printf(
          "%10.1f ms: %llu frames, %.0f a second, %llu images told by us, %llu of them while their submit was handed "
          "over, %llu binds, the card stood at %llu waits for an image\n",
          now, (unsigned long long)frames, double(frames - told_frames) * 1000.0 / (now - told),
          (unsigned long long)g_signals.load(), (unsigned long long)g_in_submit.load(),
          (unsigned long long)g_bound_last.load(), (unsigned long long)g_stood.load());
      told = now, told_frames = frames;
    }
    if (frames != seen) {
      if (written) std::printf("IT WENT ON after %.0f ms\n", now - since), say_values(d);
      seen = frames, since = now, looks = 0, written = dumped = false;
      continue;
    }
    ++looks;
    if (!written && looks >= 10 && now - since > 2000.0) {
      written = true;
      std::printf("THE FRAMES STAND since %.1f ms\n", since);
      say_values(d);
      const uint64_t last = g_call.load();
      for (uint64_t i = last > 80 ? last - 80 : 0; i < last; ++i) {
        const Call& c = g_calls[i % kCalls];
        std::printf("  %12.4f to %12.4f  thread %5u  %s %llu, %llu, %llu: %d\n", c.from, c.to, c.thread, c.what,
                    (unsigned long long)c.a, (unsigned long long)c.b, (unsigned long long)c.c, c.result);
      }
    }
    if (!dumped && g_o.pose.empty() && looks >= 40 && now - since > 6000.0) {
      dumped = true;
      say_values(d);
      if (!g_o.dump.empty()) write_dump(g_o.dump.c_str());
    }
    // Later than anything that the queue does about it itself. Then one word more on each semaphore, the image's first.
    if (now - since < 12000.0 || !g_o.pose.empty()) continue;
    const uint64_t before = value_now(d, g_done);
    const auto moved = [&](const char* what) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1500));
      const bool goes = value_now(d, g_done) != before;
      std::printf("  %s: %s\n", what, goes ? "THE CARD GOES ON" : "nothing");
      say_values(d);
      return goes;
    };
    const auto one_more = [&](VkSemaphore s) {
      VkSemaphoreSignalInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
      info.semaphore = s, info.value = value_now(d, s) + 1;
      return s && g_given.vkSignalSemaphore(d, &info) == VK_SUCCESS;
    };
    if (!moved("nothing done, 12 s after the last frame") &&
        !(one_more(g_arrived) && moved("one more word for the image")) &&
        !(one_more(g_bound) && moved("one more word for the memory"))) {
      VkSubmitInfo none{VK_STRUCTURE_TYPE_SUBMIT_INFO};
      if (presents != g_graphics)
        g_given.vkQueueSubmit(presents, 1, &none, VK_NULL_HANDLE), moved("an empty submit on the presents' queue");
    }
    std::printf("STOOD FOR GOOD after %llu frames\n", (unsigned long long)frames);
    // No program may end while the card stands with its submits (docs/r2d/platform.md). The queue itself calls the
    // device lost after 30 s and tells the card far ahead.
    for (int i = 0; i < 400 && value_now(d, g_done) == before && !device.lost(); ++i) Sleep(100);
    if (device.lost()) Sleep(3000);
    say_values(d);
    g_code.store(9);  // and the frames end
    return;
  }
}

// The driver's own calls can stand too, in Windows, each waiting for the other: a show call made while a submit still
// waits for our word (docs/r2d/temporal.md, "Two ways to the screen"). Then `watch` never comes to its end. This calls
// no driver. A program ended so was gone in 0.09 s and left nothing behind.
void end_alone() {
  uint64_t seen = 0;
  double since = ms_now();
  while (!g_over.load()) {
    Sleep(100);
    if (const uint64_t frames = g_frames.load(); frames != seen) seen = frames, since = ms_now();
    if (ms_now() - since < 50000.0) continue;
    std::printf("STOOD FOR GOOD after %llu frames, and the driver's calls do not come back\n",
                (unsigned long long)seen);
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 9);
  }
}

// --pose, from the moment on in which the frame with the reason is begun.
void pose(VkDevice d) {
  while (!g_poses.load())
    if (g_over.load()) return;
    else Sleep(1);
  const double begun = ms_now();
  int number = 0;
  const auto look = [&](double at) {
    while (ms_now() < begun + at && !g_over.load()) Sleep(1);
    std::printf("%s, %.0f ms after it began:\n", g_o.pose.c_str(), ms_now() - begun);
    say_values(d);
    if (!g_o.dump.empty()) write_dump((g_o.dump + "-" + std::to_string(++number) + ".dmp").c_str(), 0x1044);
  };
  if (g_o.pose == "limit") {
    for (int i = 0; i < 8; ++i) look(200.0 * i + double(i * i));
  } else if (g_o.pose == "long") {
    look(300.0), look(600.0);
  } else {
    look(1500.0), look(8000.0), look(21000.0);
    while (ms_now() < begun + 22000.0) Sleep(1);
  }
  g_poses.store(false);
  VkSemaphoreSignalInfo open{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
  open.semaphore = g_gate, open.value = 1;
  if (g_gate) g_given.vkSignalSemaphore(d, &open);
  open.semaphore = g_arrived.load(), open.value = g_held_image.load();
  if (open.value) g_given.vkSignalSemaphore(d, &open);
  open.semaphore = g_bound.load(), open.value = g_held_bind.load();
  if (open.value) g_given.vkSignalSemaphore(d, &open), g_bound_last.store(open.value);
  Sleep(500);
  std::printf("%s is over\n", g_o.pose.c_str());
  say_values(d);
}

int between(backend::Device& device, backend::CommandPool& pool, VkBuffer target, double fill_ms,
            const std::function<void(VkCommandBuffer, uint32_t)>& work) {
  const backend::Functions& fn = device.fn;
  backend::Queue& other = device.present_queue();
  backend::CommandPool copies;
  VkQueryPool clock = VK_NULL_HANDLE;
  VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  info.queryType = VK_QUERY_TYPE_TIMESTAMP, info.queryCount = 10;
  if (!copies.create(device, other) || fn.vkCreateQueryPool(device.handle, &info, nullptr, &clock) != VK_SUCCESS)
    return 3;
  const double tick = double(device.properties.limits.timestampPeriod) / 1e6;
  const uint32_t times = std::max(1u, uint32_t(5.0 / fill_ms));
  double alone = 0.0, beside = 0.0;
  uint32_t before_end = 0;
  constexpr uint32_t kRounds = 40;
  for (uint32_t round = 0; round < kRounds; ++round) {
    const VkCommandBuffer reset = pool.begin();
    fn.vkCmdResetQueryPool(reset, clock, 0, 10);
    device.graphics.wait(pool.submit(reset));
    uint64_t point = 0;
    for (uint32_t i = 0; i < 4; ++i) {
      const VkCommandBuffer cmd = pool.begin();
      fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, clock, i * 2);
      work(cmd, times);
      fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, clock, i * 2 + 1);
      point = pool.submit(cmd);
    }
    if (round % 2) device.graphics.wait(point);  // every second one alone, to know what the copy takes by itself
    else Sleep(2);
    const VkCommandBuffer cmd = copies.begin();
    fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, clock, 8);
    fn.vkCmdFillBuffer(cmd, target, 0, VK_WHOLE_SIZE, round);
    fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, clock, 9);
    other.wait(copies.submit(cmd));
    device.graphics.wait(point);
    uint64_t at[10] = {};
    if (fn.vkGetQueryPoolResults(device.handle, clock, 0, 10, sizeof(at), at, sizeof(at[0]),
                                 VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) != VK_SUCCESS)
      return 3;
    const auto ms = [&](int i) { return double(int64_t(at[i] - at[0])) * tick; };
    (round % 2 ? alone : beside) += ms(9) - ms(8);
    if (!(round % 2)) before_end += ms(9) < ms(7);
    if (round < 6)
      std::printf("  the work 0.0 to %.2f, %.2f to %.2f, %.2f to %.2f, %.2f to %.2f ms; the copy %.2f to %.2f\n", ms(1),
                  ms(2), ms(3), ms(4), ms(5), ms(6), ms(7), ms(8), ms(9));
  }
  std::printf(
      "%s: in %u of %u rounds the copy was done before the work in front of it; it took %.3f ms beside the "
      "work and %.3f alone\n",
      device.presenter.valid() ? "the presents' queue" : "one queue", before_end, kRounds / 2, beside / (kRounds / 2),
      alone / (kRounds / 2));
  std::fflush(stdout);
  return 0;
}

int hog(backend::Device& device, backend::CommandPool& pool) {
  struct Held {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
  };
  const backend::Functions& fn = device.fn;
  std::vector<Held> held;
  std::mt19937 rng(g_o.seed);
  VkDeviceSize sum = 0, most = 0;
  uint64_t taken = 0, refused = 0;
  double told = ms_now();
  VkPhysicalDeviceMemoryProperties types{};
  fn.vkGetPhysicalDeviceMemoryProperties(device.physical, &types);
  const auto give = [&](size_t i) {
    fn.vkDestroyBuffer(device.handle, held[i].buffer, nullptr);
    fn.vkFreeMemory(device.handle, held[i].memory, nullptr);
    sum -= held[i].size;
    held[i] = held.back(), held.pop_back();
  };
  const auto take = [&](VkDeviceSize size) {
    Held h;
    h.size = size;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size, info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (fn.vkCreateBuffer(device.handle, &info, nullptr, &h.buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements needs{};
    fn.vkGetBufferMemoryRequirements(device.handle, h.buffer, &needs);
    VkMemoryAllocateInfo memory{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    memory.allocationSize = needs.size;
    for (uint32_t t = types.memoryTypeCount; t-- > 0;)
      if ((needs.memoryTypeBits >> t & 1) && types.memoryTypes[t].propertyFlags == VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
        memory.memoryTypeIndex = t;
    if (fn.vkAllocateMemory(device.handle, &memory, nullptr, &h.memory) != VK_SUCCESS ||
        fn.vkBindBufferMemory(device.handle, h.buffer, h.memory, 0) != VK_SUCCESS) {
      fn.vkDestroyBuffer(device.handle, h.buffer, nullptr);
      if (h.memory) fn.vkFreeMemory(device.handle, h.memory, nullptr);
      return false;
    }
    const VkCommandBuffer cmd = pool.begin();
    fn.vkCmdFillBuffer(cmd, h.buffer, 0, VK_WHOLE_SIZE, uint32_t(taken));
    device.graphics.wait(pool.submit(cmd));
    held.push_back(h), sum += size, most = std::max(most, sum), ++taken;
    return true;
  };
  while (ms_now() < g_o.seconds * 1000.0) {
    const backend::CardMemory m = device.card_memory();
    const VkDeviceSize leave = VkDeviceSize(g_o.leave) << 20;
    // Without the driver's count it takes nothing.
    const VkDeviceSize room = m.budget > m.used + leave ? m.budget - m.used - leave : 0;
    const VkDeviceSize over = m.budget < m.used + leave ? m.used + leave - m.budget : 0;
    VkDeviceSize may = std::min(VkDeviceSize(g_o.hog) << 20, over ? sum - std::min(sum, over) : sum + room);
    // Windows promises memory of the PC for what lies on the card, and a guard ends tests when little is left to
    // promise.
    MEMORYSTATUSEX pc{};
    pc.dwLength = sizeof(pc);
    GlobalMemoryStatusEx(&pc);
    if (constexpr DWORDLONG kKeep = DWORDLONG(7) << 30; pc.ullAvailPageFile < kKeep)
      may = std::min(may, sum - std::min(sum, VkDeviceSize(kKeep - pc.ullAvailPageFile)));
    while (sum > may && !held.empty()) give(rng() % held.size());
    const VkDeviceSize size = VkDeviceSize(4u << rng() % 5) << 20;  // 4 to 64 MB
    if (sum + size <= may) refused += !take(size);
    else if (!held.empty()) give(rng() % held.size());
    if (ms_now() - told > 10000.0) {
      told = ms_now();
      std::printf("%10.1f ms: holds %llu MB in %zu pieces, taken %llu times, refused %llu times\n", told,
                  (unsigned long long)(sum >> 20), held.size(), (unsigned long long)taken, (unsigned long long)refused);
    }
    Sleep(1);
  }
  while (!held.empty()) give(held.size() - 1);
  std::printf("NO STOP: the hog held %llu MB at most, taken %llu times, refused %llu times\n",
              (unsigned long long)(most >> 20), (unsigned long long)taken, (unsigned long long)refused);
  return 0;
}

LRESULT CALLBACK window_proc(HWND w, UINT m, WPARAM a, LPARAM b) { return DefWindowProcW(w, m, a, b); }

}  // namespace

int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    const char* v = i + 1 < argc ? argv[i + 1] : "";
    if (a == "--no-fence") g_o.fence = false;
    else if (a == "--stopper") g_o.stopper = true;
    else if (a == "--hidden") g_o.hidden = true;
    else if (a == "--fresh") g_o.fresh = true;
    else if (a == "--pipelines") g_o.pipelines = true;
    else if (a == "--no-nudge") g_o.nudge = false;
    else if (a == "--may-lock") g_o.may_lock = true;
    else if (a == "--old-order") g_o.old_order = true;
    else if (a == "--copy-all") g_o.copy_all = true;
    else if (a == "--wait-first") g_o.wait_first = true;
    else if (a == "--between") g_o.between = true;
    else if (++i >= argc) return std::printf("stand: %s?\n", a.c_str()), 3;
    else if (a == "--seconds") g_o.seconds = std::atof(v);
    else if (a == "--frames") g_o.frames = std::strtoull(v, nullptr, 10);
    else if (a == "--seed") g_o.seed = uint32_t(std::atoi(v));
    else if (a == "--busy") g_o.busy = std::atof(v);
    else if (a == "--submits") g_o.submits = uint32_t(std::atoi(v));
    else if (a == "--binds") g_o.binds = uint32_t(std::atoi(v));
    else if (a == "--pokers") g_o.pokers = uint32_t(std::atoi(v));
    else if (a == "--cores") g_o.cores = std::strtoull(v, nullptr, 16);
    else if (a == "--size") std::sscanf(v, "%ux%u", &g_o.width, &g_o.height);
    else if (a == "--at") std::sscanf(v, "%d,%d", &g_o.x, &g_o.y);
    else if (a == "--mode") g_o.mode = v;
    else if (a == "--words") g_o.words = v;
    else if (a == "--dump") g_o.dump = v;
    else if (a == "--hog") g_o.hog = uint32_t(std::atoi(v)), g_o.hidden = true;
    else if (a == "--fps") g_o.fps = uint32_t(std::atoi(v));
    else if (a == "--rare") g_o.rare = uint32_t(std::atoi(v));
    else if (a == "--late") g_o.late = uint32_t(std::atoi(v));
    else if (a == "--copies") g_o.copies = uint32_t(std::atoi(v));
    else if (a == "--new") g_o.news = uint32_t(std::atoi(v));
    else if (a == "--show-when") g_o.show_when = uint32_t(std::atoi(v)) & 3;
    else if (a == "--words-late") g_o.words_late = uint32_t(std::atoi(v));
    else if (a == "--load") g_o.load = uint32_t(std::atoi(v));
    else if (a == "--leave") g_o.leave = uint32_t(std::atoi(v));
    else if (a == "--forget") g_o.forget = v;
    else if (a == "--pose") g_o.pose = v, g_o.nudge = false;
    else return std::printf("stand: %s?\n", a.c_str()), 3;
  }
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const bool may = (g_o.old_order && (g_o.show_when || g_o.words_late)) || !g_o.forget.empty() || g_o.pose == "image" ||
                   g_o.pose == "unbound" || g_o.pose == "binding" || g_o.pose == "point" ||
                   (g_o.old_order && g_o.words.find("signal_lost") != std::string::npos);
  if (may && (g_o.hidden || !g_o.may_lock))
    return std::puts("stand: this can stop the driver for good, and the program may stay until the PC restarts"), 3;
  if (g_o.cores) SetProcessAffinityMask(GetCurrentProcess(), DWORD_PTR(g_o.cores));
  SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);  // as the game (bind_render.cpp, raise_program)
  backend::set_log(log_line);

  // The window has a thread of its own that answers the system, as in the game. It lies behind all others, takes no
  // focus and has one dark colour, so nothing flickers. It never covers the desktop of who sits there: it has the
  // pixels that it was asked for on a scaled screen too, and 640 x 360 at most. Larger only on a desktop of its own.
  using Aware = BOOL(WINAPI*)(HANDLE);
  const HMODULE user = LoadLibraryW(L"user32.dll");
  const auto aware = user ? reinterpret_cast<Aware>(GetProcAddress(user, "SetProcessDpiAwarenessContext")) : nullptr;
  if (!aware || !aware(reinterpret_cast<HANDLE>(intptr_t(-4)))) return std::puts("FAIL: the screen's scale"), 3;
  wchar_t desktop[64] = {};
  GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, desktop, sizeof(desktop) - 2, nullptr);
  if (!_wcsicmp(desktop, L"Default")) g_o.width = std::min(g_o.width, 640u), g_o.height = std::min(g_o.height, 360u);
  std::atomic<HWND> made{nullptr};
  std::thread window([&] {
    WNDCLASSW wc{};
    wc.lpfnWndProc = window_proc, wc.hInstance = GetModuleHandleW(nullptr), wc.lpszClassName = L"bf_stand_test";
    RegisterClassW(&wc);
    const HWND w =
        CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"bf stand test", WS_POPUP, g_o.x, g_o.y,
                        int(g_o.width), int(g_o.height), nullptr, nullptr, wc.hInstance, nullptr);
    if (w && !g_o.hidden)
      SetWindowPos(w, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    made.store(w ? w : HWND(-1));
    made.notify_one();
    for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) DispatchMessageW(&m);
    if (w) DestroyWindow(w);
  });
  made.wait(nullptr);
  const DWORD window_thread = GetThreadId(window.native_handle());

  std::string error;
  const auto fail = [&](const char* what) {
    std::printf("stand: %s: %s\n", what, error.c_str());
    std::_Exit(3);
    return 3;
  };
  backend::Instance instance;
  backend::InstanceConfig ic;
  ic.pretend = g_o.words;
  if (!instance.create(ic, &error)) return fail("instance");
  backend::Surface surface;
  backend::Window w;
  w.kind = backend::WindowKind::kWin32, w.display = GetModuleHandleW(nullptr), w.window = made.load();
  if (made.load() == HWND(-1) || !surface.create(instance, w, &error)) return fail("window");
  backend::Device device;
  backend::DeviceConfig dc;
  dc.surface = &surface;
  if (!device.create(instance, dc, &error)) return fail("device");
  backend::Allocator allocator;
  if (!allocator.create(device)) return fail("allocator");
  backend::CommandPool pool;
  if (!pool.create(device, device.graphics)) return fail("command pool");
  backend::Functions& fn = device.fn;
  g_given = fn, g_graphics = device.graphics.handle;
  fn.vkQueueSubmit = noted_submit;
  if (fn.vkQueueBindSparse) fn.vkQueueBindSparse = noted_bind;
  if (fn.vkSignalSemaphore) fn.vkSignalSemaphore = noted_signal;
  fn.vkAcquireNextImageKHR = noted_acquire;
  if (g_o.late) fn.vkGetFenceStatus = late_status, fn.vkWaitForFences = late_wait;
  fn.vkQueuePresentKHR = noted_present;

  if (g_o.hog) {
    hog(device, pool);
    std::_Exit(0);  // the driver takes back what is left
  }

  // The game's memory on the card is a sparse buffer that gets its 2 MB pages as they are first written (geometry.cpp).
  // Here 16 pieces of memory go round in it, so that the program stays small.
  constexpr VkDeviceSize kPage = VkDeviceSize(2) << 20;
  constexpr uint32_t kPages = 256, kPieces = 16;
  VkBuffer sparse = VK_NULL_HANDLE;
  std::vector<backend::Allocation> pieces(kPieces);
  VkMemoryRequirements needs{};
  if (g_o.binds && device.features.sparse_buffers) {
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.flags = VK_BUFFER_CREATE_SPARSE_BINDING_BIT | VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT;
    info.size = kPage * kPages, info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (fn.vkCreateBuffer(device.handle, &info, nullptr, &sparse) != VK_SUCCESS) return fail("sparse buffer");
    fn.vkGetBufferMemoryRequirements(device.handle, sparse, &needs);
    backend::MemoryPiece holds;
    holds.usage = info.usage;
    for (backend::Allocation& p : pieces)
      if (!allocator.allocate({kPage, kPage, needs.memoryTypeBits}, backend::MemoryUse::kDevice, true, p, holds))
        return fail("memory");
  }
  backend::Buffer memory;
  if (!allocator.make_buffer(VkDeviceSize(8) << 20, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kDevice,
                             memory))
    return fail("memory");
  const auto work = [&](VkCommandBuffer cmd, uint32_t times) {
    VkMemoryBarrier after{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    after.srcAccessMask = after.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    for (uint32_t i = 0; i < times; ++i) {
      fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &after, 0,
                              nullptr, 0, nullptr);
      fn.vkCmdFillBuffer(cmd, memory.handle, 0, VK_WHOLE_SIZE, i);
    }
  };
  double fill_ms = 1000.0;
  for (int i = 0; i < 8; ++i) {
    const VkCommandBuffer cmd = pool.begin();
    work(cmd, 50);
    const double from = ms_now();
    device.graphics.wait(pool.submit(cmd));
    fill_ms = std::min(fill_ms, (ms_now() - from) / 50.0);
  }

  if (g_o.between) {
    backend::Buffer target;
    if (!allocator.make_buffer(VkDeviceSize(8) << 20, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kDevice,
                               target))
      return fail("memory");
    std::_Exit(between(device, pool, target.handle, fill_ms, work));
  }

  Presenter presenter;
  PresenterConfig pc;
  pc.present_mode = g_o.mode, pc.image_fence = g_o.fence;
  pc.show_when = ShowWhen(g_o.show_when);
  pc.in_order = !g_o.old_order, pc.copy_all = g_o.copy_all, pc.allocator = &allocator;
  device.refuses_open_words.store(true);  // then a mistake is a line here, and no program that nobody can end
  const double asked_at = ms_now();
  if (!presenter.create(device, surface, g_o.width, g_o.height, pc, &error)) return fail("presenter");
  const double made_at = ms_now();
  std::printf(
      "%s, driver %u.%u; seed %u, %s, %.2f ms of work (a fill %.4f ms), %u submits at most, a bind in %u "
      "frames%s%s%s%s%s, %u pokers\n",
      device.properties.deviceName, device.properties.driverVersion >> 22,
      (device.properties.driverVersion >> 14) & 0xFF, g_o.seed, g_o.mode.c_str(), g_o.busy, fill_ms, g_o.submits + 1,
      sparse ? g_o.binds : 0, g_o.fence ? "" : ", THE DRIVER tells the card",
      device.presenter.valid() ? ", presents on a queue of their own" : ", one queue",
      g_o.stopper ? ", threads are stopped" : "", g_o.hidden ? ", hidden" : "",
      g_o.words.empty() ? "" : (", " + g_o.words).c_str(), g_o.pokers);

  Shower shower(presenter);
  Hearer hearer(device.graphics);
  std::thread watcher([&] { watch(device); });
  std::thread(end_alone).detach();
  std::thread poser;
  if (!g_o.pose.empty()) {
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
    if (fn.vkCreateSemaphore(device.handle, &info, nullptr, &g_gate) != VK_SUCCESS) return fail("a semaphore");
    poser = std::thread([&] { pose(device.handle); });
  }
  std::vector<std::thread> pokers;
  for (uint32_t i = 0; i < g_o.pokers; ++i)
    pokers.emplace_back([&] {
      // Queue::wait asks for the images' word every millisecond and takes the queue's lock only once before. This asks
      // all the time. A picture that does not exist has no other effect.
      while (!g_over.load()) {
        const_cast<backend::Swapchain&>(presenter.swapchain()).arrives({}, 0);
        for (int spin = 0; spin < 200; ++spin) YieldProcessor();
      }
    });
  std::thread stopper;
  if (g_o.stopper) stopper = std::thread(stop_threads);

  backend::CommandPool copier;
  backend::Buffer copied;
  if (g_o.copies && (!device.transfer.valid() || !copier.create(device, device.transfer) ||
                     !allocator.make_buffer(VkDeviceSize(8) << 20, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                            backend::MemoryUse::kDevice, copied)))
    return fail("the queue for copies");
  std::atomic<uint32_t> pipelines{0};
  std::thread maker;
  if (g_o.pipelines) maker = std::thread([&] { make_pipelines(device, pipelines); });

  std::unique_ptr<Makers> makers;
  if (g_o.news || g_o.load) makers = std::make_unique<Makers>(device, g_o.news, g_o.load);
  if (makers && !makers->good()) return fail("the new pipelines' programs");

  std::printf("The presenter was made from %.0f to %.0f ms, the frames begin at %.0f ms\n", asked_at, made_at, ms_now());
  std::mt19937 rng(g_o.seed);
  double next_bind = 0.0, next_frame = 0.0;
  const auto chance = [&](uint32_t one_in) { return one_in && rng() % one_in == 0; };
  struct Bound {
    uint32_t page, piece;
    uint64_t point;
  };
  std::deque<Bound> bound;
  std::vector<uint32_t> free_pieces;
  for (uint32_t i = 0; i < kPieces; ++i) free_pieces.push_back(i);
  std::vector<VkDeviceMemory> fresh(kPieces);
  uint32_t next_page = 0;
  uint64_t hidden = 0;
  // Memory in front of the next submit, whose commands fill it at once.
  const auto bind = [&](VkCommandBuffer cmd) {
    VkSparseMemoryBind part{};
    part.size = kPage;
    while (!bound.empty() && bound.front().point && device.graphics.passed(bound.front().point)) {
      part.resourceOffset = bound.front().page * kPage;
      device.graphics.bind(sparse, part);  // it has none any more
      free_pieces.push_back(bound.front().piece);
      bound.pop_front();
    }
    if (free_pieces.empty()) return;
    const uint32_t piece = free_pieces.back();
    free_pieces.pop_back();
    if (g_o.fresh) {
      if (fresh[piece]) fn.vkFreeMemory(device.handle, fresh[piece], nullptr);
      VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
      info.allocationSize = kPage, info.memoryTypeIndex = pieces[piece].type;
      if (fn.vkAllocateMemory(device.handle, &info, nullptr, &fresh[piece]) != VK_SUCCESS) fail("fresh memory");
    }
    part.resourceOffset = next_page * kPage;
    part.memory = g_o.fresh ? fresh[piece] : pieces[piece].memory,
    part.memoryOffset = g_o.fresh ? 0 : pieces[piece].offset;
    device.graphics.bind(sparse, part);
    fn.vkCmdFillBuffer(cmd, sparse, part.resourceOffset, kPage, 0);
    bound.push_back({next_page, piece, 0});
    next_page = (next_page + 1) % kPages;
  };
  const auto submitted = [&](uint64_t point) {
    if (!point && device.lost()) {  // after a stop for good
      while (!g_code.load()) Sleep(100);
      std::_Exit(g_code.load());
    }
    if (!point) error = "the driver refused a submit", fail("submit");
    for (Bound& b : bound)
      if (!b.point) b.point = point;
    return point;
  };

  for (uint64_t number = 1; ms_now() < g_o.seconds * 1000.0 && !g_code.load() && (!g_o.frames || number <= g_o.frames);
       ++number) {
    if (g_o.fps) {
      const double now = ms_now();
      if (now < next_frame)
        std::this_thread::sleep_for(std::chrono::microseconds(int64_t((next_frame - now) * 1000.0)));
      next_frame = std::max(next_frame, now - 20.0) + 1000.0 / g_o.fps;
    }
    const bool late = !presenter.ready_within(std::chrono::milliseconds(100));
    const bool posing = !g_o.pose.empty() && number == 3000;
    if (posing) device.graphics.wait(device.graphics.mark()), g_poses.store(true);
    if (posing && g_o.pose == "idle") Sleep(22500);
    const bool binds = (posing && sparse && (g_o.pose == "unbound" || g_o.pose == "binding")) ||
                       (sparse && (g_o.rare ? ms_now() > next_bind : chance(g_o.binds)));
    if (binds) next_bind = ms_now() + g_o.rare * (0.1 + 0.9 * double(rng() % 1000) / 1000.0);
    const uint32_t bind_at = posing && binds ? g_o.submits : binds ? rng() % (g_o.submits + 1) : ~0u;
    const uint32_t before = g_o.submits ? rng() % (g_o.submits + 1) : 0;
    const uint32_t fills = posing && g_o.pose == "long"
                               ? uint32_t(1000.0 / fill_ms)
                               : uint32_t(g_o.busy * 2.0 * double(rng() % 1000) / 1000.0 / fill_ms);
    for (uint32_t i = 0; i < before; ++i) {
      const VkCommandBuffer cmd = pool.begin();
      if (i == bind_at) bind(cmd);
      work(cmd, fills / (before + 1));
      submitted(pool.submit(cmd));
    }
    uint64_t copy = 0;
    if (g_o.copies && (binds || chance(g_o.copies))) {
      const VkCommandBuffer other = copier.begin();
      for (uint32_t i = rng() % 8; i-- > 0;) fn.vkCmdFillBuffer(other, copied.handle, 0, VK_WHOLE_SIZE, i);
      copy = copier.submit(other);
    }
    if (binds && g_o.pipelines) ++pipelines, pipelines.notify_one();
    VkCommandBuffer cmd = pool.begin();
    if (bind_at != ~0u && bind_at >= before) bind(cmd);
    work(cmd, fills / (before + 1));
    if (g_o.wait_first && !late && presenter.image_late()) {  // as the game does it
      submitted(pool.submit(cmd));
      presenter.wait_first(std::chrono::microseconds(500));
      cmd = pool.begin();
    }
    PassTarget target;
    uint64_t point = 0;
    if (!late && presenter.begin(cmd, target)) {
      VkRenderingAttachmentInfo colour{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
      colour.imageView = target.view, colour.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      colour.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      colour.clearValue.color = {{0.06f, 0.06f, 0.06f, 1.0f}};
      VkRenderingInfo pass{VK_STRUCTURE_TYPE_RENDERING_INFO};
      pass.renderArea.extent = {target.width, target.height};
      pass.layerCount = 1, pass.colorAttachmentCount = 1, pass.pColorAttachments = &colour;
      fn.vkCmdBeginRendering(cmd, &pass);
      if (makers) makers->draw(cmd, target.format, target.width, target.height);
      fn.vkCmdEndRendering(cmd);
      presenter.end(cmd);
      backend::Queue::Wait waits[] = {presenter.wait(), device.transfer.after(copy)};
      if (posing && g_o.pose == "point") waits[1].semaphore = g_gate, waits[1].value = copy = 1;
      const VkSemaphore signal = presenter.signal();
      point = submitted(pool.submit(cmd, waits, copy ? 2 : 1, &signal, 1));
      if (makers) makers->submitted(point);
      hearer.submitted(number, point);
      presenter.submitted(point, number);
      shower.show();
      presenter.wait_for_frames_in_flight();
    } else {
      point = submitted(pool.submit(cmd));
      hearer.submitted(number, point);
      presenter.hidden(point);
      ++hidden;
    }
    g_frames.store(number);
  }

  g_over.store(true);
  shower.stop();
  hearer.stop();
  for (std::thread& t : pokers) t.join();
  if (maker.joinable()) ++pipelines, pipelines.notify_one(), maker.join();
  watcher.join();
  if (stopper.joinable()) stopper.join();
  if (poser.joinable()) poser.join();
  const uint64_t frames = g_frames.load(), waited = presenter.image_waits();
  const auto n = [](uint64_t v) { return static_cast<unsigned long long>(v); };
  std::printf(
      "NO STOP in %llu frames, %.0f a second: %llu submits waited for their image, %llu images told while the submit "
      "was handed over, %llu binds, %llu frames without an image, %llu images lost\n",
      n(frames), double(frames) * 1000.0 / ms_now(), n(waited), n(g_in_submit.load()), n(g_bound_last.load()),
      n(hidden), n(presenter.stats().images_lost));
  if (makers) std::printf("%llu new pipelines were drawn with\n", n(makers->made()));
  if (!g_o.nudge) std::printf("%llu second words of the queue were swallowed\n", n(g_swallowed.load()));
  std::printf(
      "The card stood at %llu of the waits for an image when our word came, %llu of them for more than 1 ms, "
      "%.1f ms at most; at %llu it was busy before it. %llu submits waited for an image, memory and a copy\n",
      n(g_stood.load()), n(g_long.load()), g_longest.load(), n(g_busy.load()), n(g_all_three.load()));
  if (g_o.words_late) g_late_words.stop();
  device.wait_idle();
  if (makers) makers->stop();
  // The driver has two ways to the screen and takes one by itself ("Vulkan/OpenGL present method: Auto"). Each has its
  // own calls into Windows, so a run says something about its own way alone.
  std::printf("%llu pictures were shown on the queue of a submit that still waited for our word\n", n(g_behind.load()));
  std::printf("The driver showed the pictures %s\n",
              GetModuleHandleW(L"nvwgf2umx.dll") ? "through Direct3D 12" : "directly");
  const Presenter::Stats& did = presenter.stats();
  std::printf(
      "%llu pictures shown, %llu of them copied, %llu waited for where nothing could be copied; %llu words of ours; "
      "%llu submits were handed over that waited for one, %llu pictures shown meanwhile\n",
      n(g_open.pictures), n(did.copied), n(did.not_copied), n(g_signals.load()), n(g_open.submits), n(g_open.shows));
  if (g_o.wait_first) std::printf("%llu waited first, %llu images had come then\n", n(did.first), n(did.first_there));
  presenter.destroy();
  if (sparse) fn.vkDestroyBuffer(device.handle, sparse, nullptr);
  if (g_gate) fn.vkDestroySemaphore(device.handle, g_gate, nullptr);
  for (backend::Allocation& p : pieces)
    if (p.memory) allocator.free(p);
  for (const VkDeviceMemory m : fresh)
    if (m) fn.vkFreeMemory(device.handle, m, nullptr);
  allocator.destroy(memory);
  if (g_o.copies) copier.destroy(), allocator.destroy(copied);
  pool.destroy();
  allocator.destroy();
  device.destroy();
  surface.destroy();
  instance.destroy();
  PostThreadMessageW(window_thread, WM_QUIT, 0, 0);
  window.join();
  return g_code.load();
}
#endif

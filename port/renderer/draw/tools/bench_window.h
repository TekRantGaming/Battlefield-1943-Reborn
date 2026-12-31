// The bench's frames in a window (bench.cpp, --window), shown as the program shows them (port/app/src/bind_render.cpp,
// show_frame, and bind_render_show.cpp): the picture goes through the present's chain into the swap chain's image, a
// thread of its own gives it to the driver and takes the next image, and the thread that draws is at most two frames
// ahead of the card. For what a tape alone cannot tell: the driver's own threads, the wait for the window's image,
// and two programs on one card. Windows only, and built only with bench.py --window.
#pragma once

#include <windows.h>
// after windows.h
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <future>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../../features/present/src/chain.h"
#include "../../features/present/src/presenter.h"
#include "../src/session.h"

namespace bf::render::draw {

class BenchWindow {
 public:
  BenchWindow() = default;
  BenchWindow(const BenchWindow&) = delete;
  BenchWindow& operator=(const BenchWindow&) = delete;
  ~BenchWindow() { close(); }

  // A window without a frame, never activated and behind all others. `hidden`: it is never on the screen.
  bool open(uint32_t width, uint32_t height, bool hidden) {
    // The window has these pixels on a scaled screen too: DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2.
    using Aware = BOOL(WINAPI*)(HANDLE);
    if (const HMODULE user = LoadLibraryW(L"user32.dll")) {
      const auto aware = reinterpret_cast<Aware>(GetProcAddress(user, "SetProcessDpiAwarenessContext"));
      if (aware) aware(reinterpret_cast<HANDLE>(intptr_t(-4)));
    }
    width_ = width;
    height_ = height;
    std::promise<HWND> made;
    std::future<HWND> there = made.get_future();
    pump_ = std::thread([&made, width, height, hidden] {
      SetThreadDescription(GetCurrentThread(), L"window");
      WNDCLASSW wc{};
      wc.lpfnWndProc = DefWindowProcW;
      wc.hInstance = GetModuleHandleW(nullptr);
      wc.lpszClassName = L"bf_bench";
      RegisterClassW(&wc);
      constexpr DWORD kStyle = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
      const HWND window = CreateWindowExW(kStyle, wc.lpszClassName, L"bf bench", WS_POPUP, 0, 0, int(width),
                                          int(height), nullptr, nullptr, wc.hInstance, nullptr);
      if (window && !hidden) {
        SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
      }
      made.set_value(window);
      for (MSG m; window && GetMessageW(&m, nullptr, 0, 0) > 0;) DispatchMessageW(&m);
      if (window) DestroyWindow(window);
    });
    window_ = there.get();
    return window_ != nullptr;
  }

  backend::Window native() const {
    backend::Window w;
    w.kind = backend::WindowKind::kWin32;
    w.display = GetModuleHandleW(nullptr);
    w.window = window_;
    return w;
  }

  // The session was made with native(). `images` of the swap chain; `show_when`: present::ShowWhen; `vsync`.
  // `seen`: a thread more asks when each picture is on the screen, which costs the driver something too.
  bool start(HostSession& session, uint32_t images, int show_when, bool vsync, bool seen, std::string* error) {
    present::PresenterConfig config;
    config.images = images;
    config.show_when = present::ShowWhen(show_when);
    config.allocator = &session.allocator();  // for the pictures that are copied, as the program has it
    session.device().refuses_open_words.store(true);
    presenter_.set_vsync(vsync ? 1 : 0);
    if (!session.surface() ||
        !chain_.create(session.device(), session.allocator(), session.command_pool(), {}, error) ||
        !presenter_.create(session.device(), *session.surface(), width_, height_, config, error)) {
      return false;
    }
    device_ = &session.device();
    show_ = std::thread([this] { run(); });
    named_ = seen && device_->features.present_wait;
    if (seen && !named_) std::printf("this device does not say when a picture is seen\n");
    if (named_) seen_ = std::thread([this] { see(); });
    return true;
  }

  // The frame's end: the picture composed, submitted and handed to the thread that shows it. Then the card has done the
  // frame two back.
  uint64_t end_frame(HostSession& session, const HostSession::FrontBuffer& found) {
    const auto begin = Clock::now();
    presenter_.ready_within(std::chrono::hours(1));
    waited_shown_ += since(begin);
    const uint64_t early = presenter_.wants_early_submit(session.card_behind()) ? session.flush() : 0;
    if (presenter_.image_late()) {  // as the program does it (bind_render.cpp)
      session.flush();
      presenter_.wait_first(std::chrono::microseconds(500));
    }
    const VkCommandBuffer commands = session.frame_commands();
    present::PassTarget target;
    uint64_t point = 0;
    if (commands == VK_NULL_HANDLE || !presenter_.update_size(width_, height_) || !presenter_.begin(commands, target)) {
      point = session.end_frame();
      ++not_shown_;
      waited_card_ += presenter_.hidden(point);
      return point;
    }
    present::FrontBuffer front;
    front.view = found.view;
    front.width = found.width;
    front.height = found.height;
    front.guest_format = found.guest_format;
    chain_.compose(commands, found.view != VK_NULL_HANDLE ? &front : nullptr, target);
    presenter_.end(commands);
    const backend::Queue::Wait wait = presenter_.wait();
    const VkSemaphore signal = presenter_.signal();
    point = session.end_frame(&wait, 1, &signal, 1);
    chain_.close(point);
    const uint64_t number = asked_.load(std::memory_order_relaxed) + 1;
    presenter_.submitted(point, named_ ? number : 0, early);
    frames_[number % kFrames] = {point, begun_};
    asked_.fetch_add(1, std::memory_order_release);
    asked_.notify_all();
    waited_card_ += presenter_.wait_for_frames_in_flight();
    ++shown_frames_;
    begun_ = Clock::now();
    return point;
  }

  // --ways: one of the ways to give a picture to the driver (present::ShowWhen, and with 4 more the driver itself tells
  // the card that an image is free: PresenterConfig::image_fence is off), for a while, and what it cost.
  struct Way {
    int when = 0;
    double ms = 0.0, waited_shown = 0.0, waited_card = 0.0, present_ms = 0.0, done_ms = 0.0;
    uint64_t frames = 0;
    uint64_t submits = 0, pictures = 0;  // that waited for their image, by the program's own word
    double image_ms = 0.0;               // so long the pictures did
    uint64_t copied = 0, not_copied = 0, first = 0, first_there = 0;  // Presenter::Stats
    std::map<std::string, double> threads;
    std::vector<double> age, late, gap;  // from the frame's begin, and from its end on the card, until it is seen
  };
  void begin_way(const Way& way) {
    presenter_.set_show_when(present::ShowWhen(way.when & 3));
    presenter_.set_image_fence(!(way.when & 4));
    way_from_ = asked_.load() + 30;
  }
  void end_way(Way& way) {
    const auto stats = presenter_.stats();
    way.ms += since(from_);
    way.frames += shown_frames_ + not_shown_;
    way.waited_shown += waited_shown_;
    way.waited_card += waited_card_;
    way.present_ms += stats.present_ms - stats_.present_ms;
    way.done_ms += stats.done_ms - stats_.done_ms;
    way.pictures += stats.images_late - stats_.images_late;
    way.image_ms += stats.image_ms - stats_.image_ms;
    way.submits += presenter_.image_waits() - image_waits_;
    way.copied += stats.copied - stats_.copied, way.not_copied += stats.not_copied - stats_.not_copied;
    way.first += stats.first - stats_.first, way.first_there += stats.first_there - stats_.first_there;
    for (const auto& [id, thread] : threads()) {
      const auto old = before_.find(id);
      way.threads[thread.name] += thread.ms - (old == before_.end() ? 0.0 : old->second.ms);
    }
    std::vector<Seen> rows;
    {
      std::lock_guard<std::mutex> hold(rows_lock_);
      rows.swap(rows_);
    }
    for (size_t i = 1; i < rows.size(); ++i) {
      if (rows[i].number < way_from_ || rows[i - 1].number + 1 != rows[i].number) continue;
      way.age.push_back(rows[i].age);
      way.late.push_back(rows[i].late);
      way.gap.push_back(std::chrono::duration<double, std::milli>(rows[i].at - rows[i - 1].at).count());
    }
  }
  void print_unseen() const {
    if (named_) std::printf("pictures that were never on the screen: %llu\n", (unsigned long long)unseen_.load());
  }
  static void print_way(Way& way) {
    const double frames = double(std::max<uint64_t>(way.frames, 1));
    const auto at = [](std::vector<double>& v, double part) {
      if (v.empty()) return 0.0;
      const size_t i = std::min(v.size() - 1, size_t(part * double(v.size())));
      std::nth_element(v.begin(), v.begin() + ptrdiff_t(i), v.end());
      return v[i];
    };
    double all = 0.0;
    std::vector<std::pair<double, std::string>> rows;
    for (const auto& [name, ms] : way.threads) {
      all += ms / frames;
      if (ms / frames >= 0.02) rows.emplace_back(ms / frames, name);
    }
    std::sort(rows.rbegin(), rows.rend());
    std::printf("way %d: %.1f frames a second; processor %.2f ms a frame;", way.when, frames * 1000.0 / way.ms, all);
    for (const auto& [ms, name] : rows) std::printf(" %s %.2f;", name.c_str(), ms);
    std::printf(
        "\n       seen %.2f ms after the frame began (slowest hundredth %.2f), %.2f after the card had it "
        "(%.2f); between two pictures %.2f, %.2f; waited for the picture before %.2f, for the card %.2f; "
        "showing: until done %.2f, the driver's present %.2f; %zu seen\n",
        at(way.age, 0.5), at(way.age, 0.99), at(way.late, 0.5), at(way.late, 0.99), at(way.gap, 0.5), at(way.gap, 0.99),
        way.waited_shown / frames, way.waited_card / frames, way.done_ms / frames, way.present_ms / frames,
        way.age.size());
    if (!(way.when & 4))
      std::printf("       of 1000 submits %.0f waited for the window's image, of 1000 pictures %.0f, %.2f ms each\n",
                  1000.0 * double(way.submits) / frames, 1000.0 * double(way.pictures) / frames,
                  way.pictures ? way.image_ms / double(way.pictures) : 0.0);
    std::printf(
        "       of 1000 pictures %.0f were copied, %.0f waited where nothing could be copied; before the last pass "
        "%.0f waited for their image, of which %.0f had it then\n",
        1000.0 * double(way.copied) / frames, 1000.0 * double(way.not_copied) / frames,
        1000.0 * double(way.first) / frames, 1000.0 * double(way.first_there) / frames);
  }

  // The processor time of the program's threads from now on.
  void count_from_here() {
    before_ = threads();
    stats_ = presenter_.stats();
    image_waits_ = presenter_.image_waits();
    waited_shown_ = waited_card_ = 0.0;
    shown_us_.store(0);
    shown_frames_ = not_shown_ = 0;
    from_ = Clock::now();
  }

  // What a frame cost since count_from_here: each thread by its name, and one without a name by where it began.
  void print() {
    const double seconds = since(from_) / 1000.0, frames = double(std::max<uint64_t>(shown_frames_ + not_shown_, 1));
    std::printf(
        "window: %.1f frames a second, %llu not shown; a frame waited %.2f ms for the picture before it, %.2f "
        "for the card; showing it took %.2f: next image %.2f, until it is done %.2f, present %.2f\n",
        frames / seconds, (unsigned long long)not_shown_, waited_shown_ / frames, waited_card_ / frames,
        double(shown_us_.load()) / 1000.0 / frames, (presenter_.stats().acquire_ms - stats_.acquire_ms) / frames,
        (presenter_.stats().done_ms - stats_.done_ms) / frames,
        (presenter_.stats().present_ms - stats_.present_ms) / frames);
    const auto of_1000 = [&](uint64_t now, uint64_t before) { return 1000.0 * double(now - before) / frames; };
    std::printf(
        "of 1000 pictures %.0f were copied, %.0f waited where nothing could be copied; before the last pass %.0f "
        "waited for their image, of which %.0f had it then\n",
        of_1000(presenter_.stats().copied, stats_.copied), of_1000(presenter_.stats().not_copied, stats_.not_copied),
        of_1000(presenter_.stats().first, stats_.first), of_1000(presenter_.stats().first_there, stats_.first_there));
    std::vector<std::pair<double, std::string>> rows;
    double all = 0.0;
    for (const auto& [id, thread] : threads()) {
      const auto old = before_.find(id);
      const double ms = (thread.ms - (old == before_.end() ? 0.0 : old->second.ms)) / frames;
      all += ms;
      if (ms >= 0.02) rows.emplace_back(ms, thread.name);
    }
    std::sort(rows.rbegin(), rows.rend());
    std::printf("processor ms a frame %.2f:", all);
    for (const auto& [ms, name] : rows) std::printf(" %s %.2f;", name.c_str(), ms);
    std::printf("\n");
  }

  void close() {
    if (show_.joinable()) {
      stop_.store(true);
      asked_.fetch_add(1);
      asked_.notify_all();
      show_.join();
      if (seen_.joinable()) seen_.join();
    }
    if (device_) {
      device_->wait_idle();
      device_ = nullptr;
      presenter_.destroy();
      chain_.destroy();
    }
    if (pump_.joinable()) {
      PostThreadMessageW(GetThreadId(pump_.native_handle()), WM_QUIT, 0, 0);
      pump_.join();
    }
    window_ = nullptr;
  }

 private:
  using Clock = std::chrono::steady_clock;
  struct Thread {
    double ms = 0.0;
    std::string name;
  };

  static double since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
  }

  void run() {
    SetThreadDescription(GetCurrentThread(), L"BF Present");
    uint64_t done = 0;
    for (;;) {
      uint64_t asked = asked_.load(std::memory_order_acquire);
      while (asked == done) {
        asked_.wait(asked);
        asked = asked_.load(std::memory_order_acquire);
      }
      ++done;
      if (done == asked && stop_.load()) return;
      const auto begin = Clock::now();
      presenter_.show();
      shown_us_.fetch_add(uint64_t(since(begin) * 1000.0));
    }
  }

  // When each picture is on the screen (VK_KHR_present_wait).
  void see() {
    SetThreadDescription(GetCurrentThread(), L"watches");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);  // it sleeps, and must wake up in time
    uint64_t done = 0;
    for (;;) {
      uint64_t asked = asked_.load(std::memory_order_acquire);
      while (asked == done) {
        asked_.wait(asked);
        asked = asked_.load(std::memory_order_acquire);
      }
      if (stop_.load()) return;
      done = asked - done > kFrames / 2 ? asked : done + 1;
      const Handed frame = frames_[done % kFrames];
      device_->graphics.wait(frame.point);
      const auto finished = Clock::now();
      if (!presenter_.seen_within(done, std::chrono::milliseconds(100))) {
        unseen_.fetch_add(1);
        continue;
      }
      const auto now = Clock::now();
      std::lock_guard<std::mutex> hold(rows_lock_);
      rows_.push_back({done, std::chrono::duration<double, std::milli>(now - frame.begun).count(),
                       std::chrono::duration<double, std::milli>(now - finished).count(), now});
    }
  }

  static std::map<DWORD, Thread> threads() {
    std::map<DWORD, Thread> out;
    const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 e{};
    e.dwSize = sizeof(e);
    for (BOOL more = Thread32First(list, &e); more; more = Thread32Next(list, &e)) {
      if (e.th32OwnerProcessID != GetCurrentProcessId()) continue;
      const HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, e.th32ThreadID);
      if (!thread) continue;
      FILETIME made, ended, kernel, user;
      if (GetThreadTimes(thread, &made, &ended, &kernel, &user)) {
        const auto ms = [](const FILETIME& t) {
          return double(uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) / 10000.0;
        };
        out[e.th32ThreadID] = {ms(kernel) + ms(user), name_of(thread)};
      }
      CloseHandle(thread);
    }
    CloseHandle(list);
    return out;
  }

  static std::string name_of(HANDLE thread) {
    std::string out;
    PWSTR given = nullptr;
    if (SUCCEEDED(GetThreadDescription(thread, &given)) && given) {
      for (PWSTR c = given; *c; ++c) out += *c < 128 ? char(*c) : '?';
      LocalFree(given);
    }
    if (!out.empty()) return out;
    if (GetThreadId(thread) == GetCurrentThreadId()) return "draws";
    using Query = LONG(WINAPI*)(HANDLE, int, void*, ULONG, ULONG*);
    static const Query query =
        reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread"));
    void* start = nullptr;
    HMODULE module = nullptr;
    char path[MAX_PATH] = "", text[64];
    if (query) query(thread, 9, &start, sizeof(start), nullptr);  // ThreadQuerySetWin32StartAddress
    constexpr DWORD kBy = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
    if (!GetModuleHandleExA(kBy, static_cast<const char*>(start), &module)) return "(no name)";
    GetModuleFileNameA(module, path, MAX_PATH);
    const std::string whole = path;
    std::snprintf(text, sizeof(text), "(%s+%llX)", whole.substr(whole.find_last_of('\\') + 1).c_str(),
                  (unsigned long long)(static_cast<const char*>(start) - reinterpret_cast<const char*>(module)));
    return text;
  }

  uint32_t width_ = 0, height_ = 0;
  HWND window_ = nullptr;
  std::thread pump_, show_, seen_;
  backend::Device* device_ = nullptr;  // once it shows
  present::Chain chain_;
  present::Presenter presenter_;
  std::atomic<uint64_t> asked_{0}, shown_us_{0};
  std::atomic<bool> stop_{false};
  std::map<DWORD, Thread> before_;
  present::Presenter::Stats stats_;
  uint64_t image_waits_ = 0;
  Clock::time_point from_;
  double waited_shown_ = 0.0, waited_card_ = 0.0;
  uint64_t shown_frames_ = 0, not_shown_ = 0;
  struct Handed {
    uint64_t point = 0;
    Clock::time_point begun;
  };
  struct Seen {
    uint64_t number = 0;
    double age = 0.0, late = 0.0;
    Clock::time_point at;
  };
  static constexpr uint64_t kFrames = 64;
  Handed frames_[kFrames];  // by number
  Clock::time_point begun_ = Clock::now();
  uint64_t way_from_ = 0;
  bool named_ = false;
  std::atomic<uint64_t> unseen_{0};
  std::mutex rows_lock_;
  std::vector<Seen> rows_;
};

}  // namespace bf::render::draw

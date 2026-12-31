// A window on a Wayland desktop that holds its images back while nobody sees it, and tells the program nothing: what our
// presenter does then with Mesa's own window code. Linux alone, in WSL: unseen_wayland.py builds and runs it.
//
// The desktop is played here: a compositor of libwayland-server in this process, joined to the client by a pair of sockets.
// No socket of the system is opened and no window is shown. It takes pictures in shared memory, which is how Mesa's
// software card (lavapipe) shows them; the code round it, that of the swap chain (wsi_common_wayland.c), is the same one a
// Steam Deck has. While the window counts as unseen it holds back:
//   frames   the word for the next frame, as a desktop does for a hidden window
//   buffers  the pictures that it was given
//   both
#include <poll.h>
#include <sys/socket.h>
#include <wayland-client.h>
#include <wayland-server.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "../src/presenter.h"

namespace backend = bf::render::backend;
using bf::render::present::PassTarget;
using bf::render::present::Presenter;
using bf::render::present::PresenterConfig;
using Clock = std::chrono::steady_clock;

namespace {

double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

// ---- the desktop

enum Holds : int { kNothing = 0, kFrames = 1, kBuffers = 2 };

struct Desktop {
  std::atomic<int> holds{kNothing};
  std::atomic<Clock::rep> until{0};  // then nothing is held back any more
  std::atomic<uint64_t> commits{0}, released{0}, frames{0};
  std::atomic<bool> stop{false};
  wl_display* display = nullptr;
  std::thread thread;
  std::vector<wl_resource*> asked, asked_next;  // wl_callback: at the next frame, after the next commit
  std::vector<wl_resource*> given;              // buffers that were replaced and not released yet
  wl_resource *shown = nullptr, *attached = nullptr;
  bool attaches = false;

  bool start(int fd);
  void frame();
  void end() {
    stop.store(true);
    thread.join();
    wl_display_destroy_clients(display);
    wl_display_destroy(display);
  }
};
Desktop* g_desktop = nullptr;

void forget(std::vector<wl_resource*>& all, wl_resource* one) { std::erase(all, one); }

struct WaitsForEnd {
  wl_listener listener;
  wl_resource* of;
};
void buffer_ended(wl_listener* l, void*) {
  WaitsForEnd* w = reinterpret_cast<WaitsForEnd*>(l);
  Desktop& d = *g_desktop;
  forget(d.given, w->of);
  if (d.shown == w->of) d.shown = nullptr;
  if (d.attached == w->of) d.attached = nullptr;
  delete w;
}
void callback_ended(wl_resource* r) {
  forget(g_desktop->asked, r);
  forget(g_desktop->asked_next, r);
}

void end_it(wl_client*, wl_resource* r) { wl_resource_destroy(r); }
void nothing_1(wl_client*, wl_resource*, int32_t) {}
void nothing_2(wl_client*, wl_resource*, int32_t, int32_t) {}
void nothing_4(wl_client*, wl_resource*, int32_t, int32_t, int32_t, int32_t) {}
void nothing_region(wl_client*, wl_resource*, wl_resource*) {}

void surface_attach(wl_client*, wl_resource*, wl_resource* buffer, int32_t, int32_t) {
  Desktop& d = *g_desktop;
  d.attached = buffer;
  d.attaches = true;
  static const auto known = [](wl_resource* b) { return wl_resource_get_destroy_listener(b, buffer_ended) != nullptr; };
  if (buffer && !known(buffer)) {
    auto* w = new WaitsForEnd{};
    w->of = buffer;
    w->listener.notify = buffer_ended;
    wl_resource_add_destroy_listener(buffer, &w->listener);
  }
}
void surface_frame(wl_client* client, wl_resource*, uint32_t id) {
  wl_resource* const r = wl_resource_create(client, &wl_callback_interface, 1, id);
  wl_resource_set_implementation(r, nullptr, nullptr, callback_ended);
  g_desktop->asked_next.push_back(r);
}
void surface_commit(wl_client*, wl_resource*) {
  Desktop& d = *g_desktop;
  ++d.commits;
  if (d.attaches) {
    if (d.shown && d.shown != d.attached) d.given.push_back(d.shown);
    d.shown = d.attached;
    d.attaches = false;
  }
  d.asked.insert(d.asked.end(), d.asked_next.begin(), d.asked_next.end());
  d.asked_next.clear();
}

const struct wl_surface_interface kSurface = {
    .destroy = end_it,
    .attach = surface_attach,
    .damage = nothing_4,
    .frame = surface_frame,
    .set_opaque_region = nothing_region,
    .set_input_region = nothing_region,
    .commit = surface_commit,
    .set_buffer_transform = nothing_1,
    .set_buffer_scale = nothing_1,
    .damage_buffer = nothing_4,
    .offset = nothing_2,
};
const struct wl_region_interface kRegion = {.destroy = end_it, .add = nothing_4, .subtract = nothing_4};

void make_surface(wl_client* client, wl_resource* of, uint32_t id) {
  wl_resource* const r = wl_resource_create(client, &wl_surface_interface, wl_resource_get_version(of), id);
  wl_resource_set_implementation(r, &kSurface, nullptr, nullptr);
}
void make_region(wl_client* client, wl_resource*, uint32_t id) {
  wl_resource_set_implementation(wl_resource_create(client, &wl_region_interface, 1, id), &kRegion, nullptr, nullptr);
}
const struct wl_compositor_interface kCompositor = {.create_surface = make_surface, .create_region = make_region};
void bind_compositor(wl_client* client, void*, uint32_t version, uint32_t id) {
  wl_resource_set_implementation(wl_resource_create(client, &wl_compositor_interface, int(version), id), &kCompositor, nullptr,
                                 nullptr);
}

// 60 times a second.
void Desktop::frame() {
  if (holds.load() && Clock::now().time_since_epoch().count() >= until.load()) holds.store(kNothing);
  const int now = holds.load();
  if (!(now & kBuffers)) {
    for (wl_resource* b : given) wl_buffer_send_release(b);
    released += given.size();
    given.clear();
  }
  if (!(now & kFrames)) {
    const std::vector<wl_resource*> all = asked;  // each leaves the list as it ends
    for (wl_resource* c : all) {
      wl_callback_send_done(c, uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                                            Clock::now().time_since_epoch()).count()));
      wl_resource_destroy(c);
    }
    frames += all.size();
  }
}

bool Desktop::start(int fd) {
  g_desktop = this;
  display = wl_display_create();
  if (!display || wl_display_init_shm(display) ||
      !wl_global_create(display, &wl_compositor_interface, 4, nullptr, bind_compositor) || !wl_client_create(display, fd))
    return false;
  thread = std::thread([this] {
    wl_event_loop* const loop = wl_display_get_event_loop(display);
    for (auto next = Clock::now(); !stop.load();) {
      wl_event_loop_dispatch(loop, 1);
      wl_display_flush_clients(display);
      if (Clock::now() < next) continue;
      next += std::chrono::microseconds(16667);
      frame();
      wl_display_flush_clients(display);
    }
  });
  return true;
}

// ---- the client

wl_compositor* g_compositor = nullptr;
void known(void*, wl_registry* registry, uint32_t name, const char* what, uint32_t) {
  if (!std::strcmp(what, wl_compositor_interface.name))
    g_compositor = static_cast<wl_compositor*>(wl_registry_bind(registry, name, &wl_compositor_interface, 4));
}
void gone(void*, wl_registry*, uint32_t) {}
const wl_registry_listener kRegistry = {known, gone};

std::atomic<uint64_t> g_lines{0}, g_chains{0};
void count_lines(int level, const char* text) {
  g_lines += std::strstr(text, "the window gave no image") == text;
  g_chains += std::strstr(text, "swap chain ") == text;
  std::printf("[backend %s] %s\n", level <= 0 ? "info" : level == 1 ? "warning" : "error", text);
}

// The thread that shows (BF Present, port/app/src/bind_render_show.cpp).
class Shower {
 public:
  explicit Shower(Presenter& presenter) : thread_([this, &presenter] {
    for (uint32_t done = 0;;) {
      asked_.wait(done);
      while (done != asked_.load()) {
        ++done;
        presenter.show();
      }
      if (stop_.load()) return;
    }
  }) {}
  ~Shower() {
    stop_.store(true);
    show();
    thread_.join();
  }
  void show() {
    ++asked_;
    asked_.notify_one();
  }

 private:
  std::atomic<uint32_t> asked_{0};
  std::atomic<bool> stop_{false};
  std::thread thread_;
};

struct Case {
  const char* mode;
  int holds;
  bool known;  // the program knows that nobody sees the window
  bool fence;  // PresenterConfig::image_fence
  bool mailbox = true;  // PresenterConfig::vsync_mailbox, as the app has it
};

int play(const Case& c, double seconds) {
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair)) return 1;
  Desktop desktop;
  if (!desktop.start(pair[0])) return 1;
  wl_display* const display = wl_display_connect_to_fd(pair[1]);
  wl_registry_add_listener(wl_display_get_registry(display), &kRegistry, nullptr);
  wl_display_roundtrip(display);
  wl_surface* const surface = wl_compositor_create_surface(g_compositor);

  backend::Instance instance;
  backend::Surface window;
  backend::Device device;
  backend::CommandPool pool;
  backend::Allocator allocator;  // for the pictures of our own (Presenter, in_order)
  std::string error;
  backend::Window from;
  from.kind = backend::WindowKind::kWayland;
  from.display = display;
  from.window = surface;
  backend::DeviceConfig dc;
  dc.surface = &window;
  std::atomic<bool> seen{true};
  Presenter presenter;
  PresenterConfig pc;
  pc.present_mode = c.mode;
  pc.image_fence = c.fence;
  pc.vsync_mailbox = c.mailbox;
  pc.allocator = &allocator;
  if (c.known) pc.window_there = [&] { return seen.load(); };
  if (!instance.create({}, &error) || !window.create(instance, from, &error) || !device.create(instance, dc, &error) ||
      !allocator.create(device) || !pool.create(device, device.graphics) || !presenter.create(device, window, 640, 360, pc, &error)) {
    std::printf("FAIL %s\n", error.c_str());
    return 1;
  }
  double longest = 0.0;
  Shower* shower = new Shower(presenter);
  const auto frame = [&] {  // bind_render.cpp, show_frame
    const auto begun = Clock::now();
    const bool late = !presenter.ready_within(std::chrono::milliseconds(100));
    if (!late && presenter.image_late()) presenter.wait_first(std::chrono::milliseconds(1));
    const VkCommandBuffer cmd = pool.begin();
    PassTarget target;
    if (!late && presenter.begin(cmd, target)) {
      presenter.end(cmd, VK_NULL_HANDLE);
      const backend::Queue::Wait wait = presenter.wait();
      const VkSemaphore signal = presenter.signal();
      presenter.submitted(pool.submit(cmd, &wait, 1, &signal, 1));
      shower->show();
      presenter.wait_for_frames_in_flight();
    } else {
      presenter.hidden(pool.submit(cmd));
    }
    longest = std::max(longest, ms_since(begun));
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  };
  auto begun = Clock::now();
  while (ms_since(begun) < 2000.0) frame();
  const uint64_t before = presenter.stats().presented;
  const VkPresentModeKHR mode = presenter.mode();
  g_lines = g_chains = 0;
  longest = 0.0;
  seen.store(false);
  desktop.until.store((Clock::now() + std::chrono::milliseconds(int64_t(seconds * 1000.0))).time_since_epoch().count());
  desktop.holds.store(c.holds);
  uint32_t frames = 0;
  for (begun = Clock::now(); desktop.holds.load(); ++frames) frame();
  const Presenter::Stats held = presenter.stats();
  const double stood = longest;
  const uint64_t lines = g_lines, chains = g_chains;
  const VkPresentModeKHR mode_after = presenter.mode();
  seen.store(true);
  const uint64_t commits = desktop.commits;
  for (begun = Clock::now(); desktop.commits < commits + 5 && ms_since(begun) < 20000.0;) frame();
  const double back = ms_since(begun);
  std::printf("%s%s, held back: %s, %s, %s tells the card: %llu pictures in 2 s before; then for %.0f s %u frames, %llu pictures, "
              "%llu images lost, %llu lines, %llu swap chains, the longest frame %.0f ms, present mode %d and then %d; seen "
              "again: pictures after %.0f ms\n",
              c.mode, c.mailbox ? "" : " as FIFO", c.holds == 3 ? "both" : c.holds == kFrames ? "frames" : "buffers", c.known ? "known" : "not known",
              presenter.swapchain().by_fence() ? "the program" : "the driver", (unsigned long long)before, seconds, frames,
              (unsigned long long)(held.presented - before), (unsigned long long)held.images_lost, (unsigned long long)lines,
              (unsigned long long)chains, stood, int(mode), int(mode_after), back);
  // With V-Sync Mesa waits inside the present for the desktop's word, holding the one queue that a card of AMD has: the
  // game stands with it, whoever tells the card of the images. So the app gives no picture to a window that SDL calls
  // hidden, minimized or occluded.
  const bool driver_stands = !c.mailbox && (c.holds & kFrames);
  const bool good = back < 5000.0 && (driver_stands || stood < 1500.0) && lines <= (c.known ? 1 : 7) &&
                    (!c.known || mode == mode_after);
  if (!good) std::printf("FAIL the case above\n");
  delete shower;
  device.wait_idle();
  presenter.destroy();
  pool.destroy();
  allocator.destroy();
  device.destroy();
  window.destroy();
  instance.destroy();
  wl_surface_destroy(surface);
  wl_display_disconnect(display);
  desktop.end();
  return !good;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  backend::set_log(count_lines);
  const double seconds = argc > 1 ? std::atof(argv[1]) : 20.0;
  int failed = 0;
  for (const int holds : {1, 2, 3})
    for (const bool known : {true, false}) failed += play({"vsync", holds, known, true}, seconds);
  // V-Sync as FIFO, with both words for a free image: the game stands.
  for (const bool fence : {true, false}) failed += play({"vsync", kFrames, true, fence, false}, seconds);
  // A desktop that holds back the pictures, FIFO: the program's word, and the driver's.
  for (const bool fence : {true, false}) failed += play({"vsync", kBuffers, false, fence, false}, seconds);
  std::printf("%d cases failed\n", failed);
  return failed ? 1 : 0;
}

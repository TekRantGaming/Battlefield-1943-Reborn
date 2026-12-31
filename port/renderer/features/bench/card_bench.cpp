// What a whole frame costs the graphics card, piece by piece, with our features as the program has them and no game: a
// tape of the game's calls (port/renderer/draw/src/tape.h) goes through a session with the features of
// ../api/sources.txt on it, and the picture through the present's chain into an image of the window's size. card_bench.py
// builds it, runs it and makes the tables.
//
//   card_bench TAPE --screen WxH [--ratio R] [--set FILE] [--list FILE] [--look NAME:a=b,c=d ...] [--seconds N]
//              [--out FILE] [--pictures FOLDER] [--loops N] [--frames N] [--play N] [--places] [--busy]
//   card_bench TAPE --calls N [--each [--set FILE]]
//   card_bench TAPE --film --screen WxH [--upscaled RATIO] [--shrink N] [--loops N] [--frames N] [--look ...] > FRAMES
//
// --film: every picture of the first look goes to the standard output, 4 bytes for each pixel, and all words to the standard
// error. --upscaled: the view at the window's size over RATIO, and the temporal upscaler that BF_TEMPORAL names makes the
// window's size of it, so that it can be held against the same frames drawn whole (../temporal/test/motion.py). --shrink:
// each N x N pixels become one.
// --calls: what the game itself asks for in frame N of the tape, in its order, and nothing is drawn: its clears, its
// copies out of a target, the draws between them and what those write. --each: the draws too, those alike behind each other
// as one line, with the copies that their shaders read. That takes the translations of a prepared set.
// --play: each look N times through the tape, and nothing measured. For cards that are not there (amd.py), and for the
// layer that counts what a card is told (count_layer.cpp).
// --places: at the end, what the session holds of the card's memory, by kinds (../../backend/places.h).
// --busy: the frames follow each other without a rest. For a card that has nothing else to do and takes a rest for a
// reason to go slower, as the chips inside processors do. Beside other programs a rest is right (Player::breathe).
// --look: a name and Reborn's settings (its cvars) that differ from the program's defaults, as a preset of the menu sets
// them. The looks take turns, one time through the tape to settle and TIMED times that count, so what the other programs
// of the PC do to the card falls on all of them alike. The 3D view is drawn at the screen's size divided by --ratio, but
// never smaller than the game's 1280 x 720, as the program chooses it at its start: so it is the same for all looks.
//
// The tape does not say who called a Resolve, and the features go by that (../frame/frame_points.h). The callers are
// told from the surfaces: the scene's depth is the AO point's, a picture of the output's size that is not a front buffer
// the scene's. The counts of the features' frame say whether that is right: each is once a frame.
//
// --pictures: no times. Each look is played --loops times, and of the last one the picture for the window and the front
// buffer of every frame are written, with their hashes: two builds that play the same looks make the same pictures or
// they do not draw the same.
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#include <dlfcn.h>
#include <sys/mman.h>
#undef MAP_TYPE  // a name of the weather's too
#endif

#include <bf/reborn/log_sink.h>
#include <rex/cvar.h>

#include "../../backend/places.h"
#include "../../draw/src/pipeline_state.h"
#include "../../draw/src/session.h"
#include "../../draw/src/shader_info.h"
#include "../../sync/src/gamma.h"
#include "../api/session_features.h"
#include "../hud/game/hud_game.h"
#include "../present/src/chain.h"
#include "../temporal/upscaler.h"
#include "../weather/shader_code.h"
#include "fall.h"
#include "stamps.h"

// What the settings need of the layer's log.
namespace bf::reborn {
bool log_wants(LogLevel level) { return level >= LogLevel::warn; }
void log_line(LogLevel, const char* category, std::string_view text) noexcept {
  std::printf("[%s] %.*s\n", category, int(text.size()), text.data());
}
}  // namespace bf::reborn

// The weather is not in this program, only what the skins share with it.
namespace bf::render::weather {
std::span<const ShaderCode> weather_shaders() { return {}; }
}  // namespace bf::render::weather

namespace {

using namespace bf::render;
using namespace bf::render::draw;
namespace features = bf::render::features;
namespace resources = bf::resources;
using Clock = std::chrono::steady_clock;

constexpr uint32_t kOutputWidth = 1280, kOutputHeight = 720;
constexpr uint32_t kSceneCaller = 0x82586834u, kAoCaller = 0x825868A4u;
constexpr uint32_t kTimed = 2;  // times through the tape that count, after one to settle

double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

uint64_t hash_bytes(const uint8_t* p, size_t n) {
  uint64_t h = 0x9E3779B97F4A7C15ull ^ n;
  for (; n >= 8; p += 8, n -= 8) {
    uint64_t v;
    std::memcpy(&v, p, 8);
    h = (h ^ v) * 0xff51afd7ed558ccdull;
    h ^= h >> 32;
  }
  for (; n; ++p, --n) h = (h ^ *p) * 0x100000001b3ull;
  return h;
}

uint8_t* guest_memory(uint64_t bytes) {
#if defined(_WIN32)
  return static_cast<uint8_t*>(VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
#else
  void* p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  return p == MAP_FAILED ? nullptr : static_cast<uint8_t*>(p);
#endif
}

// The card's clocks now, in MHz, as NVIDIA's library tells them on Windows and the driver of AMD's cards in a file on Linux.
// Nothing on another card.
class CardClock {
 public:
  CardClock() {
#if !defined(_WIN32)
    std::error_code none;
    for (const auto& card : std::filesystem::directory_iterator("/sys/class/drm", none)) {
      for (const auto& part : std::filesystem::directory_iterator(card.path() / "device/hwmon", none)) {
        const std::filesystem::path core = part.path() / "freq1_input", memory = part.path() / "freq2_input";
        if (std::filesystem::exists(core, none)) files_[0] = core.string(), files_[2] = memory.string();
      }
    }
#else
    const HMODULE library = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library) return;
    const auto init = reinterpret_cast<int (*)()>(GetProcAddress(library, "nvmlInit_v2"));
    const auto first = reinterpret_cast<int (*)(unsigned, void**)>(GetProcAddress(library, "nvmlDeviceGetHandleByIndex_v2"));
    ask_ = reinterpret_cast<Ask>(GetProcAddress(library, "nvmlDeviceGetClockInfo"));
    if (!init || !first || !ask_ || init() || first(0, &card_)) card_ = nullptr;
#endif
  }
  uint32_t core() const { return ask(0); }
  uint32_t memory() const { return ask(2); }

 private:
  using Ask = int (*)(void*, int, unsigned*);
  uint32_t ask(int which) const {
    unsigned mhz = 0;
    if (!files_[which].empty()) {
      uint64_t hertz = 0;
      std::ifstream(files_[which]) >> hertz;
      return uint32_t(hertz / 1000000);
    }
    return card_ && ask_(card_, which, &mhz) == 0 ? mhz : 0;
  }
  Ask ask_ = nullptr;
  void* card_ = nullptr;
  std::string files_[3];
};

struct Look {
  std::string name;
  std::vector<std::pair<std::string, std::string>> settings;
};

struct Event {
  TapeEvent kind;
  const uint8_t* at;
  uint32_t bytes;
};
struct Frame {
  size_t first = 0, last = 0;
};

// The tape through the session and the features (port/renderer/draw/tools/bench.cpp plays it for the session alone).
class Player {
 public:
  bool load(const char* path);
  bool create(const std::string& set, const std::string& list, uint32_t width, uint32_t height, float ratio,
              bool workers, std::string* error);
  float upscaled = 0.0f;  // the window's size over the view's when a temporal upscaler enlarges it
  void take(const Look& look);
  void restore();
  void play(size_t frame);
  void say_calls(size_t frame, bool each, const std::string& set);
  // The picture for the window of the frame that was played last, and its front buffer.
  bool pictures(std::vector<uint8_t>& window, HostSession::Picture& front);
  // The draws between begin_count and end_count are asked for the kind of their pixel shader, and shaders_line says it.
  void begin_count() { begun_ = shaders(); }
  void end_count() {
    const auto [pixels, known] = shaders();
    pixels_ += pixels - begun_.first, known_ += known - begun_.second;
  }
  std::string shaders_line() const;

  HostSession session;
  features::SessionFeatures told;
  features::Stamps stamps;
  TapeHeader header;
  std::vector<Frame> frames;
  uint32_t width = 0, height = 0, not_drawn = 0;
  bool keep_pictures = false;
  bool apart = true;  // the frame's parts one after the other (breathe)

 private:
  void draw(const Event& e);
  void resolve(const Event& e);
  void end_frame();
  void breathe();
  // The draws with a pixel shader so far, and those whose shader knows its textures.
  std::pair<uint64_t, uint64_t> shaders() const {
    const auto& s = session.draws().stats();
    return {s.pixels, s.matched};
  }
  // Where the frame is, by the game's own calls: the features' frame does not follow them while no feature asks.
  void see(const GuestSurface (&surfaces)[5]);
  bool make_target();

  std::vector<uint8_t> tape_, original_;
  std::vector<Event> events_;
  std::vector<uint32_t> fronts_;  // the addresses of the front buffers
  std::vector<std::pair<uint32_t, uint32_t>> touched_;
  uint8_t* memory_ = nullptr;
  void read_draw(const Event& e, TapeDraw& d);
  std::vector<uint8_t> changed_;
  bf::device::State state_;
  GuestSurface surfaces_[5];
  std::vector<uint64_t> points_;
  present::Chain chain_;
  present::PassTarget target_;
  backend::Image image_;
  backend::Buffer back_;
  uint32_t front_ = 0;
  HostSession::Picture front_picture_;
  uint64_t number_ = 0, last_point_ = 0;
  std::string stage_ = "before";
  bool again_ = true;  // the stamps were told something else since the last draw
  std::map<std::string, std::string> defaults_;
  std::pair<uint64_t, uint64_t> begun_;
  uint64_t pixels_ = 0, known_ = 0;
};

// card_bench.py reads it (KNOWN). The game draws nearly everything with shaders that know their textures.
std::string Player::shaders_line() const {
  char text[160];
  const double part = pixels_ ? 100.0 * double(known_) / double(pixels_) : 0.0;
  std::snprintf(text, sizeof(text), "# shaders that know their textures: %.1f%% of %llu draws%s", part,
                (unsigned long long)pixels_, part < 95.0 ? ": GENERAL SHADERS, the game does not draw like this" : "");
  return text;
}

bool Player::load(const char* path) {
  std::FILE* f = std::fopen(path, "rb");
  if (!f) return false;
#if defined(_WIN32)
  _fseeki64(f, 0, SEEK_END);
  tape_.resize(size_t(_ftelli64(f)));
  _fseeki64(f, 0, SEEK_SET);
#else
  fseeko(f, 0, SEEK_END);
  tape_.resize(size_t(ftello(f)));
  fseeko(f, 0, SEEK_SET);
#endif
  const bool read = std::fread(tape_.data(), 1, tape_.size(), f) == tape_.size();
  std::fclose(f);
  if (!read || tape_.size() < sizeof(header)) return false;
  std::memcpy(static_cast<void*>(&header), tape_.data(), sizeof(header));
  if (!tape_fits(header)) {
    std::fprintf(stderr, "card_bench: the tape is of a build with other structures\n");
    return false;
  }
  memory_ = guest_memory(header.memory_bytes);
  if (!memory_) return false;
  size_t at = sizeof(header);
  Frame frame;
  std::vector<std::pair<uint32_t, uint32_t>> ranges;
  for (bool ended = false; at + 8 <= tape_.size() && !ended;) {
    uint32_t head[2];
    std::memcpy(head, tape_.data() + at, 8);
    at += 8;
    if (at + head[1] > tape_.size()) break;
    const Event e{TapeEvent(head[0]), tape_.data() + at, head[1]};
    at += head[1];
    uint32_t w[3] = {};
    std::memcpy(w, e.at, std::min<size_t>(e.bytes, 12));
    if (e.kind == TapeEvent::kMemory) {
      std::memcpy(memory_ + w[0], e.at + 4, e.bytes - 4);
      continue;
    }
    if (e.kind == TapeEvent::kEnd) {
      ended = true;
      continue;
    }
    if (e.kind == TapeEvent::kAnnounce && e.bytes > 12) ranges.push_back({w[0] & 0x1FFFFFFF, (w[0] & 0x1FFFFFFF) + w[1]});
    if (e.kind == TapeEvent::kFrontBuffer) fronts_.push_back(w[0]);
    events_.push_back(e);
    if (e.kind == TapeEvent::kFrame) {
      frame.last = events_.size();
      frames.push_back(frame);
      frame.first = events_.size();
    }
  }
  std::sort(ranges.begin(), ranges.end());
  for (const auto& r : ranges) {
    if (!touched_.empty() && r.first <= touched_.back().second) {
      touched_.back().second = std::max(touched_.back().second, r.second);
    } else {
      touched_.push_back(r);
    }
  }
  for (const auto& r : touched_) original_.insert(original_.end(), memory_ + r.first, memory_ + r.second);
  return !frames.empty();
}

bool Player::make_target() {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = VK_FORMAT_B8G8R8A8_UNORM;
  info.extent = {width, height, 1};
  info.mipLevels = info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  if (!session.allocator().make_image(info, backend::MemoryUse::kDevice, image_)) return false;
  VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view.image = image_.handle;
  view.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view.format = info.format;
  view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  target_.format = info.format;
  target_.width = width, target_.height = height;
  const backend::Device& device = session.device();
  return device.fn.vkCreateImageView(device.handle, &view, nullptr, &target_.view) == VK_SUCCESS &&
         session.allocator().make_buffer(uint64_t(width) * height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                         backend::MemoryUse::kReadback, back_);
}

bool Player::create(const std::string& set, const std::string& list, uint32_t w, uint32_t h, float ratio, bool workers,
                    std::string* error) {
  width = w, height = h;
  SessionConfig config;
  config.set_path = set.empty() && list.empty() ? header.set_path : set;
  if (config.set_path.empty() && list.empty()) {
    *error = "the tape names no prepared set of shaders (its program made them itself): --set or --list";
    return false;
  }
  const float fit = std::min(float(w) / kOutputWidth, float(h) / kOutputHeight);
  config.scale = std::max(1.0f, fit / std::max(ratio, 1.0f));
  config.msaa = 1;
  if (upscaled > 0.0f) {
    config.full_scale = fit;
    // Whole pixels, as the program does it (port/app/reborn_side/render_reborn.cpp).
    config.scale = std::round(fit / upscaled * kOutputWidth) / kOutputWidth;
    config.scale_y = std::round(fit / upscaled * kOutputHeight) / kOutputHeight;
    config.upscalers = true;
    config.upscaler_extensions = [](VkInstance instance, VkPhysicalDevice card, std::vector<std::string>& out) {
      features::temporal::dlss_extensions(instance, card, out);
    };
  }
  config.compile_workers = workers;
  // As the program does it (port/app/src/bind_render.cpp): the pixel shaders know their textures.
  if (!std::getenv("BF_RENDER_MATCH")) config.match = 1;
  if (!session.create(config, {memory_, header.memory_bytes}, error)) return false;
  if (!stamps.create(session.device())) {
    *error = "no time stamps";
    return false;
  }
  session.set_pipeline_wait(0.0, 0.0);
  if (!list.empty()) {
    if (!session.open_pipelines(list, error)) return false;
    for (const auto begin = Clock::now(); !session.stored_pipelines().finished() && ms_since(begin) < 600000.0;) {
      session.end_frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  if (!make_target() || !chain_.create(session.device(), session.allocator(), session.command_pool(), {}, error)) {
    return false;
  }
  chain_.set_filter(bf_features_hud_picture_filter());
  present::GammaRamp ramp;
  bf::sync::game_gamma(ramp.table);
  for (uint32_t i = 0; i < 128; ++i) {
    for (uint32_t c = 0; c < 3; ++c) ramp.pwl[i][c] = ((i * 0xFFFF / 0x7F) & ~0x3Fu) | (i < 0x7F ? 0x200u << 16 : 0u);
  }
  ramp.version = 1;
  chain_.set_ramp(ramp);
  const uint32_t attached = told.attach(session);
  std::printf("card_bench: %s, the 3D view %u x %u, the window %u x %u, %zu frames, %u features\n",
              session.device_name(), uint32_t(kOutputWidth * config.scale + 0.5f),
              uint32_t(kOutputHeight * config.scale + 0.5f), w, h, frames.size(), attached);
  return true;
}

// The look's settings from the next frame on, and the defaults for all that another look had set.
void Player::take(const Look& look) {
  for (const auto& [name, value] : defaults_) rex::cvar::SetFlagByName(name, value);
  int32_t filter = 3;  // the game's own setting, which is not registered here (port/reborn/src/shared_settings.cpp)
  for (const auto& [name, value] : look.settings) {
    if (name == "anisotropic_override") {
      filter = std::atoi(value.c_str());
      continue;
    }
    defaults_.try_emplace(name, rex::cvar::GetFlagByName(name));
    if (!rex::cvar::SetFlagByName(name, value)) std::printf("card_bench: no setting %s\n", name.c_str());
  }
  // What of the game's own draws follows a setting (port/app/src/bind_features.cpp, follow_settings).
  session.set_msaa(std::atoi(rex::cvar::GetFlagByName("native_x_renderer_msaa").c_str()));
  session.samplers().anisotropic_override = filter;
  alpha_to_coverage_setting(rex::cvar::GetFlagByName("native_x_renderer_alpha_to_coverage").c_str(),
                            session.draws().options().caps);
  chain_.set_scaling(present::parse_filter(rex::cvar::GetFlagByName("native_x_renderer_scaling")),
                     float(std::atof(rex::cvar::GetFlagByName("native_x_renderer_sharpness").c_str())));
}

void Player::restore() {
  session.finish_reads();
  const uint8_t* from = original_.data();
  for (const auto& r : touched_) {
    std::memcpy(memory_ + r.first, from, r.second - r.first);
    from += r.second - r.first;
    session.announce(r.first, r.second - r.first, resources::Source::kOther);
  }
}

bool output_sized(const GuestSurface& s) {
  return s.object && s.width == kOutputWidth && s.height == kOutputHeight;
}

void Player::see(const GuestSurface (&surfaces)[5]) {
  if (stage_ == "before" && output_sized(surfaces[0]) && output_sized(surfaces[4])) stage_ = "view";
  stamps.set_stage(stage_.c_str());
}

std::string text_of(const GuestSurface (&surfaces)[5]) {
  std::string text;
  for (const GuestSurface& s : surfaces) {
    if (!s.object) continue;
    char one[64];
    if (s.depth) std::snprintf(one, sizeof(one), "%sdepth %ux%u", text.empty() ? "" : " ", s.width, s.height);
    else std::snprintf(one, sizeof(one), "%scolour %ux%u f%u", text.empty() ? "" : " ", s.width, s.height, s.format());
    text += one;
  }
  return text.empty() ? "nothing" : text;
}

// A draw and its state, whole or as what changed since the draw before (TapeEvent::kDrawChanged).
void Player::read_draw(const Event& e, TapeDraw& d) {
  std::memcpy(static_cast<void*>(&d), e.at, sizeof(d));
  const uint8_t* const at = e.at + sizeof(d);
  const size_t all = header.state_bytes + sizeof(state_.sent);
  const uint8_t* from = at;
  if (e.kind == TapeEvent::kDrawChanged) {
    changed_.resize(all);
    for (uint32_t i = 0; i + 36 <= e.bytes - sizeof(d); i += 36) {
      uint32_t place;
      std::memcpy(&place, at + i, 4);
      const size_t part = place < header.state_bytes ? header.state_bytes : all;
      std::memcpy(&changed_[place], at + i + 4, std::min<size_t>(32, part - place));
    }
    from = changed_.data();
  }
  std::memcpy(static_cast<void*>(&state_), from, header.state_bytes);
  std::memcpy(static_cast<void*>(&state_.sent), from + header.state_bytes, sizeof(state_.sent));
}

void Player::draw(const Event& e) {
  TapeDraw d;
  read_draw(e, d);
  DrawCall call;
  call.state = &state_;
  call.part = d.part;
  call.program_control = d.program_control;
  call.context_misc = d.context_misc;
  call.interpolator_control = d.interpolator_control;
  call.vertex_hash = d.vertex_hash;
  call.pixel_hash = d.pixel_hash;
  call.pixel_loaded = d.pixel_loaded;
  bool same = true;
  for (uint32_t s = 0; s < 5; ++s) same &= surfaces_[s] == d.surfaces[s], call.surfaces[s] = surfaces_[s] = d.surfaces[s];
  call.frame = session.stats().frames;
  see(surfaces_);
  if (!same || again_) stamps.say(text_of(surfaces_));
  again_ = false;
  not_drawn += session.draw(call) == DrawResult::kCompiling;
}

void Player::resolve(const Event& e) {
  TapeResolve r;
  std::memcpy(static_cast<void*>(&r), e.at, sizeof(r));
  const GuestSurface& source = r.surfaces[std::min(r.call.flags & 7u, 4u)];
  const uint32_t address = gpu_address(r.call.fetch[1] & 0xFFFFF000u);
  features::ResolveCall call;
  const bool output = source.width == kOutputWidth && source.height == kOutputHeight;
  const bool front = std::find(fronts_.begin(), fronts_.end(), address) != fronts_.end();
  if (source.depth) call.caller = kAoCaller;
  else if (!front) call.caller = kSceneCaller;
  call.surface_bound = source.object != 0;
  call.surface_depth = source.depth;
  call.surface_width = source.width;
  call.surface_height = source.height;
  call.has_texture = r.call.has_texture;
  std::memcpy(call.fetch, r.call.fetch, sizeof(call.fetch));
  call.level = r.call.level;
  call.slice = r.call.slice;
  char text[160];
  std::snprintf(text, sizeof(text), "resolve %s %ux%u to %ux%u f%u%s%s%s", source.depth ? "depth" : "colour",
                source.width, source.height, r.plan.width, r.plan.height, r.plan.format, front ? " front" : "",
                r.plan.clear_color ? " and clear" : "", r.plan.clear_depth ? " and clear depth" : "");
  const bool late = stage_ == "view" && output && source.depth;  // the depth, once the world is drawn
  if (late || (stage_ == "view, late" && output && !source.depth && !front)) breathe();
  if (late) stage_ = "view, late";
  stamps.say("before a resolve");
  told.resolve_before(call);
  stamps.say(text);
  session.resolve(r.plan, r.call, r.surfaces);
  if (output && !source.depth && !front) stage_ = "after";
  stamps.set_stage(stage_.c_str());
  stamps.say("behind a resolve");
  again_ = true;
  told.resolve_after(nullptr, 0);
}

// The card done with all it has before the frame goes on. The card's time is shared by slices of some 3 ms: a frame that
// takes longer in one piece has another program's work counted in it, always at about the same place.
void Player::breathe() {
  if (!apart) return;
  const uint64_t point = session.flush();
  if (point) session.device().graphics.wait(point);
}

void Player::end_frame() {
  breathe();
  stamps.set_stage("present");
  stamps.say("the features' present");
  told.present(++number_);
  const VkCommandBuffer cmd = session.frame_commands();
  HostSession::FrontBuffer found;
  stamps.say("the front buffer");
  const bool there = front_ && session.front_buffer(front_, found);
  const backend::Device& device = session.device();
  const auto move = [&](VkImageLayout from, VkImageLayout to, VkPipelineStageFlags a, VkAccessFlags b,
                        VkPipelineStageFlags c, VkAccessFlags d) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = b, barrier.dstAccessMask = d;
    barrier.oldLayout = from, barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image_.handle;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    device.fn.vkCmdPipelineBarrier(cmd, a, c, 0, 0, nullptr, 0, nullptr, 1, &barrier);
  };
  if (cmd) {
    // As the presenter takes an image of the swap chain.
    move(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    present::FrontBuffer front;
    front.view = found.view;
    front.width = found.width;
    front.height = found.height;
    front.guest_format = found.guest_format;
    stamps.say("into the window");
    chain_.compose(cmd, there ? &front : nullptr, target_);
    if (keep_pictures) {
      move(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
           VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      VkBufferImageCopy copy{};
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {width, height, 1};
      device.fn.vkCmdCopyImageToBuffer(cmd, image_.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back_.handle, 1, &copy);
    }
  }
  last_point_ = session.end_frame();
  chain_.close(last_point_);
  points_.push_back(last_point_);
  if (points_.size() > 2) {  // two frames in flight, as in the program
    session.device().graphics.wait(points_.front(), UINT64_MAX);
    points_.erase(points_.begin());
  }
  stage_ = "before";
  stamps.set_stage("before");
  again_ = true;
}

void Player::play(size_t which) {
  not_drawn = 0;
  for (size_t i = frames[which].first; i < frames[which].last; ++i) {
    const Event& e = events_[i];
    uint32_t w[3] = {};
    std::memcpy(w, e.at, std::min<size_t>(e.bytes, 12));
    switch (e.kind) {
      case TapeEvent::kDraw:
      case TapeEvent::kDrawChanged: draw(e); break;
      case TapeEvent::kClear: {
        TapeClear c;
        std::memcpy(static_cast<void*>(&c), e.at, sizeof(c));
        ClearPlan plan;
        std::memcpy(plan.color, c.color, sizeof(plan.color));
        plan.z = c.z;
        plan.stencil = uint8_t(c.stencil);
        plan.ops.resize(c.ops);
        if (c.ops) std::memcpy(static_cast<void*>(plan.ops.data()), e.at + sizeof(c), c.ops * sizeof(ClearOp));
        stamps.say("clear " + text_of(c.surfaces));
        session.clear(plan, c.surfaces, c.tiled != 0);
        again_ = true;
        break;
      }
      case TapeEvent::kResolve: resolve(e); break;
      case TapeEvent::kAnnounce:
        if (e.bytes > 12) {
          session.finish_reads();
          std::memcpy(memory_ + (w[0] & 0x1FFFFFFF), e.at + 12, e.bytes - 12);
        }
        session.announce(w[0], w[1], resources::Source(w[2]));
        break;
      case TapeEvent::kNote: session.note_range(w[0], w[1], w[2] != 0); break;
      case TapeEvent::kFrontBuffer: front_ = w[0]; break;
      case TapeEvent::kFlush: session.flush(); break;
      case TapeEvent::kFrame: end_frame(); break;
      default: break;
    }
  }
}

std::string text_of(const ClearRect& r) {
  return std::to_string(r.x1) + "," + std::to_string(r.y1) + " to " + std::to_string(r.x2) + "," + std::to_string(r.y2);
}

// The fetch constants of the textures that a shader reads, by its microcode's hash.
std::map<uint64_t, uint32_t> textures_of(const std::string& path) {
  std::map<uint64_t, uint32_t> out;
  bf_shaders::PreparedSet set;
  std::string error;
  if (!set.Read(path, &error)) {
    std::printf("no translations: %s\n", error.c_str());
    return out;
  }
  for (const auto& [key, spirv] : set.records()) {
    ShaderInfo info;
    std::vector<uint32_t> words(spirv.size() / 4);
    std::memcpy(words.data(), spirv.data(), words.size() * 4);
    if (read_shader_info(words.data(), words.size(), info, nullptr)) out[key.hash] |= info.texture_mask;
  }
  return out;
}

void Player::say_calls(size_t which, bool each, const std::string& set) {
  if (which >= frames.size()) return;
  const std::map<uint64_t, uint32_t> textures = each ? textures_of(set.empty() ? header.set_path : set)
                                                     : std::map<uint64_t, uint32_t>();
  std::vector<std::pair<std::string, uint32_t>> one_by_one;
  uint32_t draws = 0, depth_tested = 0, depth_written = 0, colored = 0, blended = 0, stencil = 0;
  std::string to;
  std::map<std::string, uint32_t> readers;  // how the draws' fetch constants name what was copied, and how many do
  std::set<uint32_t> copied;
  const auto told_draws = [&] {
    if (draws) {
      std::printf("  %4u draws into %s: %u write a colour, %u of them blended; %u test depth, %u write it, %u the stencil\n",
                  draws, to.c_str(), colored, blended, depth_tested, depth_written, stencil);
      for (const auto& [line, count] : one_by_one) std::printf("       %4u %s\n", count, line.c_str());
    }
    one_by_one.clear();
    draws = depth_tested = depth_written = colored = blended = stencil = 0;
  };
  for (size_t i = frames[which].first; i < frames[which].last; ++i) {
    const Event& e = events_[i];
    if (e.kind == TapeEvent::kDraw || e.kind == TapeEvent::kDrawChanged) {
      TapeDraw d;
      read_draw(e, d);
      const FixedRegisters r = fixed_registers(state_, d.program_control, 0);
      if (const std::string now = text_of(d.surfaces); now != to) told_draws(), to = now;
      ++draws;
      const bool color = (r.color_mask & 0xF) != 0;
      colored += color;
      blended += color && (r.blend_control[0] & 0x1FFF1FFF) != 0x00010001;  // the source as it is, nothing of the target
      stencil += r.depth_control & 1;
      depth_tested += r.depth_control >> 1 & 1;
      depth_written += (r.depth_control >> 1 & 1) && (r.depth_control >> 2 & 1);
      const uint32_t(&fetch)[32][6] = reinterpret_cast<const uint32_t(&)[32][6]>(state_.sent.fetch);
      for (uint32_t n = 0; n < 32; ++n) {
        const FetchLookup f = fetch_lookup(fetch[n]);
        if (f.type != 2 || !copied.count(f.address)) continue;
        char line[160];
        const uint32_t w = fetch[n][3];
        std::snprintf(line, sizeof(line), "%08X f%u by constant %2u: enlarged by %u, made smaller by %u, mips %u, anisotropy %u",
                      f.address, f.format, n, w >> 19 & 3, w >> 21 & 3, w >> 23 & 3, w >> 25 & 7);
        ++readers[line];
      }
      if (!each) continue;
      const bool tested = (r.depth_control >> 1 & 1) != 0, written = tested && (r.depth_control >> 2 & 1);
      std::string line = !color ? "no colour" : (r.blend_control[0] & 0x1FFF1FFF) != 0x00010001 ? "blended" : "opaque";
      if (color && (r.color_mask & 0xF) != 0xF) line += ", mask " + std::to_string(r.color_mask & 0xF);
      line += written ? ", depth written" : tested ? ", depth tested" : ", no depth";
      if (r.depth_control & 1) {
        char text[64];
        std::snprintf(text, sizeof(text), ", stencil %05X %06X", r.depth_control >> 8 & 0xFFFFF, r.stencil & 0xFFFFFF);
        line += text;
      }
      for (const uint64_t hash : {d.vertex_hash, d.pixel_loaded ? d.pixel_hash : 0}) {
        const auto it = textures.find(hash);
        if (hash && it == textures.end()) line += ", a shader that the set lacks";
        for (uint32_t left = it == textures.end() ? 0 : it->second; left; left &= left - 1) {
          const FetchLookup f = fetch_lookup(fetch[std::countr_zero(left)]);
          if (f.type != 2 || !copied.count(f.address)) continue;
          char text[32];
          std::snprintf(text, sizeof(text), ", reads %08X", f.address);
          line += text;
        }
      }
      if (one_by_one.empty() || one_by_one.back().first != line) one_by_one.push_back({line, 0});
      ++one_by_one.back().second;
    } else if (e.kind == TapeEvent::kClear) {
      told_draws();
      TapeClear c;
      std::memcpy(static_cast<void*>(&c), e.at, sizeof(c));
      std::printf("clear of %s\n", text_of(c.surfaces).c_str());
      for (uint32_t n = 0; n < c.ops; ++n) {
        ClearOp op;
        std::memcpy(static_cast<void*>(&op), e.at + sizeof(c) + n * sizeof(op), sizeof(op));
        std::printf("       %s%s%s%s, %s\n", op.color ? ("colour " + std::to_string(op.target)).c_str() : "",
                    op.depth ? " depth" : "", op.stencil ? " stencil" : "", op.predicated ? " predicated" : "",
                    text_of(op.rect).c_str());
      }
    } else if (e.kind == TapeEvent::kResolve) {
      told_draws();
      TapeResolve t;
      std::memcpy(static_cast<void*>(&t), e.at, sizeof(t));
      const GuestSurface& from = t.surfaces[std::min(t.call.flags & 7u, 4u)];
      GuestSurface one[5] = {from};
      std::printf("copy of %s, %s, into %08X %ux%u f%u slice %u at %d,%d: times 2^%d%s%s%s%s\n", text_of(one).c_str(),
                  text_of(t.plan.rect).c_str(), t.plan.address, t.plan.width, t.plan.height, t.plan.format, t.plan.slice,
                  t.plan.point[0], t.plan.point[1], t.plan.exp_bias, t.plan.swap ? ", red and blue changed" : "",
                  t.plan.copy == ResolveCopy::kNone ? ", nothing is copied" : "", t.plan.clear_color ? ", then clears colour" : "",
                  t.plan.clear_depth ? ", then clears depth" : "");
      copied.insert(t.plan.address);
    } else if (e.kind == TapeEvent::kFrontBuffer) {
      told_draws();
      uint32_t address = 0;
      std::memcpy(&address, e.at, 4);
      std::printf("the front buffer is %08X\n", address);
    }
  }
  told_draws();
  std::printf("what the draws' fetch constants say of the copies (0 the nearest texel, 1 between texels), and how many draws:\n");
  for (const auto& [line, count] : readers) std::printf("  %5u %s\n", count, line.c_str());
}

bool Player::pictures(std::vector<uint8_t>& window, HostSession::Picture& front) {
  if (!session.device().graphics.wait(last_point_)) return false;
  session.allocator().invalidate(back_.memory);
  window.assign(back_.data(), back_.data() + size_t(width) * height * 4);
  return session.read_resolved(front_, front);
}

// The layer that counts what the card is told (count_layer.cpp), when the loader put it in front of the driver.
void count(const std::string& what) {
#ifdef _WIN32
  static const HMODULE layer = GetModuleHandleA("bf_count.dll");
  static const auto tell = layer ? reinterpret_cast<void (*)(const char*)>(GetProcAddress(layer, "bf_count")) : nullptr;
#else
  static const auto tell = reinterpret_cast<void (*)(const char*)>(dlsym(RTLD_DEFAULT, "bf_count"));
#endif
  if (tell) tell(what.c_str());
}

float part_of(std::vector<float> values, double part) {
  if (values.empty()) return 0.0f;
  std::sort(values.begin(), values.end());
  return values[std::min(values.size() - 1, size_t(double(values.size()) * part))];
}

// One frame of the tape in one look.
struct Timed {
  std::vector<features::Stamps::Piece> pieces;
  std::vector<std::vector<float>> ms;  // of each piece, a value a round
  uint32_t other = 0;                  // rounds with other pieces than the first
};

int time_them(Player& player, const std::vector<Look>& looks, double seconds, size_t use, std::FILE* out) {
  const size_t frames = std::min(use, player.frames.size());
  backend::CommandPool commands;
  if (!commands.create(player.session.device(), player.session.device().graphics)) return 1;
  std::vector<std::vector<Timed>> timed(looks.size(), std::vector<Timed>(frames));
  std::vector<std::vector<float>> clocks(looks.size()), memory_clocks(looks.size());
  std::vector<uint64_t> held(looks.size());
  const CardClock clock;
  std::vector<double> ms;
  uint32_t rounds = 0;
  player.begin_count();
  for (const auto start = Clock::now(); ms_since(start) < seconds * 1000.0; ++rounds) {
    for (size_t turn = 0; turn < looks.size(); ++turn) {
      const size_t l = (turn + rounds) % looks.size();
      player.take(looks[l]);
      for (size_t f = 0; f < frames; ++f) player.play(f);
      player.restore();
      for (uint32_t time = 0; time < kTimed; ++time) {
        player.session.device().wait_idle();
        player.stamps.reset(commands);
        player.stamps.set_on(true);
        std::vector<size_t> begins(frames + 1);
        for (size_t f = 0; f < frames; ++f) {
          begins[f] = player.stamps.place();
          player.play(f);
        }
        begins[frames] = player.stamps.place();
        clocks[l].push_back(float(clock.core()));
        memory_clocks[l].push_back(float(clock.memory()));
        player.session.device().wait_idle();
        player.stamps.set_on(false);
        player.stamps.read(ms);
        player.restore();
        for (size_t f = 0; f < frames; ++f) {
          Timed& t = timed[l][f];
          const auto& all = player.stamps.pieces();
          const std::vector<features::Stamps::Piece> now(all.begin() + ptrdiff_t(begins[f]),
                                                         all.begin() + ptrdiff_t(begins[f + 1]));
          if (t.pieces.empty()) t.pieces = now, t.ms.resize(now.size());
          if (!(t.pieces == now)) {
            ++t.other;
            continue;
          }
          for (size_t i = 0; i < now.size(); ++i) t.ms[i].push_back(float(ms[begins[f] + i]));
        }
      }
      held[l] = player.session.device().card_memory().used;
    }
  }
  player.end_count();
  std::fprintf(out, "look\tframe\tpiece\tkind\tstage\twhat\twidth\theight\tdraws\tbarriers\tcopies\ttenth\tquarter\thalf\n");
  for (size_t l = 0; l < looks.size(); ++l) {
    uint32_t other = 0;
    double sum[3] = {};
    for (size_t f = frames > 1 ? 1 : 0; f < frames; ++f) {
      const Timed& t = timed[l][f];
      other += t.other;
      for (size_t i = 0; i < t.pieces.size(); ++i) {
        const auto& p = t.pieces[i];
        const float q[3] = {part_of(t.ms[i], 0.1), part_of(t.ms[i], 0.25), part_of(t.ms[i], 0.5)};
        for (int k = 0; k < 3; ++k) sum[k] += q[k];
        if (p.kind == features::Stamps::Kind::kStart) continue;
        std::fprintf(out, "%s\t%zu\t%zu\t%c\t%s\t%s\t%u\t%u\t%u\t%u\t%u\t%.5f\t%.5f\t%.5f\n", looks[l].name.c_str(), f, i,
                     char(p.kind), p.stage.c_str(), p.what.c_str(), p.width, p.height, p.draws, p.barriers, p.copies,
                     q[0], q[1], q[2]);
      }
    }
    const double n = double(std::max<size_t>(frames, 2) - 1);
    std::printf("%-12s ms a frame: a tenth of the rounds %.3f, a quarter %.3f, half %.3f; %.0f MHz, memory %.0f MHz; "
                "%llu MB held; %u of %zu frames had other pieces\n",
                looks[l].name.c_str(), sum[0] / n, sum[1] / n, sum[2] / n, part_of(clocks[l], 0.5),
                part_of(memory_clocks[l], 0.5), (unsigned long long)(held[l] >> 20), other,
                size_t(rounds) * kTimed * (frames - 1));
  }
  std::fprintf(out, "%s\n", player.shaders_line().c_str());
  std::printf("card_bench: %u rounds\n", rounds);
  return 0;
}

bool write_raw(const std::string& path, uint32_t width, uint32_t height, uint32_t texel, uint32_t format,
               const std::vector<uint8_t>& texels) {
  std::FILE* out = std::fopen(path.c_str(), "wb");
  if (!out) return false;
  const uint32_t head[4] = {width, height, texel, format};
  std::fwrite(head, 1, sizeof(head), out);
  const bool good = std::fwrite(texels.data(), 1, texels.size(), out) == texels.size();
  return std::fclose(out) == 0 && good;
}

int take_pictures(Player& player, const std::vector<Look>& looks, uint32_t loops, size_t use, const std::string& folder) {
  const size_t frames = std::min(use, player.frames.size());
  std::FILE* list = std::fopen((folder + "/pictures.txt").c_str(), "wb");
  if (!list) return 1;
  for (const Look& look : looks) {
    player.take(look);
    for (uint32_t loop = 0; loop < loops; ++loop) {
      const bool last = loop + 1 == loops;
      // A look that turns the soft shadows on or off draws with the shaders of before until its own are there. One run in
      // thirty took its pictures in that moment.
      if (MatchedPipelines* const matched = player.session.draws().matched(); last && matched) matched->wait_idle();
      player.begin_count();
      for (size_t f = 0; f < frames; ++f) {
        player.keep_pictures = last;
        player.play(f);
        if (!last) continue;
        std::vector<uint8_t> window;
        HostSession::Picture front;
        if (!player.pictures(window, front)) {
          std::fprintf(list, "%s_frame%zu: none\n", look.name.c_str(), f);
          continue;
        }
        std::fprintf(list, "%s_frame%zu_window: %ux%u hash %016llx\n", look.name.c_str(), f, player.width, player.height,
                     (unsigned long long)hash_bytes(window.data(), window.size()));
        std::fprintf(list, "%s_frame%zu_front: %ux%u format %d hash %016llx\n", look.name.c_str(), f, front.width,
                     front.height, int(front.format),
                     (unsigned long long)hash_bytes(front.texels.data(), front.texels.size()));
        if (f + 1 != frames) continue;
        const std::string name = folder + "/" + look.name + "_frame" + std::to_string(f);
        write_raw(name + "_window.raw", player.width, player.height, 4, VK_FORMAT_B8G8R8A8_UNORM, window);
        write_raw(name + "_front.raw", front.width, front.height, front.bytes_per_texel, uint32_t(front.format),
                  front.texels);
      }
      player.restore();
      if (last) player.end_count();
    }
  }
  std::fprintf(list, "%s\n", player.shaders_line().c_str());
  std::fclose(list);
  const HostSession::Stats& s = player.session.stats();
  std::printf("card_bench: the pictures of %zu looks, %zu frames each; %llu resolves gave their picture, %llu copied it\n",
              looks.size(), frames, (unsigned long long)s.resolves_given, (unsigned long long)s.resolve_copies);
  return 0;
}

// The frames as the window shows them, one behind the other.
int take_film(Player& player, const Look& look, uint32_t loops, size_t use, uint32_t shrink, std::FILE* out) {
  const size_t frames = std::min(use, player.frames.size());
  player.take(look);
  for (uint32_t loop = 0; loop < loops; ++loop) {
    const bool last = loop + 1 == loops;
    if (MatchedPipelines* const matched = player.session.draws().matched(); matched) matched->wait_idle();
    uint32_t missing = 0;
    for (size_t f = 0; f < frames; ++f) {
      player.keep_pictures = last;
      player.play(f);
      missing += player.not_drawn;
      if (!last) continue;
      std::vector<uint8_t> window;
      HostSession::Picture front;
      if (!player.pictures(window, front)) return 1;
      const uint32_t w = player.width / shrink, h = player.height / shrink;
      for (uint32_t y = 0; y < h && shrink > 1; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
          uint32_t sum[4] = {};
          for (uint32_t j = 0; j < shrink; ++j) {
            const uint8_t* p = &window[(size_t(y * shrink + j) * player.width + x * shrink) * 4];
            for (uint32_t i = 0; i < shrink * 4; ++i) sum[i & 3] += p[i];
          }
          for (int c = 0; c < 4; ++c) window[(size_t(y) * w + x) * 4 + c] = uint8_t((sum[c] + shrink * shrink / 2) / (shrink * shrink));
        }
      }
      if (std::fwrite(window.data(), 4, size_t(w) * h, out) != size_t(w) * h) return 1;
    }
    player.restore();
    std::printf("card_bench: loop %u, %u draws waited for a pipeline\n", loop, missing);
  }
  std::fclose(out);
  player.told.report(stdout);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::string path, set, list, out, pictures;
  uint32_t width = 1920, height = 1080, loops = 4, plays = 0;
  int calls = -1;
  bool each = false, places = false, busy = false, film = false;
  uint32_t shrink = 1;
  float ratio = 1.5f, upscaled = 0.0f;
  double seconds = 20.0;
  size_t frames = SIZE_MAX;
  std::vector<Look> looks;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    const char* next = i + 1 < argc ? argv[i + 1] : "";
    if (a == "--set") set = next, ++i;
    else if (a == "--list") list = next, ++i;
    else if (a == "--out") out = next, ++i;
    else if (a == "--pictures") pictures = next, ++i;
    else if (a == "--screen") std::sscanf(next, "%ux%u", &width, &height), ++i;
    else if (a == "--ratio") ratio = float(std::atof(next)), ++i;
    else if (a == "--seconds") seconds = std::atof(next), ++i;
    else if (a == "--calls") calls = std::atoi(next), ++i;
    else if (a == "--each") each = true;
    else if (a == "--places") places = true;
    else if (a == "--busy") busy = true;
    else if (a == "--film") film = true;
    else if (a == "--upscaled") upscaled = float(std::atof(next)), ++i;
    else if (a == "--shrink") shrink = std::max(1u, uint32_t(std::atoi(next))), ++i;
    else if (a == "--play") plays = std::max(1u, uint32_t(std::atoi(next))), ++i;
    else if (a == "--loops") loops = std::max(1u, uint32_t(std::atoi(next))), ++i;
    else if (a == "--frames") frames = std::max<size_t>(2, size_t(std::atoi(next))), ++i;
    else if (a == "--look") {
      Look look;
      std::string text = next;
      const size_t colon = text.find(':');
      look.name = text.substr(0, colon);
      text = colon == std::string::npos ? "" : text.substr(colon + 1);
      for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find(',', at), text.size());
        const std::string pair = text.substr(at, end - at);
        at = end + 1;
        if (const size_t eq = pair.find('='); eq != std::string::npos) {
          look.settings.push_back({pair.substr(0, eq), pair.substr(eq + 1)});
        }
      }
      looks.push_back(look);
      ++i;
    } else {
      path = a;
    }
  }
  std::FILE* frames_out = nullptr;
#if defined(_WIN32)
  if (film) {
    std::fflush(stdout);
    frames_out = _fdopen(_dup(1), "wb");
    _setmode(_fileno(frames_out), _O_BINARY);
    _dup2(2, 1);
  }
#else
  if (film) frames_out = fdopen(dup(1), "wb"), dup2(2, 1);
#endif
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  bf::bench::tell_falls(std::getenv("BF_BENCH_FALLS") != nullptr);
#if defined(__linux__)
  // In the WSL of a Windows PC the card is played by the processor, which keeps 6 to 10 MB for each pipeline: a list of 2,200
  // took all 32 GB of it on 26 Dec 2026, and nothing in there answered any more. So never without a limit.
  const auto says = [](const char* file, const char* word) {
    std::string text;
    std::getline(std::ifstream(file), text, '\0');
    return text.find(word) != std::string::npos;
  };
  if (says("/proc/sys/kernel/osrelease", "microsoft") && !says("/proc/self/cgroup", "/bf1943-")) {
    std::fprintf(stderr, "card_bench: in WSL only as: bash scripts/r2d/wsl_memory.sh 8 card_bench ...\n");
    return 1;
  }
#endif
  if (looks.empty()) looks.push_back({"defaults", {}});
  auto player = std::make_unique<Player>();
  player->apart = !busy;
  player->upscaled = upscaled;
  if (path.empty() || !player->load(path.c_str())) {
    std::fprintf(stderr, "card_bench: no tape\n");
    return 2;
  }
  if (calls >= 0) {
    player->say_calls(size_t(calls), each, set);
    std::fflush(stdout);
    std::_Exit(0);
  }
  std::string error;
  if (!player->create(set, list, width, height, ratio, pictures.empty() && !film, &error)) {
    std::fprintf(stderr, "card_bench: %s\n", error.c_str());
    return 1;
  }
  int code = 0;
  if (film) {
    code = take_film(*player, looks[0], loops, frames, shrink, frames_out);
  } else if (!pictures.empty()) {
    code = take_pictures(*player, looks, loops, frames, pictures);
  } else if (plays) {
    // Nothing is measured: for a card that is not there, whose time stamps never come (no_card.cpp).
    for (const Look& look : looks) {
      player->take(look);
      uint32_t missing = 0;
      for (uint32_t n = 0; n < plays; ++n) {
        if (n + 1 == plays) count("start"), player->begin_count();
        for (size_t f = 0; f < std::min(frames, player->frames.size()); ++f) {
          player->play(f), missing += player->not_drawn;
          count("frame");
        }
        if (n + 1 == plays) count("write " + look.name), player->end_count();
        player->restore();
      }
      std::printf("card_bench: %s played %u times, %u draws waited for a pipeline\n", look.name.c_str(), plays, missing);
    }
    const auto& s = player->session.stats();
    const auto& d = player->session.draws().stats();
    std::printf("card_bench: %llu draws had a pixel shader that asks for small numbers, %llu of them have them\n",
                (unsigned long long)d.small_asked, (unsigned long long)d.small);
    std::printf("card_bench: %llu draws, %llu submits, %llu failed\n", (unsigned long long)s.draws,
                (unsigned long long)s.submits, (unsigned long long)s.failed_submits);
  } else {
    // Until no draw of any look waits for its pipeline.
    const auto begun = Clock::now();
    for (const Look& look : looks) {
      player->take(look);
      for (uint32_t quiet = 0; quiet < 3 && ms_since(begun) < 300000.0;) {
        uint32_t missing = 0;
        for (size_t f = 0; f < std::min(frames, player->frames.size()); ++f) player->play(f), missing += player->not_drawn;
        player->restore();
        quiet = missing ? 0 : quiet + 1;
      }
    }
    if (MatchedPipelines* const matched = player->session.draws().matched()) matched->wait_idle();
    std::printf("card_bench: warm after %.1f s\n", ms_since(begun) / 1000.0);
    std::FILE* file = out.empty() ? stdout : std::fopen(out.c_str(), "wb");
    if (!file) return 1;
    code = time_them(*player, looks, seconds, frames, file);
    if (file != stdout) std::fclose(file);
    const features::Frame::Counts& c = player->told.frame().counts();
    const double n = double(std::max<uint64_t>(player->told.frame().frames(), 1));
    std::printf("card_bench: a frame had %.2f views, %.2f AO points, %.2f scene copies, %.2f composites, %.1f HUD draws\n",
                double(c.view_starts) / n, double(c.ao_main) / n, double(c.scene_copies) / n, double(c.composites) / n,
                double(c.hud_draws) / n);
  }
  player->session.device().wait_idle();
  if (places) backend::print_places(player->session.device(), player->session.allocator());
  // The last line. Numbers and pictures of the general shaders say nothing of the game, which draws with the others.
  std::printf("%s\n", player->shaders_line().c_str());
  std::fflush(stdout);
  std::_Exit(code);  // the features live to the end of the program, as in the game: nothing is taken down
}

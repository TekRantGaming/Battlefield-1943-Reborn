// A recording of some frames of the game's calls (tape.h).
#include "tape.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <type_traits>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace bf::render::draw {
namespace {

static_assert(std::is_trivially_copyable_v<TapeDraw> && std::is_trivially_copyable_v<TapeResolve> &&
              std::is_trivially_copyable_v<TapeClear> && std::is_trivially_copyable_v<ClearOp> &&
              std::is_trivially_copyable_v<bf::device::Sent>);

constexpr uint32_t kPiece = 64 * 1024;

// Whether the process may read these bytes: guest memory that the game never committed must not be touched. `known`:
// the end of the range an earlier call found readable, which starts at or below `at`. A question to Windows walks the
// whole range of like pages, so a tape that asks for each piece of 512 MB takes half a minute.
bool readable(const uint8_t* at, size_t bytes, const uint8_t** known = nullptr) {
#if defined(_WIN32)
  if (known && *known && at + bytes <= *known) return true;
  while (bytes) {
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(at, &info, sizeof(info)) || info.State != MEM_COMMIT) return false;
    constexpr DWORD kRead = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                            PAGE_EXECUTE_WRITECOPY;
    if (!(info.Protect & kRead) || (info.Protect & PAGE_GUARD)) return false;
    const uint8_t* const end = static_cast<const uint8_t*>(info.BaseAddress) + info.RegionSize;
    if (known) *known = end;
    const size_t have = std::min<size_t>(bytes, size_t(end - at));
    at += have;
    bytes -= have;
  }
#else
  (void)at, (void)bytes, (void)known;
#endif
  return true;
}

}  // namespace

size_t tape_state_bytes() {
  static const bf::device::State state;
  return size_t(reinterpret_cast<const char*>(&state.ownership) - reinterpret_cast<const char*>(&state));
}

void tape_header(TapeHeader& out) {
  out.draw_bytes = uint32_t(sizeof(TapeDraw));
  out.state_bytes = uint32_t(tape_state_bytes());
  out.sent_bytes = uint32_t(sizeof(bf::device::Sent));
  out.plan_bytes = uint32_t(sizeof(TapeResolve) + sizeof(ClearOp) + sizeof(TapeClear));
}

bool tape_fits(const TapeHeader& header) {
  TapeHeader ours;
  tape_header(ours);
  return header.magic == ours.magic && header.draw_bytes == ours.draw_bytes && header.state_bytes == ours.state_bytes &&
         header.sent_bytes == ours.sent_bytes && header.plan_bytes == ours.plan_bytes;
}

std::unique_ptr<Tape> Tape::from_environment() {
  const char* value = std::getenv("BF_DRAW_TAPE");
  if (!value || !*value) return nullptr;
  const std::string text = value;
  const size_t last = text.rfind(','), middle = last == std::string::npos ? last : text.rfind(',', last - 1);
  if (middle == std::string::npos || !middle) return nullptr;
  auto tape = std::make_unique<Tape>();
  tape->path_ = text.substr(0, middle);
  char* unit = nullptr;
  tape->first_ = std::strtoull(text.c_str() + middle + 1, &unit, 10);
  if (*unit == 's') tape->begins_ = double(tape->first_), tape->ended_ = std::chrono::steady_clock::now();
  tape->frames_ = std::max<uint64_t>(1, std::strtoull(text.c_str() + last + 1, nullptr, 10));
  const char* small = std::getenv("BF_DRAW_TAPE_SMALL");
  tape->small_ = small && *small == '1';
  if (const char* more = std::getenv("BF_DRAW_TAPE_MORE"); more && *more) {
    char* end = nullptr;
    tape->pause_ = std::strtod(more, &end);
    if (*end == ',') tape->tapes_ = uint32_t(std::strtoul(end + 1, nullptr, 10));
  }
  return tape;
}

TapeFile::~TapeFile() {
  close();
  thread_.join();
}

void TapeFile::add(const void* bytes, size_t size) {
  for (const char* at = static_cast<const char*>(bytes); size;) {
    if (block_.capacity() < kBlock) block_.reserve(kBlock);
    const size_t have = std::min(size, kBlock - block_.size());
    block_.insert(block_.end(), at, at + have);
    at += have;
    size -= have;
    if (block_.size() == kBlock) hand_over();
  }
}

void TapeFile::hand_over() {
  {
    std::lock_guard<std::mutex> own(mutex_);
    blocks_.push_back(std::move(block_));
  }
  more_.notify_one();
  block_ = {};
}

void TapeFile::close() {
  if (!block_.empty()) hand_over();
  {
    std::lock_guard<std::mutex> own(mutex_);
    closed_ = true;
  }
  more_.notify_one();
}

void TapeFile::run() {
  for (std::unique_lock<std::mutex> own(mutex_);;) {
    more_.wait(own, [this] { return closed_ || !blocks_.empty(); });
    if (blocks_.empty()) break;
    const std::vector<char> block = std::move(blocks_.front());
    blocks_.pop_front();
    own.unlock();
    std::fwrite(block.data(), 1, block.size(), file_);
    own.lock();
  }
  std::fclose(file_);
  written_.store(true, std::memory_order_release);
}

void Tape::write(TapeEvent event, const void* a, size_t a_bytes, const void* b, size_t b_bytes, const void* c,
                 size_t c_bytes) {
  const uint32_t head[2] = {uint32_t(event), uint32_t(a_bytes + b_bytes + c_bytes)};
  file_->add(head, sizeof(head));
  if (a_bytes) file_->add(a, a_bytes);
  if (b_bytes) file_->add(b, b_bytes);
  if (c_bytes) file_->add(c, c_bytes);
}

void Tape::start(TapeHeader header, const resources::PhysicalMemory& memory) {
  std::string path = path_;
  if (number_ > 1) {
    const size_t dot = path.rfind(".tape");
    path.insert(dot == std::string::npos ? path.size() : dot, "-" + std::to_string(number_));
  }
  std::FILE* const file = std::fopen(path.c_str(), "wb");
  if (!file) {
    done_ = true;
    return;
  }
  std::setvbuf(file, nullptr, _IONBF, 0);  // it gets whole blocks
  file_ = std::make_unique<TapeFile>(file);
  tape_header(header);
  header.frames = uint32_t(frames_);
  header.memory_bytes = uint32_t(memory.size);
  file_->add(&header, sizeof(header));
  static const uint8_t zero[kPiece] = {};
  const uint8_t* known = nullptr;
  piece_ = kPiece;
  readable_.assign(size_t(memory.size / kPiece) + 1, false);
  for (uint64_t at = 0; at + kPiece <= memory.size; at += kPiece) {
    if (!readable(memory.data + at, kPiece, &known)) continue;
    readable_[size_t(at / kPiece)] = true;
    if (!std::memcmp(memory.data + at, zero, kPiece)) continue;
    const uint32_t address = uint32_t(at);
    write(TapeEvent::kMemory, &address, 4, memory.data + at, kPiece);
  }
}

void Tape::end_frame(uint64_t frame, TapeHeader header, const resources::PhysicalMemory& memory) {
  if (done_) return;
  if (file_) {
    write(TapeEvent::kFrame, nullptr, 0);
    state_.clear();
    if (--left_) return;
    write(TapeEvent::kEnd, nullptr, 0);
    file_->close();
    std::erase_if(earlier_, [](const std::unique_ptr<TapeFile>& file) { return file->written(); });
    earlier_.push_back(std::move(file_));
    done_ = number_++ >= tapes_;
    ended_ = std::chrono::steady_clock::now();
    return;
  }
  if (number_ == 1) {
    // For a motion that begins at no known time, as that of a vehicle: from the frame on that finds this file.
    static const char* const when = std::getenv("BF_DRAW_TAPE_WHEN");
    if (std::error_code none; when && *when && !std::filesystem::exists(when, none)) return;
  }
  const std::chrono::duration<double> since = std::chrono::steady_clock::now() - ended_;
  if (number_ > 1 ? since.count() < pause_ : begins_ > 0.0 ? since.count() < begins_ : frame + 1 < first_) return;
  left_ = frames_;
  start(header, memory);
}

void Tape::draw(const DrawCall& call) {
  if (!file_) return;
  TapeDraw d;
  d.part = call.part;
  d.program_control = call.program_control;
  d.context_misc = call.context_misc;
  d.interpolator_control = call.interpolator_control;
  d.vertex_hash = call.vertex_hash;
  d.pixel_hash = call.pixel_hash;
  d.pixel_loaded = call.pixel_loaded;
  for (uint32_t i = 0; i < 5; ++i) d.surfaces[i] = call.surfaces[i];
  if (small_) {
    const size_t first = tape_state_bytes(), all = first + sizeof(call.state->sent);
    const bool whole = state_.empty();
    if (whole) state_.resize(all);
    changed_.clear();
    const auto look = [&](const uint8_t* from, size_t at, size_t bytes) {
      for (size_t i = 0; i < bytes; i += 32) {
        const size_t n = std::min<size_t>(32, bytes - i);
        if (!whole && !std::memcmp(from + i, &state_[at + i], n)) continue;
        std::memcpy(&state_[at + i], from + i, n);
        const uint32_t place = uint32_t(at + i);
        const size_t end = changed_.size();
        changed_.resize(end + 36);
        std::memcpy(&changed_[end], &place, 4);
        std::memcpy(&changed_[end + 4], from + i, n);
      }
    };
    look(reinterpret_cast<const uint8_t*>(call.state), 0, first);
    look(reinterpret_cast<const uint8_t*>(&call.state->sent), first, sizeof(call.state->sent));
    write(TapeEvent::kDrawChanged, &d, sizeof(d), changed_.data(), changed_.size());
    return;
  }
  write(TapeEvent::kDraw, &d, sizeof(d), call.state, tape_state_bytes(), &call.state->sent, sizeof(call.state->sent));
}

void Tape::clear(const ClearPlan& plan, const GuestSurface (&surfaces)[5], bool tiled) {
  if (!file_) return;
  TapeClear c;
  std::memcpy(c.color, plan.color, sizeof(c.color));
  c.z = plan.z;
  c.stencil = plan.stencil;
  c.ops = uint32_t(plan.ops.size());
  c.tiled = tiled;
  for (uint32_t i = 0; i < 5; ++i) c.surfaces[i] = surfaces[i];
  write(TapeEvent::kClear, &c, sizeof(c), plan.ops.data(), plan.ops.size() * sizeof(ClearOp));
}

void Tape::resolve(const ResolvePlan& plan, const HostResolveCall& call, const GuestSurface (&surfaces)[5]) {
  if (!file_) return;
  TapeResolve r;
  r.plan = plan;
  r.call = call;
  for (uint32_t i = 0; i < 5; ++i) r.surfaces[i] = surfaces[i];
  write(TapeEvent::kResolve, &r, sizeof(r));
}

void Tape::announce(uint32_t address, uint32_t size, resources::Source source, const resources::PhysicalMemory& memory) {
  if (!file_) return;
  const uint32_t head[3] = {address, size, uint32_t(source)};
  const uint32_t at = address & 0x1FFFFFFF;
  // What could be read at the start of the tape can be read still. To ask Windows at each of the thousands in a frame took 100 ms.
  bool known = size && uint64_t(at) + size <= memory.size;
  for (size_t i = at / piece_; known && i <= (size_t(at) + size - 1) / piece_; ++i) known = readable_[i];
  const bool whole = known || (size && uint64_t(at) + size <= memory.size && readable(memory.data + at, size));
  write(TapeEvent::kAnnounce, head, sizeof(head), memory.data + at, whole ? size : 0);
}

void Tape::note(uint32_t address, uint32_t size, bool cpu_write) {
  if (!file_) return;
  const uint32_t words[3] = {address, size, cpu_write ? 1u : 0u};
  write(TapeEvent::kNote, words, sizeof(words));
}

void Tape::front_buffer(uint32_t address) {
  if (file_) write(TapeEvent::kFrontBuffer, &address, 4);
}

void Tape::flush() {
  if (file_) write(TapeEvent::kFlush, nullptr, 0);
}

}  // namespace bf::render::draw

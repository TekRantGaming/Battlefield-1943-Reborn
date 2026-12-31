#include "calls.h"

#include "backend.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <new>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "../../platform/core/thread_name.h"
#include "../sync/src/timeline.h"

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace bf::render::backend {
namespace {

void pause() {
#if defined(__SSE2__)
  _mm_pause();
#else
  std::this_thread::yield();
#endif
}

constexpr uint32_t whole(uint64_t bytes) { return uint32_t((bytes + 7) & ~uint64_t(7)); }

// The one that runs. The functions in the table have no other way to it.
std::atomic<CallThread*> g_thread{nullptr};

thread_local bool t_here = false;

using Play = void (*)(VkCommandBuffer, uint8_t*);
std::vector<Play>& plays() {
  static std::vector<Play>& made = *new std::vector<Play>{nullptr};  // 0 is a gap; the thread may outlive main
  return made;
}

// Copies lists behind each other.
struct Filler {
  uint8_t* at;
  template <class T>
  const T* put(const T* from, size_t count) {
    using Value = std::conditional_t<std::is_void_v<T>, uint8_t, T>;
    if (!from || !count) return nullptr;
    const size_t bytes = count * sizeof(Value);
    std::memcpy(at, from, bytes);
    const T* const to = reinterpret_cast<const Value*>(at);
    at += whole(bytes);
    return to;
  }
};
template <class T>
uint32_t bytes_of(const T* from, size_t count) {
  using Value = std::conditional_t<std::is_void_v<T>, uint8_t, T>;
  return from ? whole(count * sizeof(Value)) : 0;
}
// What hangs behind a structure is not known here: such a call is not written.
template <class T>
bool chained(const T* from, size_t count) {
  if constexpr (requires { from->pNext; }) {
    for (size_t i = 0; from && i < count; ++i) {
      if (from[i].pNext) return true;
    }
  }
  return false;
}

// An argument that points to a list: its place among the arguments behind the buffer, and that of the list's length.
template <int Pointer, int Length>
struct List {
  template <class Arguments>
  static size_t length(const Arguments& a) {
    return size_t(std::get<Length>(a));
  }
  static constexpr int pointer = Pointer, length_at = Length;
};
// The same with a fixed length.
template <int Pointer, size_t Length>
struct Fixed {
  template <class Arguments>
  static size_t length(const Arguments&) {
    return Length;
  }
  static constexpr int pointer = Pointer, length_at = -1;
};

// An argument that points to something, and is no handle.
template <class T>
constexpr bool points = false;
template <class T>
constexpr bool points<T*> = std::is_void_v<T> || requires { sizeof(T); };
// Whether each of those has its list.
template <int At, class... Lists>
constexpr bool has_list = (false || ... || (Lists::pointer == At));
template <class... Lists>
struct Listed {
  template <class... Arguments, size_t... At>
  static constexpr bool all(std::index_sequence<At...>) {
    return ((!points<Arguments> || has_list<int(At), Lists...>) && ...);
  }
};

template <auto Member, class... Lists>
struct Call;
template <class... Arguments, void(VKAPI_PTR* Functions::*Member)(VkCommandBuffer, Arguments...), class... Lists>
struct Call<Member, Lists...> {
  using Kept = std::tuple<Arguments...>;
  static_assert(std::is_trivially_destructible_v<Kept> && alignof(Kept) <= 8);
  static_assert(Listed<Lists...>::template all<Arguments...>(std::index_sequence_for<Arguments...>()),
                "an argument points to a list that nobody copies");
  static inline void(VKAPI_PTR* real)(VkCommandBuffer, Arguments...) = nullptr;
  static inline uint16_t number = 0;

  static void play(VkCommandBuffer cmd, uint8_t* at) {
    std::apply([cmd](Arguments... a) { real(cmd, a...); }, *std::launder(reinterpret_cast<const Kept*>(at)));
  }

  static void VKAPI_PTR call(VkCommandBuffer cmd, Arguments... arguments) {
    CallThread* const thread = g_thread.load(std::memory_order_acquire);
    const int buffer = thread ? thread->find(cmd) : -1;
    if (buffer < 0) return real(cmd, arguments...);
    Kept kept(arguments...);
    const uint32_t bytes =
        (whole(sizeof(Kept)) + ... + bytes_of(std::get<Lists::pointer>(kept), Lists::length(kept)));
    const bool odd = (false || ... || chained(std::get<Lists::pointer>(kept), Lists::length(kept)));
    uint8_t* const at = odd ? nullptr : thread->write(number, buffer, bytes);
    if (!at) {
      thread->finish();
      return real(cmd, arguments...);
    }
    Filler fill{at + whole(sizeof(Kept))};
    ((std::get<Lists::pointer>(kept) = fill.put(std::get<Lists::pointer>(kept), Lists::length(kept))), ...);
    new (at) Kept(kept);
    thread->wrote();
  }

  static void take(Functions& fn) {
    if (!(fn.*Member)) return;
    real = fn.*Member;
    if (!number) {
      number = uint16_t(plays().size());
      plays().push_back(play);
    }
    fn.*Member = call;
  }
  static void give_back(Functions& fn) {
    if (fn.*Member == call) fn.*Member = real;
  }
};

// Those whose one argument is a structure with lists of its own.
template <auto Member, class Info>
struct Whole;
template <class Info, class... More, void(VKAPI_PTR* Functions::*Member)(VkCommandBuffer, const Info*, More...)>
struct Whole<Member, Info> {
  using Kept = std::tuple<Info, More...>;
  static inline void(VKAPI_PTR* real)(VkCommandBuffer, const Info*, More...) = nullptr;
  static inline uint16_t number = 0;

  // Each kind's lists: how much they take, whether they can be copied, and the copy.
  static uint32_t bytes(const VkRenderPassBeginInfo& i) { return bytes_of(i.pClearValues, i.clearValueCount); }
  static bool odd(const VkRenderPassBeginInfo& i) { return i.pNext; }
  static void fill(VkRenderPassBeginInfo& i, Filler to) { i.pClearValues = to.put(i.pClearValues, i.clearValueCount); }

  static uint32_t bytes(const VkRenderingInfo& i) {
    return bytes_of(i.pColorAttachments, i.colorAttachmentCount) + bytes_of(i.pDepthAttachment, 1) +
           bytes_of(i.pStencilAttachment, 1);
  }
  static bool odd(const VkRenderingInfo& i) {
    return i.pNext || chained(i.pColorAttachments, i.colorAttachmentCount) || chained(i.pDepthAttachment, 1) ||
           chained(i.pStencilAttachment, 1);
  }
  static void fill(VkRenderingInfo& i, Filler to) {
    i.pColorAttachments = to.put(i.pColorAttachments, i.colorAttachmentCount);
    i.pDepthAttachment = to.put(i.pDepthAttachment, 1);
    i.pStencilAttachment = to.put(i.pStencilAttachment, 1);
  }

  static uint32_t bytes(const VkDependencyInfo& i) {
    return bytes_of(i.pMemoryBarriers, i.memoryBarrierCount) +
           bytes_of(i.pBufferMemoryBarriers, i.bufferMemoryBarrierCount) +
           bytes_of(i.pImageMemoryBarriers, i.imageMemoryBarrierCount);
  }
  static bool odd(const VkDependencyInfo& i) {
    return i.pNext || chained(i.pMemoryBarriers, i.memoryBarrierCount) ||
           chained(i.pBufferMemoryBarriers, i.bufferMemoryBarrierCount) ||
           chained(i.pImageMemoryBarriers, i.imageMemoryBarrierCount);
  }
  static void fill(VkDependencyInfo& i, Filler to) {
    i.pMemoryBarriers = to.put(i.pMemoryBarriers, i.memoryBarrierCount);
    i.pBufferMemoryBarriers = to.put(i.pBufferMemoryBarriers, i.bufferMemoryBarrierCount);
    i.pImageMemoryBarriers = to.put(i.pImageMemoryBarriers, i.imageMemoryBarrierCount);
  }

  static uint32_t bytes(const VkDebugUtilsLabelEXT& i) {
    return bytes_of(i.pLabelName, i.pLabelName ? std::strlen(i.pLabelName) + 1 : 0);
  }
  static bool odd(const VkDebugUtilsLabelEXT& i) { return i.pNext; }
  static void fill(VkDebugUtilsLabelEXT& i, Filler to) {
    i.pLabelName = to.put(i.pLabelName, i.pLabelName ? std::strlen(i.pLabelName) + 1 : 0);
  }

  static void play(VkCommandBuffer cmd, uint8_t* at) {
    std::apply([cmd](const Info& info, More... more) { real(cmd, &info, more...); },
               *std::launder(reinterpret_cast<const Kept*>(at)));
  }

  static void VKAPI_PTR call(VkCommandBuffer cmd, const Info* info, More... more) {
    CallThread* const thread = g_thread.load(std::memory_order_acquire);
    const int buffer = thread ? thread->find(cmd) : -1;
    if (buffer < 0) return real(cmd, info, more...);
    uint8_t* const at = odd(*info) ? nullptr : thread->write(number, buffer, whole(sizeof(Kept)) + bytes(*info));
    if (!at) {
      thread->finish();
      return real(cmd, info, more...);
    }
    Kept& kept = *new (at) Kept(*info, more...);
    fill(std::get<0>(kept), Filler{at + whole(sizeof(Kept))});
    thread->wrote();
  }

  static void take(Functions& fn) {
    if (!(fn.*Member)) return;
    real = fn.*Member;
    if (!number) {
      number = uint16_t(plays().size());
      plays().push_back(play);
    }
    fn.*Member = call;
  }
  static void give_back(Functions& fn) {
    if (fn.*Member == call) fn.*Member = real;
  }
};

// Every vkCmd* of functions.inc. test/calls_test.py counts them against it, and their lists against Vulkan's header.
#define BF_CALL(name, ...) Call<&Functions::name __VA_OPT__(, ) __VA_ARGS__>
#define BF_CALLS(X)                                                                                  \
  X(BF_CALL(vkCmdEndDebugUtilsLabelEXT))                                                             \
  X(BF_CALL(vkCmdExecuteCommands, List<1, 0>))                                                       \
  X(BF_CALL(vkCmdSetEvent))                                                                          \
  X(BF_CALL(vkCmdResetEvent))                                                                        \
  X(BF_CALL(vkCmdWaitEvents, List<1, 0>, List<5, 4>, List<7, 6>, List<9, 8>))                        \
  X(BF_CALL(vkCmdPipelineBarrier, List<4, 3>, List<6, 5>, List<8, 7>))                               \
  X(BF_CALL(vkCmdCopyBuffer, List<3, 2>))                                                            \
  X(BF_CALL(vkCmdCopyImage, List<5, 4>))                                                             \
  X(BF_CALL(vkCmdBlitImage, List<5, 4>))                                                             \
  X(BF_CALL(vkCmdCopyBufferToImage, List<4, 3>))                                                     \
  X(BF_CALL(vkCmdCopyImageToBuffer, List<4, 3>))                                                     \
  X(BF_CALL(vkCmdUpdateBuffer, List<3, 2>))                                                          \
  X(BF_CALL(vkCmdFillBuffer))                                                                        \
  X(BF_CALL(vkCmdClearColorImage, Fixed<2, 1>, List<4, 3>))                                          \
  X(BF_CALL(vkCmdClearDepthStencilImage, Fixed<2, 1>, List<4, 3>))                                   \
  X(BF_CALL(vkCmdClearAttachments, List<1, 0>, List<3, 2>))                                          \
  X(BF_CALL(vkCmdResolveImage, List<5, 4>))                                                          \
  X(BF_CALL(vkCmdNextSubpass))                                                                       \
  X(BF_CALL(vkCmdEndRenderPass))                                                                     \
  X(BF_CALL(vkCmdEndRendering))                                                                      \
  X(BF_CALL(vkCmdBindPipeline))                                                                      \
  X(BF_CALL(vkCmdBindDescriptorSets, List<4, 3>, List<6, 5>))                                        \
  X(BF_CALL(vkCmdBindVertexBuffers, List<2, 1>, List<3, 1>))                                         \
  X(BF_CALL(vkCmdBindIndexBuffer))                                                                   \
  X(BF_CALL(vkCmdPushConstants, List<4, 3>))                                                         \
  X(BF_CALL(vkCmdSetViewport, List<2, 1>))                                                           \
  X(BF_CALL(vkCmdSetScissor, List<2, 1>))                                                            \
  X(BF_CALL(vkCmdSetLineWidth))                                                                      \
  X(BF_CALL(vkCmdSetDepthBias))                                                                      \
  X(BF_CALL(vkCmdSetBlendConstants, Fixed<0, 4>))                                                    \
  X(BF_CALL(vkCmdSetDepthBounds))                                                                    \
  X(BF_CALL(vkCmdSetStencilCompareMask))                                                             \
  X(BF_CALL(vkCmdSetStencilWriteMask))                                                               \
  X(BF_CALL(vkCmdSetStencilReference))                                                               \
  X(BF_CALL(vkCmdDraw))                                                                              \
  X(BF_CALL(vkCmdDrawIndexed))                                                                       \
  X(BF_CALL(vkCmdDrawIndirect))                                                                      \
  X(BF_CALL(vkCmdDrawIndexedIndirect))                                                               \
  X(BF_CALL(vkCmdDispatch))                                                                          \
  X(BF_CALL(vkCmdDispatchBase))                                                                      \
  X(BF_CALL(vkCmdDispatchIndirect))                                                                  \
  X(BF_CALL(vkCmdBeginQuery))                                                                        \
  X(BF_CALL(vkCmdEndQuery))                                                                          \
  X(BF_CALL(vkCmdResetQueryPool))                                                                    \
  X(BF_CALL(vkCmdWriteTimestamp))                                                                    \
  X(BF_CALL(vkCmdCopyQueryPoolResults))                                                              \
  X(Whole<&Functions::vkCmdBeginDebugUtilsLabelEXT, VkDebugUtilsLabelEXT>)                           \
  X(Whole<&Functions::vkCmdBeginRenderPass, VkRenderPassBeginInfo>)                                  \
  X(Whole<&Functions::vkCmdBeginRendering, VkRenderingInfo>)                                         \
  X(Whole<&Functions::vkCmdPipelineBarrier2, VkDependencyInfo>)

void take_calls(Functions& fn) {
#define BF_TAKE(...) __VA_ARGS__::take(fn);
  BF_CALLS(BF_TAKE)
#undef BF_TAKE
}

void give_calls_back(Functions& fn) {
#define BF_GIVE(...) __VA_ARGS__::give_back(fn);
  BF_CALLS(BF_GIVE)
#undef BF_GIVE
}

// The thread's own kinds.
struct Begin {
  static inline Device* device = nullptr;
  static inline uint16_t begin = 0, end = 0, run = 0;

  // The buffer itself comes with the call, since the one before it may have had its place.
  struct Kept {
    VkCommandBuffer buffer;
    bool reset;
  };
  static void play_begin(VkCommandBuffer, uint8_t* at) {
    const Kept& kept = *std::launder(reinterpret_cast<const Kept*>(at));
    const Functions& fn = device->fn;
    if (kept.reset) fn.vkResetCommandBuffer(kept.buffer, 0);
    VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    // Without memory for this the driver has none for anything, and what follows is already on its way.
    if (device->note(fn.vkBeginCommandBuffer(kept.buffer, &info), "vkBeginCommandBuffer") != VK_SUCCESS)
      device->mark_lost("vkBeginCommandBuffer");
  }
  static void play_end(VkCommandBuffer cmd, uint8_t*) {
    if (device->note(device->fn.vkEndCommandBuffer(cmd), "vkEndCommandBuffer") != VK_SUCCESS)
      device->mark_lost("vkEndCommandBuffer");
  }
  static void play_run(VkCommandBuffer, uint8_t* at) {
    const std::unique_ptr<std::function<void()>> what(
        *std::launder(reinterpret_cast<std::function<void()>* const*>(at)));
    (*what)();
  }
  static void number_them() {
    if (begin) return;
    for (const auto& [number, play] : {std::pair{&begin, &play_begin}, {&end, &play_end}, {&run, &play_run}}) {
      *number = uint16_t(plays().size());
      plays().push_back(play);
    }
  }
};

// No open buffer: vkCmd* gets no null.
const VkCommandBuffer kNone = reinterpret_cast<VkCommandBuffer>(uintptr_t(1));

}  // namespace

bool CallThread::start(Device& device, bool above_normal, uint32_t spins) {
  stop();
  if (!device.handle || !device.graphics.timeline) return false;
  CallThread* none = nullptr;
  if (!g_thread.compare_exchange_strong(none, this)) return false;
  memory_ = std::make_unique<uint8_t[]>(kRing + 64);
  ring_ = memory_.get() + (64 - (reinterpret_cast<uintptr_t>(memory_.get()) & 63));
  for (auto& open : open_) open.store(kNone);
  std::fill(std::begin(buffers_), std::end(buffers_), VkCommandBuffer(VK_NULL_HANDLE));
  written_ = told_ = seen_ = read_ = 0;
  calls_ = rooms_ = finishes_ = wakes_ = 0;
  published_ = submitted_ = played_ = 0;
  slept_ = busy_ns_ = 0;
  signal_ = played_signal_ = 0;
  waiting_ = 0;
  sleeping_ = stop_ = resting_ = false;
  spins_ = spins;
  device_ = &device;
  Begin::device = &device;
  Begin::number_them();
  take_calls(device.fn);
  try {
    thread_ = std::thread([this, above_normal] { work(above_normal); });
  } catch (const std::system_error&) {
    give_calls_back(device.fn);
    device_ = nullptr;
    memory_.reset();
    g_thread.store(nullptr);
    return false;
  }
  return true;
}

void CallThread::stop() {
  if (!running()) return;
  publish();
  stop_.store(true);
  signal_.fetch_add(1);
  signal_.notify_one();
  thread_.join();
  give_back();
  g_thread.store(nullptr);
  device_ = nullptr;
  memory_.reset();
}

void CallThread::give_back() {
  for (Queue* queue : {&device_->graphics, &device_->transfer, &device_->presenter}) queue->calls_ = nullptr;
  if (!resting_) give_calls_back(device_->fn);
}

void CallThread::rest(bool on) {
  if (!running() || on == resting_) return;
  if (on) {
    finish();
    give_back();
  } else {
    take_calls(device_->fn);
  }
  resting_ = on;
}

uint8_t* CallThread::write(uint16_t call, int buffer, uint32_t bytes) {
  const uint64_t size = sizeof(Head) + whole(bytes);
  if (size > kRing / 4) return nullptr;
  const uint64_t at = written_ & (kRing - 1);
  const uint64_t gap = at + size > kRing ? kRing - at : 0;
  const uint64_t end = written_ + gap + size;
  if (end - seen_ > kRing) {
    seen_ = played_.load(std::memory_order_acquire);
    if (end - seen_ > kRing) {
      ++rooms_;
      publish();
      wait_played(end - kRing);
      seen_ = played_.load(std::memory_order_acquire);
    }
  }
  if (gap) new (ring_ + at) Head{uint32_t(gap), 0, 0};
  Head* const head = new (ring_ + (gap ? 0 : at)) Head{uint32_t(size), call, uint16_t(buffer)};
  written_ = end;
  ++calls_;
  return reinterpret_cast<uint8_t*>(head + 1);
}

bool CallThread::begin(VkCommandBuffer buffer, bool reset) {
  const int at = find(kNone);
  if (at < 0) return false;
  open_[at].store(buffer, std::memory_order_relaxed);
  new (write(Begin::begin, at, sizeof(Begin::Kept))) Begin::Kept{buffer, reset};
  wrote();
  return true;
}

void CallThread::end(VkCommandBuffer buffer) {
  const int at = find(buffer);
  if (at < 0) return;
  open_[at].store(kNone, std::memory_order_relaxed);
  write(Begin::end, at, 0);
  wrote();
}

void CallThread::run(std::function<void()> what) {
  using What = std::function<void()>;
  auto* const kept = new What(std::move(what));
  new (write(Begin::run, 0, sizeof(kept))) What*(kept);
  wrote();
}

void CallThread::publish() {
  if (told_ == written_) return;
  told_ = written_;
  published_.store(written_);  // before the look whether it sleeps, as the thread does the two the other way round
  if (sleeping_.load()) {
    ++wakes_;
    signal_.fetch_add(1);
    signal_.notify_one();
  }
}

void CallThread::finish() {
  if (!running()) return;
  ++finishes_;
  publish();
  wait_played(written_);
}

void CallThread::forget() {
  finish();
  for (auto& open : open_) open.store(kNone, std::memory_order_relaxed);
}

void CallThread::submitted() {
  publish();
  submitted_.store(written_, std::memory_order_release);
}

void CallThread::given() {
  if (running()) wait_played(submitted_.load(std::memory_order_acquire));
}

void CallThread::wait_played(uint64_t place) {
  for (uint32_t i = 0; i < 500; ++i) {
    if (played_.load(std::memory_order_acquire) >= place) return;
    pause();
  }
  waiting_.fetch_add(1);
  for (;;) {
    const uint32_t seen = played_signal_.load();
    if (played_.load() >= place) break;
    played_signal_.wait(seen);
  }
  waiting_.fetch_sub(1);
}

bool CallThread::here() { return t_here; }

CallThread::Stats CallThread::stats() const {
  return {calls_, written_, rooms_, finishes_, slept_.load(), wakes_, double(busy_ns_.load()) / 1e6};
}

void CallThread::play(uint64_t to) {
  using Clock = std::chrono::steady_clock;
  const bool timed = timed_.load(std::memory_order_relaxed);
  const Clock::time_point begun = timed ? Clock::now() : Clock::time_point();
  const bf::sync::TimelineSpan told_test{bf::sync::Moment::kCalls};
  const auto tell = [this] {
    played_.store(read_);  // before the look whether somebody waits
    if (waiting_.load()) {
      played_signal_.fetch_add(1);
      played_signal_.notify_all();
    }
  };
  const Play* const play = plays().data();
  uint64_t told = read_;
  while (read_ != to) {
    uint8_t* const at = ring_ + (read_ & (kRing - 1));
    const Head& head = *std::launder(reinterpret_cast<const Head*>(at));
    const uint32_t bytes = head.bytes;
    if (head.call) {
      uint8_t* const arguments = at + sizeof(Head);
      if (head.call == Begin::run) {
        play[head.call](VK_NULL_HANDLE, arguments);
      } else {
        if (head.call == Begin::begin)
          buffers_[head.buffer] = std::launder(reinterpret_cast<const Begin::Kept*>(arguments))->buffer;
        // Once the device is lost every point has passed, and what the calls name may be gone.
        if (!device_->lost()) play[head.call](buffers_[head.buffer], arguments);
      }
    }
    read_ += bytes;
    if (read_ - told >= kPart / 2 || head.call == Begin::run) {
      tell();
      told = read_;
    }
  }
  tell();
  if (timed) {
    busy_ns_.fetch_add(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - begun).count()),
                       std::memory_order_relaxed);
  }
}

void CallThread::work(bool above_normal) {
  name_this_thread("BF Calls");
  t_here = true;
#if defined(_WIN32)
  if (above_normal) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#else
  (void)above_normal;
#endif
  for (;;) {
    const uint64_t to = published_.load(std::memory_order_acquire);
    if (to != read_) {
      play(to);
      continue;
    }
    if (stop_.load()) {
      if (published_.load() == read_) return;
      continue;
    }
    bool more = false;
    for (uint32_t i = 0, spins = spins_.load(std::memory_order_relaxed); i < spins && !more; ++i) {
      pause();
      more = published_.load(std::memory_order_relaxed) != read_ || stop_.load(std::memory_order_relaxed);
    }
    if (more) continue;
    slept_.fetch_add(1, std::memory_order_relaxed);
    const uint32_t seen = signal_.load();
    sleeping_.store(true);
    if (published_.load() == read_ && !stop_.load()) signal_.wait(seen);
    sleeping_.store(false);
  }
}

}  // namespace bf::render::backend

// The thread that makes the driver's calls (../calls.h): every vkCmd* reaches the driver through it with the arguments and in
// the order in which it was called. No graphics card is needed: the driver's functions are ours here, and note what they are
// given. calls_test.py builds it, and holds the lists of ../calls.cpp against Vulkan's own header.
#include "../calls.cpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>

namespace bf::render::backend {
namespace {

using Rng = std::mt19937_64;
int g_checks = 0, g_failures = 0;
void check(bool good, const char* what) {
  ++g_checks;
  if (good) return;
  if (++g_failures <= 20) std::printf("FAILED: %s\n", what);
}

// What the driver was given, by one thread at a time. What a buffer of another pool was given lies apart: it comes in no order
// with the rest.
struct Given {
  std::vector<uint8_t> bytes, other;
  std::map<uint32_t, uint64_t> calls;  // of each kind
};
Given* g_given = nullptr;
std::vector<uint8_t>* g_into = nullptr;
const VkCommandBuffer kOther = reinterpret_cast<VkCommandBuffer>(uintptr_t(0x7770));
// While it is set the driver stands, as one that waits for a lock.
std::atomic<bool> g_stands{false};

void note(const void* from, size_t bytes) {
  const auto* const at = static_cast<const uint8_t*>(from);
  if (bytes) g_into->insert(g_into->end(), at, at + bytes);
}
template <class T>
void note_value(const T& value) {
  note(&value, sizeof(value));
}
void note_call(uint32_t kind, VkCommandBuffer cmd) {
  g_into = cmd == kOther ? &g_given->other : &g_given->bytes;
  ++g_given->calls[kind];
  while (g_stands.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  note_value(kind);
  note_value(cmd);
}

template <class T>
T any(Rng& rng) {
  std::remove_cv_t<T> value;
  uint8_t bytes[sizeof(value)];
  for (uint8_t& b : bytes) b = uint8_t(rng());
  std::memcpy(&value, bytes, sizeof(value));
  if constexpr (requires { value.pNext; }) value.pNext = nullptr;
  return value;
}

// Some are too long for the ring.
template <class T>
size_t any_length(Rng& rng) {
  using Value = std::conditional_t<std::is_void_v<T>, uint8_t, T>;
  const uint64_t kind = rng() % 4000;
  if (kind == 0) return size_t(1200000 / sizeof(Value) + rng() % 5);
  if (kind < 40) return size_t(rng() % (40000 / sizeof(Value)));
  return size_t(rng() % 6);
}

// Lists live until the call returns, and hold nothing of theirs afterwards.
struct Lists {
  std::vector<std::vector<uint64_t>> kept;
  template <class T>
  const T* make(Rng& rng, size_t count) {
    using Value = std::remove_cv_t<std::conditional_t<std::is_void_v<T>, uint8_t, T>>;
    std::vector<uint64_t>& list = kept.emplace_back((count * sizeof(Value) + 7) / 8 + 1);
    auto* const values = reinterpret_cast<uint8_t*>(list.data());
    for (size_t i = 0; i < count; ++i) {
      const Value value = any<Value>(rng);
      std::memcpy(values + i * sizeof(Value), &value, sizeof(Value));
    }
    return reinterpret_cast<const T*>(list.data());
  }
  ~Lists() {
    for (auto& list : kept) std::fill(list.begin(), list.end(), 0xDDDDDDDDDDDDDDDDull);
  }
};

template <class T>
void note_list(const T* from, size_t count) {
  using Value = std::conditional_t<std::is_void_v<T>, uint8_t, T>;
  const uint64_t length = from ? count : 0;
  note_value(length);
  note(from, size_t(length) * sizeof(Value));
}

uint32_t g_kinds = 0;

template <class C>
struct Fake;
template <class... Arguments, void(VKAPI_PTR* Functions::*Member)(VkCommandBuffer, Arguments...), class... Of>
struct Fake<Call<Member, Of...>> {
  using All = std::tuple<Arguments...>;
  static inline uint32_t kind = 0;

  template <size_t At>
  static void note_one(const All& all) {
    using T = std::tuple_element_t<At, All>;
    if constexpr (((Of::pointer == int(At)) || ...)) {
      ((Of::pointer == int(At) ? note_list(std::get<Of::pointer>(all), Of::length(all)) : void()), ...);
    } else {
      note_value<T>(std::get<At>(all));
    }
  }
  static void VKAPI_PTR driver(VkCommandBuffer cmd, Arguments... arguments) {
    note_call(kind, cmd);
    const All all(arguments...);
    [&]<size_t... At>(std::index_sequence<At...>) { (note_one<At>(all), ...); }(std::index_sequence_for<Arguments...>());
  }

  template <class L>
  static void lengthen(Rng& rng, All& all) {
    if constexpr (L::length_at >= 0) {
      using T = std::remove_pointer_t<std::tuple_element_t<size_t(L::pointer), All>>;
      auto& length = std::get<size_t(L::length_at)>(all);
      length = std::remove_reference_t<decltype(length)>(any_length<T>(rng));
    }
  }
  template <class L>
  static void fill(Rng& rng, All& all, Lists& lists) {
    using T = std::remove_const_t<std::remove_pointer_t<std::tuple_element_t<size_t(L::pointer), All>>>;
    std::get<size_t(L::pointer)>(all) = rng() % 50 ? lists.make<T>(rng, L::length(all)) : nullptr;
  }
  static void ask(Rng& rng, VkCommandBuffer cmd, const Functions& fn) {
    All all{any<Arguments>(rng)...};
    Lists lists;
    (lengthen<Of>(rng, all), ...);
    (fill<Of>(rng, all, lists), ...);
    std::apply([&](Arguments... arguments) { (fn.*Member)(cmd, arguments...); }, all);
  }
  static void put(Functions& fn) {
    kind = ++g_kinds;
    fn.*Member = driver;
  }
};

// Those with a structure of lists. Its own pointers are other ones behind the thread, so they are noted as none.
void note_info(VkRenderPassBeginInfo i) {
  note_list(i.pClearValues, i.clearValueCount);
  i.pClearValues = nullptr;
  note_value(i);
}
void note_info(VkRenderingInfo i) {
  note_list(i.pColorAttachments, i.colorAttachmentCount);
  note_list(i.pDepthAttachment, 1);
  note_list(i.pStencilAttachment, 1);
  i.pColorAttachments = i.pDepthAttachment = i.pStencilAttachment = nullptr;
  note_value(i);
}
void note_info(VkDependencyInfo i) {
  note_list(i.pMemoryBarriers, i.memoryBarrierCount);
  note_list(i.pBufferMemoryBarriers, i.bufferMemoryBarrierCount);
  note_list(i.pImageMemoryBarriers, i.imageMemoryBarrierCount);
  i.pMemoryBarriers = nullptr;
  i.pBufferMemoryBarriers = nullptr;
  i.pImageMemoryBarriers = nullptr;
  note_value(i);
}
void note_info(VkDebugUtilsLabelEXT i) {
  note_list(i.pLabelName, i.pLabelName ? std::strlen(i.pLabelName) + 1 : 0);
  i.pLabelName = nullptr;
  note_value(i);
}
void make_info(Rng& rng, VkRenderPassBeginInfo& i, Lists& lists) {
  i.clearValueCount = uint32_t(any_length<VkClearValue>(rng));
  i.pClearValues = lists.make<VkClearValue>(rng, i.clearValueCount);
}
void make_info(Rng& rng, VkRenderingInfo& i, Lists& lists) {
  i.colorAttachmentCount = uint32_t(rng() % 9);
  i.pColorAttachments = lists.make<VkRenderingAttachmentInfo>(rng, i.colorAttachmentCount);
  i.pDepthAttachment = rng() & 1 ? lists.make<VkRenderingAttachmentInfo>(rng, 1) : nullptr;
  i.pStencilAttachment = rng() & 1 ? lists.make<VkRenderingAttachmentInfo>(rng, 1) : nullptr;
}
void make_info(Rng& rng, VkDependencyInfo& i, Lists& lists) {
  i.memoryBarrierCount = uint32_t(any_length<VkMemoryBarrier2>(rng));
  i.pMemoryBarriers = lists.make<VkMemoryBarrier2>(rng, i.memoryBarrierCount);
  i.bufferMemoryBarrierCount = uint32_t(any_length<VkBufferMemoryBarrier2>(rng));
  i.pBufferMemoryBarriers = lists.make<VkBufferMemoryBarrier2>(rng, i.bufferMemoryBarrierCount);
  i.imageMemoryBarrierCount = uint32_t(any_length<VkImageMemoryBarrier2>(rng));
  i.pImageMemoryBarriers = lists.make<VkImageMemoryBarrier2>(rng, i.imageMemoryBarrierCount);
}
void make_info(Rng& rng, VkDebugUtilsLabelEXT& i, Lists& lists) {
  const size_t length = 1 + rng() % 40;
  auto* const name = const_cast<char*>(lists.make<char>(rng, length));
  for (size_t at = 0; at < length; ++at) name[at] = at + 1 == length ? '\0' : char('a' + rng() % 26);
  i.pLabelName = rng() % 20 ? name : nullptr;
}

template <class Info, class... More, void(VKAPI_PTR* Functions::*Member)(VkCommandBuffer, const Info*, More...)>
struct Fake<Whole<Member, Info>> {
  static inline uint32_t kind = 0;
  static void VKAPI_PTR driver(VkCommandBuffer cmd, const Info* info, More... more) {
    note_call(kind, cmd);
    note_info(*info);
    (note_value(more), ...);
  }
  static void ask(Rng& rng, VkCommandBuffer cmd, const Functions& fn) {
    Info info = any<Info>(rng);
    Lists lists;
    make_info(rng, info, lists);
    const std::tuple<More...> more{any<More>(rng)...};
    std::apply([&](More... m) { (fn.*Member)(cmd, &info, m...); }, more);
    std::memset(static_cast<void*>(&info), 0xDD, sizeof(info));
  }
  static void put(Functions& fn) {
    kind = ++g_kinds;
    fn.*Member = driver;
  }
};

using Ask = void (*)(Rng&, VkCommandBuffer, const Functions&);
std::vector<Ask> g_asks;

VkResult VKAPI_PTR fake_begin(VkCommandBuffer cmd, const VkCommandBufferBeginInfo* info) {
  note_call(1000, cmd);
  note_value(info->flags);
  return VK_SUCCESS;
}
VkResult VKAPI_PTR fake_end(VkCommandBuffer cmd) {
  note_call(1001, cmd);
  return VK_SUCCESS;
}
VkResult VKAPI_PTR fake_reset(VkCommandBuffer cmd, VkCommandBufferResetFlags flags) {
  note_call(1002, cmd);
  note_value(flags);
  return VK_SUCCESS;
}

struct Card {
  Device device;
  Card() {
    device.handle = reinterpret_cast<VkDevice>(uintptr_t(1));
    device.graphics.timeline = true;
    g_kinds = 0;
    g_asks.clear();
#define BF_FAKE(...)                         \
  Fake<__VA_ARGS__>::put(device.fn);         \
  g_asks.push_back(Fake<__VA_ARGS__>::ask);
    BF_CALLS(BF_FAKE)
#undef BF_FAKE
    device.fn.vkBeginCommandBuffer = fake_begin;
    device.fn.vkEndCommandBuffer = fake_end;
    device.fn.vkResetCommandBuffer = fake_reset;
  }
  ~Card() { device.handle = VK_NULL_HANDLE; }
};

// The same calls each time that the seed is the same. Without a thread they go to the driver as they come.
void record(Device& device, CallThread* thread, uint64_t seed, uint32_t count) {
  Rng rng(seed);
  std::vector<VkCommandBuffer> open;
  uint64_t next = 0x1000;
  const auto begin = [&] {
    const VkCommandBuffer buffer = reinterpret_cast<VkCommandBuffer>(uintptr_t(next += 0x10));
    const bool reset = rng() & 1;
    if (thread) {
      check(thread->begin(buffer, reset), "begin");
    } else {
      if (reset) device.fn.vkResetCommandBuffer(buffer, 0);
      VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
      info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
      device.fn.vkBeginCommandBuffer(buffer, &info);
    }
    open.push_back(buffer);
  };
  const auto end = [&](size_t which) {
    if (thread) {
      thread->end(open[which]);
    } else {
      device.fn.vkEndCommandBuffer(open[which]);
    }
    open.erase(open.begin() + ptrdiff_t(which));
  };
  begin();
  for (uint32_t i = 0; i < count; ++i) {
    const uint64_t what = rng() % 1000;
    if (what < 4 && open.size() < 5) begin();
    if (what >= 4 && what < 8) {
      end(size_t(rng() % open.size()));
      if (open.empty()) begin();
    }
    if (what == 8) {
      const uint64_t word = rng();
      const auto say = [word] {
        g_into = &g_given->bytes;
        note_value(word);
      };
      if (thread) {
        thread->run(say);
        if (word & 1) thread->submitted();
      } else {
        say();
      }
    }
    const uint64_t pause = rng() % 3000;
    if (thread && pause == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (thread && pause == 1) thread->finish();
    if (thread && pause == 2) thread->publish();
    const uint64_t kind = rng();
    // Those of another pool go beside the ring, at once. The thread stands still meanwhile only for this test: the notes
    // have one writer.
    const bool other = rng() % 500 == 0;
    if (other && thread) thread->finish();
    g_asks[size_t(kind % g_asks.size())](rng, other ? kOther : open[size_t(rng() % open.size())], device.fn);
  }
  while (!open.empty()) end(0);
}

void test_same(uint64_t seed, uint32_t count, uint32_t spins) {
  Card card;
  Given plain, through;
  g_given = &plain;
  record(card.device, nullptr, seed, count);
  g_given = &through;
  CallThread thread;
  check(thread.start(card.device, false, spins), "start");
  CallThread second;
  check(!second.start(card.device), "one thread at a time");
  record(card.device, &thread, seed, count);
  thread.finish();
  const CallThread::Stats stats = thread.stats();
  thread.stop();
  check(!thread.running(), "stop");
  check(plain.bytes == through.bytes, "the driver was given the same");
  check(plain.other == through.other, "the driver was given the same for another pool's buffer");
  check(plain.calls == through.calls, "as many calls of each kind");
  check(count < 5000 || plain.calls.size() == g_asks.size() + 3, "every kind came");
  std::printf("seed %llu, %u calls, %u spins: %.1f MB, %llu calls in the ring, %llu times full, %llu sleeps, %llu wakes\n",
              (unsigned long long)seed, count, spins, double(plain.bytes.size()) / 1e6, (unsigned long long)stats.calls,
              (unsigned long long)stats.rooms, (unsigned long long)stats.slept, (unsigned long long)stats.wakes);
  // The table is as it was.
  g_given = &plain;
  plain = Given();
  Rng rng(seed);
  for (const Ask ask : g_asks) ask(rng, kOther, card.device.fn);
  check(plain.calls.size() == g_asks.size(), "the table has its functions back");
}

// A driver that stands lets the ring fill up. The writer then waits for room, and nothing is lost or written over.
void test_full(uint64_t seed, uint32_t rounds, uint32_t spins) {
  Card card;
  Given plain, through;
  const VkCommandBuffer buffer = reinterpret_cast<VkCommandBuffer>(uintptr_t(0x40));
  std::vector<uint64_t> data(1u << 18);  // 2 MB
  Rng fill(seed);
  for (uint64_t& word : data) word = fill();
  uint64_t full = 0;
  for (Given* const given : {&plain, &through}) {
    Rng rng(seed);
    g_given = given;
    CallThread thread;
    if (given == &through) check(thread.start(card.device, false, spins), "start");
    for (uint32_t round = 0; round < rounds; ++round) {
      if (thread.running()) {
        thread.begin(buffer, false);
      } else {
        fake_begin(buffer, std::array{VkCommandBufferBeginInfo{.flags = 1}}.data());
      }
      std::thread later;
      const uint64_t before = thread.stats().rooms;
      if (thread.running()) {
        g_stands.store(true);
        later = std::thread([wait = 2 + round % 7] {
          std::this_thread::sleep_for(std::chrono::milliseconds(wait * 10));
          g_stands.store(false);
        });
      }
      // Up to a fourth of the ring goes into it.
      for (uint64_t written = 0; written < 10000000;) {
        const VkDeviceSize bytes = (rng() % 4 ? rng() % 2000 : rng() % 1040000) & ~uint64_t(3);
        card.device.fn.vkCmdUpdateBuffer(buffer, VkBuffer(uintptr_t(0x99)), written, bytes, data.data() + rng() % (1u << 17));
        written += bytes;
      }
      if (thread.running()) {
        thread.end(buffer);
      } else {
        fake_end(buffer);
      }
      if (later.joinable()) later.join();
      if (thread.running()) full += thread.stats().rooms != before;
    }
    thread.finish();
    thread.stop();
  }
  check(plain.bytes == through.bytes, "the driver was given the same through a full ring");
  check(full == rounds, "the ring was full in every round");
  std::printf("a driver that stands, %u spins: %u rounds, %.1f MB, the ring was full in %llu\n", spins, rounds,
              double(plain.bytes.size()) / 1e6, (unsigned long long)full);
}

// Who waits for `given` finds every submit made that was marked before.
void test_given(uint64_t seed, uint32_t rounds, uint32_t spins) {
  Card card;
  Given kept;
  g_given = &kept;
  CallThread thread;
  check(thread.start(card.device, false, spins), "start");
  std::atomic<uint64_t> marked{0}, made{0};
  std::atomic<bool> over{false};
  uint64_t early[3] = {};
  std::vector<std::thread> others;
  for (uint64_t& mine : early) {
    others.emplace_back([&] {
      while (!over.load()) {
        const uint64_t wanted = marked.load();
        thread.given();
        if (made.load() < wanted) ++mine;
      }
    });
  }
  Rng rng(seed);
  const VkCommandBuffer buffer = reinterpret_cast<VkCommandBuffer>(uintptr_t(0x40));
  for (uint64_t i = 1; i <= rounds; ++i) {
    thread.begin(buffer, true);
    for (uint64_t c = rng() % 200; c; --c) card.device.fn.vkCmdDraw(buffer, uint32_t(c), 1, 0, 0);
    thread.end(buffer);
    thread.run([&made, i] { made.store(i); });
    thread.submitted();
    marked.store(i);
    if (rng() % 100 == 0) std::this_thread::sleep_for(std::chrono::microseconds(rng() % 300));
  }
  thread.finish();
  check(made.load() == rounds, "every submit was made when the writer waited for all");
  over.store(true);
  for (std::thread& other : others) other.join();
  thread.stop();
  check(early[0] + early[1] + early[2] == 0, "given returned before a marked submit was made");
}

// A pool that goes stops its open buffers, and a lost device gets no calls any more.
// It rests and works by turns: the driver is given the same, at once while it rests, and nothing is left behind.
void test_rest(uint64_t seed, uint32_t rounds, uint32_t count) {
  Card card;
  Given plain, through;
  g_given = &plain;
  for (uint32_t i = 0; i < rounds; ++i) record(card.device, nullptr, seed + i, count);
  g_given = &through;
  CallThread thread;
  thread.rest(true);
  check(!thread.resting(), "no thread, no rest");
  check(thread.start(card.device), "start");
  double ms = 0.0;
  const auto change = [&](bool on) {
    const auto begun = std::chrono::steady_clock::now();
    thread.rest(on);
    ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count();
  };
  uint64_t written = 0;
  for (uint32_t i = 0; i < rounds; ++i) {
    change(i % 3 == 1);
    check(thread.running() && thread.resting() == (i % 3 == 1), "it rests as it was told");
    if (thread.resting()) {
      written = thread.stats().calls;
      record(card.device, nullptr, seed + i, count);
      check(thread.stats().calls == written, "nothing goes through a thread that rests");
      thread.given();  // it has nothing to wait for
    } else {
      record(card.device, &thread, seed + i, count);
      thread.submitted();
    }
  }
  change(true);
  check(plain.bytes == through.bytes && plain.other == through.other && plain.calls == through.calls,
        "the driver was given the same by a thread that rests now and then");
  thread.stop();  // in its rest
  check(!thread.running(), "stop in a rest");
  check(thread.start(card.device) && !thread.resting(), "a new start works");
  thread.stop();
  std::printf("rests: %u changes, %.1f us each, what was left of the calls with them\n", rounds + 1, ms * 1000.0 / (rounds + 1));
}

void test_ends() {
  Card card;
  Given kept;
  g_given = &kept;
  CallThread thread;
  check(thread.start(card.device), "start");
  const VkCommandBuffer buffer = reinterpret_cast<VkCommandBuffer>(uintptr_t(0x40));
  for (int i = 0; i < 8; ++i)
    check(thread.begin(reinterpret_cast<VkCommandBuffer>(uintptr_t(0x100 + i * 16)), false), "eight buffers");
  check(!thread.begin(buffer, false), "a ninth buffer");
  thread.forget();
  for (int i = 0; i < 8; ++i)
    check(thread.find(reinterpret_cast<VkCommandBuffer>(uintptr_t(0x100 + i * 16))) < 0, "forgotten");
  check(thread.begin(buffer, false), "begin after forget");
  card.device.fn.vkCmdDraw(buffer, 1, 1, 0, 0);
  thread.finish();
  const uint64_t before = kept.calls[Fake<Call<&Functions::vkCmdDraw>>::kind];
  card.device.mark_lost("the test");
  card.device.fn.vkCmdDraw(buffer, 1, 1, 0, 0);
  bool ran = false;
  thread.run([&ran] { ran = true; });
  thread.finish();
  check(ran, "what else is written runs on a lost device");
  check(before == 1 && kept.calls[Fake<Call<&Functions::vkCmdDraw>>::kind] == 1, "a lost device gets no draw");
  thread.stop();
  card.device.graphics.timeline = false;
  check(!thread.start(card.device), "no thread without timeline semaphores");
}

}  // namespace
}  // namespace bf::render::backend

int main(int argc, char** argv) {
  using namespace bf::render::backend;
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const uint32_t rounds = argc > 1 ? uint32_t(std::atoi(argv[1])) : 200000;
  for (uint64_t seed = 1; seed <= 3; ++seed) test_same(seed, rounds, seed == 2 ? 0 : 2000);
  for (uint64_t seed = 1; seed <= 200; ++seed) test_same(1000 + seed, 60, seed & 1 ? 0 : 200);
  test_full(1, 12, 2000);
  test_full(2, 12, 0);
  test_given(1, rounds / 20, 2000);
  test_given(2, rounds / 20, 0);
  test_rest(5, 90, 400);
  test_rest(99, 300, 5);
  test_ends();
  std::printf("calls_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}

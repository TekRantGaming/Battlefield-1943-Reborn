// NativeXRenderer - the recorder: the immediate context's calls of the draw path, made on a thread of their own in the
// order they were recorded (internal).

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <new>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "Buffer.h"
#include "DeviceContext.h"

namespace native_x_renderer {

class Recorder {
 public:
  ~Recorder() { Stop(); }
  void Initialize(Diligent::IDeviceContext* context);
  void Start();
  void Stop();
  bool threaded() const { return thread_.joinable(); }

  // The context for direct use: what was recorded is done first.
  Diligent::IDeviceContext* context() {
    if (threaded() && std::this_thread::get_id() != thread_id_) Drain();
    direct_uses_.fetch_add(1, std::memory_order_relaxed);
    return context_;
  }
  // How many times context() was taken, or a recorded call submits the context (NoteSubmit): a pass that used the
  // context directly may have set a pipeline and committed its own resources since, and a submit starts a command
  // buffer with no descriptor set bound (DrawPath: a draw's binding set committed again then; D82, D111).
  uint64_t direct_uses() const { return direct_uses_.load(std::memory_order_relaxed); }
  // A call recorded now submits the context when it runs (DiligentCore's BindSparseResourceMemory flushes it).
  void NoteSubmit() { direct_uses_.fetch_add(1, std::memory_order_relaxed); }

  // Until EndInline, calls are made at once, on the calling thread, after what was recorded before.
  void BeginInline() {
    Drain();
    inline_ = true;
  }
  void EndInline() { inline_ = false; }

  // `f(context)`, after what was recorded before it. Its captures are destroyed after it ran.
  template <typename F>
  void Do(F&& f) {
    if (inline_ || !threaded()) {
      f(context_);
      if (!threaded()) Consume();
      return;
    }
    using T = std::decay_t<F>;
    static_assert(alignof(T) <= kAlign);
    new (Allocate(sizeof(T), [](void* p, Diligent::IDeviceContext* c) {
      T* t = static_cast<T*>(p);
      (*t)(c);
      t->~T();
    })) T(std::forward<F>(f));
  }
  // Memory for the data of the calls recorded next.
  uint8_t* Bytes(size_t size) { return static_cast<uint8_t*>(Allocate(size, nullptr)); }
  void UpdateBuffer(Diligent::IBuffer* buffer, uint64_t offset, uint64_t size, const void* data);

  // D229: the race check's view (NXR_RACE_CHECK, device.cpp): the thread has run all it was handed and runs nothing
  // now; the caller is the thread; the context without draining (the check's self-test only).
  bool Idle() const {
    return !running_.load(std::memory_order_acquire) &&
           executed_.load(std::memory_order_acquire) >= published_.load(std::memory_order_acquire);
  }
  bool OnThread() const { return threaded() && std::this_thread::get_id() == thread_id_; }
  Diligent::IDeviceContext* raw_context() { return context_; }

  // Hands what was recorded to the thread.
  void Publish();
  // Publishes and waits until it is done.
  void Drain();
  // win-0486: the drains that had to wait (the recorder had not yet run all it was handed) and their time, since the
  // last call (the renderer's 600-frame statistics).
  struct DrainWaits {
    uint64_t count = 0, all = 0;
    double ms = 0, max_ms = 0;
  };
  DrainWaits TakeDrainWaits() {
    const auto take = [](std::atomic<uint64_t>& v) { return v.exchange(0, std::memory_order_relaxed); };
    const uint64_t waits = take(drain_waits_), all = take(drains_), ns = take(drain_wait_ns_), max = take(drain_wait_max_ns_);
    return DrainWaits{waits, all, double(ns) / 1e6, double(max) / 1e6};
  }

 private:
  static constexpr size_t kAlign = 16;
  // perf-1219 (D2102): a cache line, doubled (the neighbouring line is fetched with it on Intel's processors).
  static constexpr size_t kLine = 128;
  static constexpr uint32_t kBlockSize = 4u << 20;
  using RunFn = void (*)(void*, Diligent::IDeviceContext*);
  struct Header {
    RunFn run;
    uint32_t size;
  };
  struct Block {
    explicit Block(uint32_t capacity) : capacity(capacity), data(new (std::align_val_t(kAlign)) uint8_t[capacity]) {}
    ~Block() { ::operator delete[](data, std::align_val_t(kAlign)); }
    const uint32_t capacity;
    uint8_t* const data;
    // perf-1219 (D2102): what the two threads write, on lines of its own (Allocate reads capacity at every call).
    alignas(kLine) std::atomic<uint32_t> published{0};
    std::atomic<Block*> next{nullptr};
  };

  void* Allocate(size_t size, RunFn run);
  Block* NewBlock(uint32_t size);
  void Recycle(Block* block);
  void Consume();
  void Run();

  Diligent::IDeviceContext* context_ = nullptr;
  std::thread thread_;
  std::thread::id thread_id_;
  std::atomic<bool> stop_{false};
  bool inline_ = false;

  // perf-1219 (D2102): the fields are grouped by the thread that writes them, each group on lines of its own. Before,
  // all of them shared one or two cache lines: the recorder's thread wrote read_pos_, run_, executed_ and running_
  // (twice) at every call it ran while the render thread wrote write_pos_ and recorded_ at every call it recorded, so
  // the lines went back and forth between the two cores (Allocate's ++recorded_ and its capacity test were 3.7% of
  // the render thread's samples, run pc_reborn).
  // The render thread's (the producer's):
  alignas(kLine) Block* write_block_ = nullptr;
  uint32_t write_pos_ = 0;
  uint64_t recorded_ = 0;
  std::atomic<uint64_t> direct_uses_{0};
  // win-0486: Drain's statistics (relaxed: any thread may drain, the render thread reads them).
  std::atomic<uint64_t> drains_{0}, drain_waits_{0}, drain_wait_ns_{0}, drain_wait_max_ns_{0};
  // The producer's signals to the consumer (written at each publish and each waiting drain):
  alignas(kLine) std::atomic<uint64_t> published_{0};
  alignas(kLine) std::atomic<bool> drain_waiting_{false};
  // The recorder thread's (the consumer's):
  alignas(kLine) Block* read_block_ = nullptr;
  Block* retired_ = nullptr;
  uint32_t read_pos_ = 0;
  uint64_t run_ = 0;
  std::atomic<bool> running_{false};  // D229: a call is running on the thread
  // D250: set while the recorder's thread sleeps on published_: only then does Publish wake it.
  std::atomic<bool> consumer_sleeping_{false};
  // The consumer's progress, read by Drain:
  alignas(kLine) std::atomic<uint64_t> executed_{0};
  alignas(kLine) char tail_pad_ = 0;  // (the mutex below off executed_'s line)

  std::mutex free_mutex_;
  std::vector<Block*> free_;
};

}  // namespace native_x_renderer

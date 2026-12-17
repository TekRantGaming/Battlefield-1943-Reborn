// NativeXRenderer - see guest_memory.h.

#include "guest_memory.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/xmemory.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <rex/memory/virtual_memory.h>  // SDK v0.11+ (v0.10: rex/memory/utils.h)
#include <rex/thread.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach/mach.h>  // mach_vm_read_overwrite: macOS has no process_vm_readv
#include <mach/mach_vm.h>
#include <pthread/qos.h>  // pthread_set_qos_class_self_np
#endif
#endif

#include <xxhash.h>

REXCVAR_DEFINE_BOOL(native_x_renderer_unwatch_rewritten, true, "NativeXRenderer",
                    "Guest memory pages the game rewrites every frame are compared by hash at each use instead of "
                    "being watched for writes (D97)");
REXCVAR_DEFINE_BOOL(native_x_renderer_map_guest_memory, true, "NativeXRenderer",
                    "Every guest memory page read once on a thread of its own when the draw path starts, so that the "
                    "renderer's copies of new data (a screen's textures) do not map each page as they read it (D108)");
REXCVAR_DEFINE_BOOL(native_x_renderer_sparse_guest_memory, true, "NativeXRenderer",
                    "The guest memory mirror as a sparse buffer, memory bound 1 MB at a time where the renderer first "
                    "writes (D174), where the GPU and its driver support it; off: all 512 MB in graphics memory");
REXCVAR_DEFINE_BOOL(native_x_renderer_compare_unwatched, true, "NativeXRenderer",
                    "Pages left unwatched (D97) are compared with a copy of what the mirror holds, kept on the CPU, "
                    "instead of by hash (D110)");

namespace native_x_renderer {

using namespace Diligent;

namespace {
// The unwatched pages' copy (D110): address space reserved, blocks committed as they are first used, all released at
// the end. VirtualAlloc on Windows; on Linux the SDK's equivalents (a PROT_NONE mapping, then read and write).
uint8_t* ReserveCopy(size_t size) {
#if defined(_WIN32)
  return static_cast<uint8_t*>(VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS));
#else
  return static_cast<uint8_t*>(rex::memory::AllocFixed(nullptr, size, rex::memory::AllocationType::kReserve,
                                                       rex::memory::PageAccess::kNoAccess));
#endif
}
bool CommitCopy(uint8_t* at, size_t size) {
#if defined(_WIN32)
  return VirtualAlloc(at, size, MEM_COMMIT, PAGE_READWRITE) != nullptr;
#else
  return rex::memory::Protect(at, size, rex::memory::PageAccess::kReadWrite);
#endif
}
void ReleaseCopy(uint8_t* at, size_t size) {
#if defined(_WIN32)
  (void)size;
  VirtualFree(at, 0, MEM_RELEASE);
#else
  rex::memory::DeallocFixed(at, size, rex::memory::DeallocationType::kRelease);
#endif
}
// Reads `size` bytes of this process's memory at `from` without touching them directly: a page without access fails
// the read instead of faulting (the SDK's handlers would take a fault as the game's access). ReadProcessMemory on
// Windows, process_vm_readv on Linux, mach_vm_read_overwrite on macOS.
bool ReadOwnMemory(const uint8_t* from, uint8_t* to, size_t size) {
#if defined(_WIN32)
  SIZE_T read = 0;
  return ReadProcessMemory(GetCurrentProcess(), from, to, size, &read) && read == size;
#elif defined(__APPLE__)
  mach_vm_size_t read = 0;
  const kern_return_t r = mach_vm_read_overwrite(mach_task_self(), mach_vm_address_t(from), size, mach_vm_address_t(to),
                                                 &read);
  return r == KERN_SUCCESS && read == size;
#else
  iovec local{to, size}, remote{const_cast<uint8_t*>(from), size};
  return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == ssize_t(size);
#endif
}
// The mapping thread's name and its below normal priority.
void MappingThreadSetup() {
#if defined(_WIN32)
  SetThreadDescription(GetCurrentThread(), L"NativeXRenderer guest memory mapping");
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__APPLE__)
  rex::thread::set_current_thread_name("NXR map ahead");
  pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);  // below the game's threads, as THREAD_PRIORITY_BELOW_NORMAL
#else
  rex::thread::set_current_thread_name("NXR map ahead");
  setpriority(PRIO_PROCESS, pid_t(syscall(SYS_gettid)), 5);  // a Linux thread's own nice value
#endif
}
// Times a page must be found written again, each within kWrittenAgainWithin frames of the last, to be left unwatched;
// frames unchanged before it is watched again (D97). Both are 60 FPS's, scaled by the frame rate (D109).
constexpr uint8_t kUnwatchAfter = 8;
// A ring buffer of the game's (about 18 MB in GH Metallica's songs) rewrites each page every 10 frames or so.
constexpr uint32_t kWrittenAgainWithin = 16;
constexpr uint32_t kWatchAgainAfter = 120;
// The unwatched pages' copy is committed in blocks of this size (D110).
constexpr uint32_t kCopyCommitSize = 0x10000;
}  // namespace

uint32_t GuestMemory::TracePage() {
  static const uint32_t page = [] {
    const char* v = std::getenv("NXR_TRACE_ADDR");
    return v && *v ? uint32_t(std::strtoul(v, nullptr, 16) >> 12) : 0u;
  }();
  return page;
}

bool GuestMemory::TraceLine() {
  static std::atomic<int> lines{0};
  return lines.fetch_add(1) < 400;
}

PhysicalView::PhysicalView(rex::IPhysicalMemory& memory, rex::IPhysicalWriteWatch& watch) : watch_(&watch) {
  // The whole of physical memory is one mapping (rex/guest.h): its first byte is the base.
  auto span = memory.GetWritablePhysicalSpan({0, 1});
  if (span) base_ = reinterpret_cast<uint8_t*>(span->data());
}

namespace {
struct InvalidationListener final : rex::IPhysicalWriteListener {
  PhysicalView::InvalidationCallback callback = nullptr;
  void* context = nullptr;
  rex::ScopeGuard guard;
  rex::PhysicalRange OnPhysicalWrite(rex::PhysicalRange range, bool exact) override {
    auto [start, length] = callback(context, range.address, range.length, exact);
    return {start, length};
  }
};
}  // namespace

void* PhysicalView::RegisterPhysicalMemoryInvalidationCallback(InvalidationCallback callback, void* context) const {
  auto* listener = new InvalidationListener;
  listener->callback = callback;
  listener->context = context;
  listener->guard = watch_->AddWriteListener(*listener);
  return listener;
}

void PhysicalView::UnregisterPhysicalMemoryInvalidationCallback(void* handle) const {
  delete static_cast<InvalidationListener*>(handle);  // its guard removes it
}

GuestMemory::GuestMemory(rex::IPhysicalMemory& memory, rex::IPhysicalWriteWatch& watch, IRenderDevice* device,
                         Recorder* recorder)
    : SharedMemory(memory, watch), device_(device), recorder_(recorder), view_(memory, watch) {
  if (TracePage()) {
    trace_callback_ = view_.RegisterPhysicalMemoryInvalidationCallback(
        [](void* self, uint32_t start, uint32_t length, bool exact) -> std::pair<uint32_t, uint32_t> {
          const uint32_t page = TracePage();
          if (length && start >> 12 <= page && page <= (start + length - 1) >> 12 && TraceLine()) {
            const uint8_t* p = static_cast<GuestMemory*>(self)->memory().TranslatePhysical<const uint8_t*>(page << 12);
            REXLOG_INFO("[native_x_renderer] trace {:08X}: invalidated by {:08X} size {:X} exact {} (data now {:02X}{:02X}"
                        "{:02X}{:02X}{:02X}{:02X}{:02X}{:02X})",
                        page << 12, start, length, exact, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
          }
          return {0u, UINT32_MAX};
        },
        this);
  }
}

void GuestMemory::SetBindingCount(uint32_t count) {
  binding_views_.clear();
  binding_view_ptrs_.clear();
  write_views_.clear();
  if (count <= 1 || !buffer_) return;
  const uint32_t part = kBufferSize / count;
  for (uint32_t i = 0; i < count; ++i) {
    BufferViewDesc desc;
    desc.Name = "NativeXRenderer guest memory mirror part";
    desc.ViewType = BUFFER_VIEW_SHADER_RESOURCE;
    desc.ByteOffset = uint64_t(i) * part;
    desc.ByteWidth = part;
    RefCntAutoPtr<IBufferView> view;
    buffer_->CreateView(desc, &view);
    if (!view) {
      REXLOG_ERROR("[native_x_renderer] guest memory mirror: part {} of {} could not be made", i, count);
      binding_views_.clear();
      binding_view_ptrs_.clear();
      return;
    }
    binding_views_.push_back(view);
    binding_view_ptrs_.push_back(view.RawPtr());
  }
}

IBufferView* GuestMemory::WriteView(uint32_t address, uint32_t* base) {
  *base = 0;
  if (binding_views_.empty()) return uav_;
  const uint32_t part = kBufferSize / uint32_t(binding_views_.size());
  // From the 64 KB below the address (aligned for any device), as wide as a binding, inside the buffer.
  const uint32_t start = std::min(address & ~0xFFFFu, kBufferSize - part);
  *base = start;
  RefCntAutoPtr<IBufferView>& view = write_views_[start];
  if (!view) {
    BufferViewDesc desc;
    desc.Name = "NativeXRenderer guest memory mirror write window";
    desc.ViewType = BUFFER_VIEW_UNORDERED_ACCESS;
    desc.ByteOffset = start;
    desc.ByteWidth = part;
    buffer_->CreateView(desc, &view);
  }
  return view;
}

void GuestMemory::DetachTitle() {
  if (trace_callback_) memory().UnregisterPhysicalMemoryInvalidationCallback(trace_callback_);
  trace_callback_ = nullptr;
  stop_mapping_ = true;
  if (map_thread_.joinable()) map_thread_.join();
  ShutdownCommon();  // the SharedMemory's write listener
}

GuestMemory::~GuestMemory() {
  if (trace_callback_) memory().UnregisterPhysicalMemoryInvalidationCallback(trace_callback_);
  stop_mapping_ = true;
  if (map_thread_.joinable()) map_thread_.join();
  if (copy_) ReleaseCopy(copy_, kBufferSize);
}

bool GuestMemory::Initialize() {
  InitializeCommon();
  page_hashes_.assign(kBufferSize >> GetPageSizeLog2(), 0);
  if (GetPageSizeLog2() > kSubPageShift) sub_hashes_.assign(kBufferSize >> kSubPageShift, 0);
  page_writes_.assign(kBufferSize >> GetPageSizeLog2(), PageWrites{});
  checked_window_.assign(kBufferSize >> GetPageSizeLog2(), 0);
  BufferDesc desc;
  desc.Name = "NativeXRenderer guest memory";
  desc.Size = kBufferSize;
  desc.Usage = USAGE_DEFAULT;
  desc.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS | BIND_INDEX_BUFFER;
  desc.Mode = BUFFER_MODE_RAW;
  // D174: sparse where it can be: Battlefield 1943 writes about 120 MB of the 512 (in 64 KB blocks; 1 MB blocks are
  // bound), so a full buffer kept some 300 to 390 MB of graphics memory for nothing.
  {
    const DeviceFeatures& features = device_->GetDeviceInfo().Features;
    const SparseResourceProperties& sparse = device_->GetAdapterInfo().SparseResources;
    const bool queue_binds = (recorder_->context()->GetDesc().QueueType & COMMAND_QUEUE_TYPE_SPARSE_BINDING) ==
                             COMMAND_QUEUE_TYPE_SPARSE_BINDING;
    const uint64_t block = uint64_t(1) << kBlockLog2;
    const char* why = nullptr;
    if (!REXCVAR_GET(native_x_renderer_sparse_guest_memory)) why = "off (native_x_renderer_sparse_guest_memory)";
    else if (!features.SparseResources) why = "no sparse resources";
    else if (!(sparse.CapFlags & SPARSE_RESOURCE_CAP_FLAG_BUFFER)) why = "no sparse buffers";
    else if (!features.NativeFence) why = "no timeline semaphores";
    else if (!queue_binds) why = "its queue binds no sparse memory";
    else if (sparse.StandardBlockSize == 0 || block % sparse.StandardBlockSize) why = "its sparse block size";
    // D409 (rendering plan stage 3 C2): a read where no memory is bound gives zeros only on a device that says so
    // (residencyNonResidentStrict); elsewhere it is undefined (old data, another resource's), so the mirror is whole.
    // NXR_SPARSE_ANY=1 (an A/B aid): sparse even so.
    else if (!(sparse.CapFlags & SPARSE_RESOURCE_CAP_FLAG_NON_RESIDENT_STRICT) &&
             !(std::getenv("NXR_SPARSE_ANY") && *std::getenv("NXR_SPARSE_ANY") == '1'))
      why = "its reads of memory never bound are not promised to be zeros (residencyNonResidentStrict), D409";
    if (!why) {
      BufferDesc sparse_desc = desc;
      sparse_desc.Usage = USAGE_SPARSE;
      device_->CreateBuffer(sparse_desc, nullptr, &buffer_);
      if (buffer_) {
        DeviceMemoryCreateInfo memory_info;
        memory_info.Desc.Name = "NativeXRenderer guest memory pages";
        memory_info.Desc.Type = DEVICE_MEMORY_TYPE_SPARSE;
        memory_info.Desc.PageSize = block;
        memory_info.InitialSize = block;
        IDeviceObject* compatible[] = {buffer_};
        memory_info.ppCompatibleResources = compatible;
        memory_info.NumResources = 1;
        device_->CreateDeviceMemory(memory_info, &sparse_memory_);
        FenceDesc fence_desc;
        fence_desc.Name = "NativeXRenderer guest memory binds";
        fence_desc.Type = FENCE_TYPE_GENERAL;
        device_->CreateFence(fence_desc, &sparse_fence_);
      }
      if (buffer_ && sparse_memory_ && sparse_fence_) {
        sparse_ = true;
        block_bound_.assign(kBufferSize >> kBlockLog2, 0);
      } else {
        why = "the sparse buffer or its memory could not be made";
        buffer_.Release();
        sparse_memory_.Release();
        sparse_fence_.Release();
      }
    }
    if (sparse_) {
      REXLOG_INFO("[native_x_renderer] guest memory mirror: sparse, 1 MB of graphics memory bound where it is first "
                  "written (D174)");
    } else {
      REXLOG_INFO("[native_x_renderer] guest memory mirror: all {} MB in graphics memory ({}; D174)", kBufferSize >> 20,
                  why);
      device_->CreateBuffer(desc, nullptr, &buffer_);
    }
  }
  if (!buffer_) {
    REXLOG_ERROR("[native_x_renderer] could not create the {} MB guest memory buffer", kBufferSize >> 20);
    return false;
  }
  srv_ = buffer_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE);
  uav_ = buffer_->GetDefaultView(BUFFER_VIEW_UNORDERED_ACCESS);
  if (REXCVAR_GET(native_x_renderer_map_guest_memory)) MapAhead();
  // D110: address space only; the blocks the unwatched pages fall in are committed as they are first copied.
  copy_ = ReserveCopy(kBufferSize);
  if (!copy_) {
    REXLOG_WARN("[native_x_renderer] could not reserve {} MB for the unwatched pages' copy: they are compared by hash",
                kBufferSize >> 20);
  }
  copy_committed_.assign(kBufferSize / kCopyCommitSize, false);
  copy_valid_.assign(kBufferSize >> GetPageSizeLog2(), false);
  compare_unwatched_ = copy_ && REXCVAR_GET(native_x_renderer_compare_unwatched);
  return true;
}

void GuestMemory::MapAhead() {
  // The first read of a page through this view costs about 1.1 us (the system maps it there, though the game wrote
  // it through another view): GH5's venue textures, 37.6 MB uploaded in one frame, spent 10.9 ms on it. Read here
  // once, 64 KB at a time, with ReadProcessMemory: a page the SDK keeps without access (a range whose data comes
  // from the GPU) fails the read instead of raising the exception its handlers would take for the game's access;
  // a 64 KB block that fails is read page by page. Below normal priority, about 130 ms for 512 MB.
  const uint8_t* base = memory().TranslatePhysical<const uint8_t*>(0);
  map_thread_ = std::thread([this, base] {
    MappingThreadSetup();
    const auto start = std::chrono::steady_clock::now();
    std::vector<uint8_t> block(0x10000);
    uint32_t unreadable = 0;
    for (uint32_t offset = 0; offset < kBufferSize && !stop_mapping_; offset += uint32_t(block.size())) {
      if (ReadOwnMemory(base + offset, block.data(), block.size())) continue;
      for (uint32_t page = 0; page < block.size(); page += 4096) {
        if (!ReadOwnMemory(base + offset + page, block.data(), 1)) ++unreadable;
      }
    }
    REXLOG_INFO("[native_x_renderer] guest memory mapped ahead in {:.0f} ms ({} pages without access) (D108)",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
                unreadable);
  });
}

bool GuestMemory::UploadRanges(const std::vector<std::pair<uint32_t, uint32_t>>& upload_page_ranges) {
  const uint32_t page_shift = GetPageSizeLog2();
  const uint32_t page_size = UINT32_C(1) << page_shift;
  for (const auto& [page_first, page_count] : upload_page_ranges) {
    if (const uint32_t trace = TracePage(); trace >= page_first && trace < page_first + page_count && TraceLine())
      REXLOG_INFO("[native_x_renderer] trace {:08X}: upload requested (pages {:X} count {}), watching {}, hash {:016X}, "
                  "texture requests {}",
                  trace << 12, page_first, page_count, int(page_writes_[trace].watching), page_hashes_[trace],
                  texture_requests_);
    // Valid before the data is read, as the SDK does: a CPU write from now on invalidates the pages again. The
    // pages rewritten every frame are left invalid instead, unwatched (D97): every request hashes them.
    uint32_t valid_first = 0, valid_count = 0;
    bool valid_always = false;
    for (uint32_t page = page_first; page < page_first + page_count; ++page) {
      bool unwatched = KeepUnwatched(page);
      bool always = page_writes_[page].watching == Watching::kAlways;
      if (valid_count && (unwatched || always != valid_always)) {
        MakeValid(valid_first, valid_count, valid_always);
        valid_count = 0;
      }
      if (unwatched) continue;
      if (!valid_count) {
        valid_first = page;
        valid_always = always;
      }
      ++valid_count;
    }
    if (valid_count) MakeValid(valid_first, valid_count, valid_always);
    // The pages whose data is what the mirror holds are skipped; the others are copied in runs, the unwatched ones
    // through their copy on the CPU (D110). A CPU write while a page is checked invalidates it again, so a page
    // skipped here is checked again at its next use.
    uint32_t run_first = 0, run_count = 0;
    bool run_unwatched = false;
    auto upload_run = [&] {
      if (run_count && !(run_unwatched && UploadUnwatched(run_first, run_count))) Upload(run_first, run_count);
      run_count = 0;
    };
    for (uint32_t page = page_first; page < page_first + page_count; ++page) {
      PageWrites& writes = page_writes_[page];
      const bool unwatched = writes.watching == Watching::kUnwatched;
      if (unwatched && window_open_) {
        if (checked_window_[page] == window_) {  // checked in this window already (D98)
          upload_run();
          continue;
        }
        checked_window_[page] = window_;
      }
      const bool compared = unwatched && compare_unwatched_;
      bool unchanged;
      if (compared) {
        unchanged = UnwatchedUnchanged(page);
      } else {
        // A page never copied (or dropped) differs whatever its data: not hashed (D108).
        uint64_t hash = page_hashes_[page]
                            ? XXH3_64bits(memory().TranslatePhysical<const uint8_t*>(page << page_shift), page_size)
                            : 0;
        unchanged = hash && hash == page_hashes_[page];
      }
      if (unwatched) {
        unwatched_hashed_bytes_ += page_size;
        if (!unchanged) {
          writes.changed_frame = frame_;
        } else if (frame_ - writes.changed_frame >= watch_again_after_) {
          Watch(page);  // made valid at its next request
        }
      }
      if (unchanged) {
        unchanged_bytes_ += page_size;
        upload_run();
        continue;
      }
      if (run_count && compared != run_unwatched) upload_run();
      if (!run_count) {
        run_first = page;
        run_unwatched = compared;
      }
      ++run_count;
    }
    upload_run();
  }
  return true;
}

bool GuestMemory::UnwatchedUnchanged(uint32_t page) const {
  if (!copy_valid_[page]) return false;
  const uint32_t page_shift = GetPageSizeLog2();
  const uint32_t start = page << page_shift;
  return !std::memcmp(memory().TranslatePhysical<const uint8_t*>(start), copy_ + start, size_t(1) << page_shift);
}

bool GuestMemory::UploadUnwatched(uint32_t page_first, uint32_t page_count) {
  const uint32_t page_shift = GetPageSizeLog2();
  const uint32_t start = page_first << page_shift, length = page_count << page_shift;
  for (uint32_t block = start / kCopyCommitSize; block <= (start + length - 1) / kCopyCommitSize; ++block) {
    if (copy_committed_[block]) continue;
    if (!CommitCopy(copy_ + size_t(block) * kCopyCommitSize, kCopyCommitSize)) {
      REXLOG_WARN("[native_x_renderer] could not commit memory for the unwatched pages' copy: they are compared by "
                  "hash from now on");
      ReleaseCopy(copy_, kBufferSize);
      copy_ = nullptr;
      copy_committed_bytes_ = 0;
      compare_unwatched_ = false;
      return false;
    }
    copy_committed_[block] = true;
    copy_committed_bytes_ += kCopyCommitSize;
  }
  // As Upload's snapshot: the CPU may write the pages at any time, so the copy is what the mirror receives.
  std::memcpy(copy_ + start, memory().TranslatePhysical(start), length);
  if (const uint32_t trace = TracePage(); trace >= page_first && trace < page_first + page_count && TraceLine())
    REXLOG_INFO("[native_x_renderer] trace {:08X}: uploaded unwatched (pages {:X} count {})", trace << 12, page_first,
                page_count);
  EnsureMirror(start, length);
  recorder_->UpdateBuffer(buffer_, start, length, copy_ + start);
  for (uint32_t page = page_first; page < page_first + page_count; ++page) {
    copy_valid_[page] = true;
    // No hash of what the mirror holds now: once watched again, the page is copied at its first request.
    page_hashes_[page] = 0;
  }
  HashSubPages(start, length, copy_ + start);  // (the 4 KB hashes: of the copy, what the mirror receives)
  ForgetRefused(start, length);  // D403 (after the hashes: it clears a lost page's)
  uploaded_bytes_ += length;
  ++copies_;
  ++total_copies_;
  in_read_state_ = false;
  return true;
}

bool GuestMemory::KeepUnwatched(uint32_t page) {
  PageWrites& writes = page_writes_[page];
  if (writes.watching == Watching::kAlways) return false;
  if (texture_requests_ > 0 || !unwatch_) {
    if (writes.watching == Watching::kUnwatched) {
      // The game's writes while it was unwatched told no watch: told now, for a texture there.
      Watch(page);
      {
        // SDK v0.11+: v0.10's MemoryInvalidationCallback is OnPhysicalWrite, under the watch lock.
        auto watch_lock = AcquireLock();
        OnPhysicalWrite({page << GetPageSizeLog2(), UINT32_C(1) << GetPageSizeLog2()}, true);
      }
    }
    if (texture_requests_ > 0) writes.watching = Watching::kAlways;
    return false;
  }
  if (writes.watching == Watching::kUnwatched) return true;
  // Invalid again within a few frames of being made valid: written again.
  bool again = writes.validated_frame && frame_ + 1 - writes.validated_frame <= written_again_within_;
  writes.in_a_row = again ? uint8_t(std::min(writes.in_a_row + 1, 255)) : 1;
  writes.validated_frame = frame_ + 1;
  if (writes.in_a_row < kUnwatchAfter) return false;
  writes.watching = Watching::kUnwatched;
  writes.changed_frame = frame_;
  ++unwatched_pages_;
  return true;
}

void GuestMemory::MakeValid(uint32_t page_first, uint32_t page_count, bool always_watched) {
  // The SDK widens the invalidation around a CPU write up to 256 KB (one fault for a buffer written from start to
  // end), but not across pages written by the GPU. Texture data and resolve destinations are marked so, though they
  // hold what guest memory does: the game rewrites single pages of a few small textures every frame, and their
  // widened invalidations made hundreds of texture pages around them be protected again and hashed every frame
  // (D97). The flag has no other use in the SDK.
  MarkRangeValid(page_first << GetPageSizeLog2(), page_count << GetPageSizeLog2(), always_watched);
}

void GuestMemory::Watch(uint32_t page) {
  PageWrites& writes = page_writes_[page];
  if (writes.watching == Watching::kUnwatched) --unwatched_pages_;
  writes.watching = Watching::kWatched;
  writes.in_a_row = 0;
  writes.validated_frame = 0;
  copy_valid_[page] = false;  // the mirror's data there is copied by Upload from now on (D110)
}

void GuestMemory::ResolveWritten(uint32_t start, uint32_t length) {
  if (const uint32_t trace = TracePage();
      length && start >> 12 <= trace && trace <= (start + length - 1) >> 12 && TraceLine())
    REXLOG_INFO("[native_x_renderer] trace {:08X}: resolve wrote {:08X} size {:X}", trace << 12, start, length);
  if (length && start < kBufferSize) {
    const uint32_t page_shift = GetPageSizeLog2();
    uint32_t last = std::min(start + (length - 1), kBufferSize - 1);
    for (uint32_t page = start >> page_shift; page <= last >> page_shift; ++page) {
      Watch(page);
      page_writes_[page].watching = Watching::kAlways;
    }
  }
  MarkRangeValid(start, length, true);
}

void GuestMemory::EndFrame() {
  ++frame_;
  if (const uint32_t trace = TracePage()) {
    static uint64_t last = 0;
    uint64_t now;
    std::memcpy(&now, memory().TranslatePhysical<const uint8_t*>(trace << 12), 8);
    if (now != last && TraceLine()) {
      REXLOG_INFO("[native_x_renderer] trace {:08X}: data changed to {:016X} by frame {}", trace << 12, now, frame_);
      last = now;
    }
    // The host protection of the page's views: physical, 0xA0000000, 0xC0000000, 0xE0000000.
    static uint32_t last_protect[4] = {};
    const uint8_t* views[4] = {memory().TranslatePhysical<const uint8_t*>(trace << 12),
                               memory().TranslateVirtual<const uint8_t*>(0xA0000000u | (trace << 12)),
                               memory().TranslateVirtual<const uint8_t*>(0xC0000000u | (trace << 12)),
                               memory().TranslateVirtual<const uint8_t*>(0xE0000000u | (trace << 12))};
    uint32_t protect[4];
    for (int i = 0; i < 4; ++i) {
#if defined(_WIN32)
      MEMORY_BASIC_INFORMATION info{};
      protect[i] = VirtualQuery(views[i], &info, sizeof(info)) ? uint32_t(info.Protect) : 0xFFFFFFFFu;
#else
      (void)views[i];
      protect[i] = 0xFFFFFFFFu;  // the trace's host protection: Windows only
#endif
    }
    if (std::memcmp(protect, last_protect, sizeof(protect)) && TraceLine()) {
      REXLOG_INFO("[native_x_renderer] trace {:08X}: host protection {:X} {:X} {:X} {:X} by frame {}", trace << 12,
                  protect[0], protect[1], protect[2], protect[3], frame_);
      std::memcpy(last_protect, protect, sizeof(protect));
    }
  }
  unwatch_ = REXCVAR_GET(native_x_renderer_unwatch_rewritten);
  // D97's frame counts are 60 FPS's (D109): at 160 FPS GH5 rewrites most of its ring buffer's pages every 17 to 32
  // frames, which at 16 were never left unwatched. The frame's time, smoothed over about 64 frames, scales them (from
  // 1 to 4 times, 60 to 240 FPS).
  const auto now = std::chrono::steady_clock::now();
  if (last_frame_end_ != std::chrono::steady_clock::time_point{}) {
    const double ms = std::chrono::duration<double, std::milli>(now - last_frame_end_).count();
    if (ms > 0.0 && ms < 100.0) frame_ms_ += (ms - frame_ms_) / 64.0;
  }
  last_frame_end_ = now;
  const double scale = std::clamp(1000.0 / 60.0 / frame_ms_, 1.0, 4.0);
  written_again_within_ = uint32_t(std::lround(kWrittenAgainWithin * scale));
  watch_again_after_ = uint32_t(std::lround(kWatchAgainAfter * scale));
  compare_unwatched_ = copy_ && REXCVAR_GET(native_x_renderer_compare_unwatched);
  CheckMirror();
  RetryRefused();
}

// D403 (rendering plan stage 3 C1): what was copied into a block with no memory was lost, so those pages are not
// recorded as sent: no hash (a request compares nothing and copies them again), and the unwatched copy not valid.
void GuestMemory::ForgetRefused(uint32_t start, uint32_t length) {
  if (refused_blocks_.empty() || !length || start >= kBufferSize) return;
  length = std::min(length, kBufferSize - start);
  const uint32_t page_shift = GetPageSizeLog2();
  for (uint32_t block = start >> kBlockLog2; block <= (start + length - 1) >> kBlockLog2; ++block) {
    if (block_bound_[block]) continue;
    const uint32_t first = std::max(start, block << kBlockLog2) >> page_shift;
    const uint32_t last = std::min(start + (length - 1), ((block + 1) << kBlockLog2) - 1) >> page_shift;
    if (page_lost_.empty()) page_lost_.resize(size_t(kBufferSize) >> page_shift);
    for (uint32_t page = first; page <= last; ++page) {
      page_hashes_[page] = 0;
      copy_valid_[page] = false;
      page_lost_[page] = 1;
    }
    ClearSubPages(first << page_shift, (last - first + 1) << page_shift);  // a host page over 4 KB: its pieces too
  }
}

// D403: the refused blocks tried again every 30 frames; one bound now gets the pages copied into it while it had no
// memory again, from guest memory (the game may hold them valid, so no request would copy them). Only those: the
// block's other pages may be memory the game never allocated.
void GuestMemory::RetryRefused() {
  if (refused_blocks_.empty() || frame_ - refused_retried_frame_ < 30) return;
  refused_retried_frame_ = frame_;
  const uint32_t page_shift = GetPageSizeLog2();
  std::erase_if(refused_blocks_, [&](uint32_t block) {
    if (!block_bound_[block]) EnsureMirror(block << kBlockLog2, 1u << kBlockLog2);
    if (!block_bound_[block]) return false;
    const uint32_t first = (block << kBlockLog2) >> page_shift, end = ((block + 1) << kBlockLog2) >> page_shift;
    uint32_t run_first = 0, run_count = 0;
    for (uint32_t page = first; page <= end; ++page) {
      if (page < end && !page_lost_.empty() && page_lost_[page]) {
        page_lost_[page] = 0;
        if (!run_count) run_first = page;
        ++run_count;
        continue;
      }
      if (run_count) Upload(run_first, run_count);
      run_count = 0;
    }
    if (++refused_recovered_ <= 8 || (refused_recovered_ & (refused_recovered_ - 1)) == 0)
      REXLOG_INFO("[native_x_renderer] guest memory mirror: the block at {:#x} has memory now and was filled from "
                  "guest memory ({} so far, D403)", block << kBlockLog2, refused_recovered_);
    return true;
  });
}

// NXR_MIRROR_CHECK=<pages a frame> (a diagnosis aid, 0.4.8.6 horizon-0486): at each frame's end that many watched pages
// (in turn, all of them over time) that the SDK holds valid, under its watch lock, hashed again and compared with the
// hash of what the mirror was given. Under the lock no reported write to a valid page can be missed, so a difference is
// a CPU write the write watch never reported: the GPU then draws with stale data there (vertices, indices, textures).
void GuestMemory::CheckMirror() {
  static const uint32_t per_frame = [] {
    const char* v = std::getenv("NXR_MIRROR_CHECK");
    return v && *v ? uint32_t(std::strtoul(v, nullptr, 10)) : 0u;
  }();
  if (!per_frame || page_hashes_.empty()) return;
  const uint32_t page_shift = GetPageSizeLog2();
  const uint32_t page_size = UINT32_C(1) << page_shift;
  const uint32_t pages = uint32_t(page_hashes_.size());
  static uint32_t cursor = 0;
  static uint64_t checked = 0, stale = 0, said = 0;
  static uint32_t frames = 0;
  {
    auto lock = AcquireLock();
    for (uint32_t n = 0, looked = 0; n < per_frame && looked < pages; ++looked) {
      const uint32_t page = cursor;
      cursor = (cursor + 1) % pages;
      if (!page_hashes_[page] || page_writes_[page].watching != Watching::kWatched) continue;
      if (!IsRangeValid(lock, page << page_shift, page_size)) continue;
      ++n, ++checked;
      const uint8_t* data = memory().TranslatePhysical<const uint8_t*>(page << page_shift);
      if (XXH3_64bits(data, page_size) == page_hashes_[page]) continue;
      ++stale;
      if (said < 200) {
        ++said;
        REXLOG_WARN("[native_x_renderer] mirror check: page {:08X} changed in guest memory with no write reported "
                    "(valid, watched; frame {}): the GPU's copy there is stale",
                    page << page_shift, frame_);
      }
      // Not repaired here: a diagnosis aid only (the next upload would not happen without an invalidation).
    }
  }
  if (++frames % 600 == 0)
    REXLOG_INFO("[native_x_renderer] mirror check: {} valid watched pages compared, {} stale", checked, stale);
}

bool GuestMemory::WriteIfChanged(uint32_t address, const uint8_t* data, uint32_t size) {
  if (!size || address >= kBufferSize || size > kBufferSize - address) return false;
  if (!std::memcmp(memory().TranslatePhysical(address), data, size)) return false;
  EnsureMirror(address, size);
  recorder_->UpdateBuffer(buffer_, address, size, data);
  ForgetRefused(address, size);  // D403
  uploaded_bytes_ += size;
  ++copies_;
  ++total_copies_;
  in_read_state_ = false;
  // The mirror holds the old data there now: the next request copies the pages from guest memory again, hashes
  // or not.
  const uint32_t page_shift = GetPageSizeLog2();
  for (uint32_t page = address >> page_shift; page <= (address + size - 1) >> page_shift; ++page) {
    page_hashes_[page] = 0;
    copy_valid_[page] = false;
    checked_window_[page] = 0;
  }
  ClearSubPages((address >> page_shift) << page_shift, (((address + size - 1) >> page_shift) - (address >> page_shift) + 1) << page_shift);
  {
    auto watch_lock = AcquireLock();  // (SDK v0.11+: OnPhysicalWrite runs under the watch lock)
    OnPhysicalWrite({address, size}, true);
  }
  return true;
}

void GuestMemory::GuestDataChanged(uint32_t address, uint32_t size) {
  if (!size || address >= kBufferSize) return;
  size = std::min(size, kBufferSize - address);
  const uint32_t page_shift = GetPageSizeLog2();
  for (uint32_t page = address >> page_shift; page <= (address + size - 1) >> page_shift; ++page) {
    page_hashes_[page] = 0;
    copy_valid_[page] = false;
    checked_window_[page] = 0;
  }
  auto watch_lock = AcquireLock();  // (SDK v0.11+: OnPhysicalWrite runs under the watch lock)
  OnPhysicalWrite({address, size}, true);
}

void GuestMemory::EnsureMirror(uint32_t start, uint32_t length) {
  if (!sparse_ || !length || start >= kBufferSize) return;
  length = std::min(length, kBufferSize - start);
  const uint32_t first = start >> kBlockLog2, last = (start + length - 1) >> kBlockLog2;
  std::vector<SparseBufferMemoryBindRange> ranges;
  for (uint32_t block = first; block <= last; ++block) {
    if (block_bound_[block]) continue;
    const uint64_t memory_offset = uint64_t(blocks_bound_) << kBlockLog2;
    const uint64_t needed = memory_offset + (uint64_t(1) << kBlockLog2);
    if (sparse_memory_->GetCapacity() < needed && !sparse_memory_->Resize(needed)) {
      // Rendering plan stage 1b item 5 (5 Dec 2026): every refusal counted, the first eight and then each power of two
      // logged (it was once a run); the block is tried again at its next use.
      static uint64_t refused = 0;
      if (std::find(refused_blocks_.begin(), refused_blocks_.end(), block) == refused_blocks_.end())
        refused_blocks_.push_back(block);  // D403
      if (++refused <= 8 || (refused & (refused - 1)) == 0) {
        REXLOG_ERROR("[native_x_renderer] guest memory mirror: no graphics memory for another 1 MB at {:#x} (D174); "
                     "that block reads as zeros until it can be bound ({} refusals so far, {} MB bound)",
                     block << kBlockLog2, refused, mirror_bound_mb());
      }
      continue;
    }
    block_bound_[block] = 1;
    ++blocks_bound_;
    ranges.push_back(SparseBufferMemoryBindRange{uint64_t(block) << kBlockLog2, memory_offset,
                                                 uint64_t(1) << kBlockLog2, sparse_memory_});
  }
  if (ranges.empty()) return;
  const uint64_t value = ++sparse_fence_value_;
  // In order with the copies recorded around it: the bind first (it flushes the context), then what the context
  // submits next waits for it on the GPU. The flush starts a new command buffer, with no descriptor set bound: the next
  // draw commits its binding set again (Recorder::NoteSubmit; before, a draw after a block's first bind ran with none,
  // which Mesa's lavapipe crashed on: the port's Linux client, 25 Nov 2026).
  recorder_->NoteSubmit();
  recorder_->Do([buffer = buffer_.RawPtr(), fence = sparse_fence_.RawPtr(), value,
                 ranges = std::move(ranges)](IDeviceContext* context) {
    SparseBufferMemoryBindInfo bind;
    bind.pBuffer = buffer;
    bind.pRanges = ranges.data();
    bind.NumRanges = uint32_t(ranges.size());
    BindSparseResourceMemoryAttribs attribs;
    attribs.pBufferBinds = &bind;
    attribs.NumBufferBinds = 1;
    IFence* fences[] = {fence};
    attribs.ppSignalFences = fences;
    attribs.pSignalFenceValues = &value;
    attribs.NumSignalFences = 1;
    context->BindSparseResourceMemory(attribs);
    context->DeviceWaitForFence(fence, value);
    // Rendering plan stage 2 (5 Dec 2026), a poison test: NXR_POISON=1 fills each newly bound block with all bits set
    // (a NaN as a float, -1 as an integer) before the uploads that follow it, so a read of a page never uploaded shows
    // on every card instead of the zeros or old data a driver happens to give.
    static const bool poison = [] {
      const char* v = std::getenv("NXR_POISON");
      return v && *v == '1';
    }();
    // D925 (16 Dec 2026): otherwise filled with zeros. Memory newly bound holds whatever the driver gives (old data of
    // another resource on some), and a draw may read a page of the block that no request has uploaded yet (a vertex
    // index past the range its fetch constant gives): zeros there make a position nan_clip removes, as NVIDIA's fresh
    // memory reads; anything else is a vertex thrown somewhere on the screen. NXR_MIRROR_ZERO=0 (an A/B aid): left.
    // NXR_MIRROR_FILL=<byte, hex> (a test): that byte instead; 47 makes every float read there about 51,000, so a read
    // of a page no request uploaded draws a vertex thrown far on any card.
    static const int fill_byte = [] {
      const char* v = std::getenv("NXR_MIRROR_FILL");
      if (v && *v) return int(std::strtoul(v, nullptr, 16) & 0xFF);
      v = std::getenv("NXR_MIRROR_ZERO");
      return v && *v == '0' ? -1 : 0;
    }();
    if (poison || fill_byte >= 0) {
      static const std::vector<uint8_t> fill(size_t(1) << kBlockLog2, poison ? 0xFF : uint8_t(fill_byte));
      for (const SparseBufferMemoryBindRange& r : ranges)
        context->UpdateBuffer(buffer, r.BufferOffset, r.MemorySize, fill.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    }
  });
  const uint32_t mb = mirror_bound_mb();
  if (mb >= bound_logged_mb_ + 32) {
    bound_logged_mb_ = mb;
    REXLOG_INFO("[native_x_renderer] guest memory mirror: {} MB bound (D174)", mb);
  }
}

void GuestMemory::Upload(uint32_t page_first, uint32_t page_count) {
  // The recorded hashes must be of the bytes the mirror receives, and the CPU may write the pages at any
  // time: copy them once, then hash and upload that copy.
  const uint32_t page_shift = GetPageSizeLog2();
  const uint32_t page_size = UINT32_C(1) << page_shift;
  uint32_t start = page_first << page_shift, length = page_count << page_shift;
  snapshot_.resize(length);
  std::memcpy(snapshot_.data(), memory().TranslatePhysical(start), length);
  if (const uint32_t trace = TracePage(); trace >= page_first && trace < page_first + page_count && TraceLine()) {
    const uint8_t* p = snapshot_.data() + (size_t(trace - page_first) << page_shift);
    REXLOG_INFO("[native_x_renderer] trace {:08X}: uploaded (pages {:X} count {}), data {:02X}{:02X}{:02X}{:02X}{:02X}"
                "{:02X}{:02X}{:02X}",
                trace << 12, page_first, page_count, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
  }
  for (uint32_t i = 0; i < page_count; ++i) {
    page_hashes_[page_first + i] = XXH3_64bits(snapshot_.data() + (size_t(i) << page_shift), page_size);
    copy_valid_[page_first + i] = false;  // the unwatched pages' copy no longer holds what the mirror does (D110)
  }
  HashSubPages(start, length, snapshot_.data());
  EnsureMirror(start, length);
  recorder_->UpdateBuffer(buffer_, start, length, snapshot_.data());
  ForgetRefused(start, length);  // D403
  uploaded_bytes_ += length;
  ++copies_;
  ++total_copies_;
  in_read_state_ = false;
}

void GuestMemory::HashSubPages(uint32_t start, uint32_t length, const uint8_t* data) {
  if (sub_hashes_.empty()) return;
  for (uint32_t off = 0; off < length; off += kSubPageSize)
    sub_hashes_[(start + off) >> kSubPageShift] = XXH3_64bits(data + off, kSubPageSize) | 1;  // never 0 (unknown)
}
void GuestMemory::ClearSubPages(uint32_t start, uint32_t length) {
  if (sub_hashes_.empty()) return;
  std::fill(sub_hashes_.begin() + (start >> kSubPageShift), sub_hashes_.begin() + ((start + length) >> kSubPageShift), 0);
}

uint64_t GuestMemory::MirrorHash(uint32_t start, uint32_t length) const {
  if (!length || start >= kBufferSize || length > kBufferSize - start) return 0;
  if (!sub_hashes_.empty()) {  // a host page over 4 KB: the range's own 4 KB pieces
    const uint32_t first = start >> kSubPageShift, last = (start + (length - 1)) >> kSubPageShift;
    for (uint32_t sub = first; sub <= last; ++sub)
      if (!sub_hashes_[sub]) return 0;
    return XXH3_64bits(sub_hashes_.data() + first, size_t(last - first + 1) * sizeof(uint64_t));
  }
  const uint32_t page_shift = GetPageSizeLog2();
  const uint32_t first = start >> page_shift, last = (start + (length - 1)) >> page_shift;
  for (uint32_t page = first; page <= last; ++page)
    if (!page_hashes_[page]) return 0;
  return XXH3_64bits(page_hashes_.data() + first, size_t(last - first + 1) * sizeof(uint64_t));
}

uint32_t GuestMemory::MirrorPagesBehind(uint32_t start, uint32_t length, uint32_t* pages) const {
  *pages = 0;
  if (!length || start >= kBufferSize || length > kBufferSize - start) return 0;
  const uint32_t page_shift = GetPageSizeLog2(), page_size = 1u << page_shift;
  const uint32_t first = start >> page_shift, last = (start + (length - 1)) >> page_shift;
  uint32_t behind = 0;
  for (uint32_t page = first; page <= last; ++page) {
    const auto* data = memory().TranslatePhysical<const uint8_t*>(page << page_shift);
    behind += !page_hashes_[page] || XXH3_64bits(data, page_size) != page_hashes_[page];
  }
  *pages = last - first + 1;
  return behind;
}

void GuestMemory::PrepareForRead() {
  if (in_read_state_) return;
  StateTransitionDesc barrier{buffer_, RESOURCE_STATE_UNKNOWN,
                              RESOURCE_STATE_SHADER_RESOURCE | RESOURCE_STATE_INDEX_BUFFER,
                              STATE_TRANSITION_FLAG_UPDATE_STATE};
  recorder_->Do([barrier](IDeviceContext* context) mutable { context->TransitionResourceStates(1, &barrier); });
  in_read_state_ = true;
}

}  // namespace native_x_renderer

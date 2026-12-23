// Developer aid (BF_DEV_TOOLS builds, Windows): BF_DEV_PROFILE=<start s>,<seconds> samples where every thread of the
// process is, about 1000 times a second for <seconds> from <start s> after launch, then logs the busiest threads
// (by name) and, for each, the functions it was in most (DbgHelp, from the PDBs beside the modules: bf1943.pdb and
// rexgpu-bfnative.pdb; functions in modules without one show as module+offset). For finding where frame time goes.
//
// BF_DEV_PROFILE=load,<seconds>: from when a join's loading screen is up (load+<s>: that many seconds later).
// BF_DEV_PROFILE=<start s>,<seconds>,<ms>: also the samples taken during frames longer than <ms> (from one of the
// game's swaps to the next: frame_stats.cpp), by function and by call chain (the five innermost frames), to see what a
// thread did in the long frames alone (a stall of the game's thread, or the renderer waiting in its present).
// BF_DEV_PROFILE_INCLUSIVE=1: also, for the busiest six threads, each function's share with its callees counted in
// (the whole stack walked, 32 frames) and the callers of the busiest functions, two levels up (perf-1219).

#if defined(BF_DEV_TOOLS) && defined(_WIN32)

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <timeapi.h>
#include <tlhelp32.h>

#include <rex/logging.h>
#include "compat/sdk_module.h"

namespace bf1943 {
bool LoadingScreenShown();  // auto_join.cpp: the level's loading screen is up after a join's load began
}

namespace {

using Clock = std::chrono::steady_clock;

// Long frames (BF_DEV_PROFILE's third value): from the swap before to the swap that ended them.
std::atomic<double> g_hitch_ms{0};
std::mutex g_windows_mutex;
std::vector<std::pair<Clock::time_point, Clock::time_point>> g_windows;
uint32_t g_long_frames = 0;
double g_long_frames_ms = 0;

std::string ThreadName(HANDLE h, DWORD id) {
  using GetDescription = HRESULT(WINAPI*)(HANDLE, PWSTR*);
  static auto get = reinterpret_cast<GetDescription>(
      GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription"));
  std::string name;
  PWSTR w = nullptr;
  if (get && SUCCEEDED(get(h, &w)) && w) {
    for (const wchar_t* p = w; *p; ++p) name += char(*p < 128 ? *p : '?');
    LocalFree(w);
  }
  return name.empty() ? "thread " + std::to_string(id) : name + " (" + std::to_string(id) + ")";
}

// The game, the runtime and the GPU plugins: where a wait's caller is worth naming.
bool IsOurs(DWORD64 image) {
  // (SDK v0.11+: the runtime is several modules; rexruntime.dll is gone.)
  static const DWORD64 ours[] = {DWORD64(GetModuleHandleW(nullptr)), DWORD64(bf1943::SdkModule("rexkernel")),
                                 DWORD64(bf1943::SdkModule("rexxam")), DWORD64(bf1943::SdkModule("rexbase")),
                                 DWORD64(bf1943::SdkModule("rexppc")), DWORD64(bf1943::SdkModule("rexapu")),
                                 DWORD64(bf1943::SdkModule("rexgpu-xenos-bfnative")),
                                 DWORD64(bf1943::SdkModule("rexgpu-xenos-vulkan"))};
  for (DWORD64 m : ours)
    if (m && m == image) return true;
  return false;
}

// A sample kept for the long frames: when, and the innermost frames' addresses.
struct Sample {
  Clock::time_point t;
  std::array<DWORD64, 5> chain{};
};

struct Thread {
  HANDLE handle;
  std::string name;
  std::unordered_map<DWORD64, uint32_t> pcs;
  std::unordered_map<DWORD64, uint32_t> callers;  // waits: the first frame up the stack in our own modules
  uint32_t samples = 0;
  std::deque<Sample> recent;  // the last two seconds' samples (long frames only)
  std::unordered_map<DWORD64, uint32_t> hitch_pcs;
  std::map<std::array<DWORD64, 5>, uint32_t> hitch_chains;
  uint32_t hitch_samples = 0;
  // BF_DEV_PROFILE_INCLUSIVE=1 (perf-1219): every function on the stack (by its start), once a sample, and each
  // function's callers (callee start, caller start): where a thread's time goes with what it calls counted in.
  std::unordered_map<DWORD64, uint32_t> inclusive;
  std::unordered_map<DWORD64, uint32_t> self_fn;
  struct Edge {
    DWORD64 callee = 0, caller = 0;
    uint32_t n = 0;
  };
  std::unordered_map<DWORD64, Edge> edges;
  uint64_t cpu_start = 0;  // its CPU time when the window began (100 ns units)
  double cpu_share = 0;    // its CPU time over the first second, a share of one processor
};

uint64_t CpuTime(HANDLE h) {
  FILETIME c{}, e{}, k{}, u{};
  if (!GetThreadTimes(h, &c, &e, &k, &u)) return 0;
  return (uint64_t(k.dwHighDateTime) << 32 | k.dwLowDateTime) + (uint64_t(u.dwHighDateTime) << 32 | u.dwLowDateTime);
}

void Run(double start, double seconds, double hitch_ms) {
  if (start < 0) {  // "load": from the moment the level's loading screen is up (a join's load), plus -start-1 s
    while (!bf1943::LoadingScreenShown()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    start = -start - 1;
    REXLOG_INFO("BF profile: the loading screen is up");
  }
  std::this_thread::sleep_for(std::chrono::duration<double>(start));
  g_hitch_ms = hitch_ms;
  const DWORD self = GetCurrentThreadId(), pid = GetCurrentProcessId();
  std::map<DWORD, Thread> threads;
  auto refresh = [&] {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te{sizeof(te)};
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
      if (te.th32OwnerProcessID != pid || te.th32ThreadID == self || threads.count(te.th32ThreadID)) continue;
      HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE,
                            te.th32ThreadID);
      if (h) threads[te.th32ThreadID] = {h, ThreadName(h, te.th32ThreadID)};
    }
    CloseHandle(snap);
  };
  refresh();
  // A second of CPU times first: only the threads that are busy get sampled (pausing every thread each round was too
  // slow to sample often).
  for (auto& [id, t] : threads) t.cpu_start = CpuTime(t.handle);
  std::this_thread::sleep_for(std::chrono::seconds(1));
  std::string shares;
  // BF_DEV_PROFILE_MIN=<percent>: the threads sampled use at least that much of a processor (default 5; lower for an
  // idle server, whose small costs are spread over many threads).
  static const double min_share = [] {
    const char* v = std::getenv("BF_DEV_PROFILE_MIN");
    return v && *v ? std::atof(v) / 100.0 : 0.05;
  }();
  for (auto& [id, t] : threads) {
    t.cpu_share = (CpuTime(t.handle) - t.cpu_start) / 1e7;
    if (t.cpu_share >= min_share) shares += fmt::format("\n    {:5.1f}%  {}", t.cpu_share * 100, t.name);
  }
  for (auto it = threads.begin(); it != threads.end();) {
    if (it->second.cpu_share < min_share) CloseHandle(it->second.handle), it = threads.erase(it);
    else ++it;
  }
  REXLOG_INFO("BF profile: threads using {:.1f}% of a processor or more over a second:{}", min_share * 100, shares);
  REXLOG_INFO("BF profile: sampling {} threads for {:.0f} s", threads.size(), seconds);
  static const bool inclusive = [] {
    const char* v = std::getenv("BF_DEV_PROFILE_INCLUSIVE");
    return v && *v == '1';
  }();
  timeBeginPeriod(1);
  const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  uint32_t rounds = 0;
  while (std::chrono::steady_clock::now() < end) {
    ++rounds;
    for (auto& [id, t] : threads) {
      if (SuspendThread(t.handle) == DWORD(-1)) continue;
      CONTEXT c{};
      c.ContextFlags = CONTEXT_FULL;
      if (GetThreadContext(t.handle, &c)) {
        // A thread that is waiting sits in a kernel call: counted under that function like any other, and its
        // stack walked (RtlVirtualUnwind) to the first frame in the game, the runtime or a GPU plugin.
        ++t.pcs[c.Rip];
        ++t.samples;
        Sample sample{Clock::now()};
        sample.chain[0] = c.Rip;
        bool caller_found = false;
        CONTEXT u = c;
        DWORD64 seen[32];
        int seen_count = 0;
        DWORD64 below = 0;  // the function the previous (inner) frame was in
        for (int depth = 0; depth < (inclusive ? 32 : 24); ++depth) {
          DWORD64 image = 0;
          PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(u.Rip, &image, nullptr);
          if (depth > 0 && depth < 5) sample.chain[depth] = u.Rip;
          if (inclusive) {
            const DWORD64 start = fn ? image + fn->BeginAddress : u.Rip;
            if (!depth) ++t.self_fn[start];
            bool again = false;
            for (int k = 0; k < seen_count; ++k) again |= seen[k] == start;
            if (!again && seen_count < 32) seen[seen_count++] = start, ++t.inclusive[start];
            if (below && below != start) {
              Thread::Edge& e = t.edges[below * 0x9E3779B97F4A7C15ull ^ start];
              e.callee = below, e.caller = start, ++e.n;
            }
            below = start;
          }
          if (depth > 0 && image && IsOurs(image) && !caller_found) {
            ++t.callers[u.Rip];
            caller_found = true;
          }
          if (caller_found && !inclusive && (hitch_ms <= 0 || depth >= 4)) break;
          if (!fn) {
            u.Rip = *reinterpret_cast<DWORD64*>(u.Rsp);
            u.Rsp += 8;
          } else {
            void* handler_data = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, u.Rip, fn, &u, &handler_data, &frame, nullptr);
          }
          if (!u.Rip) break;
        }
        if (hitch_ms > 0) t.recent.push_back(sample);
      }
      ResumeThread(t.handle);
    }
    if (hitch_ms > 0) {
      // Long frames that have ended: their samples tallied; samples older than two seconds dropped.
      std::vector<std::pair<Clock::time_point, Clock::time_point>> ended;
      {
        std::lock_guard lock(g_windows_mutex);
        ended.swap(g_windows);
      }
      for (auto& [id, t] : threads) {
        for (const auto& [from, to] : ended) {
          for (const Sample& s : t.recent) {
            if (s.t < from || s.t > to) continue;
            ++t.hitch_samples;
            ++t.hitch_pcs[s.chain[0]];
            ++t.hitch_chains[s.chain];
          }
        }
        const auto old = Clock::now() - std::chrono::seconds(2);
        while (!t.recent.empty() && t.recent.front().t < old) t.recent.pop_front();
      }
    }
    Sleep(1);
  }
  timeEndPeriod(1);
  g_hitch_ms = 0;
  REXLOG_INFO("BF profile: {} rounds", rounds);

  HANDLE process = GetCurrentProcess();
  SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
  SymInitialize(process, nullptr, TRUE);
  auto name_of = [&](DWORD64 pc) -> std::string {
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512];
    auto* sym = reinterpret_cast<SYMBOL_INFO*>(buffer);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen = 511;
    DWORD64 displacement = 0;
    if (SymFromAddr(process, pc, &displacement, sym)) return sym->Name;
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(pc), &module)) {
      char path[MAX_PATH] = {};
      GetModuleFileNameA(module, path, MAX_PATH);
      const char* file = std::strrchr(path, '\\');
      char text[64];
      std::snprintf(text, sizeof(text), "+%llx", static_cast<unsigned long long>(pc - DWORD64(module)));
      return std::string(file ? file + 1 : path) + text;
    }
    return "?";
  };
  std::vector<Thread*> order;
  for (auto& [id, t] : threads) order.push_back(&t);
  // The busiest first (every sampled thread has the same sample count): by their CPU share over the first second.
  std::sort(order.begin(), order.end(), [](Thread* a, Thread* b) { return a->cpu_share > b->cpu_share; });
  if (hitch_ms > 0) {
    REXLOG_INFO("BF profile: {} frames longer than {:.0f} ms ({:.0f} ms in all)", g_long_frames, hitch_ms,
                g_long_frames_ms);
    std::vector<Thread*> by_hitch = order;
    // Ties (every sampled thread is sampled each round) keep the busiest first, so the render thread is not dropped.
    std::stable_sort(by_hitch.begin(), by_hitch.end(),
                     [](Thread* a, Thread* b) { return a->hitch_samples > b->hitch_samples; });
    for (size_t i = 0; i < by_hitch.size() && i < 6; ++i) {
      Thread& t = *by_hitch[i];
      if (!t.hitch_samples) break;
      std::map<std::string, uint32_t> by_function;
      for (const auto& [pc, n] : t.hitch_pcs) by_function[name_of(pc)] += n;
      std::vector<std::pair<uint32_t, std::string>> top;
      for (const auto& [name, n] : by_function) top.push_back({n, name});
      std::sort(top.rbegin(), top.rend());
      std::string text;
      for (size_t k = 0; k < top.size() && k < 14; ++k)
        text += fmt::format("\n    {:5.1f}%  {}", 100.0 * top[k].first / t.hitch_samples, top[k].second);
      std::map<std::string, uint32_t> by_chain;
      for (const auto& [chain, n] : t.hitch_chains) {
        std::string s;
        for (DWORD64 pc : chain) {
          if (!pc) break;
          s += (s.empty() ? "" : " < ") + name_of(pc);
        }
        by_chain[s] += n;
      }
      std::vector<std::pair<uint32_t, std::string>> chains;
      for (const auto& [name, n] : by_chain) chains.push_back({n, name});
      std::sort(chains.rbegin(), chains.rend());
      text += "\n    call chains (innermost first):";
      for (size_t k = 0; k < chains.size() && k < 12; ++k)
        text += fmt::format("\n    {:5.1f}%  {}", 100.0 * chains[k].first / t.hitch_samples, chains[k].second);
      REXLOG_INFO("BF profile, long frames: {} ({} samples):{}", t.name, t.hitch_samples, text);
    }
  }
  for (size_t i = 0; i < order.size() && i < 12; ++i) {
    Thread& t = *order[i];
    std::map<std::string, uint32_t> by_function;
    for (const auto& [pc, n] : t.pcs) by_function[name_of(pc)] += n;
    std::vector<std::pair<uint32_t, std::string>> top;
    for (const auto& [name, n] : by_function) top.push_back({n, name});
    std::sort(top.rbegin(), top.rend());
    std::string text;
    for (size_t k = 0; k < top.size() && k < 14; ++k)
      text += fmt::format("\n    {:5.1f}%  {}", 100.0 * top[k].first / std::max(1u, t.samples), top[k].second);
    std::map<std::string, uint32_t> by_caller;
    for (const auto& [pc, n] : t.callers) by_caller[name_of(pc)] += n;
    std::vector<std::pair<uint32_t, std::string>> callers;
    for (const auto& [name, n] : by_caller) callers.push_back({n, name});
    std::sort(callers.rbegin(), callers.rend());
    if (!callers.empty()) text += "\n    called from (first frame in our modules):";
    for (size_t k = 0; k < callers.size() && k < 8; ++k)
      text += fmt::format("\n    {:5.1f}%  {}", 100.0 * callers[k].first / std::max(1u, t.samples), callers[k].second);
    if (inclusive && i < 6 && t.samples) {
      const double all = double(t.samples);
      std::vector<std::pair<uint32_t, DWORD64>> incl;
      for (const auto& [fn, n] : t.inclusive) incl.push_back({n, fn});
      std::sort(incl.rbegin(), incl.rend());
      text += "\n    inclusive (the function or what it calls):";
      for (size_t k = 0; k < incl.size() && k < 40; ++k) {
        const uint32_t self = t.self_fn.count(incl[k].second) ? t.self_fn[incl[k].second] : 0;
        text += fmt::format("\n    {:5.1f}% (self {:4.1f}%)  {}", 100.0 * incl[k].first / all, 100.0 * self / all,
                            name_of(incl[k].second));
      }
      std::vector<std::pair<uint32_t, DWORD64>> selfs;
      for (const auto& [fn, n] : t.self_fn) selfs.push_back({n, fn});
      std::sort(selfs.rbegin(), selfs.rend());
      // The busiest three threads' six busiest functions in our own code: their busiest instructions, as
      // module+offset (llvm-symbolizer --obj=<module> <offset> names the source line from the PDB beside it).
      if (i < 3) {
        text += "\n    busiest instructions of the busiest functions (module+offset):";
        size_t listed = 0;
        for (size_t k = 0; k < selfs.size() && listed < 6; ++k) {
          DWORD64 image = 0;
          if (!RtlLookupFunctionEntry(selfs[k].second, &image, nullptr) || !IsOurs(image)) continue;
          ++listed;
          std::vector<std::pair<uint32_t, DWORD64>> at;
          for (const auto& [pc, n] : t.pcs) {
            DWORD64 pc_image = 0;
            PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(pc, &pc_image, nullptr);
            if (f && pc_image + f->BeginAddress == selfs[k].second) at.push_back({n, pc});
          }
          std::sort(at.rbegin(), at.rend());
          text += fmt::format("\n    {:5.1f}%  {}:", 100.0 * selfs[k].first / all, name_of(selfs[k].second));
          // BF_DEV_PROFILE_PCS=<n>: that many instructions a function instead of 30 (perf-1219: to sum a large
          // function's samples by source line).
          static const size_t pcs_listed = [] {
            const char* v = std::getenv("BF_DEV_PROFILE_PCS");
            const long n = v ? std::strtol(v, nullptr, 10) : 0;
            return n > 0 ? size_t(n) : size_t(30);
          }();
          for (size_t j = 0; j < at.size() && j < pcs_listed; ++j) {
            HMODULE module = nullptr;
            char path[MAX_PATH] = {};
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCWSTR>(at[j].second), &module))
              GetModuleFileNameA(module, path, MAX_PATH);
            const char* file = std::strrchr(path, '\\');
            text += fmt::format("\n            {:5.2f}%  {}+0x{:x}", 100.0 * at[j].first / all, file ? file + 1 : path,
                                at[j].second - DWORD64(module));
          }
        }
      }
      std::unordered_map<DWORD64, std::vector<std::pair<uint32_t, DWORD64>>> callers_of;
      for (const auto& [key, e] : t.edges) callers_of[e.callee].push_back({e.n, e.caller});
      // Who calls the busiest functions (self time), and who calls those callers: two levels.
      text += "\n    callers of the busiest (self) functions:";
      for (size_t k = 0; k < selfs.size() && k < 16; ++k) {
        text += fmt::format("\n    {:5.1f}%  {}", 100.0 * selfs[k].first / all, name_of(selfs[k].second));
        auto found = callers_of.find(selfs[k].second);  // (find, never [], so no list moves while one is read)
        if (found == callers_of.end()) continue;
        auto& list = found->second;
        std::sort(list.rbegin(), list.rend());
        for (size_t j = 0; j < list.size() && j < 4; ++j) {
          text += fmt::format("\n            {:5.1f}% < {}", 100.0 * list[j].first / all, name_of(list[j].second));
          auto above = callers_of.find(list[j].second);
          if (above == callers_of.end()) continue;
          auto& up = above->second;
          std::sort(up.rbegin(), up.rend());
          for (size_t m = 0; m < up.size() && m < 2; ++m)
            text += fmt::format("\n                    {:5.1f}% < {}", 100.0 * up[m].first / all, name_of(up[m].second));
        }
      }
    }
    REXLOG_INFO("BF profile: {} ({:.0f}% busy, {} samples):{}", t.name, t.cpu_share * 100, t.samples, text);
  }
  for (auto& [id, t] : threads) CloseHandle(t.handle);
}

struct Starter {
  Starter() {
    const char* v = std::getenv("BF_DEV_PROFILE");
    if (!v || !*v) return;
    // "load" or "load+<s>" as the start: when the loading screen comes up (or that many seconds after), to profile
    // a level's load.
    const double start = std::strncmp(v, "load", 4) == 0 ? -1.0 - (v[4] == '+' ? std::atof(v + 5) : 0.0) : std::atof(v);
    const char* comma = std::strchr(v, ',');
    const double seconds = comma ? std::atof(comma + 1) : 10.0;
    const char* comma2 = comma ? std::strchr(comma + 1, ',') : nullptr;
    const double hitch_ms = comma2 ? std::atof(comma2 + 1) : 0.0;
    std::thread([start, seconds, hitch_ms] { Run(start, seconds, hitch_ms); }).detach();
  }
} g_starter;

}  // namespace

namespace bf1943 {
// Each of the game's swaps (frame_stats.cpp): a frame longer than BF_DEV_PROFILE's third value is a window whose
// samples the profiler tallies.
void DevProfileFrame() {
  static Clock::time_point last{};
  const double hitch_ms = g_hitch_ms.load(std::memory_order_relaxed);
  const auto now = Clock::now();
  if (hitch_ms > 0 && last != Clock::time_point{}) {
    const double ms = std::chrono::duration<double, std::milli>(now - last).count();
    if (ms > hitch_ms) {
      std::lock_guard lock(g_windows_mutex);
      g_windows.push_back({last, now});
      ++g_long_frames;
      g_long_frames_ms += ms;
    }
  }
  last = now;
}
}  // namespace bf1943

#endif  // BF_DEV_TOOLS && _WIN32

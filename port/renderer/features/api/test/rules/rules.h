// What the checking layer knows of a picture or a buffer and of the barriers that touch it (layer.cpp has the calls).
#pragma once
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <execinfo.h>
#include <unistd.h>
#endif

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace rules {

using Stages = VkPipelineStageFlags;
using Access = VkAccessFlags;

constexpr Access kWrites = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                           VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                           VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
constexpr Access kReads = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_INDEX_READ_BIT |
                          VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT |
                          VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT |
                          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                          VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_HOST_READ_BIT | VK_ACCESS_MEMORY_READ_BIT;
// The graphics stages in their order in the pipeline.
constexpr Stages kOrder[] = {VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                             VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT,
                             VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT, VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT,
                             VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
constexpr Stages kGraphics = 0x7FE;
constexpr Stages kAll = kGraphics | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT;
constexpr Stages kDepthStages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;

// The stages a mask names, without those that come before or after them.
inline Stages named(Stages s) {
  if (s & VK_PIPELINE_STAGE_ALL_COMMANDS_BIT) return kAll;
  if (s & VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT) s |= kGraphics;
  return s & kAll;
}
// The stages that a barrier waits for, and those that wait for it.
inline Stages before(Stages s) {
  if (s & (VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT)) return kAll;
  s = named(s);
  if (s & VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT) s |= VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;  // a dispatch reads its counts first
  bool on = false;
  for (size_t i = std::size(kOrder); i-- > 0;) {
    on = on || (s & kOrder[i]);
    if (on) s |= kOrder[i];
  }
  return s;
}
inline Stages after(Stages s) {
  if (s & (VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT)) return kAll;
  s = named(s);
  bool on = false;
  for (const Stages one : kOrder) {
    on = on || (s & one);
    if (on) s |= one;
  }
  return s & VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT ? s | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : s;
}
inline Access wide(Access a) {
  if (a & VK_ACCESS_MEMORY_READ_BIT) a |= kReads;
  if (a & VK_ACCESS_MEMORY_WRITE_BIT) a |= kWrites;
  return a;
}
// The access that stages can make.
inline Access possible(Stages s) {
  s = named(s);
  if (s == kAll) return ~0u;
  Access a = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  constexpr Stages kShaders = 0xF8 & ~VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  if (s & (kShaders | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT))
    a |= VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_UNIFORM_READ_BIT;
  if (s & VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT) a |= VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
  if (s & VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT) a |= VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
  if (s & VK_PIPELINE_STAGE_VERTEX_INPUT_BIT) a |= VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
  if (s & VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT)
    a |= VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  if (s & kDepthStages) a |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
  if (s & VK_PIPELINE_STAGE_TRANSFER_BIT) a |= VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  if (s & VK_PIPELINE_STAGE_HOST_BIT) a |= VK_ACCESS_HOST_READ_BIT | VK_ACCESS_HOST_WRITE_BIT;
  return a;
}

inline const char* layout_name(VkImageLayout l) {
  switch (l) {
    case VK_IMAGE_LAYOUT_UNDEFINED: return "UNDEFINED";
    case VK_IMAGE_LAYOUT_GENERAL: return "GENERAL";
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL: return "COLOR_ATTACHMENT";
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL: return "DEPTH_STENCIL_ATTACHMENT";
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL: return "DEPTH_STENCIL_READ_ONLY";
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: return "SHADER_READ_ONLY";
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: return "TRANSFER_SRC";
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: return "TRANSFER_DST";
    case VK_IMAGE_LAYOUT_PREINITIALIZED: return "PREINITIALIZED";
    case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR: return "PRESENT_SRC";
    case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL: return "DEPTH_ATTACHMENT";
    case VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL: return "DEPTH_READ_ONLY";
    case VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL: return "READ_ONLY";
    case VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL: return "ATTACHMENT";
    default: return "another layout";
  }
}

// The callers of the function that asks, without that function itself.
template <size_t N>
size_t callers(void* (&at)[N]) {
#ifdef _WIN32
  return CaptureStackBackTrace(1, N, at, nullptr);
#else
  const int n = backtrace(at, N) - 1;
  if (n > 0) std::memmove(at, at + 1, size_t(n) * sizeof(at[0]));
  return size_t(n > 0 ? n : 0);
#endif
}
// The file of the program or library that a place in the code lies in, and where in memory that begins. Empty: in none.
inline std::string module_of(void* place, const char** begins) {
#ifdef _WIN32
  HMODULE module = nullptr;
  char path[MAX_PATH] = "";
  if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         static_cast<const char*>(place), &module))
    GetModuleFileNameA(module, path, sizeof(path));
  *begins = reinterpret_cast<const char*>(module);
  const std::string whole = path;
#else
  Dl_info info{};
  if (!dladdr(place, &info) || !info.dli_fname) return {};
  *begins = static_cast<const char*>(info.dli_fbase);
  const std::string whole = info.dli_fname;
#endif
  return whole.substr(whole.find_last_of("/\\") + 1);
}
inline unsigned long process_number() {
#ifdef _WIN32
  return GetCurrentProcessId();
#else
  return static_cast<unsigned long>(getpid());
#endif
}

// Where a call came from: the callers' places in their modules, each chain once.
struct Traces {
  std::map<std::vector<void*>, uint32_t> known;
  std::vector<std::vector<void*>> all{{}};
  __attribute__((noinline)) uint32_t here() {
    void* at[15];
    const size_t n = callers(at);
    std::vector<void*> key(at, at + n);
    const auto [it, fresh] = known.emplace(key, uint32_t(all.size()));
    if (fresh) all.push_back(std::move(key));
    return it->second;
  }
  std::string text(uint32_t id) const {
    std::string out;
    for (void* p : all[id]) {
      const char* begins = nullptr;
      const std::string name = module_of(p, &begins);
      if (name.empty() || name == "bf_rules.dll" || name == "bf_rules.so" || name == "vulkan-1.dll" || name == "VULKAN-1.dll" ||
          name.starts_with("libvulkan.so"))
        continue;
      char offset[24];
      std::snprintf(offset, sizeof(offset), "+0x%llx", static_cast<unsigned long long>(static_cast<const char*>(p) - begins));
      out += (out.empty() ? "" : ";") + name + offset;
    }
    return out;
  }
};

struct Scope {
  Stages stages;
  Access access;
};

// One level of one layer of a picture, or a piece of a buffer that one command wrote.
struct Part {
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  bool written = false;    // something was written, or a barrier changed its layout: what comes after must wait
  bool content = false;    // it holds something
  bool lost = false;       // it did, before a barrier from UNDEFINED
  bool available = false;  // the last write is out of the caches of its stages
  bool target = false;     // the last write was a render target's
  uint32_t trace = 0;      // who wrote or changed it last
  Stages stages = 0;       // of the last write, 0 a change of the layout
  Access access = 0;
  VkImageAspectFlags aspects = 0;  // what the last write wrote of it, 0 everything
  Stages chain = 0;        // the stages that run after it for certain
  Scope visible[8] = {};
  uint32_t visible_count = 0;
  Stages open_reads = 0;   // stages that have read it and that no barrier has waited for
  uint64_t barriers = 0;   // how many of the barriers for everything it has seen
  uint64_t submit = 0, read_submit = 0;  // which submit wrote it last, and which read it

  // Those stages see it with that access now. Barriers of the same kind one after the other are one entry.
  void see(Stages stages, Access access) {
    for (uint32_t i = 0; i < visible_count; ++i) {
      if (visible[i].stages == stages) return void(visible[i].access |= access);
      if (visible[i].access == access) return void(visible[i].stages |= stages);
    }
    if (visible_count < std::size(visible)) visible[visible_count++] = {stages, access};
  }
  void barrier(Stages src, Access src_access, Stages dst, Access dst_access) {
    const Stages first = before(src), second = after(dst);
    if (written) {
      const bool direct = stages && !(stages & ~first), chained = (chain & first) != 0;
      if (direct && !(stages & ~named(src)) && !(access & ~wide(src_access))) available = true;
      if (direct || chained) {
        chain |= second;
        if (available && dst_access) see(named(dst), wide(dst_access));
      }
    }
    open_reads &= ~first;
  }
  // A command writes it: what was known of the write before is over.
  void write(Stages by, Access what, uint32_t from) {
    written = content = true, lost = available = target = false, trace = from;
    stages = by, access = what, chain = 0, visible_count = 0, open_reads = 0;
  }
  // Whether every one of the stages sees the last write with the access it can make itself.
  bool seen_by(Stages by, Access what) const {
    for (Stages rest = by; rest; rest &= rest - 1) {
      const Stages one = rest & (~rest + 1);
      Access got = 0;
      for (uint32_t i = 0; i < visible_count; ++i)
        if (visible[i].stages & one) got |= visible[i].access;
      if (what & possible(one) & ~got) return false;
    }
    return true;
  }
};

// A picture or a buffer: where it was made, its name, whether it was destroyed.
struct Thing {
  uint32_t trace = 0;
  bool dead = false;
  std::string name;
  virtual std::string text() const = 0;

 protected:
  ~Thing() = default;
};

struct Image final : Thing {
  VkImageCreateInfo info{};
  bool shown = false;  // of a swap chain
  std::vector<Part> parts;
  uint32_t mips() const { return std::max(info.mipLevels, 1u); }
  uint32_t layers() const { return std::max(info.arrayLayers, 1u); }
  VkImageSubresourceRange within(VkImageSubresourceRange r) const {
    if (info.imageType == VK_IMAGE_TYPE_3D) r.baseArrayLayer = 0, r.layerCount = 1;
    r.baseMipLevel = std::min(r.baseMipLevel, mips() - 1);
    r.baseArrayLayer = std::min(r.baseArrayLayer, layers() - 1);
    r.levelCount = std::min(r.levelCount, mips() - r.baseMipLevel);
    r.layerCount = std::min(r.layerCount, layers() - r.baseArrayLayer);
    return r;
  }
  std::string text() const override {
    char line[220];
    std::snprintf(line, sizeof(line), "%s%ux%u%s format %d, %u mips, %u layers, %u samples, usage 0x%x%s%s",
                  shown ? "the window's " : "", info.extent.width, info.extent.height, info.extent.depth > 1 ? " deep" : "",
                  int(info.format), mips(), layers(), unsigned(info.samples), info.usage, name.empty() ? "" : ", ",
                  name.c_str());
    return line;
  }
};

struct Buffer final : Thing {
  VkDeviceSize size = 0;
  VkBufferUsageFlags usage = 0;
  struct Written {
    VkDeviceSize begin, end;
    Part part;
  };
  struct Reader {
    VkDeviceSize begin, end;
    Stages stages;  // those that no barrier has waited for
    uint32_t trace;
    uint64_t barriers, submit;
  };
  std::vector<Written> written;
  std::vector<Reader> readers;
  // Whether the card can write it at all. The others (staging, rings of constants) are the processor's.
  bool cards() const { return usage & (VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT); }
  std::string text() const override {
    char line[160];
    std::snprintf(line, sizeof(line), "a buffer of %llu bytes, usage 0x%x%s%s", static_cast<unsigned long long>(size), usage,
                  name.empty() ? "" : ", ", name.c_str());
    return line;
  }
};

enum class Does : uint8_t { kUse, kChange, kDrop, kAll };
// What a recorded command does to a picture (kDrop: a pass that does not keep it), or a barrier that is for everything.
struct Event {
  Does does;
  bool target = false, whole = false;  // a render target; whole: what was in it does not matter
  bool in_place = false;               // the pass reads each pixel of this target before it writes it
  const char* what = "";
  Image* image = nullptr;
  VkImageSubresourceRange range{};
  Buffer* buffer = nullptr;  // in place of a picture, with its bytes
  VkDeviceSize begin = 0, end = 0;
  VkImageLayout from = VK_IMAGE_LAYOUT_UNDEFINED, to = VK_IMAGE_LAYOUT_UNDEFINED;  // a use: `from` is what it names
  Stages stages = 0, dst = 0;
  Access access = 0, dst_access = 0;
  uint32_t trace = 0;
};

// The faults, each kind at each place once, and what the program did.
struct Report {
  struct Finding {
    uint64_t count = 0;
    std::string kind, text, image;
    uint32_t image_trace = 0, trace = 0, earlier = 0;
  };
  std::map<std::string, Finding> findings;
  std::map<std::string, uint64_t> inventory;
  uint64_t submits = 0, events = 0, draws = 0, frames = 0, pictures = 0;
  std::string path;
  Traces traces;

  void found(const char* kind, const Thing* image, uint32_t trace, uint32_t earlier, const char* format, ...) {
    char text[400], key[700];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    std::snprintf(key, sizeof(key), "%s|%u|%u|%u|%s", kind, image ? image->trace : 0, trace, earlier, text);
    if (findings.size() > 3000 && !findings.count(key)) return;
    Finding& f = findings[key];
    if (f.count++) return;
    f.kind = kind, f.text = text, f.trace = trace, f.earlier = earlier;
    if (image) f.image = image->text(), f.image_trace = image->trace;
  }
  void write() const {
    if (path.empty()) return;
    FILE* f = std::fopen((path + ".new").c_str(), "wb");
    if (!f) return;
    using Big = unsigned long long;
    std::fprintf(f, "submits\t%llu\nframes\t%llu\nevents\t%llu\ndraws\t%llu\npictures\t%llu\n", Big(submits), Big(frames),
                 Big(events), Big(draws), Big(pictures));
    for (const auto& [what, count] : inventory) std::fprintf(f, "has\t%llu\t%s\n", Big(count), what.c_str());
    for (const auto& [key, x] : findings)
      std::fprintf(f, "found\t%s\t%llu\t%s\t%s\t%s\t%s\t%s\n", x.kind.c_str(), Big(x.count), x.text.c_str(), x.image.c_str(),
                   traces.text(x.image_trace).c_str(), traces.text(x.trace).c_str(), traces.text(x.earlier).c_str());
    std::fclose(f);
    std::error_code none;
    std::filesystem::rename(path + ".new", path, none);  // takes the place of the old one on both systems
  }
};

// Goes over the submitted commands in their order.
struct Order {
  Report& report;
  std::vector<Event> barriers;  // those for everything
  // The submit that is gone over, and the last one that the program knows the card has ended: it waited for it or asked.
  uint64_t submit = 0, done = 0;
  // What was done so many barriers ago is over on every card. Buffers are cut into many more parts than pictures.
  static constexpr size_t kOver = 2000, kBufferOver = 400;

  void catch_up(Part& p, size_t over = kOver) const {
    if (barriers.size() - p.barriers > over) p.written = false, p.open_reads = 0, p.barriers = barriers.size();
    for (; p.barriers < barriers.size(); ++p.barriers) {
      const Event& e = barriers[p.barriers];
      p.barrier(e.stages, e.access, e.dst, e.dst_access);
    }
    if (p.submit <= done) p.written = false;
    if (p.read_submit <= done) p.open_reads = 0;
  }

  void use(const Event& e, Part& p) {
    const Image* i = e.image;
    const Access reads = e.access & kReads, writes = e.access & kWrites;
    if (e.from != p.layout && !(e.from == VK_IMAGE_LAYOUT_UNDEFINED && e.whole)) {
      report.found("layout", i, e.trace, p.trace, "%s names %s, the picture is in %s", e.what, layout_name(e.from),
                   layout_name(p.layout));
      p.layout = e.from;  // said once, not again at each later use
    }
    if (reads && !e.whole) {
      if (e.target && (p.lost || !p.content))
        report.found("load", i, e.trace, p.trace, "%s asks for what was in it before, and there is nothing", e.what);
      else if (p.lost) report.found("lost", i, e.trace, p.trace, "%s reads what may be gone: a barrier from UNDEFINED, or a pass that did not keep it", e.what);
      else if (!p.content && !i->shown) report.found("unwritten", i, e.trace, p.trace, "%s reads what nobody has written", e.what);
      p.lost = false, p.content = true;
    }
    // The depth and the stencil of one picture are apart: a copy for each needs no barrier between them.
    if (p.written && p.aspects && !(p.aspects & e.range.aspectMask)) {
      if (writes) p.aspects |= e.range.aspectMask, p.stages |= e.stages, p.access |= writes, p.trace = e.trace;
      else p.open_reads |= e.stages, p.read_submit = submit;
      return;
    }
    const bool again = e.target && p.target && !(p.stages & ~(e.stages | kDepthStages));
    if (p.written) {
      const bool ordered = p.available && !(e.stages & ~p.chain);
      if (again && !ordered) {
        report.found("targets", i, e.trace, p.trace, "%s draws into a target again without a barrier", e.what);
      } else if (!again && reads && !e.whole && !p.seen_by(e.stages, reads)) {
        report.found("race", i, e.trace, p.trace, "%s (stages 0x%x, access 0x%x) reads what stages 0x%x, access 0x%x wrote: no barrier for it",
                     e.what, e.stages, reads, p.stages, p.access);
      } else if (!again && writes && !ordered) {
        report.found("race", i, e.trace, p.trace, "%s (stages 0x%x, access 0x%x) writes over what stages 0x%x, access 0x%x wrote: no barrier for it",
                     e.what, e.stages, writes, p.stages, p.access);
      }
    }
    if (writes) {
      if (p.open_reads & ~(e.stages | (e.in_place ? Stages(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT) : 0)) && !again)
        report.found("race", i, e.trace, p.trace, "%s (stages 0x%x) writes over what stages 0x%x may still read", e.what, e.stages,
                     p.open_reads);
      p.write(e.stages, writes, e.trace), p.aspects = e.range.aspectMask, p.target = e.target, p.submit = submit;
    } else {
      p.open_reads |= e.stages, p.read_submit = submit;
    }
  }

  void change(const Event& e, Part& p) {
    const Image* i = e.image;
    if (e.from != VK_IMAGE_LAYOUT_UNDEFINED && e.from != p.layout) {
      report.found("layout", i, e.trace, p.trace, "%s from %s to %s, the picture is in %s", e.what, layout_name(e.from),
                   layout_name(e.to), layout_name(p.layout));
      p.layout = e.from;
    }
    if (e.from == e.to) return p.barrier(e.stages, e.access, e.dst, e.dst_access);
    // The change of the layout reads and writes the picture itself.
    const Stages first = before(e.stages);
    const bool waits = !(p.stages & ~first) && (p.available || !(p.access & ~wide(e.access)));
    if (p.written && p.stages && !waits && !(p.available && p.chain & first))
      report.found("race", i, e.trace, p.trace, "%s from %s to %s (stages 0x%x, access 0x%x) does not wait for what stages 0x%x, access 0x%x wrote",
                   e.what, layout_name(e.from), layout_name(e.to), e.stages, e.access, p.stages, p.access);
    if (p.open_reads & ~first)
      report.found("race", i, e.trace, p.trace, "%s from %s to %s (stages 0x%x) does not wait for the reads of stages 0x%x", e.what,
                   layout_name(e.from), layout_name(e.to), e.stages, p.open_reads);
    if (e.from == VK_IMAGE_LAYOUT_UNDEFINED && p.content) p.lost = true, p.content = false;
    p.layout = e.to, p.written = p.available = true, p.target = false, p.trace = e.trace, p.stages = 0, p.access = 0;
    p.aspects = 0, p.submit = submit;
    p.chain = after(e.dst), p.visible_count = 0, p.open_reads = 0;
    if (e.dst_access) p.visible[p.visible_count++] = {named(e.dst), wide(e.dst_access)};
  }

  // Whether something may still read it, after the barriers since.
  bool open(Buffer::Reader& r) const {
    if (barriers.size() - r.barriers > kBufferOver || r.submit <= done) r.stages = 0;
    for (; r.stages && r.barriers < barriers.size(); ++r.barriers) r.stages &= ~before(barriers[r.barriers].stages);
    return r.stages != 0;
  }
  void tidy(Buffer& b) const {
    std::erase_if(b.written, [this](Buffer::Written& w) { return catch_up(w.part, kBufferOver), !w.part.written; });
    std::erase_if(b.readers, [this](Buffer::Reader& r) { return !open(r); });
  }
  // A barrier for a buffer alone.
  void change_buffer(const Event& e) const {
    for (Buffer::Written& w : e.buffer->written) {
      if (w.begin >= e.end || w.end <= e.begin) continue;
      catch_up(w.part, kBufferOver);
      w.part.barrier(e.stages, e.access, e.dst, e.dst_access);
    }
  }
  void use_buffer(const Event& e) {
    Buffer& b = *e.buffer;
    const Access reads = e.access & kReads, writes = e.access & kWrites;
    for (Buffer::Written& w : b.written) {
      if (w.begin >= e.end || w.end <= e.begin) continue;
      Part& p = w.part;
      catch_up(p, kBufferOver);
      if (!p.written) continue;
      if (reads && !p.seen_by(e.stages, reads))
        report.found("race", &b, e.trace, p.trace, "%s (stages 0x%x, access 0x%x) reads what stages 0x%x, access 0x%x wrote: no barrier for it",
                     e.what, e.stages, reads, p.stages, p.access);
      else if (writes && !(p.available && !(e.stages & ~p.chain)))
        report.found("race", &b, e.trace, p.trace, "%s (stages 0x%x, access 0x%x) writes over what stages 0x%x, access 0x%x wrote: no barrier for it",
                     e.what, e.stages, writes, p.stages, p.access);
    }
    if (writes) {
      tidy(b);
      for (const Buffer::Reader& r : b.readers)
        if (r.begin < e.end && r.end > e.begin && r.stages & ~e.stages)
          report.found("race", &b, e.trace, r.trace, "%s (stages 0x%x) writes over what stages 0x%x may still read", e.what, e.stages, r.stages);
      std::vector<Buffer::Written> rest;  // what the new write leaves of those before
      for (Buffer::Written& w : b.written) {
        if (w.begin < e.begin) rest.push_back({w.begin, std::min(w.end, e.begin), w.part});
        if (w.end > e.end) rest.push_back({std::max(w.begin, e.end), w.end, w.part});
      }
      Part p;
      p.barriers = barriers.size(), p.submit = submit, p.write(e.stages, writes, e.trace);
      rest.push_back({e.begin, e.end, p});
      b.written = std::move(rest);
    }
    if (reads) {
      for (Buffer::Reader& r : b.readers)
        if (r.begin == e.begin && r.end == e.end && r.barriers == barriers.size()) {
          r.stages |= e.stages, r.trace = e.trace, r.submit = submit;
          return;
        }
      if (b.readers.size() > 64) tidy(b);
      b.readers.push_back({e.begin, e.end, e.stages, e.trace, barriers.size(), submit});
    }
  }

  void run(const std::vector<Event>& events) {
    for (const Event& e : events) {
      ++report.events;
      if (e.does == Does::kAll) {
        barriers.push_back(e);
        continue;
      }
      const Thing* thing = e.image ? static_cast<const Thing*>(e.image) : e.buffer;
      if (thing->dead) {
        report.found("gone", thing, e.trace, 0, "%s: it was destroyed before the submit", e.what);
        continue;
      }
      if (e.buffer) {
        e.does == Does::kChange ? change_buffer(e) : use_buffer(e);
        continue;
      }
      const VkImageSubresourceRange r = e.image->within(e.range);
      for (uint32_t layer = r.baseArrayLayer; layer < r.baseArrayLayer + r.layerCount; ++layer) {
        for (uint32_t mip = r.baseMipLevel; mip < r.baseMipLevel + r.levelCount; ++mip) {
          Part& p = e.image->parts[size_t(layer) * e.image->mips() + mip];
          catch_up(p);
          if (e.does == Does::kDrop) p.lost = true, p.content = false;
          else e.does == Does::kUse ? use(e, p) : change(e, p);
        }
      }
    }
  }
  // A semaphore's wait: everything before it is over, and those stages see it.
  void waited(Stages stages) {
    Event e{Does::kAll};
    e.stages = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, e.access = VK_ACCESS_MEMORY_WRITE_BIT;
    e.dst = stages, e.dst_access = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barriers.push_back(e);
  }
};

}  // namespace rules

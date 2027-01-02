// The draws of a whole process on our backend (task T-0041, item 7 of docs/renderer-draw.md "What is left"): one
// Vulkan device of our own and every piece of this folder made once, the game's draws, clears and resolves recorded
// in the order they are called, and a submit at each frame's end. The game glue (../game) and tests drive it. Nothing
// of the game, ReXGlue, NativeXRenderer or DiligentCore is used.
//
// The present is the caller's (task T-0210's Chain and Presenter, port/renderer/features/present). For it the session
// gives (task T-0220): a window surface on its own instance and device when the config names a window, the front
// buffer's view (front_buffer), the frame's command buffer (frame_commands), and the frame's submit with the waits and
// signals of a swap chain image (end_frame). For the features (task T-0221) it also gives the frame's command buffer
// (frame_commands), the resolve registry (resolved), the targets (targets), the draws (draws), the device, the
// allocator, and the point of each submit (SubmitListener). Host MSAA and the alpha to coverage setting (task T-0222)
// are read at the start (SessionConfig::msaa, alpha_to_coverage); a feature that reads or writes a target calls
// target_read or target_write first. Guest memory is read again where `announce` says it changed (T-0042's
// announcements, handed on by the glue). `frame_coherence` is a test mode: all of guest memory announced once at each
// frame's start, so every texture and vertex range a frame uses is read again at its first use in the frame.
//
// The shaders and pipelines a run needs are known before its first draw: open_pipelines makes those of Reborn's storage
// file, which its first start fills from the list Reborn ships, and which every run adds to (shaders/shader_store.h).
//
// Host C++20 with the Vulkan headers. Threads: one thread at a time.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <unordered_map>
#include <vector>

#include "../../backend/backend.h"
#include "../../backend/calls.h"
#include "../../resources/src/load.h"
#include "../../resources/src/ranges.h"
#include "../../shaders/driver_cache.h"
#include "../../shaders/prepared_set.h"
#include "../../shaders/shader_maker.h"
#include "../../shaders/shader_store.h"
#include "../../shaders/stored_pipeline.h"
#include "blit.h"
#include "clear.h"
#include "constant_buffers.h"
#include "geometry.h"
#include "given.h"
#include "host_clear.h"
#include "host_draw.h"
#include "host_resolve.h"
#include "host_textures.h"
#include "pipelines.h"
#include "primitives.h"
#include "program_cache.h"
#include "resolve.h"
#include "resolved_textures.h"
#include "samplers.h"
#include "tape.h"
#include "targets.h"
#include "texture_bindings.h"
#include "texture_sets.h"
#include "texture_views.h"
#include "vertex_resolves.h"
#include "vertex_writer.h"

namespace bf::render::draw {

struct SessionConfig {
  // A file of prepared shaders (prepared_set.h), or empty: every shader is made when a draw first asks for it, from the
  // game's microcode (shaders/shader_maker.h). With a file of the same translator the shaders it lacks are made so too.
  std::string set_path;
  float scale = 0.0f;            // the render scale; 0: the set's own (scale_x_bits of its configuration text), else 1
  float scale_y = 0.0f;          // the render scale downward when it is another than `scale`, as for a picture that is
                                 // not as wide as the game's; 0: `scale`, or the set's own when that is 0 too
  // With a temporal upscaler: the scale of what is drawn after it (Targets::set_full), 0 for none.
  float full_scale = 0.0f, full_scale_y = 0.0f;
  // The device is made with what the temporal upscalers want (DeviceConfig::libraries), so that one can start later. A
  // card that refuses such a device is asked again with the extensions of the chosen one alone, when there is a full
  // scale, and then for a plain one.
  bool upscalers = false;
  using MoreExtensions = std::function<void(VkInstance, VkPhysicalDevice, std::vector<std::string>&)>;
  MoreExtensions upscaler_extensions, chosen_extensions;
  // Without a file: the fetch constant whose shadow map the soft filter reads (Battlefield 1943's is 0), UINT32_MAX for
  // shaders with no soft filter.
  uint32_t soft_shadow_fetch_constant = 0;
  bool validation = false;       // the Khronos layer, when the PC has it
  int32_t device_index = -1;     // -1: chosen as the backend chooses
  bool frame_coherence = false;  // all of guest memory announced at each frame's start (above), a test mode
  // NativeXRenderer's D164, which Reborn's profile asks for and its cvar leaves on: a pixel shader that reads its pixel
  // position gets the host pixel's centre less one guest pixel.
  bool param_gen_texel_centre = true;
  bool buffer_coherence = false;  // DrawOptions::buffer_coherence (a test mode)
  bool hash_texture_loads = false;  // HostTextures::hash_loads (a diagnosis of the glue)
  bool vertex_resolves = true;  // NativeXRenderer's D140: resolves that draws read as vertices written to guest memory
  // NativeXRenderer's D155 (with vertex_resolves): the newest resolve of a texture written at the draw that first reads
  // it as vertices.
  bool first_vertex_resolves = true;
  // A submit after this many draws, so that the card begins a frame while the rest of it is recorded, and the upload
  // rings keep moving.
  uint32_t draws_per_submit = 512;
  // As long as the card still works at the submit before, only after this many: a new one would wait behind it, and each
  // costs our thread the state of a new command buffer and two calls into the kernel. 0: never more than the above.
  uint32_t draws_while_busy = 0;
  // The game's vertices and indices are copied in front of the submit that uses them, where no draw of it used that
  // memory before: a copy in its place ends the draws' render pass and makes the graphics card wait for them.
  bool copies_in_front = true;
  // The constants' ring (constant_buffers.h). It must hold what the frames in flight write, or the thread that draws
  // waits for the GPU inside a draw: Guadalcanal has about 2,300 draws a frame of up to 6 KiB each, and with 4 MiB it
  // waited 5.3 ms a frame.
  uint32_t constant_bytes = 64u << 20;
  // Threads that read the textures' texels from guest memory while the draws go on (load_workers.h). Whoever asks for
  // any must call finish_reads before the game may write again what the calls so far used, that is before one of its
  // fences passes. 0: a draw reads them itself, and everything is read when it returns.
  uint32_t load_workers = 0;
  uint64_t unused_frames = 3600;    // NativeXRenderer's D52: targets and resolved textures unused this long go
  uint32_t unused_ms = 0;           // and for no less than this time, when frames come faster (D74; 0: only the frames)
  uint64_t resolved_keep_bytes = uint64_t(384) << 20;  // and resolved textures that still hold their resolve, above
                                                       // this much (native_x_renderer_resolved_memory_mb, D96)
  // Host MSAA (task T-0222, targets.h): NativeXRenderer's native_x_renderer_msaa, the samples of the twins of the
  // targets of the output's size, 1 (none), 2 or 4, at the start (while playing: HostSession::set_msaa). 0: from the
  // environment, BF_DRAW_MSAA (the cvar's value), else 1, its default.
  int32_t msaa = 0;
  // The game's output size (NativeXRenderer's profile: Battlefield 1943's 1280x720): the guest size of the targets that
  // get a twin (T-0222), and what the shadow maps' rule tells shadow maps by (Targets::kind_for, D92, T-0223).
  uint32_t output_width = 1280, output_height = 720;
  // NativeXRenderer's native_x_renderer_alpha_to_coverage (D69, D114) is alpha_to_coverage below (T-0245), read at the
  // start: "auto" (a draw with alpha to coverage blends by alpha on a surface the game draws with MSAA, dithers on one it
  // draws at 1x), "blend" (every such draw blends) or "dither". BF_DRAW_ALPHA_TO_COVERAGE, when set, gives it.
  // The game window's native handles, as the SDK's WindowSDL gives them. With a window the session makes a surface on
  // its instance and its device with DeviceConfig::surface (a queue that presents to it, and VK_KHR_swapchain), so a
  // swap chain can be made on the session's device. WindowKind::kNone: no surface, as before.
  backend::Window window;
  bool share_pictures = false;  // DeviceConfig's: a game of a split screen
  // Task T-0245 (NativeXRenderer 0.4.8.7):
  // - compile_workers: pipelines made by worker threads (a draw whose pipeline is still compiling is skipped, D28);
  //   off: made on the draw's thread, as before. compile_threads and compile_threads_apu: their number
  //   (Pipelines' compile_threads: D135, D257, D262). The queued compiles are cancelled at destroy (N14).
  // - alpha_to_coverage: native_x_renderer_alpha_to_coverage, "blend" by default (N08); pipeline_state.h.
  // - nan_clip: the vertex shaders of a set made for it (configuration format 2 with clip_distance) clip vertices at
  //   NaN or past the largest value (N16, K16). Sets of format 1 never do.
  bool compile_workers = false;
  int32_t compile_threads = 0;
  int32_t compile_threads_apu = kCompileThreadsApu;
  std::string alpha_to_coverage = "blend";
  bool nan_clip = true;
  // The pixel shaders that know their textures (matched_pipelines.h). -1: from the environment, BF_RENDER_MATCH: 0 off,
  // 1 made behind the draws, 2 before the draw that asks (for tests), else off. The program has them on (bind_render.cpp).
  int32_t match = -1;
};

// What the driver of the features hears from the session before it records (features/game/driver.h; NativeXRenderer
// 0.4.8.12's own passes stand at the same places in ExecuteDraw, ExecuteClear and ExecuteResolve). At both calls the
// hook may record into HostSession::frame_commands and submit it (flush).
class SessionHook {
 public:
  virtual ~SessionHook() = default;
  // Before anything of a draw is recorded, once a draw. False leaves it out: nothing is recorded, and draw answers
  // DrawResult::kLeftOut.
  virtual bool draw_start(const DrawCall& call) = 0;
  // Before the depth of `target` is cleared: by a ClearF, after its colors' clears, or by a Resolve (`resolve`), after
  // its copy and its color's clear.
  virtual void depth_clear(Target& target, bool resolve) = 0;
};

class HostSession;

// Who knows the draws that come next: a recorded list being played, or a queue of calls.
class LookAhead {
 public:
  virtual ~LookAhead() = default;
  // A draw is about to wait for its pipeline. Asks (HostSession::ask) for the draws behind it, so that the workers make
  // their pipelines at the same time. It may ask for the same ones again: that costs a few look ups each.
  virtual void ahead(HostSession& session) = 0;
};

// How far the pipelines of the storage are (HostSession::open_pipelines).
struct StoredPipelines {
  bool open = false;  // the file takes what this run adds
  bf_shaders::ShaderStore::Found found = bf_shaders::ShaderStore::Found::kNothing;
  bf_shaders::CacheOwner cache = bf_shaders::CacheOwner::kNone;  // whose the driver's results on disk were
  bool with_results = true;  // this run reads and writes that file (HostSession::wants_results)
  uint32_t shaders = 0, translations = 0, not_translated = 0;    // of the file, with the forms this run draws with
  uint32_t records = 0, other_msaa = 0, motion = 0, same = 0, unknown = 0;  // the file's pipelines, and those left out
  uint32_t failed_before = 0;                                    // left out too: this driver refused them (D402)
  // What the list of the runs before names (matched_pipelines.h): pipelines whose shaders know their textures, those
  // that draws are drawn with as they are, and how many of both came with the program alone.
  uint32_t matched_known = 0, general_known = 0, given = 0;
  uint32_t of_list = 0;  // pipelines that this list names and the file lacks: they are made as if the file had them
  // Both kinds together, in the two turns that somebody waits for (pipelines.h, Turn): the shader page of a first start
  // for what the menu is drawn with, a join for what the maps are drawn with too. Without that list every pipeline of the
  // file is in the first.
  struct Part {
    uint32_t asked = 0, made = 0, failed = 0;
    uint32_t cached = 0;    // of those made: from the driver's results on disk, as it says itself
    bool finished = false;  // every one is made
    double ms = 0;          // until then, from the opening
  };
  Part page, level;
  Part both() const {
    return {page.asked + level.asked, page.made + level.made, page.failed + level.failed, page.cached + level.cached,
            page.finished && level.finished, page.ms > level.ms ? page.ms : level.ms};
  }
  bool finished() const { return page.finished && level.finished; }
  bool cached_known = false;  // the driver does say what it had
  uint32_t rest = 0;          // that no run was drawn with, made for the driver's own store (Turn::kDriver)
  bool rest_made = false;     // they too, so nothing of what the start asked for is left to make
  uint32_t drawn_new = 0, drawn_failed = 0;  // pipelines that draws asked for and the file did not have
  double translate_ms = 0, ask_ms = 0;       // the translations, the asking
  uint64_t cache_read = 0;   // the driver's results on disk as this run got them, in bytes
  uint64_t cache_bytes = 0;  // and as they were written again (0: they stay as they are)
  double cache_ms = 0;
};

class HostSession {
 public:
  HostSession() = default;
  HostSession(const HostSession&) = delete;
  HostSession& operator=(const HostSession&) = delete;
  ~HostSession() { destroy(); }

  // `memory` is guest physical memory on the host, read by the uploads and the texture loads.
  bool create(const SessionConfig& config, const resources::PhysicalMemory& memory, std::string* error);
  // Waits for the GPU, then frees everything.
  void destroy();
  bool created() const { return created_; }
  // N01 (task T-0245): the device is lost (backend.h: from Vulkan's results). Submits then fail and waits end.
  // BF_TEST_DEVICE_LOST=<seconds> in the environment marks it lost that long after create, at a submit (a test, as
  // NativeXRenderer's NXR_TEST_DEVICE_LOST).
  bool lost() const { return device_.lost(); }

  // The hook of the features' driver, null for none. It must live while it is set.
  void set_hook(SessionHook* hook) { hook_ = hook; }

  // Reborn's storage, <cache>/renderer/5841097E.pipelines. Makes every translation of it now, on all threads
  // (about 0.2 s), and gives the pipelines of this run's settings to the workers, which make them behind those that
  // draws ask for. From then on what draws ask for and the storage lacks is added to it. Beside it lie
  // - 5841097E.matched, what the runs before were drawn with (matched_pipelines.h). `with_program` is such a list that
  //   came with the program: what a first run would find out draw by draw. Those are made first, StoredPipelines says how
  //   far they are, and the others only for the driver's own store (Turn::kDriver);
  // - 5841097E.vkcache, the driver's results of the last run, for the same shaders' configuration and MSAA setting. Read
  //   first, and written anew when some were missing;
  // - 5841097E.failed, the pipelines that the driver refused: they are not tried again;
  // - 5841097E.made, those that were made for its own store.
  // Once, before the first draw. False with an `error` when the file cannot be written: what could be read of it is made
  // all the same.
  bool open_pipelines(const std::filesystem::path& file, std::string* error,
                      const std::filesystem::path& with_program = {});
  // As of the end of the last frame.
  const StoredPipelines& stored_pipelines() const { return stored_; }
  // What this run wrote into it.
  bf_shaders::ShaderStore::Stats store_stats() const { return store_.stats(); }
  // For a draw that comes later: a worker makes its pipeline. Records nothing and reads no guest memory (HostDraws::ask).
  bool ask(const DrawCall& call) { return created_ && draws_.ask(call); }
  // Null: nobody knows what comes. It must live while it is set.
  void set_look_ahead(LookAhead* ahead) { look_ahead_ = ahead; }
  // For the list that comes with the program: what is drawn with from now on is noted in `file` too, each once for each
  // file, and what waits is written (MatchedPipelines::set_place). Empty: nothing is noted.
  void note_drawn_in(const std::filesystem::path& file) { matched_.set_place(file); }
  // The map that is loaded next (bf_shaders::MapBit), 0 when nobody knows: what it is drawn with is made ahead of what
  // the other maps are. `next_map_first`: how many of the pipelines of its first pictures are still to be made.
  // `next_map_ms`: how long the workers still need for all that a match on it needs.
  // What only the map before needed is given back.
  void set_next_map(uint8_t map);
  uint8_t next_map() const { return next_map_; }
  uint32_t next_map_first() const { return pipelines_.first_left(); }
  double next_map_ms() const { return pipelines_.map_left_ms(); }
  // A level of ours has the game's pixel program `own` changed to one with the hash `hash` (lifted_ground.h), and the game
  // has just made it, in the loading screen. `microcode` as guest memory has it. Whatever the runs before were drawn with
  // the game's own one in is made for this one too, ahead of the rest of the map. Nobody else knows of it before a draw
  // asks: the Isle of Arran's whole ground was gone for a second at the first shot, which lights it with another program.
  void add_program(uint64_t hash, uint64_t own, const void* microcode, size_t bytes);
  // What the player is at: the workers leave the processors to the game.
  void set_scene(Pipelines::Scene scene) { pipelines_.set_scene(scene); }
  // The programs of the draws' shader objects, for whoever makes the DrawCalls (program_cache.h).
  ProgramCache& programs() { return programs_; }

  // One part of a draw. Records into the frame's command buffer, begun when none is open.
  DrawResult draw(const DrawCall& call);
  // A ClearF's plan, with the surfaces bound when it ran (colors 0 to 3, then depth). `tiled`: the surfaces hold
  // the whole picture of a tiled pass, so its predicated clears are done (host_clear.h). The game has no such pass.
  ClearCounts clear(const ClearPlan& plan, const GuestSurface (&surfaces)[5], bool tiled = false);
  // A Resolve's plan and its host call, with the surfaces bound when it ran.
  HostResolveCounts resolve(const ResolvePlan& plan, const HostResolveCall& call, const GuestSurface (&surfaces)[5]);
  // For a feature that works on the whole picture of the next Resolve and writes its texture: the copy goes into this
  // image instead, when it can (ResolveInto says when, and `taken` whether it did). For one Resolve alone. Null: none.
  void resolve_into(ResolveInto* into) { into_ = into; }
  // Host MSAA (task T-0222) for a feature that reads or writes a target's image outside the draws (as NativeXRenderer's
  // effects call MsaaRead and MsaaWrite): the image brought up to date from its twin, and for a write the twin marked
  // to take the change. Recorded into the frame's command buffer (frame_commands, which ends the render pass) only
  // when a copy is needed. Nothing for a target without a twin.
  // A target whose picture a texture shows gets another image before a write (given.h), so whoever writes takes the
  // target's image and views after this call.
  void target_read(Target* target);
  void target_write(Target* target);
  // For whoever takes a resolved texture's own image: all of it in there (Given::settle), outside a render pass. False
  // when it has none.
  bool settle(ResolvedTexture& texture);
  uint32_t msaa_samples() const { return targets_.msaa().samples; }
  // Other sizes while playing, between two frames: of the view, and of what is drawn behind a temporal upscaler (null:
  // there is none). What is recorded is submitted first, and nothing waits for the card. False when it cannot be: a
  // tape is taken, or the shaders have the scale of the start in them (TranslatorConfig::scale_sent).
  bool set_scales(const RenderScale& render, const RenderScale* full);
  // Host MSAA with another number of samples, between two frames while playing: the twins are made again, the targets
  // keep their pictures, and the workers make the stored pipelines of that number (D406). What is recorded is submitted
  // first. Not while a tape is taken: it has one number, that of its start.
  void set_msaa(int32_t asked);
  // Before a change to or from a temporal upscaler, and before set_msaa's own: whether what the draws of the last
  // seconds need then is there (HostDraws::foresee). Asked for each frame until it is, or until 3 s are over.
  bool foreseen(bool upscaled);
  const std::string& alpha_to_coverage() const { return config_.alpha_to_coverage; }

  // Returns when everything the calls so far use of guest memory was read (SessionConfig::load_workers).
  void finish_reads() { textures_.finish_loads(); }

  // A guest range changed. `cpu_write`: the resolve registry is told too (calls.h, RangeNote).
  void announce(uint32_t address, uint32_t size, resources::Source source);
  void note_range(uint32_t first, uint32_t size, bool cpu_write);
  // The newest resolved texture at a guest GPU address, its level 0 of slice `slice` (a cube's face) read back: the
  // frame's picture when the address is the front buffer's and the slice 0. What is recorded is submitted first, and
  // the GPU is waited for. False when there is no such texture, it has no such slice, or its host format has no plain
  // texel size here.
  struct Picture {
    uint32_t width = 0, height = 0, bytes_per_texel = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t slices = 0;  // the texture's
    bool shadow = false;  // a shadow map's resolve (the registry's)
    std::vector<uint8_t> texels;  // rows of width * bytes_per_texel, top first
  };
  bool read_resolved(uint32_t address, Picture& out, uint32_t slice = 0);

  // The guest's front buffer as Present reads it (NativeXRenderer's PresentFrontBuffer): the newest resolved texture at
  // a guest GPU address, of any key (FindNewest), marked used this frame (MarkUsed). `view` is its slice 0 as a 2D
  // image. A cube has no such view (NativeXRenderer's srv is null for one): it is still marked used, and the result is
  // false with `found` set. The caller gives the GPU address (NativeXRenderer's GpuAddress of the fetch constant's
  // word 1 & 0xFFFFF000) and takes the guest format and swizzle Present uses from the fetch constant; `guest_format`
  // here is the resolve's.
  struct FrontBuffer {
    bool found = false;                    // a texture is at the address (a cube included)
    VkImageView view = VK_NULL_HANDLE;     // slice 0, in VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL (below)
    uint32_t width = 0, height = 0;        // on the host
    VkFormat format = VK_FORMAT_UNDEFINED;  // the host format
    uint32_t guest_format = 0;             // the guest texture format of the resolve's key
    uint32_t guest_width = 0, guest_height = 0;
  };
  // True with a view. The barrier that takes the whole image into VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL for the
  // pixel and compute shaders is recorded into the frame's command buffer (frame_commands), after the render pass is
  // ended, so the view is in that layout for every command the caller records there after this call. The registry
  // keeps that use: a later resolve into the texture records its own barrier.
  bool front_buffer(uint32_t address, FrontBuffer& out);
  // The frame's command buffer for a caller, outside a render pass: the session's open pass is ended here, and a
  // command buffer is begun when none is open. VK_NULL_HANDLE on failure. The present records into it after the frame's
  // draws; until end_frame it may only call front_buffer, since a draw, clear, resolve or read_resolved may submit it
  // without the frame's waits and signals. A feature at a point of the features' frame (task T-0221,
  // port/renderer/features/game/frame.h) records into it too, outside any render pass, and keeps it only until its own
  // call returns: the session's next draw, clear, resolve or read back may submit it and begin another. The session's
  // next draw begins its render pass again and binds its whole state (its pipeline, sets, viewport, scissor, blend
  // constants and stencil reference), so a feature may bind what it likes.
  VkCommandBuffer frame_commands();
  // SessionConfig::copies_in_front from now on. After a submit, before anything else is recorded.
  void set_copies_in_front(bool on);
  // A thread that makes the driver's calls for what is drawn (backend/calls.h), from now on or no more. What is open is
  // submitted. Who puts functions of their own into the device's table does so before. BF_RENDER_CALLS=1: from the start.
  // Whether there is one now.
  bool set_call_thread(bool on, bool above_normal = false,
                       uint32_t spins = backend::CallThread::kLooks);
  // The thread sleeps and the calls are made by the one that draws, from the next command buffer on. It costs so little that
  // it may change between any two frames. Nothing without such a thread.
  void rest_call_thread(bool on);
  const backend::CallThread& call_thread() const { return call_thread_; }
  backend::CallThread& call_thread() { return call_thread_; }
  // Called once the driver has every submit made so far: now, or on the thread of its calls.
  void when_given(std::function<void()> what);
  // The open command buffer submitted now, with no waits or signals, so that the GPU begins what was recorded while the
  // game goes on (task T-0224: the opaque effects after the AO point). The open pass is ended first, every piece is told
  // the point, and the next draw, clear, resolve or frame_commands begins another command buffer. Not between
  // front_buffer and end_frame (the present's commands wait for the swap chain image). Returns the submit's point, 0
  // when nothing was open or the submit failed.
  uint64_t flush();
  // Whether the card still works at the last submit.
  bool card_behind() { return created_ && !device_.graphics.passed(last_point_); }
  // The end of a frame: the open command buffer is submitted with `waits` and `signals` (a swap chain image's
  // acquired and ready semaphores: Queue::Wait with value 0, binary semaphores), the frame's pieces are told, and the
  // next frame begins. With waits or signals a command buffer is submitted even when nothing was recorded, so the
  // semaphores are always in a submit. Returns the submit's point, 0 when nothing was open or the submit failed.
  uint64_t end_frame(const backend::Queue::Wait* waits = nullptr, uint32_t wait_count = 0,
                     const VkSemaphore* signals = nullptr, uint32_t signal_count = 0);

  struct Stats {
    uint64_t frames = 0, submits = 0, failed_submits = 0;
    uint64_t draws = 0, redrawn = 0;  // redrawn: draws recorded again after a submit for a full constant ring
    uint64_t results[uint32_t(DrawResult::kCount)] = {};
    uint64_t clears = 0, cleared = 0, clear_no_target = 0, clear_empty = 0, clear_predicated = 0;
    uint64_t resolves = 0, resolve_copies = 0, resolve_packed = 0, resolve_skipped = 0, resolve_no_source = 0;
    uint64_t resolves_given = 0;  // that copied nothing (given.h)
    uint64_t vertex_resolve_writes = 0, vertex_resolve_failed = 0;  // D140: resolves written into the guest buffer
    uint64_t first_vertex_writes = 0, first_vertex_failed = 0;      // D155: written at a texture's first draw
    uint64_t row_writes = 0;                                        // the texels in the order of their bytes (as_read)
    uint64_t msaa_draws = 0;  // T-0222: draws drawn into host MSAA twins
    uint64_t late_frames = 0;  // in which a draw was left out because its pipeline was not there yet
    // The seconds in which we held more of the card's memory than the system let us, and what went for that.
    uint64_t squeezed_seconds = 0, squeezed_textures = 0, squeezed_resolves = 0;
  };
  const Stats& stats() const { return stats_; }
  const HostDraws& draws() const { return draws_; }
  // The pictures that depth targets draw for textures (BF_RENDER_GIVE=0 at the start: none). On by itself.
  Given& given() { return given_; }
  // For a feature that draws again what the game drew (KeptDraws::draw_again, features/game/kept_draws.h) into the
  // frame's command buffer (frame_commands). It leaves its render pass open; the caller ends it (end_pass) before it
  // records anything else.
  HostDraws& draws() { return draws_; }
  const VertexResolves::Stats& vertex_resolves() { return vertex_resolves_.stats(); }
  const Targets& targets() const { return targets_; }
  // The host render targets, for a feature (task T-0221): Targets::get and Targets::use, so that a feature that reads
  // or writes one records the barrier of that use and leaves the target's use known to the session's next one.
  Targets& targets() { return targets_; }
  // The resolve registry, for a feature (task T-0221): find_newest and a texture's `use`. A feature that reads or
  // writes a resolved texture records the barrier from its `use` and leaves `use` where its own commands left the
  // image (layout, stages, access), as the session's resolves and front_buffer do (host_resolve.h, resolved_use).
  // Pointers into the registry may not live past the frame's end (end_frame frees unused textures).
  ResolvedTextures& resolved() { return resolved_; }
  const HostTextures& textures() const { return textures_; }
  const Geometry::Stats& geometry_stats() const { return geometry_.stats(); }
  const resources::DirtyRanges& dirty() const { return dirty_; }
  // HostTextures::changed_since_load on the session's guest memory.
  uint32_t textures_changed_since_load(uint64_t frame, std::vector<uint32_t>& addresses, uint32_t limit) const {
    return textures_.changed_since_load(frame, memory_, addresses, limit);
  }
  TextureViews& views() { return views_; }
  Samplers& samplers() { return samplers_; }
  backend::Device& device() { return device_; }
  // The window surface, nullptr without a window. A swap chain made on it is the caller's, and is destroyed before the
  // session.
  backend::Surface* surface() { return surface_.handle != VK_NULL_HANDLE ? &surface_ : nullptr; }
  // The session's allocator and command pool (on the graphics queue), for the present's own images and uploads.
  backend::Allocator& allocator() { return allocator_; }
  backend::CommandPool& command_pool() { return commands_; }
  // The submits (task T-0221). A listener is told the point of each submit of the session's command buffer, after
  // the submit: every command recorded into frame_commands before it is done once the graphics queue passed that point
  // (device().graphics.passed or wait). So a feature can free what a frame used. Listeners are told in the order
  // added; one is added once, and a listener is removed before it is destroyed.
  class SubmitListener {
   public:
    virtual ~SubmitListener() = default;
    // A command buffer of the next submit was begun and nothing stands in it yet, and it is about to be ended, outside a
    // render pass: for who measures. `in_front`: the one with the copies that run in front of the draws, which only
    // some submits have.
    virtual void begun(VkCommandBuffer /*cmd*/, bool /*in_front*/) {}
    virtual void ending(VkCommandBuffer /*cmd*/, bool /*in_front*/) {}
    virtual void submitted(uint64_t point) = 0;
  };
  void add_submit_listener(SubmitListener* listener);
  void remove_submit_listener(SubmitListener* listener);
  // The point of the session's last submit (0 before the first), and whether a command buffer is open now: commands
  // recorded into it are done once the queue passed the point of the next submit, which a SubmitListener is told.
  uint64_t last_submit() const { return last_point_; }
  bool commands_open() const { return cmd_ != VK_NULL_HANDLE; }
  const char* device_name() const { return device_.properties.deviceName; }
  // The render scale across, and on both axes.
  float scale() const { return config_.scale; }
  RenderScale render_scale() const {
    RenderScale scale;
    scale.x = config_.scale, scale.y = config_.scale_y;
    return scale;
  }
  // The scale after a temporal upscaler (SessionConfig::full_scale), the render scale without one.
  bool upscales() const { return config_.full_scale > 0.0f; }
  // The window that the picture is enlarged to, by whichever upscaler, as a scale of 1280 x 720; 0 while it is not told.
  void set_window(uint32_t width, uint32_t height) { window_ = std::min(float(width) / 1280.0f, float(height) / 720.0f); }
  float window_scale() const { return window_; }
  // Whether the device was made with what all upscalers want: another one can start.
  bool takes_upscalers() const { return takes_upscalers_; }
  const RenderScale& full_scale() const { return targets_.full_scale(); }
  const bf_shaders::PreparedSet& set() const { return set_; }
  // Makes the shaders the set lacks. The glue gives it the microcode of each draw's shaders before the draw (Add).
  bf_shaders::ShaderMaker& maker() { return maker_; }
  // Makes every translation of a list into the set, on all threads. Before the first draw. Returns how many could not
  // be made; `errors` names the first of them. None can beside a file made by an older version's translator.
  size_t make_shaders(const bf_shaders::ShaderList& list, std::vector<std::string>& errors) {
    if (!makes_shaders_) return list.translations.size();
    return bf_shaders::MakeAll(maker_, list, 0, set_, errors);
  }

  // Task T-0223, NativeXRenderer's shadow maps at a scale of their own (D92): native_x_renderer_shadow_scale, read at
  // its start. The scale is `asked` on both axes, at most the device's largest 2D image over 2048 (a 2048x2048 map),
  // and is taken only when it is above the render scale: then the targets and the resolved textures get it, and the
  // depth surfaces drawn with no color surface that are not of the output's size are drawn at it (Targets::kind_for).
  // Returns the shadow scale taken, 0 when none (every target at the render scale, as before). Before the first draw, or
  // between two frames while playing (D953): then the maps of the old scale are let go, and what is recorded is
  // submitted first.
  float set_shadow_scale(double asked);
  float shadow_scale() const { return targets_.shadow_scaled() ? targets_.shadow_scale().x : 0.0f; }
  // D101, D128, D266 and D406: how long the draws of a frame wait for pipelines the workers still make
  // (DrawOptions::PipelineWait), taken at once. create turns it on with compile_workers, at NativeXRenderer's defaults.
  void set_pipeline_wait(double offscreen_ms, double scene_ms) {
    draws_.options().wait.offscreen_ms = offscreen_ms;
    draws_.options().wait.scene_ms = scene_ms;
  }
  // D197 and D258 (task T-0223): native_x_renderer_soft_shadows and native_x_renderer_soft_shadows_alpha_tested, taken
  // at once (soft_shadows.h). The soft filter's fetch constant is the prepared set's (translator_config.h); a set
  // translated without one keeps the game's edge whatever is asked.
  void set_soft_shadows(SoftShadowMode mode) { draws_.soft_shadows().set_mode(mode); }
  void set_soft_shadows_alpha_tested(bool on) { draws_.options().system.soft_shadow_alpha_tested = on; }
  const SoftShadows& soft_shadows() const { return draws_.soft_shadows(); }

 private:
  bool start_maker(bool from_file, std::string* error);
  VkCommandBuffer command_buffer();  // the frame's, begun when none is open; VK_NULL_HANDLE on failure
  VkCommandBuffer front_commands();  // what is submitted in front of it (Geometry::set_front), the same way
  // The same with the render pass ended, but clears may still wait in the targets (Targets::clear_later).
  VkCommandBuffer outside_pass();
  // Ends the pass and submits the open command buffer with the waits and signals; tells every piece its point.
  uint64_t submit(const backend::Queue::Wait* waits = nullptr, uint32_t wait_count = 0,
                  const VkSemaphore* signals = nullptr, uint32_t signal_count = 0);
  // The clears of a plan, with the hook's call before the depth's.
  ClearCounts record_clears(const ClearPlan& plan, const ClearTargets& bound, bool tiled, bool resolve);
  // Before those of the colors, or that of the depth: a texture may show the picture that they go into (given.h).
  void before_clears(VkCommandBuffer cmd, const ClearPlan& plan, const ClearTargets& bound, bool tiled, ClearPart part);
  // The targets of the surfaces bound; the depth surface's by the shadow maps' rule with `binding` (D92).
  void get_targets(const GuestSurface (&surfaces)[5], Target* (&colors)[4], Target*& depth, Binding binding);
  // A resolved texture's level 0 of `slice` read back (read_resolved).
  bool read_texture(ResolvedTexture* texture, uint32_t slice, Picture& out);
  // D140 after a resolve: its texels into the guest buffer, when draws read its texture as vertices.
  void write_vertex_resolve(const ResolvePlan& plan);
  // Whether a texture's resolve can be written as vertices: a 2D texture, its layout kept at its own address, in a 32
  // bit float format (vertex_resolves.h).
  static bool writes_vertices(const ResolvedTexture* texture);
  // D140 and D155: the texture's texels (its newest resolve) laid out into the guest buffer on the GPU
  // (vertex_writer.h). False when not written.
  bool write_vertex_texture(ResolvedTexture* texture);
  // The end of a frame for the storage: how far it is, what the draws added, and the driver's results once.
  void step_pipelines();
  void tell_map();
  void count_part(Turn turn, StoredPipelines::Part& part) const;
  void write_driver_cache(bool changed, uint32_t missed, bool last);
  bool wants_results() const;
  // Lets go what no pipeline is made of any more.
  void drop_words();
  // Asks the workers for pipelines of the storage: each in its turn by the list of the runs before.
  void ask_stored(const std::vector<bf_shaders::DrawPipeline>& wanted);
  void prepare_stored(const std::vector<bf_shaders::DrawPipeline>& wanted);  // gives them no turn yet
  uint32_t draws_know();  // what the draws will know beside their textures (MatchedPipelines::open)
  void check_store();
  void ask_rest();  // those that the list does not name
  // Notes those that the driver refused, for the next start.
  void note_refused();
  void keep_new_pipelines();
  void close_pipelines();

  SessionConfig config_;
  double test_lost_after_ = -1.0;  // BF_TEST_DEVICE_LOST
  std::chrono::steady_clock::time_point created_at_{};
  resources::PhysicalMemory memory_{};
  bool created_ = false;
  backend::Instance instance_;
  backend::Surface surface_;  // with a window only
  backend::Device device_;
  backend::Allocator allocator_;
  backend::CommandPool commands_;
  backend::CallThread call_thread_;
  bf_shaders::ShaderMaker maker_;
  bool makes_shaders_ = false;  // the maker has the set's configuration
  bool takes_upscalers_ = false;
  bool scale_sent_ = false;     // TranslatorConfig::scale_sent of the shaders
  struct Foreseen {
    uint32_t samples = 0;  // 0: nothing is foreseen now
    bool full = false, done = false;
    uint32_t most = 0;  // that were to come at one look
    std::chrono::steady_clock::time_point since, looked;
  } foreseen_;
  int32_t msaa_asked_ = 0;      // set_msaa's; 0 before its first call
  double shadow_asked_ = 0.0;   // set_shadow_scale's last
  bool makes_again_ = false;    // and there is no set's file: every translation is the maker's, so none has to be kept
  bf_shaders::PreparedSet set_;
  ProgramCache programs_;
  Pipelines pipelines_;
  bf_shaders::MatchedList matched_list_;  // what matched_ keeps from run to run
  std::vector<bf_shaders::MatchedPipeline> known_;  // as it was at the start
  MatchedPipelines matched_;
  // The storage.
  bf_shaders::ShaderStore store_;
  bf_shaders::DriverPipelines failed_, in_store_;  // that the driver refused, and those that it has in its store
  StoredPipelines stored_;
  uint8_t next_map_ = 0;
  bool lists_pool_ = false;  // BF_RENDER_POOL=2: at the end
  // What the log still has to say of that map: 2: when its first pictures' pipelines were there, and all of them, 1: these.
  uint32_t map_untold_ = 0;
  std::chrono::steady_clock::time_point map_at_{};  // it was named then
  Pipelines::Made map_made_;                        // and so many were made until then
  // The twins of the map before, until the GPU is done with what was submitted before the next map was named. 0: that
  // submit is still to come.
  struct Gone {
    uint64_t point;
    std::vector<VkPipeline> pipelines;
  };
  std::deque<Gone> gone_;
  void destroy_gone();
  void note_late(const DrawCall& call);
  std::chrono::steady_clock::time_point stored_at_{};
  bf_shaders::RunFacts run_;
  std::vector<MatchedPipelines::Stored> prepared_;    // this run's
  // Of add_program: how many programs and versions that know their textures, the pipelines that are not made yet, all of
  // them, and when the first came. For the log, once they are there.
  struct OfLevel {
    uint32_t programs = 0, pipelines = 0, versions = 0;
    std::vector<const Pipelines::Pipeline*> left;
    std::chrono::steady_clock::time_point at{};
  } of_level_;
  void tell_level();
  std::vector<bf_shaders::DrawPipeline> other_msaa_;  // the storage's of the other MSAA settings (D406)
  uint32_t results_kept_ = 0;  // how often the driver's results were written: behind the maps' part, behind the rest
  uint32_t rest_told_ = 0;     // so many of the rest are in the driver's store, the log says
  uint64_t unused_frames_ = 0;  // SessionConfig::unused_ms in frames, of the last 600 frames' rate
  std::chrono::steady_clock::time_point unused_at_{};
  uint64_t squeezed_keep();
  uint64_t room_frame_ = 0, refusals_ = 0;
  std::chrono::steady_clock::time_point room_at_{};
  std::filesystem::path cache_path_;
  bool with_results_ = true;
  uint64_t cache_setting_ = 0;  // what its results were made for (driver_cache.h)
  std::thread cache_writer_;
  std::atomic<uint64_t> cache_bytes_{0};
  std::atomic<uint32_t> cache_us_{0};
  std::atomic<bool> writes_results_{false};
  LookAhead* look_ahead_ = nullptr;
  Primitives primitives_;
  VertexResolves vertex_resolves_;
  ResolveInto* into_ = nullptr;  // of the next Resolve
  VertexWriter vertex_writer_;
  Geometry geometry_;
  Targets targets_;
  ConstantBuffers constants_;
  HostTextures textures_;
  Samplers samplers_;
  TextureSets sets_;
  TextureBindings bindings_;
  TextureViews views_;
  ResolvedTextures resolved_;
  Blitter blitter_;
  Given given_;
  resources::DirtyRanges dirty_;
  resources::BufferUploads uploads_{dirty_};
  HostDraws draws_;
  VkCommandBuffer cmd_ = VK_NULL_HANDLE, front_ = VK_NULL_HANDLE;
  uint32_t draws_since_submit_ = 0;
  uint32_t draws_wanted_ = 0;  // at so many the next submit is thought of again (draws_while_busy)
  uint64_t last_point_ = 0;
  std::vector<SubmitListener*> submit_listeners_;
  SessionHook* hook_ = nullptr;
  std::unique_ptr<Tape> tape_;  // BF_DRAW_TAPE (tape.h), else null
  // The draws that were left out because their pipeline was not there yet, by their shaders, and how many pictures in a
  // row: a player sees nothing of one or two, and something missing of many.
  struct Late {
    uint64_t frame = 0;
    uint32_t row = 0;
  };
  std::unordered_map<uint64_t, Late> late_;
  uint64_t late_frame_ = 0;
  uint32_t late_told_ = 0;
  Stats stats_;
  float window_ = 0.0f;  // set_window
};

}  // namespace bf::render::draw

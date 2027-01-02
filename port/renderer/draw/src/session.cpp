// The draws of a whole process on our backend (session.h).
#include "session.h"

#include <algorithm>

#include <cstdlib>

#include <cstring>
#include <map>
#include <utility>

#include "../../backend/pool.h"
#include "../../sync/src/thread_name.h"

namespace bf::render::draw {

namespace {

// The number of a line "key=value" of a set's configuration text; `fallback` when it has none.
uint64_t set_value(const std::string& text, const char* key, uint64_t fallback) {
  const std::string line = std::string(key) + "=";
  size_t at = text.rfind("\n" + line);
  at = at != std::string::npos ? at + 1 : text.compare(0, line.size(), line) == 0 ? 0 : std::string::npos;
  if (at == std::string::npos) return fallback;
  return std::strtoull(text.c_str() + at + line.size(), nullptr, 10);
}

// The render scale a set was made for: the float bits after `key` ("scale_x_bits=" or "scale_y_bits=") in its
// configuration text (translator_config.h). 1 when the text has none.
float set_scale(const std::string& text, const char* key) {
  const size_t at = text.find(key);
  if (at == std::string::npos) return 1.0f;
  const uint32_t bits = uint32_t(std::strtoul(text.c_str() + at + std::strlen(key), nullptr, 10));
  float scale;
  std::memcpy(&scale, &bits, 4);
  return scale > 0.0f ? scale : 1.0f;
}

// The picture formats that the game may ask for and this card cannot read, draw or copy, by their numbers in Vulkan.
// Vulkan promises only some of the ones we use. Every card of a PC whose maker's lists we know has them all, so this is
// told and not worked around: such a picture would be black or worse, and the log then says why.
std::string missing_formats(const backend::Device& device) {
  constexpr VkFormatFeatureFlags kRead = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
  constexpr VkFormatFeatureFlags kDraw = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
  constexpr VkFormatFeatureFlags kBlend = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
  constexpr VkFormatFeatureFlags kFilter = VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
  std::map<VkFormat, VkFormatFeatureFlags> needs;
  for (uint32_t format = 0; format < 64; ++format) {
    const TextureHostFormat& host = texture_host_format(format, 64, 64, device.features.texture_compression_bc);
    needs[host.format] |= kRead;
    needs[host.signed_format] |= kRead;
    needs[resolve_host_format(format)] |= kDraw;
  }
  for (uint32_t format = 0; format < 16; ++format) needs[host_color_format(format)] |= kDraw | kBlend;
  needs.erase(VK_FORMAT_UNDEFINED);
  std::string missing;
  for (auto [format, features] : needs) {
    // The console filters no picture of whole floats, and few cards have to.
    const bool floats = format == VK_FORMAT_R32_SFLOAT || format == VK_FORMAT_R32G32_SFLOAT ||
                        format == VK_FORMAT_R32G32B32A32_SFLOAT;
    if (floats) {
      features &= ~kBlend;
    } else {
      features |= kFilter;
    }
    VkFormatProperties has{};
    device.instance->fn.vkGetPhysicalDeviceFormatProperties(device.physical, format, &has);
    if ((has.optimalTilingFeatures & features) != features)
      missing += (missing.empty() ? "" : ", ") + std::to_string(int(format));
  }
  return missing;
}

const char* env_value(const char* name) {
  const char* value = std::getenv(name);
  return value && *value ? value : nullptr;
}

// How the card's memory is cut. A developer's: BF_RENDER_MEMORY=<MB of a block for textures>,<MB from which a target
// has its own>,<1: textures and targets apart>,<1: with weights>.
backend::MemoryPlan memory_plan() {
  backend::MemoryPlan plan;
  unsigned block = 0, own = 0, apart = 0, weights = 0;
  const char* value = env_value("BF_RENDER_MEMORY");
  if (value && std::sscanf(value, "%u,%u,%u,%u", &block, &own, &apart, &weights) == 4) {
    plan.texture_block = VkDeviceSize(block) << 20;
    plan.own_target = VkDeviceSize(own) << 20;
    plan.apart = apart != 0;
    plan.weights = weights != 0;
  }
  return plan;
}

// Whether the card is one of AMD's: their three drivers can be told apart from all others.
bool of_amd(VkDriverId driver) {
  return driver == VK_DRIVER_ID_MESA_RADV || driver == VK_DRIVER_ID_AMD_PROPRIETARY ||
         driver == VK_DRIVER_ID_AMD_OPEN_SOURCE;
}

}  // namespace

bool HostSession::create(const SessionConfig& config, const resources::PhysicalMemory& memory, std::string* error) {
  destroy();
  config_ = config;
  memory_ = memory;
  set_ = bf_shaders::PreparedSet();
  const bool from_file = !config.set_path.empty();
  if (from_file && !set_.Read(config.set_path, error)) return false;
  if (config_.scale > 0.0f) {
    if (!(config_.scale_y > 0.0f)) config_.scale_y = config_.scale;
  } else {  // 1 without a file
    config_.scale = set_scale(set_.config_text(), "scale_x_bits=");
    config_.scale_y = set_scale(set_.config_text(), "scale_y_bits=");
  }
  // T-0222: the two settings NativeXRenderer reads at the start, from the environment when the caller left them.
  if (config_.msaa <= 0) {
    const char* value = env_value("BF_DRAW_MSAA");
    config_.msaa = value ? int32_t(std::strtol(value, nullptr, 10)) : 1;
  }
  // A temporal upscaler takes one sample of a pixel, and smooths the edges itself.
  config_.msaa = upscales() ? 1 : int32_t(msaa_samples_of(config_.msaa));
  // The glue does not pass native_x_renderer_alpha_to_coverage; BF_DRAW_ALPHA_TO_COVERAGE carries its value when set.
  // Else the caller's, "blend" by default (N08).
  if (const char* value = env_value("BF_DRAW_ALPHA_TO_COVERAGE")) config_.alpha_to_coverage = value;

  const bool window = config.window.kind != backend::WindowKind::kNone;
  backend::InstanceConfig ic;
  ic.application = "bf native draw";
  ic.surfaces = window;
  ic.validation = config.validation;
  if (const char* value = env_value("BF_RENDER_CARD")) ic.pretend = value;
  if (const char* value = env_value("BF_RENDER_FAULT")) ic.addresses = *value != '0';
  if (!instance_.create(ic, error)) return false;
  // T-0220: the window's surface, so the device has a queue that presents to it and the swap chain extension.
  if (window && !surface_.create(instance_, config.window, error)) return false;
  backend::DeviceConfig dc;
  dc.index = config.device_index;
  dc.surface = window ? &surface_ : nullptr;
  dc.share_pictures = config.share_pictures;
  dc.libraries = config.upscalers || config.full_scale > 0.0f;
  dc.more_extensions = config.upscalers ? config.upscaler_extensions : config.chosen_extensions;
  if (const char* value = env_value("BF_RENDER_PAGEABLE")) dc.pageable_memory = *value == '1';
  if (const char* value = env_value("BF_RENDER_SPARSE")) dc.sparse_buffers = dc.sparse_any = *value != '0';
  using On = backend::DeviceConfig::On;
  const auto on_of = [](const char* value) { return *value == '0' ? On::kNone : *value == 'a' ? On::kAmd : On::kAll; };
  if (const char* value = env_value("BF_RENDER_FAULT")) dc.tell_fault = on_of(value);  // 0, 1, or amd: AMD's driver for Windows alone
  if (const char* value = env_value("BF_RENDER_CAREFUL")) dc.careful = on_of(value);
  if (const char* value = env_value("BF_RENDER_IN_ORDER")) dc.bind_wait = *value != '0';  // the way back for all of it
  if (const char* value = env_value("BF_RENDER_BIND_WAIT")) dc.bind_wait = *value != '0';
  if (const char* value = env_value("BF_RENDER_ROBUST")) dc.robust_buffers = dc.robust_any = *value != '0';
  if (const char* value = env_value("BF_RENDER_DESTROY_LATER")) dc.pipelines_later = *value != '0';
  if (const char* value = env_value("BF_RENDER_FREE_LATER")) dc.memory_later = *value != '0';
  if (const char* value = env_value("BF_RENDER_POOL")) dc.pool = *value != '0', lists_pool_ = *value == '2';
  if (const char* value = env_value("BF_RENDER_TIMELINE")) dc.timeline = *value != '0';
  if (const char* value = env_value("BF_RENDER_PRESENT_QUEUE")) dc.own_present_queue = *value != '0';
  // A test of a card that other programs fill: so many MB are all that this program may hold.
  if (const char* value = env_value("BF_RENDER_BUDGET")) {
    dc.budget = VkDeviceSize(std::strtoul(value, nullptr, 10)) << 20;
  }
  // When a picture is on the screen: port/app/src/bind_render_begin.h and bind_render_feel.h ask. On Linux V-Sync's frame
  // limit follows the screen by it.
#if defined(_WIN32)
  constexpr bool follows = false;
#else
  const char* follow = env_value("BF_RENDER_FOLLOW_SCREEN");
  const bool follows = !follow || *follow != '0';
#endif
  const char* late_begin = env_value("BF_RENDER_LATE_BEGIN");
  dc.seen_times = follows || env_value("BF_RENDER_FEEL") || (late_begin && *late_begin > '1');
  if (const char* value = env_value("BF_RENDER_SCREEN_TELLS"); value && *value == '2' && dc.seen_times) dc.seen_times = 2;
  takes_upscalers_ = false;
  bool made = device_.create(instance_, dc, error);
  if (made) {
    takes_upscalers_ = config.upscalers;
  } else if (dc.libraries) {
    backend::log(1, "the graphics card refuses a device for the temporal upscalers: %s", error ? error->c_str() : "");
    if (config.upscalers && config.full_scale > 0.0f) {
      dc.more_extensions = config.chosen_extensions;
      made = device_.create(instance_, dc, error);
    }
    if (!made) {
      dc.libraries = false;
      dc.more_extensions = nullptr;
      made = device_.create(instance_, dc, error);
    }
  }
  if (!made) return false;
  if (window && !device_.features.swapchain) {
    if (error) *error = "the device has no swap chain for the window";
    return false;
  }
  if (!allocator_.create(device_, VkDeviceSize(64) << 20, memory_plan())) {
    if (error) *error = "the allocator";
    return false;
  }
  if (!start_maker(from_file, error)) return false;
  programs_.create(memory_.data, memory_.size, &maker_);
  GeometryConfig gc;
  const RenderScale render = render_scale();
  // N07: the set's shaders index guest memory as the storage buffers its max_storage_buffer_range gave; this
  // device must give as many.
  const uint32_t parts = Geometry::memory_parts(device_.properties.limits.maxStorageBufferRange);
  const uint64_t set_range = set_value(set_.config_text(), "max_storage_buffer_range", 0);
  if (set_range != 0 && Geometry::memory_parts(set_range) != parts) {
    if (error) *error = "the set binds guest memory as another number of storage buffers than this device";
    return false;
  }
  uint32_t threads = 0;
  if (config.compile_workers) {
    threads = compile_threads(config.compile_threads, config.compile_threads_apu, this_machine(device_));
  }
  if (!pipelines_.create(device_, error, threads, parts)) return false;
  with_results_ = wants_results();
  if (!with_results_) pipelines_.release_cache(true);
  // BF_RENDER_KEEP_WORDS=1: every shader's SPIR-V stays in memory, as before 24 December 2026.
  const char* keep_words = env_value("BF_RENDER_KEEP_WORDS");
  makes_again_ = makes_shaders_ && !from_file && !(keep_words && keep_words[0] == '1');
  if (makes_again_) {
    pipelines_.set_words_source([this](const bf_shaders::TranslationKey& key, std::vector<uint8_t>& spirv) {
      return maker_.Translate(key, spirv) == bf_shaders::ShaderSource::Answer::kMade;
    });
  }
  if (const char* value = env_value("BF_RENDER_MAPS_REST")) pipelines_.set_maps_rest(*value != '0');
  if (const char* value = env_value("BF_RENDER_MAPS_IN_PLAY")) pipelines_.set_maps_in_play(uint32_t(std::atoi(value)));
  if (const char* value = env_value("BF_RENDER_MATCH"); value && config_.match < 0) config_.match = std::atoi(value);
  matched_.create(device_, pipelines_,
                  config_.match == 1   ? MatchedPipelines::Way::kBehind
                  : config_.match == 2 ? MatchedPipelines::Way::kAtOnce
                                       : MatchedPipelines::Way::kOff);
  if (!geometry_.create(device_, allocator_, device_.graphics, primitives_, gc, error)) return false;
  if (!targets_.create(device_, allocator_, render, error)) return false;
  RenderScale full = render;
  if (config_.full_scale > 0.0f) {
    full.x = config_.full_scale;
    full.y = config_.full_scale_y > 0.0f ? config_.full_scale_y : config_.full_scale;
    targets_.set_scales(render, full);
  }
  if (const char* later = env_value("BF_RENDER_CLEAR_LATER"); later && *later == '0') targets_.set_clear_later(false);
  // A pass that reads what it draws into takes AMD's cards nearly twice as long as one into another image, and the card of
  // NVIDIA that it was measured on a little less (docs/r2d/temporal.md).
  const char* const beside = env_value("BF_RENDER_BESIDE");
  // Not with AMD's own driver for Windows while it loses cards for a reason that nobody knows (30 Dec 2026).
  const bool is_beside = beside ? *beside != '0' : of_amd(device_.driver_id) && !device_.features.careful;
  targets_.set_beside(is_beside);
  targets_.set_other_images(is_beside || !beside);
  if (is_beside) backend::log(0, "a pass that reads the picture writes another one beside it");
  if (const std::string missing = missing_formats(device_); !missing.empty())
    backend::log(1, "this graphics card lacks picture formats that the game may ask for (VkFormat %s): what is drawn "
                 "with one of them may be black", missing.c_str());
  if (!constants_.create(device_, allocator_, device_.graphics, pipelines_.constants_layout(), config_.constant_bytes,
                         error)) {
    return false;
  }
  HostTexturesConfig textures;
  textures.load_workers = config_.load_workers;
  if (!textures_.create(device_, allocator_, device_.graphics, textures, error)) return false;
  if (!samplers_.create(device_, error)) return false;
  if (!sets_.create(device_, device_.graphics, error)) return false;
  if (!blitter_.create(device_, device_.graphics, error)) return false;
  if (device_.pool) {
    device_.pool->rehearse("copies", [this] { Blitter::rehearse(device_); });
    device_.pool->rehearse("copies of other settings", [this, unorm24 = targets_.depth_unorm24()] {
      Blitter::rehearse_settings(device_, unorm24);
    }, backend::Pool::Turn::kBehind);
  }
  if (config_.vertex_resolves && !vertex_writer_.create(device_, device_.graphics, error)) return false;
  MsaaConfig msaa;
  msaa.samples = uint32_t(config_.msaa);
  msaa.output_width = config_.output_width;
  msaa.output_height = config_.output_height;
  targets_.set_msaa(msaa, &blitter_);
  if (!commands_.create(device_, device_.graphics)) {
    if (error) *error = "the command pool";
    return false;
  }
  set_copies_in_front(config_.copies_in_front);
  resolved_.create(&device_, &allocator_, render);
  resolved_.set_full_scale(full);
  given_.create(device_, allocator_, targets_, resolved_, blitter_, [this](VkImageView view) { draws_.drop_over(view); });
  targets_.set_view_gone([this](VkImageView view) { draws_.drop_over(view); });
  const char* const give = env_value("BF_RENDER_GIVE");  // a number of Given::Which
  const int which = give ? std::clamp(std::atoi(give), int(Given::kNone), int(Given::kRanged)) : int(Given::kSame);
  given_.set_on(config_.vertex_resolves ? Given::Which(which) : Given::kNone);  // as DrawResources::given
  bindings_.init(&textures_, device_.features.texture_compression_bc);
  views_.init(&bindings_, &resolved_);

  DrawResources r;
  r.device = &device_;
  r.set = &set_;
  r.pipelines = &pipelines_;
  r.matched = &matched_;
  r.primitives = &primitives_;
  r.geometry = &geometry_;
  r.targets = &targets_;
  r.constants = &constants_;
  r.bindings = &bindings_;
  r.views = &views_;
  r.textures = &textures_;
  r.samplers = &samplers_;
  r.sets = &sets_;
  r.dirty = &dirty_;
  r.announce = &dirty_;
  r.uploads = &uploads_;
  r.memory = memory_;
  if (config_.vertex_resolves) {
    r.resolved = &resolved_;
    r.vertex_resolves = &vertex_resolves_;
    r.given = &given_;
  }
  DrawOptions options;
  // 1: small numbers, 2: no soft shadows, 3 both, 0 neither.
  if (const char* value = env_value("BF_RENDER_FACTS")) options.draw_facts &= uint32_t(std::atoi(value)) << 24;
  options.caps.wireframe = device_.features.fill_mode_non_solid;
  options.caps.depth_clamp = device_.features.depth_clamp;
  // NativeXRenderer's DrawPath::Initialize (D69, D114).
  alpha_to_coverage_setting(config_.alpha_to_coverage.c_str(), options.caps);
  const char* a2c = options.caps.alpha_to_coverage_blend_one ? "blended by alpha, depth where alpha >= 0.5 (D69)"
                    : options.caps.alpha_to_coverage_blend_msaa
                        ? "blended by alpha on surfaces with MSAA in the game (D69), the shader's 2x2 dither at 1x as "
                          "on the console (D114)"
                        : "the shader's 2x2 dither, as at 1x on the console";
  backend::log(0, "host MSAA: %d samples in the twins of the %ux%u targets; alpha to coverage: %s", config_.msaa,
               config_.output_width, config_.output_height, a2c);
  // Only with shaders made for clip distances, on a device that has them.
  options.nan_clip = config_.nan_clip && set_value(set_.config_text(), "clip_distance", 0) != 0 &&
                     device_.features.shader_clip_distance;
  // Shaders that get the scale take every scale, 1 too: the matched ones ask whether a texture is drawn larger, and a
  // change to another scale would have them all made again while the draws wait.
  scale_sent_ = set_value(set_.config_text(), "scale_sent", 0) == 1;
  options.system.resolution_scaled = scale_sent_ || config_.scale != 1.0f || config_.scale_y != 1.0f;
  options.param_gen_texel_centre = config_.param_gen_texel_centre;
  options.buffer_coherence = config_.buffer_coherence;
  options.first_vertex_resolves = config_.vertex_resolves && config_.first_vertex_resolves;
  options.wait.on = config_.compile_workers;
  options.wait.output_width = config_.output_width;
  options.wait.output_height = config_.output_height;
  textures_.hash_loads = config_.hash_texture_loads;
  if (!draws_.create(r, options, error)) return false;
  if (const char* check = env_value("BF_DRAW_CHECK_CHANGES"); check && *check == '1') draws_.set_check_changes(true);
  if (const char* wide = env_value("BF_RENDER_WIDE_PASSES"); wide && *wide == '0') draws_.set_wide_passes(false);
  draws_.set_before_wait(
      [](void* session) {
        HostSession& self = *static_cast<HostSession*>(session);
        if (self.look_ahead_) self.look_ahead_->ahead(self);
      },
      this);
  // D197: the soft filter's fetch constant the set was translated with (UINT32_MAX: none).
  const uint64_t soft = set_value(set_.config_text(), "soft_shadow_fetch_constant", UINT32_MAX);
  draws_.soft_shadows().set_fetch_constant(soft < 32 ? uint32_t(soft) : UINT32_MAX);
  samplers_.ready_offsets = set_value(set_.config_text(), "short_ways", 0) == 1;
  const char* lost_after = std::getenv("BF_TEST_DEVICE_LOST");
  test_lost_after_ = lost_after && *lost_after ? std::strtod(lost_after, nullptr) : -1.0;
  created_at_ = std::chrono::steady_clock::now();
  tape_ = Tape::from_environment();
  created_ = true;
  if (const char* calls = env_value("BF_RENDER_CALLS"); calls && calls[0] == '1') set_call_thread(true);
  return true;
}

// The maker of the shaders the set lacks: with the set's configuration, or without a file with this device's, as
// NativeXRenderer's ShaderCache::Initialize asks the device.
bool HostSession::start_maker(bool from_file, std::string* error) {
  bf_shaders::TranslatorConfig shaders;
  if (from_file) {
    if (!bf_shaders::ParseConfig(set_.config_text(), shaders, error)) return false;
    // Its shaders would read the system constants where older renderers put them.
    if (shaders.format != bf_shaders::kConfigFormat) {
      if (error) *error = "the set is of an older format than this program's shaders (translator_config.h)";
      return false;
    }
  } else {
    bf_shaders::DeviceFacts facts;
    facts.api_version = device_.api;
    facts.max_storage_buffer_range = device_.properties.limits.maxStorageBufferRange;
    facts.shader_clip_distance = device_.features.shader_clip_distance;
    facts.float_preserve = device_.features.float_preserve_32;
    facts.float_controls_2 = device_.features.float_controls_2;
    // A test's: tested, native, or minus, which gives every zero whose sign "native" leaves to the driver a minus.
    const char* value = env_value("BF_RENDER_PRODUCTS");
    const std::string products = value ? value : "";
    // Whether the card's own multiply gives 0 for a factor of 0 whatever the other is, as the console's does. All cards
    // of AMD have that instruction. That the form for it (translator_config.h, ZeroProducts) becomes that instruction is
    // known of Mesa's driver alone (docs/renderer-shaders.md). So AMD's own driver for Windows gets the shaders that
    // NVIDIA's gets: it was on in every log of a lost card of the RX 6000 series (30 Dec 2026).
    facts.multiplies_as_console =
        products.empty() ? device_.driver_id == VK_DRIVER_ID_MESA_RADV : products == "native";
    // A read with slopes that the shader hands over takes a card of NVIDIA longer than one with its own, and AMD's no
    // less long. The picture is the same but for a step in single points. A test's: 0.
    const char* slopes = env_value("BF_RENDER_OWN_SLOPES");
    facts.own_slopes = !slopes || *slopes != '0';
    // The same numbers in fewer steps. A test's: 0.
    const char* ways = env_value("BF_RENDER_SHORT_WAYS");
    facts.short_ways = !ways || *ways != '0';
    // Burnt ground without lines along the edges of its squares (../../shaders/translate/tile_index.h). 0: as before.
    const char* tiles = env_value("BF_RENDER_EXACT_TILES");
    facts.exact_tiles = !tiles || *tiles != '0';
    // A draw whose bones are old memory has corners as far off as an address read as a number (4.7e18). A card multiplies
    // two such places when it clips, which is too much for its numbers: the triangle ends in the middle of the picture
    // and covers half of it, black. Nothing of the game comes near 100,000, so a corner past a million is left out as one
    // that is not a number is (../../shaders/translate/vertex.cpp). 1: only past 1e20, as NativeXRenderer.
    const char* far_corners = env_value("BF_RENDER_FAR_CORNERS");
    if (!far_corners || *far_corners != '1') facts.largest_position = 1e6f;
    // The render scale comes with the constants, so that it can change in play. 0: it is baked in, as before.
    const char* sent = env_value("BF_RENDER_SCALE_SENT");
    facts.scale_sent = !sent || *sent != '0';
    shaders = bf_shaders::ConfigFor(facts, config_.scale, config_.scale_y, config_.soft_shadow_fetch_constant);
    if (!shaders.short_ways) backend::log(0, "the shaders take the long ways of the gamma and of a texel offset");
    if (!shaders.own_slopes) backend::log(0, "the shaders hand the slopes of a texture's place over");
    if (!shaders.exact_tiles) backend::log(0, "the card rounds which tile a square of the ground has");
    if (shaders.nan_clip_largest > 1e6f) backend::log(0, "corners past a million are drawn");
    const bool native = shaders.zero_products == bf_shaders::ZeroProducts::kNative;
    if (products == "minus") shaders.zero_products = bf_shaders::ZeroProducts::kMinusZero;
    // What neither the card nor a test decides: the tests that draws of small numbers do without have a name
    // (../../shaders/matched.h).
    if (!native && products.empty()) shaders.zero_products = bf_shaders::ZeroProducts::kMarked;
    if (native || !products.empty() || of_amd(device_.driver_id)) {
      backend::log(0, "the shaders multiply %s%s", native ? "with the card's own rule for 0" : "and test each factor for 0",
                   products == "minus" ? ", with a minus on every zero that may have one" : "");
    }
  }
  std::string why;
  makes_shaders_ = maker_.Create(shaders, &why);
  if (makes_shaders_) {
    set_.SetConfig(maker_.config_text(), maker_.config_hash());
    set_.SetSource(&maker_);
    return true;
  }
  // A file for what this program's translator does not make: what it lacks stays missing.
  if (!from_file && error) *error = why;
  return from_file;
}

// Whether the driver's results are kept in a file of ours too. NVIDIA's driver finds them in its own store, in 5 ms a
// pipeline. The file saved most of that at a start, but what the driver read out of it, 340 MB, stayed in memory until the
// program ended, and when its store was another by then the driver could read nothing in it and took half a minute to find
// that out (docs/r2d/platform.md, "Speed"). A cache of Vulkan's with no file to it gains nothing either, and its pipelines
// wait for the driver's lock. The driver of another maker needs the file: nobody knows what those keep.
// BF_RENDER_RESULTS_FILE=0 or 1 says it for a test.
bool HostSession::wants_results() const {
  if (const char* asked = env_value("BF_RENDER_RESULTS_FILE")) return *asked != '0';
  return !pipelines_.driver_keeps();
}

bool HostSession::open_pipelines(const std::filesystem::path& file, std::string* error,
                                 const std::filesystem::path& with_program) {
  if (!created_ || stored_.open || stored_.records) return false;
  using Clock = std::chrono::steady_clock;
  auto ms_since = [](Clock::time_point begun) {
    return std::chrono::duration<double, std::milli>(Clock::now() - begun).count();
  };
  stored_at_ = Clock::now();
  // The driver's results, 110 to 180 MB, are read while the translations are made.
  const bf_shaders::CardAndDriver card = bf_shaders::CardOf(device_.properties);
  std::filesystem::path beside = file;
  cache_path_ = beside.replace_extension(".vkcache");
  // They hold for these shaders and this MSAA setting alone. Never 0, which would be a file for any.
  cache_setting_ = (set_.config_hash() ^ uint64_t(config_.msaa) << 56) | 1;
  std::vector<uint8_t> results;
  std::thread reader;
  stored_.with_results = with_results_;
  if (with_results_) {
    reader = std::thread([&] {
      name_this_thread("BF Cache read");
      stored_.cache = bf_shaders::ReadDriverCache(cache_path_, card, results, cache_setting_);
    });
  } else {  // whose card and driver the last run had is known all the same
    stored_.cache = bf_shaders::DriverCacheOwner(cache_path_, card, cache_setting_);
  }

  bf_shaders::StorageContents contents;
  stored_.open = store_.Open(file, contents, &stored_.found, error);
  stored_.records = uint32_t(contents.pipelines.size());

  run_.samples = uint32_t(config_.msaa);
  run_.depth_unorm24 = targets_.depth_unorm24();
  run_.clip_distances = draws_.options().nan_clip;
  run_.texel_centre = config_.param_gen_texel_centre;
  run_.bias_dynamic = true;
  if (matched_.on()) {
    known_ = matched_list_.open(std::filesystem::path(file).replace_extension(".matched"), with_program);
    stored_.given = matched_list_.stats().given;
    stored_.of_list = uint32_t(bf_shaders::AddKnown(known_, run_, contents));
    bf_shaders::KeepForScale(known_, draws_.options().system.resolution_scaled);
    stored_.general_known = uint32_t(std::ranges::count_if(known_, &bf_shaders::MatchedPipeline::general));
    stored_.matched_known = uint32_t(known_.size()) - stored_.general_known;
  }

  // The translations, those a set from a file lacks too.
  {
    bf_shaders::ShaderList list;
    bf_shaders::AddContents(contents, list);
    stored_.shaders = uint32_t(list.microcode.size());
    bf_shaders::AddForms(maker_.config(), list);
    std::erase_if(list.translations, [&](const bf_shaders::ShaderList::Translation& t) {
      return set_.records().count({std::get<0>(t), std::get<1>(t), std::get<2>(t)}) != 0;
    });
    stored_.translations = uint32_t(list.translations.size());
    std::vector<std::string> errors;
    stored_.not_translated = uint32_t(make_shaders(list, errors));
    for (size_t i = 0; i < errors.size() && i < 4; ++i) backend::log(1, "a shader of the list: %s", errors[i].c_str());
  }
  if (stored_.open && makes_shaders_) maker_.SetStore(&store_);
  stored_.translate_ms = ms_since(stored_at_);

  // The driver has its results before the first pipeline is made.
  const Clock::time_point asking = Clock::now();
  if (reader.joinable()) reader.join();
  stored_.cache_read = results.size();
  if (!results.empty() && !pipelines_.load_cache(results)) stored_.cache = bf_shaders::CacheOwner::kDamaged;
  std::vector<uint8_t>().swap(results);
  failed_.Open(beside.replace_extension(".failed"), card);
  in_store_.Open(beside.replace_extension(".made"), card, bf_shaders::kMatchedRules);

  bf_shaders::RunPipelines wanted = bf_shaders::PipelinesFor(contents.pipelines, run_);
  stored_.other_msaa = uint32_t(wanted.other_msaa.size());
  stored_.motion = uint32_t(wanted.motion.size());
  stored_.same = uint32_t(wanted.same);
  stored_.unknown = uint32_t(wanted.unknown);
  other_msaa_ = std::move(wanted.other_msaa);
  ask_stored(wanted.now);
  pipelines_.set_keep_new(true);
  stored_.ask_ms = ms_since(asking);
  step_pipelines();
  const StoredPipelines::Part page = stored_.page, level = stored_.level;
  backend::log(0,
               "stored pipelines: %u of %u to make (%u the same but for the bias, %u of another MSAA setting, %u of the "
               "object motion, %u unknown, %u refused by this driver before); %u translations of %u shaders in %.0f ms, "
               "asked in %.0f ms; the driver's results on disk: %s%s",
               uint32_t(prepared_.size()), stored_.records, stored_.same, stored_.other_msaa, stored_.motion,
               stored_.unknown, stored_.failed_before, stored_.translations, stored_.shaders, stored_.translate_ms,
               stored_.ask_ms, bf_shaders::CacheOwnerName(stored_.cache),
               with_results_ ? "" : ", left to the driver's own store");
  backend::log(0,
               "stored pipelines: the runs before were drawn with %u of them as they are and with %u whose shaders know "
               "their textures (%u of both came with the program, and %u pipelines that the storage lacks with them); %u are "
               "made for the menu, then %u for the maps",
               stored_.general_known, stored_.matched_known, stored_.given, stored_.of_list, page.asked, level.asked);
  return stored_.open;
}

void HostSession::ask_stored(const std::vector<bf_shaders::DrawPipeline>& wanted) {
  stored_.page.finished = stored_.level.finished = false;  // step_pipelines sees the end, however soon it comes
  prepare_stored(wanted);
  // Nobody knows what the menu needs: all of them, as NativeXRenderer has it.
  if (!matched_.open(matched_list_, known_, prepared_, run_, &in_store_, draws_know(),
                     draws_.options().system.resolution_scaled)) {
    for (const auto& [pipeline, record] : prepared_) pipelines_.give_turn(*pipeline, Turn::kPage);
  }
}

// Small numbers, and no soft shadows while the player has none.
uint32_t HostSession::draws_know() {
  uint32_t know = draws_.options().draw_facts;
  if (draws_.soft_shadows().mode() != SoftShadowMode::kOff) know &= ~bf_shaders::PixelState::kNoSoftShadows;
  return know;
}

void HostSession::add_program(uint64_t hash, uint64_t own, const void* microcode, size_t bytes) {
  constexpr uint8_t kPixel = uint8_t(bf_shaders::ShaderType::kPixel);
  if (!created_ || cache_path_.empty() || !matched_.on() || !maker_.Add({kPixel, hash}, microcode, bytes)) return;
  // The records of the game's own one, as if runs had met the changed one in its place. They name no map: it is the one
  // that loads.
  std::vector<bf_shaders::MatchedPipeline> known;
  std::vector<bf_shaders::DrawPipeline> wanted;
  for (const bf_shaders::MatchedPipeline& one : known_) {
    if (one.pipeline.pixel_hash != own) continue;
    bf_shaders::DrawPipeline draw;
    if (bf_shaders::FromStored(one.pipeline, draw) != bf_shaders::Stored::kDraw) continue;
    bf_shaders::ForRun(draw, run_);
    // With the MSAA setting of this run where its pipelines have the game's own one so, else without (MatchedPipelines::open).
    for (const uint32_t samples : {run_.samples, draw.samples}) {
      draw.samples = samples;
      bf_shaders::StoredPipeline record;
      if (!bf_shaders::ToStored(draw, record)) break;
      if (std::ranges::none_of(prepared_, [&](const MatchedPipelines::Stored& p) {
            return std::memcmp(&p.second, &record, sizeof(record)) == 0;
          })) {
        continue;
      }
      wanted.push_back(draw);
      wanted.back().pixel.hash = hash;
      break;
    }
    bf_shaders::MatchedPipeline& ours = known.emplace_back(one);
    ours.pipeline.pixel_hash = hash;
    ours.menu = false;
    ours.maps = ours.first = 0;
  }
  if (known.empty()) return;
  for (size_t i = 0, count = other_msaa_.size(); i < count; ++i) {  // and for another setting, should the player change it
    if (other_msaa_[i].pixel.hash != own) continue;
    bf_shaders::DrawPipeline other = other_msaa_[i];
    other.pixel.hash = hash;
    other_msaa_.push_back(other);
  }
  if (of_level_.left.empty()) of_level_ = {.at = std::chrono::steady_clock::now()};
  const uint32_t versions = matched_.stats().asked;
  prepare_stored(wanted);
  // First the pipelines themselves, with which every draw can be drawn: the textures of our level need not be those that the
  // game's own program had. Then the versions that know these.
  std::vector<MatchedPipelines::Stored> theirs;
  for (const MatchedPipelines::Stored& one : prepared_) {
    if (one.second.pixel_hash != hash) continue;
    theirs.push_back(one);
    pipelines_.give_turn(*one.first, Turn::kLevel, {.maps = 0xFF, .first = 0xFF, .stored = false, .last = false});
    of_level_.left.push_back(one.first);
  }
  matched_.open(matched_list_, known, theirs, run_, &in_store_, draws_know(), draws_.options().system.resolution_scaled, true);
  known_.insert(known_.end(), std::make_move_iterator(known.begin()), std::make_move_iterator(known.end()));
  ++of_level_.programs;
  of_level_.pipelines += uint32_t(theirs.size());
  of_level_.versions += matched_.stats().asked - versions;
}

void HostSession::tell_level() {
  if (of_level_.left.empty()) return;
  std::erase_if(of_level_.left, [](const Pipelines::Pipeline* one) { return one->status.load(std::memory_order_acquire) != 0; });
  if (!of_level_.left.empty()) return;
  backend::log(0, "the level's own programs: %u with %u pipelines are there %.0f ms after the first came, %u versions that know "
                  "their textures are made behind them", of_level_.programs, of_level_.pipelines,
               std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - of_level_.at).count(),
               of_level_.versions);
}

void HostSession::prepare_stored(const std::vector<bf_shaders::DrawPipeline>& wanted) {
  auto shader_of = [&](const bf_shaders::TranslationKey& key) -> const Pipelines::Shader* {
    bool known = false;
    const Pipelines::Shader* shader = pipelines_.find_shader(key, &known);
    if (known) return shader;
    const std::vector<uint8_t>* spirv = set_.Find(key);
    if (!spirv) return nullptr;
    return makes_again_ ? pipelines_.shader(key, set_.GiveAway(key)) : pipelines_.shader(key, spirv->data(), spirv->size());
  };
  prepared_.reserve(prepared_.size() + wanted.size());
  for (const bf_shaders::DrawPipeline& p : wanted) {
    bf_shaders::StoredPipeline record;
    if (failed_.size() && bf_shaders::ToStored(p, record) && failed_.has(record)) {
      ++stored_.failed_before;
      continue;
    }
    const Pipelines::Shader* vertex = shader_of(p.vertex);
    const Pipelines::Shader* pixel = p.pixel.hash ? shader_of(p.pixel) : nullptr;
    if (!vertex || (p.pixel.hash && !pixel)) continue;
    VkFormat formats[5];
    for (uint32_t i = 0; i < 5; ++i) formats[i] = VkFormat(p.formats[i]);
    const VkRenderPass pass = targets_.render_pass(formats, p.samples);
    if (!pass) continue;
    const Pipelines::Pipeline* const pipeline = pipelines_.prepare(
        p.state, formats, VkPrimitiveTopology(p.topology), *vertex, pixel, pass, p.samples, Turn::kAsked);
    if (pipeline && bf_shaders::ToStored(p, record)) prepared_.emplace_back(pipeline, record);
  }
}

void HostSession::note_refused() {
  std::vector<bf_shaders::StoredPipeline> refused;
  for (const auto& [pipeline, record] : prepared_) {
    if (Pipelines::refused_by_driver(*pipeline)) refused.push_back(record);
  }
  failed_.add(refused);
}

// The driver finds what is in its store, so the menu's pipelines show whether it is still the store of the runs before. If
// not, nothing that rests is in there.
void HostSession::check_store() {
  const Pipelines::Made made = pipelines_.made();
  if (made.found * 2 >= made.quick + made.slow || !in_store_.size()) return;
  backend::log(0, "stored pipelines: the driver's store is another one than before: all are made for it again");
  in_store_.clear();
  pipelines_.store_is_new();
}

// A draw that asks after all for one that no run was drawn with would stand until the driver has made it, about 0.3 s.
// So the driver makes each of them once, whenever there is time for it, and finds it in its store from then on. The next
// starts leave them alone.
void HostSession::ask_rest() {
  std::vector<uint64_t> all;
  uint32_t rest = 0;
  for (const auto& [pipeline, record] : prepared_) {
    const uint64_t name = MatchedPipelines::name_in_store(*pipeline, record);
    if (in_store_.has(name)) continue;
    if (!pipelines_.stored(*pipeline)) {
      if (!pipeline->later.load(std::memory_order_relaxed)) continue;  // refused, or a draw's
      pipelines_.give_turn(*pipeline, Turn::kDriver);
      ++rest;
    }
    all.push_back(name);
  }
  stored_.rest += rest;
  if (rest) {
    backend::log(0, "stored pipelines: %u that no run was drawn with are made for the driver's own store, when there is time",
                 rest);
  }
  if (!all.empty() && pipelines_.driver_keeps()) {
    pipelines_.add(Turn::kDriver, this, [this, all = std::move(all)] { in_store_.add(all); });
  }
}

void HostSession::set_next_map(uint8_t map) {
  if (map == next_map_) return;
  map_untold_ = map ? 2 : 0;
  map_at_ = std::chrono::steady_clock::now();
  map_made_ = pipelines_.made();
  pipelines_.set_map(next_map_ = map);
  std::vector<VkPipeline> gone = matched_.take_gone();
  if (gone.empty()) return;
  backend::log(0, "stored pipelines: %u that the last map alone was drawn with are given back", uint32_t(gone.size()));
  gone_.push_back({0, std::move(gone)});
}

void HostSession::tell_map() {
  while (map_untold_ && (map_untold_ == 2 ? !pipelines_.first_left() : pipelines_.map_left_ms() == 0.0)) {
    const Pipelines::Made made = pipelines_.made();
    backend::log(0, "stored pipelines: %s the next map are there %.0f ms after it was named: %u made, the driver had %u "
                 "of them in its store", --map_untold_ ? "those of the first pictures of" : "all of",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - map_at_).count(),
                 uint32_t(made.quick + made.slow - map_made_.quick - map_made_.slow),
                 uint32_t(made.found - map_made_.found));
  }
}

void HostSession::destroy_gone() {
  for (; !gone_.empty() && gone_.front().point && device_.graphics.passed(gone_.front().point); gone_.pop_front()) {
    for (const VkPipeline one : gone_.front().pipelines) device_.fn.vkDestroyPipeline(device_.handle, one, nullptr);
  }
}

void HostSession::count_part(Turn turn, StoredPipelines::Part& part) const {
  const Pipelines::Prepared p = pipelines_.prepared(turn);
  const MatchedPipelines::Prepared m = matched_.prepared(turn);
  part.asked = p.asked + m.asked;
  part.made = p.made + m.made;
  part.failed = p.failed + m.failed;
  part.cached = p.cached + m.cached;
  const bool finished = p.finished() && m.finished();
  if (finished && !part.finished) {
    part.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stored_at_).count();
  }
  part.finished = finished;
}

void HostSession::step_pipelines() {
  if (cache_path_.empty()) return;
  const bool page_was = stored_.page.finished, both_were = stored_.finished();
  count_part(Turn::kPage, stored_.page);
  count_part(Turn::kLevel, stored_.level);
  stored_.cached_known = pipelines_.prepared().hits_known;
  stored_.cache_bytes = cache_bytes_.load(std::memory_order_relaxed);
  stored_.cache_ms = cache_us_.load(std::memory_order_relaxed) / 1000.0;
  const auto tell = [&](const char* whose, const StoredPipelines::Part& part) {
    backend::log(0, "stored pipelines of the %s: %u made and %u refused %.0f ms after the start; %u were in the driver's "
                 "results%s", whose, part.made, part.failed, part.ms, part.cached,
                 stored_.cached_known ? "" : " (it does not say)");
  };
  if (!page_was && stored_.page.finished) {
    pipelines_.set_low_priority(true);  // D135
    tell("menu", stored_.page);
    check_store();
  }
  if (!both_were && stored_.finished()) {
    tell("maps", stored_.level);
    note_refused();
    ask_rest();
  }
  stored_.rest_made = stored_.rest_made || (stored_.finished() && pipelines_.through(Turn::kDriver));
  if (stored_.rest > rest_told_ && stored_.rest_made) {
    rest_told_ = stored_.rest;
    backend::log(0, "stored pipelines: the driver has the rest, %.0f s after the start",
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - stored_at_).count());
  }
  // Behind the maps' part the driver's results are written, when it had to make some of it, and its memory is given back
  // (D173). A driver that keeps nothing itself has the rest in there too, and then they are written again.
  const bool keeps = pipelines_.driver_keeps();
  if (results_kept_ < (keeps ? 1u : 2u) && stored_.finished() && !writes_results_ &&
      pipelines_.through(results_kept_ ? Turn::kDriver : Turn::kLevel)) {
    const StoredPipelines::Part both = stored_.both();
    const bool theirs = stored_.cache != bf_shaders::CacheOwner::kOurs;
    const bool effects = device_.pool && device_.pool->stats().compiled;
    // Without results the file is a few bytes. One from before, with results in it, gives its place back.
    std::error_code ignored;
    const auto size = std::filesystem::file_size(cache_path_, ignored);
    const bool changed = !with_results_ ? both.made && (theirs || (!ignored && size > 4096))
                         : effects      ? true
                         : theirs       ? both.made != 0
                                        : stored_.cached_known && both.cached < both.made;
    const bool again = results_kept_++;
    write_driver_cache(again ? stored_.rest != 0 && theirs : changed,
                       theirs || again || !with_results_ ? 0 : both.made - both.cached, keeps || again);
  }
  tell_map();
  tell_level();
  constexpr uint64_t kKeepEvery = 60;  // frames
  if (stats_.frames % kKeepEvery == 0) {
    keep_new_pipelines();
    drop_words();
  }
}

// The SPIR-V stays while the start makes its pipelines, most of them two or three of the same shaders. From then on what a
// draw needed of it stays for a moment: its pipeline, the one that knows its textures and a feature's variant are all made
// of it.
void HostSession::drop_words() {
  if (!makes_again_ || !stored_.finished()) return;
  while (set_.size()) {
    const bf_shaders::TranslationKey key = set_.records().begin()->first;
    set_.Drop(key);
  }
  constexpr double kWordsKept = 10.0;  // seconds
  const uint64_t held = pipelines_.words_held().bytes;
  pipelines_.drop_words(kWordsKept);
  const Pipelines::WordsHeld now = pipelines_.words_held();
  constexpr uint64_t kWorthALine = 16ull << 20;
  if (held >= now.bytes + kWorthALine) {
    backend::log(0, "the SPIR-V of the shaders: %.0f MB given back, %.0f MB of %u shaders stay for now, %u made again so far",
                 double(held - now.bytes) / double(1 << 20), double(now.bytes) / double(1 << 20), now.shaders, now.again);
  }
}

// `missed`: so many pipelines were not in a file that is ours. `last`: no pipeline needs them any more.
void HostSession::write_driver_cache(bool changed, uint32_t missed, bool last) {
  // NVIDIA's driver packs these results with a dictionary that lies in its own store alone (docs/r2d/platform.md,
  // "Speed"). When that store is another by now, it can read none of them, compiles everything again, and still gives
  // back the old bytes for them. Written again they would be of no use at any later start.
  constexpr uint32_t kNvidia = 0x10DE;
  const uint64_t read = stored_.cache_read;
  const bool may_be_dead = missed >= 64 && device_.properties.vendorID == kNvidia;
  auto finish = [this, changed, missed, read, may_be_dead, last] {
    if (changed) {
      const auto begun = std::chrono::steady_clock::now();
      const std::vector<uint8_t> data = pipelines_.cache_data();
      if (may_be_dead && data.size() < read + uint64_t(missed) * 1024) {
        std::error_code ignored;
        std::filesystem::remove(cache_path_, ignored);
        backend::log(1, "the driver could not use its results on disk for %u pipelines and keeps them as they are: the file "
                     "is deleted, the next start writes a new one",
                     missed);
      } else if (!data.empty() && bf_shaders::WriteDriverCache(cache_path_, data.data(), data.size(), cache_setting_)) {
        cache_bytes_ = data.size();
        cache_us_ = uint32_t(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begun).count());
      }
    }
    if (last) pipelines_.release_cache();
    writes_results_ = false;
  };
  writes_results_ = true;
  if (cache_writer_.joinable()) cache_writer_.join();  // it is through
  if (pipelines_.threads()) {
    cache_writer_ = std::thread([finish] {
      name_this_thread("BF Cache write");
      finish();
    });
  } else {
    finish();
  }
}

void HostSession::keep_new_pipelines() {
  if (!pipelines_.has_new()) return;
  std::vector<Pipelines::Asked> made, failed;
  pipelines_.take_new(made, failed);
  auto record_of = [](const Pipelines::Asked& asked, bf_shaders::StoredPipeline& record) {
    bf_shaders::DrawPipeline p;
    p.vertex = asked.vertex;
    if (asked.pixel.hash) p.pixel = asked.pixel;
    p.state = asked.state;
    for (uint32_t i = 0; i < 5; ++i) p.formats[i] = uint32_t(asked.formats[i]);
    p.topology = uint32_t(asked.topology);
    p.samples = asked.samples;
    return bf_shaders::ToStored(p, record);
  };
  bf_shaders::StoredPipeline record;
  for (const Pipelines::Asked& asked : made) {
    if (record_of(asked, record)) store_.AddPipeline(record);
  }
  for (const Pipelines::Asked& asked : failed) {
    if (record_of(asked, record)) failed_.add(record);
  }
  stored_.drawn_new += uint32_t(made.size());
  stored_.drawn_failed += uint32_t(failed.size());
}

void HostSession::close_pipelines() {
  if (cache_writer_.joinable()) cache_writer_.join();
  if (cache_path_.empty()) return;
  matched_.stop();
  pipelines_.drop(this);
  matched_list_.write();
  matched_list_.close();
  known_.clear();
  keep_new_pipelines();
  maker_.SetStore(nullptr);
  store_.Close();
  prepared_.clear();
  of_level_ = {};
  results_kept_ = 0;
  stored_ = StoredPipelines();
  next_map_ = 0, map_untold_ = 0;
  for (Gone& gone : gone_) gone.point = last_point_;  // the GPU is done with everything
  destroy_gone();
  cache_path_.clear();
  cache_bytes_ = 0;
  cache_us_ = 0;
}

void HostSession::destroy() {
  if (device_.handle != VK_NULL_HANDLE) {
    if (cmd_ != VK_NULL_HANDLE) submit();
    set_call_thread(false);
    device_.wait_idle();
  }
  if (lists_pool_ && device_.pool) device_.pool->list();
  close_pipelines();
  // In the reverse order of create; each piece's destroy wants the GPU done with it.
  draws_.destroy();
  commands_.destroy();
  vertex_writer_.destroy();
  blitter_.destroy();
  resolved_.destroy();
  sets_.destroy();
  samplers_.destroy();
  textures_.destroy();
  constants_.destroy();
  targets_.destroy();
  given_.destroy();
  geometry_.destroy();
  matched_.destroy();
  pipelines_.destroy();
  allocator_.destroy();
  device_.destroy();
  surface_.destroy();
  instance_.destroy();
  cmd_ = front_ = VK_NULL_HANDLE;
  created_ = false;
}

void HostSession::target_read(Target* target) {
  if (!created_ || !Targets::msaa_draw_needs_copy(target, false)) return;
  const VkCommandBuffer cmd = frame_commands();
  if (cmd != VK_NULL_HANDLE) targets_.msaa_read(cmd, target);
}

void HostSession::target_write(Target* target) {
  if (!created_ || !target) return;
  if (target->notes) {
    const VkCommandBuffer cmd = Given::needs_keep(*target) ? frame_commands() : VK_NULL_HANDLE;
    if (cmd != VK_NULL_HANDLE || !Given::needs_keep(*target)) given_.keep(cmd, *target);
  }
  if (!target->msaa) return;
  const VkCommandBuffer cmd = frame_commands();
  if (cmd != VK_NULL_HANDLE) targets_.msaa_write(cmd, target);
}

VkCommandBuffer HostSession::command_buffer() {
  if (cmd_ == VK_NULL_HANDLE) {
    cmd_ = commands_.begin();
    draws_since_submit_ = draws_wanted_ = 0;
    if (cmd_ != VK_NULL_HANDLE) {
      for (SubmitListener* listener : submit_listeners_) listener->begun(cmd_, false);
    }
  }
  return cmd_;
}

bool HostSession::set_call_thread(bool on, bool above_normal, uint32_t spins) {
  if (on == call_thread_.running()) {
    rest_call_thread(false);
    return on;
  }
  submit();  // no buffer of the pool is open
  commands_.through(nullptr);
  call_thread_.stop();
  if (on && call_thread_.start(device_, above_normal, spins)) {
    commands_.through(&call_thread_);
    backend::log(0, "the driver's calls are made by a thread of their own");
  }
  return call_thread_.running();
}

void HostSession::rest_call_thread(bool on) {
  if (!call_thread_.running() || on == call_thread_.resting()) return;
  submit();
  if (on) commands_.through(nullptr);
  call_thread_.rest(on);
  if (!on) commands_.through(&call_thread_);
}

void HostSession::when_given(std::function<void()> what) {
  if (!call_thread_.running() || call_thread_.resting()) return what();
  call_thread_.run(std::move(what));
  call_thread_.publish();  // that thread is at the submit still, so this wakes nobody
}

void HostSession::set_copies_in_front(bool on) {
  if (on) {
    geometry_.set_front([this] { return front_commands(); });
  } else {
    geometry_.set_front(nullptr);
  }
}

VkCommandBuffer HostSession::front_commands() {
  if (front_ == VK_NULL_HANDLE) {
    front_ = commands_.begin();
    if (front_ != VK_NULL_HANDLE) {
      for (SubmitListener* listener : submit_listeners_) listener->begun(front_, true);
    }
  }
  return front_;
}

uint64_t HostSession::submit(const backend::Queue::Wait* waits, uint32_t wait_count, const VkSemaphore* signals,
                             uint32_t signal_count) {
  if (cmd_ == VK_NULL_HANDLE) return 0;
  draws_.end_pass(cmd_);
  if (test_lost_after_ >= 0.0 && !device_.lost() &&
      std::chrono::duration<double>(std::chrono::steady_clock::now() - created_at_).count() >= test_lost_after_) {
    device_.mark_lost("BF_TEST_DEVICE_LOST");
  }
  textures_.finish_loads();  // the copies recorded are of these texels
  geometry_.close_front(front_);
  for (SubmitListener* listener : submit_listeners_) {
    if (front_ != VK_NULL_HANDLE) listener->ending(front_, true);
    listener->ending(cmd_, false);
  }
  const uint64_t point = commands_.submit(cmd_, waits, wait_count, signals, signal_count, front_);
  cmd_ = front_ = VK_NULL_HANDLE;
  draws_since_submit_ = draws_wanted_ = 0;
  if (!point) {
    ++stats_.failed_submits;
    return 0;
  }
  ++stats_.submits;
  last_point_ = point;
  for (Gone& gone : gone_) {
    if (!gone.point) gone.point = point;
  }
  draws_.submitted(point);
  blitter_.close(point);
  vertex_writer_.close(point);
  // A copy: a listener may remove itself when it is told.
  const std::vector<SubmitListener*> listeners = submit_listeners_;
  for (SubmitListener* listener : listeners) listener->submitted(point);
  return point;
}

void HostSession::add_submit_listener(SubmitListener* listener) {
  if (!listener) return;
  if (std::find(submit_listeners_.begin(), submit_listeners_.end(), listener) != submit_listeners_.end()) return;
  submit_listeners_.push_back(listener);
}

void HostSession::remove_submit_listener(SubmitListener* listener) {
  submit_listeners_.erase(std::remove(submit_listeners_.begin(), submit_listeners_.end(), listener),
                          submit_listeners_.end());
}

DrawResult HostSession::draw(const DrawCall& call) {
  if (!created_) return DrawResult::kCount;
  if (tape_) {
    // As every tape has them: the bench finds them again.
    if (const DrawCall::OwnVertices& own = call.own_vertices; own.serial) {
      tape_->announce(own.begin, own.end - own.begin, resources::Source::kOther, memory_);
    }
    tape_->draw(call);
  }
  if (hook_ && !hook_->draw_start(call)) {
    draws_.skipped(call);
    ++stats_.draws;
    ++stats_.results[uint32_t(DrawResult::kLeftOut)];
    return DrawResult::kLeftOut;
  }
  VkCommandBuffer cmd = command_buffer();
  if (cmd == VK_NULL_HANDLE) return DrawResult::kCount;
  ++stats_.draws;
  DrawResult result = draws_.draw(cmd, call);
  if (result == DrawResult::kVertexResolveFirst) {
    // D155: the newest resolve of each texture this draw is the first to read as vertices goes into the guest buffer
    // now (the read back submits what is recorded), then the draw is recorded, the textures marked already.
    const std::vector<ResolvedTexture*> first = draws_.last().first_vertex;
    for (ResolvedTexture* texture : first) {
      ++(write_vertex_texture(texture) ? stats_.first_vertex_writes : stats_.first_vertex_failed);
    }
    cmd = command_buffer();
    if (cmd == VK_NULL_HANDLE) return DrawResult::kCount;
    result = draws_.draw(cmd, call);
  }
  if (result == DrawResult::kConstantsFull) {
    // The ring holds this frame's constants: submit what is recorded, then the ring can be waited for.
    submit();
    cmd = command_buffer();
    if (cmd == VK_NULL_HANDLE) return DrawResult::kCount;
    ++stats_.redrawn;
    result = draws_.draw(cmd, call);
  }
  ++stats_.results[uint32_t(result)];
  if (result == DrawResult::kCompiling) note_late(call);
  if (result == DrawResult::kDrawn || result == DrawResult::kUploads) {
    stats_.msaa_draws += draws_.last().samples > 1;
  }
  if (++draws_since_submit_ >= std::max(config_.draws_per_submit, draws_wanted_)) {
    if (draws_since_submit_ >= config_.draws_while_busy || device_.graphics.passed(last_point_)) {
      submit();
    } else {
      draws_wanted_ = draws_since_submit_ + 64;
    }
  }
  return result;
}

void HostSession::note_late(const DrawCall& call) {
  if (late_frame_ != call.frame) ++stats_.late_frames, late_frame_ = call.frame;
  if (late_.size() >= 4096) late_.clear();
  Late& late = late_[call.vertex_hash * 31 + call.pixel_hash];
  if (late.frame == call.frame) return;
  late.row = late.frame + 1 == call.frame ? late.row + 1 : 1;
  late.frame = call.frame;
  if (late.row != 30 || ++late_told_ > 20) return;
  backend::log(1, "a draw was left out in 30 pictures in a row, its pipeline is still not there (VS %016llX, PS %016llX)",
               (unsigned long long)call.vertex_hash, (unsigned long long)call.pixel_hash);
}

void HostSession::get_targets(const GuestSurface (&surfaces)[5], Target* (&colors)[4], Target*& depth,
                              Binding binding) {
  for (uint32_t i = 0; i < 4; ++i) colors[i] = surfaces[i] ? targets_.get(surfaces[i]) : nullptr;
  depth = surfaces[4] ? targets_.get(surfaces[4], targets_.kind_for(surfaces[4], binding)) : nullptr;
}

bool HostSession::set_scales(const RenderScale& render, const RenderScale* full) {
  const RenderScale whole = full ? *full : render;
  const auto same = [](const RenderScale& a, const RenderScale& b) { return a.x == b.x && a.y == b.y; };
  if (!created_ || tape_ || !scale_sent_ || !(render.x > 0.0f && render.y > 0.0f)) return false;
  if (same(render, render_scale()) && (full != nullptr) == upscales() && same(whole, targets_.full_scale()))
    return true;
  const VkCommandBuffer cmd = frame_commands();
  if (cmd == VK_NULL_HANDLE) return false;
  // What the game made of its pictures stays, taken over at the new size: some of it is made once and read for long.
  // The surfaces are drawn anew in each frame.
  given_.home(cmd);
  std::vector<ResolvedTexture> left;
  const uint32_t carried =
      resolved_.rescale(render, whole, full != nullptr, left, [&](ResolvedTexture& from, ResolvedTexture& to) {
        if (!given_.settle(cmd, from) || !from.image.handle) return false;
        const BlitRect all{0, 0, from.width, from.height}, now{0, 0, to.width, to.height};
        clear_new(cmd, device_, to, false, now);
        resolved_use(cmd, device_, from, false, TargetUse::kSampled);
        resolved_use(cmd, device_, to, false, TargetUse::kAttachment);
        for (uint32_t i = 0; i < to.slices; ++i) {
          const VkImageView source = resolved_.slice_view(from, i), view = resolved_.slice_view(to, i);
          if (!source || !view ||
              !blitter_.copy(cmd, BlitSource::kColorScaled, source, VK_NULL_HANDLE, all,
                             {view, to.format, to.width, to.height}, now)) {
            return false;
          }
        }
        return true;
      });
  flush();
  for (ResolvedTexture& t : left) resolved_.let_go(t, &device_.graphics, last_point_);
  targets_.expect_again();
  targets_.drop(TargetKind::kRender, device_.graphics, last_point_);
  targets_.drop(TargetKind::kFull, device_.graphics, last_point_);
  targets_.set_full(false);
  targets_.set_scales(render, whole);
  config_.scale = render.x, config_.scale_y = render.y;
  config_.full_scale = full ? full->x : 0.0f, config_.full_scale_y = full ? full->y : 0.0f;
  set_shadow_scale(shadow_asked_);  // it counts only above the render scale
  draws_.forget_shadow_view();
  backend::log(0, "render scale %.3f x %.3f from the next frame on, %s%.3f x %.3f; %u textures of the game taken over",
               render.x, render.y, full ? "after the upscaler " : "the picture ", whole.x, whole.y, carried);
  if (msaa_asked_) set_msaa(msaa_asked_);  // an upscaler takes one sample, and without it the setting's count again
  return true;
}

float HostSession::set_shadow_scale(double asked) {
  shadow_asked_ = asked;
  if (!created_) return 0.0f;
  // As NativeXRenderer's start (renderer.cpp, D92). DiligentCore's MaxTexture2DDimension is Vulkan's
  // maxImageDimension2D.
  float shadow = 0.0f;
  const bool scaled = shadow_map_scale(asked, device_.properties.limits.maxImageDimension2D,
                                       std::max(config_.scale, config_.scale_y), shadow);
  // D953: a change while playing. The maps drawn and resolved at the old scale are let go once the GPU is done with
  // them. The game draws its shadow maps every frame, so the next frame makes them at the new one.
  if (targets_.shadow_scaled() && !(scaled && targets_.shadow_scale().x == shadow)) {
    flush();
    targets_.drop(TargetKind::kShadow, device_.graphics, last_point_);
    resolved_.drop_shadow(&device_.graphics, last_point_);
    draws_.forget_shadow_view();
  }
  targets_.set_shadow_maps(scaled, config_.output_width, config_.output_height);
  if (!scaled) return 0.0f;
  RenderScale scale;
  scale.x = scale.y = shadow;
  targets_.set_shadow_scale(scale);
  resolved_.set_shadow_scale(scale);
  return scale.x;
}

bool HostSession::foreseen(bool upscaled) {
  if (!created_) return true;
  constexpr std::chrono::milliseconds kForesee(3000), kLook(50);
  const uint32_t samples = upscaled ? 1 : msaa_asked_ ? msaa_samples_of(msaa_asked_) : uint32_t(config_.msaa);
  const auto now = std::chrono::steady_clock::now();
  Foreseen& f = foreseen_;
  // What was foreseen a while ago says nothing of the draws of now.
  if (f.samples != samples || f.full != upscaled || (f.done && now - f.looked > kForesee)) {
    f = Foreseen{samples, upscaled, false, 0, now, now - kLook};
  }
  if (f.done || now - f.looked < kLook) return f.done;
  f.looked = now;
  const uint32_t coming = draws_.foresee(samples, upscaled);
  f.most = std::max(f.most, coming);
  f.done = !coming || now - f.since >= kForesee;
  if (f.done && f.most) {
    backend::log(0, "%u pipelines were made ahead of a change in %.0f ms, %u are still to come", f.most - coming,
                 std::chrono::duration<double, std::milli>(now - f.since).count(), coming);
  }
  return f.done;
}

void HostSession::set_msaa(int32_t asked) {
  // A temporal upscaler takes one sample of a pixel (create).
  msaa_asked_ = asked;
  const int32_t samples = upscales() ? 1 : int32_t(msaa_samples_of(asked));
  if (!created_ || tape_ || samples == config_.msaa || !foreseen(upscales())) return;
  const VkCommandBuffer cmd = frame_commands();
  if (cmd == VK_NULL_HANDLE) return;
  targets_.msaa_settle(cmd);
  given_.home(cmd);  // a target with a twin gives nothing
  flush();
  targets_.change_msaa(uint32_t(samples), device_.graphics, last_point_);
  config_.msaa = samples;
  // D406: the storage's pipelines of this setting, at the workers' own priority as at the start.
  std::vector<bf_shaders::DrawPipeline> wanted;
  std::erase_if(other_msaa_, [&](const bf_shaders::DrawPipeline& p) {
    if (p.samples != uint32_t(samples)) return false;
    wanted.push_back(p);
    return true;
  });
  if (!wanted.empty()) {
    pipelines_.set_low_priority(false);
    run_.samples = uint32_t(samples);
    ask_stored(wanted);
  }
  backend::log(0, "host MSAA: %d samples from the next frame on; %u stored pipelines of it to make", samples,
               uint32_t(wanted.size()));
}

ClearCounts HostSession::record_clears(const ClearPlan& plan, const ClearTargets& bound, bool tiled, bool resolve) {
  ClearCounts counts;
  VkCommandBuffer cmd = outside_pass();
  if (cmd == VK_NULL_HANDLE) return counts;
  before_clears(cmd, plan, bound, tiled, ClearPart::kColors);
  if (!hook_ || !clears_depth(plan, bound, tiled)) {
    before_clears(cmd, plan, bound, tiled, ClearPart::kDepth);
    return record_clear(cmd, device_, targets_, plan, bound, tiled);
  }
  counts = record_clear(cmd, device_, targets_, plan, bound, tiled, ClearPart::kColors);
  hook_->depth_clear(*bound.depth, resolve);
  cmd = outside_pass();  // the hook may have submitted the one before
  if (cmd == VK_NULL_HANDLE) return counts;
  before_clears(cmd, plan, bound, tiled, ClearPart::kDepth);
  add(counts, record_clear(cmd, device_, targets_, plan, bound, tiled, ClearPart::kDepth));
  return counts;
}

void HostSession::before_clears(VkCommandBuffer cmd, const ClearPlan& plan, const ClearTargets& bound, bool tiled,
                                ClearPart part) {
  // `on`: whether a clear is one of the target's. `whole`: one of all its parts.
  const auto before = [&](Target& target, const auto& on, const auto& whole) {
    bool any = false;
    for (const ClearOp& op : plan.ops) {
      if (!on(op) || (op.predicated && !tiled)) continue;
      if (whole(op) && clear_covers_target(target, op.rect)) {
        given_.clear(target);  // nothing of it stays
        return;
      }
      VkRect2D rect;
      any |= host_clear_rect(target, op.rect, rect);
    }
    if (any) given_.keep(cmd, target);
  };
  if (part != ClearPart::kDepth) {
    for (int32_t i = 0; i < 4; ++i) {
      if (!bound.colors[i] || !bound.colors[i]->notes) continue;
      before(*bound.colors[i], [i](const ClearOp& op) { return op.color && op.target == i; },
             [](const ClearOp&) { return true; });
    }
  }
  if (part != ClearPart::kColors && bound.depth && bound.depth->depth) {
    before(*bound.depth, [](const ClearOp& op) { return op.depth || op.stencil; },
           [](const ClearOp& op) { return op.depth && op.stencil; });
  }
}

bool HostSession::settle(ResolvedTexture& texture) {
  if (!texture.shown && !texture.mixed && !texture.image_gone) return texture.made;
  const VkCommandBuffer cmd = frame_commands();
  return cmd != VK_NULL_HANDLE && given_.settle(cmd, texture) && !texture.image_gone;
}

ClearCounts HostSession::clear(const ClearPlan& plan, const GuestSurface (&surfaces)[5], bool tiled) {
  ClearCounts counts;
  if (!created_) return counts;
  if (tape_) tape_->clear(plan, surfaces, tiled);
  ClearTargets bound;
  // D92: NativeXRenderer's ExecuteClear takes the depth surface's target only for a clear of depth or stencil, as a
  // depth only binding when no color surface is bound.
  bool clears_depth = false;
  for (const ClearOp& op : plan.ops) clears_depth |= op.depth || op.stencil;
  const bool color_bound = surfaces[0] || surfaces[1] || surfaces[2] || surfaces[3];
  get_targets(surfaces, bound.colors, bound.depth,
              clears_depth && !color_bound ? Binding::kDepthOnly : Binding::kUnknown);
  counts = record_clears(plan, bound, tiled, false);
  ++stats_.clears;
  stats_.cleared += counts.cleared;
  stats_.clear_no_target += counts.no_target;
  stats_.clear_empty += counts.empty;
  stats_.clear_predicated += counts.predicated;
  return counts;
}

HostResolveCounts HostSession::resolve(const ResolvePlan& plan, const HostResolveCall& call,
                                       const GuestSurface (&surfaces)[5]) {
  HostResolveCounts counts;
  ResolveInto* const into = std::exchange(into_, nullptr);
  if (into) into->taken = nullptr;
  if (!created_) return counts;
  if (tape_) tape_->resolve(plan, call, surfaces);
  ++stats_.resolves;
  const GuestSurface& surface = surfaces[plan.source < 5 ? plan.source : 0];
  Target* colors[4];
  Target* depth = nullptr;
  get_targets(surfaces, colors, depth, Binding::kUnknown);  // D92: a resolve marks no shadow map, it finds one
  Target* source = plan.source == 4 ? depth : plan.source < 4 ? colors[plan.source] : nullptr;
  if (!source && plan.copy != ResolveCopy::kNone) ++stats_.resolve_no_source;
  VkCommandBuffer cmd = command_buffer();
  if (cmd == VK_NULL_HANDLE) return counts;
  draws_.end_pass(cmd);
  BlitRect copied;
  if (record_resolve_copy(cmd, device_, targets_, resolved_, blitter_, plan, call, surface, source, true, counts,
                          copied, into, &given_)) {
    ClearPlan clears;
    ClearTargets bound;
    if (resolve_clears(call, source, depth, copied, clears, bound)) {
      counts.clears = record_clears(clears, bound, false, true);
    }
  }
  stats_.resolve_copies += counts.copies;
  stats_.resolves_given += counts.given;
  stats_.resolve_packed += counts.packed;
  stats_.resolve_skipped += counts.skipped;
  stats_.cleared += counts.clears.cleared;
  stats_.clear_no_target += counts.clears.no_target;
  if (config_.vertex_resolves) write_vertex_resolve(plan);
  return counts;
}

void HostSession::write_vertex_resolve(const ResolvePlan& plan) {
  // As NativeXRenderer's ExecuteResolve: a 2D texture's slice 0 that a draw read as vertices.
  if (plan.dimension == 3 || plan.slice != 0 || plan.level != 0) return;
  ResolvedTexture* texture = resolved_.find_newest(plan.address, false);
  if (!texture || !texture->vertex_data) return;
  if (!writes_vertices(texture)) return;
  if (!write_vertex_texture(texture)) {
    ++stats_.vertex_resolve_failed;
    return;
  }
  ++stats_.vertex_resolve_writes;
}

bool HostSession::writes_vertices(const ResolvedTexture* texture) {
  return texture && !texture->cube && texture->last_layout.valid && texture->last_layout.address == texture->address &&
         vertex_resolve_words(texture->last_layout.guest_format);
}

bool HostSession::write_vertex_texture(ResolvedTexture* texture) {
  // D155 asks for any texture it marked; only the ones a resolve's layout can be written for are (as
  // NativeXRenderer's WriteToMirror writes only the 32 bit float formats). The others count as failed.
  if (!writes_vertices(texture) || !texture->made || !settle(*texture) || texture->slice0 == VK_NULL_HANDLE) return false;
  const ResolvedTexture::GuestLayout& layout = texture->last_layout;
  const uint32_t reach = vertex_resolves_.reach(layout);
  if (!reach || uint64_t(layout.address) + reach > geometry_.guest_bytes()) return false;
  VkCommandBuffer cmd = frame_commands();
  if (cmd == VK_NULL_HANDLE) return false;
  resolved_use(cmd, device_, *texture, false, TargetUse::kSampled);
  geometry_.before_gpu_write(cmd, layout.address, layout.address + reach);
  if (!vertex_writer_.write(cmd, texture->slice0, geometry_.guest_buffer(), geometry_.guest_bytes(), layout, reach)) {
    return false;
  }
  geometry_.gpu_wrote();
  uploads_.use(layout.address, layout.address + reach);
  vertex_resolves_.wrote(*texture, layout.address, layout.address + reach);
  // And as a picture in the order of the bytes, for the draw that reads them so (as_read).
  if (ResolvedTexture* const rows = resolved_.rows_of(*texture)) {
    resolved_use(cmd, device_, *rows, false, TargetUse::kStorage);
    if (vertex_writer_.write_rows(cmd, texture->slice0, rows->slice0, layout)) {
      rows->last_resolve = texture->last_resolve;
      ++stats_.row_writes;
    }
  }
  return true;
}

void HostSession::announce(uint32_t address, uint32_t size, resources::Source source) {
  if (tape_) tape_->announce(address, size, source, memory_);
  dirty_.announce(address, size, source);
}

void HostSession::note_range(uint32_t first, uint32_t size, bool cpu_write) {
  if (tape_) tape_->note(first, size, cpu_write);
  resolved_.note_range(first, size, cpu_write);
}

uint64_t HostSession::flush() {
  if (!created_) return 0;
  if (tape_) tape_->flush();
  return submit();
}

namespace {

// The texel size of the host formats a resolve writes (resolved_textures.cpp, HostTextureFormat); 0 for others.
uint32_t texel_bytes(VkFormat format) {
  switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
    case VK_FORMAT_R16G16_UNORM:
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R32_SFLOAT:
    case VK_FORMAT_R32_UINT:
      return 4;
    case VK_FORMAT_R16G16B16A16_UNORM:
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R32G32_SFLOAT:
      return 8;
    case VK_FORMAT_R32G32B32A32_SFLOAT:
      return 16;
    case VK_FORMAT_R8_UNORM:
      return 1;
    case VK_FORMAT_R8G8_UNORM:
    case VK_FORMAT_R16_UNORM:
    case VK_FORMAT_R16_SFLOAT:
      return 2;
    default:
      return 0;
  }
}

}  // namespace

bool HostSession::read_resolved(uint32_t address, Picture& out, uint32_t slice) {
  out = Picture();
  if (!created_) return false;
  return read_texture(resolved_.find_newest(address), slice, out);
}

bool HostSession::read_texture(ResolvedTexture* texture, uint32_t slice, Picture& out) {
  out = Picture();
  if (!texture || !texture->made || !settle(*texture) || texture->image.handle == VK_NULL_HANDLE) return false;
  if (slice >= (texture->image.layers ? texture->image.layers : 1)) return false;
  const uint32_t bytes = texel_bytes(texture->format);
  if (!bytes) return false;
  backend::Buffer back;
  const VkDeviceSize size = VkDeviceSize(texture->width) * texture->height * bytes;
  if (!allocator_.make_buffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback, back)) {
    return false;
  }
  VkCommandBuffer cmd = command_buffer();
  if (cmd == VK_NULL_HANDLE) {
    allocator_.destroy(back);
    return false;
  }
  draws_.end_pass(cmd);
  // Every slice alike, as the registry keeps its use (host_resolve.h, resolved_use).
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = texture->use.access;
  b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  b.oldLayout = texture->use.layout;
  b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = texture->image.handle;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, texture->image.layers ? texture->image.layers : 1};
  device_.fn.vkCmdPipelineBarrier(cmd, texture->use.stages, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                                  1, &b);
  texture->use = {VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT};
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, slice, 1};
  region.imageExtent = {texture->width, texture->height, 1};
  device_.fn.vkCmdCopyImageToBuffer(cmd, texture->image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.handle, 1,
                                    &region);
  VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  device_.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                                  nullptr, 0, nullptr);
  const uint64_t point = submit();
  const bool done = point && device_.graphics.wait(point);
  if (done) {
    allocator_.invalidate(back.memory);
    out.width = texture->width;
    out.height = texture->height;
    out.bytes_per_texel = bytes;
    out.format = texture->format;
    out.slices = texture->image.layers ? texture->image.layers : 1;
    out.shadow = texture->shadow;
    out.texels.assign(back.data(), back.data() + size);
  }
  allocator_.destroy(back);
  return done;
}

VkCommandBuffer HostSession::outside_pass() {
  if (!created_) return VK_NULL_HANDLE;
  VkCommandBuffer cmd = command_buffer();
  if (cmd != VK_NULL_HANDLE) draws_.end_pass(cmd);
  return cmd;
}

VkCommandBuffer HostSession::frame_commands() {
  const VkCommandBuffer cmd = outside_pass();
  if (cmd != VK_NULL_HANDLE) targets_.clear_waiting(cmd);  // a feature may look at a target by itself
  return cmd;
}

bool HostSession::front_buffer(uint32_t address, FrontBuffer& out) {
  out = FrontBuffer();
  if (!created_) return false;
  if (tape_) tape_->front_buffer(address);
  // FindNewest(address): any key, a cube included; MarkUsed whatever it is.
  ResolvedTexture* texture = resolved_.find_newest(address);
  if (!texture) return false;
  resolved_.mark_used(texture);
  out.found = true;
  if (texture->cube || !texture->made) return false;
  // The picture that a target drew for it, as it is (given.h).
  const bool given = texture->shown && !texture->mixed && texture->shown->first_view != VK_NULL_HANDLE;
  if (!given && (!settle(*texture) || texture->slice0 == VK_NULL_HANDLE)) return false;
  VkCommandBuffer cmd = outside_pass();
  if (cmd == VK_NULL_HANDLE) return false;
  // The present samples it in pixel and compute passes. Reads after reads in the same layout need nothing; after a
  // write (a resolve's copy, or a read back's transfer) or in another layout, one barrier for every slice, as the
  // registry keeps its use (host_resolve.h, resolved_use).
  constexpr VkImageLayout kLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  constexpr VkPipelineStageFlags kStages =
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  constexpr VkAccessFlags kWrites = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  ResolvedTexture::Use& use = given ? texture->shown->use : texture->use;
  if (use.layout == kLayout && !(use.access & kWrites)) {
    use.stages |= kStages;
    use.access |= VK_ACCESS_SHADER_READ_BIT;
  } else {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = use.access & kWrites;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = use.layout;
    b.newLayout = kLayout;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = (given ? texture->shown->image : texture->image).handle;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
    device_.fn.vkCmdPipelineBarrier(cmd, use.stages, kStages, 0, 0, nullptr, 0, nullptr, 1, &b);
    use = {kLayout, kStages, VK_ACCESS_SHADER_READ_BIT};
  }
  out.view = given ? texture->shown->first_view : texture->slice0;
  out.width = texture->width;
  out.height = texture->height;
  out.format = texture->format;
  out.guest_format = texture->guest_format;
  out.guest_width = texture->guest_width;
  out.guest_height = texture->guest_height;
  return true;
}

// Once a second: whether the card had no room for something of ours. Then what no draw used for two seconds goes at once
// and not after a minute: textures, which are read from the game's memory again when a draw wants them, and resolved
// textures whose memory holds newer data. Gives those two seconds in frames; 0: there is room, or it is not the time to
// ask. With BF_RENDER_BUDGET also when we hold more than the system lets us just now. Windows then moves some of it into
// the PC's memory, and nobody says what; but nothing has shown yet that letting go early helps there.
uint64_t HostSession::squeezed_keep() {
  static const bool on = env_value("BF_RENDER_BUDGET") != nullptr;
  const auto now = std::chrono::steady_clock::now();
  if (now - room_at_ < std::chrono::seconds(1)) return 0;
  const uint64_t frames = stats_.frames - room_frame_;
  room_at_ = now;
  room_frame_ = stats_.frames;
  const uint64_t before = std::exchange(refusals_, allocator_.refusals());
  const bool over = on && device_.known_memory().over();  // what the system said a second ago
  if (on) device_.ask_memory();
  if (refusals_ == before && !over) return 0;
  ++stats_.squeezed_seconds;
  return std::max<uint64_t>(2 * frames, 8);
}

uint64_t HostSession::end_frame(const backend::Queue::Wait* waits, uint32_t wait_count, const VkSemaphore* signals,
                                uint32_t signal_count) {
  if (!created_) return 0;
  // A swap chain's semaphores must be in a submit even when the frame recorded nothing.
  if (wait_count || signal_count) command_buffer();
  const uint64_t point = submit(waits, wait_count, signals, signal_count);
  if (tape_) {
    TapeHeader header;
    header.scale = config_.scale;
    header.scale_y = config_.scale_y;
    header.shadow_scale = shadow_scale();
    header.msaa = config_.msaa;
    std::snprintf(header.set_path, sizeof(header.set_path), "%s", config_.set_path.c_str());
    std::snprintf(header.alpha_to_coverage, sizeof(header.alpha_to_coverage), "%s", config_.alpha_to_coverage.c_str());
    tape_->end_frame(stats_.frames, header, memory_);
  }
  ++stats_.frames;
  step_pipelines();
  if (stats_.frames % 4 == 0) pipelines_.help_late();
  destroy_gone();
  if (device_.pool) device_.pool->tell(stats_.frames);
  const uint64_t done = point ? point : last_point_;
  if (config_.unused_ms && stats_.frames % 600 == 0) {
    const auto now = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(now - unused_at_).count();
    if (unused_at_.time_since_epoch().count() && ms > 0) unused_frames_ = uint64_t(600.0 * config_.unused_ms / ms);
    unused_at_ = now;
  }
  const uint64_t unused = std::max(config_.unused_frames, unused_frames_);
  targets_.end_frame(unused, device_.graphics, done);
  resolved_.end_frame(unused, config_.resolved_keep_bytes, &device_.graphics, done);
  // The bindings keep pointers to their textures while their keys stay the same: after an eviction they are found
  // again. Without this, a binding whose fetch constant stayed the same used its texture after it was destroyed (a
  // crash in the driver at frame 3600 of the first Wake Island run, local/T-0041/d2).
  const uint64_t keep = squeezed_keep();
  if (keep) given_.give_back();
  given_.end_frame(device_.graphics, done);
  if (keep) stats_.squeezed_resolves += resolved_.let_go(keep, UINT64_MAX, &device_.graphics, done).count;
  const uint32_t evicted = textures_.evict(stats_.frames, keep ? std::min(keep, unused) : unused);
  if (keep) stats_.squeezed_textures += evicted;
  if (evicted) bindings_.reset();
  draws_.end_frame();
  geometry_.end_frame();
  primitives_.end_frame();
  // T-0222: host MSAA's counts in the log every 600 frames (the glue's report does not carry them).
  if (targets_.msaa().samples > 1 && stats_.frames % 600 == 0) {
    const Targets::MsaaStats& m = targets_.msaa_stats();
    backend::log(0,
                 "host MSAA %u: frame %llu, twins %llu (not supported %llu), draws into twins %llu, copies down "
                 "%llu up %llu (deltas %llu), images kept before a write %llu",
                 targets_.msaa().samples, (unsigned long long)stats_.frames, (unsigned long long)m.twins,
                 (unsigned long long)m.unsupported, (unsigned long long)stats_.msaa_draws,
                 (unsigned long long)m.downs, (unsigned long long)m.ups, (unsigned long long)m.deltas,
                 (unsigned long long)m.befores);
  }
  // Memory that the card did not get after all: what was written there is written again at its next use.
  geometry_.take_lost([this](uint32_t begin, uint32_t size) { dirty_.announce(begin, size, resources::Source::kOther); });
  // The next frame reads guest memory again at the first use of each range.
  if (config_.frame_coherence) dirty_.announce(0, uint32_t(memory_.size), resources::Source::kOther);
  return point;
}

}  // namespace bf::render::draw

// The textures and samplers of the draws, kept from draw to draw and from frame to frame (docs/r2d/core.md, "What a
// draw looks at"). texture_sets.h says what a draw binds for the fetch constants its shaders read. Here is when that
// must be looked up again, which is seldom: most draws read what the draw before them read, and nearly all of the rest
// what a draw of the frame before read.
//
// - A state for each six words a draw read: the guest texture, the resolved textures at the address, and what the
//   system constants get for them. It has a number, `id`, never used twice. The state gets another id whenever a set
//   made with it could hold something else: its texture or a view of it was made anew, the texture was loaded for the
//   first time (before, the set has the placeholder), another resolved texture is the newest valid one at the address,
//   or the packed words of a depth resolve came to be. The pictures that a depth target draws for a resolved texture
//   (given.h) take turns: a state remembers the ids it had with the last ones, and the sets made with them stay right.
// - A state is looked at again only when something happened that can change it: HostTextures::generation (a texture or
//   a view of one went), ResolvedTextures::generation (a resolve; only for the formats a resolve writes),
//   DirtyRanges::watched_changes (an announcement over bytes a texture was loaded from: it may have to be loaded
//   again) or a new frame (its texture is marked used).
// - A descriptor set for each list of textures and samplers a stage binds (ShaderInfo::set_number) and the ids of its
//   states. stage_objects makes what it holds. It stays for the frames after: a set with a view that was destroyed is
//   never found again, since its state has another id.
//
// States and sets are never freed one by one. Past some thousands all of them go at the end of a frame.
//
// Host C++20 with the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or DiligentCore. Threads: one at a time.
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

#include "../../resources/src/load.h"
#include "../../resources/src/ranges.h"
#include "constants.h"
#include "host_textures.h"
#include "kept_table.h"
#include "resolved_textures.h"
#include "samplers.h"
#include "shader_info.h"
#include "texture_bindings.h"
#include "texture_facts.h"
#include "texture_sets.h"
#include "texture_views.h"

namespace bf::render::draw {

class DrawTextures {
 public:
  struct Parts {
    HostTextures* textures = nullptr;
    TextureBindings* bindings = nullptr;
    TextureViews* views = nullptr;
    ResolvedTextures* resolved = nullptr;  // null: no resolved textures, as the views have none
    Samplers* samplers = nullptr;
    TextureSets* sets = nullptr;
    const resources::DirtyRanges* dirty = nullptr;
    TextureFacts* facts = nullptr;  // null: Set::facts stays 0
  };
  // Forgets everything it kept. The parts must live as long as it is used.
  void create(const Parts& parts);

  // The words of these fetch constants (bit i for constant i) may differ from those the last `look` was given. Every
  // other constant's are the same.
  void words_changed(uint32_t constants) {
    same_words_ &= ~constants;
    fresh_ &= ~constants;
  }
  // The end of a frame: the next `look` marks its textures used again, whatever its frame is. When too much is kept,
  // all of it goes.
  void end_frame();

  // 1. The fetch constants a draw's shaders read as textures and as samplers (ShaderInfo's masks), with the words of
  // all 32, which must stay as they are until the draw's sets are taken. Marks their guest textures used in `frame`.
  void look(uint32_t textures, uint32_t samplers, const uint32_t (&fetch)[32][6], uint64_t frame);
  // 2. What they give the system constants. `changed`: not what the last call gave.
  const TextureConstants& constants(bool scaled, bool& changed);
  // The bias of the samplers' levels of detail, from the next set on. Two of them stand beside each other: the one of
  // the world that an upscaler takes, and 0.
  void set_lod_bias(float bias) { lod_bias_ = bias; }
  // 3. The constants whose guest texture must be loaded before the draw (textures_need_update), and the loads,
  // recorded outside a render pass (update_textures). Returns how many failed.
  uint32_t loads() const { return loads_; }
  // The constants whose resolved texture has its newest slices in several images (ResolvedTexture::mixed): the caller
  // settles those (Given::settle) and looks again before anything else.
  uint32_t mixed() const { return mixed_; }
  uint32_t load(VkCommandBuffer cmd, const resources::PhysicalMemory& memory);

  // 4. A stage's set with what it holds.
  struct Set {
    TextureSets::Given given;
    const VkImageView* views = nullptr;  // binding i, as ShaderInfo::textures
    const ViewKind* kinds = nullptr;
    const VkSampler* samplers = nullptr;
    const TextureViews::Viewed* sampled = nullptr;  // the resolved textures among the views, each once
    // Those and the ones a view reads only once their packed words are written: a frame that draws with the set uses
    // them all.
    ResolvedTexture* const* used = nullptr;
    uint32_t view_count = 0, sampler_count = 0, sampled_count = 0, used_count = 0;
    uint16_t counts[4] = {};  // of the look ups, by ViewKind (TextureViews::count)
    // What the constants say of these textures, for a pixel shader's: a number of TextureFacts. It comes from the words
    // of the states and from the settings, both of which are in the set's key, so it is right as long as the set is.
    uint32_t facts = 0;
    bool small = true;  // and none of them gives a number that is not (IsSmallTexture)
    uint32_t key_count = 0;
    const uint32_t* key = nullptr;
    uint64_t turn = 0;
  };
  enum class Missing : uint8_t { kNone, kObjects, kSet };  // a view or a sampler; the descriptor set
  // The set of a stage (0 vertex, 1 pixel) whose shader is `info`, of the draw looked at last. Null when it cannot be
  // made, with the reason.
  const Set* set(uint32_t stage, const ShaderInfo& info, VkDescriptorSetLayout layout, Missing& missing);
  // What it holds as lists, for whoever changes them (TextureSets::get makes the set of the changed ones).
  static void objects(const Set& set, StageObjects& out);

  struct Stats {
    uint64_t states = 0, refreshed = 0;  // states made, and looked at again
    uint64_t sets = 0, found = 0, kept = 0;  // sets made, found again, and those the stage still had
    uint64_t loads = 0, drops = 0;
  };
  const Stats& stats() const { return stats_; }
  size_t states() const { return states_.count(); }
  size_t sets() const { return sets_.count(); }

  // How much is kept: past it everything goes at the end of the frame.
  uint32_t most_states = 8192, most_sets = 16384;

 private:
  struct State {
    uint32_t words[6] = {};
    uint32_t id = 0;  // 0: not looked up yet
    uint16_t swizzle = 0;
    uint8_t signs = 0;
    bool resolvable = false;  // a fetch in a format a resolve writes
    bool scaled = false;      // it reads a resolved texture (TextureConstants::resolution_scaled)
    bool covered = false;     // the guest texture's place is taken by a resolved one: it is not loaded
    bool loaded = false, packed = false;
    bool mixed = false;    // ResolvedTexture::mixed
    uint64_t checked = 0;  // the watched_changes its guest texture had nothing to load at; 0: never
    uint64_t textures_at = 0, resolved_at = 0;  // the generations it was looked up at
    uint64_t turn = 0;                          // the frame it was marked used in (turn_)
    HostTexture* guest = nullptr;
    uint64_t guest_serial = 0, flat_serial = 0, cube_serial = 0;  // flat: of what the texture shows
    // What it was with the last pictures of the resolved texture, all else being the same.
    struct Shown {
      uint64_t serial = 0;
      uint32_t id = 0;
      uint16_t swizzle = 0;
      uint8_t signs = 0;
      bool scaled = false, covered = false;
    } shown[4];
    uint32_t shown_next = 0;
  };
  // Memory given out piece by piece and taken back all at once.
  class Arena {
   public:
    template <typename T>
    T* take(size_t count) {
      const size_t bytes = (count * sizeof(T) + 7) & ~size_t(7);
      if (chunks_.empty() || used_ + bytes > kChunk) {
        chunks_.push_back(std::make_unique<uint64_t[]>((bytes > kChunk ? bytes : kChunk) / 8));
        used_ = 0;
      }
      T* const out = reinterpret_cast<T*>(reinterpret_cast<uint8_t*>(chunks_.back().get()) + used_);
      used_ += bytes;
      return out;
    }
    void clear() {
      chunks_.clear();
      used_ = 0;
    }

   private:
    static constexpr size_t kChunk = 128u << 10;
    std::vector<std::unique_ptr<uint64_t[]>> chunks_;
    size_t used_ = 0;
  };

  State& state(const uint32_t (&words)[6]);
  void refresh(State& s, uint32_t constant);
  // Brings the state of a constant whose words are known up to date, and notes what differs for whoever reads it.
  void check(uint32_t constant);
  const Set* make(const ShaderInfo& info, VkDescriptorSetLayout layout, const uint32_t* key, uint32_t count,
                  uint64_t hash, Missing& missing);
  uint32_t facts_of(uint32_t textures) const;
  void drop();

  Parts p_;
  KeptTable<State> states_;
  KeptTable<Set> sets_;
  Arena arena_;
  uint32_t ids_ = 0;

  // The draw looked at last: for each constant its state, while the bit of same_words_ stands; fresh_: nothing
  // happened since that could change the state, and it has nothing to load.
  State* slots_[32] = {};
  uint32_t slot_ids_[32] = {};  // the ids the masks below know
  uint32_t same_words_ = 0, fresh_ = 0;
  uint32_t textures_ = 0, needed_ = 0, loads_ = 0, mixed_ = 0;
  const uint32_t (*fetch_)[6] = nullptr;
  uint64_t frame_ = 0;
  bool frame_known_ = false;
  uint64_t turn_ = 0;
  uint64_t textures_at_ = 0, resolved_at_ = 0, watched_at_ = 0;

  TextureConstants constants_{};
  uint32_t constants_stale_ = ~uint32_t(0), scaled_slots_ = 0;
  bool scaled_ = false;  // as the last call of constants said
  float lod_bias_ = 0.0f;
  struct Stage {
    const Set* set = nullptr;  // null: look it up
    uint32_t number = 0, settings = 0;
    uint32_t stale = 0;  // the constants whose id changed since
  } stages_[2];
  StageObjects objects_;
  Stats stats_;
};

}  // namespace bf::render::draw

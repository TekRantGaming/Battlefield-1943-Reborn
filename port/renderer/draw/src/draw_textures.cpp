// The textures and samplers of the draws, kept (draw_textures.h).
#include "draw_textures.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <new>

namespace bf::render::draw {

namespace {

uint64_t hash_words(const uint32_t (&words)[6]) {
  uint64_t w[3];
  std::memcpy(w, words, sizeof(w));
  return hash_mix(hash_mix(w[0] ^ kHashMix[0], w[1] ^ kHashMix[1]) ^ w[2], kHashMix[2]) | 1;
}

}  // namespace

void DrawTextures::create(const Parts& parts) {
  p_ = parts;
  states_.clear();
  sets_.clear();
  arena_.clear();
  std::memset(slots_, 0, sizeof(slots_));
  std::memset(slot_ids_, 0, sizeof(slot_ids_));
  same_words_ = fresh_ = textures_ = needed_ = loads_ = mixed_ = 0;
  fetch_ = nullptr;
  frame_known_ = false;
  textures_at_ = resolved_at_ = watched_at_ = 0;
  constants_ = TextureConstants();
  constants_stale_ = ~uint32_t(0);
  scaled_slots_ = 0;
  stages_[0] = stages_[1] = Stage();
  stats_ = Stats();
}

void DrawTextures::drop() {
  p_.sets->drop_kept();
  states_.clear();
  sets_.clear();
  arena_.clear();
  std::memset(slots_, 0, sizeof(slots_));
  std::memset(slot_ids_, 0, sizeof(slot_ids_));
  same_words_ = fresh_ = 0;
  stages_[0] = stages_[1] = Stage();
  ++stats_.drops;
}

void DrawTextures::end_frame() {
  frame_known_ = false;
  // The ids end after some thousand million: long before, all begins again.
  if (states_.count() > most_states || sets_.count() > most_sets || ids_ > 0xF0000000u) {
    drop();
    ids_ = 0;
  }
}

DrawTextures::State& DrawTextures::state(const uint32_t (&words)[6]) {
  const uint64_t hash = hash_words(words);
  State* found = states_.find(hash, [&](const State& s) { return !std::memcmp(s.words, words, sizeof(s.words)); });
  if (found) return *found;
  State* const s = new (arena_.take<State>(1)) State();
  std::memcpy(s->words, words, sizeof(s->words));
  const FetchLookup f = fetch_lookup(words);
  s->resolvable = p_.resolved && f.type == 2 && resolvable_format(f.format);  // texture_views.cpp, may_read_resolve
  states_.add(hash, s);
  ++stats_.states;
  return *s;
}

void DrawTextures::refresh(State& s, uint32_t constant) {
  ++stats_.refreshed;
  bool other = !s.id, pictured = false;  // pictured: the resolved texture shows another image, and nothing else changed
  if (other || s.textures_at != textures_at_) {
    s.textures_at = textures_at_;
    s.checked = 0;  // it may be another texture, or a reload was asked for
    p_.bindings->request(constant, s.words);
    const FetchBinding* binding = p_.bindings->valid(constant);
    s.guest = binding ? binding->texture : nullptr;
  }
  const uint64_t serial = s.guest ? s.guest->serial : 0;
  const bool loaded = s.guest && s.guest->loaded;
  if (serial != s.guest_serial || loaded != s.loaded) {
    s.guest_serial = serial;
    s.loaded = loaded;
    other = true;
  }
  if (s.resolvable && s.resolved_at != resolved_at_) {
    s.resolved_at = resolved_at_;
    ResolvedTexture *flat = nullptr, *cube = nullptr;
    p_.resolved->find_newest(fetch_lookup(s.words).address, flat, cube);
    const uint64_t flat_serial = flat ? as_read(*flat, s.words).view_serial() : 0, cube_serial = cube ? cube->serial : 0;
    const bool packed = flat && flat->packed_written && flat->packed_made;
    s.mixed = flat && flat->mixed;
    if (cube_serial != s.cube_serial || packed != s.packed) {
      s.cube_serial = cube_serial;
      s.packed = packed;
      s.checked = 0;  // the guest texture may lie open now
      other = true;
    }
    if (flat_serial != s.flat_serial) {
      s.flat_serial = flat_serial;
      s.checked = 0;
      pictured = true;
    }
  }
  if (!other && !pictured) return;
  if (other) {
    for (State::Shown& known : s.shown) known = State::Shown();
  } else {
    for (const State::Shown& known : s.shown) {
      if (!known.id || known.serial != s.flat_serial) continue;
      s.id = known.id;
      s.swizzle = known.swizzle;
      s.signs = known.signs;
      s.scaled = known.scaled;
      s.covered = known.covered;
      return;
    }
  }
  s.id = ++ids_;
  uint32_t swizzle = 0;
  p_.views->host_swizzle(constant, s.words, swizzle, s.signs);
  s.swizzle = uint16_t(swizzle);
  s.scaled = p_.views->is_resolved(s.words);
  s.covered = s.guest && p_.views->takes_resolve(s.words, s.guest->desc.dimension);
  s.shown[s.shown_next++ % 4] = {s.flat_serial, s.id, s.swizzle, s.signs, s.scaled, s.covered};
}

void DrawTextures::check(uint32_t constant) {
  const uint32_t bit = uint32_t(1) << constant;
  State& s = *slots_[constant];
  if (!s.id || s.textures_at != textures_at_ || (s.resolvable && s.resolved_at != resolved_at_)) refresh(s, constant);
  if (slot_ids_[constant] != s.id) {
    slot_ids_[constant] = s.id;
    constants_stale_ |= bit;
    stages_[0].stale |= bit;
    stages_[1].stale |= bit;
  }
  if (s.turn != turn_) {
    s.turn = turn_;
    if (s.guest) HostTextures::use(*s.guest, frame_);
  }
  if (!(textures_ & bit)) return;  // a sampler alone: whether there is something to load was not asked
  if (s.mixed) {
    mixed_ |= bit;
    return;
  }
  if (s.checked != watched_at_) {
    if (s.guest && !s.covered && HostTextures::needs_update(*s.guest, *p_.dirty)) {
      loads_ |= bit;
      return;
    }
    s.checked = watched_at_;
  }
  fresh_ |= bit;
}

void DrawTextures::look(uint32_t textures, uint32_t samplers, const uint32_t (&fetch)[32][6], uint64_t frame) {
  if (!frame_known_ || frame != frame_) {
    frame_ = frame;
    frame_known_ = true;
    ++turn_;
    fresh_ = 0;
    stages_[0].set = stages_[1].set = nullptr;
  }
  if (p_.resolved) p_.resolved->apply_invalidations();
  const uint64_t textures_at = p_.textures->generation();
  const uint64_t resolved_at = p_.resolved ? p_.resolved->generation() : 0;
  const uint64_t watched_at = p_.dirty->watched_changes();
  if (textures_at != textures_at_ || resolved_at != resolved_at_ || watched_at != watched_at_) {
    textures_at_ = textures_at;
    resolved_at_ = resolved_at;
    watched_at_ = watched_at;
    fresh_ = 0;
  }
  fetch_ = fetch;
  textures_ = textures;
  needed_ = textures | samplers;
  loads_ = mixed_ = 0;
  for (uint32_t left = needed_ & ~fresh_; left; left &= left - 1) {
    const uint32_t constant = uint32_t(std::countr_zero(left));
    if (!((same_words_ >> constant) & 1)) {
      slots_[constant] = &state(fetch[constant]);
      same_words_ |= uint32_t(1) << constant;
    }
    check(constant);
  }
}

const TextureConstants& DrawTextures::constants(bool scaled, bool& changed) {
  scaled_ = scaled;
  changed = constants_.used != textures_;
  constants_.used = textures_;
  const uint32_t stale = constants_stale_ & textures_;
  if (stale) {
    changed = true;
    constants_stale_ &= ~stale;
    for (uint32_t left = stale; left; left &= left - 1) {
      const uint32_t constant = uint32_t(std::countr_zero(left));
      const State& s = *slots_[constant];
      constants_.swizzle[constant] = s.swizzle;
      constants_.signs[constant] = s.signs;
      scaled_slots_ = (scaled_slots_ & ~(uint32_t(1) << constant)) | uint32_t(s.scaled) << constant;
    }
  }
  const uint32_t resolution_scaled = scaled ? scaled_slots_ & textures_ : 0;
  changed |= constants_.resolution_scaled != resolution_scaled;
  constants_.resolution_scaled = resolution_scaled;
  return constants_;
}

uint32_t DrawTextures::load(VkCommandBuffer cmd, const resources::PhysicalMemory& memory) {
  uint32_t failed = 0;
  for (uint32_t left = loads_; left; left &= left - 1) {
    HostTexture& t = *slots_[std::countr_zero(left)]->guest;
    // Two constants may name one texture.
    if (!HostTextures::needs_update(t, *p_.dirty)) continue;
    ++stats_.loads;
    if (!p_.textures->update(cmd, t, *p_.dirty, memory)) ++failed;
  }
  // What was loaded is no placeholder any more, and a load hook may have given a texture another view. A texture a
  // hook asked again for is loaded at the next draw that reads it.
  textures_at_ = p_.textures->generation();
  fresh_ = 0;
  const uint32_t loaded = loads_;
  loads_ = 0;
  for (uint32_t left = needed_; left; left &= left - 1) {
    const uint32_t constant = uint32_t(std::countr_zero(left));
    if ((loaded >> constant) & 1) slots_[constant]->textures_at = 0;  // so that it is looked at again
    check(constant);
  }
  loads_ = 0;
  return failed;
}

const DrawTextures::Set* DrawTextures::set(uint32_t stage, const ShaderInfo& info, VkDescriptorSetLayout layout,
                                           Missing& missing) {
  missing = Missing::kNone;
  Stage& kept = stages_[stage];
  const uint32_t mask = info.texture_mask | info.sampler_mask;
  const uint32_t settings = uint32_t(p_.samplers->anisotropic_override + 1) | uint32_t(scaled_) << 8 |
                            uint32_t(uint16_t(int16_t(lod_bias_ * 256.0f))) << 16;
  if (kept.set && kept.number == info.set_number && kept.settings == settings && !(kept.stale & mask)) {
    ++stats_.kept;
    p_.views->count(kept.set->counts);
    return kept.set;
  }
  uint32_t key[2 + 32];
  uint32_t count = 0;
  key[count++] = info.set_number;
  key[count++] = settings;
  for (uint32_t left = mask; left; left &= left - 1) key[count++] = slot_ids_[std::countr_zero(left)];
  const uint64_t hash = hash_key(key, count);
  const Set* found = sets_.find(hash, [&](const Set& s) {
    return s.key_count == count && !std::memcmp(s.key, key, sizeof(uint32_t) * count);
  });
  if (found) {
    ++stats_.found;
    p_.views->count(found->counts);
  } else {
    found = make(info, layout, key, count, hash, missing);
    if (!found) return nullptr;
  }
  if (found->turn != turn_) {
    const_cast<Set*>(found)->turn = turn_;
    for (uint32_t i = 0; i < found->used_count; ++i) p_.resolved->mark_used(found->used[i]);
  }
  kept.set = found;
  kept.number = info.set_number;
  kept.settings = settings;
  kept.stale = 0;
  return found;
}

const DrawTextures::Set* DrawTextures::make(const ShaderInfo& info, VkDescriptorSetLayout layout, const uint32_t* key,
                                            uint32_t count, uint64_t hash, Missing& missing) {
  const uint32_t(&fetch)[32][6] = *reinterpret_cast<const uint32_t(*)[32][6]>(fetch_);
  p_.views->forget_viewed();
  const TextureViews::Stats before = p_.views->stats();
  const uint32_t packed = packed_sampler_mask(*p_.views, info, fetch);
  const bool complete = stage_objects(info, *p_.views, *p_.samplers, fetch, lod_bias_, packed, frame_, objects_);
  if (!complete) {
    p_.views->forget_viewed();
    missing = Missing::kObjects;
    return nullptr;
  }
  const TextureSets::Given given = p_.sets->make_kept(layout, objects_);
  if (!given.set) {
    p_.views->forget_viewed();
    missing = Missing::kSet;
    return nullptr;
  }
  const std::vector<TextureViews::Viewed>& viewed = p_.views->viewed();
  ResolvedTexture* used[32];
  uint32_t used_count = 0;
  for (const TextureBinding& t : info.textures) {
    ResolvedTexture* const source = p_.views->source(fetch[t.fetch_constant], view_dimension(t.dimension));
    if (source && std::find(used, used + used_count, source) == used + used_count && used_count < 32) {
      used[used_count++] = source;
    }
  }
  Set* const s = new (arena_.take<Set>(1)) Set();
  s->given = given;
  s->view_count = uint32_t(objects_.views.size());
  s->sampler_count = uint32_t(objects_.samplers.size());
  s->sampled_count = uint32_t(viewed.size());
  s->key_count = count;
  auto keep = [&](const auto* from, uint32_t n) {
    using T = std::remove_cv_t<std::remove_pointer_t<decltype(from)>>;
    T* const to = arena_.take<T>(n);
    if (n) std::memcpy(static_cast<void*>(to), from, n * sizeof(T));
    return static_cast<const T*>(to);
  };
  s->views = keep(objects_.views.data(), s->view_count);
  s->kinds = keep(objects_.kinds.data(), s->view_count);
  s->samplers = keep(objects_.samplers.data(), s->sampler_count);
  s->sampled = keep(viewed.data(), s->sampled_count);
  s->used_count = used_count;
  s->used = keep(used, used_count);
  s->key = keep(key, count);
  // As the look ups counted them: a texture that could not be loaded is a guest one there, though its set has the
  // placeholder.
  const TextureViews::Stats& after = p_.views->stats();
  s->counts[uint32_t(ViewKind::kResolved)] = uint16_t(after.resolved - before.resolved);
  s->counts[uint32_t(ViewKind::kGuest)] = uint16_t(after.guest - before.guest);
  s->counts[uint32_t(ViewKind::kPlaceholder)] = uint16_t(after.placeholders - before.placeholders);
  s->counts[uint32_t(ViewKind::kOtherDimension)] = uint16_t(after.other_dimension - before.other_dimension);
  p_.views->forget_viewed();
  if (p_.facts && info.stage == ShaderStage::kPixel) {
    s->facts = facts_of(info.texture_mask);
    for (uint32_t left = info.texture_mask; left; left &= left - 1) {
      const State& one = *slots_[std::countr_zero(left)];
      s->small &= bf_shaders::IsSmallTexture(one.words[1], one.words[3]);
    }
  }
  sets_.add(hash, s);
  ++stats_.sets;
  return s;
}

uint32_t DrawTextures::facts_of(uint32_t textures) const {
  bf_shaders::TextureFact facts[32];
  uint32_t count = 0;
  for (uint32_t left = textures; left; left &= left - 1) {
    const State& s = *slots_[std::countr_zero(left)];
    facts[count++] = bf_shaders::MakeTextureFact(s.swizzle, s.signs, s.words[3], p_.samplers->sent_word_4(s.words[4]),
                                                 scaled_ && s.scaled);
  }
  return p_.facts->number(textures, facts);
}

void DrawTextures::objects(const Set& set, StageObjects& out) {
  out.views.assign(set.views, set.views + set.view_count);
  out.samplers.assign(set.samplers, set.samplers + set.sampler_count);
  out.kinds.assign(set.kinds, set.kinds + set.view_count);
}

}  // namespace bf::render::draw

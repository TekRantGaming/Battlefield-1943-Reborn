// What is known of the textures of a set, by numbers: the facts of ../../shaders/matched.h, one for each texture that a
// pixel shader samples. A draw compares a number and not a list, and there are few lists: a list says how textures are
// read and not which they are.
//
// Standard C++20. Threads: `number` belongs to one thread at a time. What `list` gives never changes or moves, so any
// thread may read it.
#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include "../../shaders/matched.h"

namespace bf::render::draw {

class TextureFacts {
 public:
  struct List {
    uint32_t textures = 0;                       // the fetch constants, bit i for constant i
    std::vector<bf_shaders::TextureFact> facts;  // of each, in the order of the bits
  };
  // The number of a list: never 0, and the same list has the same one as long as this lives. 0 for no textures.
  uint32_t number(uint32_t textures, const bf_shaders::TextureFact* facts) {
    if (!textures) return 0;
    const size_t count = size_t(std::popcount(textures));
    uint64_t hash = textures * 0x9E3779B97F4A7C15ull;
    for (size_t i = 0; i < count; ++i) hash = (hash ^ facts[i] ^ hash >> 29) * 0xFF51AFD7ED558CCDull;
    std::vector<uint32_t>& same = numbers_[hash];
    for (const uint32_t n : same) {
      const List& known = *lists_[n - 1];
      if (known.textures == textures && std::equal(known.facts.begin(), known.facts.end(), facts)) return n;
    }
    lists_.push_back(std::make_unique<List>(List{textures, {facts, facts + count}}));
    same.push_back(uint32_t(lists_.size()));
    return same.back();
  }
  // What a number stands for. Null for 0.
  const List* list(uint32_t number) const { return number ? lists_[number - 1].get() : nullptr; }
  size_t count() const { return lists_.size(); }
  void clear() {
    lists_.clear();
    numbers_.clear();
  }

 private:
  std::vector<std::unique_ptr<List>> lists_;
  std::unordered_map<uint64_t, std::vector<uint32_t>> numbers_;  // by a hash of the list
};

}  // namespace bf::render::draw

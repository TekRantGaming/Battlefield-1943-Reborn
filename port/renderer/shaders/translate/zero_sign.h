// Where a program can tell +0 from -0.
//
// On the console 0 times anything is +0. A card whose own multiply has that rule, as every one of AMD does, takes it
// for a product only when the module says that the sign of that product's zero does not matter (translator.h,
// native_zero_products). This finds the products for which that is true: those whose zero reaches nothing that tells
// the two apart. Only a division by it does, and a root or a square root's inverse. A comparison, a multiply, an address
// and a fetch do not.
//
// The program is walked backwards from everything that can tell, over its jumps and loops until nothing changes. What it
// does not know it takes for something that tells. Standard C++20 only.
#pragma once

#include <cstdint>
#include <vector>

#include "analyze.h"

namespace bf_shaders::translate {

class ZeroSigns {
 public:
  explicit ZeroSigns(const Program& program);

  // For the instruction at this place of the program: a bit for each component of the vector operation's result, and
  // kScalar for the scalar operation's, whose zero's sign something may tell.
  static constexpr uint8_t kScalar = 1 << 4;
  uint8_t told(uint32_t place) const { return place < told_.size() ? told_[place] : 0xFF; }

  // The sign of which zeros that come into the program may be told: 4 bits for each register it finds filled at its start.
  // A vertex shader does not know who reads what it gives, so a pixel shader makes +0 of those (pixel.cpp). Between three
  // corners that are 0 a card gives +0 too, whichever signs they have: it adds the first corner's to a slope of +0.
  const std::vector<uint8_t>& inputs() const { return inputs_; }

 private:
  static constexpr uint32_t kRegisters = 64;
  struct State {
    uint8_t registers[kRegisters] = {};
    bool previous = false;  // the previous scalar
    bool operator==(const State&) const = default;
  };
  struct Instruction {
    uint32_t place = 0;
    bool fetch = false, conditional = false;
  };

  void go_back(const Instruction& i, const Program& program, State& state);
  void alu(const Instruction& i, const Program& program, State& state);
  void fetch(const Instruction& i, const Program& program, State& state);

  std::vector<uint8_t> told_, inputs_;
};

}  // namespace bf_shaders::translate

// Which numbers of a program are certainly finite, when its constants and its textures' numbers are small.
//
// On the console 0 times infinity or NaN is 0, and every product of a translation is tested for that (alu.cpp). A product
// of two finite numbers needs no test. The program is walked forwards from what a draw's constants and textures can be,
// over its jumps and loops until nothing changes. What it does not know may be anything, as what comes from the vertex
// shader. So it proves nothing by itself: a draw has to see that its constants and textures are so (../matched.h).
// Standard C++20 only.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "analyze.h"
#include "microcode.h"

namespace bf_shaders::translate {

class FiniteNumbers {
 public:
  explicit FiniteNumbers(const Program& program);

  // The factors of the vector operation's products, of the instruction at this place: a bit for each component of an
  // operand, as the operation takes it, that is finite.
  uint8_t vector(uint32_t place, uint32_t operand) const { return places_[place].vector[operand]; }
  // Of the scalar operation's product: bit 0 for the first factor, 1 for the second.
  uint8_t scalar(uint32_t place) const { return places_[place].scalar; }
  // What it took to be small: a bit for each component of a constant, by the constant's number. A constant's other
  // components may be anything. The game leaves what it does not need as it finds it.
  const std::array<uint8_t, 256>& reads() const { return reads_; }

 private:
  static constexpr uint32_t kRegisters = 64;
  // A number is at most 2 to this, or kAny: maybe infinite, or not a number.
  using Size = int16_t;
  static constexpr Size kAny = 1000, kOne = 0;
  struct State {
    Size registers[kRegisters][4];
    Size previous = kAny;  // the previous scalar
    bool reached = false;
    State();
  };
  struct Place {
    uint8_t vector[2] = {}, scalar = 0;
  };
  static Size held(int size);
  static Size product(Size a, Size b);
  static Size sum(Size a, Size b);

  void alu(uint32_t place, const Program& program, bool conditional, State& state);
  void fetch(uint32_t place, const Program& program, bool conditional, State& state);
  static void store(State& state, bool conditional, Address address, uint32_t index, uint32_t component, Size value);

  std::vector<Place> places_;
  std::array<uint8_t, 256> reads_ = {};
};

}  // namespace bf_shaders::translate

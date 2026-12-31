// SDK 0.12's mix functions for the mix tests (sdk12_reference.cpp).
#pragma once

#include <cstddef>

namespace sdk12 {

bool available();

class Guard {
public:
    Guard();
    ~Guard();
    Guard(const Guard &) = delete;
    Guard &operator=(const Guard &) = delete;
    void apply(float *frame, double peak_limit);

private:
    [[maybe_unused]] void *impl_;
};

void ramp_gain(float *planar, std::size_t count, float from, float to);
void fold_mono(float *planar, std::size_t count);
// weights: centre, surround, lfe, scale; null: the defaults.
void mix_stereo(float *output, const float *planar, std::size_t count, const float *weights, float gain);
// weights: centre, surround, lfe; null: the defaults.
void mix_surround(float *output, const float *planar, std::size_t count, const float *weights, float gain);

}  // namespace sdk12

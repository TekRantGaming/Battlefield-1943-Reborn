// PNG pictures to RGBA.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rex::ui
{
std::vector<std::uint8_t> DecodeImageRGBA(const std::uint8_t *data, std::size_t size, int &width, int &height);
}

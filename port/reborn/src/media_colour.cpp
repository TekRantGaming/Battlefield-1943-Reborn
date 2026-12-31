// A film's picture to RGB (bf/reborn/media/decoders.h).
#include "bf/reborn/media/decoders.h"

#include <algorithm>

namespace bf::reborn::media
{

void to_rgba(const RawPicture &p, std::uint8_t *out)
{
    // The limited range (16 to 235), in 1/8192. The rows go two by two: they share their colour.
    const bool wide = p.height >= 720;
    const int kY = 9539, kRv = wide ? 14688 : 13075, kGu = wide ? 1747 : 3209, kGv = wide ? 4366 : 6660, kBu = wide ? 17307 : 16525;
    std::vector<int> r_of(std::size_t(p.width)), g_of(std::size_t(p.width)), b_of(std::size_t(p.width));
    for (int line = 0; line < p.height; ++line)
    {
        const std::uint8_t *const y = p.y + std::ptrdiff_t(line) * p.y_step;
        if (line % 2 == 0)
        {
            const std::uint8_t *const u = p.u + std::ptrdiff_t(line / 2) * p.uv_step, *const v = p.v + std::ptrdiff_t(line / 2) * p.uv_step;
            for (int x = 0; x < p.width; ++x)
            {
                const int cu = u[x / 2 * p.uv_skip] - 128, cv = v[x / 2 * p.uv_skip] - 128;
                r_of[std::size_t(x)] = kRv * cv + 4096, g_of[std::size_t(x)] = -kGu * cu - kGv * cv + 4096, b_of[std::size_t(x)] = kBu * cu + 4096;
            }
        }
        std::uint8_t *to = out + std::ptrdiff_t(line) * p.width * 4;
        const int *const r = r_of.data(), *const g = g_of.data(), *const b = b_of.data();
        for (int x = 0; x < p.width; ++x)
        {
            const int light = (y[x] - 16) * kY;
            to[x * 4] = std::uint8_t(std::clamp((light + r[x]) >> 13, 0, 255));
            to[x * 4 + 1] = std::uint8_t(std::clamp((light + g[x]) >> 13, 0, 255));
            to[x * 4 + 2] = std::uint8_t(std::clamp((light + b[x]) >> 13, 0, 255));
            to[x * 4 + 3] = 255;
        }
    }
}

} // namespace bf::reborn::media

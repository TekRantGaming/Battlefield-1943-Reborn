// The renderer's choice. No library is loaded.

#include <bf/reborn/graphics.h>
#include <bf/reborn/log_sink.h>
#include <bf/reborn/settings.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

REXCVAR_DECLARE(double, bf_brightness); // shared_settings.cpp
REXCVAR_DECLARE(double, bf_gamma);

namespace
{
std::atomic<rex::system::IGraphicsSystem *> g_running{nullptr}; // never let go: Reborn's code keeps the pointer

// The player's picture adjustment (Settings > Display > Picture), as Reborn 0.4.8.7 applies it to the ramp:
// out = pow(clamp((x - lo) / (1 - lo), 0, 1), 1 / g), lo = -b * 0.2. Brightness moves the black level, gamma the
// middle tones; white stays white.
float picture_curve(float x, float brightness, float gamma)
{
    const float lo = -brightness * 0.2f;
    float y = std::clamp((x - lo) / (1.0f - lo), 0.0f, 1.0f);
    if (gamma != 1.0f)
        y = std::pow(y, 1.0f / gamma);
    return y;
}
} // namespace

bool rex::system::IGraphicsSystem::GetGammaRamp(GammaRamp &ramp)
{
    if (!calls_.gamma_ramp)
        return false;
    calls_.gamma_ramp(ramp);
    const float b = static_cast<float>(std::clamp(REXCVAR_GET(bf_brightness), -50.0, 50.0) / 50.0);
    const float g = static_cast<float>(std::clamp(REXCVAR_GET(bf_gamma), 0.5, 1.5));
    // The version changes with the settings too, so the renderer takes the ramp again.
    static std::mutex mutex;
    static float last_b = 0.0f;
    static float last_g = 1.0f;
    static std::uint64_t settings_version = 0;
    {
        std::lock_guard lock(mutex);
        if (b != last_b || g != last_g)
        {
            last_b = b;
            last_g = g;
            ++settings_version;
        }
        ramp.version += settings_version << 32;
    }
    if (std::fabs(b) < 0.001f && std::fabs(g - 1.0f) < 0.001f)
        return true;
    for (std::uint32_t i = 0; i < 256; ++i)
    {
        // DC_LUT_30_COLOR: blue in bits 0 to 9, green in 10 to 19, red in 20 to 29.
        const std::uint32_t c = ramp.table[i];
        std::uint32_t out = c & ~0x3FFFFFFFu;
        for (const std::uint32_t shift : {0u, 10u, 20u})
        {
            const std::uint32_t v = (c >> shift) & 0x3FF;
            const long level = std::lround(picture_curve(static_cast<float>(v) / 1023.0f, b, g) * 1023.0f);
            out |= (static_cast<std::uint32_t>(level) & 0x3FF) << shift;
        }
        ramp.table[i] = out;
    }
    for (std::uint32_t i = 0; i < 128; ++i)
    {
        for (std::uint32_t j = 0; j < 3; ++j)
        {
            // DC_LUT_PWL_DATA: the base in bits 0 to 15, the step in 16 to 31; bits 0 to 5 of both are always zero.
            const std::uint32_t s = ramp.pwl[i][j];
            const std::uint32_t base = s & 0xFFFF;
            const std::uint32_t delta = s >> 16;
            const float v0 = static_cast<float>(base) / 65535.0f;
            const float v1 = std::min(1.0f, static_cast<float>(base + delta) / 65535.0f);
            const std::uint32_t b0 =
                static_cast<std::uint32_t>(std::lround(picture_curve(v0, b, g) * 65535.0f)) & 0xFFC0;
            const std::uint32_t b1 =
                static_cast<std::uint32_t>(std::lround(picture_curve(v1, b, g) * 65535.0f)) & 0xFFC0;
            ramp.pwl[i][j] = b0 | ((b1 > b0 ? (b1 - b0) & 0xFFC0 : 0) << 16);
        }
    }
    return true;
}

rex::system::IGraphicsSystem *rex::system::bfnative_graphics() { return g_running.load(std::memory_order_acquire); }

void bf::reborn::set_render_calls(const RenderCalls &calls)
{
    auto running = std::make_unique<rex::system::IGraphicsSystem>("bfnative", "vulkan", calls);
    rex::system::IGraphicsSystem *none = nullptr;
    if (g_running.compare_exchange_strong(none, running.get()))
        running.release();
}

std::unique_ptr<rex::system::IGraphicsSystem> rex::system::LoadGpuPlugin(std::string_view name,
                                                                         std::string_view backend)
{
    // bfnative is the name Reborn and the players' settings give the Vulkan renderer.
    if (!name.empty() && name != "bfnative")
    {
        bf::reborn::log_line(bf::reborn::LogLevel::error, "core",
                             "this program has no renderer '" + std::string(name) + "', only bfnative");
        return nullptr;
    }
    return std::make_unique<IGraphicsSystem>("bfnative", std::string(backend.empty() ? "vulkan" : backend));
}

// The GPU as Reborn's code names it. No plugin is loaded: the one renderer is ours, and the choice is a value.
//
// One class for both of Reborn's views of it: the app's choice of a renderer (a name and a backend), and the renderer
// that runs (bfnative_graphics, whose name is the SDK's), which our present asks for the game's gamma ramp. The answer
// is our render layer's (set_render_calls). On the app's choice the call answers false.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace rex::system
{

// The guest's display gamma ramp (DC_LUT_30_COLOR and DC_LUT_PWL_DATA) as the guest wrote it.
struct GammaRamp
{
    std::uint32_t table[256];
    std::uint32_t pwl[128][3];
    std::uint64_t version; // changes whenever the guest writes either
};

} // namespace rex::system

namespace bf::reborn
{

// What our render layer answers. Every call is safe from any thread.
struct RenderCalls
{
    void (*gamma_ramp)(rex::system::GammaRamp &ramp) = nullptr;
};

// Our render layer calls it once, before the game's code runs. rex::system::bfnative_graphics() is null until then.
void set_render_calls(const RenderCalls &calls);

} // namespace bf::reborn

namespace rex::system
{

class IGraphicsSystem
{
public:
    IGraphicsSystem(std::string name, std::string backend, const bf::reborn::RenderCalls &calls = {})
        : name_(std::move(name)), backend_(std::move(backend)), calls_(calls)
    {
    }

    const std::string &name() const { return name_; }
    const std::string &backend() const { return backend_; }
    // False for the dedicated server's null backend.
    bool draws() const { return backend_ != "null"; }

    // The guest's ramp with the player's picture settings (bf_brightness, bf_gamma) applied. graphics.cpp.
    bool GetGammaRamp(GammaRamp &ramp);

private:
    std::string name_;
    std::string backend_;
    bf::reborn::RenderCalls calls_;
};

// The renderer that runs, for Reborn's code, which keeps the pointer. Null before set_render_calls.
IGraphicsSystem *bfnative_graphics();

// The renderer's choice as a value. Null, with a line in the log, for a renderer this program does not have.
std::unique_ptr<IGraphicsSystem> LoadGpuPlugin(std::string_view name, std::string_view backend = {});

} // namespace rex::system

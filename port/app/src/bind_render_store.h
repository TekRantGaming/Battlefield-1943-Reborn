// Where the graphics card's driver keeps what it compiled (bind_render_store.cpp).
#pragma once

#include <filesystem>

namespace bf::app::render
{

// Once, before the first Vulkan instance of the process: NVIDIA's driver keeps its compiled shaders in
// <cache_root>/driver from now on.
void own_driver_store(const std::filesystem::path &cache_root);

} // namespace bf::app::render

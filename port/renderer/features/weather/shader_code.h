// The shader programs and the pictures of the sky, the weather and the night, by name (docs/r2d/sky.md). shaders.py
// makes the files that hold them, in the build folder.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gfx/gfx.h"

namespace bf::render::weather {

struct ShaderCode {
  const char* name;
  gfx::SHADER_TYPE type;
  const uint32_t* words;
  size_t bytes;
};

std::span<const ShaderCode> weather_shaders();
std::span<const ShaderCode> extra_shaders();  // (the tests')

// WeatherSphere's pictures (its data folder): the puddles, the particles, the snow and the lens (CC0, PNG files), and
// the night sky (in the public domain, NASA's Moon as a JPEG file and the Yale Bright Star Catalogue as numbers).
struct PictureFile {
  const char* name;
  const uint8_t* file;
  size_t bytes;
};
std::span<const PictureFile> weather_pictures();

// A file put into the program as it is. `made` changes with the file, so the C++ file is compiled again.
#if defined(_WIN32)
#define BF_INCBIN_SECTION ".section .rdata,\"dr\"\n"
#else
#define BF_INCBIN_SECTION ".section .rodata,\"a\"\n"
#endif
#define BF_INCBIN(symbol, path, made)                                                                       \
  __asm__(BF_INCBIN_SECTION ".balign 16\n.globl " #symbol "\n" #symbol ":\n.incbin \"" path "\" # " made "\n" \
          ".balign 4\n.text\n");

}  // namespace bf::render::weather

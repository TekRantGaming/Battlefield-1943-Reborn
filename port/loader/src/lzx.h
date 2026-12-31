// The LZX decoder of the loader (task T-0099). The Xbox 360 compresses a title's image with LZX, in the form
// that Microsoft's cabinet files use: a 32 KB frame, a block header of 3 bits of type and 24 bits of length, and
// the E8 call translation. ReXGlue decodes it with libmspack's lzxd (window of the header, no reset interval,
// the output length given). This decoder is written from the format and reads the bits the same way, so it
// gives the same bytes and fails on the same streams. docs/loader.md says how that was checked.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace bf::loader {

// Decodes all of `in` into exactly `out_size` bytes. window_size is a power of two from 32 KB to 2 MB.
// Returns false with a reason when the stream is broken or too short.
bool lzx_decompress(const std::uint8_t *in, std::size_t in_size, std::uint8_t *out, std::size_t out_size,
                    std::uint32_t window_size, std::string *error);

}  // namespace bf::loader

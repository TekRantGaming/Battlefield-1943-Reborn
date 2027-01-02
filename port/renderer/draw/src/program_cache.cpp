// The hashes of the draws' microcode (program_cache.h).
#define XXH_INLINE_ALL  // the header alone, no library to link
#include "program_cache.h"

#include "../../shaders/keys.h"
#include "../../shaders/shader_maker.h"

namespace bf::render::draw {

uint64_t microcode_hash(const void* microcode, uint32_t bytes) { return bf_shaders::MicrocodeHash(microcode, bytes); }

void ProgramCache::create(const uint8_t* physical, uint64_t bytes, bf_shaders::ShaderMaker* maker) {
  *this = ProgramCache();
  physical_ = physical;
  physical_bytes_ = bytes;
  maker_ = maker;
}

void ProgramCache::hash(Programs& programs) {
  auto of = [&](bf_shaders::ShaderType type, bool bound, const ProgramRange& range) -> uint64_t {
    const uint64_t first = range.address & 0x1FFFFFFF;
    if (!bound || !physical_ || !range.bytes || first + range.bytes > physical_bytes_) return 0;
    const uint64_t hash = bf_shaders::MicrocodeHash(physical_ + first, range.bytes);
    if (hash && maker_) maker_->Add({uint8_t(type), hash}, physical_ + first, range.bytes);
    return hash;
  };
  const ProgramRegisters& r = programs.registers;
  programs.vertex_hash = of(bf_shaders::ShaderType::kVertex, r.vertex, r.vertex_range);
  programs.pixel_hash = of(bf_shaders::ShaderType::kPixel, r.pixel, r.pixel_range);
}

}  // namespace bf::render::draw

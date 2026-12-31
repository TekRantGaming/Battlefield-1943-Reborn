// See photos.h. What a layer is made of is from NativeXRenderer's christmas_textures.cpp and christmas_ice.cpp of 1943
// Reborn 0.4.8.14 (MIT, LICENSE-NativeXRenderer beside this file).
#include "photos.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <thread>
#include <utility>

#include "../../sync/src/thread_name.h"
#include "files.h"

// (Its own copy of stb_image's JPEG reader, static as glb.cpp's: that one is static to its file.)
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#endif
#include <stb_image.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

using namespace bf::render::gfx;

namespace bf::render::event {

namespace {

// A picture of size x size, `channels` bytes a texel; empty if missing or of another size.
std::vector<uint8_t> read_jpg(const std::filesystem::path& path, uint32_t size, int channels) {
  const std::vector<uint8_t> bytes = read_file(path);
  int w = 0, h = 0, n = 0;
  stbi_uc* const pixels =
      bytes.empty() ? nullptr : stbi_load_from_memory(bytes.data(), int(bytes.size()), &w, &h, &n, channels);
  std::vector<uint8_t> out;
  if (pixels && w == int(size) && h == int(size)) out.assign(pixels, pixels + size_t(size) * size * size_t(channels));
  if (pixels) stbi_image_free(pixels);
  return out;
}

double ms_since(std::chrono::steady_clock::time_point from) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
}

}  // namespace

RefCntAutoPtr<ITexture> make_array(IRenderDevice* device, uint32_t size, const std::vector<Mips>& layers, bool srgb,
                                   const char* name) {
  TextureDesc desc;
  desc.Name = name;
  desc.Type = RESOURCE_DIM_TEX_2D_ARRAY;
  desc.Width = desc.Height = size;
  desc.ArraySize = uint32_t(layers.size());
  desc.MipLevels = uint32_t(layers[0].size());
  desc.Format = srgb ? TEX_FORMAT_RGBA8_UNORM_SRGB : TEX_FORMAT_RGBA8_UNORM;
  desc.BindFlags = BIND_SHADER_RESOURCE;
  desc.Usage = USAGE_IMMUTABLE;
  std::vector<TextureSubResData> parts;
  for (const Mips& layer : layers)
    for (size_t m = 0; m < layer.size(); ++m) {
      TextureSubResData part;
      part.pData = layer[m].data();
      part.Stride = uint64_t(std::max(1u, size >> m)) * 4;
      parts.push_back(part);
    }
  const TextureData data{parts.data(), uint32_t(parts.size())};
  RefCntAutoPtr<ITexture> texture;
  device->CreateTexture(desc, &data, &texture);
  return texture;
}

void Photos::start(IRenderDevice* device) {
  if (!device || started_.exchange(true)) return;
  std::thread([this, device] {
    name_this_thread("BF Event files");
    read(device);
  }).detach();
}

void Photos::read(IRenderDevice* device) {
  const auto from = std::chrono::steady_clock::now();
  const std::filesystem::path folder = event_folder() / files_.folder;
  const size_t texels = size_t(files_.size) * files_.size;
  std::vector<Mips> colours, normals;
  std::string missing;
  for (int l = 0; l < files_.count; ++l) {
    const std::string name = files_.names[l];
    std::vector<uint8_t> c = read_jpg(folder / (name + "_c.jpg"), files_.size, 3);
    std::vector<uint8_t> n = read_jpg(folder / (name + "_n.jpg"), files_.size, 3);
    std::vector<uint8_t> r = read_jpg(folder / (name + "_r.jpg"), files_.size, 1);
    if (c.empty() || n.empty() || r.empty()) {
      if (l < files_.needed) {
        missing += (missing.empty() ? "" : ", ") + name;
        continue;
      }
      // A layer of a later version that an older folder does not have: mid grey, middling rough, flat.
      REXLOG_INFO("event: {}: no {} layer in {}: a plain one", files_.what, name, path_text(folder));
      c.assign(texels * 3, 128), n.assign(texels * 3, 128), r.assign(texels, 160);
    }
    std::vector<uint8_t> colour(texels * 4), normal(texels * 4);
    for (size_t i = 0; i < texels; ++i) {
      for (size_t k = 0; k < 3; ++k) colour[i * 4 + k] = c[i * 3 + k], normal[i * 4 + k] = n[i * 3 + k];
      colour[i * 4 + 3] = r[i], normal[i * 4 + 3] = 255;
    }
    colours.push_back(make_mips(std::move(colour), files_.size, files_.size, &srgb_curve()));
    normals.push_back(make_mips(std::move(normal), files_.size, files_.size, nullptr));
  }
  if (!missing.empty()) {
    REXLOG_WARN("event: {}: missing or not {} x {} in {}: {}; {}", files_.what, files_.size, files_.size,
                path_text(folder), missing, files_.without);
    return;
  }
  const double read_ms = ms_since(from);
  colours_ = make_array(device, files_.size, colours, true, files_.colours);
  normals_ = make_array(device, files_.size, normals, false, files_.normals);
  if (!colours_ || !normals_) {
    REXLOG_ERROR("event: {}: their arrays could not be made", files_.what);
    return;
  }
  there_.store(true, std::memory_order_release);
  REXLOG_INFO("event: {}: {} layers of {} x {} with mips read in {:.0f} ms, given to the card in {:.0f} ms", files_.what,
              files_.count, files_.size, files_.size, read_ms, ms_since(from) - read_ms);
}

}  // namespace bf::render::event

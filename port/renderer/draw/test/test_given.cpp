// The test of the pictures that targets draw for textures (src/given.h), on the GPU: whatever is asked of a texture or a
// target must be the same bits as without them.
//
// Two of each piece are told the same: one gives, the other copies every resolve. The frames are as the game has them:
// a target is cleared whole, or a draw fills it when it is one of color, then it is drawn into and copied whole into a
// slice of a texture, some times over, in the same order each frame. Some copies change red and blue, and some come out
// of the console's floats of 10 bits, whose copy cuts to a range: those may never be given. Now and then something is out of order: a copy, a draw or a clear is left out or comes twice, goes
// to another slice or takes a part alone, a texture is read in between, by a draw or by whoever wants its own image,
// targets or textures go or get another size, or the giving is turned off for a while. Some targets of color go on with
// their other image, as in the light's last pass (Targets::pass_beside). A "draw" is a clear of a part of
// the target: for all that is tested here it is the same. After each frame what the textures show is compared, slice by
// slice, and what is in the targets.
//
// At times the card has no more room, and the pictures are to go. At the end that happens in a frame like the game's:
// some frames later none may be left. Nor when the textures and the targets went.
//
// And which draws fill their target (src/fills.h): the game's own and ones with other corners, areas and constants, each
// against a count of how often its two triangles meet each pixel, with a card's places of four and of eight bits.
//
// Usage: test_given [--frames N] [--seed N] [--device N]. Exit code 0 when every check passed.
#include "other_card.h"
#include "../src/fills.h"
#include "../src/given.h"
#include "../src/host_resolve.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace bf::render;
using namespace bf::render::draw;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

bool check(bool ok, uint32_t frame, const char* what) {
  ++g_checks;
  if (!ok && g_failures++ < 40) std::printf("FAIL frame %u: %s\n", frame, what);
  return ok;
}

std::mt19937 g_rng;
uint32_t rnd(uint32_t n) { return n ? uint32_t(g_rng() % n) : 0; }

// How often each pixel of a target is met by the two triangles of a draw, with `bits` bits behind the point of a place on
// the target, by Vulkan's rule: a middle on an edge belongs to the triangle whose left or top edge that is.
void meet(const FillDraw& d, uint32_t bits, std::vector<uint32_t>& met) {
  met.assign(size_t(d.width) * d.height, 0);
  int64_t x[kFillVertices], y[kFillVertices];
  const double one = double(1 << bits);
  for (uint32_t i = 0; i < kFillVertices; ++i) {
    uint8_t turned[8];
    for (uint32_t b = 0; b < 8; ++b) turned[b] = d.vertices[i * kFillVertexBytes + (b ^ 3)];
    float at[2];
    std::memcpy(at, turned, sizeof(at));
    // In floats, as the card has them.
    const float px = (at[0] + at[0]) * d.c0[0] + d.c255[0], py = d.c255[1] - at[1] * d.c0[1] - at[1] * d.c0[1];
    const float nx = px * d.ndc_scale[0] + d.ndc_offset[0], ny = py * d.ndc_scale[1] + d.ndc_offset[1];
    x[i] = int64_t(std::floor((nx * 0.5f * d.viewport.width + (d.viewport.x + d.viewport.width * 0.5f)) * one + 0.5));
    y[i] = int64_t(std::floor((ny * 0.5f * d.viewport.height + (d.viewport.y + d.viewport.height * 0.5f)) * one + 0.5));
  }
  const float z = d.ndc_scale[2] + d.ndc_offset[2];
  if (z < 0.0f || z > 1.0f) return;
  for (uint32_t t = 0; t < 2; ++t) {
    int64_t ax[3], ay[3];
    for (uint32_t k = 0; k < 3; ++k) ax[k] = x[3 * t + k], ay[k] = y[3 * t + k];
    const int64_t area = (ax[1] - ax[0]) * (ay[2] - ay[0]) - (ay[1] - ay[0]) * (ax[2] - ax[0]);
    if (!area) continue;
    if (area < 0) std::swap(ax[1], ax[2]), std::swap(ay[1], ay[2]);  // now clockwise on the screen
    for (uint32_t py = 0; py < d.height; ++py) {
      for (uint32_t px = 0; px < d.width; ++px) {
        const int64_t mx = (2 * int64_t(px) + 1) << (bits - 1), my = (2 * int64_t(py) + 1) << (bits - 1);
        bool in = true;
        for (uint32_t k = 0; k < 3; ++k) {
          const int64_t ex = ax[(k + 1) % 3] - ax[k], ey = ay[(k + 1) % 3] - ay[k];
          const int64_t side = ex * (my - ay[k]) - ey * (mx - ax[k]);
          in &= side > 0 || (side == 0 && ((ey == 0 && ex > 0) || ey < 0));  // a top edge runs right, a left one up
        }
        const VkRect2D& s = d.scissor;
        in &= int64_t(px) >= s.offset.x && int64_t(px) < int64_t(s.offset.x) + s.extent.width;
        in &= int64_t(py) >= s.offset.y && int64_t(py) < int64_t(s.offset.y) + s.extent.height;
        met[size_t(py) * d.width + px] += in;
      }
    }
  }
}

void corners(uint32_t rounds) {
  uint64_t yes = 0, own = 0, filled = 0;
  std::vector<uint32_t> met;
  for (uint32_t round = 0; round < rounds; ++round) {
    const float scales[] = {1.0f, 1.0f, 1.5f, 2.0f, 2.5f, 3.0f, 4.0f / 3.0f};
    const float s = scales[rnd(7)];
    const RenderScale scale{s, s};
    const uint32_t w = 1 + rnd(rnd(4) ? 24 : 4), h = 1 + rnd(rnd(4) ? 24 : 4);
    FillDraw d;
    d.width = scale.host_width(w), d.height = scale.host_height(h);
    d.viewport = {0.0f, float(h) * s, float(w) * s, -float(h) * s, 0.0f, 1.0f};
    d.scissor = {{0, 0}, {d.width, d.height}};
    d.c0[0] = 1.0f / float(w), d.c0[1] = 1.0f / float(h);
    d.c255[0] = -1.0f, d.c255[1] = 1.0f;
    for (float& v : d.ndc_scale) v = 1.0f;
    float at[kFillVertices][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}, {0, 0}, {1, 1}};
    for (auto& v : at) v[0] *= float(w), v[1] *= float(h);
    // As the game has it, or something is not.
    const uint32_t odd = rnd(3) ? 1 + rnd(10) : 0;
    const uint32_t which = rnd(kFillVertices), axis = rnd(2);
    const float off = float(int32_t(rnd(65)) - 32) / float(1u << rnd(6));
    if (odd == 1) at[which][axis] += off;  // one corner is elsewhere
    if (odd == 2) {                        // the rectangle is another
      const float from = at[0][axis], to = at[2][axis];
      for (auto& v : at) v[axis] = v[axis] == from ? from + off : to + float(rnd(3)) - 1.0f;
    }
    if (odd == 3) std::swap(at[which], at[rnd(kFillVertices)]);
    if (odd == 4) std::memcpy(at[which], at[rnd(kFillVertices)], sizeof(at[0]));
    if (odd == 5) d.ndc_offset[axis] = off / float(axis ? h : w);
    if (odd == 6) d.scissor = {{int32_t(rnd(3)) - 1, int32_t(rnd(3)) - 1}, {d.width + rnd(2), d.height + rnd(2)}};
    if (odd == 7) d.ndc_scale[2] = rnd(2) ? 1.5f : -0.5f;
    if (odd == 8) d.c0[axis] *= rnd(2) ? 0.9f : 1.1f;
    if (odd == 9) d.viewport.x += off, d.viewport.width += rnd(2) ? off : 0.0f;
    if (odd == 10) {  // the other diagonal, which is as good
      const float other[kFillVertices][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 1}};
      for (uint32_t i = 0; i < kFillVertices; ++i) at[i][0] = other[i][0] * float(w), at[i][1] = other[i][1] * float(h);
    }
    uint8_t vertices[kFillVertices * kFillVertexBytes] = {};
    for (uint32_t i = 0; i < kFillVertices; ++i) {
      uint8_t bytes[8];
      std::memcpy(bytes, at[i], sizeof(bytes));
      for (uint32_t b = 0; b < 8; ++b) vertices[i * kFillVertexBytes + (b ^ 3)] = bytes[b];
    }
    d.vertices = vertices;
    const bool says = fills(d);
    bool all = true;
    for (const uint32_t bits : {4u, 8u}) {
      meet(d, bits, met);
      all &= std::all_of(met.begin(), met.end(), [](uint32_t n) { return n == 1; });
    }
    check(!says || all, round, "a draw that fills its target meets each pixel once");
    if ((!odd || odd == 10) && float(d.width) <= float(w) * s && float(d.height) <= float(h) * s) {
      ++own;
      check(says, round, "the game's own draw fills its target");
    }
    yes += says;
    filled += all;
  }
  check(rounds < 1000 || (yes * 4 > filled * 3 && yes < rounds), 0, "most of the draws that fill are known to");
  std::printf("fills: %u draws, %llu fill their target, %llu are known to, %llu as the game has them\n", rounds,
              (unsigned long long)filled, (unsigned long long)yes, (unsigned long long)own);
}

// One of the two: with its own targets and textures.
struct Side {
  Targets targets;
  ResolvedTextures resolved;
  Given given;
};

struct TextureKey {
  uint32_t address = 0, width = 0, height = 0, slices = 1;
  uint32_t format = 0;  // of a color; 0: of a depth, as the target has it
};
// The console's texture formats of the copies here, and the target formats that they are of.
constexpr uint32_t kTexture8888 = 6, kTexture16F = 29;
constexpr uint32_t kColor8888 = 0, kColor7e3 = 3, kColor16F = 7;

// A pass of the scene, the same in each frame until the scene changes.
struct Pass {
  uint32_t target = 0, texture = 0, slice = 0;
  uint32_t draws = 0;
  bool second = false;  // copied into another texture too, before
  uint32_t other = 0, other_slice = 0;
  bool behind = false;  // drawn into after the copy, in every frame
  bool swap = false, second_swap = false;  // the copies change red and blue
  bool filled = false;  // begins with a draw over all of it, not with a clear
  bool beside = false;  // a pass over all of it reads what it has, before the copy
};

struct Wanted {
  backend::Buffer back[2];
  uint64_t mask = ~uint64_t(0);
  uint32_t bytes = 4;  // a texel
  uint32_t texels = 0;
  char what[96] = {};
};

class Test {
 public:
  Test(backend::Device& device, uint32_t seed) : device_(device), seed_(seed) {}

  bool run(uint32_t frames);

 private:
  Target* target(int side, uint32_t i) { return sides_[side].targets.get(surfaces_[i], kinds_[i]); }
  // As HostSession::record_clears for a depth target.
  void depth_clear(Target& t, int side, const ClearRect& rect, bool depth, bool stencil, float z, uint8_t s);
  // The same for one of color, or with `drawn` as HostDraws::begin_colors for a draw over the rectangle.
  void color_clear(Target& t, int side, const ClearRect& rect, const float (&color)[4], bool drawn);
  void clear(uint32_t i, bool whole, bool drawn = false);
  void copy(uint32_t i, uint32_t texture, uint32_t slice, bool whole, bool swap = false);
  // A pass that writes all of a target of color and reads what it had, beside the picture where that can be. It writes the
  // same picture, so the side that copies has nothing to do.
  void beside(uint32_t i);
  bool fits(uint32_t i, uint32_t texture) const;
  uint32_t fitting(uint32_t texture) const;  // a surface of its size and kind
  uint32_t like(uint32_t texture) const;     // a texture that the same surfaces fit
  void read_texture(uint32_t texture, bool own_image);
  void read_target(uint32_t i);
  void scene();
  void frame();
  bool step();  // a frame, its checks and what comes behind it
  void readback(VkImage image, VkImageAspectFlags aspect, uint32_t layer, uint32_t width, uint32_t height,
                backend::Buffer& back, uint32_t bytes);
  // A line for the story of the last frames, with where the target and the slices of the texture are.
  void tell(const char* what, int32_t surface, int32_t texture, uint32_t slice = 0);

  backend::Device& device_;
  uint32_t seed_ = 0, frame_ = 0;
  backend::Allocator allocator_;
  backend::CommandPool pool_;
  Blitter blitter_;
  ResolvedTextures scratch_;  // where a picture's slice is copied to be read
  uint32_t scratches_ = 0;
  Side sides_[2];  // 0 gives
  std::vector<GuestSurface> surfaces_;
  std::vector<TargetKind> kinds_;
  std::vector<TextureKey> keys_;
  std::vector<Pass> passes_;
  uint32_t scene_left_ = 0;
  uint32_t trouble_ = 0;  // in a hundred steps
  uint32_t off_ = 0;      // frames without giving
  bool new_targets_ = true;  // whose memory holds anything
  VkCommandBuffer cmd_ = VK_NULL_HANDLE;
  std::vector<Wanted> wanted_;
  std::vector<std::string> story_[3];  // this frame's, and those of the two before
  uint64_t texels_ = 0, regular_copies_ = 0, regular_given_ = 0, reads_ = 0;
  uint64_t depths_given_ = 0, colors_given_ = 0;
  uint64_t beside_ = 0, not_beside_ = 0;
  uint64_t pictures_ = 0;  // the most bytes of all pictures
};

void Test::tell(const char* what, int32_t surface, int32_t texture, uint32_t slice) {
  char text[400];
  int n = std::snprintf(text, sizeof(text), "  %s", what);
  if (surface >= 0) {
    const Target* const t = target(0, uint32_t(surface));
    n += std::snprintf(text + n, sizeof(text) - size_t(n), ", target %d %s", surface,
                       t->away ? "in layer " : "at home");
    if (t->away) {
      n += std::snprintf(text + n, sizeof(text) - size_t(n), "%u of picture %llu%s", t->layer,
                         (unsigned long long)t->away->serial, Given::needs_keep(*t) ? ", which the texture has" : "");
    }
  }
  if (texture >= 0) {
    const ResolvedTexture* const x = sides_[0].resolved.find_newest(keys_[texture].address, false);
    n += std::snprintf(text + n, sizeof(text) - size_t(n), ", texture %d slice %u", texture, slice);
    if (x) {
      n += std::snprintf(text + n, sizeof(text) - size_t(n), " (format %u, %s%s%s:", x->guest_format,
                         x->shown ? "shows a picture" : "shows its own", x->mixed ? ", mixed" : "",
                         x->image_gone ? ", without its own" : "");
      for (uint32_t i = 0; i < x->slices; ++i) {
        uint64_t in = 0;
        for (const auto& p : x->pictures) in = p && p->layers[i].given ? p->serial : in;
        n += std::snprintf(text + n, sizeof(text) - size_t(n), " %llu", (unsigned long long)in);
      }
      std::snprintf(text + n, sizeof(text) - size_t(n), ")");
    }
  }
  story_[0].push_back(text);
}

void Test::depth_clear(Target& t, int side, const ClearRect& rect, bool depth, bool stencil, float z, uint8_t s) {
  Given& given = sides_[side].given;
  VkRect2D host;
  if (depth && stencil && clear_covers_target(t, rect)) {
    given.clear(t);
  } else if (host_clear_rect(t, rect, host)) {
    given.keep(cmd_, t);
  }
  ClearPlan plan;
  plan.z = z;
  plan.stencil = s;
  ClearOp op;
  op.depth = depth, op.stencil = stencil;
  op.rect = rect;
  plan.ops.push_back(op);
  ClearTargets bound;
  bound.depth = &t;
  record_clear(cmd_, device_, sides_[side].targets, plan, bound);
}

void Test::color_clear(Target& t, int side, const ClearRect& rect, const float (&color)[4], bool drawn) {
  Given& given = sides_[side].given;
  VkRect2D host;
  if (clear_covers_target(t, rect)) {
    given.clear(t, drawn);
  } else if (host_clear_rect(t, rect, host)) {
    given.keep(cmd_, t);
  }
  ClearPlan plan;
  std::memcpy(plan.color, color, sizeof(plan.color));
  ClearOp op;
  op.color = true, op.target = 0;
  op.rect = rect;
  plan.ops.push_back(op);
  ClearTargets bound;
  bound.colors[0] = &t;
  record_clear(cmd_, device_, sides_[side].targets, plan, bound);
}

bool Test::fits(uint32_t i, uint32_t texture) const {
  const GuestSurface& s = surfaces_[i];
  const TextureKey& k = keys_[texture];
  if (s.width != k.width || s.height != k.height || s.depth != !k.format) return false;
  return s.depth || (s.format() == kColor8888) == (k.format == kTexture8888);
}

uint32_t Test::fitting(uint32_t texture) const {
  std::vector<uint32_t> fit;
  for (uint32_t i = 0; i < surfaces_.size(); ++i) {
    if (fits(i, texture)) fit.push_back(i);
  }
  return fit[rnd(uint32_t(fit.size()))];
}

uint32_t Test::like(uint32_t texture) const {
  const TextureKey& k = keys_[texture];
  std::vector<uint32_t> found;
  for (uint32_t i = 0; i < keys_.size(); ++i) {
    if (keys_[i].width == k.width && keys_[i].height == k.height && keys_[i].format == k.format) found.push_back(i);
  }
  return found[rnd(uint32_t(found.size()))];
}

void Test::clear(uint32_t i, bool whole, bool drawn) {
  const GuestSurface& s = surfaces_[i];
  ClearRect rect{0, 0, int32_t(s.width), int32_t(s.height)};
  if (!s.depth) {
    if (!whole) {
      rect.x1 = int32_t(rnd(s.width)), rect.y1 = int32_t(rnd(s.height));
      rect.x2 = rect.x1 + 1 + int32_t(rnd(s.width)), rect.y2 = rect.y1 + 1 + int32_t(rnd(s.height));
    }
    float color[4];
    for (float& c : color) c = float(rnd(4096)) / (rnd(4) ? 4096.0f : rnd(2) ? 64.0f : -512.0f);
    for (int side = 0; side < 2; ++side) {
      if (Target* t = target(side, i)) color_clear(*t, side, rect, color, drawn);
    }
    char what[80];
    std::snprintf(what, sizeof(what), "%s %d %d %d %d", drawn ? "draw over" : "clear", rect.x1, rect.y1, rect.x2, rect.y2);
    tell(what, int32_t(i), -1);
    return;
  }
  bool depth = true, stencil = true;
  if (!whole) {
    rect.x1 = int32_t(rnd(s.width)), rect.y1 = int32_t(rnd(s.height));
    rect.x2 = rect.x1 + 1 + int32_t(rnd(s.width)), rect.y2 = rect.y1 + 1 + int32_t(rnd(s.height));
    const uint32_t what = rnd(4);
    depth = what != 1, stencil = what == 1 || what == 2;
    if (!rnd(16)) rect = {0, 0, int32_t(s.width), int32_t(s.height)};  // all of the depth alone, say
  }
  const float z = float(rnd(1 << 24)) / float((1 << 24) - 1);
  const uint8_t value = uint8_t(rnd(256));
  for (int side = 0; side < 2; ++side) {
    if (Target* t = target(side, i)) depth_clear(*t, side, rect, depth, stencil, z, value);
  }
  char what[80];
  std::snprintf(what, sizeof(what), "clear%s%s %d %d %d %d", depth ? " depth" : "", stencil ? " stencil" : "", rect.x1,
                rect.y1, rect.x2, rect.y2);
  tell(what, int32_t(i), -1);
}

void Test::copy(uint32_t i, uint32_t texture, uint32_t slice, bool whole, bool swap) {
  const GuestSurface& s = surfaces_[i];
  const TextureKey& key = keys_[texture];
  HostResolveCall c;
  c.flags = s.depth ? 4 : 0;  // from the depth surface, or from the first color
  c.has_texture = true;
  c.slice = slice;
  c.fetch[1] = key.address | (key.format ? key.format : s.format() == 1 ? 23u : 22u);
  if (!s.depth) c.dest_info = uint32_t(swap) << 24;
  c.fetch[2] = (key.width - 1) | (key.height - 1) << 13 | (key.slices - 1) << 26;
  c.fetch[5] = 1u << 9;
  if (!whole) {
    c.has_rect = true;
    c.rect[0] = int32_t(rnd(s.width)), c.rect[1] = int32_t(rnd(s.height));
    c.rect[2] = c.rect[0] + 1 + int32_t(rnd(s.width)), c.rect[3] = c.rect[1] + 1 + int32_t(rnd(s.height));
  }
  for (int side = 0; side < 2; ++side) {
    Side& me = sides_[side];
    Target* const t = target(side, i);
    HostResolveCounts counts;
    BlitRect copied;
    ResolvePlan plan;
    plan.source = s.depth ? 4 : 0;
    record_resolve_copy(cmd_, device_, me.targets, me.resolved, blitter_, plan, c, s, t, true, counts, copied, nullptr,
                        &me.given);
    check(counts.copies + counts.given == 1, frame_, "one copy, or the picture itself");
    check(!side || !counts.given, frame_, "the side that copies gives nothing");
    check(s.depth || s.format() != kColor7e3 || !counts.given, frame_, "a copy that cuts to a range is made");
    if (!side && !trouble_) (counts.given ? regular_given_ : regular_copies_) += 1;
    if (side) continue;
    tell(counts.given ? "gave" : whole ? "copied" : "copied a part", int32_t(i), int32_t(texture), slice);
    (s.depth ? depths_given_ : colors_given_) += counts.given;
  }
}

void Test::beside(uint32_t i) {
  if (surfaces_[i].depth) return;
  Targets& targets = sides_[0].targets;
  Target* const t = target(0, i);
  if (!t || t->layout == VK_IMAGE_LAYOUT_UNDEFINED) return;
  const bool away = t->away != nullptr;
  const VkImageView had = t->sampled;
  const uint32_t moves = t->moves;
  VkImageView before = VK_NULL_HANDLE;
  Targets::Pass pass;
  if (!targets.pass_beside(cmd_, *t, before, pass)) {
    check(t->sampled == had && t->moves == moves, frame_, "nothing was done");
    ++not_beside_;
    return;
  }
  check(!away && before == had && t->sampled != had && t->moves != moves, frame_, "another image");
  check(pass.pass && pass.framebuffer && pass.width == t->width && pass.height == t->height, frame_, "a pass into it");
  if (!rnd(8)) {
    targets.change_places(*t);  // nothing was drawn after all
    check(t->sampled == had, frame_, "its picture again");
    tell("not beside after all", int32_t(i), -1);
    return;
  }
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = pass.pass;
  begin.framebuffer = pass.framebuffer;
  begin.renderArea = {{0, 0}, {pass.width, pass.height}};
  device_.fn.vkCmdBeginRenderPass(cmd_, &begin, VK_SUBPASS_CONTENTS_INLINE);
  device_.fn.vkCmdEndRenderPass(cmd_);
  const BlitRect all{0, 0, t->width, t->height};
  check(blitter_.copy(cmd_, BlitSource::kColor, before, VK_NULL_HANDLE, all,
                      {t->attachment, t->format, t->width, t->height}, all, BlitOptions()),
        frame_, "the picture into the other image");
  ++beside_;
  tell("beside", int32_t(i), -1);
}

void Test::readback(VkImage image, VkImageAspectFlags aspect, uint32_t layer, uint32_t width, uint32_t height,
                    backend::Buffer& back, uint32_t bytes) {
  check(allocator_.make_buffer((VkDeviceSize(width) * height * bytes + 3) & ~VkDeviceSize(3),
                               VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback, back),
        frame_, "a buffer");
  VkBufferImageCopy region{};
  region.imageSubresource = {aspect, 0, layer, 1};
  region.imageExtent = {width, height, 1};
  device_.fn.vkCmdCopyImageToBuffer(cmd_, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.handle, 1, &region);
}

void Test::read_texture(uint32_t texture, bool own_image) {
  const TextureKey& key = keys_[texture];
  ResolvedTexture* x[2];
  for (int side = 0; side < 2; ++side) x[side] = sides_[side].resolved.find_newest(key.address, false);
  if (!check(!x[0] == !x[1], frame_, "both have the texture, or none") || !x[0]) return;
  ++reads_;
  // As a draw does it: the newest slices of all in one place, then what the texture shows.
  Given& given = sides_[0].given;
  if (own_image || x[0]->mixed) check(given.settle(cmd_, *x[0]), frame_, "settled");
  check(!x[0]->mixed, frame_, "not mixed any more");
  check(x[0]->guest_format == x[1]->guest_format, frame_, "the same texture is the newest");
  tell(own_image ? "read as its own" : "read", -1, int32_t(texture));
  check(!own_image || !x[0]->shown, frame_, "its own image");
  if (!check(x[0]->view() != VK_NULL_HANDLE, frame_, "it has a view")) return;
  if (rnd(2)) {
    resolved_use(cmd_, device_, *x[0], false, TargetUse::kSampled);
    check(!resolved_sample_needs_barrier(*x[0], false), frame_, "in the shaders' layout");
  }
  for (uint32_t slice = 0; slice < key.slices; ++slice) {
    Wanted w;
    w.texels = x[0]->width * x[0]->height;
    w.bytes = resolve_texel_bytes(x[0]->format);
    std::snprintf(w.what, sizeof(w.what), "texture %u slice %u %s", texture, slice,
                  x[0]->shown ? "as the target drew it" : "copied");
    for (int side = 0; side < 2; ++side) {
      ResolvedTexture& t = *x[side];
      if (t.shown) {
        const TargetPicture::Layer& l = t.shown->layers[slice];
        check(l.given, frame_, "what is shown has every slice");
        ResolvedTexture* const to =
            scratch_.get_or_create(0x1000 * ++scratches_, key.format ? key.format : 22, t.width, t.height, 1);
        if (!check(to && to->made, frame_, "a scratch texture")) continue;
        resolved_use(cmd_, device_, *to, false, TargetUse::kAttachment);
        const BlitRect all{0, 0, t.width, t.height};
        // Of the first slice there is a view that changes red and blue by itself.
        const bool first = key.format && !slice;
        check(!first || t.shown->first_view != VK_NULL_HANDLE, frame_, "a view of the first slice");
        BlitOptions options;
        options.swap_red_blue = t.shown->swapped && !first;
        check(blitter_.copy(cmd_, key.format ? BlitSource::kColor : BlitSource::kDepth,
                            first ? t.shown->first_view : l.sampled, VK_NULL_HANDLE, all,
                            {scratch_.slice_view(*to, 0), to->format, to->width, to->height}, all, options),
              frame_, "the read of a picture");
        resolved_use(cmd_, device_, *to, false, TargetUse::kTransferSource);
        readback(to->image.handle, VK_IMAGE_ASPECT_COLOR_BIT, 0, t.width, t.height, w.back[side], w.bytes);
      } else {
        resolved_use(cmd_, device_, t, false, TargetUse::kTransferSource);
        readback(t.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, slice, t.width, t.height, w.back[side], w.bytes);
      }
    }
    texels_ += w.texels;
    wanted_.push_back(w);
  }
}

void Test::read_target(uint32_t i) {
  Target* t[2] = {target(0, i), target(1, i)};
  if (!t[0] || !t[1] || t[1]->layout == VK_IMAGE_LAYOUT_UNDEFINED) return;  // never drawn into
  const bool unorm = t[0]->format == VK_FORMAT_D24_UNORM_S8_UINT, color = !t[0]->depth;
  for (const bool stencil : {false, true}) {
    if (color && stencil) break;
    Wanted w;
    w.mask = stencil ? 0xFF : unorm ? 0xFFFFFF : ~uint64_t(0);
    w.bytes = stencil ? 1 : color ? resolve_texel_bytes(t[0]->format) : 4;
    w.texels = t[0]->width * t[0]->height;
    std::snprintf(w.what, sizeof(w.what), "target %u's %s", i, color ? "color" : stencil ? "stencil" : "depth");
    for (int side = 0; side < 2; ++side) {
      sides_[side].targets.use(cmd_, *t[side], TargetUse::kTransferSource);
      const VkImageAspectFlags aspect = color     ? VK_IMAGE_ASPECT_COLOR_BIT
                                        : stencil ? VK_IMAGE_ASPECT_STENCIL_BIT
                                                  : VK_IMAGE_ASPECT_DEPTH_BIT;
      readback(t[side]->image.handle, aspect, t[side]->layer,
               t[side]->width, t[side]->height, w.back[side], w.bytes);
      // A layer that a texture shows stays in the shaders' layout for everybody.
      sides_[side].targets.use(cmd_, *t[side], TargetUse::kSampled);
    }
    texels_ += w.texels;
    wanted_.push_back(w);
  }
  tell("read", int32_t(i), -1);
}

void Test::scene() {
  scene_left_ = 4 + rnd(40);
  trouble_ = rnd(3) ? rnd(12) : 0;
  passes_.clear();
  // As the game: all slices of a texture one after the other, from one target.
  const uint32_t groups = 1 + rnd(3);
  for (uint32_t g = 0; g < groups; ++g) {
    const uint32_t texture = rnd(uint32_t(keys_.size()));
    const uint32_t t = fitting(texture);
    const bool swap = rnd(2), filled = rnd(4) != 0;  // the game fills most of its targets of color by a draw
    for (uint32_t slice = 0; slice < keys_[texture].slices; ++slice) {
      Pass p;
      p.target = t, p.texture = texture, p.slice = slice;
      p.draws = rnd(4);
      p.swap = p.second_swap = swap;
      p.filled = filled && !surfaces_[t].depth;
      if (!rnd(8)) {
        p.second = true;
        p.other = like(texture), p.other_slice = rnd(keys_[p.other].slices);
        p.second_swap ^= !rnd(4);
      }
      p.behind = !rnd(12);
      p.beside = !rnd(3);
      passes_.push_back(p);
    }
  }
}

void Test::frame() {
  const auto odd = [&] { return rnd(100) < trouble_; };
  for (uint32_t i = 0; new_targets_ && i < surfaces_.size(); ++i) clear(i, true);
  new_targets_ = false;
  for (const Pass& p : passes_) {
    uint32_t t = p.target;
    if (!odd()) clear(t, true, p.filled);
    if (odd()) clear(t, true, p.filled != odd());
    for (uint32_t i = 0; i < p.draws; ++i) clear(t, false, p.filled);
    if (p.beside) beside(t);
    if (p.second) copy(t, p.other, p.other_slice, true, p.second_swap);
    if (odd()) copy(t, p.texture, p.slice, false, p.swap);
    if (odd()) {
      const uint32_t other = like(p.texture);
      copy(t, other, rnd(keys_[other].slices), true, p.swap != odd());
    } else {
      copy(t, p.texture, p.slice, true, p.swap);
    }
    if (odd()) copy(t, p.texture, p.slice, true, p.swap);
    if (odd()) read_texture(p.texture, rnd(2));
    if (p.behind || odd()) clear(t, false, p.filled);
    if (odd()) read_target(t);
    if (odd()) beside(t);
    if (odd()) copy(t, p.texture, p.slice, !rnd(3), p.swap);
  }
  // The draws that read them.
  for (uint32_t i = 0; i < keys_.size(); ++i) {
    if (rnd(2)) read_texture(i, trouble_ && !rnd(12));
  }
  if (!rnd(4)) read_target(rnd(uint32_t(surfaces_.size())));
}

bool Test::step() {
  cmd_ = pool_.begin();
  std::swap(story_[2], story_[1]);
  std::swap(story_[1], story_[0]);
  story_[0].assign(1, "frame " + std::to_string(frame_));
  // No room for a new one at times, where that does not stop the giving for the rest of the test.
  sides_[0].given.limits.spare = trouble_ && seed_ % 4 && !rnd(2) ? uint64_t(1) << 40 : 0;
  if (trouble_ && seed_ % 4 && !rnd(60)) {
    sides_[0].given.give_back();
    story_[0].push_back("  no more room");
  }
  if (trouble_ && !rnd(60)) {
    off_ = 1 + rnd(6);
    sides_[0].given.set_on(rnd(2) ? Given::kNone : Given::kDepths);
    story_[0].push_back("  off");
  } else if (off_ && !--off_) {
    sides_[0].given.set_on(Given::kSame);
    story_[0].push_back("  on");
  }
  sides_[0].targets.set_beside(true, trouble_ && !rnd(4) ? uint64_t(1) << 40 : 0);
  frame();
  const uint64_t point = pool_.submit(cmd_);
  blitter_.close(point);
  if (!check(point && device_.graphics.wait(point), frame_, "the submit")) return false;
  for (Wanted& w : wanted_) {
    if (w.back[0].handle && w.back[1].handle) {
      for (backend::Buffer& b : w.back) allocator_.invalidate(b.memory);
      uint32_t bad = 0;
      for (size_t i = 0; i < w.texels; ++i) {
        uint64_t a = 0, b = 0;
        std::memcpy(&a, w.back[0].data() + i * w.bytes, w.bytes);
        std::memcpy(&b, w.back[1].data() + i * w.bytes, w.bytes);
        bad += (a & w.mask) != (b & w.mask);
      }
      if (bad) std::printf("%s: %u of %u differ\n", w.what, bad, w.texels);
      if (!check(!bad, frame_, w.what) && g_failures == 1) {
        for (int k = 2; k >= 0; --k) {
          for (const std::string& line : story_[k]) std::printf("%s\n", line.c_str());
        }
      }
    }
    for (backend::Buffer& b : w.back) {
      if (b.handle) allocator_.destroy(b);
    }
  }
  wanted_.clear();
  const bool drop_targets = trouble_ && !rnd(80), drop_textures = trouble_ && !rnd(80);
  if (drop_targets) story_[0].push_back("  the shadow maps' targets went");
  if (drop_textures) story_[0].push_back("  the shadow maps' textures went");
  const bool other_scale = trouble_ && !rnd(80);  // the menu's shadow quality
  const float shadow = float(1 + rnd(3));
  if (other_scale) story_[0].push_back("  another size of the shadow maps");
  new_targets_ = drop_targets || other_scale;
  for (Side& s : sides_) {
    if (drop_targets) s.targets.drop(TargetKind::kShadow, device_.graphics, point);
    if (drop_textures) s.resolved.drop_shadow(&device_.graphics, point);
    s.targets.end_frame(1000, device_.graphics, point);
    s.resolved.end_frame(1000, UINT64_MAX, &device_.graphics, point);
    s.given.end_frame(device_.graphics, point);
    if (other_scale) {
      s.targets.set_shadow_scale({shadow, shadow});
      s.resolved.set_shadow_scale({shadow, shadow});
    }
  }
  scratch_.let_go(0, 0, &device_.graphics, point);
  scratch_.end_frame(0, 0, &device_.graphics, point);
  pictures_ = std::max(pictures_, sides_[0].given.bytes());
  return true;
}

bool Test::run(uint32_t frames) {
  std::string error;
  if (!check(allocator_.create(device_) && pool_.create(device_, device_.graphics) &&
                 blitter_.create(device_, device_.graphics, &error),
             0, "the pieces")) {
    return false;
  }
  const float scale = rnd(2) ? 1.0f : 1.5f, shadow = float(1 + rnd(3));
  scratch_.create(&device_, &allocator_, RenderScale{});
  for (Side& s : sides_) {
    check(s.targets.create(device_, allocator_, RenderScale{scale, scale}, &error), 0, "targets");
    s.targets.set_shadow_maps(true, 1280, 720);
    s.targets.set_shadow_scale({shadow, shadow});
    MsaaConfig msaa;
    msaa.output_width = 1280, msaa.output_height = 720;
    s.targets.set_msaa(msaa, &blitter_);
    s.resolved.create(&device_, &allocator_, RenderScale{scale, scale});
    s.resolved.set_shadow_scale({shadow, shadow});
    s.given.create(device_, allocator_, s.targets, s.resolved, blitter_);
  }
  sides_[0].given.set_on(Given::kSame);
  if (seed_ % 4) {  // shorter than a player's, so that images go and come back
    Given::Limits& limits = sides_[0].given.limits;
    limits.idle = rnd(10), limits.wait = 4 + rnd(30), limits.tight = 1 + rnd(10);
  }
  // Two sizes, each with targets of both depth formats, among them shadow maps, and textures of one to four slices, and
  // with targets of color of three formats.
  for (uint32_t size = 0; size < 2; ++size) {
    const uint32_t width = 8 + rnd(56), height = 8 + rnd(56);
    for (uint32_t i = 0; i < 3; ++i) {
      const uint32_t n = uint32_t(surfaces_.size());
      surfaces_.push_back(read_surface(0x100 + n, true, width, (64 * n) | (i & 1) << 16,
                                       (width - 1) << 18 | (height - 1) << 3));
      kinds_.push_back(i == 2 ? TargetKind::kRender : TargetKind::kShadow);
    }
    for (uint32_t i = 0; i < 2; ++i) {
      const uint32_t slices = i ? 1 : 2 + rnd(3);
      keys_.push_back({0x100000 + 0x40000 * uint32_t(keys_.size()), width, height, slices});
    }
    for (const uint32_t format : {kColor8888, kColor16F, kColor16F, kColor7e3}) {
      const uint32_t n = uint32_t(surfaces_.size());
      surfaces_.push_back(read_surface(0x100 + n, false, width, (64 * n) | format << 16,
                                       (width - 1) << 18 | (height - 1) << 3));
      kinds_.push_back(TargetKind::kRender);
    }
    for (const uint32_t format : {kTexture8888, kTexture16F, kTexture16F}) {
      const uint32_t slices = rnd(3) ? 1 : 2;
      keys_.push_back({0x100000 + 0x40000 * uint32_t(keys_.size()), width, height, slices, format});
    }
  }
  for (frame_ = 0; frame_ < frames; ++frame_) {
    if (!scene_left_--) scene();
    if (!step()) return false;
  }
  // The card has no more room, while each texture gets all of its slices in every frame. As the session does it then,
  // the textures that nobody uses any more go too.
  trouble_ = 0;
  sides_[0].given.set_on(Given::kSame);
  passes_.clear();
  for (uint32_t texture = 0; texture < keys_.size(); ++texture) {
    uint32_t t = 0;
    while (!fits(t, texture)) ++t;
    for (uint32_t slice = 0; slice < keys_[texture].slices; ++slice) passes_.push_back({t, texture, slice, 1});
  }
  for (int i = 0; i < 40; ++i, ++frame_) {
    if (!step()) return false;
  }
  const uint64_t held = sides_[0].given.bytes(), times = sides_[0].given.stats().back;
  check(frames < 200 || seed_ % 4 == 0 || held, frame_, "pictures are there before the card has no more room");
  sides_[0].given.limits.tight = 1000;
  sides_[0].given.give_back();
  check(!held || sides_[0].given.stats().back == times + 1, frame_, "one more time without room");
  new_targets_ = true;
  for (int i = 0; i < 6; ++i, ++frame_) {
    if (i == 4) {
      for (Side& s : sides_) s.resolved.let_go(3, 0, &device_.graphics, device_.graphics.mark());
    }
    if (!step()) return false;
  }
  check(!sides_[0].given.bytes(), frame_, "no picture is left when the card has no more room");
  const Given::Stats stats = sides_[0].given.stats();
  check(!sides_[1].given.stats().given && !sides_[1].given.bytes(), 0, "the side that copies has no pictures");
  check(frames < 200 || (stats.kept && stats.settled && stats.freed), 0, "pictures are kept, settled and freed");
  // Without the driver's word on what is used only a picture too large for the card is, and none here is.
  const bool told = device_.card_memory().budget != 0;
  check(frames < 200 || seed_ % 4 == 0 || !told || stats.refused, 0, "pictures are refused");
  // A scene needs two frames before it is known, and one more for the first of it. The passes that are drawn into
  // behind their copy, and what a second copy overwrites, never give.
  check(frames < 200 || regular_given_ * 4 > regular_copies_, 0, "many of the frames without trouble copy nothing");
  check(frames < 200 || (depths_given_ && colors_given_), 0, "targets of both kinds give");
  check(frames < 200 || (beside_ && not_beside_), 0, "passes beside the picture, and some that must work in place");
  const uint64_t point = device_.graphics.mark();
  for (Side& s : sides_) {
    s.resolved.let_go(0, 0, &device_.graphics, point);
    s.targets.drop(TargetKind::kShadow, device_.graphics, point);
    s.targets.drop(TargetKind::kRender, device_.graphics, point);
    for (int i = 0; i < 3; ++i) {
      s.targets.end_frame(0, device_.graphics, point);
      s.resolved.end_frame(0, 0, &device_.graphics, point);
      s.given.end_frame(device_.graphics, point);
    }
    check(!s.given.bytes(), 0, "no picture is left without a texture and a target");
  }
  std::printf("given, seed %u: %u frames, %llu resolves gave their picture, %llu of them of a color, and %llu were "
              "copied (%llu and %llu in regular frames), %llu kept, %llu slices settled, %llu pictures made, %llu refused, at most "
              "%.1f MB, %llu reads, %llu passes beside the picture, %llu that could not, %llu texels\n",
              seed_, frames, (unsigned long long)stats.given, (unsigned long long)colors_given_,
              (unsigned long long)stats.copied,
              (unsigned long long)regular_given_, (unsigned long long)regular_copies_, (unsigned long long)stats.kept,
              (unsigned long long)stats.settled, (unsigned long long)stats.made, (unsigned long long)stats.refused,
              double(pictures_) / (1 << 20),
              (unsigned long long)reads_, (unsigned long long)beside_, (unsigned long long)not_beside_,
              (unsigned long long)texels_);
  device_.wait_idle();
  scratch_.destroy();
  for (Side& s : sides_) {
    s.resolved.destroy();
    s.targets.destroy();
    s.given.destroy();
  }
  blitter_.destroy();
  pool_.destroy();
  allocator_.destroy();
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  uint32_t frames = 1000, seed = 1;
  int index = -1;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = std::atoi(argv[++i]);
  }
  g_rng.seed(seed);
  corners(20 * frames);
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf given test";
  ic.surfaces = false;
  std::string error;
  backend::Device device;
  backend::DeviceConfig dc;
  dc.index = index;
  if (!instance.create(ic, &error) || !device.create(instance, dc, &error)) {
    std::printf("FAIL device: %s\n", error.c_str());
    return 2;
  }
  Test(device, seed).run(frames);
  device.destroy();
  instance.destroy();
  std::printf("%s: %llu checks, %d failures\n", g_failures ? "FAIL" : "PASS", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}

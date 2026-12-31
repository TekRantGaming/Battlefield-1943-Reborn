// The picture of a target given to the texture that a resolve would copy it into (docs/r2d/api.md, "A resolve that
// copies nothing").
//
// The console draws into its EDRAM alone. So the game copies all that it reads again: each of its three shadow maps out
// of the same depth surface into a slice of one texture, each step of its glow, the picture that goes to the screen. On
// the host those copies are work for nothing: a tenth of what the card moves in a frame with the smallest shadow maps, a
// third with the largest. Here the target draws where the texture reads:
//
// - A texture whose resolves copy a whole target has up to two pictures (TargetPicture, targets.h), images in the
//   target's format with a layer for each slice. It shows its own image, or one of the two once that one has the newest
//   of every slice.
// - Nothing of a target is needed any more when all of it is cleared, or when a draw fills all of it (fills.h). There
//   (`clear`) the target goes into the layer which the coming copy would fill, one that nobody reads. Which copy comes is
//   known from the frames before: the n-th time that a target begins anew in a frame, the same copy follows each time. It
//   must have been so twice.
// - The copy (`give`): when the target is in that layer, it is there already. When the guess was wrong the copy is made
//   as always, into the texture's own image (`before_copy`).
// - Who draws into a target whose picture a texture shows gets another image for it, with the picture copied (`keep`).
//   Where that happened nothing is given for some seconds.
// - While the newest slices lie in several images, whoever reads the texture asks for all of them in its own image
//   first (`settle`).
//
// So nobody ever reads another picture than the copy would have made. The numbers are the same: D24 becomes a float the
// same way whether the copy's shader reads it or the draw's, and the game reads these textures at the nearest texel. A
// color is given only where the copy writes the format it reads. Does it change red and blue, the picture's view does.
// The copy out of the console's 10 and 16 bit formats also cuts the texels to what those can hold, so that one is not
// given (`How::ranged`).
//
// The two images change places in each frame. An image that is not needed for some seconds, the texture's own or the
// target's, is let go, so that the card holds one image more than without all this. That one is not taken when the
// card has no room for it, and then every copy is made. When the card has room at first and none later, as when another
// program wants some of it, both are given back (`give_back`): each target draws into its own image again from the next
// time on that it begins anew, the copies are made, and an image that nobody reads any more goes.
//
// Not for depth targets of the output's size, since what the features do with the depth of the view knows one image for
// each target, and not for a target with a twin (host MSAA).
//
// BF_RENDER_GIVE (HostSession::create): 0 nothing is given, 1 the depth targets alone give, 2 as without the variable, 3 a
// trial that leaves out what the copy of a 10 or 16 bit format cuts.
//
// Threads: one at a time, the thread of the session.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "card_room.h"
#include "../../backend/backend.h"
#include "blit.h"
#include "resolved_textures.h"
#include "targets.h"

namespace bf::render::draw {

// What is known of the times a target begins anew, and of the copies behind them.
struct GivenNotes {
  struct Copy {
    uint32_t address = 0, format = 0, width = 0, height = 0, slices = 0;  // the texture's key
    bool shadow = false;
    bool swapped = false;
    uint32_t slice = 0;
    uint32_t nth = 0;  // so many copies of the target came before it since then
    bool operator==(const Copy&) const = default;
  };
  struct Place {
    Copy copy;           // the last one before the target began anew the next time
    uint32_t times = 0;  // in a row it was that one, and nothing was drawn into the target behind it
    uint64_t wait = 0;   // nothing is given before this frame
  };
  static constexpr uint32_t kPlaces = 8;
  Place places[kPlaces];  // of the first time in a frame, the second, ...
  uint64_t frame = 0;
  uint32_t clears = 0;    // the times in that frame
  // Since the last one, which was that of places[at]:
  uint32_t at = kPlaces;
  uint32_t copies = 0;
  Copy last;
  bool drawn = false;  // into the target behind the last copy
};

class Given {
 public:
  Given() = default;
  Given(const Given&) = delete;
  Given& operator=(const Given&) = delete;
  ~Given() { destroy(); }

  // Nothing is given before `set_on`. All of these must live as long. `view_gone` is told each view of a picture before
  // it is destroyed, when the card is done with it.
  void create(backend::Device& device, backend::Allocator& allocator, Targets& targets, ResolvedTextures& resolved,
              Blitter& blitter, std::function<void(VkImageView)> view_gone = {});
  // The GPU must be done with everything, and the targets and the textures be destroyed before.
  void destroy();
  // Which targets give their pictures: none, the depth targets, every one whose copy has the same texels, or those too
  // whose copy only cuts them to the range of the console's format (a trial).
  enum Which : uint8_t { kNone, kDepths, kSame, kRanged };
  void set_on(Which which) { which_ = which; }
  bool on() const { return which_ != kNone; }

  // All of `target` is about to be cleared (of a depth target the depth and the stencil), or drawn over (`by_draw`). True:
  // it has another image now. Nothing is recorded.
  bool clear(Target& target, bool by_draw = false);
  // Something else is about to write into `target` or test against it. True: it has another image now, with the same
  // picture; `cmd` must be outside a render pass when a texture shows what it has (needs_keep).
  bool keep(VkCommandBuffer cmd, Target& target);
  static bool needs_keep(const Target& target) {
    return target.away && target.away->layers[target.layer].given;
  }
  // What the copy of a resolve would do.
  struct How {
    bool whole = false;    // all of the target into all of the slice, texel by texel
    bool same = false;     // each texel as it is, but for the two below
    bool ranged = false;   // cut to the range of the console's format
    bool swapped = false;  // red and blue changed
  };
  // A resolve of `source` into `slice` of `texture`. True: the texture has the picture, nothing is to be copied. The
  // target is left sampled, as a copy leaves it.
  bool give(VkCommandBuffer cmd, Target& source, ResolvedTexture& texture, uint32_t slice, const How& how);
  // A copy into `slice` of the texture's own image comes. False: that image was let go and cannot be made again.
  bool before_copy(VkCommandBuffer cmd, ResolvedTexture& texture, uint32_t slice, bool whole);
  // Every slice in the texture's own image. False when there is no memory for it: the texture then stays as it is.
  // Outside a render pass.
  bool settle(VkCommandBuffer cmd, ResolvedTexture& texture);
  // Every target in its own image, with its picture, before some of them get twins. Outside a render pass.
  void home(VkCommandBuffer cmd);

  // The card has no more room: the pictures go as soon as nobody needs them, and none is given for a while.
  void give_back();

  // After a frame whose last submit has `point`. Looks now and then whether the card still has room.
  void end_frame(backend::Queue& queue, uint64_t point);

  struct Stats {
    uint64_t given = 0;    // resolves that copied nothing
    uint64_t copied = 0;   // those of whole targets that had to be copied
    uint64_t kept = 0;     // targets drawn into with a picture that a texture shows
    uint64_t settled = 0;  // slices copied into a texture's own image for a reader
    uint64_t made = 0, freed = 0, refused = 0;  // pictures; refused: no room on the card
    uint64_t back = 0;  // times that there was no more room for those that were there
  };
  const Stats& stats() const { return stats_; }
  uint64_t bytes() const;  // of all pictures

  struct Limits {
    uint64_t wait = 240;         // frames without a guess where the last one was drawn over
    uint64_t tight = 600;        // and for everybody when the card had no room
    uint64_t idle = 120;         // an image that nobody needed for so many frames is let go
    uint64_t spare = 128 << 20;  // the card must have room for this beside both pictures
    uint64_t look = 120;         // so many frames from one look at the card's memory to the next
  };
  Limits limits;  // others for a test

 private:
  bool eligible(const Target& target) const;
  // The target into the layer of `slice` of a picture of the texture. False: it stays where it is.
  bool go(Target& target, const GivenNotes::Copy& copy);
  // The target into its own image, with the picture it has. False: there is no memory for that image.
  bool carry_home(VkCommandBuffer cmd, Target& target);
  std::shared_ptr<TargetPicture> make(const Target& like, ResolvedTexture& texture, bool swapped);
  void free_picture(TargetPicture& picture);
  // What the texture shows, by which layers are given.
  void show(ResolvedTexture& texture);
  void retire(bool all);

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  Targets* targets_ = nullptr;
  ResolvedTextures* resolved_ = nullptr;
  Blitter* blitter_ = nullptr;
  std::function<void(VkImageView)> view_gone_;
  Which which_ = kNone;
  uint64_t tight_ = 0;   // no picture is given before this frame: the card had no room
  CardRoom room_;
  std::vector<std::shared_ptr<TargetPicture>> pictures_;
  struct Gone {
    std::shared_ptr<TargetPicture> picture;
    std::vector<VkFramebuffer> framebuffers;
    backend::Queue* queue = nullptr;
    uint64_t point = 0;
  };
  std::vector<Gone> gone_;
  Stats stats_;
};

}  // namespace bf::render::draw

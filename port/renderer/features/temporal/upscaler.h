// A vendor's temporal upscaler: AMD FSR, Intel XeSS or NVIDIA DLSS, from the library that lies beside the program
// (docs/r2d/temporal.md). A library that is missing, does not run on this card or fails says so and is not asked again.
//
// Vulkan, nothing of the game. A library asks the driver for its own functions, so its calls pass by the calls' thread
// (backend/calls.h): what it records is recorded there, at its place among ours.
#pragma once
#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "../../backend/backend.h"
#include "../../backend/calls.h"
#include "../motion/screen_passes.h"
#include "choice.h"

namespace bf::render::draw {
struct RenderScale;
}

namespace bf::render::features::temporal {

struct UpscaleInputs {
  VkCommandBuffer cmd = VK_NULL_HANDLE;  // outside a render pass
  // The view as it was drawn, in one size: the scene's light, 0.1 m over the distance, and the way from this frame's
  // place to the last one's in pixels. Their use is ScreenUse::kSample.
  motion::ScreenImage color, depth, motion;
  motion::ScreenImage reactive;  // how much of this frame each pixel takes, of the view's size; no image: nothing is said
  motion::ScreenImage output;  // its use is ScreenUse::kStorage
  float jitter[2] = {};        // how far the view lies to the right and down, in its pixels
  bool reset = false;          // no last frame
  float near_plane = 0.1f, far_plane = 6000.0f, fov_y = 1.0f;
  float frame_ms = 16.7f;
  float sharpness = 0.0f;  // 0 to 1, of AMD's own sharpening
};

class Upscaler {
 public:
  virtual ~Upscaler() = default;  // after CallThread::finish
  // False: nothing was recorded, and it is not to be used again. What fails in the calls' thread is told a frame later.
  bool upscale(const UpscaleInputs& in, backend::CallThread& calls, std::string* error) {
    if (const int code = failed_.load(std::memory_order_relaxed)) {
      *error = name_ + " failed (" + std::to_string(code) + ")";
      return false;
    }
    if (!ready(in)) {
      calls.finish();
      if (!prepare(in, error)) return false;
    }
    const auto recorded = [this, in] {
      if (const int code = record(in)) failed_.store(code, std::memory_order_relaxed);
    };
    if (calls.find(in.cmd) >= 0) {
      calls.run(recorded);
    } else {
      recorded();
    }
    return true;
  }
  // Makes what the library needs for these sizes and formats before it is used, on any thread that has the upscaler for
  // itself: only the sizes and formats of `in` count. What `upscale` gets later may still be another one.
  bool warm(const UpscaleInputs& in, std::string* error) { return prepare(in, error); }
  const std::string& name() const { return name_; }  // with its version

 protected:
  virtual bool ready(const UpscaleInputs& in) const = 0;  // for these sizes and formats
  virtual bool prepare(const UpscaleInputs& in, std::string* error) = 0;
  virtual int record(const UpscaleInputs& in) = 0;  // the library's error, or 0
  std::string name_;

 private:
  std::atomic<int> failed_{0};
};

// Null with the reason when the library is not there or does not take the card. The device must outlive it.
std::unique_ptr<Upscaler> make_fsr(backend::Device& device, const Choice& choice, std::string* error);
std::unique_ptr<Upscaler> make_xess(backend::Device& device, std::string* error);
std::unique_ptr<Upscaler> make_dlss(backend::Device& device, std::string* error);
inline std::unique_ptr<Upscaler> make_upscaler(backend::Device& device, const Choice& choice, std::string* error) {
  return choice.maker == Maker::kXess   ? make_xess(device, error)
         : choice.maker == Maker::kDlss ? make_dlss(device, error)
                                        : make_fsr(device, choice, error);
}

// The device extensions that the library of a choice wants (backend::DeviceConfig::more_extensions).
void xess_extensions(VkInstance instance, VkPhysicalDevice card, std::vector<std::string>& out);
void dlss_extensions(VkInstance instance, VkPhysicalDevice card, std::vector<std::string>& out);

// Whether they are there and their makers' own checks say that they run on this card. It loads all libraries, so it is
// asked once for a card (Reborn keeps the answer with the card's name) and never while the game runs. A card in the
// processor is asked too (TekRantGaming, 30 December 2026: the ROG Ally shall have AMD FSR 3.1). There it is steadier than AMD
// FSR 1 and slower (docs/r2d/temporal.md), so it is the player's choice and never comes by itself (UpscalerPays).
struct Runs {
  bool fsr3 = false, fsr4 = false, xess = false, dlss = false;
};
bool xess_runs(backend::Device& device);
bool dlss_runs(backend::Device& device);
inline Runs which_run(backend::Device& device) {
  Choice fsr;
  fsr.maker = Maker::kFsr, fsr.generation = 3;
  Runs runs;
  runs.fsr3 = make_fsr(device, fsr, nullptr) != nullptr;
  fsr.generation = 4;
  runs.fsr4 = make_fsr(device, fsr, nullptr) != nullptr;
  runs.xess = xess_runs(device), runs.dlss = dlss_runs(device);
  return runs;
}

// Whether the chosen upscaler could not run: AMD FSR 1 enlarges the picture then. For any thread.
bool gave_up();
// The change of the upscaler while playing (game/temporal_game.cpp), on the drawing thread between two frames. `open`
// starts the library of the one asked for beside the one that runs, on a thread of its own, since NVIDIA's takes two
// seconds: it is asked at each frame until it says kReady, or kFailed with the reason, and all goes on as it was until
// then. `view` and `picture`: the scales that will be set. Then, with them set in the session, `take`: the old one is
// shut down behind its last frame and the new one begins with an empty history. Also for other sizes of the same one,
// and for none.
enum class Opening { kReady, kStarting, kFailed };
Opening open(const Choice& choice, const draw::RenderScale& view, const draw::RenderScale& picture, std::string* error);
void take(const Choice& choice);
void settle();          // waits for that thread, before the device goes
Choice running();       // the one asked for last, also after it gave up
uint64_t ran();         // the frames since then
std::string failure();  // why it gave up

// The folder that holds the libraries: that of the program, or for a test BF_TEMPORAL_LIBRARIES. Empty: not known.
std::filesystem::path libraries_folder();

}  // namespace bf::render::features::temporal

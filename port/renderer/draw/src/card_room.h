// Whether the card is full, for the thread that draws: what it may ask the system without ever waiting for the answer (Device::ask_memory).
// One for each who looks. One thread at a time.
#pragma once

#include <chrono>
#include <cstdint>

#include "../../backend/backend.h"

namespace bf::render::draw {

class CardRoom {
 public:
  enum class Word { kRoom, kNone, kLater };  // kLater: the system has not said it yet

  void set(const backend::Device* device, const backend::Allocator* allocator) {
    *this = CardRoom();
    device_ = device, allocator_ = allocator;
  }

  // For something that only saves time: whether `bytes` more leave `spare` free. By an answer to a question of the last second, and what our own
  // memory has grown by since that question counts as used. Where the driver does not say what is used, only what is little for the card.
  Word room(uint64_t bytes, uint64_t spare) {
    const Clock::time_point now = Clock::now();
    take();
    if (!question_ && (!known_ || now - of_ > kFresh)) {
      asked_at_ = now, asked_held_ = held();
      question_ = device_->ask_memory();
      take();
    }
    if (!known_ || now - of_ > kOldest) return Word::kLater;
    if (!card_.budget) return bytes > card_.heap / 16 ? Word::kNone : Word::kRoom;
    const uint64_t now_held = held(), more = now_held > held_ ? now_held - held_ : 0;
    return card_.used + more + bytes + spare > card_.budget ? Word::kNone : Word::kRoom;
  }

  // At the end of each frame: whether the card is over what the system lets us have. True once in `every` frames at most. The question is asked ten
  // frames before the look, so near that the answer knows what the last look gave back. While the system lets it stand the look waits for it: no
  // answer to an older question counts, and none counts twice. After frames without a call it asks anew.
  bool over(uint64_t frame, uint64_t every) {
    if (frame != seen_ + 1) look_ = 0;
    seen_ = frame;
    if (!look_ && frame + kAhead >= looked_ + every) look_ = device_->ask_memory(), look_at_ = frame + kAhead;
    backend::CardMemory card;
    if (!look_ || frame < look_at_ || !device_->memory_said(look_, card)) return false;
    look_ = 0, looked_ = frame, said_ = card;
    return card.over();
  }

  // What the last look that took place was told.
  const backend::CardMemory& said() const { return said_; }

 private:
  using Clock = std::chrono::steady_clock;
  static constexpr uint64_t kAhead = 10;                                       // frames
  static constexpr std::chrono::milliseconds kFresh{250}, kOldest{1000};

  uint64_t held() const { return allocator_->stats().block_bytes; }
  void take() {
    if (!question_ || !device_->memory_said(question_, card_)) return;
    question_ = 0, known_ = true, of_ = asked_at_, held_ = asked_held_;
  }

  const backend::Device* device_ = nullptr;
  const backend::Allocator* allocator_ = nullptr;
  uint64_t question_ = 0;  // room's, that has no answer yet
  Clock::time_point asked_at_, of_;
  uint64_t asked_held_ = 0, held_ = 0;  // what we held when the question was asked
  bool known_ = false;
  backend::CardMemory card_;
  backend::CardMemory said_;
  uint64_t look_ = 0, look_at_ = 0, looked_ = 0, seen_ = 0;  // over's: its question, the frames of the next look, the last look and the last call
};

}  // namespace bf::render::draw

// NativeXRenderer - GPU time of a span of commands (internal, D803): a duration query around each span, read when the
// query is reused kQueries spans later (never waited for). Without duration queries on the device it measures nothing.

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>

#include "DeviceContext.h"
#include "Query.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"

namespace native_x_renderer {

class GpuSpan {
 public:
  void Begin(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context, const char* name) {
    if (failed_ || active_ || !device || !context) return;
    if (!queries_[0]) {
      if (device->GetDeviceInfo().Features.DurationQueries != Diligent::DEVICE_FEATURE_STATE_ENABLED) {
        failed_ = true;
        return;
      }
      for (auto& query : queries_) {
        Diligent::QueryDesc desc;
        desc.Name = name;
        desc.Type = Diligent::QUERY_TYPE_DURATION;
        device->CreateQuery(desc, &query);
        if (!query) {
          failed_ = true;
          return;
        }
      }
    }
    if (pending_[index_]) {
      Diligent::QueryDataDuration data;
      if (queries_[index_]->GetData(&data, sizeof(data), true) && data.Frequency) {
        const double ms = double(data.Duration) * 1000.0 / double(data.Frequency);
        total_ms_ += ms;
        max_ms_ = std::max(max_ms_, ms);
        ++spans_;
      } else {
        ++late_;
      }
      pending_[index_] = false;
    }
    context->BeginQuery(queries_[index_]);
    active_ = true;
  }
  void End(Diligent::IDeviceContext* context) {
    if (!active_) return;
    context->EndQuery(queries_[index_]);
    pending_[index_] = true;
    index_ = (index_ + 1) % kQueries;
    active_ = false;
  }
  struct Result {
    double average_ms = 0, max_ms = 0;
    uint32_t spans = 0, late = 0;
  };
  // Since the last call.
  Result Take() {
    Result r{spans_ ? total_ms_ / spans_ : 0.0, max_ms_, spans_, late_};
    total_ms_ = max_ms_ = 0;
    spans_ = late_ = 0;
    return r;
  }

 private:
  static constexpr uint32_t kQueries = 16;
  std::array<Diligent::RefCntAutoPtr<Diligent::IQuery>, kQueries> queries_;
  std::array<bool, kQueries> pending_{};
  uint32_t index_ = 0;
  bool active_ = false, failed_ = false;
  double total_ms_ = 0, max_ms_ = 0;
  uint32_t spans_ = 0, late_ = 0;
};

// GPU timestamps at a frame's marks (D803), for the log: per frame up to kMarks marks in order, each frame's read
// kFrames frames later (never waited for). Mark `index` may be skipped in a frame; a span is measured from the last
// mark before it. Average milliseconds between consecutive marks since the last Take.
class GpuMarks {
 public:
  static constexpr uint32_t kMarks = 8;
  void Mark(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context, uint32_t index) {
    if (!on_ || failed_ || index >= kMarks || !device || !context) return;
    Frame& f = frames_[frame_];
    if (!f.queries[index]) {
      if (device->GetDeviceInfo().Features.TimestampQueries != Diligent::DEVICE_FEATURE_STATE_ENABLED) {
        failed_ = true;
        return;
      }
      Diligent::QueryDesc desc;
      desc.Name = "NativeXRenderer frame mark";
      desc.Type = Diligent::QUERY_TYPE_TIMESTAMP;
      device->CreateQuery(desc, &f.queries[index]);
      if (!f.queries[index]) {
        failed_ = true;
        return;
      }
    }
    if (f.written & (1u << index)) return;  // once a frame
    context->EndQuery(f.queries[index]);
    f.written |= 1u << index;
  }
  // At the frame's end: reads the frame kFrames back and starts the next.
  void EndFrame() {
    if (failed_) return;
    frame_ = (frame_ + 1) % kFrames;
    Frame& f = frames_[frame_];
    if (f.written) {
      uint64_t ticks[kMarks] = {};
      uint64_t frequency = 0;
      bool ok = true;
      for (uint32_t i = 0; i < kMarks && ok; ++i) {
        if (!(f.written & (1u << i))) continue;
        Diligent::QueryDataTimestamp data;
        if (!f.queries[i]->GetData(&data, sizeof(data), true) || !data.Frequency) ok = false;
        ticks[i] = data.Counter, frequency = data.Frequency;
      }
      if (ok && frequency) {
        // NXR_GPU_FRAME_TIMES (D808, tests): each frame's first and last mark on the GPU's clock, in ms, one line a
        // frame: the frames' pacing as the GPU finished them (what the display gets), beside the CPU's.
        if (log_) {
          int first = -1, final = -1;
          for (uint32_t i = 0; i < kMarks; ++i)
            if (f.written & (1u << i)) final = int(i), first = first < 0 ? int(i) : first;
          std::fprintf(log_, "%.4f %.4f\n", double(ticks[first]) * 1000.0 / double(frequency),
                       double(ticks[final]) * 1000.0 / double(frequency));
        }
        int last = -1;
        for (uint32_t i = 0; i < kMarks; ++i) {
          if (!(f.written & (1u << i))) continue;
          if (last >= 0 && ticks[i] >= ticks[last]) {
            span_ms_[i] += double(ticks[i] - ticks[last]) * 1000.0 / double(frequency);
            ++span_count_[i];
          }
          last = int(i);
        }
        ++frames_read_;
      } else {
        ++late_;
      }
      f.written = 0;
    }
  }
  struct Result {
    double ms[kMarks] = {};  // average ms from the mark before to mark i, over the frames that had both
    uint32_t frames = 0, late = 0;
  };
  Result Take() {
    Result r;
    for (uint32_t i = 0; i < kMarks; ++i) r.ms[i] = span_count_[i] ? span_ms_[i] / span_count_[i] : 0.0;
    r.frames = frames_read_, r.late = late_;
    span_ms_ = {};
    span_count_ = {};
    frames_read_ = late_ = 0;
    return r;
  }

  // Tests (D808): every frame's GPU times into this file (NXR_GPU_FRAME_TIMES).
  void SetLog(std::FILE* log) { log_ = log; }
  // Marks written only while on (D815: while a temporal upscaler runs, or a test asks; plain antialiasing writes none,
  // as in 0.4.7.1). Frames already marked are still read.
  void SetOn(bool on) { on_ = on; }

 private:
  std::FILE* log_ = nullptr;
  bool on_ = true;
  static constexpr uint32_t kFrames = 8;
  struct Frame {
    std::array<Diligent::RefCntAutoPtr<Diligent::IQuery>, kMarks> queries;
    uint32_t written = 0;
  };
  std::array<Frame, kFrames> frames_;
  uint32_t frame_ = 0;
  bool failed_ = false;
  std::array<double, kMarks> span_ms_{};
  std::array<uint32_t, kMarks> span_count_{};
  uint32_t frames_read_ = 0, late_ = 0;
};

}  // namespace native_x_renderer

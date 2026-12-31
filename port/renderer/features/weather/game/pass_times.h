// BF_RENDER_PASSES=1, for a measurement: what each pass of the weather takes on the card, by name, in a match. A line in the
// log for every 600 frames. Each pass is timed by itself, with the card waiting in between, so all of them together are
// a little more than the parts' own times.
#pragma once

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include "../common.h"
#include "../gfx/gfx.h"

namespace bf::render::weather {

class PassTimes {
 public:
  static void frame(gfx::IRenderDevice& device, gfx::IDeviceContext& context) {
    static const char* const asked = std::getenv("BF_RENDER_PASSES");
    if (!asked || *asked != '1') return;
    static PassTimes& all = *new PassTimes;  // (left to the program's end: the device goes before)
    all.step(device, context);
  }

 private:
  struct Row {
    std::vector<gfx::RefCntAutoPtr<gfx::IQuery>> queries;  // one for each time it comes in a frame
    size_t used = 0;
    double sum = 0.0;
  };

  void step(gfx::IRenderDevice& device, gfx::IDeviceContext& context) {
    if (context_ != &context) {
      context_ = &context, rows_.clear(), open_ = nullptr, frames_ = 0;
      context.set_watch([this, &device](const char* name, uint32_t width, uint32_t height, bool before) {
        if (!before) {
          if (open_) context_->EndQuery(open_);
          open_ = nullptr;
          return;
        }
        Row& row = rows_[std::string(name) + (width ? " " + std::to_string(width) + " x " + std::to_string(height) : "")];
        if (row.used == row.queries.size()) {
          gfx::QueryDesc d;
          d.Name = "pass time", d.Type = gfx::QUERY_TYPE_DURATION;
          row.queries.emplace_back();
          device.CreateQuery(d, &row.queries.back());
        }
        open_ = row.queries[row.used++];
        context_->BeginQuery(open_);
      });
    }
    for (auto& [name, row] : rows_) {
      for (size_t i = 0; i < row.used; ++i) {
        gfx::QueryDataDuration data;
        if (row.queries[i]->GetData(&data, sizeof(data)) && data.Frequency) row.sum += double(data.Duration) * 1000.0 / double(data.Frequency);
      }
      row.used = 0;
    }
    if (++frames_ < 600) return;
    std::vector<std::pair<double, std::string>> order;
    for (auto& [name, row] : rows_) order.emplace_back(row.sum / frames_, name), row.sum = 0.0;
    std::sort(order.rbegin(), order.rend());
    std::string line = "the passes' ms a frame:";
    char one[160];
    for (const auto& [ms, name] : order)
      if (ms >= 0.004) std::snprintf(one, sizeof(one), " %.3f %s;", ms, name.c_str()), line += one;
    say("{}", line);
    frames_ = 0;
  }

  gfx::IDeviceContext* context_ = nullptr;
  gfx::IQuery* open_ = nullptr;
  std::map<std::string, Row> rows_;
  int frames_ = 0;
};

}  // namespace bf::render::weather

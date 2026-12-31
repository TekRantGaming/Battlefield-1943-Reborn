// The benchmark's results (benchmark_report.h): statistics, the report's files, reading one back, comparing two.

#include "benchmark_report.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <locale>
#include <memory>
#include <numeric>
#include <sstream>

namespace bf1943::benchmark {

// ------------------------------------------------------------------------------------------- the frame statistics

FrameStats Summarize(std::span<const float> frame_ms) {
  std::vector<double> v;
  v.reserve(frame_ms.size());
  for (float ms : frame_ms)
    if (std::isfinite(ms) && ms > 0) v.push_back(ms);
  FrameStats s;
  if (v.empty()) return s;
  s.count = v.size();
  const double sum = std::accumulate(v.begin(), v.end(), 0.0);
  s.seconds = sum / 1000.0;
  s.average_fps = 1000.0 * double(s.count) / sum;
  std::sort(v.begin(), v.end());
  auto slowest_mean = [&](size_t n) {
    n = std::clamp<size_t>(n, 1, v.size());
    return std::accumulate(v.end() - ptrdiff_t(n), v.end(), 0.0) / double(n);
  };
  s.low1_fps = 1000.0 / slowest_mean((v.size() + 99) / 100);
  s.low01_fps = 1000.0 / slowest_mean((v.size() + 999) / 1000);
  auto rank = [&](double p) { return v[std::min(v.size() - 1, size_t(std::ceil(double(v.size()) * p)) - (p > 0 ? 1 : 0))]; };
  s.p50_ms = rank(0.50), s.p95_ms = rank(0.95), s.p99_ms = rank(0.99);
  s.worst_ms = v.back();
  s.stutters = uint64_t(v.end() - std::upper_bound(v.begin(), v.end(), kStutterMs));
  return s;
}

Limit LimitOf(const FrameStats& f, const Counters& c, double cap_fps) {
  if (f.count == 0 || f.average_fps <= 0) return Limit::kUnknown;
  if (cap_fps > 0 && f.average_fps >= cap_fps * 0.97) return Limit::kCapped;
  if (c.gpu_frame_ms <= 0) return Limit::kUnknown;
  const double frame_ms = 1000.0 / f.average_fps;
  // The GPU busy for most of each frame: it is what the frame waits for. Well under: the processors (the game's own
  // work, the renderer's thread, the driver) are.
  if (c.gpu_frame_ms >= frame_ms * 0.85) return Limit::kGpu;
  return Limit::kCpu;
}

const char* LimitId(Limit l) {
  switch (l) {
    case Limit::kGpu: return "gpu";
    case Limit::kCpu: return "cpu";
    case Limit::kCapped: return "capped";
    default: return "unknown";
  }
}

const char* ConfidenceId(Confidence c) {
  switch (c) {
    case Confidence::kHigh: return "high";
    case Confidence::kMedium: return "medium";
    case Confidence::kLow: return "low";
    default: return "one_pass";
  }
}

double Median(std::vector<double> v) {
  v.erase(std::remove_if(v.begin(), v.end(), [](double x) { return !std::isfinite(x) || x <= 0; }), v.end());
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  const size_t n = v.size();
  return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

double SpreadPercent(const std::vector<double>& values) {
  std::vector<double> v;
  for (double x : values)
    if (std::isfinite(x) && x > 0) v.push_back(x);
  if (v.size() < 2) return 0;
  const auto [lo, hi] = std::minmax_element(v.begin(), v.end());
  const double m = Median(v);
  return m > 0 ? (*hi - *lo) / m * 100.0 : 0;
}

Confidence ConfidenceFor(size_t passes, double spread) {
  if (passes < 2) return Confidence::kOnePass;
  if (spread <= 3) return Confidence::kHigh;
  if (spread <= 6) return Confidence::kMedium;
  return Confidence::kLow;
}

double FeatureCost::CostMs() const {
  if (!measured) return 0;
  if (on_gpu_ms >= 0 && off_gpu_ms >= 0) return on_gpu_ms - off_gpu_ms;
  if (on_fps > 0 && off_fps > 0) return 1000.0 / on_fps - 1000.0 / off_fps;
  return 0;
}

const Summary* Report::Find(const std::string& id) const {
  for (const Summary& s : summaries)
    if (s.id == id) return &s;
  return nullptr;
}

namespace {

// Every scope of a pass in timeline order: the whole pass, then each section, its scenes, their shots.
void Walk(const Scope& s, int depth, std::vector<std::pair<const Scope*, int>>& out) {
  out.push_back({&s, depth});
  for (const Scope& c : s.children) Walk(c, depth + 1, out);
}
std::vector<std::pair<const Scope*, int>> Scopes(const Pass& p) {
  std::vector<std::pair<const Scope*, int>> out;
  out.push_back({&p.total, 0});
  for (const Scope& s : p.sections) Walk(s, 1, out);
  return out;
}

}  // namespace

void Summarize(Report& r) {
  r.summaries.clear();
  if (r.pass_results.empty()) return;
  // The ids in the first pass's order; every pass has the same timeline.
  for (const auto& [scope, depth] : Scopes(r.pass_results.front())) {
    (void)depth;
    Summary s;
    s.id = scope->id, s.title = scope->title, s.version = scope->version;
    std::vector<double> avg, low1, low01, p50, p95, p99, worst, secs, count, stut, gpu;
    uint64_t pipelines = 0;
    std::map<std::string, int> limits;
    for (const Pass& p : r.pass_results)
      for (const auto& [other, d] : Scopes(p)) {
        (void)d;
        if (other->id != s.id || other->frames.count == 0) continue;
        const FrameStats& f = other->frames;
        avg.push_back(f.average_fps), low1.push_back(f.low1_fps), low01.push_back(f.low01_fps);
        p50.push_back(f.p50_ms), p95.push_back(f.p95_ms), p99.push_back(f.p99_ms), worst.push_back(f.worst_ms);
        secs.push_back(f.seconds), count.push_back(double(f.count)), stut.push_back(double(f.stutters) + 1);
        gpu.push_back(other->counters.gpu_frame_ms);
        pipelines += other->counters.pipelines;
        s.busy = s.busy || other->counters.Busy();
        ++limits[other->limit];
      }
    if (avg.empty()) {
      r.summaries.push_back(s);
      continue;
    }
    FrameStats& m = s.median;
    m.average_fps = Median(avg), m.low1_fps = Median(low1), m.low01_fps = Median(low01);
    m.p50_ms = Median(p50), m.p95_ms = Median(p95), m.p99_ms = Median(p99), m.worst_ms = Median(worst);
    m.seconds = Median(secs), m.count = uint64_t(Median(count));
    m.stutters = uint64_t(std::max(0.0, Median(stut) - 1));  // +1 above: Median leaves zeros out
    s.spread = SpreadPercent(avg);
    s.confidence = ConfidenceFor(avg.size(), s.spread);
    const double g = Median(gpu);
    s.gpu_frame_ms = g > 0 ? g : -1;
    s.pipelines = pipelines;
    int most = 0;
    for (const auto& [id, n] : limits)
      if (n > most) most = n, s.limit = id;
    r.summaries.push_back(s);
  }
}

// ------------------------------------------------------------------------------------------------- JSON out

namespace {

std::string Escape(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 2);
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char b[8];
          std::snprintf(b, sizeof(b), "\\u%04x", c);
          out += b;
        } else {
          out += char(c);
        }
    }
  }
  return out;
}

std::string Num(double v) {
  if (!std::isfinite(v)) return "null";
  char b[40];
  std::snprintf(b, sizeof(b), "%.4f", v);
  // Trailing zeros off (a smaller file, the same value).
  std::string s = b;
  if (s.find('.') != std::string::npos) {
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
  }
  return s == "-0" ? "0" : s;
}

class Writer {
 public:
  std::string out;
  void Open(char c) { Sep(), out += c, first_ = true; }
  void Close(char c) { out += c, first_ = false; }
  void Key(const char* k) { Sep(), out += '"', out += k, out += "\":", first_ = true; }
  void Str(const std::string& s) { Sep(), out += '"', out += Escape(s), out += '"'; }
  void Number(double v) { Sep(), out += Num(v); }
  void Int(uint64_t v) { Sep(), out += std::to_string(v); }
  void Bool(bool v) { Sep(), out += v ? "true" : "false"; }
  void KStr(const char* k, const std::string& v) { Key(k), Str(v); }
  void KNum(const char* k, double v) { Key(k), Number(v); }
  void KInt(const char* k, uint64_t v) { Key(k), Int(v); }
  void KBool(const char* k, bool v) { Key(k), Bool(v); }

 private:
  void Sep() {
    if (!first_) out += ',';
    first_ = false;
  }
  bool first_ = true;
};

void WriteFrames(Writer& w, const FrameStats& f) {
  w.Key("frames");
  w.Open('{');
  w.KInt("count", f.count), w.KNum("seconds", f.seconds), w.KNum("average_fps", f.average_fps);
  w.KNum("low1_fps", f.low1_fps), w.KNum("low01_fps", f.low01_fps), w.KNum("p50_ms", f.p50_ms);
  w.KNum("p95_ms", f.p95_ms), w.KNum("p99_ms", f.p99_ms), w.KNum("worst_ms", f.worst_ms), w.KInt("stutters", f.stutters);
  w.Close('}');
}

void WriteScope(Writer& w, const Scope& s) {
  w.Open('{');
  w.KStr("id", s.id), w.KStr("title", s.title), w.KInt("version", uint64_t(s.version)), w.KStr("limit", s.limit);
  WriteFrames(w, s.frames);
  const Counters& c = s.counters;
  w.Key("counters");
  w.Open('{');
  w.KNum("gpu_frame_ms", c.gpu_frame_ms), w.KNum("cpu_game", c.cpu_game), w.KNum("cpu_server", c.cpu_server);
  w.KNum("cpu_other", c.cpu_other), w.KNum("gpu_load", c.gpu_load), w.KNum("gpu_other", c.gpu_other);
  w.KNum("vram_mib", c.vram_mib), w.KNum("ram_mib", c.ram_mib), w.KNum("gpu_clock_mhz", c.gpu_clock_mhz);
  w.KNum("gpu_temp_c", c.gpu_temp_c), w.KNum("burst_s", c.burst_s), w.KInt("pipelines", c.pipelines);
  w.KBool("busy", c.Busy());
  w.Key("gpu_passes");
  w.Open('{');
  for (const auto& [name, ms] : c.gpu_passes) w.KNum(name.c_str(), ms);
  w.Close('}');
  w.Close('}');
  w.Key("children");
  w.Open('[');
  for (const Scope& child : s.children) WriteScope(w, child);
  w.Close(']');
  w.Close('}');
}

}  // namespace

std::string ToJson(const Report& r) {
  Writer w;
  w.Open('{');
  w.KInt("schema", uint64_t(r.schema));
  w.KStr("kind", "1943-reborn-benchmark");
  w.KStr("started", r.started), w.KStr("folder", r.folder), w.KNum("duration_s", r.duration_s);
  w.KBool("complete", r.complete);
  w.Key("build");
  w.Open('{');
  w.KStr("version", r.version), w.KStr("commit", r.commit), w.KBool("dirty", r.dirty), w.KStr("kind", r.build_kind);
  w.Close('}');
  w.Key("pc");
  w.Open('{');
  w.KStr("cpu", r.cpu), w.KStr("gpu", r.gpu), w.KStr("driver", r.driver), w.KStr("os", r.os), w.KStr("api", r.api);
  w.KNum("ram_gib", r.ram_gib), w.KInt("cores", uint64_t(r.cores)), w.KInt("threads", uint64_t(r.threads));
  w.Close('}');
  w.Key("display");
  w.Open('{');
  w.KInt("output_w", uint64_t(r.output_w)), w.KInt("output_h", uint64_t(r.output_h));
  w.KInt("render_w", uint64_t(r.render_w)), w.KInt("render_h", uint64_t(r.render_h));
  w.KStr("upscaler", r.upscaler), w.KStr("preset", r.preset), w.KNum("refresh_hz", r.refresh_hz);
  w.KNum("cap_fps", r.cap_fps), w.KBool("vsync", r.vsync);
  w.Close('}');
  w.Key("settings");
  w.Open('{');
  for (const auto& [k, v] : r.settings) w.KStr(k.c_str(), v);
  w.Close('}');
  w.Key("options");
  w.Open('{');
  w.Key("sections");
  w.Open('[');
  for (const std::string& s : r.sections) w.Str(s);
  w.Close(']');
  w.KInt("passes", uint64_t(r.passes)), w.KBool("keep_limit", r.keep_limit);
  w.Close('}');
  w.Key("summaries");
  w.Open('[');
  for (const Summary& s : r.summaries) {
    w.Open('{');
    w.KStr("id", s.id), w.KStr("title", s.title), w.KInt("version", uint64_t(s.version));
    WriteFrames(w, s.median);
    w.KNum("spread", s.spread), w.KStr("confidence", ConfidenceId(s.confidence)), w.KBool("busy", s.busy);
    w.KStr("limit", s.limit), w.KNum("gpu_frame_ms", s.gpu_frame_ms), w.KInt("pipelines", s.pipelines);
    w.Close('}');
  }
  w.Close(']');
  w.Key("features");
  w.Open('[');
  for (const FeatureCost& f : r.features) {
    w.Open('{');
    w.KStr("id", f.id), w.KStr("title", f.title), w.KBool("measured", f.measured), w.KStr("why", f.why);
    w.KNum("on_fps", f.on_fps), w.KNum("off_fps", f.off_fps), w.KNum("on_gpu_ms", f.on_gpu_ms);
    w.KNum("off_gpu_ms", f.off_gpu_ms), w.KNum("cost_ms", f.CostMs());
    w.Close('}');
  }
  w.Close(']');
  w.Key("notes");
  w.Open('[');
  for (const std::string& n : r.notes) w.Str(n);
  w.Close(']');
  w.Key("passes");
  w.Open('[');
  for (const Pass& p : r.pass_results) {
    w.Open('{');
    w.KInt("number", uint64_t(p.number));
    w.Key("total");
    WriteScope(w, p.total);
    w.Key("sections");
    w.Open('[');
    for (const Scope& s : p.sections) WriteScope(w, s);
    w.Close(']');
    w.Close('}');
  }
  w.Close(']');
  w.Close('}');
  return w.out + "\n";
}

// -------------------------------------------------------------------------------------------------- JSON in

namespace {

struct Value {
  enum Type { kNull, kBool, kNumber, kString, kArray, kObject } type = kNull;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<Value> items;
  // An object's fields as two lists, names and values (a std::pair of the still incomplete Value is refused by
  // libstdc++; a vector of it is allowed since C++17).
  std::vector<std::string> names;
  std::vector<Value> fields;
  const Value* Get(const char* key) const {
    for (size_t i = 0; i < names.size() && i < fields.size(); ++i)
      if (names[i] == key) return &fields[i];
    return nullptr;
  }
  double Num(const char* key, double fallback = 0) const {
    const Value* v = Get(key);
    return v && v->type == kNumber ? v->n : v && v->type == kNull ? -1 : fallback;
  }
  std::string Str(const char* key) const {
    const Value* v = Get(key);
    return v && v->type == kString ? v->s : std::string();
  }
  bool Bool(const char* key) const {
    const Value* v = Get(key);
    return v && v->type == kBool && v->b;
  }
};

class Parser {
 public:
  explicit Parser(const std::string& t) : t_(t) {}
  bool Parse(Value& out, std::string* error) {
    const bool ok = ParseValue(out, 0);
    Space();
    if (ok && i_ == t_.size()) return true;
    if (error) *error = "not a report (at byte " + std::to_string(i_) + ")";
    return false;
  }

 private:
  void Space() {
    while (i_ < t_.size() && (t_[i_] == ' ' || t_[i_] == '\n' || t_[i_] == '\r' || t_[i_] == '\t')) ++i_;
  }
  bool Lit(const char* w) {
    const size_t n = std::strlen(w);
    if (t_.compare(i_, n, w) != 0) return false;
    i_ += n;
    return true;
  }
  bool ParseString(std::string& out) {
    if (i_ >= t_.size() || t_[i_] != '"') return false;
    ++i_;
    while (i_ < t_.size() && t_[i_] != '"') {
      char c = t_[i_++];
      if (c == '\\') {
        if (i_ >= t_.size()) return false;
        const char e = t_[i_++];
        switch (e) {
          case 'n': out += '\n'; break;
          case 'r': out += '\r'; break;
          case 't': out += '\t'; break;
          case 'b': out += '\b'; break;
          case 'f': out += '\f'; break;
          case 'u': {
            if (i_ + 4 > t_.size()) return false;
            const unsigned code = unsigned(std::strtoul(t_.substr(i_, 4).c_str(), nullptr, 16));
            i_ += 4;
            // UTF-8 (the basic plane; ours writes only control characters this way).
            if (code < 0x80) out += char(code);
            else if (code < 0x800) out += char(0xC0 | (code >> 6)), out += char(0x80 | (code & 0x3F));
            else out += char(0xE0 | (code >> 12)), out += char(0x80 | ((code >> 6) & 0x3F)), out += char(0x80 | (code & 0x3F));
            break;
          }
          default: out += e;
        }
      } else {
        out += c;
      }
    }
    if (i_ >= t_.size()) return false;
    ++i_;
    return true;
  }
  bool ParseValue(Value& v, int depth) {
    if (depth > 64) return false;
    Space();
    if (i_ >= t_.size()) return false;
    const char c = t_[i_];
    if (c == '{') {
      v.type = Value::kObject;
      ++i_;
      Space();
      if (i_ < t_.size() && t_[i_] == '}') return ++i_, true;
      while (true) {
        Space();
        std::string key;
        if (!ParseString(key)) return false;
        Space();
        if (i_ >= t_.size() || t_[i_] != ':') return false;
        ++i_;
        Value item;
        if (!ParseValue(item, depth + 1)) return false;
        v.names.push_back(std::move(key)), v.fields.push_back(std::move(item));
        Space();
        if (i_ < t_.size() && t_[i_] == ',') { ++i_; continue; }
        if (i_ < t_.size() && t_[i_] == '}') return ++i_, true;
        return false;
      }
    }
    if (c == '[') {
      v.type = Value::kArray;
      ++i_;
      Space();
      if (i_ < t_.size() && t_[i_] == ']') return ++i_, true;
      while (true) {
        Value item;
        if (!ParseValue(item, depth + 1)) return false;
        v.items.push_back(std::move(item));
        Space();
        if (i_ < t_.size() && t_[i_] == ',') { ++i_; continue; }
        if (i_ < t_.size() && t_[i_] == ']') return ++i_, true;
        return false;
      }
    }
    if (c == '"') return v.type = Value::kString, ParseString(v.s);
    if (Lit("true")) return v.type = Value::kBool, v.b = true, true;
    if (Lit("false")) return v.type = Value::kBool, v.b = false, true;
    if (Lit("null")) return v.type = Value::kNull, true;
    const char* start = t_.c_str() + i_;
    char* end = nullptr;
    v.n = std::strtod(start, &end);
    if (end == start) return false;
    i_ += size_t(end - start);
    v.type = Value::kNumber;
    return std::isfinite(v.n);
  }
  const std::string& t_;
  size_t i_ = 0;
};

void ReadFrames(const Value* v, FrameStats& f) {
  if (!v) return;
  f.count = uint64_t(std::max(0.0, v->Num("count"))), f.seconds = v->Num("seconds");
  f.average_fps = v->Num("average_fps"), f.low1_fps = v->Num("low1_fps"), f.low01_fps = v->Num("low01_fps");
  f.p50_ms = v->Num("p50_ms"), f.p95_ms = v->Num("p95_ms"), f.p99_ms = v->Num("p99_ms"), f.worst_ms = v->Num("worst_ms");
  f.stutters = uint64_t(std::max(0.0, v->Num("stutters")));
}

void ReadScope(const Value& v, Scope& s, int depth) {
  s.id = v.Str("id"), s.title = v.Str("title"), s.version = int(v.Num("version", 1)), s.limit = v.Str("limit");
  ReadFrames(v.Get("frames"), s.frames);
  if (const Value* c = v.Get("counters")) {
    Counters& k = s.counters;
    k.gpu_frame_ms = c->Num("gpu_frame_ms", -1), k.cpu_game = c->Num("cpu_game", -1);
    k.cpu_server = c->Num("cpu_server", -1), k.cpu_other = c->Num("cpu_other", -1), k.gpu_load = c->Num("gpu_load", -1);
    k.gpu_other = c->Num("gpu_other", -1), k.vram_mib = c->Num("vram_mib", -1), k.ram_mib = c->Num("ram_mib", -1);
    k.gpu_clock_mhz = c->Num("gpu_clock_mhz", -1), k.gpu_temp_c = c->Num("gpu_temp_c", -1);
    k.burst_s = c->Num("burst_s", 0);
    k.pipelines = uint64_t(std::max(0.0, c->Num("pipelines")));
    if (const Value* p = c->Get("gpu_passes"))
      for (size_t i = 0; i < p->names.size() && i < p->fields.size(); ++i)
        if (p->fields[i].type == Value::kNumber) k.gpu_passes.emplace_back(p->names[i], p->fields[i].n);
  }
  if (const Value* ch = v.Get("children"); ch && depth < 8)
    for (const Value& item : ch->items) ReadScope(item, s.children.emplace_back(), depth + 1);
}

Confidence ConfidenceFromId(const std::string& id) {
  return id == "high" ? Confidence::kHigh : id == "medium" ? Confidence::kMedium : id == "low" ? Confidence::kLow
                                                                                                : Confidence::kOnePass;
}

}  // namespace

std::optional<Report> FromJson(const std::string& text, std::string* error) {
  Value root;
  if (!Parser(text).Parse(root, error)) return std::nullopt;
  if (root.type != Value::kObject || root.Str("kind") != "1943-reborn-benchmark") {
    if (error) *error = "not a 1943 Reborn benchmark report";
    return std::nullopt;
  }
  Report r;
  r.schema = int(root.Num("schema"));
  if (r.schema < 1 || r.schema > kSchema) {
    if (error) *error = "a report from a newer build (schema " + std::to_string(r.schema) + ")";
    return std::nullopt;
  }
  r.started = root.Str("started"), r.folder = root.Str("folder"), r.duration_s = root.Num("duration_s");
  r.complete = root.Bool("complete");
  if (const Value* b = root.Get("build"))
    r.version = b->Str("version"), r.commit = b->Str("commit"), r.dirty = b->Bool("dirty"), r.build_kind = b->Str("kind");
  if (const Value* p = root.Get("pc")) {
    r.cpu = p->Str("cpu"), r.gpu = p->Str("gpu"), r.driver = p->Str("driver"), r.os = p->Str("os"), r.api = p->Str("api");
    r.ram_gib = p->Num("ram_gib"), r.cores = int(p->Num("cores")), r.threads = int(p->Num("threads"));
  }
  if (const Value* d = root.Get("display")) {
    r.output_w = int(d->Num("output_w")), r.output_h = int(d->Num("output_h"));
    r.render_w = int(d->Num("render_w")), r.render_h = int(d->Num("render_h"));
    r.upscaler = d->Str("upscaler"), r.preset = d->Str("preset"), r.refresh_hz = d->Num("refresh_hz");
    r.cap_fps = d->Num("cap_fps"), r.vsync = d->Bool("vsync");
  }
  if (const Value* s = root.Get("settings"))
    for (size_t i = 0; i < s->names.size() && i < s->fields.size(); ++i)
      if (s->fields[i].type == Value::kString) r.settings[s->names[i]] = s->fields[i].s;
  if (const Value* o = root.Get("options")) {
    if (const Value* s = o->Get("sections"))
      for (const Value& item : s->items) r.sections.push_back(item.s);
    r.passes = int(o->Num("passes", 1)), r.keep_limit = o->Bool("keep_limit");
  }
  if (const Value* s = root.Get("summaries"))
    for (const Value& item : s->items) {
      Summary m;
      m.id = item.Str("id"), m.title = item.Str("title"), m.version = int(item.Num("version", 1));
      ReadFrames(item.Get("frames"), m.median);
      m.spread = item.Num("spread"), m.confidence = ConfidenceFromId(item.Str("confidence"));
      m.busy = item.Bool("busy"), m.limit = item.Str("limit"), m.gpu_frame_ms = item.Num("gpu_frame_ms", -1);
      m.pipelines = uint64_t(std::max(0.0, item.Num("pipelines")));
      r.summaries.push_back(m);
    }
  if (const Value* f = root.Get("features"))
    for (const Value& item : f->items) {
      FeatureCost c;
      c.id = item.Str("id"), c.title = item.Str("title"), c.measured = item.Bool("measured"), c.why = item.Str("why");
      c.on_fps = item.Num("on_fps"), c.off_fps = item.Num("off_fps");
      c.on_gpu_ms = item.Num("on_gpu_ms", -1), c.off_gpu_ms = item.Num("off_gpu_ms", -1);
      r.features.push_back(c);
    }
  if (const Value* n = root.Get("notes"))
    for (const Value& item : n->items) r.notes.push_back(item.s);
  if (const Value* ps = root.Get("passes"))
    for (const Value& item : ps->items) {
      Pass p;
      p.number = int(item.Num("number", 1));
      if (const Value* t = item.Get("total")) ReadScope(*t, p.total, 0);
      if (const Value* s = item.Get("sections"))
        for (const Value& sec : s->items) ReadScope(sec, p.sections.emplace_back(), 1);
      r.pass_results.push_back(std::move(p));
    }
  return r;
}

// ------------------------------------------------------------------------------------------------ results.txt

namespace {

std::string Fmt(const char* f, double v) {
  char b[64];
  std::snprintf(b, sizeof(b), f, v);
  return b;
}
std::string Pad(std::string s, size_t n) {
  if (s.size() < n) s.append(n - s.size(), ' ');
  return s;
}
std::string LPad(std::string s, size_t n) {
  if (s.size() < n) s.insert(0, n - s.size(), ' ');
  return s;
}
const char* ConfidenceWords(Confidence c) {
  switch (c) {
    case Confidence::kHigh: return "high";
    case Confidence::kMedium: return "medium";
    case Confidence::kLow: return "low";
    default: return "one pass";
  }
}
int DepthOf(const std::string& id) { return id.empty() ? 0 : int(std::count(id.begin(), id.end(), '.')) + 1; }

}  // namespace

std::string ToText(const Report& r) {
  std::ostringstream o;
  o.imbue(std::locale::classic());
  o << "1943 Reborn benchmark\n";
  o << "Run " << r.started << ", " << Fmt("%.0f", r.duration_s / 60.0) << " min"
    << (r.complete ? "" : " (NOT COMPLETE: cancelled)") << "\n";
  o << "Build " << r.version << " (" << r.build_kind << ", " << (r.commit.empty() ? "commit unknown" : r.commit)
    << (r.dirty ? ", changed" : "") << ")\n";
  o << "PC " << r.cpu << " | " << r.gpu << " (driver " << r.driver << ") | " << Fmt("%.0f", r.ram_gib) << " GB | "
    << r.os << " | " << r.api << "\n";
  o << "Picture " << r.output_w << "x" << r.output_h << " output, " << r.render_w << "x" << r.render_h
    << " rendered, upscaler " << r.upscaler << ", preset " << r.preset << "\n";
  o << "Frame limit " << (r.cap_fps > 0 ? Fmt("%.0f FPS", r.cap_fps) : std::string("none")) << ", vsync "
    << (r.vsync ? "on" : "off") << ", passes " << r.passes << "\n\n";
  const Summary* t = r.Find("total");
  if (t && t->median.average_fps > 0) {
    o << "Overall: " << Fmt("%.1f", t->median.average_fps) << " FPS average, " << Fmt("%.1f", t->median.low1_fps)
      << " 1% low, " << Fmt("%.1f", t->median.low01_fps) << " 0.1% low, " << t->median.stutters
      << " stutters over 50 ms; confidence " << ConfidenceWords(t->confidence)
      << (t->confidence != Confidence::kOnePass ? Fmt(" (spread %.1f%%)", t->spread) : std::string()) << "\n\n";
  }
  o << Pad("Scope", 46) << LPad("Avg FPS", 9) << LPad("1% low", 9) << LPad("0.1% low", 9) << LPad("p99 ms", 9)
    << LPad("GPU ms", 8) << LPad(">50 ms", 7) << "  Limit\n";
  for (const Summary& s : r.summaries) {
    if (s.id == "total") continue;
    const int depth = DepthOf(s.id);
    const std::string name = std::string(size_t(std::max(0, depth - 1) * 2), ' ') + s.title;
    o << Pad(name, 46) << LPad(Fmt("%.1f", s.median.average_fps), 9) << LPad(Fmt("%.1f", s.median.low1_fps), 9)
      << LPad(Fmt("%.1f", s.median.low01_fps), 9) << LPad(Fmt("%.2f", s.median.p99_ms), 9)
      << LPad(s.gpu_frame_ms > 0 ? Fmt("%.2f", s.gpu_frame_ms) : std::string("-"), 8)
      << LPad(std::to_string(s.median.stutters), 7) << "  " << s.limit << (s.busy ? " BUSY" : "") << "\n";
  }
  if (!r.features.empty()) {
    o << "\nFeature cost (GPU ms a frame, on the Guadalcanal night storm, a slow flight over the island)\n";
    for (const FeatureCost& f : r.features)
      o << "  " << Pad(f.title, 32)
        << (f.measured ? LPad(Fmt("%+.2f ms", f.CostMs()), 11) + Fmt("   %.1f FPS off", f.off_fps) +
                             Fmt(", %.1f on", f.on_fps) + (f.why.empty() ? std::string() : "  (" + f.why + ")")
                       : std::string("  not measured: ") + f.why)
        << "\n";
  }
  if (AdviseUpscaler(r) == UpscalerAdvice::kProcessorLimited)
    o << "\nUpscaler: in most scenes the processor, not the graphics card, set the frame rate. The upscaler (" << r.upscaler
      << ") cannot raise it on this PC and its own work costs a little: TAA or Off may run as fast (D1005).\n";
  if (!r.notes.empty()) {
    o << "\nNotes\n";
    for (const std::string& n : r.notes) o << "  - " << n << "\n";
  }
  o << "\nAverage FPS = frames / seconds. 1% and 0.1% low = 1000 / the mean of the slowest 1% and 0.1% of frame times.\n"
       "Loading is not measured. BUSY: other programs used the processor or graphics card while it ran.\n";
  return o.str();
}

// --------------------------------------------------------------------------------------- frames.csv, the graph

std::string FramesCsv(std::span<const FrameRow> rows, const std::vector<std::string>& scene_ids,
                      const std::vector<std::vector<std::string>>& shot_ids) {
  std::string out = "pass,scene,shot,seconds,frame_ms\n";
  out.reserve(out.size() + rows.size() * 48);
  char line[192];
  for (const FrameRow& f : rows) {
    const std::string& scene = f.scene < scene_ids.size() ? scene_ids[f.scene] : std::string();
    const std::string shot =
        f.scene < shot_ids.size() && f.shot < shot_ids[f.scene].size() ? shot_ids[f.scene][f.shot] : std::string();
    std::snprintf(line, sizeof(line), "%u,%s,%s,%.4f,%.3f\n", unsigned(f.pass), scene.c_str(), shot.c_str(), double(f.t),
                  double(f.ms));
    out += line;
  }
  return out;
}

std::vector<float> PeakColumns(std::span<const FrameRow> rows, size_t columns, int pass) {
  std::vector<float> out(columns, 0.f);
  if (!columns) return out;
  double total = 0;
  for (const FrameRow& f : rows)
    if (f.pass == pass) total += f.ms;
  if (total <= 0) return {};
  double at = 0;
  for (const FrameRow& f : rows) {
    if (f.pass != pass) continue;
    const size_t i = std::min(columns - 1, size_t(at / total * double(columns)));
    out[i] = std::max(out[i], f.ms);
    at += f.ms;
  }
  return out;
}

std::string FrameTimesSvg(std::span<const FrameRow> rows, const std::vector<std::string>& scene_titles) {
  constexpr int kW = 1200, kH = 360, kLeft = 50, kTop = 20, kPlotW = kW - kLeft - 20, kPlotH = kH - kTop - 60;
  const std::vector<float> cols = PeakColumns(rows, size_t(kPlotW));
  float top = 0;
  for (float v : cols) top = std::max(top, v);
  const float scale = top <= 20 ? 25.f : top <= 40 ? 50.f : top <= 80 ? 100.f : 200.f;
  std::ostringstream o;
  o.imbue(std::locale::classic());
  o << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << kW << "\" height=\"" << kH << "\" viewBox=\"0 0 " << kW
    << ' ' << kH << "\" font-family=\"sans-serif\" font-size=\"12\">\n";
  o << "<rect width=\"100%\" height=\"100%\" fill=\"#1b1f24\"/>\n";
  o << "<text x=\"" << kLeft << "\" y=\"14\" fill=\"#e8e4d8\">Frame time (ms), pass 1, peak in each column</text>\n";
  // The scenes' bands, by each scene's share of the measured time.
  double total = 0;
  std::vector<double> scene_time;
  for (const FrameRow& f : rows) {
    if (f.pass != 1) continue;
    if (scene_time.size() <= f.scene) scene_time.resize(f.scene + 1, 0);
    scene_time[f.scene] += f.ms;
    total += f.ms;
  }
  double at = 0;
  for (size_t s = 0; s < scene_time.size() && total > 0; ++s) {
    const double x = kLeft + at / total * kPlotW, w = scene_time[s] / total * kPlotW;
    o << "<rect x=\"" << x << "\" y=\"" << kTop << "\" width=\"" << w << "\" height=\"" << kPlotH << "\" fill=\""
      << (s % 2 ? "#232830" : "#1f242b") << "\"/>\n";
    std::string title = s < scene_titles.size() ? scene_titles[s] : "";
    std::string esc;
    for (char c : title) esc += c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : std::string(1, c);
    o << "<text x=\"" << x + 3 << "\" y=\"" << kTop + kPlotH + 16 + (s % 2) * 14 << "\" fill=\"#b8b2a2\">" << esc
      << "</text>\n";
    at += scene_time[s];
  }
  for (float line : {16.667f, 33.333f}) {
    if (line > scale) continue;
    const double y = kTop + kPlotH - line / scale * kPlotH;
    o << "<line x1=\"" << kLeft << "\" x2=\"" << kLeft + kPlotW << "\" y1=\"" << y << "\" y2=\"" << y
      << "\" stroke=\"#56606c\" stroke-dasharray=\"4 4\"/>\n";
    o << "<text x=\"4\" y=\"" << y + 4 << "\" fill=\"#8a94a0\">" << (line < 20 ? "16.7" : "33.3") << "</text>\n";
  }
  o << "<text x=\"4\" y=\"" << kTop + 10 << "\" fill=\"#8a94a0\">" << int(scale) << "</text>\n";
  o << "<polyline fill=\"none\" stroke=\"#e0b450\" stroke-width=\"1\" points=\"";
  for (size_t i = 0; i < cols.size(); ++i)
    o << kLeft + double(i) << ',' << kTop + kPlotH - std::min(1.f, cols[i] / scale) * kPlotH << ' ';
  o << "\"/>\n</svg>\n";
  return o.str();
}

// --------------------------------------------------------------------------------------------- the comparison

const char* VerdictId(Verdict v) {
  switch (v) {
    case Verdict::kFaster: return "faster";
    case Verdict::kSlower: return "slower";
    case Verdict::kWithinNoise: return "within_noise";
    case Verdict::kChanged: return "changed";
    case Verdict::kBusy: return "busy";
    default: return "missing";
  }
}

Comparison Compare(const Report& a, const Report& b) {
  Comparison c;
  if (a.gpu != b.gpu || a.cpu != b.cpu) c.warnings.push_back("The two runs were on different hardware.");
  if (a.driver != b.driver && a.gpu == b.gpu) c.warnings.push_back("The graphics driver changed between the runs.");
  if (a.output_w != b.output_w || a.output_h != b.output_h || a.render_w != b.render_w || a.render_h != b.render_h)
    c.warnings.push_back("The resolution differs between the runs.");
  // Ours: a report of an earlier version names fewer settings (BenchPicture). What it leaves out is no difference.
  const bool earlier = !a.settings.count("cvar.bf_post_aa") || !b.settings.count("cvar.bf_post_aa");
  const auto named = [earlier](std::map<std::string, std::string> settings) {
    if (earlier)
      std::erase_if(settings, [](const auto& s) {
        return s.first.starts_with("cvar.") && !s.first.starts_with("cvar.native_x_renderer_") &&
               !s.first.starts_with("cvar.bf_temporal") && !s.first.starts_with("cvar.bf_render");
      });
    return settings;
  };
  if (named(a.settings) != named(b.settings) || a.upscaler != b.upscaler)
    c.warnings.push_back("The graphics settings differ between the runs.");
  if (a.cap_fps != b.cap_fps || a.vsync != b.vsync) c.warnings.push_back("The frame limit or vsync differs between the runs.");
  if (!a.complete || !b.complete) c.warnings.push_back("A run was cancelled before the end.");
  for (const Summary& sb : b.summaries) {
    CompareRow row;
    row.id = sb.id, row.title = sb.title, row.depth = sb.id == "total" ? 0 : DepthOf(sb.id);
    row.b_fps = sb.median.average_fps, row.b_low = sb.median.low1_fps;
    const Summary* sa = a.Find(sb.id);
    if (!sa || sa->median.count == 0 || sb.median.count == 0) {
      row.verdict = Verdict::kMissing;
      c.rows.push_back(row);
      continue;
    }
    row.a_fps = sa->median.average_fps, row.a_low = sa->median.low1_fps;
    if (row.a_fps > 0) row.change = (row.b_fps / row.a_fps - 1.0) * 100.0;
    if (row.a_low > 0) row.low_change = (row.b_low / row.a_low - 1.0) * 100.0;
    row.noise = std::max({kNoiseAverage, sa->spread, sb.spread});
    if (sa->version != sb.version) row.verdict = Verdict::kChanged;
    else if (sa->busy || sb.busy) row.verdict = Verdict::kBusy;
    else if (row.change > row.noise) row.verdict = Verdict::kFaster;
    else if (row.change < -row.noise) row.verdict = Verdict::kSlower;
    else row.verdict = Verdict::kWithinNoise;
    c.rows.push_back(row);
  }
  return c;
}

std::string CompareText(const Comparison& c, const Report& a, const Report& b) {
  std::ostringstream o;
  o.imbue(std::locale::classic());
  o << "A: " << a.started << "  " << a.version << " " << a.commit << "\n";
  o << "B: " << b.started << "  " << b.version << " " << b.commit << "\n";
  for (const std::string& w : c.warnings) o << "WARNING: " << w << "\n";
  o << "\n" << Pad("Scope", 46) << LPad("A FPS", 9) << LPad("B FPS", 9) << LPad("Change", 9) << LPad("Noise", 8)
    << LPad("1% low", 9) << "  Verdict\n";
  for (const CompareRow& r : c.rows) {
    const std::string name = std::string(size_t(std::max(0, r.depth - 1) * 2), ' ') + r.title;
    o << Pad(name, 46) << LPad(Fmt("%.1f", r.a_fps), 9) << LPad(Fmt("%.1f", r.b_fps), 9)
      << LPad(Fmt("%+.1f%%", r.change), 9) << LPad(Fmt("%.1f%%", r.noise), 8) << LPad(Fmt("%+.1f%%", r.low_change), 9)
      << "  " << VerdictId(r.verdict) << "\n";
  }
  return o.str();
}

UpscalerAdvice AdviseUpscaler(const Report& r) {
  const bool temporal = r.upscaler.rfind("fsr_", 0) == 0 || r.upscaler.rfind("dlss_", 0) == 0 ||
                        r.upscaler.rfind("xess_", 0) == 0;
  if (!temporal || r.render_w <= 0 || r.render_h <= 0 || r.output_w <= 0 || r.output_h <= 0) return UpscalerAdvice::kNone;
  const double area = double(r.output_w) * r.output_h / (double(r.render_w) * r.render_h);
  if (area < 1.2) return UpscalerAdvice::kNone;  // native (or nearly): it saves nothing to lose
  int timed = 0, light = 0;
  for (const Summary& s : r.summaries) {
    if (std::count(s.id.begin(), s.id.end(), '.') != 1) continue;  // scenes only
    if (s.gpu_frame_ms <= 0 || s.median.average_fps <= 0) continue;
    ++timed;
    const double full_size_ms = s.gpu_frame_ms * (0.5 + 0.5 * area);
    if (s.limit != "gpu" && full_size_ms < 0.85 * 1000.0 / s.median.average_fps) ++light;
  }
  return timed >= 2 && light * 2 >= timed ? UpscalerAdvice::kProcessorLimited : UpscalerAdvice::kNone;
}

}  // namespace bf1943::benchmark

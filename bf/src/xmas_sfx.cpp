// See xmas_sfx.h. The MP3s are decoded by the SDK's FFmpeg (its MP3 decoder and parser, as weather_audio.cpp's).
#include "xmas_sfx.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>
#include <string>

#include <rex/logging.h>

#include "bf1943_app.h"  // ExecutableDir

extern "C" {
#include "libavcodec/avcodec.h"
#include "libavutil/frame.h"
#include "libavutil/mem.h"
#include "libavutil/samplefmt.h"
}

namespace bf1943::xmas_sfx {

namespace {

constexpr int kRate = 48000;

// The MP3 at `path` as mono floats at its own rate.
bool DecodeMp3(const std::filesystem::path& path, std::vector<float>& mono, int& rate) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (file.size() < 128) return false;
  const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_MP3);
  AVCodecParserContext* parser = av_parser_init(AV_CODEC_ID_MP3);
  AVCodecContext* ctx = codec ? avcodec_alloc_context3(codec) : nullptr;
  AVPacket* packet = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  rate = 0;
  bool ok = parser && ctx && packet && frame && avcodec_open2(ctx, codec, nullptr) == 0;
  auto take = [&] {
    while (avcodec_receive_frame(ctx, frame) == 0) {
      rate = frame->sample_rate;
      const int ch = std::max(1, frame->channels);
      const auto fmt = AVSampleFormat(frame->format);
      for (int i = 0; i < frame->nb_samples; ++i) {
        float sum = 0.0f;
        for (int c = 0; c < ch; ++c) {
          float v = 0.0f;
          if (fmt == AV_SAMPLE_FMT_FLTP) v = reinterpret_cast<const float*>(frame->extended_data[c])[i];
          else if (fmt == AV_SAMPLE_FMT_FLT) v = reinterpret_cast<const float*>(frame->extended_data[0])[i * ch + c];
          else if (fmt == AV_SAMPLE_FMT_S16P) v = reinterpret_cast<const int16_t*>(frame->extended_data[c])[i] / 32768.0f;
          else if (fmt == AV_SAMPLE_FMT_S16) v = reinterpret_cast<const int16_t*>(frame->extended_data[0])[i * ch + c] / 32768.0f;
          sum += v;
        }
        mono.push_back(sum / float(ch));
      }
    }
  };
  if (ok) {
    file.resize(file.size() + AV_INPUT_BUFFER_PADDING_SIZE, 0);  // (FFmpeg's parser reads past the end)
    const uint8_t* data = file.data();
    int left = int(file.size() - AV_INPUT_BUFFER_PADDING_SIZE);
    while (left > 0) {
      uint8_t* pkt = nullptr;
      int pkt_size = 0;
      const int used = av_parser_parse2(parser, ctx, &pkt, &pkt_size, data, left, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
      if (used < 0) break;
      data += used, left -= used;
      if (pkt_size > 0) {
        packet->data = pkt, packet->size = pkt_size;
        if (avcodec_send_packet(ctx, packet) == 0) take();
      }
      if (used == 0 && pkt_size == 0) break;
    }
    uint8_t* pkt = nullptr;
    int pkt_size = 0;
    av_parser_parse2(parser, ctx, &pkt, &pkt_size, nullptr, 0, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
    if (pkt_size > 0) {
      packet->data = pkt, packet->size = pkt_size;
      if (avcodec_send_packet(ctx, packet) == 0) take();
    }
    avcodec_send_packet(ctx, nullptr);
    take();
  }
  av_frame_free(&frame);
  av_packet_free(&packet);
  avcodec_free_context(&ctx);
  if (parser) av_parser_close(parser);
  return ok && rate > 0 && mono.size() > 16;
}

}  // namespace

bool Load(const char* name, float peak, std::vector<float>& out) {
  static const bool made_only = [] {
    const char* v = std::getenv("BF_XMAS_MADE_SOUNDS");
    return v && *v == '1';
  }();
  if (made_only) return false;
  static std::mutex said_lock;
  static std::set<std::string> said;
  const std::filesystem::path path = ExecutableDir() / "data" / "christmas" / "sounds" / (std::string(name) + ".mp3");
  std::vector<float> mono;
  int rate = 0;
  if (!DecodeMp3(path, mono, rate)) {
    std::lock_guard lock(said_lock);
    if (said.insert(name).second)
      REXLOG_INFO("BF Christmas sounds: no recording {} ({}): its made sound instead", name, path.string());
    return false;
  }
  // To 48 kHz (linear: the files are made at 48 kHz; another rate only if someone swaps a file).
  std::vector<float> pcm;
  if (rate == kRate) {
    pcm = std::move(mono);
  } else {
    const double step = double(rate) / kRate;
    const size_t n = size_t(double(mono.size()) / step);
    pcm.resize(n);
    for (size_t i = 0; i < n; ++i) {
      const double at = double(i) * step;
      const size_t k = std::min(size_t(at), mono.size() - 2);
      const float t = float(at - double(k));
      pcm[i] = mono[k] * (1.0f - t) + mono[k + 1] * t;
    }
  }
  float m = 1e-6f;
  for (float x : pcm) m = std::max(m, std::fabs(x));
  const float k = peak / m;
  for (float& x : pcm) x *= k;
  {
    std::lock_guard lock(said_lock);
    if (said.insert(name).second)
      REXLOG_INFO("BF Christmas sounds: recording {} ({:.2f} s)", name, double(pcm.size()) / kRate);
  }
  out = std::move(pcm);
  return true;
}

bool LogSounds() {
  static const bool on = [] {
    const char* v = std::getenv("BF_DEV_XMAS_SOUND_LOG");
    return v && *v == '1';
  }();
  return on;
}

float Falloff(float dist, float reach, float old_near, float old_reach) {
  static const bool old = [] {
    const char* v = std::getenv("BF_XMAS_SOUND_REACH_OLD");
    return v && *v == '1';
  }();
  if (!(dist >= 0.0f)) dist = 0.0f;
  if (reach <= 0.0f) return 1.0f;
  if (old) {
    if (old_reach > 0.0f) reach = old_reach;
    const float fall = 1.0f / (1.0f + std::max(0.0f, dist - old_near) / (0.5f * reach));
    return fall < 0.04f ? 0.0f : fall;
  }
  if (dist >= reach) return 0.0f;
  const float full = std::max(10.0f, reach * 0.125f);  // (not "near": a Windows macro)
  float g = dist <= full ? 1.0f : full / dist;
  const float fade_from = reach * 0.6f;
  if (dist > fade_from) {
    const float t = (dist - fade_from) / (reach - fade_from);  // 0 to 1
    g *= (1.0f - t) * (1.0f - t) * (1.0f + 2.0f * t);  // smoothly to 0 (1 - smoothstep)
  }
  return g;
}

}  // namespace bf1943::xmas_sfx

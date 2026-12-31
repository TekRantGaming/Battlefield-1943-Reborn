// The first start's narrator (voiceover_audio.h): MP3 lines decoded on a thread of their own with the SDK's FFmpeg
// (the decoder and parser weather_audio.cpp uses), played on one SDL stream on the Game sound device, as the
// briefing's voice-over and the menu music are (briefing_audio.cpp, game_music.cpp).
#include "voiceover_audio.h"

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <list>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <SDL3/SDL.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "audio_devices.h"

extern "C" {
#include "libavcodec/avcodec.h"
#include "libavutil/frame.h"
#include "libavutil/mem.h"
#include "libavutil/samplefmt.h"
}

// Settings > Audio > Voice-over volume (game_menu.cpp AudioRows): the narrator of the first start and of "Two ways to
// play", times the master volume. 0 is off.
REXCVAR_DEFINE_DOUBLE(bf_voiceover_volume, 100.0, "BF1943/Audio",
                      "How loud the narrator of the first start and of Two ways to play is, 0 (off) to 100 (%)");
// The narrator on or off (the user, 12 Dec 2026: "Have a way to disable the dumb voice over"): Settings > Audio >
// Voice-over, and the VOICE-OVER chip at the top right of every page that speaks (game_menu_voiceover.inc).
REXCVAR_DEFINE_BOOL(bf_voiceover, true, "BF1943/Audio", "The narrator of the first start and of Two ways to play, on or off");

namespace bf1943::voiceover {
namespace {
namespace fs = std::filesystem;

// A decoded line: mono 32 bit float at the file's own rate (SDL converts it for the device).
struct Clip {
  std::vector<float> pcm;
  int rate = 0;
  double Seconds() const { return rate > 0 ? double(pcm.size()) / rate : 0; }
};

// The MP3 at `path`, mono (a stereo file's channels averaged). The recordings are 24 kHz mono.
bool DecodeMp3(const fs::path& path, Clip& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (file.size() < 128) return false;
  const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_MP3);
  AVCodecParserContext* parser = av_parser_init(AV_CODEC_ID_MP3);
  AVCodecContext* ctx = codec ? avcodec_alloc_context3(codec) : nullptr;
  AVPacket* packet = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  bool ok = parser && ctx && packet && frame && avcodec_open2(ctx, codec, nullptr) == 0;
  auto take = [&] {
    while (avcodec_receive_frame(ctx, frame) == 0) {
      out.rate = frame->sample_rate;
      const int ch = std::max(1, frame->channels);
      const auto fmt = AVSampleFormat(frame->format);
      for (int i = 0; i < frame->nb_samples; ++i) {
        float sum = 0.0f;
        for (int k = 0; k < ch; ++k) {
          float v = 0.0f;
          if (fmt == AV_SAMPLE_FMT_FLTP) v = reinterpret_cast<const float*>(frame->extended_data[k])[i];
          else if (fmt == AV_SAMPLE_FMT_FLT) v = reinterpret_cast<const float*>(frame->extended_data[0])[i * ch + k];
          else if (fmt == AV_SAMPLE_FMT_S16P) v = reinterpret_cast<const int16_t*>(frame->extended_data[k])[i] / 32768.0f;
          else if (fmt == AV_SAMPLE_FMT_S16) v = reinterpret_cast<const int16_t*>(frame->extended_data[0])[i * ch + k] / 32768.0f;
          sum += v;
        }
        out.pcm.push_back(std::clamp(sum / float(ch), -1.0f, 1.0f));
      }
    }
  };
  if (ok) {
    file.resize(file.size() + AV_INPUT_BUFFER_PADDING_SIZE, 0);  // the parser reads past the end
    const uint8_t* data = file.data();
    int left = int(file.size() - AV_INPUT_BUFFER_PADDING_SIZE);
    while (left > 0) {
      uint8_t* pkt = nullptr;
      int pkt_size = 0;
      const int used = av_parser_parse2(parser, ctx, &pkt, &pkt_size, data, left, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
      if (used < 0) break;
      data += used, left -= used;
      if (pkt_size > 2 && std::memcmp(pkt, "ID3", 3) == 0) {
        // The parser gives the file's tag and the frame behind it, the encoder's notes, as one piece. The decoder
        // refuses it with an error, and it holds no sound: 24 ms of silence.
        REXLOG_INFO("BF voice: {}: its tag is passed over", path.filename().string());
      } else if (pkt_size > 0) {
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
  if (!ok || out.rate <= 0 || out.pcm.size() < 64) return false;
  // A few milliseconds faded in and out: a line cut by the stream's own start or end never clicks.
  const size_t ramp = std::min(out.pcm.size() / 4, size_t(out.rate / 200));
  for (size_t i = 0; i < ramp; ++i) {
    const float k = float(i) / float(ramp);
    out.pcm[i] *= k, out.pcm[out.pcm.size() - 1 - i] *= k;
  }
  return true;
}

// Everything shared with the reading thread. Made once and never freed: the thread is detached and may still wait on
// it while the game exits.
struct State {
  std::mutex mutex;
  std::condition_variable wake;
  uint64_t serial = 0;  // each Play and Stop: a read that finishes for an older serial is dropped
  // The line asked for (read by the thread).
  bool job = false;
  fs::path path;
  std::string tag;
  float gain = 1.0f;
  bool even_silent = false;
  bool reading = false;  // the thread reads the line of `serial`
  // The line that plays.
  SDL_AudioStream* stream = nullptr;
  std::string playing;
  double length = 0;
  int rate = 0;
  int bytes = 0;  // put into the stream
  // Lines read lately (the language page's flags go back and forth), the newest first.
  std::list<std::pair<std::string, std::shared_ptr<const Clip>>> recent;
  bool thread_started = false;
};
State& S() {
  static State* s = new State;
  return *s;
}

// Seconds of the playing line heard so far (the lock held).
double HeardLocked(State& s) {
  if (!s.stream || s.rate <= 0) return 0;
  const int queued = std::max(0, SDL_GetAudioStreamQueued(s.stream));
  return double(std::max(0, s.bytes - queued)) / double(sizeof(float)) / double(s.rate);
}
void CloseLocked(State& s) {
  if (s.stream) audio_devices::CloseStream(s.stream);
  s.stream = nullptr, s.playing.clear(), s.length = 0, s.rate = 0, s.bytes = 0;
}

std::shared_ptr<const Clip> Read(State& s, const fs::path& path) {
  const std::string key = path.string();
  {
    std::lock_guard lock(s.mutex);
    for (auto it = s.recent.begin(); it != s.recent.end(); ++it)
      if (it->first == key) {
        auto clip = it->second;
        s.recent.splice(s.recent.begin(), s.recent, it);
        return clip;
      }
  }
  auto clip = std::make_shared<Clip>();
  std::error_code ec;
  if (!fs::exists(path, ec) || !DecodeMp3(path, *clip)) return nullptr;
  std::lock_guard lock(s.mutex);
  s.recent.emplace_front(key, clip);
  while (s.recent.size() > 8) s.recent.pop_back();  // about 4 MB for the longest line
  return clip;
}

void Run() {
  State& s = S();
  for (;;) {
    fs::path path;
    std::string tag;
    uint64_t serial = 0;
    {
      std::unique_lock lock(s.mutex);
      s.wake.wait(lock, [&] { return s.job; });
      s.job = false, path = s.path, tag = s.tag, serial = s.serial, s.reading = true;
    }
    const auto clip = Read(s, path);
    std::lock_guard lock(s.mutex);
    if (serial != s.serial) continue;  // cut before it could start (a newer line, or Stop): `reading` is the newer one's
    s.reading = false;
    if (!clip) {
      REXLOG_WARN("BF voice: {} could not be read ({})", tag, path.string());
      continue;
    }
    const float gain = std::clamp(s.gain, 0.0f, 1.0f);
    if (gain <= 0 && !s.even_silent) {
      REXLOG_INFO("BF voice: {} not played (the voice-over volume or the master volume is 0)", tag);
      continue;
    }
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
      REXLOG_WARN("BF voice: SDL's audio did not start ({})", SDL_GetError());
      continue;
    }
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 1, clip->rate};
    s.stream = audio_devices::OpenStream(audio_devices::Role::kGame, spec, nullptr, nullptr, "the onboarding's voice-over");
    if (!s.stream) {
      REXLOG_WARN("BF voice: no sound device for {} ({})", tag, SDL_GetError());
      continue;
    }
    s.playing = tag, s.length = clip->Seconds(), s.rate = clip->rate, s.bytes = int(clip->pcm.size() * sizeof(float));
    SDL_SetAudioStreamGain(s.stream, gain);
    SDL_PutAudioStreamData(s.stream, clip->pcm.data(), s.bytes);
    SDL_FlushAudioStream(s.stream);
    REXLOG_INFO("BF voice: start {} ({:.1f} s, gain {:.2f})", tag, s.length, gain);
  }
}
}  // namespace

void Play(const fs::path& mp3, const std::string& tag, float gain, bool even_silent) {
  State& s = S();
  std::lock_guard lock(s.mutex);
  if (s.stream) {
    REXLOG_INFO("BF voice: stop {} at {:.1f} of {:.1f} s (cut by {})", s.playing, HeardLocked(s), s.length, tag);
    CloseLocked(s);
  }
  ++s.serial;
  s.job = true, s.reading = true, s.path = mp3, s.tag = tag, s.gain = gain, s.even_silent = even_silent;
  if (!s.thread_started) {
    s.thread_started = true;
    std::thread(Run).detach();
  }
  s.wake.notify_one();
}

void Stop(const char* why) {
  State& s = S();
  std::lock_guard lock(s.mutex);
  ++s.serial;
  s.job = false, s.reading = false;
  if (!s.stream) return;
  REXLOG_INFO("BF voice: stop {} at {:.1f} of {:.1f} s ({})", s.playing, HeardLocked(s), s.length, why);
  CloseLocked(s);
}

bool Active() {
  State& s = S();
  std::lock_guard lock(s.mutex);
  if (s.reading) return true;
  if (!s.stream) return false;
  if (SDL_GetAudioStreamQueued(s.stream) > 0) return true;
  REXLOG_INFO("BF voice: end {} ({:.1f} s, heard to the end)", s.playing, s.length);
  CloseLocked(s);
  return false;
}

std::string Playing() {
  State& s = S();
  std::lock_guard lock(s.mutex);
  return s.stream ? s.playing : std::string();
}

void SetGain(float gain) {
  State& s = S();
  std::lock_guard lock(s.mutex);
  s.gain = gain;
  if (s.stream) SDL_SetAudioStreamGain(s.stream, std::clamp(gain, 0.0f, 1.0f));
}

}  // namespace bf1943::voiceover

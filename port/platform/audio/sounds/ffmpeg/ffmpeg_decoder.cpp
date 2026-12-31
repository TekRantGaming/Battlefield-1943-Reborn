// FFmpeg's decoder for single XMA frames as the FrameDecoder of the game's sounds. See ffmpeg_decoder.h.
#if defined(BF_SOUND_FFMPEG)

#include "ffmpeg_decoder.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

extern "C" {
#include "libavcodec/avcodec.h"
#include "libavutil/log.h"
}

namespace bf::audio::sounds {

namespace {

static_assert(kFrameInputBytes >= 1 + 4097 + AV_INPUT_BUFFER_PADDING_SIZE);

std::atomic<void (*)(bool, const char *)> g_log{nullptr};

void say(bool error, const char *line)
{
    if (auto *log = g_log.load())
        log(error, line);
}

void ffmpeg_says(void *, int level, const char *format, va_list args)
{
    if (level > AV_LOG_WARNING)
        return;
    char line[512];
    std::vsnprintf(line, sizeof line, format, args);
    line[std::strcspn(line, "\r\n")] = 0;
    say(level <= AV_LOG_ERROR, line);
}

class FfmpegFrames final : public FrameDecoder {
public:
    static FfmpegFrames *open(int sample_rate, int channels)
    {
        auto *made = new FfmpegFrames;
        if (made->start(sample_rate, channels))
            return made;
        delete made;
        say(true, "FFmpeg cannot open its decoder for the game's sounds");
        return nullptr;
    }

    ~FfmpegFrames() override
    {
        av_packet_free(&packet_);
        av_frame_free(&frame_);
        avcodec_free_context(&context_);
    }

    int sample_rate() const { return context_->sample_rate; }
    int channels() const { return context_->channels; }
    // The next frame begins a sound: nothing of the last one overlaps into it.
    void forget() { avcodec_flush_buffers(context_); }

    std::uint8_t *input() override { return packet_->buf->data; }

    bool decode(std::uint32_t size, const float *planes[2]) override
    {
        // The packet names its buffer, so that FFmpeg reads the frame where it lies instead of copying it first.
        packet_->data = packet_->buf->data;
        packet_->size = int(size);
        if (avcodec_send_packet(context_, packet_) < 0 || avcodec_receive_frame(context_, frame_) < 0)
            return false;
        for (int c = 0; c < channels(); ++c)
            planes[c] = reinterpret_cast<const float *>(frame_->extended_data[c]);
        return frame_->nb_samples == int(kFrameSamples);
    }

private:
    bool start(int sample_rate, int channels)
    {
        const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_XMAFRAMES);
        context_ = codec ? avcodec_alloc_context3(codec) : nullptr;
        packet_ = av_packet_alloc();
        frame_ = av_frame_alloc();
        if (!context_ || !packet_ || !frame_)
            return false;
        packet_->buf = av_buffer_alloc(int(kFrameInputBytes));
        if (!packet_->buf)
            return false;
        std::memset(packet_->buf->data, 0, kFrameInputBytes);
        context_->sample_rate = sample_rate;
        context_->channels = channels;
        context_->flags2 |= AV_CODEC_FLAG2_SKIP_MANUAL;  // which samples are left out is SoundDecoder's to say
        return avcodec_open2(context_, codec, nullptr) >= 0;
    }

    AVCodecContext *context_ = nullptr;
    AVPacket *packet_ = nullptr;
    AVFrame *frame_ = nullptr;
};

class FfmpegStore final : public FrameDecoders {
public:
    FrameDecoder *take(int sample_rate, int channels) override
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (auto it = idle_.rbegin(); it != idle_.rend(); ++it)
                if ((*it)->sample_rate() == sample_rate && (*it)->channels() == channels) {
                    FfmpegFrames *found = *it;
                    idle_.erase(std::next(it).base());
                    return found;
                }
        }
        return FfmpegFrames::open(sample_rate, channels);
    }

    void give_back(FrameDecoder *decoder) override
    {
        auto *ours = static_cast<FfmpegFrames *>(decoder);
        ours->forget();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (idle_.size() < kMostIdle) {
                idle_.push_back(ours);
                return;
            }
        }
        delete ours;
    }

private:
    static constexpr std::size_t kMostIdle = 128;
    std::mutex mutex_;
    std::vector<FfmpegFrames *> idle_;
};

}  // namespace

FrameDecoders &ffmpeg_frame_decoders()
{
    static FfmpegStore *store = new FfmpegStore;  // never destroyed: a sound may end while the program does
    return *store;
}

void set_ffmpeg_log(void (*log)(bool error, const char *line))
{
    g_log.store(log);
    av_log_set_callback(ffmpeg_says);
}

}  // namespace bf::audio::sounds

#endif  // BF_SOUND_FFMPEG

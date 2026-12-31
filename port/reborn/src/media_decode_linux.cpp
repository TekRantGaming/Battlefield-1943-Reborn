// The decoders of a Linux system's own libavcodec (bf/reborn/media/decoders.h).
//
// It is found while the program runs and only its functions and the first fields of two of its structures are used, those that have
// stood at the same place from FFmpeg 4 (libavcodec 58) to FFmpeg 9 (63): AVFrame's planes, their steps, its size, its number of samples and its
// format, and AVPacket's data and size. Nothing of it is shipped or linked. The names stay inside (RTLD_LOCAL): the program's own
// FFmpeg, which reads the game's sounds, is another one.
#include "bf/reborn/media/decoders.h"

#if !defined(_WIN32)

#include <algorithm>
#include <cstring>
#include <queue>

#include <dlfcn.h>

namespace bf::reborn::media
{
namespace
{

struct Frame // the front of AVFrame
{
    std::uint8_t *data[8];
    int linesize[8];
    std::uint8_t **extended_data;
    int width, height;
    int nb_samples;
    int format;
};
struct Packet // the front of AVPacket
{
    void *buf;
    std::int64_t pts, dts;
    std::uint8_t *data;
    int size;
};
constexpr int kYuv420 = 0, kYuv420Full = 12, kNv12 = 23, kFloatPlanes = 8;

struct Library
{
    void *(*find)(const char *) = nullptr;
    void *(*context)(const void *) = nullptr;
    void (*free_context)(void **) = nullptr;
    int (*open)(void *, const void *, void **) = nullptr;
    int (*send)(void *, const Packet *) = nullptr;
    int (*receive)(void *, Frame *) = nullptr;
    void (*flush)(void *) = nullptr;
    Packet *(*packet)() = nullptr;
    void (*free_packet)(Packet **) = nullptr;
    Frame *(*frame)() = nullptr;
    void (*free_frame)(Frame **) = nullptr;
    int (*set)(void **, const char *, const char *, int) = nullptr;
    void (*free_set)(void **) = nullptr;
    bool ok = false;

    static const Library &get()
    {
        static const Library library = [] {
            Library l;
            void *so = nullptr;
            for (const char *name : {"libavcodec.so.63", "libavcodec.so.62", "libavcodec.so.61", "libavcodec.so.60", "libavcodec.so.59", "libavcodec.so.58"})
                if ((so = dlopen(name, RTLD_NOW | RTLD_LOCAL | RTLD_DEEPBIND)))
                    break;
            if (!so)
                return l;
            const auto take = [so](auto &to, const char *what) { return (to = reinterpret_cast<std::remove_reference_t<decltype(to)>>(dlsym(so, what))) != nullptr; };
            // (dlsym looks through what it depends on as well: the last ones are libavutil's)
            l.ok = take(l.find, "avcodec_find_decoder_by_name") && take(l.context, "avcodec_alloc_context3") && take(l.free_context, "avcodec_free_context") &&
                   take(l.open, "avcodec_open2") && take(l.send, "avcodec_send_packet") && take(l.receive, "avcodec_receive_frame") &&
                   take(l.flush, "avcodec_flush_buffers") && take(l.packet, "av_packet_alloc") && take(l.free_packet, "av_packet_free") &&
                   take(l.frame, "av_frame_alloc") && take(l.free_frame, "av_frame_free") && take(l.set, "av_dict_set") && take(l.free_set, "av_dict_free");
            return l;
        }();
        return library;
    }
};

class Codec
{
public:
    ~Codec()
    {
        const Library &l = Library::get();
        if (frame_)
            l.free_frame(&frame_);
        if (packet_)
            l.free_packet(&packet_);
        if (context_)
            l.free_context(&context_);
    }
    bool make(const char *name, const char *threads, std::string &why)
    {
        const Library &l = Library::get();
        if (!l.ok)
            return why = "no libavcodec of the system was found", false;
        const void *const codec = l.find(name);
        if (!codec)
            return why = std::string("the system's libavcodec has no decoder for ") + name, false;
        if (context_)
            l.free_context(&context_);
        context_ = l.context(codec), packet_ = packet_ ? packet_ : l.packet(), frame_ = frame_ ? frame_ : l.frame();
        if (!context_ || !packet_ || !frame_)
            return why = "no memory for the decoder", false;
        void *words = nullptr;
        l.set(&words, "threads", threads, 0);
        const int opened = l.open(context_, codec, &words);
        l.free_set(&words);
        return opened < 0 ? (why = std::string("the decoder did not start: ") + name, false) : true;
    }
    template <class F> bool put(const std::uint8_t *data, std::size_t size, F &&take)
    {
        const Library &l = Library::get();
        if (data)
        {
            bytes_.assign(data, data + size);
            bytes_.resize(size + 64); // it reads a little further than the end
            packet_->data = bytes_.data(), packet_->size = int(size);
        }
        const int sent = l.send(context_, data ? packet_ : nullptr);
        packet_->data = nullptr, packet_->size = 0;
        while (l.receive(context_, frame_) >= 0)
            take(*frame_);
        return sent >= 0;
    }
    void clear() { Library::get().flush(context_); }

private:
    void *context_ = nullptr;
    Packet *packet_ = nullptr;
    Frame *frame_ = nullptr;
    std::vector<std::uint8_t> bytes_;
};

class Pictures final : public PictureDecoder
{
public:
    // (Fedora's own package has Cisco's decoder in place of FFmpeg's.)
    bool make(std::string &why) { return codec_.make("h264", "2", why) || codec_.make("libopenh264", "2", why); }
    bool put(const std::vector<std::uint8_t> &packet, double show, const Take &take) override
    {
        due_.push(show);
        return codec_.put(packet.data(), packet.size(), [&](const Frame &f) { hand_over(f, take); });
    }
    void rest(const Take &take) override
    {
        codec_.put(nullptr, 0, [&](const Frame &f) { hand_over(f, take); });
    }
    void clear() override { codec_.clear(), due_ = {}; }

private:
    void hand_over(const Frame &f, const Take &take)
    {
        // They come out in the order in which they are shown: so the next one is due at the earliest time still open.
        RawPicture p;
        if (!due_.empty())
            p.show = due_.top(), due_.pop();
        const bool pairs = f.format == kNv12;
        if ((f.format != kYuv420 && f.format != kYuv420Full && !pairs) || f.width <= 0 || f.height <= 0)
            return;
        p.width = f.width, p.height = f.height;
        p.y = f.data[0], p.u = f.data[1], p.v = pairs ? f.data[1] + 1 : f.data[2];
        p.y_step = f.linesize[0], p.uv_step = f.linesize[1], p.uv_skip = pairs ? 2 : 1;
        take(p);
    }

    Codec codec_;
    std::priority_queue<double, std::vector<double>, std::greater<>> due_;
};

class Sounds final : public SoundDecoder
{
public:
    bool make(int rate, std::string &why)
    {
        rate_ = rate;
        return codec_.make("aac", "1", why);
    }
    bool put(const std::vector<std::uint8_t> &packet, const Take &take) override
    {
        return codec_.put(packet.data(), packet.size(), [&](const Frame &f) {
            if (f.format != kFloatPlanes || f.nb_samples <= 0 || !f.data[0])
                return;
            const auto *const left = reinterpret_cast<const float *>(f.data[0]);
            const auto *const right = f.data[1] ? reinterpret_cast<const float *>(f.data[1]) : left;
            pair_.resize(std::size_t(f.nb_samples) * 2);
            for (std::size_t i = 0; i < std::size_t(f.nb_samples); ++i)
                pair_[i * 2] = left[i], pair_[i * 2 + 1] = right[i];
            // Twice as many as a packet has: the high tones were added, at twice the rate.
            take(pair_.data(), std::size_t(f.nb_samples), rate_ * std::max(1, f.nb_samples / 1024));
        });
    }
    void clear() override { codec_.clear(); }

private:
    Codec codec_;
    std::vector<float> pair_;
    int rate_ = 44100;
};

} // namespace

std::unique_ptr<PictureDecoder> picture_decoder(int, int, std::string &why)
{
    auto made = std::make_unique<Pictures>();
    return made->make(why) ? std::unique_ptr<PictureDecoder>(std::move(made)) : nullptr;
}

std::unique_ptr<SoundDecoder> sound_decoder(int rate, int, std::string &why)
{
    auto made = std::make_unique<Sounds>();
    return made->make(rate, why) ? std::unique_ptr<SoundDecoder>(std::move(made)) : nullptr;
}

bool decoders_here()
{
    static const bool here = Library::get().ok && (Library::get().find("h264") || Library::get().find("libopenh264")) && Library::get().find("aac");
    return here;
}

} // namespace bf::reborn::media

#endif

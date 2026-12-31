// Windows' own decoders, through Media Foundation (bf/reborn/media/decoders.h).
//
// The two decoders are asked for each packet by hand (as "transforms"), without Media Foundation's own player: so the sound goes
// where the player's settings say, the picture into our menu, and the file comes through our own reader. mfplat.dll is looked for
// while the program runs: some editions of Windows (N) have none, and the program must start there too.
#include "bf/reborn/media/decoders.h"

#if defined(_WIN32)

#include <windows.h>

#include <initguid.h>

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <objbase.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace bf::reborn::media
{
namespace
{

constexpr CLSID kPictures{0x62CE7E72, 0x4C71, 0x4D20, {0xB1, 0x5D, 0x45, 0x28, 0x31, 0xA8, 0x7D, 0x9D}};
constexpr CLSID kSounds{0x32D186A7, 0x218F, 0x4C75, {0x88, 0x76, 0xDD, 0x77, 0x27, 0x3A, 0x89, 0x99}};

template <class T> class Ref
{
public:
    Ref() = default;
    Ref(const Ref &) = delete;
    Ref &operator=(const Ref &) = delete;
    ~Ref() { drop(); }
    void drop()
    {
        if (p_)
            p_->Release();
        p_ = nullptr;
    }
    T **out() { return drop(), &p_; }
    T *operator->() const { return p_; }
    T *get() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }

private:
    T *p_ = nullptr;
};

struct Platform
{
    HRESULT(STDAPICALLTYPE *startup)(ULONG, DWORD) = nullptr;
    HRESULT(STDAPICALLTYPE *type)(IMFMediaType **) = nullptr;
    HRESULT(STDAPICALLTYPE *sample)(IMFSample **) = nullptr;
    HRESULT(STDAPICALLTYPE *buffer)(DWORD, IMFMediaBuffer **) = nullptr;
    bool ok = false;

    static const Platform &get()
    {
        static const Platform platform = [] {
            Platform p;
            const HMODULE dll = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!dll)
                return p;
            const auto take = [dll](auto &to, const char *what) { to = reinterpret_cast<std::remove_reference_t<decltype(to)>>(reinterpret_cast<void *>(GetProcAddress(dll, what))); };
            take(p.startup, "MFStartup"), take(p.type, "MFCreateMediaType"), take(p.sample, "MFCreateSample"), take(p.buffer, "MFCreateMemoryBuffer");
            // Never shut down again: a film that ends on its own thread must not take it from the next one.
            p.ok = p.startup && p.type && p.sample && p.buffer && SUCCEEDED(p.startup(MF_VERSION, MFSTARTUP_LITE));
            return p;
        }();
        return platform;
    }
};

std::string words(const char *what, HRESULT hr)
{
    char text[160];
    std::snprintf(text, sizeof(text), "%s (0x%08lX)", what, static_cast<unsigned long>(hr));
    return text;
}

// One decoder and what both kinds of it have in common.
class Transform
{
public:
    bool make(const CLSID &which, std::string &why)
    {
        if (!Platform::get().ok)
            return why = "Windows has no Media Foundation here", false;
        const HRESULT hr = CoCreateInstance(which, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IMFTransform), reinterpret_cast<void **>(mft_.out()));
        return FAILED(hr) ? (why = words("no decoder", hr), false) : true;
    }
    bool begin(IMFMediaType *in, const GUID &wanted, std::string &why)
    {
        wanted_ = wanted;
        HRESULT hr = mft_->SetInputType(0, in, 0);
        if (FAILED(hr))
            return why = words("the decoder does not take this kind", hr), false;
        if (!choose())
            return why = "the decoder gives no picture or sound that we know", false;
        mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        return true;
    }
    template <class F> bool put(const std::vector<std::uint8_t> &packet, double when, F &&take)
    {
        const Platform &p = Platform::get();
        Ref<IMFSample> sample;
        Ref<IMFMediaBuffer> buffer;
        BYTE *to = nullptr;
        if (FAILED(p.sample(sample.out())) || FAILED(p.buffer(DWORD(packet.size()), buffer.out())) || FAILED(buffer->Lock(&to, nullptr, nullptr)))
            return false;
        std::memcpy(to, packet.data(), packet.size());
        buffer->Unlock();
        buffer->SetCurrentLength(DWORD(packet.size()));
        sample->AddBuffer(buffer.get());
        sample->SetSampleTime(LONGLONG(when * 1e7));
        HRESULT hr = mft_->ProcessInput(0, sample.get(), 0);
        if (hr == MF_E_NOTACCEPTING)
        {
            drain(take);
            hr = mft_->ProcessInput(0, sample.get(), 0);
        }
        drain(take);
        return SUCCEEDED(hr);
    }
    template <class F> void rest(F &&take)
    {
        mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        mft_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        drain(take);
    }
    void clear()
    {
        mft_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    }
    IMFMediaType *type() const { return type_.get(); }

private:
    bool choose()
    {
        for (DWORD i = 0;; ++i)
        {
            Ref<IMFMediaType> type;
            GUID kind{};
            if (FAILED(mft_->GetOutputAvailableType(0, i, type.out())))
                return false;
            if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &kind)) || kind != wanted_)
                continue;
            if (FAILED(mft_->SetOutputType(0, type.get(), 0)))
                continue;
            return SUCCEEDED(mft_->GetOutputCurrentType(0, type_.out()));
        }
    }
    template <class F> void drain(F &&take)
    {
        for (int changes = 0; changes < 8;)
        {
            MFT_OUTPUT_STREAM_INFO info{};
            if (FAILED(mft_->GetOutputStreamInfo(0, &info)))
                return;
            const Platform &p = Platform::get();
            Ref<IMFSample> own;
            MFT_OUTPUT_DATA_BUFFER out{};
            if (!(info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)))
            {
                Ref<IMFMediaBuffer> buffer;
                if (FAILED(p.sample(own.out())) || FAILED(p.buffer(std::max<DWORD>(info.cbSize, 64u << 10), buffer.out())))
                    return;
                own->AddBuffer(buffer.get());
                out.pSample = own.get();
            }
            DWORD status = 0;
            const HRESULT hr = mft_->ProcessOutput(0, 1, &out, &status);
            if (out.pEvents)
                out.pEvents->Release();
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
            {
                ++changes;
                if (!choose())
                    return;
                continue;
            }
            if (SUCCEEDED(hr) && out.pSample)
            {
                Ref<IMFMediaBuffer> whole;
                LONGLONG when = 0;
                out.pSample->GetSampleTime(&when);
                BYTE *data = nullptr;
                DWORD size = 0;
                if (SUCCEEDED(out.pSample->ConvertToContiguousBuffer(whole.out())) && SUCCEEDED(whole->Lock(&data, nullptr, &size)))
                {
                    take(data, std::size_t(size), double(when) * 1e-7);
                    whole->Unlock();
                }
            }
            if (out.pSample && out.pSample != own.get())
                out.pSample->Release();
            if (FAILED(hr))
                return;
        }
    }

    Ref<IMFTransform> mft_;
    Ref<IMFMediaType> type_;
    GUID wanted_{};
};

class Pictures final : public PictureDecoder
{
public:
    bool make(int width, int height, std::string &why)
    {
        Ref<IMFMediaType> in;
        if (!mft_.make(kPictures, why) || FAILED(Platform::get().type(in.out())))
            return false;
        in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        in->SetUINT64(MF_MT_FRAME_SIZE, UINT64(UINT32(width)) << 32 | UINT32(height));
        in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_MixedInterlaceOrProgressive);
        width_ = width, height_ = height;
        return mft_.begin(in.get(), MFVideoFormat_NV12, why);
    }
    bool put(const std::vector<std::uint8_t> &packet, double show, const Take &take) override
    {
        return mft_.put(packet, show, [&](const BYTE *data, std::size_t size, double when) { hand_over(data, size, when, take); });
    }
    void rest(const Take &take) override
    {
        mft_.rest([&](const BYTE *data, std::size_t size, double when) { hand_over(data, size, when, take); });
    }
    void clear() override { mft_.clear(); }

private:
    void hand_over(const BYTE *data, std::size_t size, double when, const Take &take)
    {
        // The decoder's picture is as large as the code makes it (whole blocks of 16); the film's own size is a part of it.
        UINT64 frame = 0;
        UINT32 step = 0;
        if (!mft_.type() || FAILED(mft_.type()->GetUINT64(MF_MT_FRAME_SIZE, &frame)))
            return;
        const int wide = int(frame >> 32), high = int(frame & 0xFFFFFFFFu);
        const int line = SUCCEEDED(mft_.type()->GetUINT32(MF_MT_DEFAULT_STRIDE, &step)) && int(step) > 0 ? int(step) : wide;
        if (size < std::size_t(line) * std::size_t(high) * 3 / 2)
            return;
        RawPicture p;
        p.width = std::min(width_, wide), p.height = std::min(height_, high);
        p.y = data, p.u = data + std::size_t(line) * std::size_t(high), p.v = p.u + 1;
        p.y_step = p.uv_step = line, p.uv_skip = 2, p.show = when;
        take(p);
    }

    Transform mft_;
    int width_ = 0, height_ = 0;
};

class Sounds final : public SoundDecoder
{
public:
    bool make(int rate, int channels, std::string &why)
    {
        Ref<IMFMediaType> in;
        if (!mft_.make(kSounds, why) || FAILED(Platform::get().type(in.out())))
            return false;
        in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        in->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, UINT32(rate));
        in->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, UINT32(channels));
        in->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 1); // with an ADTS head
        const std::uint8_t more[12] = {1, 0, 0xFE, 0}; // HEAACWAVEINFO behind its WAVEFORMATEX: ADTS, a level that nobody names
        in->SetBlob(MF_MT_USER_DATA, more, sizeof(more));
        return mft_.begin(in.get(), MFAudioFormat_Float, why);
    }
    bool put(const std::vector<std::uint8_t> &packet, const Take &take) override
    {
        return mft_.put(packet, 0, [&](const BYTE *data, std::size_t size, double) {
            UINT32 rate = 0, channels = 0;
            if (!mft_.type() || FAILED(mft_.type()->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)) ||
                FAILED(mft_.type()->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels)) || !channels)
                return;
            const std::size_t pairs = size / (sizeof(float) * channels);
            pair_.resize(pairs * 2);
            const float *const from = reinterpret_cast<const float *>(data);
            for (std::size_t i = 0; i < pairs; ++i)
                pair_[i * 2] = from[i * channels], pair_[i * 2 + 1] = from[i * channels + (channels > 1 ? 1 : 0)];
            take(pair_.data(), pairs, int(rate));
        });
    }
    void clear() override { mft_.clear(); }

private:
    Transform mft_;
    std::vector<float> pair_;
};

} // namespace

std::unique_ptr<PictureDecoder> picture_decoder(int width, int height, std::string &why)
{
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    auto made = std::make_unique<Pictures>();
    return made->make(width, height, why) ? std::unique_ptr<PictureDecoder>(std::move(made)) : nullptr;
}

std::unique_ptr<SoundDecoder> sound_decoder(int rate, int channels, std::string &why)
{
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    auto made = std::make_unique<Sounds>();
    return made->make(rate, channels, why) ? std::unique_ptr<SoundDecoder>(std::move(made)) : nullptr;
}

bool decoders_here()
{
    // The file of the picture decoder is looked for, not loaded: this is asked by the thread that draws.
    static const bool here = [] {
        wchar_t system[MAX_PATH];
        const UINT n = GetSystemDirectoryW(system, MAX_PATH);
        return n > 0 && n < MAX_PATH - 20 && GetFileAttributesW((std::wstring(system) + L"\\msmpeg2vdec.dll").c_str()) != INVALID_FILE_ATTRIBUTES;
    }();
    return here;
}

} // namespace bf::reborn::media

#endif

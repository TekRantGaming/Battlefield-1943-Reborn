// The system's own decoders for H.264 and AAC.
//
// Both kinds are patented, and the licences for their use belong to whoever ships a decoder. So the program ships none: on Windows
// it asks Media Foundation, which is a part of Windows, on Linux the libavcodec that the system has, found while the program runs.
// Where neither is there (an edition of Windows without its media parts, a Linux without the package) the film cannot be shown and
// the page says so. docs/r2d/extras.md has the whole of it.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace bf::reborn::media
{

// A decoded picture, valid while it is handed over.
struct RawPicture
{
    int width = 0, height = 0;
    const std::uint8_t *y = nullptr, *u = nullptr, *v = nullptr;
    int y_step = 0, uv_step = 0; // from one line to the next
    int uv_skip = 1;             // from one value to the next: 2 where U and V lie in turn
    double show = 0;             // seconds
};

class PictureDecoder
{
public:
    using Take = std::function<void(const RawPicture &)>;
    virtual ~PictureDecoder() = default;
    virtual bool put(const std::vector<std::uint8_t> &packet, double show, const Take &take) = 0;
    virtual void rest(const Take &take) = 0; // the film is over: what is still inside
    virtual void clear() = 0;                // another place in the film
};

class SoundDecoder
{
public:
    // Left and right in turn.
    using Take = std::function<void(const float *samples, std::size_t pairs, int rate)>;
    virtual ~SoundDecoder() = default;
    virtual bool put(const std::vector<std::uint8_t> &packet, const Take &take) = 0;
    virtual void clear() = 0;
};

// On the thread that will use them. Null when the system has none; `why` is for the log.
std::unique_ptr<PictureDecoder> picture_decoder(int width, int height, std::string &why);
std::unique_ptr<SoundDecoder> sound_decoder(int rate, int channels, std::string &why);

// Whether this system has them, asked once and quickly.
bool decoders_here();

// To 8 bit RGB with a full alpha, `out` of width * height * 4. Colours after BT.709 from 720 lines on, else after BT.601.
void to_rgba(const RawPicture &picture, std::uint8_t *out);

} // namespace bf::reborn::media

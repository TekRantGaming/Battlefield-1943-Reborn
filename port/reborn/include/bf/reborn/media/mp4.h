// What an mp4 file holds: where each picture and each piece of sound lies in it, and when it is due.
//
// Only what the films under EXTRAS need: one H.264 picture track and one AAC sound track, whole files (no fragments). The packets
// come out in the form in which every decoder takes them without a word about the file: H.264 with start codes and its settings
// in front of each whole picture (Annex B), AAC with an ADTS head.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace bf::reborn::media
{

struct Mp4Sample
{
    std::uint64_t at = 0; // in the file
    std::uint32_t size = 0;
    double decode = 0, show = 0; // seconds
    bool whole = true;           // a picture that needs no other
};

struct Mp4Picture
{
    int width = 0, height = 0;
    double aspect = 0; // of the picture as it is shown
    int length_size = 4;
    std::vector<std::uint8_t> settings; // SPS and PPS, with start codes
    std::vector<Mp4Sample> samples;
};

struct Mp4Sound
{
    int kind = 2, rate_index = 4, rate = 44100, channels = 2; // of the AAC's own settings
    std::vector<Mp4Sample> samples;
};

struct Mp4
{
    double seconds = 0;
    Mp4Picture picture;
    Mp4Sound sound;
};

// Reads the file's table of contents through `read` (at, to, size; false when it cannot). False when it is not a film of the kind
// above.
bool read_mp4(const std::function<bool(std::uint64_t, void *, std::size_t)> &read, Mp4 &out);
// The table itself (what is in the box "moov").
bool parse_moov(const std::uint8_t *data, std::size_t size, Mp4 &out);

// The packet of one picture or piece of sound, from its bytes in the file.
void picture_packet(const Mp4Picture &track, const Mp4Sample &sample, const std::uint8_t *data, std::vector<std::uint8_t> &out);
void sound_packet(const Mp4Sound &track, const std::uint8_t *data, std::size_t size, std::vector<std::uint8_t> &out);

// The last whole picture that is due at `seconds` or before it, and the piece of sound that plays then.
std::size_t picture_before(const Mp4Picture &track, double seconds);
std::size_t sound_at(const Mp4Sound &track, double seconds);

} // namespace bf::reborn::media

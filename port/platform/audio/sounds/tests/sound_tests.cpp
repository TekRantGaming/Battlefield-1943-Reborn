// Host tests of the decoder of the game's sounds, on made up data (made_sound.h). No FFmpeg and no game file.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <thread>

#include "../frames_ahead.h"
#include "../game_samples.h"
#include "../sound_decoder.h"
#include "made_sound.h"

using namespace bf::audio::sounds;
using namespace bf::audio::sounds::made;

namespace {

int g_checks = 0, g_failed = 0;

void check(bool ok, const std::string &what)
{
    ++g_checks;
    if (ok)
        return;
    if (++g_failed <= 30)
        std::printf("FAIL: %s\n", what.c_str());
}

std::string n(long long v)
{
    return std::to_string(v);
}

std::uint32_t number_of(const std::uint8_t *input)
{
    const std::uint32_t at = (input[0] >> 5) + 15;
    std::uint32_t v = 0;
    for (std::uint32_t i = at; i < at + 32; ++i)
        v = v << 1 | (input[1 + i / 8] >> (7 - i % 8) & 1);
    return v;
}

// Every frame of a chunk in its order, from each frame on, with a seek table and without.
void test_reader(std::mt19937 &random)
{
    std::uint8_t input[kFrameInputBytes];
    for (int round = 0; round < 300; ++round) {
        const std::uint32_t streams = 1 + random() % 3, frames = 1 + random() % 40;
        const std::uint32_t most = round % 3 == 0 ? 32766 : round % 3 == 1 ? 6000 : 400;
        const MadeChunk made = make_chunk(random, streams, 0, frames, most, round & 3);
        const int rates[4] = {24000, 32000, 44100, 48000};
        for (std::uint32_t s = 0; s < streams; ++s) {
            check(FrameReader::sample_rate(made.bytes.data(), s) == rates[round & 3], "the sample rate");
            for (int seek = 0; seek < 2; ++seek)
                for (std::uint32_t from = 0; from < frames; from += 1 + random() % 5) {
                    FrameReader reader;
                    const bool open = reader.open(made.bytes.data(), s, seek ? made.seek_table.data() : nullptr, from);
                    const std::string where = "round " + n(round) + ", stream " + n(s) + ", from " + n(from) +
                                              (seek ? " by the table" : "");
                    check(open, "opened: " + where);
                    std::uint32_t frame = from;
                    while (reader.next(input)) {
                        check(number_of(input) == (s << 24 | frame), "frame " + n(frame) + ": " + where);
                        ++frame;
                    }
                    check(frame == frames, "the last frame, " + n(frame) + " of " + n(frames) + ": " + where);
                }
            FrameReader reader;
            check(!reader.open(made.bytes.data(), s, nullptr, frames) && !reader.next(input), "a frame behind the end");
            check(!reader.open(made.bytes.data(), s, made.seek_table.data(), frames), "the same by the table");
        }
    }
}

// The numbers of a seek table, in each of their five forms.
void test_seek_numbers(std::mt19937 &random)
{
    // One packet with one frame behind packets that hold none: the table says how many frames each has, and the
    // reader believes it. So a big number in the table's first place must lead over the first packet.
    const std::uint32_t numbers[] = {0,     1,      191,    192,     193,     12479,      12480,     12481,
                                     798911, 798912, 798913, 5000000, 51130559, 51130560, 0x7FFFFFFF};
    std::uint8_t input[kFrameInputBytes];
    const MadeChunk first = make_chunk(random, 1, 0, 1, 400);
    for (const std::uint32_t v : numbers) {
        std::vector<std::uint8_t> chunk;
        // Two packets with a frame each: the first one filled up to 2048 bytes.
        std::vector<std::uint8_t> packet(first.bytes.begin() + 4, first.bytes.end());
        packet.resize(2048);
        const MadeChunk second = make_chunk(random, 1, 7, 1, 400);
        put_word(chunk, std::uint32_t(4 + 2048 + second.bytes.size() - 4) << 2 | 3);
        chunk.insert(chunk.end(), packet.begin(), packet.end());
        chunk.insert(chunk.end(), second.bytes.begin() + 4, second.bytes.end());
        std::vector<std::uint8_t> table;
        put_word(table, 4);
        if (v < 192) {
            table.push_back(std::uint8_t(v));
        } else if (v < 192 + 0x3000) {
            const std::uint32_t x = v - 192;
            table.push_back(std::uint8_t(0xC0 | x >> 8)), table.push_back(std::uint8_t(x));
        } else if (v < 12480 + 0xC0000) {
            const std::uint32_t x = v - 12480;
            table.push_back(std::uint8_t(0xF0 | x >> 16)), table.push_back(std::uint8_t(x >> 8));
            table.push_back(std::uint8_t(x));
        } else if (v < 798912 + 0x3000000) {
            const std::uint32_t x = v - 798912;
            table.push_back(std::uint8_t(0xFC | x >> 24)), table.push_back(std::uint8_t(x >> 16));
            table.push_back(std::uint8_t(x >> 8)), table.push_back(std::uint8_t(x));
        } else {
            table.push_back(0xFF);
            put_word(table, v);
        }
        table.push_back(1);
        FrameReader reader;
        check(reader.open(chunk.data(), 0, table.data(), v) && reader.next(input) && number_of(input) == 7,
              "over a packet of " + n(v) + " frames by the table");
    }
}

// What the mixer does with one sound: a queue of chunks, played in steps of any size up to 256.
FramesAhead *g_ahead = nullptr;  // null in the first round of the tests

struct Player {
    explicit Player(std::uint32_t channels) : channels(channels), decoder(frames, channels, g_ahead) {}

    struct Queued {
        MadeChunk made;
        Chunk chunk;
        std::uint32_t first_frame;  // the number of its frame 0
        std::uint32_t frames;
    };

    Queued &queue(std::mt19937 &random, std::uint32_t first_frame, std::uint32_t frame_count, std::int32_t start,
                  std::int32_t end, bool goes_on, bool by_table)
    {
        chunks.push_back({make_chunk(random, (channels + 1) / 2, first_frame, frame_count, 3000), {}, first_frame,
                          frame_count});
        Queued &q = chunks.back();
        q.chunk = {nullptr, nullptr, start, end, goes_on};
        table_wanted.push_back(by_table);
        return q;
    }

    Chunk chunk_at(std::size_t i)
    {
        if (i >= visible || i >= chunks.size())
            return {};
        Chunk c = chunks[i].chunk;
        c.data = chunks[i].made.bytes.data();
        c.seek_table = table_wanted[i] ? chunks[i].made.seek_table.data() : nullptr;
        return c;
    }

    // Plays chunk i to its end and checks each sample against `expected(sample, stream, channel in stream)`.
    template <class F>
    void play(std::mt19937 &random, std::size_t i, const std::string &what, F expected)
    {
        const Chunk c = chunk_at(i);
        std::int32_t at = c.start;
        std::vector<std::uint32_t> buffer(channels * 300);
        int wrong = 0;
        std::int32_t first_wrong = -1;
        while (at < c.end) {
            const std::uint32_t count = std::min<std::uint32_t>(1 + random() % 256, std::uint32_t(c.end - at));
            std::fill(buffer.begin(), buffer.end(), 0xAAAAAAAA);
            decoder.decode(c, chunk_at(i + 1), count, reinterpret_cast<std::uint8_t *>(buffer.data()), 300 * 4);
            for (std::uint32_t ch = 0; ch < channels; ++ch) {
                for (std::uint32_t s = 0; s < count; ++s) {
                    std::uint32_t v = buffer[ch * 300 + s];
                    v = v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24;
                    float x;
                    std::memcpy(&x, &v, sizeof x);
                    if (x * 32768.0f != float(expected(at + std::int32_t(s), ch / 2, ch % 2)) && !wrong++)
                        first_wrong = at + std::int32_t(s);
                }
                if (buffer[ch * 300 + count] != 0xAAAAAAAA)
                    ++wrong;
            }
            at += std::int32_t(count);
        }
        check(!wrong, what + ": " + n(wrong) + " samples wrong, the first at " + n(first_wrong));
    }

    std::uint32_t channels;
    MadeFrames frames;
    std::vector<Queued> chunks;
    std::vector<bool> table_wanted;
    std::size_t visible = 1000000;  // how many chunks are in the queue already
    SoundDecoder decoder;
};

constexpr std::int32_t kOwn = 192;            // where a frame's own samples start in what the decoder gives
constexpr std::int32_t kBegins = kOwn + 384;  // and sample 0 of a chunk that begins a sound

// Sample `at` of what the frames from number `first` on give, in a stream.
std::int32_t from_frames(std::uint32_t first, std::int32_t at, std::uint32_t stream, std::uint32_t channel)
{
    return made_step(stream << 24 | (first + std::uint32_t(at) / 512), channel, std::uint32_t(at) % 512);
}

void test_decoder(std::mt19937 &random)
{
    for (int round = 0; round < 200; ++round) {
        const std::uint32_t channels = 1 + random() % 6;
        const std::string what = n(channels) + " channels, round " + n(round);
        Player player(channels);

        // A sound in three chunks. The first one leads in with a frame; each one's last 192 samples are in the next.
        const std::uint32_t a = 2 + random() % 6, b = 1 + random() % 6, c = 2 + random() % 6;
        player.queue(random, 0, a, 0, std::int32_t(a * 512 - 384), false, false);
        player.queue(random, a, b, 0, std::int32_t(b * 512), true, false);
        const std::int32_t rest = std::int32_t(c * 512) - kOwn - std::int32_t(random() % 300);
        player.queue(random, a + b, c, 0, rest, true, false);
        // The same sound again: a loop back to its middle, by the seek table and without it.
        const std::int32_t middle = std::int32_t(random() % (a * 512 - 384));
        player.queue(random, 0, a, middle, std::int32_t(a * 512 - 384), false, round & 1);
        player.queue(random, a, b, 0, std::int32_t(b * 512), true, false);

        player.play(random, 0, "the first chunk, " + what,
                    [&](std::int32_t s, std::uint32_t st, std::uint32_t ch) { return from_frames(0, kBegins + s, st, ch); });
        player.play(random, 1, "the second chunk, " + what, [&](std::int32_t s, std::uint32_t st, std::uint32_t ch) {
            return from_frames(a, kOwn + s, st, ch);
        });
        player.play(random, 2, "the third chunk, " + what, [&](std::int32_t s, std::uint32_t st, std::uint32_t ch) {
            return from_frames(a + b, kOwn + s, st, ch);
        });
        // The stand in's frames do not overlap, so a start in the middle gives the right samples at once.
        player.play(random, 3, "a loop, " + what,
                    [&](std::int32_t s, std::uint32_t st, std::uint32_t ch) { return from_frames(0, kBegins + s, st, ch); });
        // The last chunk ends 192 samples behind its frames, and no chunk follows.
        player.play(random, 4, "the end, " + what, [&](std::int32_t s, std::uint32_t st, std::uint32_t ch) {
            return kOwn + s < std::int32_t(b * 512) ? from_frames(a, kOwn + s, st, ch) : 0;
        });
        check(player.decoder.take_faults().frames == 0, "no frame is bad, " + what);
    }
}

// The next chunk comes only when the one before it has ended: 192 samples are missing, and no sample comes late.
void test_late_chunk(std::mt19937 &random)
{
    Player player(2);
    player.queue(random, 0, 4, 0, 4 * 512 - 384, false, false);
    player.queue(random, 4, 3, 0, 3 * 512, true, false);
    player.queue(random, 7, 3, 0, 3 * 512 - 200, true, false);
    player.visible = 1;
    player.play(random, 0, "a chunk with none behind it", [&](std::int32_t s, std::uint32_t st, std::uint32_t ch) {
        return kBegins + s < 4 * 512 ? from_frames(0, kBegins + s, st, ch) : 0;
    });
    player.visible = 3;
    player.play(random, 1, "the late chunk", [&](std::int32_t s, std::uint32_t st, std::uint32_t ch) {
        return from_frames(4, kOwn + s, st, ch);
    });
    player.play(random, 2, "the one behind it", [&](std::int32_t s, std::uint32_t st, std::uint32_t ch) {
        return from_frames(7, kOwn + s, st, ch);
    });
}

// Chunks with fewer frames than they are asked for, and with more.
void test_wrong_counts(std::mt19937 &random)
{
    Player player(1);
    player.queue(random, 0, 3, 0, 5 * 512, false, false);
    player.queue(random, 100, 9, 0, 2 * 512, true, false);
    player.queue(random, 200, 4, 0, 4 * 512 - 384, false, false);
    player.play(random, 0, "too few frames", [&](std::int32_t s, std::uint32_t, std::uint32_t) {
        const std::int32_t at = kBegins + s;
        return at < 3 * 512 ? from_frames(0, at, 0, 0) : at < 3 * 512 + kOwn ? from_frames(100, at - 3 * 512, 0, 0) : 0;
    });
    player.play(random, 1, "too many frames", [&](std::int32_t s, std::uint32_t, std::uint32_t) {
        return from_frames(100, kOwn + s, 0, 0);
    });
    player.play(random, 2, "the chunk after", [&](std::int32_t s, std::uint32_t, std::uint32_t) {
        return kBegins + s < 4 * 512 ? from_frames(200, kBegins + s, 0, 0) : 0;
    });
}

// Damaged data: any samples may come, but it ends, and reads nothing outside the chunk (a guard of the same bytes on
// both sides would not show that, so the chunk is its own block of memory for a checker to watch).
void test_damage(std::mt19937 &random)
{
    for (int round = 0; round < 2000; ++round) {
        MadeFrames frames;
        SoundDecoder decoder(frames, 2, g_ahead);
        MadeChunk made = make_chunk(random, 1, 0, 1 + random() % 12, random() % 5 ? 3000 : 32000);
        std::vector<std::uint8_t> bytes = made.bytes;
        for (std::uint32_t k = 1 + random() % 20; k; --k)
            if (bytes.size() > 8)
                bytes[4 + random() % (bytes.size() - 4)] = std::uint8_t(random());
        Chunk chunk{bytes.data(), nullptr, 0, 9 * 512, random() % 2 != 0};
        std::vector<std::uint8_t> out(2 * 256 * 4);
        for (int k = 0; k < 18; ++k)
            decoder.decode(chunk, {}, 256, out.data(), 256 * 4);
        ++g_checks;
    }
}

// Sounds that end at any moment, on two threads, while the thread beside them decodes their next frames.
void test_ended_sounds(std::mt19937 &random, FramesAhead &ahead)
{
    const MadeChunk made = make_chunk(random, 1, 0, 60, 3000);
    std::atomic<int> wrong{0};
    const auto play = [&](std::uint32_t seed) {
        MadeFrames frames;
        std::mt19937 own(seed);
        std::vector<std::uint32_t> out(2 * 256);
        for (int round = 0; round < 3000; ++round) {
            SoundDecoder decoder(frames, 2, &ahead);
            const Chunk chunk{made.bytes.data(), nullptr, 0, 60 * 512 - 384, false};
            const std::uint32_t steps = own() % 20;
            for (std::uint32_t k = 0; k < steps; ++k) {
                decoder.decode(chunk, {}, 256, reinterpret_cast<std::uint8_t *>(out.data()), 256 * 4);
                if (own() % 4 == 0)
                    std::this_thread::yield();
                for (std::uint32_t c = 0; c < 2; ++c)
                    for (std::uint32_t s = 0; s < 256; ++s) {
                        std::uint32_t v = out[c * 256 + s];
                        v = v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24;
                        float x;
                        std::memcpy(&x, &v, sizeof x);
                        wrong += x * 32768.0f != float(from_frames(0, kBegins + std::int32_t(k * 256 + s), 0, c));
                    }
            }
        }
    };
    std::thread other(play, 1943u);
    play(2009u);
    other.join();
    check(!wrong, "sounds that end at any moment: " + n(wrong) + " samples wrong");
}

void test_steps()
{
    // Rounding to the nearest step, to the even one between two, and the ends.
    float from[kFrameSamples] = {};
    std::uint32_t to[kFrameSamples];
    const float values[] = {0.0f, 1.0f, -1.0f, 2.0f, -2.0f, 0.5f / 32767.0f, 1.5f / 32767.0f, -0.5f / 32767.0f, 1e30f};
    const float wanted[] = {0.0f, 32767.0f, -32767.0f, 32767.0f, -32768.0f, 0.0f, 2.0f, 0.0f, -32768.0f};
    for (int i = 0; i < 9; ++i)
        from[i * 5] = values[i];
    to_game_samples(from, to);
    for (int i = 0; i < 9; ++i) {
        std::uint32_t v = to[i * 5];
        v = v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24;
        float x;
        std::memcpy(&x, &v, sizeof x);
        check(x * 32768.0f == wanted[i], "the step of value " + n(i) + ": " + std::to_string(x * 32768.0f));
    }
}

}  // namespace

int main()
{
    std::mt19937 random(1943);
    test_steps();
    test_reader(random);
    test_seek_numbers(random);
    FramesAhead ahead(nullptr);
    for (FramesAhead *way : {static_cast<FramesAhead *>(nullptr), &ahead}) {
        g_ahead = way;
        test_decoder(random);
        test_late_chunk(random);
        test_wrong_counts(random);
        test_damage(random);
    }
    test_ended_sounds(random, ahead);
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

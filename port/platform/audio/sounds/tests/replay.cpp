// Plays a capture of the game's sound decoder (capture.h) through SoundDecoder and FFmpeg and compares every sample with
// what the game got in that run. A capture holds sounds of the game, so it stays on the PC that made it.
//
//   replay <capture> [how many differences to describe] [ahead | due]
//
// ahead: the next frame of each sound is decoded by the thread beside, as in the program. The game asks in ticks, the replay
// without a break, so the thread is late more often here.
//
// Exit code 0: every sample is the same, apart from those of a chunk the decoder of the run had given up.
#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "../ffmpeg/ffmpeg_decoder.h"
#include "../sound_decoder.h"
#include "capture.h"

using namespace bf::audio::sounds;
namespace cap = bf::audio::sounds::capture;

namespace {

using std::int16_t;
using std::int32_t;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

struct Blob {
    const uint8_t *data;
    uint32_t size;
};

// What a chunk's streams hold, found by the reader alone.
struct Contents {
    int32_t frames = 0;         // of the first stream
    bool even = true;           // every stream has as many
    uint32_t heads = 0;         // the frames its packets' heads name
    uint32_t streams = 0, packets = 0;
};

uint32_t word(const uint8_t *p)
{
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

Contents contents(const Blob &blob)
{
    Contents c;
    std::vector<uint8_t> input(kFrameInputBytes);
    for (uint32_t at = 0; at + 4 <= blob.size; ++c.streams) {
        const uint32_t size = word(blob.data + at) >> 2;
        if (size < 4 || at + size > blob.size)
            break;
        FrameReader reader;
        reader.open(blob.data, c.streams, nullptr, 0);
        int32_t frames = 0;
        while (reader.next(input.data()))
            ++frames;
        if (!c.streams)
            c.frames = frames;
        c.even = c.even && frames == c.frames;
        for (uint32_t p = at + 4; p < at + size; p += 2048, ++c.packets)
            if (!c.streams)
                c.heads += word(blob.data + p) >> 26;
        at += size;
    }
    return c;
}

struct Queued {
    uint32_t data = 0, table = 0;  // the blobs' numbers
    int32_t start = 0, end = 0;    // 0: the slot is free
    bool goes_on = false;
    uint64_t when = 0;             // the event's number
};

// One decoder of the run, from its making until the next one takes its memory.
struct Life {
    uint32_t object, channels;
    std::unique_ptr<SoundDecoder> decoder;
    std::array<Queued, 32> slots;
    int32_t done = 0;                                      // of the chunk that is played
    std::vector<std::vector<int16_t>> theirs, ours;        // for each channel, all samples in their order
    struct Mark {
        std::size_t at;
        Queued chunk;
        bool late;  // it was not in the queue yet when the one before it ended
    };
    std::vector<Mark> marks;                               // where each chunk begins
    std::vector<std::pair<std::size_t, std::size_t>> given_up;
    uint64_t last_end = 0;                                 // the event at which the last chunk ended
};

float from_game(uint32_t v)
{
    v = v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24;
    float x;
    std::memcpy(&x, &v, sizeof x);
    return x;
}

}  // namespace

int main(int argc, char **argv)
{
    if (argc < 2) {
        std::printf("usage: replay <capture> [differences to describe]\n");
        return 2;
    }
    const int describe = argc > 2 ? std::atoi(argv[2]) : 20;
    std::unique_ptr<FramesAhead> ahead;
    if (argc > 3 && !std::strcmp(argv[3], "ahead"))
        ahead = std::make_unique<FramesAhead>(nullptr);
    std::vector<uint8_t> file;
    if (std::FILE *in = std::fopen(argv[1], "rb")) {
        std::vector<uint8_t> part(16 << 20);
        for (std::size_t got; (got = std::fread(part.data(), 1, part.size(), in)) > 0;)
            file.insert(file.end(), part.begin(), part.begin() + std::ptrdiff_t(got));
        std::fclose(in);
    }
    std::unordered_map<uint32_t, Blob> blobs;
    std::vector<std::unique_ptr<Life>> lives;
    std::unordered_map<uint32_t, Life *> current;
    std::map<std::pair<uint32_t, uint32_t>, uint64_t> threads;  // the calls by their kind and thread
    uint64_t events = 0, calls = 0, samples = 0, chunks = 0, late = 0, unknown = 0, bad_frames = 0;
    std::vector<uint32_t> buffer;
    std::chrono::steady_clock::duration spent{}, longest{};

    for (std::size_t at = 0; at + sizeof(cap::Event) <= file.size();) {
        cap::Event e;
        std::memcpy(&e, file.data() + at, sizeof e);
        at += sizeof e;
        if (e.bytes > file.size() - at)
            break;  // the run ended while this was written
        const uint8_t *bytes = file.data() + at;
        at += e.bytes;
        ++events;
        if (e.kind != cap::kBlob) {
            ++threads[{e.kind, e.a >> 16}];
            e.a &= 0xFFFF;
        }
        if (e.kind == cap::kBlob) {
            blobs[e.a] = {bytes, e.bytes};
        } else if (e.kind == cap::kCreate) {
            auto life = std::make_unique<Life>();
            life->object = e.decoder;
            life->channels = e.a;
            life->decoder = std::make_unique<SoundDecoder>(ffmpeg_frame_decoders(), e.a, ahead.get());
            life->theirs.resize(e.a);
            life->ours.resize(e.a);
            if (Life *before = current[e.decoder])
                before->decoder.reset();
            current[e.decoder] = life.get();
            lives.push_back(std::move(life));
        } else if (e.kind == cap::kQueue) {
            Life *life = current[e.decoder];
            if (!life) {
                ++unknown;
                continue;
            }
            life->slots[(e.a & 0xFF) % 32] = {e.d, e.e, int32_t(e.b), int32_t(e.c), (e.a & 256) != 0, events};
            ++chunks;
        } else if (e.kind == cap::kDecode) {
            Life *life = current[e.decoder];
            if (!life) {
                ++unknown;
                continue;
            }
            Queued &now = life->slots[e.a % 32];
            const Queued &then = life->slots[(e.a + 1) % 20];
            const auto chunk_of = [&](const Queued &q) {
                Chunk c;
                if (!q.end)
                    return c;
                c.data = blobs[q.data].data;
                c.seek_table = q.table ? blobs[q.table].data : nullptr;
                c.start = q.start;
                c.end = q.end;
                c.goes_on = q.goes_on;
                return c;
            };
            const uint32_t count = e.c, stride = 1024;
            if (count > stride)
                continue;
            if (!life->done) {
                const bool was_late = now.goes_on && life->last_end && now.when > life->last_end;
                life->marks.push_back({life->ours.empty() ? 0 : life->ours[0].size(), now, was_late});
                late += was_late;
            }
            buffer.assign(std::size_t(stride) * life->channels, 0);
            const auto begin = std::chrono::steady_clock::now();
            life->decoder->decode(chunk_of(now), chunk_of(then), count, reinterpret_cast<uint8_t *>(buffer.data()),
                                  stride * 4);
            const auto took = std::chrono::steady_clock::now() - begin;
            spent += took;
            longest = std::max(longest, took);
            bad_frames += life->decoder->take_faults().frames;
            ++calls;
            samples += std::uint64_t(count) * life->channels;
            if (e.d)
                life->given_up.push_back({life->ours[0].size(), life->ours[0].size() + count});
            for (uint32_t c = 0; c < life->channels; ++c) {
                for (uint32_t i = 0; i < count; ++i)
                    life->ours[c].push_back(int16_t(std::lrint(from_game(buffer[c * stride + i]) * 32768.0f)));
                const auto *old = reinterpret_cast<const int16_t *>(bytes) + std::size_t(c) * count;
                for (uint32_t i = 0; i < count; ++i) {
                    int16_t v;
                    std::memcpy(&v, old + i, sizeof v);
                    life->theirs[c].push_back(v);
                }
            }
            life->done += int32_t(count);
            if (life->done >= now.end - now.start) {
                life->done = 0;
                now.end = 0;
                life->last_end = events;
            }
        }
    }

    // What the chunks hold against what the game asks of them.
    std::map<std::string, int> shapes;
    std::map<uint32_t, Contents> known;
    for (const auto &life : lives)
        for (const auto &mark : life->marks) {
            const auto [it, fresh] = known.try_emplace(mark.chunk.data);
            if (fresh)
                it->second = contents(blobs[mark.chunk.data]);
            const Contents &c = it->second;
            const int32_t end = mark.chunk.end + (mark.chunk.goes_on ? 0 : 384);
            const int32_t needed = (end + 511) / 512;
            char text[160];
            std::snprintf(text, sizeof text, "%s%s: %+d frames%s%s%s", mark.chunk.goes_on ? "goes on" : "begins",
                          mark.chunk.start ? ", from its middle" : "", int(c.frames - needed),
                          c.even ? "" : ", streams differ", c.heads == uint32_t(c.frames) ? "" : ", heads differ",
                          mark.chunk.table ? ", with a seek table" : "");
            ++shapes[text];
        }

    uint64_t different = 0, in_given_up = 0;
    int described = 0;
    std::map<std::string, int> kinds;
    for (std::size_t n = 0; n < lives.size(); ++n) {
        const Life &life = *lives[n];
        if (life.ours.empty() || life.ours[0].empty())
            continue;
        const std::size_t size = life.ours[0].size();
        std::size_t first = size, last = 0;
        uint64_t count = 0;
        int most = 0;
        std::size_t up = 0;
        for (std::size_t i = 0; i < size; ++i) {
            while (up < life.given_up.size() && life.given_up[up].second <= i)
                ++up;
            const bool gave_up = up < life.given_up.size() && life.given_up[up].first <= i;
            for (uint32_t c = 0; c < life.channels; ++c) {
                const int d = std::abs(int(life.ours[c][i]) - int(life.theirs[c][i]));
                if (!d)
                    continue;
                if (gave_up) {
                    ++in_given_up;
                    continue;
                }
                ++count;
                most = std::max(most, d);
                first = std::min(first, i);
                last = i;
            }
        }
        if (!count)
            continue;
        different += count;
        // The chunk with the first difference, and whether their samples are ours at another time.
        std::size_t m = 0;
        while (m + 1 < life.marks.size() && life.marks[m + 1].at <= first)
            ++m;
        const Life::Mark &mark = life.marks[m];
        int shift = 0;
        bool shifted = false;
        const std::size_t span = 256, probe = std::min(first + 600, size > span ? size - span : 0);
        bool sound = false;
        for (std::size_t i = probe; i < std::min(size, probe + span); ++i)
            sound = sound || life.theirs[0][i] != 0;
        for (int d = -3072; sound && d <= 3072 && !shifted; ++d) {
            if (!d || (d < 0 && probe < std::size_t(-d)) || probe + std::size_t(std::max(d, 0)) + span > size)
                continue;
            if (std::equal(life.theirs[0].begin() + std::ptrdiff_t(probe),
                           life.theirs[0].begin() + std::ptrdiff_t(probe + span),
                           life.ours[0].begin() + std::ptrdiff_t(probe) + d))
                shift = d, shifted = true;
        }
        const std::string kind = std::string(mark.late ? "a late chunk" : mark.chunk.goes_on ? "a chunk that goes on"
                                                                                             : "a sound's begin") +
                                 (mark.chunk.start ? " from its middle" : "") +
                                 (shifted ? ", theirs is ours " + std::to_string(-shift) + " samples later" : "");
        ++kinds[kind];
        if (described++ < describe)
            std::printf("decoder %zu (%u channels, %zu samples, %zu chunks): %llu differ, by %d at most, from %zu to %zu; "
                        "the first in chunk %zu at %zu (%s%s, %d to %d): theirs %d, ours %d; %s\n",
                        n, life.channels, size, life.marks.size(), static_cast<unsigned long long>(count), most, first,
                        last, m, first - mark.at, mark.chunk.goes_on ? "goes on" : "begins", mark.late ? ", late" : "",
                        mark.chunk.start, mark.chunk.end, life.theirs[0][first], life.ours[0][first], kind.c_str());
    }

    const double ms = std::chrono::duration<double, std::milli>(spent).count();
    std::printf("%zu bytes, %llu events: %zu decoders, %llu chunks (%llu late), %llu calls, %llu samples, %llu events of "
                "decoders made before the capture\n",
                file.size(), static_cast<unsigned long long>(events), lives.size(),
                static_cast<unsigned long long>(chunks), static_cast<unsigned long long>(late),
                static_cast<unsigned long long>(calls), static_cast<unsigned long long>(samples),
                static_cast<unsigned long long>(unknown));
    for (const auto &[by, count] : threads)
        std::printf("  thread %u: %llu calls to %s\n", by.second, static_cast<unsigned long long>(count),
                    by.first == cap::kCreate ? "make a decoder" : by.first == cap::kQueue ? "queue a chunk" : "get samples");
    for (const auto &[text, count] : shapes)
        std::printf("  chunk %s: %d\n", text.c_str(), count);
    for (const auto &[text, count] : kinds)
        std::printf("  different in %d decoders: %s\n", count, text.c_str());
    std::printf("%llu frames could not be decoded; %.1f ms in all, %.1f us a call, the longest %.0f us\n",
                static_cast<unsigned long long>(bad_frames), ms, calls ? ms * 1000 / double(calls) : 0.0,
                std::chrono::duration<double, std::micro>(longest).count());
    std::printf("%llu of %llu samples differ, %llu more where the run's decoder had given up\n",
                static_cast<unsigned long long>(different), static_cast<unsigned long long>(samples),
                static_cast<unsigned long long>(in_given_up));
    return different || !samples ? 1 : 0;
}

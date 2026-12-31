// What an mp4 file holds (bf/reborn/media/mp4.h). The layout is that of ISO/IEC 14496-12 and 14496-15.
#include "bf/reborn/media/mp4.h"

#include <algorithm>
#include <cstring>

namespace bf::reborn::media
{
namespace
{

constexpr std::uint32_t name(const char (&s)[5])
{
    return std::uint32_t(std::uint8_t(s[0])) << 24 | std::uint32_t(std::uint8_t(s[1])) << 16 | std::uint32_t(std::uint8_t(s[2])) << 8 | std::uint8_t(s[3]);
}
constexpr std::size_t kMost = 2'000'000; // pictures or pieces of sound: no film has as many

struct View
{
    const std::uint8_t *data = nullptr;
    std::size_t size = 0;

    std::uint64_t number(std::size_t at, int bytes) const
    {
        std::uint64_t v = 0;
        for (int i = 0; i < bytes; ++i)
            v = v << 8 | (at + std::size_t(i) < size ? data[at + std::size_t(i)] : 0);
        return v;
    }
    std::uint32_t u32(std::size_t at) const { return std::uint32_t(number(at, 4)); }
    std::uint64_t u64(std::size_t at) const { return number(at, 8); }
    View from(std::size_t at) const { return at <= size ? View{data + at, size - at} : View{}; }

    // Each box in it: its name and what it holds.
    template <class F> void boxes(F &&each) const
    {
        for (std::size_t at = 0; at + 8 <= size;)
        {
            std::uint64_t length = u32(at);
            std::size_t head = 8;
            if (length == 1)
                length = u64(at + 8), head = 16;
            else if (length == 0)
                length = size - at;
            if (length < head || length > size - at)
                return;
            each(u32(at + 4), View{data + at + head, std::size_t(length) - head});
            at += std::size_t(length);
        }
    }
    View box(std::uint32_t which) const
    {
        View found;
        boxes([&](std::uint32_t n, View v) {
            if (n == which && !found.data)
                found = v;
        });
        return found;
    }
};

std::vector<Mp4Sample> samples(View table, double scale, double shift)
{
    std::vector<Mp4Sample> out;
    const View sizes = table.box(name("stsz")), chunks = table.box(name("stsc")), times = table.box(name("stts"));
    const View later = table.box(name("ctts")), whole = table.box(name("stss"));
    View places = table.box(name("stco"));
    const int width = places.data ? 4 : 8;
    if (!places.data)
        places = table.box(name("co64"));
    // No table has more lines than it has room for: the numbers come from the web.
    const auto lines = [](View v, std::size_t per) { return v.size < 8 ? 0 : std::min<std::size_t>(v.u32(4), (v.size - 8) / per); };
    const std::size_t count = sizes.u32(8), chunk_count = lines(places, std::size_t(width));
    if (!sizes.data || !places.data || !chunks.data || !times.data || !count || count > kMost)
        return out;
    out.resize(count);
    const std::uint32_t one = sizes.u32(4);
    for (std::size_t i = 0; i < count; ++i)
        out[i].size = one ? one : sizes.u32(12 + i * 4);
    // where: so many in each chunk, one behind the other
    std::size_t next = 0;
    const std::size_t runs = lines(chunks, 12);
    for (std::size_t r = 0, chunk = 0; r < runs && next < count; ++r)
    {
        const std::size_t per = chunks.u32(8 + r * 12 + 4);
        const std::size_t until = r + 1 < runs ? std::min<std::size_t>(chunks.u32(8 + (r + 1) * 12) - 1, chunk_count) : chunk_count;
        for (; chunk < until && next < count; ++chunk)
        {
            std::uint64_t at = places.number(8 + chunk * std::size_t(width), width);
            for (std::size_t i = 0; i < per && next < count; ++i, ++next)
                out[next].at = at, at += out[next].size;
        }
    }
    out.resize(next);
    // when
    std::uint64_t now = 0;
    next = 0;
    for (std::size_t r = 0, n = lines(times, 8); r < n && next < out.size(); ++r)
        for (std::uint32_t i = 0, k = times.u32(8 + r * 8), step = times.u32(12 + r * 8); i < k && next < out.size(); ++i, now += step)
            out[next].decode = out[next].show = double(now) / scale - shift, ++next;
    out.resize(next);
    next = 0;
    for (std::size_t r = 0, n = lines(later, 8); r < n && next < out.size(); ++r)
        for (std::uint32_t i = 0, k = later.u32(8 + r * 8), by = later.u32(12 + r * 8); i < k && next < out.size(); ++i, ++next)
            out[next].show += double(std::int32_t(by)) / scale;
    if (whole.data)
    {
        for (Mp4Sample &s : out)
            s.whole = false;
        for (std::size_t i = 0, n = lines(whole, 4); i < n; ++i)
            if (const std::size_t at = whole.u32(8 + i * 4); at >= 1 && at <= out.size())
                out[at - 1].whole = true;
    }
    return out;
}

void add_unit(std::vector<std::uint8_t> &out, const std::uint8_t *data, std::size_t size)
{
    out.insert(out.end(), {0, 0, 0, 1});
    out.insert(out.end(), data, data + size);
}

bool picture_settings(View entry, Mp4Picture &out)
{
    // 78 bytes of the entry stand in front of its boxes
    out.width = int(entry.number(24, 2)), out.height = int(entry.number(26, 2));
    const View avc = entry.from(78).box(name("avcC"));
    if (!avc.data || avc.size < 7 || out.width <= 0 || out.height <= 0 || out.width > 4096 || out.height > 2304)
        return false;
    out.length_size = (avc.data[4] & 3) + 1;
    std::size_t at = 5;
    for (int part = 0; part < 2; ++part)
        for (int i = 0, n = part ? int(avc.number(at++, 1)) : int(avc.number(at++, 1)) & 31; i < n; ++i)
        {
            const std::size_t length = avc.number(at, 2);
            at += 2;
            if (at + length > avc.size)
                return false;
            add_unit(out.settings, avc.data + at, length);
            at += length;
        }
    out.aspect = double(out.width) / out.height;
    if (const View shape = entry.from(78).box(name("pasp")); shape.data && shape.u32(0) && shape.u32(4))
        out.aspect *= double(shape.u32(0)) / shape.u32(4);
    return !out.settings.empty();
}

bool sound_settings(View entry, Mp4Sound &out)
{
    out.channels = int(entry.number(16, 2)), out.rate = int(entry.u32(24) >> 16);
    const View es = entry.from(28).box(name("esds"));
    if (!es.data)
        return false;
    // Descriptors in one another: a number, a length in steps of 7 bits, what it holds.
    std::size_t at = 4;
    while (at + 2 < es.size)
    {
        const int tag = es.data[at++];
        std::size_t length = 0;
        for (int i = 0; i < 4 && at < es.size; ++i)
        {
            const std::uint8_t b = es.data[at++];
            length = length << 7 | (b & 127);
            if (!(b & 128))
                break;
        }
        if (tag == 3)
        {
            const int more = int(es.number(at + 2, 1));
            at += 3 + (more & 128 ? 2 : 0) + (more & 64 ? 1 + es.number(at + 3, 1) : 0) + (more & 32 ? 2 : 0);
        }
        else if (tag == 4)
        {
            if (es.number(at, 1) != 0x40) // AAC
                return false;
            at += 13;
        }
        else if (tag == 5)
        {
            if (length < 2 || at + 2 > es.size)
                return false;
            const int bits = int(es.number(at, 2));
            out.kind = bits >> 11, out.rate_index = bits >> 7 & 15;
            const int channels = bits >> 3 & 15;
            if (out.rate_index > 12 || out.kind > 31)
                return false;
            static constexpr int kRates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
            out.rate = kRates[out.rate_index];
            if (channels)
                out.channels = channels;
            return true;
        }
        else
        {
            at += length;
        }
    }
    return false;
}

} // namespace

bool parse_moov(const std::uint8_t *data, std::size_t size, Mp4 &out)
{
    out = {};
    View{data, size}.boxes([&](std::uint32_t which, View track) {
        if (which != name("trak"))
            return;
        const View media = track.box(name("mdia")), head = media.box(name("mdhd"));
        const std::uint32_t kind = media.box(name("hdlr")).u32(8);
        const View table = media.box(name("minf")).box(name("stbl"));
        const View entry = table.box(name("stsd")).from(8);
        if (!head.data || !table.data || !entry.data)
            return;
        const bool wide = head.data[0] == 1;
        const double scale = std::max<double>(1, head.u32(wide ? 20 : 12));
        const double length = double(wide ? head.u64(24) : head.u32(16)) / scale;
        // The list of edits: where in the track the film begins (its first pictures come later than they are decoded).
        double shift = 0;
        if (const View edits = track.box(name("edts")).box(name("elst")); edits.data && edits.u32(4))
        {
            const bool large = edits.data[0] == 1;
            const std::int64_t from = large ? std::int64_t(edits.u64(16)) : std::int32_t(edits.u32(12));
            if (from > 0)
                shift = double(from) / scale;
        }
        if (kind == name("vide") && out.picture.samples.empty())
        {
            const View avc = entry.box(name("avc1")).data ? entry.box(name("avc1")) : entry.box(name("avc3"));
            Mp4Picture picture;
            if (avc.data && picture_settings(avc, picture))
                picture.samples = samples(table, scale, shift), out.picture = std::move(picture), out.seconds = std::max(out.seconds, length);
        }
        else if (kind == name("soun") && out.sound.samples.empty())
        {
            Mp4Sound sound;
            if (const View aac = entry.box(name("mp4a")); aac.data && sound_settings(aac, sound))
                sound.samples = samples(table, scale, shift), out.sound = std::move(sound), out.seconds = std::max(out.seconds, length);
        }
    });
    return !out.picture.samples.empty();
}

bool read_mp4(const std::function<bool(std::uint64_t, void *, std::size_t)> &read, Mp4 &out)
{
    std::uint64_t at = 0;
    for (int i = 0; i < 32; ++i)
    {
        std::uint8_t head[16];
        if (!read(at, head, 8))
            return false;
        const View v{head, 16};
        std::uint64_t length = v.u32(0), skip = 8;
        if (length == 1)
        {
            if (!read(at + 8, head + 8, 8))
                return false;
            length = v.u64(8), skip = 16;
        }
        if (length < skip)
            return false;
        if (v.u32(4) == name("moov"))
        {
            if (length - skip > (64u << 20))
                return false;
            std::vector<std::uint8_t> table(std::size_t(length - skip));
            // In pieces: whoever keeps the file keeps no more of it than it must.
            for (std::size_t done = 0; done < table.size();)
            {
                const std::size_t piece = std::min<std::size_t>(table.size() - done, 256u << 10);
                if (!read(at + skip + done, table.data() + done, piece))
                    return false;
                done += piece;
            }
            return parse_moov(table.data(), table.size(), out);
        }
        at += length;
    }
    return false;
}

void picture_packet(const Mp4Picture &track, const Mp4Sample &sample, const std::uint8_t *data, std::vector<std::uint8_t> &out)
{
    out.clear();
    if (sample.whole)
        out = track.settings;
    for (std::size_t at = 0; at + std::size_t(track.length_size) <= sample.size;)
    {
        std::size_t length = 0;
        for (int i = 0; i < track.length_size; ++i)
            length = length << 8 | data[at++];
        if (length > sample.size - at)
            break;
        if (length)
            add_unit(out, data + at, length);
        at += length;
    }
}

void sound_packet(const Mp4Sound &track, const std::uint8_t *data, std::size_t size, std::vector<std::uint8_t> &out)
{
    const std::size_t all = size + 7;
    // Kinds above 4 (with the high tones added to a half rate) say so inside: their head is that of the plain kind.
    const int kind = track.kind >= 1 && track.kind <= 4 ? track.kind : 2, channels = std::min(track.channels, 7);
    out = {0xFF,
           0xF1,
           std::uint8_t((kind - 1) << 6 | track.rate_index << 2 | channels >> 2),
           std::uint8_t((channels & 3) << 6 | (all >> 11 & 3)),
           std::uint8_t(all >> 3),
           std::uint8_t((all & 7) << 5 | 0x1F),
           0xFC};
    out.insert(out.end(), data, data + size);
}

std::size_t picture_before(const Mp4Picture &track, double seconds)
{
    std::size_t best = 0;
    for (std::size_t i = 0; i < track.samples.size(); ++i)
    {
        if (track.samples[i].decode > seconds)
            break;
        if (track.samples[i].whole && track.samples[i].show <= seconds + 0.001)
            best = i;
    }
    return best;
}

std::size_t sound_at(const Mp4Sound &track, double seconds)
{
    const auto after = std::upper_bound(track.samples.begin(), track.samples.end(), seconds, [](double t, const Mp4Sample &s) { return t < s.show; });
    return after == track.samples.begin() ? 0 : std::size_t(after - track.samples.begin()) - 1;
}

} // namespace bf::reborn::media

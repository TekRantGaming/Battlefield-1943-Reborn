// Pictures and music for the EXTRAS pages (bf/reborn/media/pictures.h).
#include "bf/reborn/media/pictures.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>

#include <rex/logging.h>

#include "http.h"
#include "picture_decode.h"

namespace bf1943
{
bool ReadFbrbEntry(const std::filesystem::path &archive, const std::string &name, std::vector<uint8_t> &out); // shader_prep.cpp
bool EaAudioToWav(const std::vector<uint8_t> &wave_res, const std::vector<uint8_t> *stream, const std::filesystem::path &wav,
                  float scale); // game_music.cpp
namespace maps
{
bool WriteTexturePicture(const std::vector<uint8_t> &res, const std::filesystem::path &out); // shader_prep.cpp
}
} // namespace bf1943

namespace bf::reborn::media
{
namespace fs = std::filesystem;
namespace
{

constexpr std::uintmax_t kMostPictures = 40u << 20; // on the disk
constexpr std::uintmax_t kMostMusic = 150u << 20;

struct Queue
{
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<std::pair<PictureOrder, std::shared_ptr<LoadedPicture>>> orders;
    bool runs = false;
};
Queue &queue()
{
    static Queue &q = *new Queue; // the thread may outlive the program's end
    return q;
}

std::vector<std::uint8_t> file_bytes(const fs::path &path)
{
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

fs::path path_of(const std::string &utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }

fs::path cache_file(const fs::path &folder, const std::string &url)
{
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (const char c : url)
        h = (h ^ std::uint8_t(c)) * 0x100000001B3ull;
    char name[32];
    std::snprintf(name, sizeof(name), "%016llx.img", static_cast<unsigned long long>(h));
    return folder / name;
}

void trim_edges(std::vector<std::uint8_t> &rgba, int &width, int &height)
{
    int x0 = width, y0 = height, x1 = 0, y1 = 0;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            if (rgba[(std::size_t(y) * std::size_t(width) + std::size_t(x)) * 4 + 3] > 12)
                x0 = std::min(x0, x), x1 = std::max(x1, x + 1), y0 = std::min(y0, y), y1 = std::max(y1, y + 1);
    if (x1 <= x0 || (x0 == 0 && y0 == 0 && x1 == width && y1 == height))
        return;
    std::vector<std::uint8_t> out;
    out.reserve(std::size_t(x1 - x0) * std::size_t(y1 - y0) * 4);
    for (int y = y0; y < y1; ++y)
    {
        const auto row = rgba.begin() + std::ptrdiff_t(y) * width * 4;
        out.insert(out.end(), row + x0 * 4, row + x1 * 4);
    }
    rgba = std::move(out), width = x1 - x0, height = y1 - y0;
}

void fetch(const PictureOrder &order, LoadedPicture &to)
{
    for (const std::string &source : order.sources)
    {
        std::vector<std::uint8_t> bytes;
        if (source.starts_with("https://"))
        {
            const fs::path kept = cache_file(order.cache, source);
            bytes = file_bytes(kept);
            if (bytes.empty() && bf1943::HttpGet(source, bytes, nullptr, nullptr, 15000) && !bytes.empty() && bytes.size() < (4u << 20))
            {
                std::error_code error;
                fs::create_directories(order.cache, error);
                fs::path part = kept;
                part += ".part";
                std::ofstream(part, std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
                fs::rename(part, kept, error);
                keep_small(order.cache, kMostPictures, kept);
            }
        }
        else
        {
            bytes = file_bytes(path_of(source));
        }
        if (bytes.empty())
            continue;
        to.rgba = bf1943::DecodePicture(bytes.data(), bytes.size(), to.width, to.height);
        if (to.rgba.empty())
            continue;
        if (order.trim)
            trim_edges(to.rgba, to.width, to.height);
        if (order.widest && to.width > order.widest)
            smaller(to.rgba, to.width, to.height, order.widest);
        else if (order.grow && to.width <= 1024)
            larger(to.rgba, to.width, to.height, to.width <= 512 ? 4 : 2);
        return;
    }
}

void work()
{
    Queue &q = queue();
    std::unique_lock lock(q.mutex);
    for (;;)
    {
        if (!q.changed.wait_for(lock, std::chrono::seconds(20), [&] { return !q.orders.empty(); }))
        {
            q.runs = false;
            return;
        }
        auto [order, to] = std::move(q.orders.front());
        q.orders.pop_front();
        lock.unlock();
        fetch(order, *to);
        to->done.store(true, std::memory_order_release);
        lock.lock();
    }
}

} // namespace

std::shared_ptr<LoadedPicture> load_picture(PictureOrder order)
{
    auto to = std::make_shared<LoadedPicture>();
    Queue &q = queue();
    const std::lock_guard lock(q.mutex);
    q.orders.emplace_back(std::move(order), to);
    if (!q.runs)
        q.runs = true, std::thread(work).detach();
    q.changed.notify_one();
    return to;
}

void forget_pictures()
{
    Queue &q = queue();
    const std::lock_guard lock(q.mutex);
    q.orders.clear();
}

void keep_small(const fs::path &folder, std::uintmax_t most, const fs::path &keep)
{
    struct Entry
    {
        fs::path path;
        std::uintmax_t size;
        fs::file_time_type when;
    };
    std::vector<Entry> all;
    std::uintmax_t sum = 0;
    std::error_code error;
    for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
    {
        std::error_code one;
        if (!it->is_regular_file(one))
            continue;
        const std::uintmax_t size = it->file_size(one);
        if (one)
            continue;
        all.push_back({it->path(), size, it->last_write_time(one)});
        sum += size;
    }
    std::sort(all.begin(), all.end(), [](const Entry &a, const Entry &b) { return a.when < b.when; });
    for (const Entry &e : all)
    {
        if (sum <= most)
            return;
        if (e.path != keep && fs::remove(e.path, error))
            sum -= e.size;
    }
}

void smaller(std::vector<std::uint8_t> &rgba, int &width, int &height, int to_width)
{
    if (to_width <= 0 || to_width >= width || rgba.size() < std::size_t(width) * std::size_t(height) * 4)
        return;
    const int to_height = std::max(1, int(std::lround(double(height) * to_width / width)));
    // First each line, then the lines, each new point the mean of what lies under it.
    const auto pass = [](const std::vector<float> &from, int n, int lines, int to, bool across) {
        std::vector<float> out(std::size_t(to) * std::size_t(lines) * 4);
        const double step = double(n) / to;
        for (int i = 0; i < to; ++i)
        {
            const double a = i * step, b = std::min<double>(n, a + step);
            for (int k = int(a); k < n && k < b; ++k)
            {
                const float part = float((std::min<double>(b, k + 1) - std::max<double>(a, k)) / step);
                for (int l = 0; l < lines; ++l)
                {
                    const std::size_t f = (across ? std::size_t(l) * std::size_t(n) + std::size_t(k) : std::size_t(k) * std::size_t(lines) + std::size_t(l)) * 4;
                    const std::size_t t = (across ? std::size_t(l) * std::size_t(to) + std::size_t(i) : std::size_t(i) * std::size_t(lines) + std::size_t(l)) * 4;
                    for (std::size_t c = 0; c < 4; ++c)
                        out[t + c] += from[f + c] * part;
                }
            }
        }
        return out;
    };
    std::vector<float> all(rgba.size());
    for (std::size_t i = 0; i < rgba.size(); i += 4) // a clear point has no colour to give
        for (std::size_t c = 0; c < 4; ++c)
            all[i + c] = c < 3 ? float(rgba[i + c]) * float(rgba[i + 3]) / 255.0f : float(rgba[i + 3]);
    all = pass(pass(all, width, height, to_width, true), height, to_width, to_height, false);
    rgba.resize(all.size());
    for (std::size_t i = 0; i < all.size(); i += 4)
        for (std::size_t c = 0; c < 4; ++c)
            rgba[i + c] = std::uint8_t(std::clamp((c < 3 ? (all[i + 3] > 0.5f ? all[i + c] * 255.0f / all[i + 3] : 0.0f) : all[i + 3]) + 0.5f, 0.0f, 255.0f));
    width = to_width, height = to_height;
}

void larger(std::vector<std::uint8_t> &rgba, int &width, int &height, int times)
{
    if (times < 2 || rgba.size() < std::size_t(width) * std::size_t(height) * 4)
        return;
    std::vector<float> curve(std::size_t(times) * 4);
    std::vector<int> first(static_cast<std::size_t>(times));
    for (int i = 0; i < times; ++i)
    {
        const float place = (float(i) + 0.5f) / float(times) - 0.5f; // of the old points, 0 is the middle of this one
        const float t = place < 0 ? place + 1 : place, t2 = t * t, t3 = t2 * t;
        first[std::size_t(i)] = place < 0 ? -2 : -1;
        float *const c = &curve[std::size_t(i) * 4];
        c[0] = 0.5f * (-t3 + 2 * t2 - t), c[1] = 0.5f * (3 * t3 - 5 * t2 + 2), c[2] = 0.5f * (-3 * t3 + 4 * t2 + t), c[3] = 0.5f * (t3 - t2);
    }
    const int wide = width * times, high = height * times;
    std::vector<float> lines(std::size_t(wide) * std::size_t(height) * 4);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < wide; ++x)
            for (int j = 0; j < 4; ++j)
            {
                const int at = std::clamp(x / times + first[std::size_t(x % times)] + j, 0, width - 1);
                const std::uint8_t *const p = &rgba[(std::size_t(y) * std::size_t(width) + std::size_t(at)) * 4];
                const float k = curve[std::size_t(x % times) * 4 + std::size_t(j)], alpha = float(p[3]) / 255.0f;
                float *const to = &lines[(std::size_t(y) * std::size_t(wide) + std::size_t(x)) * 4];
                for (int c = 0; c < 3; ++c)
                    to[c] += k * float(p[c]) * alpha;
                to[3] += k * float(p[3]);
            }
    std::vector<std::uint8_t> out(std::size_t(wide) * std::size_t(high) * 4);
    for (int y = 0; y < high; ++y)
        for (int x = 0; x < wide; ++x)
        {
            float v[4] = {};
            for (int j = 0; j < 4; ++j)
            {
                const int at = std::clamp(y / times + first[std::size_t(y % times)] + j, 0, height - 1);
                const float k = curve[std::size_t(y % times) * 4 + std::size_t(j)];
                const float *const p = &lines[(std::size_t(at) * std::size_t(wide) + std::size_t(x)) * 4];
                for (int c = 0; c < 4; ++c)
                    v[c] += k * p[c];
            }
            std::uint8_t *const to = &out[(std::size_t(y) * std::size_t(wide) + std::size_t(x)) * 4];
            const float back = v[3] > 0.5f ? 255.0f / v[3] : 0;
            for (int c = 0; c < 3; ++c)
                to[c] = std::uint8_t(std::clamp(v[c] * back + 0.5f, 0.0f, 255.0f));
            to[3] = std::uint8_t(std::clamp(v[3] + 0.5f, 0.0f, 255.0f));
        }
    rgba = std::move(out), width = wide, height = high;
}

void make_game_pictures(const fs::path &game, const fs::path &folder, std::vector<GamePicture> pictures)
{
    static std::atomic<bool> works{false};
    std::erase_if(pictures, [&](const GamePicture &p) { return fs::exists(folder / p.file); });
    if (pictures.empty() || works.exchange(true))
        return;
    std::thread([game, folder, pictures] {
        std::error_code error;
        fs::create_directories(folder, error);
        int made = 0;
        for (const GamePicture &p : pictures)
        {
            std::vector<std::uint8_t> res;
            if (bf1943::ReadFbrbEntry(game / "dist" / "xenon" / fs::path(p.archive), p.entry, res) && bf1943::maps::WriteTexturePicture(res, folder / p.file))
                ++made;
            else
                REXLOG_WARN("BF extras: no picture {} in {}", p.entry, p.archive);
        }
        REXLOG_INFO("BF extras: {} pictures out of the player's game files", made);
        works.store(false);
    }).detach();
}

std::shared_ptr<std::atomic<Made>> make_music(const fs::path &game, const fs::path &file, const GameMusic &music)
{
    auto how = std::make_shared<std::atomic<Made>>(Made::kWorking);
    std::error_code error;
    if (fs::exists(file, error))
    {
        fs::last_write_time(file, fs::file_time_type::clock::now(), error); // heard again: the last to go
        how->store(Made::kThere);
        return how;
    }
    std::thread([game, file, music, how] {
        const fs::path xenon = game / "dist" / "xenon";
        std::error_code error;
        fs::create_directories(file.parent_path(), error);
        std::vector<std::uint8_t> head, data;
        fs::path part = file;
        part += ".part";
        bool ok = bf1943::ReadFbrbEntry(xenon / fs::path(music.head_archive), music.head, head) &&
                  (!music.data_archive || bf1943::ReadFbrbEntry(xenon / fs::path(music.data_archive), music.data, data)) &&
                  bf1943::EaAudioToWav(head, music.data_archive ? &data : nullptr, part, 1.0f);
        if (ok)
            fs::rename(part, file, error), ok = !error;
        if (!ok)
            REXLOG_WARN("BF extras: no music {} in the game's files", music.head);
        else
            keep_small(file.parent_path(), kMostMusic, file);
        how->store(ok ? Made::kThere : Made::kNot);
    }).detach();
    return how;
}

} // namespace bf::reborn::media

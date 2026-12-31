// See event_countdown.h.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS // std::getenv
#endif
#include <bf/reborn/event_countdown.h>
#include <bf/reborn/log.h>

#include "platform/core/thread_name.h"
#include "renderer/features/api/api.h"

#include <SDL3/SDL_filesystem.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <imstb_truetype.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

// Reborn's lang.h, whose folder this one does not see.
namespace bf1943::lang
{
enum class Lang : int;
Lang Current();
const char *T(const char *english);
std::string Upper(std::string_view utf8);
} // namespace bf1943::lang

namespace bf::reborn::event_countdown
{
namespace
{

#define N_(text) text
#include <bf/reborn/menu/event_words.inc>
#undef N_

using namespace std::chrono_literals;
using std::chrono::system_clock;
namespace api = bf::render::api;

system_clock::time_point start()
{
#if defined(BF_DEV_TOOLS)
    // BF_DEV_EVENT_IN=<seconds> (tests): the event begins as long after this program.
    static const system_clock::time_point other = [] {
        const char *in = std::getenv("BF_DEV_EVENT_IN");
        return in ? system_clock::now() + std::chrono::seconds(std::atoll(in)) : system_clock::time_point(kStart);
    }();
    return other;
#else
    return kStart;
#endif
}

int language() { return std::clamp(int(bf1943::lang::Current()), 0, int(std::size(kDates)) - 1); }
std::string word(const char *english) { return bf1943::lang::T(english); }
std::string upper(const std::string &text) { return bf1943::lang::Upper(text); }

std::tm local(system_clock::time_point at)
{
    const std::time_t t = system_clock::to_time_t(at);
    std::tm out{};
#if defined(_WIN32)
    localtime_s(&out, &t);
#else
    localtime_r(&t, &out);
#endif
    return out;
}

std::string day()
{
    const std::tm at = local(start());
    const int l = language(), number = at.tm_mday;
    const char *const weekday = kWeekdays[l][at.tm_wday % 7], *const month = kMonths[l][at.tm_mon % 12];
    return std::vformat(kDates[l], std::make_format_args(weekday, number, month));
}

std::string hour()
{
    const std::tm at = local(start());
    return std::format("{:02}:{:02}", at.tm_hour, at.tm_min);
}

// ---- letters ----

struct Font
{
    std::vector<unsigned char> bytes;
    stbtt_fontinfo info{};
    bool there = false;
    int cap = 1; // the height of an H, in the font's own units
};

Font &font(const char *file)
{
    static std::map<std::string, std::unique_ptr<Font>> all; // of the painting thread alone
    std::unique_ptr<Font> &f = all[file];
    if (f)
        return *f;
    f = std::make_unique<Font>();
    const char *base = SDL_GetBasePath();
    std::ifstream in(std::filesystem::path(reinterpret_cast<const char8_t *>(base ? base : "")) / "fonts" / file, std::ios::binary);
    f->bytes.assign(std::istreambuf_iterator<char>(in), {});
    f->there = !f->bytes.empty() && stbtt_InitFont(&f->info, f->bytes.data(), stbtt_GetFontOffsetForIndex(f->bytes.data(), 0));
    int x0, y0, x1, y1;
    if (f->there && stbtt_GetCodepointBox(&f->info, 'H', &x0, &y0, &x1, &y1))
        f->cap = std::max(1, y1);
    if (!f->there)
        REXLOG_WARN("event: no letters in fonts/{}", file);
    return *f;
}

std::vector<int> letters(std::string_view text)
{
    std::vector<int> out;
    for (std::size_t i = 0; i < text.size();)
    {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        int v = more == 3 ? c & 7 : more == 2 ? c & 15 : more == 1 ? c & 31 : c;
        for (int k = 1; k <= more && i + std::size_t(k) < text.size(); ++k)
            v = v << 6 | (text[i + std::size_t(k)] & 63);
        i += std::size_t(more) + 1;
        out.push_back(v);
    }
    return out;
}

struct Colour
{
    std::uint8_t r, g, b;
};
constexpr Colour kCream{190, 181, 161}, kGold{190, 146, 52}, kCoat{18, 17, 15};
constexpr Colour kStrong{255, 243, 216}; // for the lowest boards, whose wood is darker

// The board's paint: a dark coat all over it, and the words. Alpha: how much of the paint is there.
struct Picture
{
    int width = 0, height = 0;
    std::vector<std::uint8_t> rgba;
    Picture(int w, int h) : width(w), height(h), rgba(std::size_t(w) * std::size_t(h) * 4)
    {
        for (std::size_t i = 0; i < rgba.size(); i += 4)
            rgba[i] = kCoat.r, rgba[i + 1] = kCoat.g, rgba[i + 2] = kCoat.b, rgba[i + 3] = 235;
    }
};

float width_of(Font &f, const std::vector<int> &text, float scale, float space)
{
    float x = 0;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        int step = 0, bearing = 0;
        stbtt_GetCodepointHMetrics(&f.info, text[i], &step, &bearing);
        x += float(step) * scale;
        if (i + 1 < text.size())
            x += space + float(stbtt_GetCodepointKernAdvance(&f.info, text[i], text[i + 1])) * scale;
    }
    return x;
}

bool eastern(const std::vector<int> &text)
{
    return std::any_of(text.begin(), text.end(), [](int c) { return c >= 0x2E80; });
}
Font &font_for(const char *file, const std::vector<int> &text) { return font(eastern(text) ? "NotoSansJP-Bold.otf" : file); }

// The height at which these words take no more than `room`.
float fitting(const char *file, const std::string &words, float cap, float room, float spaced = 0)
{
    const std::vector<int> text = letters(words);
    Font &f = font_for(file, text);
    const float w = f.there ? width_of(f, text, cap / float(f.cap), spaced * cap) : 0;
    return w > room ? cap * room / w : cap;
}

// A line of words in the middle of x, its capitals `cap` high with their foot on `foot`.
void write(Picture &to, const char *file, const std::string &words, float x, float foot, float cap, Colour colour, float spaced = 0)
{
    const std::vector<int> text = letters(words);
    Font &f = font_for(file, text);
    if (!f.there)
        return;
    const float scale = cap / float(f.cap), space = spaced * cap;
    x -= width_of(f, text, scale, space) * 0.5f;
    std::vector<std::uint8_t> one;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        const float whole = std::floor(x);
        int x0, y0, x1, y1;
        stbtt_GetCodepointBitmapBoxSubpixel(&f.info, text[i], scale, scale, x - whole, 0, &x0, &y0, &x1, &y1);
        const int w = x1 - x0, h = y1 - y0;
        if (w > 0 && h > 0)
        {
            one.assign(std::size_t(w) * std::size_t(h), 0);
            stbtt_MakeCodepointBitmapSubpixel(&f.info, one.data(), w, h, w, scale, scale, x - whole, 0, text[i]);
            for (int b = 0; b < h; ++b)
                for (int a = 0; a < w; ++a)
                {
                    const int px = int(whole) + x0 + a, py = int(foot) + y0 + b;
                    if (px < 0 || py < 0 || px >= to.width || py >= to.height)
                        continue;
                    std::uint8_t *p = &to.rgba[(std::size_t(py) * std::size_t(to.width) + std::size_t(px)) * 4];
                    const std::uint8_t cover = one[std::size_t(b) * std::size_t(w) + std::size_t(a)];
                    const auto over = [&](std::uint8_t &v, int to_be) { v = std::uint8_t(v + (to_be - v) * cover / 255); };
                    over(p[0], colour.r), over(p[1], colour.g), over(p[2], colour.b), over(p[3], 255);
                }
        }
        int step = 0, bearing = 0;
        stbtt_GetCodepointHMetrics(&f.info, text[i], &step, &bearing);
        x += float(step) * scale + space;
        if (i + 1 < text.size())
            x += float(stbtt_GetCodepointKernAdvance(&f.info, text[i], text[i + 1])) * scale;
    }
}

// Smooth noise, the same each time: where the paint is thin.
float noise(float x, float y)
{
    const auto at = [](int i, int j) {
        std::uint32_t h = std::uint32_t(i) * 374761393u + std::uint32_t(j) * 668265263u;
        h = (h ^ h >> 13) * 1274126177u;
        return float((h ^ h >> 16) & 0xFFFF) / 65535.0f;
    };
    const int i = int(std::floor(x)), j = int(std::floor(y));
    float u = x - float(i), v = y - float(j);
    u = u * u * (3 - 2 * u), v = v * v * (3 - 2 * v);
    return std::lerp(std::lerp(at(i, j), at(i + 1, j), u), std::lerp(at(i, j + 1), at(i + 1, j + 1), u), v);
}

// Old paint: thinner along the grain, which runs up and down the boards, with a few chips gone.
void wear(Picture &of)
{
    static std::vector<float> left; // how much is still there
    if (left.empty())
        for (int y = 0; y < of.height; ++y)
            for (int x = 0; x < of.width; ++x)
            {
                const float fx = float(x), fy = float(y);
                const float grain = noise(fx * 0.23f, fy * 0.012f), chips = 0.6f * noise(fx * 0.13f, fy * 0.05f) + 0.4f * noise(fx * 0.35f, fy * 0.11f);
                left.push_back(std::clamp(0.92f + 0.16f * grain, 0.0f, 1.0f) * std::clamp((chips - 0.12f) * 9, 0.7f, 1.0f));
            }
    for (std::size_t i = 0; i < left.size(); ++i)
        of.rgba[i * 4 + 3] = std::uint8_t(float(of.rgba[i * 4 + 3]) * left[i]);
}

// 440 texels a metre. The boards' two beams part it in three: the title over the upper one, the numbers between them, the day
// under the lower one.
constexpr float kTexels = 440;
constexpr const char *kStencil = "BigShouldersStencilDisplay-ExtraBold.ttf", *kPlain = "Oswald-Bold.ttf";

std::shared_ptr<const api::Sign> painted(const Face &face, bool with_numbers)
{
    const Now at = now();
    if (at.phase == Phase::kNone)
        return nullptr;
    const auto side = [](const float (&v)[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); };
    const int width = int(side(face.right) * kTexels), height = int(side(face.down) * kTexels);
    Picture p(width, height);
    const float w = float(width), middle = w * 0.5f, room = w * 0.96f, m = kTexels;
    const auto line = [&](const char *file, const std::string &words, float foot, float cap, Colour colour, float spaced) {
        write(p, file, words, middle, foot * m, fitting(file, words, cap * m, room, spaced), colour, spaced);
    };
    line(kPlain, upper(title()), 0.340f, 0.185f, kGold, 0.05f);
    if (at.phase == Phase::kOn)
        line(kStencil, upper(is_on()), 1.06f, 0.46f, kCream, 0.03f);
    else if (with_numbers)
    {
        const int values[] = {at.days, at.hours, at.minutes, at.seconds};
        // One height for the four numbers, whatever they are, and one for the words under them.
        const float high = fitting(kStencil, "00", 0.49f * m, w * 0.212f);
        float small = 0.125f * m;
        for (const char *unit : kUnits)
            small = std::min(small, fitting(kPlain, upper(word(unit)), small, w * 0.224f, 0.02f));
        for (int i = 0; i < 4; ++i)
        {
            const float x = w * (0.128f + 0.248f * float(i));
            write(p, kStencil, std::format("{:02}", values[i]), x, 1.00f * m, high, kCream);
            write(p, kPlain, upper(word(kUnits[i])), x, 1.215f * m, small, kGold, 0.02f);
        }
    }
    line(kPlain, upper(day()), 1.545f, 0.125f, kStrong, 0.05f);
    line(kPlain, upper(hour() + (at.phase == Phase::kComing ? "  " + your_time() : std::string())), 1.710f, 0.125f, kStrong, 0.05f);
    wear(p);

    auto out = std::make_shared<api::Sign>();
    out->width = std::uint32_t(width), out->height = std::uint32_t(height);
    std::copy(face.corner, face.corner + 3, out->corner);
    std::copy(face.right, face.right + 3, out->right);
    std::copy(face.down, face.down + 3, out->down);
    out->bright = 4.2f;
    out->levels.push_back(std::move(p.rgba));
    for (int a = width, b = height; a > 1 || b > 1;)
    {
        const std::vector<std::uint8_t> &from = out->levels.back();
        const int c = std::max(1, a / 2), d = std::max(1, b / 2);
        std::vector<std::uint8_t> half(std::size_t(c) * std::size_t(d) * 4);
        for (int y = 0; y < d; ++y)
            for (int x = 0; x < c; ++x)
                for (std::size_t k = 0; k < 4; ++k)
                {
                    const auto texel = [&](int i, int j) {
                        return from[(std::size_t(std::min(b - 1, y * 2 + j)) * std::size_t(a) + std::size_t(std::min(a - 1, x * 2 + i))) * 4 + k];
                    };
                    half[(std::size_t(y) * std::size_t(c) + std::size_t(x)) * 4 + k] = std::uint8_t((texel(0, 0) + texel(1, 0) + texel(0, 1) + texel(1, 1) + 2) / 4);
                }
        out->levels.push_back(std::move(half));
        a = c, b = d;
    }
    return out;
}

std::mutex g_mutex;
std::condition_variable g_wake;
bool g_numbers = true, g_begun = false, g_again = false;

} // namespace

Now now()
{
    const auto at = system_clock::now(), begins = start();
    Now out;
    if (at >= begins + kLasts)
        return out;
    if (at >= begins)
        return out.phase = Phase::kOn, out;
    out.phase = Phase::kComing;
    const long long left = std::chrono::ceil<std::chrono::seconds>(begins - at).count();
    out.days = int(left / 86400), out.hours = int(left / 3600 % 24), out.minutes = int(left / 60 % 60), out.seconds = int(left % 60);
    return out;
}

std::string title() { return word(kTitle); }
std::string your_time() { return word(kYourTime); }
std::string is_on() { return word(kIsOn); }

std::string when() { return day() + (language() == 5 ? " " : ", ") + hour(); }

std::string left()
{
    const Now at = now();
    const std::string clock = std::format("{:02}:{:02}:{:02}", at.hours, at.minutes, at.seconds);
    return at.days ? std::vformat(word(kDaysShort), std::make_format_args(at.days)) + " " + clock : clock;
}

std::string mark()
{
    if (now().phase == Phase::kNone)
        return "";
    const std::tm at = local(start());
    return std::format("-{:02}{:02}-{:02}{:02}-{}", at.tm_mon + 1, at.tm_mday, at.tm_hour, at.tm_min, language());
}

void paint_on(const Face &face)
{
    std::lock_guard lock(g_mutex);
    if (g_begun || now().phase == Phase::kNone)
        return;
    g_begun = true;
    std::thread([face] {
        bf::name_this_thread("BF Sign");
        std::unique_lock hold(g_mutex);
        for (;;)
        {
            const bool with = g_numbers;
            g_again = false;
            hold.unlock();
            const auto sign = painted(face, with);
            api::set_sign(sign);
            if (!sign)
                return;
            // To just after the next whole second before the start.
            const auto to_start = start() - system_clock::now();
            const auto rest = to_start - std::chrono::floor<std::chrono::seconds>(to_start);
            hold.lock();
            g_wake.wait_for(hold, rest + 5ms, [] { return g_again; });
        }
    }).detach();
}

void numbers(bool shown)
{
    {
        std::lock_guard lock(g_mutex);
        if (g_numbers == shown)
            return;
        g_numbers = shown, g_again = true;
    }
    g_wake.notify_all();
}

} // namespace bf::reborn::event_countdown

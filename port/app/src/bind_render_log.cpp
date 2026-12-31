// A search for a wrong picture, off in play (docs/app-render.md, "When a picture is wrong").
//
//   BF_RENDER_DRAW_LOG   the pixel shaders (their microcode's hash, 16 hexadecimal digits, with commas), or "all": each
//                        draw with one of them is written to the program's log, once for each set of textures: where
//                        each texture came from, and the shader's constants.
//   BF_RENDER_DRAW_LOG_EVERY  a number of frames: in each frame so many frames apart every draw is written, also one
//                        that was told before (its constants may differ).
//   BF_RENDER_CHECK      1: every 600 frames the textures drawn whose guest memory changed after their load with no
//                        announcement, the ranges of any kind (textures, resolved ones too, vertices, indices) that a
//                        draw read and that had changed so since a draw before read them, the draws whose memory was
//                        given out anew before they were played, and the textures loaded most often; and the look ups
//                        that found a placeholder.
//                        2: also who wrote those ranges, with the calls that led there (bind_render_writers.cpp).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <bf/runtime/log.h>

#include "bind_play.h"
#include "bind_render_log.h"
#include "bind_render_writers.h"
#include "reborn_net.h"
#include "renderer/backend/places.h"
#include "renderer/device/src/state.h"
#include "renderer/draw/src/geometry.h"
#include "renderer/draw/src/host_draw.h"
#include "renderer/draw/src/session.h"
#include "renderer/features/api/api.h"
#include "renderer/features/api/gpu_parts.h"
#include "renderer/resources/src/layout.h"
#include "renderer/resources/src/load.h"
#include "renderer/resources/src/ranges.h"

namespace bf::app::render
{
namespace
{

namespace draw = bf::render::draw;

constexpr std::size_t kLines = 600;
constexpr std::uint64_t kCheckFrames = 600;

void say(const std::string &text)
{
    bf::runtime::log_message(bf::runtime::LogLevel::info, "render: {}", {std::string_view(text)});
}

template <typename... T> void add(std::string &out, const char *format, T... values)
{
    char text[160];
    std::snprintf(text, sizeof(text), format, values...);
    out += text;
}

const char *kind_name(draw::ViewKind kind)
{
    switch (kind)
    {
    case draw::ViewKind::kResolved: return "resolved";
    case draw::ViewKind::kGuest: return "guest";
    case draw::ViewKind::kPlaceholder: return "placeholder";
    default: return "other dimension";
    }
}

class DrawLog final : public draw::DrawHook
{
public:
    std::vector<std::uint64_t> wanted;
    bool all = false;
    std::uint64_t every = 0;
    std::size_t lines = kLines;

    void before(const draw::DrawHookInfo &info, draw::DrawEdit &edit) override
    {
        const std::uint64_t pixel = info.call->pixel_loaded ? info.call->pixel_hash : 0;
        if (lines_ >= lines || (!all && std::find(wanted.begin(), wanted.end(), pixel) == wanted.end()))
            return;
        // Once for each vertex shader, pixel shader and set of textures.
        std::string key(reinterpret_cast<const char *>(&pixel), sizeof(pixel));
        key.append(reinterpret_cast<const char *>(&info.call->vertex_hash), sizeof(std::uint64_t));
        for (int stage = 0; stage < 2; ++stage)
        {
            if (!info.stages[stage])
                continue;
            for (const draw::TextureBinding &binding : info.stages[stage]->textures)
                key.append(reinterpret_cast<const char *>(info.fetch[binding.fetch_constant]), 24);
        }
        const bool each = every && info.call->frame % every == 0;
        if (!told_.insert(key).second && !each)
            return;
        if (++lines_ > lines)
            return;
        std::string line;
        add(line, "draw log, frame %llu: PS %016llX VS %016llX", (unsigned long long)info.call->frame,
            (unsigned long long)pixel, (unsigned long long)info.call->vertex_hash);
        const draw::HostDraws::Last &last = *info.last;
        add(line, "; pixel key %016llX; initiator %08X, index offset %u, indices %08X", (unsigned long long)last.pixel_key.modification,
            info.call->part.draw.initiator, info.call->part.index_offset, info.call->part.draw.dma_base);
        if (info.ranges)
        {
            for (const draw::VertexRange &range : *info.ranges)
                add(line, "; vertices %08X, %u bytes", range.start, range.length);
        }
        const bf::device::Blend &blend = info.call->state->blend;
        const auto as_float = [](std::uint32_t word) {
            float value;
            std::memcpy(&value, &word, 4);
            return value;
        };
        add(line, "; blend %08X, colour control %08X, alpha reference %g, factor %g %g %g %g", blend.target0.value,
            blend.color_control.value, as_float(blend.alpha_reference.value), as_float(blend.factor.value[0]),
            as_float(blend.factor.value[1]), as_float(blend.factor.value[2]), as_float(blend.factor.value[3]));
        add(line, "; colour mask %08X, target %08X of %08X, depth control %08X", info.call->state->targets.color_mask.value,
            info.call->state->targets.info.value[0], info.call->state->targets.surface_info.value,
            info.call->state->depth.control.value);
        for (int stage = 0; stage < 2; ++stage)
        {
            if (!info.stages[stage])
                continue;
            const auto &textures = info.stages[stage]->textures;
            for (std::size_t i = 0; i < textures.size(); ++i)
            {
                const std::uint32_t(&w)[6] = info.fetch[textures[i].fetch_constant];
                const bool given = edit.objects[stage] && i < edit.objects[stage]->kinds.size();
                add(line, "\n  %s t%u%s %s format %u address %08X mips %08X %ux%u words %08X %08X %08X %08X %08X %08X",
                    stage ? "PS" : "VS", textures[i].fetch_constant, textures[i].is_signed ? " signed" : "",
                    given ? kind_name(edit.objects[stage]->kinds[i]) : "?", w[1] & 0x3F, w[1] & 0xFFFFF000u,
                    w[5] & 0xFFFFF000u, (w[2] & 0x1FFF) + 1, ((w[2] >> 13) & 0x1FFF) + 1, w[0], w[1], w[2], w[3], w[4],
                    w[5]);
            }
        }
        line += "\n  bools";
        for (const std::uint32_t word : info.call->state->sent.bool_loop)
            add(line, " %08X", word);
        const auto &constants = info.call->state->sent.constants;
        for (int stage = 0; stage < 2; ++stage)
        {
            const draw::ShaderInfo *shader = info.stages[stage];
            const bf_shaders::ShaderAnalysis *analysis = stage ? info.pixel_analysis : info.vertex_analysis;
            if (!shader || !analysis)
                continue;
            for (std::uint32_t i = 0; i < 256; ++i)
            {
                if (analysis->GetPackedFloatConstantIndex(i) == UINT32_MAX || analysis->float_dynamic_addressing)
                    continue;
                float v[4];
                std::memcpy(v, &constants[4 * (stage * 256 + i)], sizeof(v));
                add(line, "\n  %s c%u %g %g %g %g", stage ? "PS" : "VS", i, v[0], v[1], v[2], v[3]);
            }
        }
        say(line);
    }

private:
    std::set<std::string> told_;
    std::size_t lines_ = 0;
};

// The loads of each texture since the last check.
class LoadLog final : public draw::TextureLoadHook
{
public:
    struct Loads
    {
        std::uint64_t count = 0, bytes = 0;
    };
    std::map<std::string, Loads> loads;

    void load(draw::GuestTextureLoad &load) override
    {
        const bf::resources::TextureKey &key = load.texture->key;
        std::string name;
        add(name, "%08X format %u %ux%u%s%s", key.base_page << 12, std::uint32_t(key.format), key.width, key.height,
            load.base ? "" : " mips only", load.again ? " again" : "");
        Loads &at = loads[name];
        ++at.count;
        for (const bf::resources::LoadedLevel &level : *load.levels)
            at.bytes += level.data.size();
    }
};

// Memory that the game gave out anew: `place` is how far its calls were written then.
struct Given
{
    std::uint32_t address, size;
    std::uint64_t place;
};
std::mutex g_given_mutex;
std::vector<Given> g_given;

// Every range of guest memory that a draw reads, hashed again four times a second at most. A range is named by its
// address and size alone, so what the map before had there counts as the same one.
//
// And the order: a draw that was written before its memory was given out anew, but is played after it, reads the new
// bytes. The game must wait for the draw before it frees the memory. Where a draw stands in the stream is only known
// between two places that were told as played, so what lies between them is counted for itself.
class RangeLog final : public draw::DrawHook
{
public:
    using Changes = bf::resources::UnannouncedChanges;
    std::unique_ptr<Changes> changes;
    bool writers = false; // each range that changed with nobody telling is watched from then on

    std::uint32_t calls() const override { return draw::kHookBefore; }
    void before(const draw::DrawHookInfo &info, draw::DrawEdit &) override
    {
        take_given();
        const std::uint64_t now = std::uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                    std::chrono::steady_clock::now().time_since_epoch())
                                                    .count());
        const auto read = [&](std::uint32_t address, std::uint32_t size, Changes::Use use) {
            constexpr std::uint64_t kMemory = 512u << 20, kApart = 250;
            if (!size || std::uint64_t(address) + size > kMemory)
                return;
            if (changes->read_sampled(address, size, info.memory.data + address, use, info.call->frame, now, kApart) && writers)
                watch_writes(address, size);
            for (const Given &given : given_)
                if (address < given.address + given.size && given.address < address + size)
                    open_.push_back({given.place, address, size, use});
        };
        if (info.ranges)
        {
            for (const draw::VertexRange &range : *info.ranges)
                read(range.start, range.length, Changes::Use::kVertices);
        }
        const bf::resources::Range indices = draw::Geometry::index_range(info.last->primitives);
        read(indices.begin, indices.end - indices.begin, Changes::Use::kIndices);
        for (const draw::ShaderInfo *stage : info.stages)
        {
            if (!stage)
                continue;
            for (const draw::TextureBinding &binding : stage->textures)
            {
                bf::resources::FetchWords words;
                std::memcpy(words.dword, info.fetch[binding.fetch_constant], sizeof(words.dword));
                const bf::resources::TextureKey key = bf::resources::texture_key(words, true);
                if (!key.valid)
                    continue;
                const bf::resources::GuestRanges at = bf::resources::guest_ranges(key, bf::resources::guest_layout(key));
                read(at.base_address, at.base_size, Changes::Use::kTexture);
                read(at.mip_address, at.mip_size, Changes::Use::kTexture);
            }
        }
    }

    std::string told()
    {
        std::string line;
        add(line, "check, ranges: the draws read %llu ranges so far, %u changed with nobody telling since the last check:",
            (unsigned long long)changes->ranges(), unsigned(changes->reports().size()));
        std::size_t left = 32;
        for (const Changes::Report &report : changes->reports())
        {
            if (!left--)
                break;
            add(line, " %s %08X %u bytes;", kUses[int(report.use)], report.range.begin,
                report.range.end - report.range.begin);
        }
        changes->clear_reports();
        return line;
    }

    std::string told_order()
    {
        std::string line;
        add(line, "check, order: %llu blocks of memory, %.1f MB, given out anew since the last check; ",
            (unsigned long long)blocks_, double(bytes_) / 1e6);
        add(line, "%u reads of draws that were still on their way then, %u more that may have been:", unsigned(late_.size()),
            unsure_);
        for (std::size_t i = 0; i < late_.size() && i < 32; ++i)
            add(line, " %s %08X %u bytes;", kUses[int(late_[i].use)], late_[i].address, late_[i].size);
        late_.clear();
        unsure_ = 0;
        blocks_ = bytes_ = 0;
        return line;
    }

private:
    static constexpr const char *kUses[] = {"texture", "vertices", "indices"};
    struct Read
    {
        std::uint64_t place; // of the memory's note
        std::uint32_t address, size;
        Changes::Use use;
    };
    std::uint64_t told_ = 0; // the place that was told as played last
    std::vector<Given> given_;
    std::vector<Read> open_, late_;
    unsigned unsure_ = 0;
    std::uint64_t blocks_ = 0, bytes_ = 0;

    void take_given()
    {
        const std::uint64_t place = played();
        if (place != told_)
        {
            for (const Read &read : open_)
            {
                if (place <= read.place)
                    late_.push_back(read);
                else
                    ++unsure_;
            }
            open_.clear();
            told_ = place;
        }
        const std::lock_guard<std::mutex> hold(g_given_mutex);
        for (const Given &given : g_given)
        {
            ++blocks_;
            bytes_ += given.size;
            given_.push_back(given);
        }
        g_given.clear();
        std::erase_if(given_, [&](const Given &given) { return given.place <= place; });
    }
};

DrawLog g_log;
LoadLog g_loads;
RangeLog g_ranges;
std::atomic<bool> g_check{false};
std::set<std::string> g_noted;

} // namespace

void log_given(std::uint32_t gpu_address, std::uint32_t size)
{
    if (!g_check.load(std::memory_order_relaxed))
        return;
    // Another thread may write a call at this moment: a place too low by one call is as good for a search.
    const std::uint64_t place = program_stream().written();
    const std::lock_guard<std::mutex> hold(g_given_mutex);
    g_given.push_back({gpu_address, size, place});
}

bool check_wanted()
{
    const char *value = std::getenv("BF_RENDER_CHECK");
    return value && (*value == '1' || *value == '2');
}

void log_attach_locked(draw::HostSession &session)
{
    g_check = check_wanted();
    if (g_check)
    {
        session.draws().textures()->add_load_hook(&g_loads);
        g_ranges.changes = std::make_unique<RangeLog::Changes>(session.dirty());
        g_ranges.writers = *std::getenv("BF_RENDER_CHECK") == '2';
        session.draws().add_hook(&g_ranges);
    }
    const char *names = std::getenv("BF_RENDER_DRAW_LOG");
    if (!names || !*names)
        return;
    g_log.all = !std::strcmp(names, "all");
    if (const char *every = std::getenv("BF_RENDER_DRAW_LOG_EVERY"))
        g_log.every = std::strtoull(every, nullptr, 10);
    if (const char *lines = std::getenv("BF_RENDER_DRAW_LOG_LINES"))
        g_log.lines = std::strtoull(lines, nullptr, 10);
    for (const char *at = names; !g_log.all && *at;)
    {
        char *end = nullptr;
        const std::uint64_t hash = std::strtoull(at, &end, 16);
        if (end == at)
            break;
        g_log.wanted.push_back(hash);
        at = *end ? end + 1 : end;
    }
    session.draws().add_hook(&g_log);
}

void log_frame_locked(draw::HostSession &session, std::uint64_t frame)
{
    if (!g_check)
        return;
    watch_writes_frame(frame);
    for (const draw::TextureViews::Note &note : session.views().take_notes())
    {
        const draw::FetchLookup look = draw::fetch_lookup(note.words);
        std::string line;
        add(line, "a look up found %s: dimension %u, %s at address %08X, format %u, type %u, words", kind_name(note.kind),
            std::uint32_t(note.dimension), note.resolved_kept ? "a resolved texture kept" : "none kept", look.address,
            look.format, look.type);
        for (const std::uint32_t word : note.words)
            add(line, " %08X", word);
        if (g_noted.size() < kLines && g_noted.insert(line).second)
            say(line);
    }
    if (frame % kCheckFrames)
        return;
    std::vector<std::uint32_t> changed;
    const std::uint32_t count = session.textures_changed_since_load(frame ? frame - 1 : 0, changed, 32);
    std::string line;
    add(line, "check, frame %llu: %u textures of the last frame changed after their load and were not announced:",
        (unsigned long long)frame, count);
    for (const std::uint32_t address : changed)
        add(line, " %08X", address);
    std::vector<std::pair<std::uint64_t, std::string>> most;
    std::uint64_t all = 0, bytes = 0;
    for (const auto &[name, loads] : g_loads.loads)
    {
        most.push_back({loads.bytes, name});
        all += loads.count;
        bytes += loads.bytes;
    }
    std::sort(most.rbegin(), most.rend());
    add(line, "; %llu texture loads, %.1f MB since the last check, the most:", (unsigned long long)all, double(bytes) / 1e6);
    for (std::size_t i = 0; i < most.size() && i < 12; ++i)
    {
        const LoadLog::Loads &loads = g_loads.loads[most[i].second];
        add(line, "\n  %s: %llu loads, %.1f MB", most[i].second.c_str(), (unsigned long long)loads.count,
            double(loads.bytes) / 1e6);
    }
    g_loads.loads.clear();
    say(line);
    say(g_ranges.told());
    say(g_ranges.told_order());
}

namespace
{

std::string memory_told(draw::HostSession &session)
{
    const bf::render::backend::CardMemory memory = session.device().card_memory();
    const draw::HostTextures::Stats &textures = session.textures().stats();
    std::string text;
    add(text, "the program holds %llu MB of the %llu MB it may; %llu textures of the game, %.0f MB\n",
        static_cast<unsigned long long>(memory.used >> 20), static_cast<unsigned long long>(memory.budget >> 20),
        static_cast<unsigned long long>(textures.textures), double(textures.host_bytes) / 1048576.0);
    const draw::HostSession::Stats &s = session.stats();
    if (s.squeezed_seconds)
        add(text, "it held too much for %llu s: %llu textures and %llu resolved textures went sooner\n",
            static_cast<unsigned long long>(s.squeezed_seconds), static_cast<unsigned long long>(s.squeezed_textures),
            static_cast<unsigned long long>(s.squeezed_resolves));
    return text + bf::render::backend::places_told(session.device(), session.allocator(), true);
}

// Whether the card is slow at all but the 3D view, looked at every five seconds (places.h, SlowCard).
void watch_card_locked(draw::HostSession &session, std::uint64_t frame)
{
    using Clock = std::chrono::steady_clock;
    static Clock::time_point next;
    const Clock::time_point now = Clock::now();
    if (now < next)
        return;
    next = now + std::chrono::seconds(5);
    namespace api = bf::render::api;
    using bf::render::features::GpuPart;
    static api::GpuSectionTotal before[2] = {};
    static bf::render::backend::SlowCard card;
    api::GpuSectionTotal all[64];
    const std::uint32_t count = api::GpuSectionTotals(all, 64);
    double ms[2] = {};
    for (std::uint32_t i = 0; i < count; ++i)
    {
        for (const int part : {0, 1})
        {
            const char *const name =
                bf::render::features::gpu_part_name(part ? GpuPart::kMainView : GpuPart::kWholeFrame);
            if (std::strcmp(all[i].name, name) != 0)
                continue;
            if (const std::uint64_t frames = all[i].frames - before[part].frames)
                ms[part] = (all[i].ms - before[part].ms) / double(frames);
            before[part] = all[i];
        }
    }
    using Look = bf::render::backend::SlowCard::Look;
    const Look look = card.take(ms[0], ms[1]);
    if (look == Look::kNone)
        return;
    session.device().wait_idle();
    std::string text;
    add(text, "frame %llu: the card %s at all but the 3D view, %.1f of %.1f ms a frame for five seconds; ",
        static_cast<unsigned long long>(frame), look == Look::kSlow ? "is slow" : "is fast again", ms[0] - ms[1], ms[0]);
    say(text + memory_told(session));
}

} // namespace

void list_memory_locked(draw::HostSession &session, std::uint64_t frame)
{
    if (reborn_net().developer)
        watch_card_locked(session, frame);
    static const char *const wanted = std::getenv("BF_RENDER_PLACES");
    static const char *const comma = wanted ? std::strrchr(wanted, ',') : nullptr;
    static const std::uint64_t every = comma ? std::strtoull(comma + 1, nullptr, 10) : 0;
    if (!every || frame % every)
        return;
    std::FILE *const to = std::fopen(std::string(wanted, comma).c_str(), "ab");
    if (!to)
        return;
    session.device().wait_idle();
    std::fprintf(to, "frame %llu: %s", static_cast<unsigned long long>(frame), memory_told(session).c_str());
    std::fclose(to);
}

} // namespace bf::app::render

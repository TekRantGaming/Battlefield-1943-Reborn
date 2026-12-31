// The command line, with the rules of the parser ReXGlue used (CLI11, as cvar.cpp set it up). Scripts and saved
// shortcuts depend on them, so the odd ones are kept:
// - --name=value, --name value, --name, --no-name, and on Windows /name and /name:value
// - "--name=" is the same as "--name", so a value option then takes the next word, whatever it looks like
// - a value option without a word refuses the whole line, as does --help (the program has no help)
// - a bool given more than once is the sum of its words: true is 1, false and 0 (as a word) are less or nothing,
//   so "--x --x=false" is off and "--x --x --no-x" is on
// - an option given twice takes its last word
// - the first "--" ends the options

#include "command_line.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>

namespace bf::reborn
{
namespace
{

bool valid_first(char c)
{
    return c != '-' && static_cast<unsigned char>(c) > 33;
}

bool whole(const std::string &text, const char *end)
{
    return end == text.c_str() + text.size();
}

std::string without(std::string text, char c)
{
    std::erase(text, c);
    return text;
}

bool as_number(const std::string &text, double &out)
{
    if (text.empty())
        return false;
    char *end = nullptr;
    out = static_cast<double>(std::strtold(text.c_str(), &end));
    if (whole(text, end))
        return true;
    while (std::isspace(static_cast<unsigned char>(*end)))
    {
        ++end;
        if (whole(text, end))
            return true;
    }
    for (const char separator : {'_', '\''})
        if (text.find(separator) != std::string::npos)
            return as_number(without(text, separator), out);
    return false;
}

// What a word of a bool counts for. False: it is no such word.
bool as_flag(std::string text, std::int64_t &out)
{
    for (char &c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (text.size() == 1)
    {
        const char c = text[0];
        if (c >= '1' && c <= '9')
            out = c - '0';
        else if (c == 't' || c == 'y' || c == '+')
            out = 1;
        else if (c == '0' || c == 'f' || c == 'n' || c == '-')
            out = -1;
        else
            return false;
        return true;
    }
    if (text == "true" || text == "on" || text == "yes" || text == "enable")
    {
        out = 1;
        return true;
    }
    if (text == "false" || text == "off" || text == "no" || text == "disable")
    {
        out = -1;
        return true;
    }
    errno = 0;
    char *end = nullptr;
    out = std::strtoll(text.c_str(), &end, 0);
    return whole(text, end) && errno == 0;
}

// The sum's text as a count. A text that is no number counts with the digits it starts with.
std::int64_t as_count(const std::string &text)
{
    if (text.empty())
        return 0;
    errno = 0;
    char *end = nullptr;
    const long long value = std::strtoll(text.c_str(), &end, 0);
    if (errno == ERANGE)
        return 0;
    if (whole(text, end))
        return value;
    if (text == "true")
        return 1;
    for (const char separator : {'_', '\''})
        if (text.find(separator) != std::string::npos)
            return as_count(without(text, separator));
    if (std::isspace(static_cast<unsigned char>(text.back())))
    {
        std::string trimmed = text;
        while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back())))
            trimmed.pop_back();
        return as_count(trimmed);
    }
    const bool octal = text.starts_with("0o") || text.starts_with("0O");
    const bool binary = text.starts_with("0b") || text.starts_with("0B");
    if (octal || binary)
    {
        errno = 0;
        const long long other = std::strtoll(text.c_str() + 2, &end, octal ? 8 : 2);
        return errno == ERANGE ? value : other;
    }
    return value;
}

bool flag_is_on(const std::vector<std::string> &words)
{
    double sum = 0;
    for (const std::string &word : words)
    {
        double number = 0;
        if (!as_number(word, number))
        {
            std::int64_t flag = 0;
            if (!as_flag(word, flag))
            {
                std::string joined;
                for (const std::string &each : words)
                    joined += each;
                return as_count(joined) > 0;
            }
            number = static_cast<double>(flag);
        }
        sum += number;
    }
    char text[64];
    std::snprintf(text, sizeof(text), "%.16g", sum);
    return as_count(text) > 0;
}

std::string flag_word(bool negated, const std::string &value)
{
    if (value.empty() || value == "{}")
        return negated ? "false" : "true";
    if (!negated)
        return value;
    std::int64_t flag = 0;
    if (!as_flag(value, flag))
        return value;
    return flag == 1 ? "false" : flag == -1 ? "true" : std::to_string(-flag);
}

// A value in double brackets with every character twice stands for itself in single ones.
std::string unescape(const std::string &word)
{
    if (word.size() < 4 || !word.starts_with("[[") || !word.ends_with("]]"))
        return word;
    std::string out = "[";
    for (std::size_t i = 2; i < word.size() - 2; i += 2)
    {
        if (word[i] != word[i + 1])
            return word;
        out += word[i];
    }
    return out + "]";
}

} // namespace

CommandLine read_command_line(const std::vector<std::string> &given_words,
                              const std::function<Option(std::string_view)> &kind_of)
{
    std::vector<std::string> words = given_words;
    CommandLine out;
    std::map<std::string, std::vector<std::string>> flags;
    std::map<std::string, std::string> values;
    bool options_ended = false;
    bool help = false;

    for (std::size_t at = 0; at < words.size();)
    {
        const std::string word = words[at++];
        if (options_ended)
        {
            out.rest.push_back(word);
            continue;
        }
        if (word == "--")
        {
            options_ended = true;
            out.rest.push_back(word);
            continue;
        }

        std::string name;
        std::string value;
        if (word.size() > 2 && word.starts_with("--") && valid_first(word[2]))
        {
            const std::size_t equals = word.find('=');
            name = word.substr(2, equals == std::string::npos ? equals : equals - 2);
            if (equals != std::string::npos)
                value = word.substr(equals + 1);
        }
        else if (word.size() > 1 && word[0] == '-' && valid_first(word[1]))
        {
            // The one short option is -h.
            if (word[1] != 'h')
            {
                out.rest.push_back(word);
                continue;
            }
            help = true;
            // What follows the letter is read again as a word of its own: -hx is -h -x.
            if (word.size() > 2)
                words.insert(words.begin() + static_cast<std::ptrdiff_t>(at), "-" + word.substr(2));
            continue;
        }
#if defined(_WIN32)
        else if (word.size() > 1 && word[0] == '/' && valid_first(word[1]))
        {
            const std::size_t colon = word.find(':');
            name = word.substr(1, colon == std::string::npos ? colon : colon - 1);
            if (colon != std::string::npos)
                value = word.substr(colon + 1);
            if (name == "h")
            {
                help = true;
                continue;
            }
        }
#endif
        else
        {
            out.rest.push_back(word);
            continue;
        }

        if (name == "help")
        {
            help = true;
            continue;
        }
        Option kind = kind_of(name);
        bool negated = false;
        if (kind == Option::none && name.starts_with("no-") && kind_of(std::string_view(name).substr(3)) == Option::flag)
        {
            kind = Option::flag;
            negated = true;
            name.erase(0, 3);
        }
        if (kind == Option::none)
        {
            out.rest.push_back(word);
        }
        else if (kind == Option::flag)
        {
            flags[name].push_back(flag_word(negated, value));
        }
        else
        {
            if (value.empty())
            {
                if (at == words.size())
                {
                    out.error = "--" + name + ": 1 required TEXT missing";
                    return out;
                }
                value = words[at++];
            }
            values[name] = unescape(value);
        }
    }
    if (help)
    {
        out.error = "--help: there is no help";
        return out;
    }
    for (const auto &[name, given] : flags)
        out.values.emplace_back(name, flag_is_on(given) ? "true" : "false");
    for (const auto &[name, given] : values)
        out.values.emplace_back(name, given);
    return out;
}

bool option_of_old_runtime(std::string_view name)
{
    // ReXGlue's settings since SDK 0.11 have a dot in their names. Its program takes any such name, and one that no
    // part of it registers waits there for ever.
    if (name.find('.') != std::string_view::npos)
        return true;
    // Its older names and flags, as far as our program has no setting for them.
    static constexpr std::string_view kRuntime[] = {
        "clock_no_scaling", "config_file", "ffmpeg_verbose", "fullscreen_exclusive",
        "gpu_allow_invalid_fetch_constants",
        "ignore_thread_affinities", "ignore_thread_priorities", "left_stick_deadzone_percentage", "log_flush_interval",
        "metadata_root", "mnk_passthrough", "modules", "occlusion_query_enable", "profiler", "protect_on_release",
        "right_stick_deadzone_percentage", "scribble_heap", "single_instance", "store_shaders", "vibration",
        "writable_code_segments",
    };
    // NativeXRenderer's switches for its own making and testing, which its settings menu never shows.
    static constexpr std::string_view kRenderer[] = {
        "native_partition_overlap", "native_x_renderer_binding_cache", "native_x_renderer_camera_vote",
        "native_x_renderer_christmas_snow_bursts", "native_x_renderer_compare_unwatched", "native_x_renderer_debug_hud",
        "native_x_renderer_dlss_bias_mask", "native_x_renderer_dlss_preset", "native_x_renderer_draw_log",
        "native_x_renderer_dynamic_heap_mb", "native_x_renderer_flag_cloth", "native_x_renderer_keep_pipeline_cache",
        "native_x_renderer_map_guest_memory",
        "native_x_renderer_object_motion",
        "native_x_renderer_param_gen_texel_centre", "native_x_renderer_pipeline_storage",
        "native_x_renderer_pipeline_wait_budget_ms", "native_x_renderer_planar_cull", "native_x_renderer_planar_every",
        "native_x_renderer_planar_scale", "native_x_renderer_present_with_swaps",
        "native_x_renderer_reactive_after_decals", "native_x_renderer_reactive_before_effects",
        "native_x_renderer_reactive_mask", "native_x_renderer_reactive_scale", "native_x_renderer_reactive_sea",
        "native_x_renderer_reactive_weapon", "native_x_renderer_read_back_queued", "native_x_renderer_record_thread",
        "native_x_renderer_record_thread_cores", "native_x_renderer_replay_recorded_targets",
        "native_x_renderer_replay_threads", "native_x_renderer_scene_pipeline_wait_ms",
        "native_x_renderer_sparse_guest_memory", "native_x_renderer_thread", "native_x_renderer_tick_interpolation",
        "native_x_renderer_trace", "native_x_renderer_trace_dump_at", "native_x_renderer_trace_dump_frames",
        "native_x_renderer_trace_interval", "native_x_renderer_unwatch_rewritten", "native_x_renderer_upload_ahead",
        "native_x_renderer_upscaler_mip_bias", "native_x_renderer_upscaler_world_depth", "native_x_renderer_verify",
        "native_x_renderer_verify_at", "native_x_renderer_verify_frames", "native_x_renderer_views",
        "native_x_renderer_wait_offscreen_pipelines",
    };
    return std::ranges::find(kRuntime, name) != std::end(kRuntime) ||
           std::ranges::find(kRenderer, name) != std::end(kRenderer);
}

} // namespace bf::reborn

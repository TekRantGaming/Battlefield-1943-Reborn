#include <bf/reborn/large_reads.h>
#include <bf/reborn/player_file.h>
#include <bf/reborn/whole_files.h>

#include <xxhash.h>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace bf::reborn
{

namespace
{

namespace fs = std::filesystem;

constexpr std::string_view kEnd = "end\n";

// "<size> <checksum>", or nothing when the file cannot be read to its end.
std::optional<std::string> words_of(const fs::path &file)
{
    LargeReads in(file);
    const std::size_t size = in.size();
    if (size == 0)
        return std::nullopt;
    const std::size_t piece = std::min(size, std::max<std::size_t>(in.piece(), 1 << 20));
    const std::unique_ptr<char[]> bytes(new char[piece]);
    const std::unique_ptr<XXH3_state_t, XXH_errorcode (*)(XXH3_state_t *)> state(XXH3_createState(), XXH3_freeState);
    if (!state || XXH3_64bits_reset(state.get()) != XXH_OK)
        return std::nullopt;
    for (std::size_t left = size; left;)
    {
        const std::size_t now = std::min(left, piece);
        if (!in.read(bytes.get(), now) || XXH3_64bits_update(state.get(), bytes.get(), now) != XXH_OK)
            return std::nullopt;
        left -= now;
    }
    char sum[17] = {};
    std::to_chars(sum, sum + 16, static_cast<std::uint64_t>(XXH3_64bits_digest(state.get())), 16);
    return std::to_string(size) + ' ' + sum;
}

fs::path note_of(fs::path archive)
{
    archive += ".whole";
    return archive;
}

} // namespace

bool note_whole(const fs::path &note, const std::vector<fs::path> &files)
{
    std::string text;
    for (const fs::path &file : files)
    {
        const std::optional<std::string> words = words_of(file);
        if (!words)
        {
            text.clear();
            break;
        }
        const std::u8string name = file.lexically_relative(note.parent_path()).generic_u8string();
        text += *words + ' ' + std::string(name.begin(), name.end()) + '\n';
    }
    if (!text.empty() && write_player_file(note, text + std::string(kEnd)))
        return true;
    std::error_code error;
    fs::remove(note, error);
    return false;
}

bool note_level(const fs::path &archive, const std::vector<fs::path> &others)
{
    std::vector<fs::path> files;
    std::error_code error;
    for (fs::directory_iterator at(archive.parent_path(), error), end; !error && at != end; at.increment(error))
        if (at->path().extension() == ".fbrb")
            files.push_back(at->path());
    std::sort(files.begin(), files.end());
    files.insert(files.end(), others.begin(), others.end());
    return note_whole(note_of(archive), files);
}

namespace
{

// `all`: the rest is looked at too once one of them is broken.
std::optional<Looked> look_at(const fs::path &note, bool all)
{
    std::ifstream in(note, std::ios::binary);
    std::string text(std::istreambuf_iterator<char>(in), {});
    std::erase(text, '\r');
    if (!text.ends_with(kEnd) || text.size() == kEnd.size())
        return std::nullopt;
    Looked out;
    std::string_view rest(text);
    rest.remove_suffix(kEnd.size());
    while (!rest.empty() && (all || out.broken.empty()))
    {
        const std::string_view line = rest.substr(0, rest.find('\n'));
        rest.remove_prefix(std::min(line.size() + 1, rest.size()));
        const std::size_t name = line.find(' ', line.find(' ') + 1);
        if (name == std::string_view::npos)
            return std::nullopt;
        const fs::path file = (note.parent_path() / fs::path(std::u8string(line.begin() + name + 1, line.end()))).lexically_normal();
        out.named.push_back(file);
        // The size first: it costs nothing.
        std::error_code error;
        if (std::to_string(fs::file_size(file, error)) != line.substr(0, line.find(' ')) || error ||
            words_of(file) != line.substr(0, name))
            out.broken.push_back(file);
    }
    return out;
}

} // namespace

bool still_whole(const fs::path &note)
{
    const std::optional<Looked> looked = look_at(note, false);
    return looked && looked->broken.empty();
}

bool level_whole(const fs::path &archive)
{
    return still_whole(note_of(archive));
}

std::optional<Looked> look_at_level(const fs::path &archive)
{
    return look_at(note_of(archive), true);
}

} // namespace bf::reborn

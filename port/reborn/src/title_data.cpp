// The reader of the title's XDBF database. Every offset is checked: a broken file gives nothing.

#include <bf/reborn/title_data.h>

#include <cstring>

namespace rex::system::util
{
namespace
{

constexpr std::uint32_t kMagicXdbf = 0x58444246; // "XDBF"
constexpr std::uint64_t kIdDefaultLanguage = 0x58535443; // "XSTC"
constexpr std::uint64_t kIdAchievements = 0x58414348;    // "XACH"
constexpr std::uint16_t kStringTitle = 0x8000;
constexpr std::size_t kHeaderSize = 24;
constexpr std::size_t kEntrySize = 18;
constexpr std::size_t kFreeSize = 8;
constexpr std::size_t kSectionHeaderSize = 14;
constexpr std::size_t kAchievementSize = 0x24;
constexpr std::uint32_t kEnglish = 1;

std::uint16_t load16(const std::uint8_t *at)
{
    return static_cast<std::uint16_t>(at[0] << 8 | at[1]);
}

std::uint32_t load32(const std::uint8_t *at)
{
    return static_cast<std::uint32_t>(load16(at)) << 16 | load16(at + 2);
}

std::uint64_t load64(const std::uint8_t *at)
{
    return static_cast<std::uint64_t>(load32(at)) << 32 | load32(at + 4);
}

} // namespace

XdbfGameData::XdbfGameData(const std::uint8_t *data, std::size_t size)
{
    if (!data || size <= kHeaderSize || load32(data) != kMagicXdbf)
        return;
    const std::uint64_t count = load32(data + 8);
    const std::uint32_t used = load32(data + 12);
    const std::uint64_t content = kHeaderSize + count * kEntrySize + std::uint64_t{load32(data + 16)} * kFreeSize;
    if (used > count || content > size)
        return;
    data_ = data;
    size_ = size;
    content_ = static_cast<std::size_t>(content);
    entries_ = used;
}

XdbfBlock XdbfGameData::GetEntry(XdbfSection section, std::uint64_t id) const
{
    for (std::uint32_t i = 0; data_ && i < entries_; ++i)
    {
        const std::uint8_t *entry = data_ + kHeaderSize + i * kEntrySize;
        if (load16(entry) != static_cast<std::uint16_t>(section) || load64(entry + 2) != id)
            continue;
        const std::uint64_t begin = std::uint64_t{content_} + load32(entry + 10);
        const std::uint32_t length = load32(entry + 14);
        if (begin + length > size_)
            return {};
        return {data_ + begin, length};
    }
    return {};
}

std::string XdbfGameData::text(std::uint32_t language, std::uint16_t id) const
{
    const XdbfBlock table = GetEntry(XdbfSection::kStringTable, language);
    if (!table || table.size < kSectionHeaderSize)
        return {};
    std::size_t at = kSectionHeaderSize;
    for (std::uint16_t left = load16(table.buffer + 12); left; --left)
    {
        if (at + 4 > table.size)
            break;
        const std::size_t length = load16(table.buffer + at + 2);
        if (at + 4 + length > table.size)
            break;
        if (load16(table.buffer + at) == id)
            return std::string(reinterpret_cast<const char *>(table.buffer + at + 4), length);
        at += 4 + length;
    }
    return {};
}

std::vector<AchievementInfo> XdbfGameData::achievements(std::uint32_t language) const
{
    std::vector<AchievementInfo> out;
    const XdbfBlock table = GetEntry(XdbfSection::kMetadata, kIdAchievements);
    if (!table || table.size < kSectionHeaderSize)
        return out;
    if (text(language, kStringTitle).empty())
    {
        const XdbfBlock fallback = GetEntry(XdbfSection::kMetadata, kIdDefaultLanguage);
        language = fallback && fallback.size >= 16 ? load32(fallback.buffer + 12) : kEnglish;
    }
    const std::uint16_t count = load16(table.buffer + 12);
    for (std::size_t i = 0; i < count && kSectionHeaderSize + (i + 1) * kAchievementSize <= table.size; ++i)
    {
        const std::uint8_t *row = table.buffer + kSectionHeaderSize + i * kAchievementSize;
        AchievementInfo info;
        info.id = load16(row);
        info.label = text(language, load16(row + 2));
        info.description = text(language, load16(row + 4));
        info.unachieved_description = text(language, load16(row + 6));
        info.image_id = load32(row + 8);
        info.gamerscore = load16(row + 12);
        info.flags = load32(row + 16);
        out.push_back(std::move(info));
    }
    return out;
}

} // namespace rex::system::util

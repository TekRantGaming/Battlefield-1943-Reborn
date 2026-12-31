// The title's XDBF database: achievements, their strings and their pictures.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "achievements.h"

namespace rex::system::util
{

enum class XdbfSection : std::uint16_t
{
    kMetadata = 1,
    kImage = 2,
    kStringTable = 3,
};

struct XdbfBlock
{
    const std::uint8_t *buffer = nullptr;
    std::size_t size = 0;

    explicit operator bool() const { return buffer != nullptr; }
};

class XdbfGameData
{
public:
    // A reader of data the caller keeps. Every offset is checked against size.
    XdbfGameData(const std::uint8_t *data, std::size_t size);

    bool is_valid() const { return data_ != nullptr; }
    bool IsValid() const { return is_valid(); } // SDK 0.12's name
    XdbfBlock GetEntry(XdbfSection section, std::uint64_t id) const;

    // In language, or in the title's own default when the title has no name in that one.
    std::vector<AchievementInfo> achievements(std::uint32_t language) const;

private:
    std::string text(std::uint32_t language, std::uint16_t id) const;

    const std::uint8_t *data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t content_ = 0;
    std::uint32_t entries_ = 0;
};

} // namespace rex::system::util

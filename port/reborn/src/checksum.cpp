// The checksum of a gzip member for Reborn's miniz, which builds the levels of custom maps and of Wake Island Frozen.
// miniz's own reads its table once for each byte and needs a third of a second for one level. This one takes sixteen
// bytes a step from sixteen tables. The values are the same: CRC-32 with the reversed polynomial EDB88320, as in zlib.
// miniz.c is built with USE_EXTERNAL_MZCRC and asks for the function by its own name (reborn_build.py).
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

extern "C" unsigned long mz_crc32(unsigned long before, const unsigned char *data, std::size_t size);

namespace
{
using Table = std::array<std::uint32_t, 256>;

constexpr std::array<Table, 16> make_tables()
{
    std::array<Table, 16> tables{};
    for (std::uint32_t i = 0; i < 256; ++i)
    {
        std::uint32_t value = i;
        for (int bit = 0; bit < 8; ++bit)
            value = (value & 1) ? 0xEDB88320u ^ (value >> 1) : value >> 1;
        tables[0][i] = value;
    }
    for (std::size_t further = 1; further < tables.size(); ++further)
        for (std::uint32_t i = 0; i < 256; ++i)
        {
            const std::uint32_t value = tables[further - 1][i];
            tables[further][i] = (value >> 8) ^ tables[0][value & 0xFF];
        }
    return tables;
}

constexpr std::array<Table, 16> kTables = make_tables();

// Four bytes, the first of them lowest. `far` is the table of the first, the others follow downwards.
std::uint32_t four(std::uint32_t bytes, int far)
{
    return kTables[far][bytes & 0xFF] ^ kTables[far - 1][(bytes >> 8) & 0xFF] ^
           kTables[far - 2][(bytes >> 16) & 0xFF] ^ kTables[far - 3][bytes >> 24];
}
} // namespace

unsigned long mz_crc32(unsigned long before, const unsigned char *data, std::size_t size)
{
    if (!data)
        return 0; // what miniz answers to no data
    std::uint32_t value = ~static_cast<std::uint32_t>(before);
    for (; size >= 16; data += 16, size -= 16)
    {
        std::uint32_t words[4];
        std::memcpy(words, data, sizeof(words));
        value = four(words[0] ^ value, 15) ^ four(words[1], 11) ^ four(words[2], 7) ^ four(words[3], 3);
    }
    for (; size; --size)
        value = (value >> 8) ^ kTables[0][(value ^ *data++) & 0xFF];
    return ~value & 0xFFFFFFFFu;
}

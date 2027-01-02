// The station's model, pictures and collision, inside the program (rush_station.h): no player and no server can miss them.
#include <bf/reborn/rush_station.h>

#include "reborn/data/rush/station.h" // its text changes with the pack, so this file is compiled again

// The assembler reads the pack from the checkout's own folder, where every compiler run of the build stands.
#if defined(_WIN32)
#define BF_STATION_SECTION ".section .rdata,\"dr\"\n"
#else
#define BF_STATION_SECTION ".section .rodata,\"a\"\n"
#endif
__asm__(BF_STATION_SECTION ".balign 16\n.globl bf_rush_station_pack\nbf_rush_station_pack:\n"
                           ".incbin \"port/reborn/data/rush/station.pack\" # " BF_RUSH_STATION_MADE "\n"
                           ".globl bf_rush_station_pack_end\nbf_rush_station_pack_end:\n.byte 0\n.balign 4\n.text\n");
extern "C" const std::uint8_t bf_rush_station_pack[], bf_rush_station_pack_end[];

namespace bf::reborn::rush::station
{

std::span<const std::uint8_t> pack() { return {bf_rush_station_pack, bf_rush_station_pack_end}; }
const char *pack_word() { return BF_RUSH_STATION_MADE; }

} // namespace bf::reborn::rush::station

// Test of load_module (task T-0099) on the mapped guest space of T-0060, with the player's default.xex:
//   load_tests <default.xex>
// It loads the title three times into fresh spaces: with every variable bound, with none (must fail and list
// them), and with none allowed (ReXGlue's markers). Then it checks the bytes, the import slots, the page states
// and protections, the loader data entry and the header copy.
#include <bf/loader/load.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "platform/core/memory/native/mapped_space.h"

using namespace bf::loader;
using bf::platform::memory::MappedGuestSpace;
using bf::platform::memory::RegionInfo;

namespace {

int g_checks = 0;
int g_failed = 0;

void check(bool ok, const std::string &what)
{
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

u32 be32(const u8 *p)
{
    return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | u32(p[3]);
}

// Gives each asked variable four bytes of the system heap, and remembers what it gave.
class FakeVariables final : public VariableExports {
public:
    explicit FakeVariables(MappedGuestSpace &space) : space_(space) {}
    bool find(std::string_view library, u16 ordinal, u32 *guest_address) override
    {
        const std::string key = std::string(library) + ":" + std::to_string(ordinal);
        auto it = given.find(key);
        if (it == given.end())
            it = given.emplace(key, space_.system_heap_alloc(4, 0x20)).first;
        *guest_address = it->second;
        return it->second != 0;
    }
    std::map<std::string, u32> given;

private:
    MappedGuestSpace &space_;
};

std::unique_ptr<MappedGuestSpace> make_space()
{
    std::string error;
    auto space = MappedGuestSpace::create(&error);
    check(space != nullptr, "guest space: " + error);
    return space;
}

}  // namespace

int main(int argc, char **argv)
{
    if (argc < 2) {
        std::printf("usage: load_tests <default.xex>\n");
        return 2;
    }
    std::vector<u8> file;
    {
        std::ifstream f(argv[1], std::ios::binary);
        file.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    check(!file.empty(), "read the executable");

    XexHeader header;
    std::string error;
    check(parse_xex(file.data(), file.size(), &header, &error), "parse: " + error);
    std::vector<u8> image;
    check(read_image(header, file.data(), file.size(), 0x10000, &image, &error), "image: " + error);

    // 1. Every variable bound.
    {
        auto space = make_space();
        if (!space)
            return 1;
        // Before the load the xex heap holds ReXGlue's startup range at 0x80000000.
        RegionInfo before = {};
        check(space->lookup_heap(0x80000000)->query_region_info(0x80000000, &before) && before.state != 0,
              "startup range at 0x80000000 before the load");

        FakeVariables variables(*space);
        LoadedModule m;
        LoadOptions options;
        options.module_handle = 0xF8000004;
        const bool ok = load_module(*space, file.data(), file.size(), &variables, options, &m, &error);
        check(ok, "load: " + error);
        if (!ok)
            return 1;
        std::printf("loaded %08X bytes at %08X, entry %08X, stack %08X, code %08X to %08X\n", m.image_size,
                    m.base_address, m.entry_point, m.stack_size, m.low_code, m.high_code);
        std::printf("loader entry %08X, header %08X, %zu import records\n", m.ldr_entry, m.guest_header,
                    m.imports.size());

        // The bytes: the image, except the variable slots.
        const u8 *host = space->translate_virtual(m.base_address);
        std::size_t differ = 0;
        std::map<u32, const ImportRecord *> slots;
        for (const ImportRecord &r : m.imports) {
            if (r.variable)
                slots[r.address] = &r;
        }
        for (std::size_t i = 0; i < image.size(); ++i) {
            const u32 word = static_cast<u32>(i & ~std::size_t(3)) + m.base_address;
            if (host[i] != image[i] && !slots.count(word))
                ++differ;
        }
        check(differ == 0, "the image bytes in guest memory, " + std::to_string(differ) + " differ");

        std::size_t thunks = 0, variables_bound = 0, function_slots = 0;
        for (const ImportRecord &r : m.imports) {
            if (r.thunk)
                ++thunks;
            else if (r.variable) {
                ++variables_bound;
                const std::string key = r.library + ":" + std::to_string(r.ordinal);
                check(r.bound && be32(host + (r.address - m.base_address)) == variables.given[key],
                      "variable slot " + key + " holds its address");
            } else {
                ++function_slots;
                // A function slot keeps the record: type 0, the library index, the ordinal.
                check((be32(host + (r.address - m.base_address)) & 0xFFFF) == r.ordinal,
                      "function slot keeps its record");
            }
        }
        std::printf("%zu thunks, %zu function slots, %zu variables\n", thunks, function_slots, variables_bound);
        check(thunks == 279, "279 import thunks");
        check(function_slots == 279, "279 function slots");
        check(variables_bound == 11, "11 kernel variables");
        check(m.unbound.empty(), "no unbound variable");

        // Page states and protections: each section as its descriptor says.
        u32 page = 0;
        auto *heap = space->lookup_heap(m.base_address);
        std::size_t wrong = 0;
        for (const XexPageDescriptor &d : m.header.pages) {
            const u32 address = m.base_address + page * 0x10000;
            u32 protect = 0;
            const bool q = heap->query_protect(address, &protect);
            const u32 want = d.info == kSectionData ? 3u : 1u;
            if (!q || protect != want)
                ++wrong;
            page += d.page_count;
        }
        check(wrong == 0, "the protection of every page run, " + std::to_string(wrong) + " wrong");

        // The startup range of 0x80000000 is gone from the table, as after ReXGlue's Reset, and its constant
        // stays in the host bytes.
        RegionInfo after = {};
        check(heap->query_region_info(0x80000000, &after) && after.state == 0,
              "the startup range at 0x80000000 is free after the load");
        check(space->read_u32(0x8000001C) == 0x2A6E3F38, "the constant at 0x8000001C stays");

        // The loader data entry and the header copy.
        const u8 *ldr = space->translate_virtual(m.ldr_entry);
        check(be32(ldr + 0x48) == 0xF8000004, "loader entry checksum holds the handle");
        check(be32(ldr + 0x18) == 0, "loader entry dll base");
        check(be32(ldr + 0x1C) == m.base_address, "loader entry image base");
        check(be32(ldr + 0x38) == m.header.image_size, "loader entry image size");
        check(be32(ldr + 0x3C) == m.entry_point, "loader entry entry point");
        check(be32(ldr + 0x58) == m.guest_header, "loader entry header");
        check(std::memcmp(space->translate_virtual(m.guest_header), file.data(), m.header.header_size) == 0,
              "the header copy");
        check(m.ldr_entry < m.guest_header, "the loader entry is made before the header copy");
        check(m.entry_point == 0x827D78B0 && m.base_address == 0x82000000 && m.stack_size == 0x40000,
              "entry, base and stack of this title");
        check(m.low_code >= m.base_address && m.high_code <= m.base_address + m.image_size &&
                  m.low_code < m.high_code,
              "the code range");
    }

    // 2. No variables: the load fails and names all eleven.
    {
        auto space = make_space();
        if (!space)
            return 1;
        LoadedModule m;
        const bool ok = load_module(*space, file.data(), file.size(), nullptr, LoadOptions(), &m, &error);
        check(!ok && m.unbound.size() == 11, "a load without variables fails and lists 11");
        std::printf("without variables: %s\n", error.c_str());
    }

    // 3. No variables, allowed: ReXGlue's markers.
    {
        auto space = make_space();
        if (!space)
            return 1;
        LoadedModule m;
        LoadOptions options;
        options.allow_unbound_variables = true;
        const bool ok = load_module(*space, file.data(), file.size(), nullptr, options, &m, &error);
        check(ok, "a load with unbound variables allowed: " + error);
        const u8 *host = space->translate_virtual(m.base_address);
        for (const ImportRecord &r : m.imports) {
            if (r.variable)
                check(be32(host + (r.address - m.base_address)) == (0xD000BEEF | (u32(r.ordinal) & 0xFFF) << 16),
                      "marker in an unbound variable slot");
        }
    }

    std::printf("load_tests: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

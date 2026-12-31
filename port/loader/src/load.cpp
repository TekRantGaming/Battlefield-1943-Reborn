// Maps the player's executable into the guest space (task T-0099). include/bf/loader/load.h says what it does;
// docs/loader.md has ReXGlue's order, which this follows, and the one difference.
#include <bf/loader/load.h>

#include <cstring>
#include <map>
#include <utility>

#include "platform/core/memory/native/mapped_space.h"

namespace bf::loader {
namespace {

using bf::platform::memory::Heap;
using bf::platform::memory::kAllocCommit;
using bf::platform::memory::kAllocReserve;
using bf::platform::memory::kProtectRead;
using bf::platform::memory::kProtectWrite;
using bf::platform::memory::MappedGuestSpace;
using bf::platform::memory::RegionInfo;

constexpr u32 kLdrChecksum = 0x48;
constexpr u32 kLdrDllBase = 0x18;
constexpr u32 kLdrImageBase = 0x1C;
constexpr u32 kLdrFullImageSize = 0x38;
constexpr u32 kLdrEntryPoint = 0x3C;
constexpr u32 kLdrXexHeaderBase = 0x58;

bool fail(std::string *error, const std::string &what)
{
    if (error)
        *error = what;
    return false;
}

std::string hex(u32 v)
{
    static const char digits[] = "0123456789ABCDEF";
    std::string s = "0x";
    for (int i = 7; i >= 0; --i)
        s += digits[(v >> (i * 4)) & 0xF];
    return s;
}

u32 read_be32(const u8 *p)
{
    return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | u32(p[3]);
}

void write_be32(u8 *p, u32 v)
{
    p[0] = static_cast<u8>(v >> 24);
    p[1] = static_cast<u8>(v >> 16);
    p[2] = static_cast<u8>(v >> 8);
    p[3] = static_cast<u8>(v);
}

// ReXGlue's BaseHeap::Reset clears the page table of the heap and leaves the host pages as they are. The heaps
// of T-0035 have no reset, so every allocation of the heap is released: the table ends the same, and the host
// pages too, since a release does nothing on the host. Only the count of unreserved pages differs (docs/loader.md).
bool clear_heap(Heap &heap, std::string *error)
{
    const u32 base = heap.heap_base();
    const std::uint64_t end = std::uint64_t(base) + heap.heap_size();
    for (std::uint64_t address = base; address < end;) {
        RegionInfo info = {};
        if (!heap.query_region_info(static_cast<u32>(address), &info) || !info.region_size)
            return fail(error, "cannot read the regions of the heap at " + hex(base));
        if (info.state && info.allocation_base == info.base_address) {
            u32 released = 0;
            if (!heap.release(info.allocation_base, &released))
                return fail(error, "cannot clear the heap at " + hex(info.allocation_base));
        }
        address = std::uint64_t(info.base_address) + info.region_size;
    }
    return true;
}

}  // namespace

bool read_module(MappedGuestSpace &space, const u8 *file, std::size_t size, const LoadOptions &options, ReadModule *out,
                 std::string *error)
{
    *out = ReadModule();
    const XexHeader &h = out->header;
    if (!parse_xex(file, size, &out->header, error))
        return false;
    if (h.compression == 3)
        return fail(error, "the file is a patch, not an executable");
    const Heap *const heap = space.lookup_heap(h.base_address);
    if (!heap)
        return fail(error, "no heap holds the base address " + hex(h.base_address));
    const u32 page_size = heap->page_size();
    return read_image(h, file, size, page_size, &out->image, error) &&
           (!options.verify_pages || verify_pages(h, out->image.data(), out->image.size(), page_size, error));
}

bool load_module(MappedGuestSpace &space, const u8 *file, std::size_t size, VariableExports *variables,
                 const LoadOptions &options, LoadedModule *out, std::string *error)
{
    ReadModule read;
    if (!read_module(space, file, size, options, &read, error)) {
        *out = LoadedModule();
        out->header = std::move(read.header);
        return false;
    }
    return load_module(space, std::move(read), variables, options, out, error);
}

bool load_module(MappedGuestSpace &space, ReadModule &&read, VariableExports *variables, const LoadOptions &options,
                 LoadedModule *out, std::string *error)
{
    *out = LoadedModule();
    LoadedModule &m = *out;
    m.header = std::move(read.header);
    const XexHeader &h = m.header;
    const std::vector<u8> image = std::move(read.image);

    // UserModule's constructor makes the loader data entry first there. The image is read already.
    m.ldr_entry = space.system_heap_alloc(kLdrEntrySize, 0x20);
    if (!m.ldr_entry)
        return fail(error, "no room in the system heap for the loader data entry");
    write_be32(space.translate_virtual(m.ldr_entry) + kLdrChecksum, options.module_handle);

    m.base_address = h.base_address;
    Heap *heap = space.lookup_heap(m.base_address);
    if (!heap)
        return fail(error, "no heap holds the base address " + hex(m.base_address));
    const u32 page_size = heap->page_size();

    // ReadImage: the heap is cleared, the image range is allocated and zeroed, the image goes in.
    if (!clear_heap(*heap, error))
        return false;
    m.image_size = static_cast<u32>(image.size());
    if (!heap->alloc_fixed(m.base_address, m.image_size, 4096, kAllocReserve | kAllocCommit,
                           kProtectRead | kProtectWrite))
        return fail(error, "cannot allocate the image at " + hex(m.base_address) + ", " + hex(m.image_size) +
                               " bytes");
    u8 *const host = space.translate_virtual(m.base_address);
    std::memcpy(host, image.data(), image.size());

    // LoadContinue: the code range.
    m.low_code = 0xFFFFFFFF;
    m.high_code = 0;
    u32 page = 0;
    for (const XexPageDescriptor &d : h.pages) {
        const u32 start = m.base_address + page * page_size;
        const u32 stop = start + d.page_count * page_size;
        if (d.info == kSectionCode) {
            if (start < m.low_code)
                m.low_code = start;
            if (stop > m.high_code)
                m.high_code = stop;
        }
        page += d.page_count;
    }

    // The imports. A record of type 0 whose ordinal also has a record of type 1 is the slot of a function: the
    // recompiled code calls the function by name, so the slot keeps its value. Any other record of type 0 is a
    // variable: it gets the variable's guest address.
    auto in_image = [&](u32 address) {
        return address >= m.base_address && address - m.base_address <= m.image_size - 4;
    };
    for (const XexImportLibrary &library : h.imports) {
        std::map<u16, std::pair<u32, u32>> by_ordinal;  // ordinal: type 0 record, type 1 record
        for (u32 record : library.records) {
            if (!in_image(record))
                return fail(error, "an import record of " + library.name + " lies outside the image: " + hex(record));
            const u32 value = read_be32(host + (record - m.base_address));
            const u32 type = value >> 24;
            const u16 ordinal = static_cast<u16>(value & 0xFFFF);
            if (type == 0)
                by_ordinal[ordinal].first = record;
            else if (type == 1)
                by_ordinal[ordinal].second = record;
        }
        for (const auto &[ordinal, records] : by_ordinal) {
            if (records.second) {
                ImportRecord thunk;
                thunk.library = library.name;
                thunk.ordinal = ordinal;
                thunk.address = records.second;
                thunk.thunk = true;
                m.imports.push_back(thunk);
            }
            if (!records.first)
                continue;
            ImportRecord slot;
            slot.library = library.name;
            slot.ordinal = ordinal;
            slot.address = records.first;
            slot.variable = records.second == 0;
            if (slot.variable) {
                u32 address = 0;
                u8 *const where = host + (slot.address - m.base_address);
                if (variables && variables->find(library.name, ordinal, &address)) {
                    write_be32(where, address);
                    slot.bound = true;
                } else {
                    m.unbound.push_back(library.name + " variable " + hex(ordinal) + " at " + hex(slot.address));
                    write_be32(where, 0xD000BEEF | (u32(ordinal) & 0xFFF) << 16);
                }
            }
            m.imports.push_back(slot);
        }
    }
    if (!m.unbound.empty() && !options.allow_unbound_variables) {
        std::string list;
        for (const std::string &u : m.unbound)
            list += (list.empty() ? "" : "; ") + u;
        return fail(error, "the platform has no address for " + std::to_string(m.unbound.size()) +
                               " variable imports: " + list);
    }

    // The protection of each section.
    page = 0;
    for (const XexPageDescriptor &d : h.pages) {
        const u32 address = m.base_address + page * page_size;
        const u32 bytes = d.page_count * page_size;
        bool ok = true;
        if (d.info == kSectionCode || d.info == kSectionReadOnlyData)
            ok = heap->protect(address, bytes, kProtectRead);
        else if (d.info == kSectionData)
            ok = heap->protect(address, bytes, kProtectRead | kProtectWrite);
        if (!ok)
            return fail(error, "cannot protect " + hex(address));
        page += d.page_count;
    }

    // LoadXexContinue: the header in the system heap and the loader data entry.
    m.guest_header = space.system_heap_alloc(h.header_size, 0x20);
    if (!m.guest_header)
        return fail(error, "no room in the system heap for the header");
    std::memcpy(space.translate_virtual(m.guest_header), h.raw.data(), h.header_size);
    m.entry_point = h.entry_point;
    m.stack_size = h.stack_size;
    u8 *const ldr = space.translate_virtual(m.ldr_entry);
    write_be32(ldr + kLdrDllBase, 0);
    write_be32(ldr + kLdrXexHeaderBase, m.guest_header);
    write_be32(ldr + kLdrFullImageSize, h.image_size);
    write_be32(ldr + kLdrImageBase, m.base_address);
    write_be32(ldr + kLdrEntryPoint, m.entry_point);
    return true;
}

}  // namespace bf::loader

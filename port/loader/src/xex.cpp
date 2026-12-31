// The XEX2 header and image of the player's executable (task T-0099). include/bf/loader/xex.h says what each
// call does. The rules were read in ReXGlue's src/system/xex_module.cpp and include/rex/system/util/xex2_info.h
// (local/reborn/sdk/src-bf); none of that code is copied.
#include <bf/loader/xex.h>

#include <cstring>

#include "crypto.h"
#include "lzx.h"

namespace bf::loader {
namespace {

constexpr u32 kXex2Magic = 0x58455832;  // "XEX2"

// The keys that decrypt a title's session key. Public, and the same in every Xbox 360 emulator.
constexpr u8 kRetailKey[16] = {0x20, 0xB1, 0x85, 0xA5, 0x9D, 0x28, 0xFD, 0xC3,
                               0x40, 0x58, 0x3F, 0xBB, 0x08, 0x96, 0xBF, 0x91};
constexpr u8 kDevkitKey[16] = {};

// Offsets in the security info.
constexpr u32 kSecImageSize = 0x004;
constexpr u32 kSecImageFlags = 0x10C;
constexpr u32 kSecLoadAddress = 0x110;
constexpr u32 kSecImageDigest = 0x114;
constexpr u32 kSecAesKey = 0x150;
constexpr u32 kSecExportTable = 0x160;
constexpr u32 kSecRegion = 0x178;
constexpr u32 kSecAllowedMedia = 0x17C;
constexpr u32 kSecPageCount = 0x180;
constexpr u32 kSecPages = 0x184;
constexpr u32 kPageDescriptorSize = 24;

u32 be32(const u8 *p)
{
    return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | u32(p[3]);
}

u16 be16(const u8 *p)
{
    return static_cast<u16>((p[0] << 8) | p[1]);
}

bool fail(std::string *error, const std::string &what)
{
    if (error)
        *error = what;
    return false;
}

// A range of the header, checked.
bool in_header(const XexHeader &h, u32 offset, u32 size)
{
    return offset <= h.raw.size() && size <= h.raw.size() - offset;
}

std::string hex(u32 v)
{
    static const char digits[] = "0123456789ABCDEF";
    std::string s = "0x";
    for (int i = 7; i >= 0; --i)
        s += digits[(v >> (i * 4)) & 0xF];
    return s;
}

bool parse_imports(XexHeader *h, u32 offset, std::string *error)
{
    const u8 *raw = h->raw.data();
    if (!in_header(*h, offset, 12))
        return fail(error, "the import libraries are outside the header");
    const u32 total = be32(raw + offset);
    const u32 table_size = be32(raw + offset + 4);
    const u32 table_count = be32(raw + offset + 8);
    if (!in_header(*h, offset, total) || table_size > total - 12)
        return fail(error, "the import libraries are outside the header");

    // The string table: names ended by a zero, each padded to 4 bytes.
    std::vector<std::string> names;
    const u8 *strings = raw + offset + 12;
    for (u32 i = 0; i < table_size && names.size() < table_count;) {
        u32 end = i;
        while (end < table_size && strings[end])
            ++end;
        names.emplace_back(reinterpret_cast<const char *>(strings + i), end - i);
        i = end + 1;
        if (i % 4)
            i += 4 - i % 4;
    }

    u32 library_offset = table_size + 12;
    while (library_offset < total) {
        const u32 at = offset + library_offset;
        if (!in_header(*h, at, 0x28))
            return fail(error, "an import library is outside the header");
        const u32 size = be32(raw + at);
        if (!size)
            break;
        XexImportLibrary library;
        library.id = be32(raw + at + 0x18);
        library.version = be32(raw + at + 0x1C);
        library.version_min = be32(raw + at + 0x20);
        const u32 name_index = be16(raw + at + 0x24) & 0xFF;
        const u32 count = be16(raw + at + 0x26);
        if (name_index >= names.size())
            return fail(error, "an import library names a string that is not there");
        if (!in_header(*h, at + 0x28, count * 4))
            return fail(error, "an import table is outside the header");
        library.name = names[name_index];
        for (u32 i = 0; i < count; ++i) {
            const u32 record = be32(raw + at + 0x28 + i * 4);
            if (record)
                library.records.push_back(record);
        }
        h->imports.push_back(std::move(library));
        library_offset += size;
    }
    return true;
}

// The session key, decrypted with one of the two keys.
void session_key(const XexHeader &h, const u8 key[16], u8 out[16])
{
    aes128_cbc_decrypt(key, h.aes_key, 16, out);
}

bool read_normal(const XexHeader &h, const u8 *data, std::size_t length, const u8 key[16], std::vector<u8> *image,
                 std::string *error)
{
    std::vector<u8> input(data, data + length);
    if (h.encryption == 1)
        aes128_cbc_decrypt(key, data, length, input.data());
    else if (h.encryption != 0)
        return fail(error, "an unknown encryption type");

    // De-block: each block is the size and hash of the next block, then chunks of a 16 bit length and data,
    // ended by a length of 0. The hash covers the whole block.
    std::vector<u8> compressed;
    compressed.reserve(length);
    u32 block_size = h.first_block_size;
    u8 block_hash[20];
    std::memcpy(block_hash, h.first_block_hash, 20);
    std::size_t p = 0;
    while (block_size) {
        if (block_size > input.size() - p || block_size < 24)
            return fail(error, "a compressed block runs past the end of the file");
        u8 digest[20];
        Sha1 sha;
        sha.update(input.data() + p, block_size);
        sha.finish(digest);
        if (std::memcmp(digest, block_hash, 20) != 0)
            return fail(error, "the hash of a compressed block does not match (wrong key?)");
        const std::size_t next = p + block_size;
        const u32 next_size = be32(input.data() + p);
        std::memcpy(block_hash, input.data() + p + 4, 20);
        std::size_t q = p + 24;
        while (true) {
            if (q + 2 > next)
                return fail(error, "a chunk runs past the end of its block");
            const u32 chunk = (u32(input[q]) << 8) | input[q + 1];
            q += 2;
            if (!chunk)
                break;
            if (chunk > next - q)
                return fail(error, "a chunk runs past the end of its block");
            compressed.insert(compressed.end(), input.begin() + q, input.begin() + q + chunk);
            q += chunk;
        }
        p = next;
        block_size = next_size;
    }

    image->assign(h.image_size, 0);
    std::string why;
    if (!lzx_decompress(compressed.data(), compressed.size(), image->data(), image->size(), h.window_size, &why))
        return fail(error, "LZX: " + why);
    return true;
}

bool read_uncompressed(const XexHeader &h, const u8 *data, std::size_t length, const u8 key[16],
                       std::vector<u8> *image, std::string *error)
{
    image->assign(length, 0);
    if (h.encryption == 0)
        std::memcpy(image->data(), data, length);
    else if (h.encryption == 1)
        aes128_cbc_decrypt(key, data, length, image->data());
    else
        return fail(error, "an unknown encryption type");
    return true;
}

bool read_basic(const XexHeader &h, const u8 *data, std::size_t length, u32 page_size, const u8 key[16],
                std::vector<u8> *image, std::string *error)
{
    u32 uncompressed = 0;
    for (const auto &b : h.basic_blocks)
        uncompressed += b.data_size + b.zero_size;
    u32 total = 0;
    for (const auto &d : h.pages)
        total += d.page_count * page_size;
    image->assign(total, 0);

    // One CBC chain over all data runs, as ReXGlue keeps its vector from block to block.
    const Aes128Decrypt aes(key);
    u8 previous[16] = {};
    std::size_t p = 0;
    std::size_t d = 0;
    for (const auto &b : h.basic_blocks) {
        if (b.data_size > length - p || b.data_size > total - d)
            return fail(error, "a basic block runs past the end of the file or the image");
        if (h.encryption == 0) {
            if (b.data_size > uncompressed - d)
                return fail(error, "a basic block runs past the end of the image");
            std::memcpy(image->data() + d, data + p, b.data_size);
        } else if (h.encryption == 1) {
            for (u32 m = 0; m + 16 <= b.data_size; m += 16) {
                u8 cipher[16];
                std::memcpy(cipher, data + p + m, 16);
                u8 plain[16];
                aes.decrypt_block(cipher, plain);
                for (int i = 0; i < 16; ++i)
                    (*image)[d + m + i] = plain[i] ^ previous[i];
                std::memcpy(previous, cipher, 16);
            }
        } else {
            return fail(error, "an unknown encryption type");
        }
        p += b.data_size;
        d += b.data_size + b.zero_size;
    }
    return true;
}

bool read_with_key(const XexHeader &h, const u8 *file, std::size_t size, u32 page_size, const u8 key[16],
                   std::vector<u8> *image, std::string *error)
{
    u8 session[16];
    session_key(h, key, session);
    const u8 *data = file + h.header_size;
    const std::size_t length = size - h.header_size;
    bool ok = false;
    switch (h.compression) {
    case 0:
        ok = read_uncompressed(h, data, length, session, image, error);
        break;
    case 1:
        ok = read_basic(h, data, length, page_size, session, image, error);
        break;
    case 2:
        ok = read_normal(h, data, length, session, image, error);
        break;
    case 3:
        return fail(error, "the file is a patch (delta compression), which this loader does not apply");
    default:
        return fail(error, "an unknown compression type");
    }
    if (!ok)
        return false;
    if (image->size() < 4 || (*image)[0] != 'M' || (*image)[1] != 'Z' || (*image)[2] != 0x90 || (*image)[3] != 0)
        return fail(error, "the image does not start with the PE header");
    return true;
}

}  // namespace

bool XexHeader::find(u32 key, u32 *out) const
{
    const u32 count = raw.size() >= 24 ? be32(raw.data() + 20) : 0;
    for (u32 i = 0; i < count; ++i) {
        const u32 at = 24 + i * 8;
        if (!in_header(*this, at, 8))
            return false;
        if (be32(raw.data() + at) != key)
            continue;
        const u32 value = be32(raw.data() + at + 4);
        switch (key & 0xFF) {
        case 0x00:
            *out = value;
            break;
        case 0x01:
            *out = at + 4;
            break;
        default:
            *out = value;
            break;
        }
        return true;
    }
    return false;
}

bool parse_xex(const u8 *file, std::size_t size, XexHeader *out, std::string *error)
{
    *out = XexHeader();
    if (size < 24)
        return fail(error, "the file is too small for an XEX header");
    if (be32(file) != kXex2Magic)
        return fail(error, "not an XEX2 file");
    XexHeader &h = *out;
    h.module_flags = be32(file + 4);
    h.header_size = be32(file + 8);
    h.security_offset = be32(file + 16);
    const u32 count = be32(file + 20);
    if (h.header_size > size || h.header_size < 24 + count * 8)
        return fail(error, "the header size is outside the file");
    h.raw.assign(file, file + h.header_size);
    const u8 *raw = h.raw.data();

    // The security info.
    const u32 sec = h.security_offset;
    if (!in_header(h, sec, kSecPages))
        return fail(error, "the security info is outside the header");
    h.image_size = be32(raw + sec + kSecImageSize);
    h.image_flags = be32(raw + sec + kSecImageFlags);
    h.load_address = be32(raw + sec + kSecLoadAddress);
    std::memcpy(h.aes_key, raw + sec + kSecAesKey, 16);
    h.export_table = be32(raw + sec + kSecExportTable);
    h.region = be32(raw + sec + kSecRegion);
    h.allowed_media_types = be32(raw + sec + kSecAllowedMedia);
    const u32 page_count = be32(raw + sec + kSecPageCount);
    if (!in_header(h, sec + kSecPages, page_count * kPageDescriptorSize))
        return fail(error, "the page descriptors are outside the header");
    for (u32 i = 0; i < page_count; ++i) {
        const u8 *d = raw + sec + kSecPages + i * kPageDescriptorSize;
        XexPageDescriptor desc;
        const u32 value = be32(d);
        desc.info = value & 0xF;
        desc.page_count = value >> 4;
        std::memcpy(desc.digest, d + 4, 20);
        h.pages.push_back(desc);
    }

    // The optional headers.
    u32 v;
    h.base_address = h.load_address;
    if (h.find(kXexImageBaseAddress, &v))
        h.base_address = be32(raw + v);
    if (h.find(kXexEntryPoint, &v))
        h.entry_point = v;
    if (h.find(kXexDefaultStackSize, &v))
        h.stack_size = v;
    if (h.find(kXexDefaultHeapSize, &v))
        h.default_heap_size = be32(raw + v);
    if (h.find(kXexSystemFlags, &v))
        h.system_flags = v;
    if (h.find(kXexTlsInfo, &v)) {
        if (!in_header(h, v, 16))
            return fail(error, "the TLS info is outside the header");
        h.has_tls = true;
        h.tls.slot_count = be32(raw + v);
        h.tls.raw_data_address = be32(raw + v + 4);
        h.tls.data_size = be32(raw + v + 8);
        h.tls.raw_data_size = be32(raw + v + 12);
    }
    if (h.find(kXexExecutionInfo, &v)) {
        if (!in_header(h, v, 0x18))
            return fail(error, "the execution info is outside the header");
        h.has_execution_info = true;
        h.execution.media_id = be32(raw + v);
        h.execution.version = be32(raw + v + 4);
        h.execution.base_version = be32(raw + v + 8);
        h.execution.title_id = be32(raw + v + 12);
        h.execution.platform = raw[v + 16];
        h.execution.executable_table = raw[v + 17];
        h.execution.disc_number = raw[v + 18];
        h.execution.disc_count = raw[v + 19];
        h.execution.savegame_id = be32(raw + v + 20);
    }
    if (h.find(kXexResourceInfo, &v)) {
        if (!in_header(h, v, 4))
            return fail(error, "the resource info is outside the header");
        const u32 rsize = be32(raw + v);
        if (rsize < 4 || !in_header(h, v, rsize))
            return fail(error, "the resource info is outside the header");
        for (u32 i = 0; i < (rsize - 4) / 16; ++i) {
            const u8 *r = raw + v + 4 + i * 16;
            XexResource res;
            u32 n = 0;
            while (n < 8 && r[n])
                ++n;
            res.name.assign(reinterpret_cast<const char *>(r), n);
            res.address = be32(r + 8);
            res.size = be32(r + 12);
            h.resources.push_back(res);
        }
    }
    if (h.find(kXexImportLibraries, &v) && !parse_imports(&h, v, error))
        return false;

    if (!h.find(kXexFileFormatInfo, &v))
        return fail(error, "the file format info is missing");
    if (!in_header(h, v, 8))
        return fail(error, "the file format info is outside the header");
    const u32 info_size = be32(raw + v);
    if (info_size < 8 || !in_header(h, v, info_size))
        return fail(error, "the file format info is outside the header");
    h.encryption = be16(raw + v + 4);
    h.compression = be16(raw + v + 6);
    if (h.compression == 2) {
        if (info_size < 8 + 4 + 24)
            return fail(error, "the compression info is too short");
        h.window_size = be32(raw + v + 8);
        h.first_block_size = be32(raw + v + 12);
        std::memcpy(h.first_block_hash, raw + v + 16, 20);
    } else if (h.compression == 1) {
        for (u32 i = 0; i < (info_size - 8) / 8; ++i)
            h.basic_blocks.push_back({be32(raw + v + 8 + i * 8), be32(raw + v + 12 + i * 8)});
    }
    return true;
}

bool read_image(const XexHeader &header, const u8 *file, std::size_t size, u32 page_size, std::vector<u8> *image,
                std::string *error)
{
    if (size < header.header_size)
        return fail(error, "the file is shorter than its header");
    std::string retail_error;
    if (read_with_key(header, file, size, page_size, kRetailKey, image, &retail_error))
        return true;
    std::string devkit_error;
    if (read_with_key(header, file, size, page_size, kDevkitKey, image, &devkit_error))
        return true;
    image->clear();
    return fail(error, "retail key: " + retail_error + "; devkit key: " + devkit_error);
}

bool verify_pages(const XexHeader &header, const u8 *image, std::size_t size, u32 page_size, std::string *error)
{
    // The chain: the security info's digest at 0x114 covers run 0 and descriptor 0; the digest in descriptor i
    // covers run i + 1 and descriptor i + 1. The last descriptor's digest is zero.
    const u8 *raw = header.raw.data();
    const u32 first = header.security_offset + kSecPages;
    const u8 *expected = raw + header.security_offset + kSecImageDigest;
    std::size_t at = 0;
    for (std::size_t i = 0; i < header.pages.size(); ++i) {
        const XexPageDescriptor &d = header.pages[i];
        const std::size_t bytes = std::size_t(d.page_count) * page_size;
        if (bytes > size - at)
            return fail(error, "the page descriptors cover more than the image");
        Sha1 sha;
        sha.update(image + at, bytes);
        sha.update(raw + first + i * kPageDescriptorSize, kPageDescriptorSize);
        u8 digest[20];
        sha.finish(digest);
        if (std::memcmp(digest, expected, 20) != 0)
            return fail(error, "the hash of page run " + std::to_string(i) + " at image offset " +
                                   hex(static_cast<u32>(at)) + " does not match");
        expected = d.digest;
        at += bytes;
    }
    if (at != size)
        return fail(error, "the page descriptors cover less than the image");
    return true;
}

}  // namespace bf::loader

// The player's executable (task T-0099): the XEX2 header and the image inside it. parse_xex reads the header as
// ReXGlue's XexModule reads it; read_image decrypts and decompresses the image as its ReadImage does;
// verify_pages checks the image against the SHA1 hashes the header carries. Nothing here touches guest memory:
// load.h maps the image. docs/loader.md has the format and what was checked.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bf::loader {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;

// Keys of the optional headers that the loader reads.
enum XexKey : u32 {
    kXexResourceInfo = 0x000002FF,
    kXexFileFormatInfo = 0x000003FF,
    kXexEntryPoint = 0x00010100,
    kXexImageBaseAddress = 0x00010201,
    kXexImportLibraries = 0x000103FF,
    kXexTlsInfo = 0x00020104,
    kXexDefaultStackSize = 0x00020200,
    kXexDefaultHeapSize = 0x00020401,
    kXexSystemFlags = 0x00030000,
    kXexExecutionInfo = 0x00040006,
};

enum XexSection : u32 { kSectionCode = 1, kSectionData = 2, kSectionReadOnlyData = 3 };

constexpr u32 kXexModuleTitle = 0x00000001;
constexpr u32 kXexModuleDll = 0x00000008;

struct XexPageDescriptor {
    u32 info = 0;        // XexSection
    u32 page_count = 0;  // in pages of the heap that holds the image
    u8 digest[20] = {};
};

struct XexImportLibrary {
    std::string name;   // as the string table has it, for example "xboxkrnl.exe"
    u32 id = 0;
    u32 version = 0;
    u32 version_min = 0;
    std::vector<u32> records;  // guest addresses of the import records, 0 entries left out
};

struct XexResource {
    std::string name;  // up to 8 characters
    u32 address = 0;
    u32 size = 0;
};

struct XexTlsInfo {
    u32 slot_count = 0;
    u32 raw_data_address = 0;
    u32 data_size = 0;
    u32 raw_data_size = 0;
};

struct XexExecutionInfo {
    u32 media_id = 0;
    u32 version = 0;
    u32 base_version = 0;
    u32 title_id = 0;
    u8 platform = 0;
    u8 executable_table = 0;
    u8 disc_number = 0;
    u8 disc_count = 0;
    u32 savegame_id = 0;
};

struct XexHeader {
    std::vector<u8> raw;  // the whole header, header_size bytes, as the file has it

    u32 module_flags = 0;
    u32 header_size = 0;  // where the image data starts in the file
    u32 security_offset = 0;

    // The security info.
    u32 image_size = 0;
    u32 image_flags = 0;
    u32 load_address = 0;
    u32 export_table = 0;
    u32 region = 0;
    u32 allowed_media_types = 0;
    u8 aes_key[16] = {};
    std::vector<XexPageDescriptor> pages;

    // The optional headers that matter for the load and the start.
    u32 base_address = 0;  // the image base header, else the security info's load address
    u32 entry_point = 0;
    u32 stack_size = 0;    // 0 when the header has none
    u32 default_heap_size = 0;
    u32 system_flags = 0;
    bool has_tls = false;
    XexTlsInfo tls;
    bool has_execution_info = false;
    XexExecutionInfo execution;
    std::vector<XexResource> resources;
    std::vector<XexImportLibrary> imports;

    // The file format info.
    u16 encryption = 0;   // 0 none, 1 normal
    u16 compression = 0;  // 0 none, 1 basic, 2 normal (LZX), 3 delta
    u32 window_size = 0;  // normal compression
    u32 first_block_size = 0;
    u8 first_block_hash[20] = {};
    struct BasicBlock {
        u32 data_size;
        u32 zero_size;
    };
    std::vector<BasicBlock> basic_blocks;

    // An optional header by key: its value (key & 0xFF of 0), the offset of its value field in raw (1), or the
    // offset of the data it points to (anything else), as ReXGlue's GetOptHeader. false when absent.
    bool find(u32 key, u32 *out) const;
};

// Reads the header. Only XEX2 is supported (the format of every retail title). false with a reason.
bool parse_xex(const u8 *file, std::size_t size, XexHeader *out, std::string *error);

// The image, decrypted and decompressed, with as many bytes as ReXGlue maps for it: image_size for normal
// compression, the data after the header without compression, and the pages of the descriptors for basic
// compression. page_size is the page size of the heap at the base address. The retail key is tried first, then
// the devkit key, as ReXGlue does; an image must start with "MZ". A patch (delta) is refused. false with a reason.
bool read_image(const XexHeader &header, const u8 *file, std::size_t size, u32 page_size, std::vector<u8> *image,
                std::string *error);

// Checks every run of pages against the hash chain of the security info, which the title's signature covers:
// the digest at 0x114 of the security info is the SHA1 of run 0 followed by descriptor 0, and the digest in
// descriptor i is the SHA1 of run i + 1 followed by descriptor i + 1. The runs must cover the whole image.
// page_size is the page size of the heap of the image. ReXGlue does not make this check.
bool verify_pages(const XexHeader &header, const u8 *image, std::size_t size, u32 page_size, std::string *error);

}  // namespace bf::loader

// Maps the player's executable into the guest space of T-0060 (task T-0099), with the steps of ReXGlue's
// XexModule::Load, XexModule::LoadContinue and UserModule::LoadXexContinue: the heap of the base address is
// cleared, the image is placed at its base, the kernel's variable imports are written, the pages get the
// protection of their section, and the header and the loader data entry are put in the system heap. Starting
// the title (the process block, TLS, the main thread) is not here. docs/loader.md has the order and the
// differences from ReXGlue.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <bf/loader/xex.h>

namespace bf::platform::memory {
class MappedGuestSpace;
}

namespace bf::loader {

// The kernel's variable exports, as the platform makes them. ReXGlue's kernel makes eleven that this title
// imports (docs/loader.md lists them).
class VariableExports {
public:
    virtual ~VariableExports() = default;
    // The guest address of the variable `ordinal` of `library` ("xboxkrnl.exe", "xam.xex"). false when the
    // platform does not have it.
    virtual bool find(std::string_view library, u16 ordinal, u32 *guest_address) = 0;
};

struct ImportRecord {
    std::string library;  // the library's base name, as ReXGlue names it
    u16 ordinal = 0;
    u32 address = 0;      // where the record lies in the image
    bool thunk = false;   // a record of type 1: the code that calls the function
    bool variable = false;  // a record of type 0 with no thunk of the same ordinal: a variable slot
    bool bound = false;   // a variable slot that got its address
};

struct LoadOptions {
    // The kernel handle of the module object, written in the loader data entry's checksum field as ReXGlue
    // does. 0 when the caller has no object table yet.
    u32 module_handle = 0;
    // A variable the platform does not have gets ReXGlue's marker 0xD000BEEF | (ordinal & 0xFFF) << 16 and the
    // load goes on. Off: such a variable fails the load.
    bool allow_unbound_variables = false;
    // Check the image against the hash chain of its signed header (verify_pages). ReXGlue does not check it, so
    // an image changed after signing loads there and fails here. Off: ReXGlue's behaviour.
    bool verify_pages = true;
};

struct LoadedModule {
    XexHeader header;
    u32 base_address = 0;
    u32 image_size = 0;
    u32 entry_point = 0;
    u32 stack_size = 0;    // the header's value, 0 when it has none
    u32 low_code = 0;      // the first and the end address of the code sections
    u32 high_code = 0;
    u32 ldr_entry = 0;     // the loader data entry (X_LDR_DATA_TABLE_ENTRY, 0x64 bytes): the module handle
    u32 guest_header = 0;  // the copy of the header
    std::vector<ImportRecord> imports;
    std::vector<std::string> unbound;  // one line for each variable the platform did not have
};

constexpr u32 kLdrEntrySize = 0x64;

// What a load reads out of the file before it changes anything in the guest's memory.
struct ReadModule {
    XexHeader header;
    std::vector<u8> image;  // decrypted and unpacked
};

// The first half of a load, most of its work, for any thread beside the rest of a start. It asks `space` for the size of a
// page alone.
bool read_module(bf::platform::memory::MappedGuestSpace &space, const u8 *file, std::size_t size,
                 const LoadOptions &options, ReadModule *out, std::string *error);
// The second half. false with a reason; the guest space may then hold part of the image.
bool load_module(bf::platform::memory::MappedGuestSpace &space, ReadModule &&read, VariableExports *variables,
                 const LoadOptions &options, LoadedModule *out, std::string *error);
// Both.
bool load_module(bf::platform::memory::MappedGuestSpace &space, const u8 *file, std::size_t size,
                 VariableExports *variables, const LoadOptions &options, LoadedModule *out, std::string *error);

}  // namespace bf::loader

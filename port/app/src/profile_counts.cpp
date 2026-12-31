// The program that counts, for the players' build (docs/r2d/speed.md). A build with BF_PROFILE=make has the compiler's
// counters in every function. This writes them to BF_PROFILE_OUT, a file name with %p for the number of the process,
// every ten seconds: however the program ends, the counts of the match are there. Any other build has nothing of it.
//
// On Windows the compiler's own library writes them. Each time they are added to the file and then begin at 0 again, because
// llvm-profdata adds up all that a file holds. On Linux that library is a package of its own that a PC with clang need not
// have, so the same file is written here, whole each time, by the compiler's own description of it (InstrProfData.inc).
#ifdef BF_PROFILE_COUNTS
#define _CRT_SECURE_NO_WARNINGS // getenv
#include <chrono>
#include <cstdlib>
#include <thread>

#ifdef _WIN32

extern "C" void __llvm_profile_set_filename(const char *name);
extern "C" int __llvm_profile_write_file(void);
extern "C" void __llvm_profile_reset_counters(void);

namespace
{

void begin(const char *out)
{
    __llvm_profile_set_filename(out);
}

void write()
{
    if (!__llvm_profile_write_file())
        __llvm_profile_reset_counters();
}

} // namespace

#else

#include <cstdint>
#include <cstdio>
#include <profile/InstrProfData.inc>
#include <string>
#include <unistd.h>

namespace
{

enum ValueKind
{
#define VALUE_PROF_KIND(Enumerator, Value, Descr) Enumerator = Value,
#include <profile/InstrProfData.inc>
};

using IntPtrT = void *;

struct Data
{
#define INSTR_PROF_DATA(Type, LLVMType, Name, Initializer) Type Name;
#include <profile/InstrProfData.inc>
};

} // namespace

// The linker names the ends of a section whose name is a word. The compiler says what kind of counts these are.
extern "C" const Data __start___llvm_prf_data[], __stop___llvm_prf_data[];
extern "C" const char __start___llvm_prf_cnts[], __stop___llvm_prf_cnts[];
extern "C" const char __start___llvm_prf_names[], __stop___llvm_prf_names[];
extern "C" const std::uint64_t __llvm_profile_raw_version __attribute__((weak));

namespace
{

std::string g_out;

void begin(const char *out)
{
    g_out = out;
    if (const auto at = g_out.find("%p"); at != std::string::npos)
        g_out.replace(at, 2, std::to_string(getpid()));
}

void write()
{
    const char *const data = reinterpret_cast<const char *>(__start___llvm_prf_data);
    const std::size_t data_size = reinterpret_cast<const char *>(__stop___llvm_prf_data) - data;
    const std::size_t counts_size = __stop___llvm_prf_cnts - __start___llvm_prf_cnts;
    const std::size_t names_size = __stop___llvm_prf_names - __start___llvm_prf_names;
    struct Header
    {
#define INSTR_PROF_RAW_HEADER(Type, Name, Initializer) Type Name;
#include <profile/InstrProfData.inc>
    } header{};
    header.Magic = INSTR_PROF_RAW_MAGIC_64;
    header.Version = __llvm_profile_raw_version;
    header.NumData = data_size / sizeof(Data);
    header.NumCounters = counts_size / sizeof(std::uint64_t);
    header.NamesSize = names_size;
    header.CountersDelta = reinterpret_cast<std::uintptr_t>(__start___llvm_prf_cnts) - reinterpret_cast<std::uintptr_t>(data);
    header.BitmapDelta = 0;
    header.NamesDelta = reinterpret_cast<std::uintptr_t>(__start___llvm_prf_names);
    header.ValueKindLast = IPVK_Last;

    const std::string part = g_out + ".part";
    std::FILE *const file = std::fopen(part.c_str(), "wb");
    if (!file)
        return;
    const char zeros[8] = {};
    std::fwrite(&header, sizeof(header), 1, file);
    std::fwrite(data, 1, data_size, file);
    std::fwrite(__start___llvm_prf_cnts, 1, counts_size, file);
    std::fwrite(__start___llvm_prf_names, 1, names_size, file);
    std::fwrite(zeros, 1, (8 - names_size % 8) % 8, file);
    const bool good = !std::ferror(file);
    if (std::fclose(file) == 0 && good)
        std::rename(part.c_str(), g_out.c_str());
}

} // namespace

#endif

namespace
{

const bool g_started = []
{
    const char *const out = std::getenv("BF_PROFILE_OUT");
    if (!out || !*out)
        return false;
    begin(out);
    std::thread(
        []
        {
            for (;;)
            {
                std::this_thread::sleep_for(std::chrono::seconds(10));
                write();
            }
        })
        .detach();
    return true;
}();

} // namespace
#endif

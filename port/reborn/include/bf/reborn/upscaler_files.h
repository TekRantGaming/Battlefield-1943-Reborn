// The upscalers' libraries beside the program, as they lie there now, for the menu (docs/r2d/temporal.md).
//
// Their makers are asked once which of them run on this card, and Reborn keeps the answer. It counts for the files that
// were asked: an update that brings another library, or one that is gone, needs another question. So this goes beside the
// answer, "amd 36135696 xess 77795704" with the sizes. On Linux AMD's is in the program and there are no others. The last word
// is the number of our own rule of who is asked: 2 since 30 December 2026, when a card in the processor was asked for the first time.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <string>
#if defined(_WIN32)
#include <windows.h>
#endif

namespace bf::reborn
{

inline std::string upscaler_files()
{
#if defined(_WIN32)
    wchar_t program[2048];
    const DWORD length = GetModuleFileNameW(nullptr, program, DWORD(std::size(program)));
    if (!length || length >= std::size(program))
        return "unknown";
    static constexpr struct
    {
        const char *name;
        const wchar_t *file;
    } kFiles[] = {{"amd", L"amd_fidelityfx_upscaler_vk.dll"}, {"xess", L"libxess.dll"}, {"dlss", L"nvngx_dlss.dll"}};
    std::string found = "with";
    for (const auto &library : kFiles)
    {
        std::error_code error;
        const auto size = std::filesystem::file_size(std::filesystem::path(program).replace_filename(library.file), error);
        if (!error)
            found += std::string(" ") + library.name + " " + std::to_string(size);
    }
    return found + " rule 2";
#else
    return "built in rule 2";
#endif
}

// The kept answer (",fsr,xess,dlss,") without what is not there any more.
inline std::string upscalers_with_files(std::string answer, const std::string &files)
{
#if defined(_WIN32)
    static constexpr struct
    {
        const char *upscaler, *file;
    } kNeeds[] = {{"fsr4,", " amd "}, {"fsr,", " amd "}, {"xess,", " xess "}, {"dlss,", " dlss "}};
    for (const auto &need : kNeeds)
        if (const std::size_t at = answer.find(std::string(",") + need.upscaler);
            at != std::string::npos && files.find(need.file) == std::string::npos)
            answer.erase(at + 1, std::string(need.upscaler).size());
    if (answer == ",")
        answer = ",none,";
#endif
    (void)files;
    return answer;
}

// NVIDIA DLSS is offered only where it makes the game faster than its picture at full size does. On an RTX 4070 Ti that is
// 4K, with 142 frames a second against 118, and not 2560 x 1440, with 232 against 236. This is the one place with the limit.
inline constexpr std::uint64_t kDlssFromPixels = 8'000'000; // 3840 x 2160 has 8.3 million
inline bool dlss_pays(int width, int height)
{
    return width > 0 && height > 0 && std::uint64_t(width) * std::uint64_t(height) >= kDlssFromPixels;
}

// AMD FSR 3.1 at Performance takes the place of AMD FSR 1 at Quality by itself where it is the better picture for the same
// time. On an RTX 4070 Ti at Ultra that is 4K, with 179, 146 and 107 frames a second by day, by night and in a storm at
// night against 165, 139 and 105. It keeps 600 MB more there. A picture of 2560 x 1440 would be drawn with 720 lines and
// goes soft where it moves, so there it stays the player's choice.
inline constexpr std::uint64_t kFsrFromPixels = 8'000'000;
inline constexpr std::uint64_t kFsrFromMemory = 7'500'000'000; // a card of 8 GB
inline bool fsr_pays(int width, int height, std::uint64_t memory)
{
    return width > 0 && height > 0 && std::uint64_t(width) * std::uint64_t(height) >= kFsrFromPixels && memory >= kFsrFromMemory;
}

// From the drawing thread to the menu's.
struct UpscalerBack
{
    std::mutex mutex;
    bool waits = false; // the upscaler chosen last does not run here: the two rows go back to these (off, fsr, ...)
    std::string upscaler, mode;
    std::atomic<bool> next_start{false}; // the card refused a device for all of them: a change waits for the next start
    std::atomic<bool> ran{false};        // one ran well since the start
    std::atomic<bool> changing{false};   // what the rows ask for is on its way, and another one still runs
};
inline UpscalerBack &upscaler_back()
{
    static UpscalerBack back;
    return back;
}

} // namespace bf::reborn

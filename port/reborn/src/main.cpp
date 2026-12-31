// The program's entry: the command line to Reborn 0.4.8.7's app (task T-0243).
#if defined(BF_REBORN_LAYER)

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#endif

#include <bf/reborn/read_ahead.h>
#include <bf/reborn/title_app.h>

#include <cstdlib>
#if defined(__GLIBC__) // <cstdlib> says so
#include <malloc.h>
#endif
#include <string>
#include <string_view>
#include <vector>

namespace
{

// Reborn 0.4.8.7's main (Bf1943Main, given by REX_TITLE_APP_MAIN) reads the command line into the settings itself
// and drives the app (bf/reborn/title_app.h). It gets the words after the program's name.
// A server on Linux keeps to two heaps. glibc makes one for each thread that wants memory, up to 8 for each thread of the
// processor, and gives the gaps in none of them back. Each load of a map leaves such gaps. On a processor of 16 threads our
// server had 2,361 MB after 95 changes of the map, of which 60 were in use, and 404 with two heaps, with the same ticks (26
// December 2026, docs/r2d/layer.md). MALLOC_ARENA_MAX in the environment goes before it, and BF_GIVE_BACK=0 turns it off.
void keep_few_heaps([[maybe_unused]] int argc, [[maybe_unused]] char **argv)
{
#if defined(__GLIBC__)
    const char *const give_back = std::getenv("BF_GIVE_BACK");
    if (std::getenv("MALLOC_ARENA_MAX") || (give_back && give_back[0] == '0'))
        return;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view word = argv[i];
        if (word == "--server" || word == "--server=true")
            mallopt(M_ARENA_MAX, 2);
    }
#endif
}

int run(int argc, char **argv)
{
    keep_few_heaps(argc, argv); // before anything starts a thread
    bf::reborn::read_program_ahead();
#if defined(_WIN32)
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) // the shell's dialogs
        return EXIT_FAILURE;
#endif
    std::vector<std::string> words;
    for (int i = 1; i < argc; ++i)
        words.emplace_back(argv[i]);
    const int result = rex::app::RunTitleAppMain(rex::CLIArgList(std::move(words)));
#if defined(_WIN32)
    CoUninitialize();
#endif
    return result;
}

} // namespace

#if defined(_WIN32)

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int)
{
    int count = 0;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &count);
    std::vector<std::string> words(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i)
    {
        const int size = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
        if (size <= 1)
            continue;
        words[i].resize(static_cast<std::size_t>(size));
        WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, words[i].data(), size, nullptr, nullptr);
        words[i].resize(static_cast<std::size_t>(size - 1));
    }
    LocalFree(wide);
    std::vector<char *> pointers;
    for (std::string &word : words)
        pointers.push_back(word.data());
    return run(count, pointers.data());
}

#else

int main(int argc, char **argv)
{
    return run(argc, argv);
}

#endif

#endif

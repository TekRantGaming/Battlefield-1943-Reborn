// What Vulkan's loader has to do with the layers of other programs: overlays and recorders, in the way that
// bf/reborn/start_guard.h decides.
//
// The loader puts every layer that says so in the registry (on Linux: in a folder of the system or the player) into
// every program that uses Vulkan. Since version 1.3.234, October 2022, it leaves out those that a program names in
// VK_LOADER_LAYERS_DISABLE in its environment, and it reads that again for each instance. With an older one nothing
// changes. The loader comes with the driver of the graphics card.
//
// The layers of the card's own driver stay: on a laptop with two chips they follow the player's choice of the chip.
//
// The repository's compile check sees this file without BF_REBORN_LAYER, as an empty unit.
#if defined(BF_REBORN_LAYER)

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <format>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>
#include <vector>

#include <vulkan/vulkan_core.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <bf/reborn/start_guard.h>
#include <bf/reborn/start_parts.h>

#include "../src/bind_render.h"

namespace
{

namespace render = bf::app::render;
using Guard = bf::reborn::StartGuard;

constexpr const char *kLeaveOut = "VK_LOADER_LAYERS_DISABLE";
constexpr const char *kOurs = "BF_LAYERS_LEFT_OUT"; // the same once more: it was not the player who said so
constexpr const char *kAll = "~implicit~";          // the loader's word for all that it puts into every program

Guard *g_guard = nullptr; // it lives until the process ends

std::string told(const char *variable)
{
#if defined(_WIN32)
    std::string text(32768, '\0');
    text.resize(std::min<std::size_t>(GetEnvironmentVariableA(variable, text.data(), DWORD(text.size())), text.size()));
    return text;
#else
    const char *const text = std::getenv(variable);
    return text ? text : "";
#endif
}

void tell(const char *variable, const std::string &text)
{
#if defined(_WIN32)
    SetEnvironmentVariableA(variable, text.empty() ? nullptr : text.c_str());
#else
    text.empty() ? unsetenv(variable) : setenv(variable, text.c_str(), 1);
#endif
}

void leave_out(const std::vector<std::string> &layers)
{
    std::string names;
    for (const std::string &layer : layers)
        names += (names.empty() ? "" : ",") + layer;
    if (layers.size() > 16) // it takes no more names
        names = kAll;
    tell(kLeaveOut, names);
    tell(kOurs, names);
}

// The small file by which the loader finds a layer.
struct Manifest
{
    std::filesystem::path file;
    std::string text;
};

std::vector<Manifest> manifests()
{
    std::vector<std::filesystem::path> files;
#if defined(_WIN32)
    for (const HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER})
    {
        HKEY key = nullptr;
        if (RegOpenKeyExW(root, L"SOFTWARE\\Khronos\\Vulkan\\ImplicitLayers", 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY,
                          &key) != ERROR_SUCCESS)
            continue;
        std::wstring name(32768, L'\0');
        for (DWORD i = 0, letters = DWORD(name.size());
             RegEnumValueW(key, i, name.data(), &letters, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
             ++i, letters = DWORD(name.size()))
            files.emplace_back(name.substr(0, letters));
        RegCloseKey(key);
    }
#else
    std::vector<std::filesystem::path> folders = {"/etc", "/usr/local/share", "/usr/share"};
    if (const char *const home = std::getenv("HOME"))
        folders.push_back(std::filesystem::path(home) / ".local" / "share");
    for (const std::filesystem::path &folder : folders)
    {
        std::error_code error;
        for (std::filesystem::directory_iterator at(folder / "vulkan" / "implicit_layer.d", error), end;
             !error && at != end; at.increment(error))
            files.push_back(at->path());
    }
#endif
    std::vector<Manifest> found;
    for (const std::filesystem::path &file : files)
    {
        std::ifstream in(file, std::ios::binary);
        found.push_back({file, std::string(std::istreambuf_iterator<char>(in), {})});
    }
    return found;
}

// The next words in quotes, from `at` on.
std::string quoted(std::string_view text, std::size_t &at)
{
    const std::size_t begin = std::min(text.find('"', at), text.size());
    const std::size_t end = std::min(text.find('"', begin + 1), text.size());
    at = std::min(end + 1, text.size());
    return begin < end ? std::string(text.substr(begin + 1, end - begin - 1)) : std::string();
}

// Steam's layers and some others do nothing until their program has set a variable for the game that it starts.
bool active(std::string_view manifest)
{
    std::size_t at = manifest.find("\"enable_environment\"");
    if (at == manifest.npos)
        return true;
    at += 20;
    const std::string name = quoted(manifest, at), wanted = quoted(manifest, at);
    const char *const now = std::getenv(name.c_str());
    return now && wanted == now;
}

// When the layer's program was installed or updated.
std::string stamp(const Manifest &manifest)
{
    std::filesystem::path library = manifest.file;
    if (std::size_t at = manifest.text.find("\"library_path\""); at != std::string::npos)
    {
        at += 14;
        const std::string name = quoted(manifest.text, at);
        try
        {
            library = manifest.file.parent_path() / std::u8string(name.begin(), name.end());
        }
        catch (const std::exception &) // no UTF-8
        {
        }
    }
    std::error_code error;
    const auto written = std::filesystem::last_write_time(library, error);
    return error ? std::string("?") : std::format("{}", written.time_since_epoch().count());
}

std::vector<VkLayerProperties> list(PFN_vkEnumerateInstanceLayerProperties ask)
{
    std::uint32_t count = 0;
    ask(&count, nullptr);
    std::vector<VkLayerProperties> layers(count);
    if (count)
        ask(&count, layers.data());
    layers.resize(count);
    return layers;
}

// The layers that the loader can leave out: what is missing from its list when it leaves out all of them. None when the
// player says already which ones.
Guard::Installed installed()
{
    if (!told(kLeaveOut).empty())
        return {};
#if defined(_WIN32)
    const HMODULE loader = LoadLibraryA("vulkan-1.dll");
    const auto find = loader ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(
                                   reinterpret_cast<void *>(GetProcAddress(loader, "vkGetInstanceProcAddr")))
                             : nullptr;
#else
    void *const loader = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    const auto find =
        loader ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(loader, "vkGetInstanceProcAddr")) : nullptr;
#endif
    const auto ask = find ? reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(
                                find(nullptr, "vkEnumerateInstanceLayerProperties"))
                          : nullptr;
    Guard::Installed found;
    if (ask)
    {
        const std::vector<Manifest> files = manifests();
        const std::vector<VkLayerProperties> all = list(ask);
        tell(kLeaveOut, kAll);
        const std::vector<VkLayerProperties> rest = list(ask);
        tell(kLeaveOut, "");
        for (const VkLayerProperties &layer : all)
        {
            const std::string name = layer.layerName;
            if (std::ranges::any_of(rest, [&](const VkLayerProperties &one) { return name == one.layerName; }))
                continue;
            const auto file = std::ranges::find_if(
                files, [&](const Manifest &one) { return one.text.find('"' + name + '"') != std::string::npos; });
            const bool known = file != files.end();
            const std::string version =
                std::format("{}/{}", layer.implementationVersion, known ? stamp(*file) : std::string("?"));
            if (bf::reborn::overlay_name(name).empty())
                found.driver += name + '/' + version + ' ';
            else
                found.layers.push_back({name, version, !known || active(file->text)});
        }
    }
    // The loader stays loaded: the renderer asks for it next.
    return found;
}

// Another file, another version: an update of ours may get along with a layer that the last one did not.
std::string this_program()
{
    std::error_code error;
#if defined(_WIN32)
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), DWORD(path.size())));
#else
    const std::filesystem::path path = std::filesystem::read_symlink("/proc/self/exe", error);
#endif
    const auto written = std::filesystem::last_write_time(path, error);
    return error ? std::string() : std::format("{}", written.time_since_epoch().count());
}

using Of = render::FirstPictures::Of;

Guard::Part part(Of of)
{
    return of == Of::kPages ? Guard::Part::pages : Guard::Part::game;
}

void start(const std::filesystem::path &cache_root, const std::filesystem::path &player_root)
{
    // BF_LAYERS=1: every start with them, as in the original.
    if (!told(kOurs).empty() && told(kOurs) == told(kLeaveOut))
        leave_out({}); // the game has started itself again, after an update
    if (g_guard || cache_root.empty() || told("BF_LAYERS") == "1")
        return;
    g_guard = new Guard(cache_root / "pictures.txt", player_root / "crashes", this_program(), {installed, leave_out});
    bf::reborn::set_start_guard(g_guard); // Reborn's menu tells the player
}

void begin(Of of)
{
    if (g_guard)
        g_guard->begins(part(of));
}

void shown(Of of)
{
    if (g_guard)
        g_guard->picture(part(of));
    if (of == render::FirstPictures::kGame)
        bf::reborn::start_through();
}

void end(Of of)
{
    if (g_guard)
        g_guard->ends(part(of));
}

bool refused(Of of)
{
    return g_guard && g_guard->refused(part(of));
}

struct Install
{
    Install()
    {
        render::reborn_render().pictures = {start, begin, shown, end, refused};
    }
};
const Install g_install;

} // namespace

#endif // BF_REBORN_LAYER

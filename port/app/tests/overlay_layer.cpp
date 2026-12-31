// A layer as an overlay or a recorder puts it between a game and the graphics card's driver, for a test of
// bf/reborn/start_guard.h. overlay_layer.py beside it builds it and says how a run gets it. No other program is
// touched: the loader finds it by VK_ADD_IMPLICIT_LAYER_PATH in the environment of that one run, not in the registry.
//
// BF_OVERLAY says what it does: `pass` hands everything on; `crash=<n>` ends the program at the n-th picture;
// `hang=<n>` never gives that picture back; `device` and `instance` refuse to make one. BF_OVERLAY_LOG is the file for
// its words.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS // std::getenv, std::fopen
#endif
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define BF_EXPORT extern "C" __declspec(dllexport)
#else
#include <unistd.h>
#define BF_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace
{

PFN_vkGetInstanceProcAddr g_instance_next = nullptr;
PFN_vkGetDeviceProcAddr g_device_next = nullptr;
PFN_vkQueuePresentKHR g_present = nullptr;
std::atomic<int> g_pictures{0};

void say(const char *what, int number = 0)
{
    const char *const path = std::getenv("BF_OVERLAY_LOG");
    std::FILE *const file = path ? std::fopen(path, "a") : nullptr;
    if (!file)
        return;
#if defined(_WIN32)
    const unsigned long process = GetCurrentProcessId();
#else
    const unsigned long process = static_cast<unsigned long>(getpid());
#endif
    std::fprintf(file, "%lu %s %d\n", process, what, number);
    std::fclose(file);
}

const char *wanted()
{
    const char *const what = std::getenv("BF_OVERLAY");
    return what ? what : "pass";
}

// The number behind `name=`, or 0.
int number_of(const char *name)
{
    const std::size_t length = std::strlen(name);
    return std::strncmp(wanted(), name, length) == 0 && wanted()[length] == '=' ? std::atoi(wanted() + length + 1) : 0;
}

template <class Info>
Info *link_of(const void *next, VkStructureType type)
{
    for (auto *at = static_cast<const VkBaseInStructure *>(next); at; at = at->pNext)
        if (auto *const info = reinterpret_cast<Info *>(const_cast<VkBaseInStructure *>(at));
            at->sType == type && info->function == VK_LAYER_LINK_INFO)
            return info;
    return nullptr;
}

VKAPI_ATTR VkResult VKAPI_CALL create_instance(const VkInstanceCreateInfo *info, const VkAllocationCallbacks *memory,
                                               VkInstance *out)
{
    auto *const link = link_of<VkLayerInstanceCreateInfo>(info->pNext, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO);
    if (!link || std::strcmp(wanted(), "instance") == 0)
    {
        say("refuses an instance");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    g_instance_next = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    say("instance");
    return reinterpret_cast<PFN_vkCreateInstance>(g_instance_next(nullptr, "vkCreateInstance"))(info, memory, out);
}

VKAPI_ATTR VkResult VKAPI_CALL create_device(VkPhysicalDevice card, const VkDeviceCreateInfo *info,
                                             const VkAllocationCallbacks *memory, VkDevice *out)
{
    auto *const link = link_of<VkLayerDeviceCreateInfo>(info->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
    if (!link || std::strcmp(wanted(), "device") == 0)
    {
        say("refuses a device");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const PFN_vkGetInstanceProcAddr instance_next = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    g_device_next = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const VkResult made =
        reinterpret_cast<PFN_vkCreateDevice>(instance_next(nullptr, "vkCreateDevice"))(card, info, memory, out);
    if (made == VK_SUCCESS)
        g_present = reinterpret_cast<PFN_vkQueuePresentKHR>(g_device_next(*out, "vkQueuePresentKHR"));
    g_pictures = 0;
    say("device");
    return made;
}

VKAPI_ATTR VkResult VKAPI_CALL present(VkQueue queue, const VkPresentInfoKHR *info)
{
    const int number = ++g_pictures;
    if (number == 1 || number % 1000 == 0)
        say("picture", number);
    if (number == number_of("crash"))
    {
        say("crash", number);
#if defined(_WIN32)
        SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS); // Windows makes no report of its own of a test
#endif
        *static_cast<volatile int *>(nullptr) = 1;
    }
    if (number == number_of("hang"))
    {
        say("hang", number);
        for (;;)
#if defined(_WIN32)
            Sleep(1000);
#else
            sleep(1);
#endif
    }
    return g_present(queue, info);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL of_device(VkDevice device, const char *name);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL of_instance(VkInstance instance, const char *name);

PFN_vkVoidFunction ours(const char *name)
{
    const struct
    {
        const char *name;
        PFN_vkVoidFunction function;
    } own[] = {{"vkCreateInstance", reinterpret_cast<PFN_vkVoidFunction>(create_instance)},
               {"vkCreateDevice", reinterpret_cast<PFN_vkVoidFunction>(create_device)},
               {"vkQueuePresentKHR", reinterpret_cast<PFN_vkVoidFunction>(present)},
               {"vkGetDeviceProcAddr", reinterpret_cast<PFN_vkVoidFunction>(of_device)},
               {"vkGetInstanceProcAddr", reinterpret_cast<PFN_vkVoidFunction>(of_instance)}};
    for (const auto &entry : own)
        if (std::strcmp(entry.name, name) == 0)
            return entry.function;
    return nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL of_device(VkDevice device, const char *name)
{
    if (const PFN_vkVoidFunction own = ours(name))
        return own;
    return g_device_next ? g_device_next(device, name) : nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL of_instance(VkInstance instance, const char *name)
{
    if (const PFN_vkVoidFunction own = ours(name))
        return own;
    return g_instance_next ? g_instance_next(instance, name) : nullptr;
}

} // namespace

BF_EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *version)
{
    if (!version || version->loaderLayerInterfaceVersion < 2)
        return VK_ERROR_INITIALIZATION_FAILED;
    version->loaderLayerInterfaceVersion = 2;
    version->pfnGetInstanceProcAddr = of_instance;
    version->pfnGetDeviceProcAddr = of_device;
    version->pfnGetPhysicalDeviceProcAddr = nullptr;
    return VK_SUCCESS;
}

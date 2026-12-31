// When each submit of ours runs on the graphics card, for a measurement (bind_render_submits.h).
#include "bind_render_submits.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "bf/runtime/log.h"
#include "renderer/backend/backend.h"
#include "renderer/sync/src/thread_name.h"

namespace bf::app::render
{
namespace
{

namespace backend = bf::render::backend;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using Clock = std::chrono::steady_clock;

struct Look
{
    double asked = 0.0; // the seconds of our clock when it was handed to the driver
    u64 begun = 0;      // the card's ticks when its first command could run: all before it done, all waits over
    u64 ended = 0;      // and when its last one was done
    u32 buffers = 0;
    bool image = false; // it waited for the window's next image
    bool shows = false; // the frame's last: the picture is ready to be shown when it ends
};

struct SubmitClock
{
    static constexpr u32 kStamps = 4096; // submits; the results are read long before a stamp is used again

    PFN_vkQueueSubmit original = nullptr;
    PFN_vkGetQueryPoolResults results = nullptr;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkQueryPool pool = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> stamps;
    std::vector<VkCommandBuffer> buffers; // of the submit that is made
    std::vector<Look> looks;
    std::string path;
    double tick_ms = 0.0, first = 0.0, seconds = 0.0;
    std::size_t read = 0;
    bool written = false;
    Clock::time_point begun_at;

    void take_results()
    {
        // A few at a time, the oldest first. One that is not done ends the look.
        for (int i = 0; i < 16 && read < looks.size(); ++i, ++read)
        {
            u64 t[4] = {};
            const u32 at = 2 * u32(read % kStamps);
            const VkResult got = results(device, pool, at, 2, sizeof(t), t, 2 * sizeof(u64),
                                         VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
            if ((got != VK_SUCCESS && got != VK_NOT_READY) || !t[1] || !t[3])
                return;
            looks[read].begun = t[0];
            looks[read].ended = t[2];
        }
    }

    void write()
    {
        written = true;
        // Not on the thread that draws: to open a file can take a second on a busy PC.
        std::thread([this] {
            name_this_thread("BF Write times");
            std::FILE *const file = std::fopen(path.c_str(), "w");
            if (!file)
                return;
            std::fprintf(file, "asked_ms begun_ms ended_ms buffers image shows\n");
            const u64 zero = looks.empty() ? 0 : looks[0].begun;
            for (std::size_t i = 0; i < read; ++i)
            {
                const Look &l = looks[i];
                std::fprintf(file, "%.3f %.3f %.3f %u %d %d\n", l.asked * 1000.0, double(l.begun - zero) * tick_ms,
                             double(l.ended - zero) * tick_ms, l.buffers, int(l.image), int(l.shows));
            }
            std::fclose(file);
            bf::runtime::log_message(bf::runtime::LogLevel::info, "[render] submits: the times of {} are written",
                                     {bf::runtime::LogArgument(u64(read))});
        }).detach();
    }
};
SubmitClock *g_clock = nullptr; // stays until the process ends

bool has_binary(const VkSubmitInfo &info, bool waits)
{
    const VkTimelineSemaphoreSubmitInfo *values = nullptr;
    for (auto next = static_cast<const VkBaseInStructure *>(info.pNext); next; next = next->pNext)
        if (next->sType == VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO)
            values = reinterpret_cast<const VkTimelineSemaphoreSubmitInfo *>(next);
    const u32 count = waits ? info.waitSemaphoreCount : info.signalSemaphoreCount;
    const u64 *const list = !values ? nullptr : waits ? values->pWaitSemaphoreValues : values->pSignalSemaphoreValues;
    for (u32 i = 0; i < count; ++i)
        if (!list || !list[i])
            return true;
    return false;
}

// Under the queue's own lock (Queue::submit), so one at a time.
VKAPI_ATTR VkResult VKAPI_CALL submit_with_stamps(VkQueue queue, u32 count, const VkSubmitInfo *infos, VkFence fence)
{
    SubmitClock &clock = *g_clock;
    if (queue != clock.queue || count != 1 || clock.written)
        return clock.original(queue, count, infos, fence);
    const double now = std::chrono::duration<double>(Clock::now() - clock.begun_at).count();
    if (now < clock.first)
        return clock.original(queue, count, infos, fence);
    clock.take_results();
    if (now > clock.first + clock.seconds)
    {
        if (clock.read == clock.looks.size() || now > clock.first + clock.seconds + 2.0)
            clock.write();
        return clock.original(queue, count, infos, fence);
    }
    if (clock.looks.size() - clock.read >= SubmitClock::kStamps || clock.looks.size() == clock.looks.capacity())
        return clock.original(queue, count, infos, fence);
    const u32 at = 2 * u32(clock.looks.size() % SubmitClock::kStamps);
    Look look;
    look.asked = now;
    look.buffers = infos->commandBufferCount;
    look.image = has_binary(*infos, true);
    look.shows = has_binary(*infos, false);
    clock.buffers.clear();
    clock.buffers.push_back(clock.stamps[at]);
    clock.buffers.insert(clock.buffers.end(), infos->pCommandBuffers,
                         infos->pCommandBuffers + infos->commandBufferCount);
    clock.buffers.push_back(clock.stamps[at + 1]);
    VkSubmitInfo info = *infos;
    info.commandBufferCount = u32(clock.buffers.size());
    info.pCommandBuffers = clock.buffers.data();
    const VkResult made = clock.original(queue, 1, &info, fence);
    if (made == VK_SUCCESS)
        clock.looks.push_back(look);
    return made;
}

} // namespace

void clock_submits(backend::Device &device)
{
    const char *const wanted = std::getenv("BF_RENDER_SUBMIT_TIMES");
    if (!wanted || !*wanted || g_clock)
        return;
    // <file>,<seconds after the start>,<seconds>. The file's own name may have a comma.
    const std::string all(wanted);
    const std::size_t second = all.rfind(',');
    if (second == 0 || second == std::string::npos)
        return;
    const std::size_t first = all.rfind(',', second - 1);
    if (first == std::string::npos)
        return;
    auto clock = new SubmitClock;
    clock->path = all.substr(0, first);
    clock->first = std::strtod(all.c_str() + first + 1, nullptr);
    clock->seconds = std::strtod(all.c_str() + second + 1, nullptr);
    const auto &fn = device.fn;
    clock->device = device.handle;
    clock->queue = device.graphics.handle;
    clock->tick_ms = double(device.properties.limits.timestampPeriod) / 1e6;
    VkQueryPoolCreateInfo queries{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
    queries.queryCount = 2 * SubmitClock::kStamps;
    VkCommandPoolCreateInfo commands{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    commands.queueFamilyIndex = device.graphics.family;
    VkCommandPool pool = VK_NULL_HANDLE;
    clock->stamps.resize(2 * SubmitClock::kStamps);
    if (!device.graphics.timestamp_bits ||
        fn.vkCreateQueryPool(device.handle, &queries, nullptr, &clock->pool) != VK_SUCCESS ||
        fn.vkCreateCommandPool(device.handle, &commands, nullptr, &pool) != VK_SUCCESS)
        return;
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = pool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = u32(clock->stamps.size());
    if (fn.vkAllocateCommandBuffers(device.handle, &allocate, clock->stamps.data()) != VK_SUCCESS)
        return;
    for (u32 i = 0; i < clock->stamps.size(); ++i)
    {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        if (fn.vkBeginCommandBuffer(clock->stamps[i], &begin) != VK_SUCCESS)
            return;
        if (!(i & 1))
            fn.vkCmdResetQueryPool(clock->stamps[i], clock->pool, i, 2);
        fn.vkCmdWriteTimestamp(clock->stamps[i], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, clock->pool, i);
        if (fn.vkEndCommandBuffer(clock->stamps[i]) != VK_SUCCESS)
            return;
    }
    clock->looks.reserve(std::size_t(clock->seconds * 4000.0) + 1000);
    clock->begun_at = Clock::now();
    clock->results = fn.vkGetQueryPoolResults;
    clock->original = fn.vkQueueSubmit;
    g_clock = clock;
    device.fn.vkQueueSubmit = &submit_with_stamps;
    bf::runtime::log_message(bf::runtime::LogLevel::info, "[render] submits: each has a time stamp of the card", {});
}

} // namespace bf::app::render

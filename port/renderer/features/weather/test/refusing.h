// A driver that refuses some of what is asked of it, as one does whose memory is full, for the tests of what every player's
// picture goes through: none of it may end the program, lose the card or draw without its things. And a look at each draw
// as the command buffer has it. (features/api/test/program/test_program.cpp has the same for the whole of a frame.)
#pragma once

#ifdef _WIN32
#include <process.h>
#else
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>

#include "../../../backend/backend.h"

namespace bf::render::weather::test {

inline backend::Functions g_driver;
inline std::atomic<uint32_t> g_refuse{0}, g_turn{0};  // so many calls of a hundred; the dice
inline std::atomic<uint64_t> g_refused{0};

inline bool refused() {
  const uint32_t part = g_refuse;
  if (!part) return false;
  uint32_t x = g_turn.fetch_add(0x9E3779B9u);
  x ^= x >> 16, x *= 0x85EBCA6Bu, x ^= x >> 13, x *= 0xC2B2AE35u, x ^= x >> 16;
  if (x % 100 >= part) return false;
  ++g_refused;
  return true;
}

#define BF_REFUSABLE(X)                                                        \
  X(vkAllocateMemory, VkMemoryAllocateInfo, VkDeviceMemory)                    \
  X(vkCreateBuffer, VkBufferCreateInfo, VkBuffer)                              \
  X(vkCreateImage, VkImageCreateInfo, VkImage)                                 \
  X(vkCreateImageView, VkImageViewCreateInfo, VkImageView)                     \
  X(vkCreateSampler, VkSamplerCreateInfo, VkSampler)                           \
  X(vkCreateDescriptorPool, VkDescriptorPoolCreateInfo, VkDescriptorPool)      \
  X(vkCreateDescriptorSetLayout, VkDescriptorSetLayoutCreateInfo, VkDescriptorSetLayout) \
  X(vkCreatePipelineLayout, VkPipelineLayoutCreateInfo, VkPipelineLayout)      \
  X(vkCreateShaderModule, VkShaderModuleCreateInfo, VkShaderModule)            \
  X(vkCreateRenderPass, VkRenderPassCreateInfo, VkRenderPass)                  \
  X(vkCreateFramebuffer, VkFramebufferCreateInfo, VkFramebuffer)

#define BF_REFUSING(name, Info, Out)                                                                                       \
  inline VKAPI_ATTR VkResult VKAPI_CALL refusing_##name(VkDevice d, const Info* info, const VkAllocationCallbacks* a,      \
                                                        Out* out) {                                                        \
    if (!refused()) return g_driver.name(d, info, a, out);                                                                 \
    *out = VK_NULL_HANDLE;                                                                                                 \
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;                                                                                  \
  }
BF_REFUSABLE(BF_REFUSING)

inline VKAPI_ATTR VkResult VKAPI_CALL refusing_pipelines(VkDevice d, VkPipelineCache c, uint32_t n,
                                                         const VkGraphicsPipelineCreateInfo* info,
                                                         const VkAllocationCallbacks* a, VkPipeline* out) {
  if (!refused()) return g_driver.vkCreateGraphicsPipelines(d, c, n, info, a, out);
  std::fill_n(out, n, VkPipeline(VK_NULL_HANDLE));
  return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}
inline VKAPI_ATTR VkResult VKAPI_CALL refusing_sets(VkDevice d, const VkDescriptorSetAllocateInfo* info,
                                                    VkDescriptorSet* out) {
  if (!refused()) return g_driver.vkAllocateDescriptorSets(d, info, out);
  std::fill_n(out, info->descriptorSetCount, VkDescriptorSet(VK_NULL_HANDLE));
  return VK_ERROR_OUT_OF_POOL_MEMORY;
}

// What a draw stands on, as the command buffer has it: a draw with no set bound for its pipeline's layout reads anything
// at all, and a card may stop at it.
struct Recorded {
  VkPipeline pipeline = VK_NULL_HANDLE;
  bool set = false;
  uint64_t draws = 0, without = 0;
};
inline Recorded g_recorded;

inline VKAPI_ATTR void VKAPI_CALL seen_pipeline(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline pipeline) {
  if (pipeline != g_recorded.pipeline) g_recorded.pipeline = pipeline, g_recorded.set = false;
  g_driver.vkCmdBindPipeline(cmd, point, pipeline);
}
inline VKAPI_ATTR void VKAPI_CALL seen_sets(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipelineLayout layout,
                                            uint32_t first, uint32_t count, const VkDescriptorSet* sets, uint32_t offsets,
                                            const uint32_t* offset) {
  g_recorded.set = count && sets[0];
  g_driver.vkCmdBindDescriptorSets(cmd, point, layout, first, count, sets, offsets, offset);
}
inline VKAPI_ATTR void VKAPI_CALL seen_draw(VkCommandBuffer cmd, uint32_t vertices, uint32_t instances, uint32_t first,
                                            uint32_t base) {
  ++g_recorded.draws;
  g_recorded.without += !g_recorded.set;  // (each of the programs here binds something)
  g_driver.vkCmdDraw(cmd, vertices, instances, first, base);
}

// From now on: each draw is looked at, and with a `seed` above 0 the driver refuses 2 to 70 of a hundred calls by those
// dice (g_refuse = 0 stops it).
inline void watch(backend::Functions& fn, uint32_t seed) {
  g_driver = fn;
  fn.vkCmdBindPipeline = seen_pipeline, fn.vkCmdBindDescriptorSets = seen_sets, fn.vkCmdDraw = seen_draw;
  if (!seed) return;
#define BF_SET(name, Info, Out) fn.name = refusing_##name;
  BF_REFUSABLE(BF_SET)
  fn.vkCreateGraphicsPipelines = refusing_pipelines, fn.vkAllocateDescriptorSets = refusing_sets;
  constexpr uint32_t kParts[] = {2, 5, 10, 20, 40, 70};
  g_turn = seed * 7919u, g_refuse = kParts[seed % 6];
}

// `count` programs like this one, one after the other, each with `--seed` and its number: what one of them could not make
// may stay gone for good in it. How many of them did not end well.
inline int with_refusing_drivers(const char* self, uint32_t count, const char* option = "--no-validation",
                                 const std::string& value = "") {
  // They end with this program, whoever stops it: this PC is also somebody's to play on.
#ifdef _WIN32
  const HANDLE job = CreateJobObjectW(nullptr, nullptr);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
  AssignProcessToJobObject(job, GetCurrentProcess());
#endif
  int bad = 0;
  for (uint32_t s = 1; s <= count; ++s) {
    const std::string number = std::to_string(s);
    std::printf("-- a driver that refuses, %s\n", number.c_str());
    std::fflush(stdout);
#ifdef _WIN32
    const std::string program = std::string("\"") + self + "\"";  // (its folder may hold a space)
    const intptr_t ended = _spawnl(_P_WAIT, self, program.c_str(), "--no-validation", "--seed", number.c_str(), option,
                                   value.empty() ? nullptr : value.c_str(), nullptr);
#else
    const pid_t child = fork();
    if (!child) {
      prctl(PR_SET_PDEATHSIG, SIGKILL);
      execl(self, self, "--no-validation", "--seed", number.c_str(), option, value.empty() ? nullptr : value.c_str(), nullptr);
      _exit(127);
    }
    int ended = 1;
    if (child > 0) waitpid(child, &ended, 0);
#endif
    if (!ended) continue;
    ++bad;
    std::printf("FAIL it ended with %lld (0x%08llX)\n", (long long)ended, (unsigned long long)uint32_t(ended));
  }
  if (count) std::printf("%s: %u programs with a driver that refuses, %d failed\n", bad ? "FAILED" : "PASSED", count, bad);
  return bad;
}

}  // namespace bf::render::weather::test

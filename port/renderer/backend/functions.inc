// The Vulkan functions of the backend core's table (task T-0153). Included by vk.h and loader.cpp with the six
// list macros defined. No include guard: it is read once for each use.
//
// BF_VK_GLOBAL: from vkGetInstanceProcAddr with no instance.
// BF_VK_INSTANCE: from the instance, core 1.0 or 1.1 (the backend asks for 1.1 at least), required.
// BF_VK_INSTANCE_OPTIONAL: from the instance, may be null (surfaces, debug utils).
// BF_VK_DEVICE: from the device, core 1.0, required.
// BF_VK_DEVICE_OPTIONAL: from the device, may be null (an extension or a newer core version).
// BF_VK_DEVICE_ALIAS(name, alias, minor): the core name when the device's version is 1.minor or later, else the
// extension name. Null when the feature it belongs to is off (Device::create clears it).
//
// The draw, pipeline, descriptor and query functions are here for T-0041 to T-0045, which call them through
// this table. The backend itself calls only the memory, command and sync ones.

BF_VK_GLOBAL(vkCreateInstance)
BF_VK_GLOBAL(vkEnumerateInstanceExtensionProperties)
BF_VK_GLOBAL(vkEnumerateInstanceLayerProperties)
BF_VK_GLOBAL(vkEnumerateInstanceVersion)

BF_VK_INSTANCE(vkDestroyInstance)
BF_VK_INSTANCE(vkEnumeratePhysicalDevices)
BF_VK_INSTANCE(vkGetPhysicalDeviceProperties)
BF_VK_INSTANCE(vkGetPhysicalDeviceProperties2)
BF_VK_INSTANCE(vkGetPhysicalDeviceFeatures)
BF_VK_INSTANCE(vkGetPhysicalDeviceFeatures2)
BF_VK_INSTANCE(vkGetPhysicalDeviceQueueFamilyProperties)
BF_VK_INSTANCE(vkGetPhysicalDeviceMemoryProperties)
BF_VK_INSTANCE(vkGetPhysicalDeviceMemoryProperties2)
BF_VK_INSTANCE(vkGetPhysicalDeviceFormatProperties)
BF_VK_INSTANCE(vkGetPhysicalDeviceImageFormatProperties)
BF_VK_INSTANCE(vkEnumerateDeviceExtensionProperties)
BF_VK_INSTANCE(vkCreateDevice)
BF_VK_INSTANCE(vkGetDeviceProcAddr)
BF_VK_INSTANCE_OPTIONAL(vkGetPhysicalDeviceImageFormatProperties2)
BF_VK_INSTANCE_OPTIONAL(vkDestroySurfaceKHR)
BF_VK_INSTANCE_OPTIONAL(vkGetPhysicalDeviceSurfaceSupportKHR)
BF_VK_INSTANCE_OPTIONAL(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)
BF_VK_INSTANCE_OPTIONAL(vkGetPhysicalDeviceSurfaceCapabilities2KHR)
BF_VK_INSTANCE_OPTIONAL(vkGetPhysicalDeviceSurfaceFormatsKHR)
BF_VK_INSTANCE_OPTIONAL(vkGetPhysicalDeviceSurfacePresentModesKHR)
#if defined(BF_VK_WIN32)
BF_VK_INSTANCE_OPTIONAL(vkCreateWin32SurfaceKHR)
BF_VK_INSTANCE_OPTIONAL(vkGetPhysicalDeviceWin32PresentationSupportKHR)
#endif
#if defined(BF_VK_XCB)
BF_VK_INSTANCE_OPTIONAL(vkCreateXcbSurfaceKHR)
#endif
#if defined(BF_VK_WAYLAND)
BF_VK_INSTANCE_OPTIONAL(vkCreateWaylandSurfaceKHR)
#endif
BF_VK_INSTANCE_OPTIONAL(vkCreateDebugUtilsMessengerEXT)
BF_VK_INSTANCE_OPTIONAL(vkDestroyDebugUtilsMessengerEXT)
BF_VK_INSTANCE_OPTIONAL(vkSetDebugUtilsObjectNameEXT)
BF_VK_INSTANCE_OPTIONAL(vkCmdBeginDebugUtilsLabelEXT)
BF_VK_INSTANCE_OPTIONAL(vkCmdEndDebugUtilsLabelEXT)

// The device, queues and memory.
BF_VK_DEVICE(vkDestroyDevice)
BF_VK_DEVICE(vkGetDeviceQueue)
BF_VK_DEVICE(vkDeviceWaitIdle)
BF_VK_DEVICE(vkQueueSubmit)
BF_VK_DEVICE_OPTIONAL(vkQueueBindSparse)
BF_VK_DEVICE_OPTIONAL(vkGetDeviceFaultInfoEXT)
BF_VK_DEVICE(vkQueueWaitIdle)
BF_VK_DEVICE(vkAllocateMemory)
BF_VK_DEVICE(vkFreeMemory)
BF_VK_DEVICE(vkMapMemory)
BF_VK_DEVICE(vkUnmapMemory)
BF_VK_DEVICE(vkFlushMappedMemoryRanges)
BF_VK_DEVICE(vkInvalidateMappedMemoryRanges)

// Buffers, images, views, samplers.
BF_VK_DEVICE(vkCreateBuffer)
BF_VK_DEVICE(vkDestroyBuffer)
BF_VK_DEVICE(vkGetBufferMemoryRequirements)
BF_VK_DEVICE(vkBindBufferMemory)
BF_VK_DEVICE(vkCreateBufferView)
BF_VK_DEVICE(vkDestroyBufferView)
BF_VK_DEVICE(vkCreateImage)
BF_VK_DEVICE(vkDestroyImage)
BF_VK_DEVICE(vkGetImageMemoryRequirements)
BF_VK_DEVICE(vkGetImageSubresourceLayout)
BF_VK_DEVICE(vkBindImageMemory)
BF_VK_DEVICE(vkCreateImageView)
BF_VK_DEVICE(vkDestroyImageView)
BF_VK_DEVICE(vkCreateSampler)
BF_VK_DEVICE(vkDestroySampler)

// Command pools and buffers.
BF_VK_DEVICE(vkCreateCommandPool)
BF_VK_DEVICE(vkDestroyCommandPool)
BF_VK_DEVICE(vkResetCommandPool)
BF_VK_DEVICE(vkAllocateCommandBuffers)
BF_VK_DEVICE(vkFreeCommandBuffers)
BF_VK_DEVICE(vkBeginCommandBuffer)
BF_VK_DEVICE(vkEndCommandBuffer)
BF_VK_DEVICE(vkResetCommandBuffer)
BF_VK_DEVICE(vkCmdExecuteCommands)

// Sync.
BF_VK_DEVICE(vkCreateFence)
BF_VK_DEVICE(vkDestroyFence)
BF_VK_DEVICE(vkResetFences)
BF_VK_DEVICE(vkGetFenceStatus)
BF_VK_DEVICE(vkWaitForFences)
BF_VK_DEVICE(vkCreateSemaphore)
BF_VK_DEVICE(vkDestroySemaphore)
BF_VK_DEVICE(vkCreateEvent)
BF_VK_DEVICE(vkDestroyEvent)
BF_VK_DEVICE(vkCmdSetEvent)
BF_VK_DEVICE(vkCmdResetEvent)
BF_VK_DEVICE(vkCmdWaitEvents)
BF_VK_DEVICE(vkCmdPipelineBarrier)
BF_VK_DEVICE_ALIAS(vkWaitSemaphores, vkWaitSemaphoresKHR, 2)
BF_VK_DEVICE_ALIAS(vkSignalSemaphore, vkSignalSemaphoreKHR, 2)
BF_VK_DEVICE_ALIAS(vkGetSemaphoreCounterValue, vkGetSemaphoreCounterValueKHR, 2)
BF_VK_DEVICE_ALIAS(vkCmdPipelineBarrier2, vkCmdPipelineBarrier2KHR, 3)
BF_VK_DEVICE_ALIAS(vkQueueSubmit2, vkQueueSubmit2KHR, 3)

// Transfers.
BF_VK_DEVICE(vkCmdCopyBuffer)
BF_VK_DEVICE(vkCmdCopyImage)
BF_VK_DEVICE(vkCmdBlitImage)
BF_VK_DEVICE(vkCmdCopyBufferToImage)
BF_VK_DEVICE(vkCmdCopyImageToBuffer)
BF_VK_DEVICE(vkCmdUpdateBuffer)
BF_VK_DEVICE(vkCmdFillBuffer)
BF_VK_DEVICE(vkCmdClearColorImage)
BF_VK_DEVICE(vkCmdClearDepthStencilImage)
BF_VK_DEVICE(vkCmdClearAttachments)
BF_VK_DEVICE(vkCmdResolveImage)

// Shaders, pipelines, descriptors, render passes (T-0041, T-0043).
BF_VK_DEVICE(vkCreateShaderModule)
BF_VK_DEVICE(vkDestroyShaderModule)
BF_VK_DEVICE(vkCreatePipelineCache)
BF_VK_DEVICE(vkDestroyPipelineCache)
BF_VK_DEVICE(vkGetPipelineCacheData)
BF_VK_DEVICE(vkMergePipelineCaches)
BF_VK_DEVICE(vkCreateGraphicsPipelines)
BF_VK_DEVICE(vkCreateComputePipelines)
BF_VK_DEVICE(vkDestroyPipeline)
BF_VK_DEVICE(vkCreatePipelineLayout)
BF_VK_DEVICE(vkDestroyPipelineLayout)
BF_VK_DEVICE(vkCreateDescriptorSetLayout)
BF_VK_DEVICE(vkDestroyDescriptorSetLayout)
BF_VK_DEVICE(vkCreateDescriptorPool)
BF_VK_DEVICE(vkDestroyDescriptorPool)
BF_VK_DEVICE(vkResetDescriptorPool)
BF_VK_DEVICE(vkAllocateDescriptorSets)
BF_VK_DEVICE(vkFreeDescriptorSets)
BF_VK_DEVICE(vkUpdateDescriptorSets)
BF_VK_DEVICE(vkCreateRenderPass)
BF_VK_DEVICE(vkDestroyRenderPass)
BF_VK_DEVICE(vkCreateFramebuffer)
BF_VK_DEVICE(vkDestroyFramebuffer)
BF_VK_DEVICE(vkCmdBeginRenderPass)
BF_VK_DEVICE(vkCmdNextSubpass)
BF_VK_DEVICE(vkCmdEndRenderPass)
BF_VK_DEVICE_ALIAS(vkCmdBeginRendering, vkCmdBeginRenderingKHR, 3)
BF_VK_DEVICE_ALIAS(vkCmdEndRendering, vkCmdEndRenderingKHR, 3)

// Draw state and draws (T-0041, T-0044).
BF_VK_DEVICE(vkCmdBindPipeline)
BF_VK_DEVICE(vkCmdBindDescriptorSets)
BF_VK_DEVICE(vkCmdBindVertexBuffers)
BF_VK_DEVICE(vkCmdBindIndexBuffer)
BF_VK_DEVICE(vkCmdPushConstants)
BF_VK_DEVICE(vkCmdSetViewport)
BF_VK_DEVICE(vkCmdSetScissor)
BF_VK_DEVICE(vkCmdSetLineWidth)
BF_VK_DEVICE(vkCmdSetDepthBias)
BF_VK_DEVICE(vkCmdSetBlendConstants)
BF_VK_DEVICE(vkCmdSetDepthBounds)
BF_VK_DEVICE(vkCmdSetStencilCompareMask)
BF_VK_DEVICE(vkCmdSetStencilWriteMask)
BF_VK_DEVICE(vkCmdSetStencilReference)
BF_VK_DEVICE(vkCmdDraw)
BF_VK_DEVICE(vkCmdDrawIndexed)
BF_VK_DEVICE(vkCmdDrawIndirect)
BF_VK_DEVICE(vkCmdDrawIndexedIndirect)
BF_VK_DEVICE(vkCmdDispatch)
BF_VK_DEVICE(vkCmdDispatchBase)
BF_VK_DEVICE(vkCmdDispatchIndirect)

// Queries (T-0045).
BF_VK_DEVICE(vkCreateQueryPool)
BF_VK_DEVICE(vkDestroyQueryPool)
BF_VK_DEVICE(vkGetQueryPoolResults)
BF_VK_DEVICE(vkCmdBeginQuery)
BF_VK_DEVICE(vkCmdEndQuery)
BF_VK_DEVICE(vkCmdResetQueryPool)
BF_VK_DEVICE(vkCmdWriteTimestamp)
BF_VK_DEVICE(vkCmdCopyQueryPoolResults)
BF_VK_DEVICE_ALIAS(vkResetQueryPool, vkResetQueryPoolEXT, 2)

// The swap chain (VK_KHR_swapchain, when a surface is given).
BF_VK_DEVICE_OPTIONAL(vkCreateSwapchainKHR)
BF_VK_DEVICE_OPTIONAL(vkDestroySwapchainKHR)
BF_VK_DEVICE_OPTIONAL(vkGetSwapchainImagesKHR)
BF_VK_DEVICE_OPTIONAL(vkAcquireNextImageKHR)
BF_VK_DEVICE_OPTIONAL(vkQueuePresentKHR)
BF_VK_DEVICE_OPTIONAL(vkWaitForPresentKHR)
BF_VK_DEVICE_OPTIONAL(vkWaitForPresent2KHR)

#undef BF_VK_GLOBAL
#undef BF_VK_INSTANCE
#undef BF_VK_INSTANCE_OPTIONAL
#undef BF_VK_DEVICE
#undef BF_VK_DEVICE_OPTIONAL
#undef BF_VK_DEVICE_ALIAS

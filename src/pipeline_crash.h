// NativeXRenderer - which pipeline the graphics driver crashed on (internal, D-next-6).
//
// A driver may crash inside vkCreateGraphicsPipelines on what a pipeline holds. DiligentCore compiles them on its own
// threads, and the crash report has the driver's stack only: nothing says which pipeline it was. DiligentCore hands
// that call to CreateGraphicsPipelineLogged (IRenderDeviceVk::SetCreateGraphicsPipelineCallback, DiligentCore patch
// 0016), which makes it as DiligentCore would and, when the driver does not come back from it (Windows), logs the
// pipeline just before the crash report. The crash goes on as before.

#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan_core.h>

namespace native_x_renderer {

VkResult CreateGraphicsPipelineLogged(PFN_vkCreateGraphicsPipelines create, VkDevice device, VkPipelineCache cache,
                                      const VkGraphicsPipelineCreateInfo* info, const VkAllocationCallbacks* allocator,
                                      VkPipeline* pipeline, const char* name);

}  // namespace native_x_renderer

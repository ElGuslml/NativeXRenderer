// NativeXRenderer - see pipeline_crash.h.

#include "pipeline_crash.h"

#include <rex/logging/log_category.h>

#include <atomic>
#include <cstdint>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace native_x_renderer {

namespace {

std::atomic<uint32_t> g_compiled{0};
std::atomic<uint32_t> g_compiling{0};

#ifdef _WIN32
// The exception filter: logs and lets the exception go on to the crash report. A pipeline linked from parts (D132) has
// null states, and so may one without fragments.
int LogCrash(unsigned long code, const char* name, const VkGraphicsPipelineCreateInfo& info) {
  REXLOG_ERROR("[native_x_renderer] the graphics driver crashed (0x{:08X}) compiling {}: {} pipelines compiled before "
               "it in this run, {} more being compiled; {} stages, flags 0x{:X}",
               code, name && *name ? name : "a pipeline without a name", g_compiled.load(), g_compiling.load() - 1,
               info.stageCount, info.flags);
  if (const auto* m = info.pMultisampleState) {
    REXLOG_ERROR("[native_x_renderer]   {} samples, sample shading {} ({}), alpha to coverage {}",
                 int(m->rasterizationSamples), m->sampleShadingEnable, m->minSampleShading, m->alphaToCoverageEnable);
  }
  if (const auto* r = info.pRasterizationState) {
    REXLOG_ERROR("[native_x_renderer]   topology {}, polygons {}, cull {}, front {}, depth clamp {}, depth bias {}",
                 info.pInputAssemblyState ? int(info.pInputAssemblyState->topology) : -1, int(r->polygonMode),
                 r->cullMode, int(r->frontFace), r->depthClampEnable, r->depthBiasEnable);
  }
  if (const auto* d = info.pDepthStencilState) {
    REXLOG_ERROR("[native_x_renderer]   depth test {}, write {}, function {}; stencil {}", d->depthTestEnable,
                 d->depthWriteEnable, int(d->depthCompareOp), d->stencilTestEnable);
  }
  if (const auto* b = info.pColorBlendState) {
    for (uint32_t i = 0; i < b->attachmentCount && b->pAttachments; ++i) {
      const VkPipelineColorBlendAttachmentState& a = b->pAttachments[i];
      REXLOG_ERROR("[native_x_renderer]   target {}: blend {} (color {} {} {}, alpha {} {} {}), write mask 0x{:X}", i,
                   a.blendEnable, int(a.srcColorBlendFactor), int(a.colorBlendOp), int(a.dstColorBlendFactor),
                   int(a.srcAlphaBlendFactor), int(a.alphaBlendOp), int(a.dstAlphaBlendFactor), a.colorWriteMask);
    }
  }
  return EXCEPTION_CONTINUE_SEARCH;
}
#endif

}  // namespace

VkResult CreateGraphicsPipelineLogged(PFN_vkCreateGraphicsPipelines create, VkDevice device, VkPipelineCache cache,
                                      const VkGraphicsPipelineCreateInfo* info, const VkAllocationCallbacks* allocator,
                                      VkPipeline* pipeline, const char* name) {
  g_compiling.fetch_add(1);
  VkResult result = VK_ERROR_UNKNOWN;
#ifdef _WIN32
  // No object with a destructor here: a function with __try cannot unwind one.
  __try {
    result = create(device, cache, 1, info, allocator, pipeline);
  } __except (LogCrash(GetExceptionCode(), name, *info)) {
  }
#else
  result = create(device, cache, 1, info, allocator, pipeline);
#endif
  g_compiling.fetch_sub(1);
  g_compiled.fetch_add(1);
  return result;
}

}  // namespace native_x_renderer

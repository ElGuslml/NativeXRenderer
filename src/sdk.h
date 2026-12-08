// NativeXRenderer - the SDK 0.13 names its sources use (internal, D195).
//
// NativeXRenderer was written against the old SDK, whose GPU code was rex::graphics (with rex::graphics::xenos). SDK
// 0.13 splits it: the shared Xenos code (shared memory, primitive processor, texture cache, shaders, the SPIR-V
// translator, the draw state) is rex::gpu, private sources of the SDK; the formats, registers, fetch constants, ucode
// and texture layouts are the public rex::xenos. `rg` names both, as the sources expect, and the registers keep their
// old constant names.

#pragma once

#include <cstdint>
#include <utility>

#include <rex/xenos/fetch.h>
#include <rex/xenos/format.h>
#include <rex/xenos/packet.h>
#include <rex/xenos/register.h>
#include <rex/xenos/state.h>
#include <rex/xenos/texture.h>
#include <rex/xenos/ucode.h>

#include "gpu/xenos/draw_state.h"
#include "gpu/xenos/pipeline/shader/shader.h"
#include "gpu/xenos/pipeline/shader/spirv.h"
#include "gpu/xenos/pipeline/shader/spirv_translator.h"
#include "gpu/xenos/pipeline/texture/cache.h"
#include "gpu/xenos/primitive_processor.h"
#include "gpu/xenos/shared_memory.h"

namespace native_x_renderer::rg {

using namespace ::rex::gpu;
using ::rex::xenos::FormatInfo;
using ::rex::xenos::RegisterFile;
using ::rex::xenos::TextureInfo;
namespace xenos = ::rex::xenos;
namespace reg = ::rex::xenos::reg;

// The old SDK's texture_util functions are rex::xenos's.
namespace texture_util {
using namespace ::rex::xenos;
using TextureGuestLayout = ::rex::xenos::GuestTextureLayout;
}  // namespace texture_util

// The old SDK's draw_util is rex::gpu::draw_state.
namespace draw_util = ::rex::gpu::draw_state;

// Whether a draw's coverage depends on its alpha (alpha test or alpha to coverage): the old SDK's
// draw_util::DoesCoverageDependOnAlpha, which SDK 0.13 removed.
inline bool DoesCoverageDependOnAlpha(::rex::xenos::reg::RB_COLORCONTROL rb_colorcontrol) {
  return (rb_colorcontrol.alpha_test_enable &&
          rb_colorcontrol.alpha_func != ::rex::xenos::CompareFunction::kAlways) ||
         rb_colorcontrol.alpha_to_mask_enable;
}

// The registers NativeXRenderer reads, by their old constant names.
inline constexpr uint32_t XE_GPU_REG_PA_SC_WINDOW_OFFSET = std::to_underlying(::rex::xenos::Register::PA_SC_WINDOW_OFFSET);
inline constexpr uint32_t XE_GPU_REG_PA_SC_WINDOW_SCISSOR_BR = std::to_underlying(::rex::xenos::Register::PA_SC_WINDOW_SCISSOR_BR);
inline constexpr uint32_t XE_GPU_REG_PA_SC_WINDOW_SCISSOR_TL = std::to_underlying(::rex::xenos::Register::PA_SC_WINDOW_SCISSOR_TL);
inline constexpr uint32_t XE_GPU_REG_RB_ALPHA_REF = std::to_underlying(::rex::xenos::Register::RB_ALPHA_REF);
inline constexpr uint32_t XE_GPU_REG_RB_BLEND_ALPHA = std::to_underlying(::rex::xenos::Register::RB_BLEND_ALPHA);
inline constexpr uint32_t XE_GPU_REG_RB_BLEND_BLUE = std::to_underlying(::rex::xenos::Register::RB_BLEND_BLUE);
inline constexpr uint32_t XE_GPU_REG_RB_BLEND_GREEN = std::to_underlying(::rex::xenos::Register::RB_BLEND_GREEN);
inline constexpr uint32_t XE_GPU_REG_RB_BLEND_RED = std::to_underlying(::rex::xenos::Register::RB_BLEND_RED);
inline constexpr uint32_t XE_GPU_REG_RB_COLOR_MASK = std::to_underlying(::rex::xenos::Register::RB_COLOR_MASK);
inline constexpr uint32_t XE_GPU_REG_RB_STENCILREFMASK = std::to_underlying(::rex::xenos::Register::RB_STENCILREFMASK);
inline constexpr uint32_t XE_GPU_REG_RB_STENCILREFMASK_BF = std::to_underlying(::rex::xenos::Register::RB_STENCILREFMASK_BF);
inline constexpr uint32_t XE_GPU_REG_RB_SURFACE_INFO = std::to_underlying(::rex::xenos::Register::RB_SURFACE_INFO);
inline constexpr uint32_t XE_GPU_REG_SHADER_CONSTANT_000_X = std::to_underlying(::rex::xenos::Register::SHADER_CONSTANT_000_X);
inline constexpr uint32_t XE_GPU_REG_SHADER_CONSTANT_256_X = std::to_underlying(::rex::xenos::Register::SHADER_CONSTANT_256_X);
inline constexpr uint32_t XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031 = std::to_underlying(::rex::xenos::Register::SHADER_CONSTANT_BOOL_000_031);
inline constexpr uint32_t XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 = std::to_underlying(::rex::xenos::Register::SHADER_CONSTANT_FETCH_00_0);
inline constexpr uint32_t XE_GPU_REG_VGT_DMA_BASE = std::to_underlying(::rex::xenos::Register::VGT_DMA_BASE);
inline constexpr uint32_t XE_GPU_REG_VGT_DMA_SIZE = std::to_underlying(::rex::xenos::Register::VGT_DMA_SIZE);
inline constexpr uint32_t XE_GPU_REG_VGT_DRAW_INITIATOR = std::to_underlying(::rex::xenos::Register::VGT_DRAW_INITIATOR);
inline constexpr uint32_t XE_GPU_REG_VGT_HOS_MAX_TESS_LEVEL = std::to_underlying(::rex::xenos::Register::VGT_HOS_MAX_TESS_LEVEL);
inline constexpr uint32_t XE_GPU_REG_VGT_HOS_MIN_TESS_LEVEL = std::to_underlying(::rex::xenos::Register::VGT_HOS_MIN_TESS_LEVEL);
inline constexpr uint32_t XE_GPU_REG_VGT_INDX_OFFSET = std::to_underlying(::rex::xenos::Register::VGT_INDX_OFFSET);
inline constexpr uint32_t XE_GPU_REG_VGT_MAX_VTX_INDX = std::to_underlying(::rex::xenos::Register::VGT_MAX_VTX_INDX);
inline constexpr uint32_t XE_GPU_REG_VGT_MIN_VTX_INDX = std::to_underlying(::rex::xenos::Register::VGT_MIN_VTX_INDX);

}  // namespace native_x_renderer::rg

namespace native_x_renderer {
namespace xenos = ::rex::xenos;
using rg::DoesCoverageDependOnAlpha;
}  // namespace native_x_renderer

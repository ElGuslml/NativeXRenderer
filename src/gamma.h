// NativeXRenderer - the guest's display gamma ramp, applied when presenting (internal, D36).
//
// The GPU's display controller maps every front buffer pixel through a gamma ramp the game sets (the
// DC_LUT registers): a 256-entry table for 8-bit front buffers, a piecewise linear ramp for 10-bit ones.
// The Xenos path's presenters apply it (the SDK's apply_gamma shaders), and so does NativeXRenderer: the front
// buffer goes through the ramp at its own size into a 16-bit float texture, which Present then scales into
// the window. The command processor tracks the ramp from the register writes; NativeXRenderer copies it every
// frame (IGraphicsSystem::GetGammaRamp, the SDK's recomp change 29) and updates its ramp texture when it changed.

#pragma once

#include "gpu_hooks.h"

#include <array>
#include <cstdint>
#include <optional>

#include "DeviceContext.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "Texture.h"

namespace native_x_renderer {

class Blitter;
struct BlitOptions;

class DisplayGamma {
 public:
  // False if the graphics system cannot report the ramp (SDK patch 0004 missing): Present then shows the
  // front buffer as it is.
  // `curve` (D-next-20): the 256-entry table as a curve the shader computes, where one gives it.
  bool Initialize(Diligent::IRenderDevice* device, GpuHooks* graphics, bool curve);

  // The front buffer (`width` × `height`, read through the guest texture `swizzle`, of the guest texture
  // format `guest_format`) through the current ramp, as a texture of the same size. nullptr if off.
  // `undrawn_columns`, `undrawn_rows`: BlitOptions' (D-next-11).
  Diligent::ITextureView* Apply(Diligent::IDeviceContext* context, Blitter& blit, Diligent::ITextureView* front,
                                uint32_t width, uint32_t height, uint32_t guest_format, uint32_t swizzle,
                                uint32_t undrawn_columns, uint32_t undrawn_rows);
  // The same into `target` (a render target view of the front buffer's size, the swap chain's back buffer): the
  // ramp's result rounded to a 16-bit float as Apply's texture holds it, so the picture is the one Apply and a copy of
  // its texture make, in one pass (D163). False if off.
  bool ApplyInto(Diligent::IDeviceContext* context, Blitter& blit, Diligent::ITextureView* front, uint32_t width,
                 uint32_t height, uint32_t guest_format, uint32_t swizzle, uint32_t undrawn_columns,
                 uint32_t undrawn_rows, Diligent::ITextureView* target);

 private:
  void Update(Diligent::IDeviceContext* context);
  // D-next-20: the table's curve (the coefficients of the value's powers from the first on; black and white exact) into
  // `curve_`, if its three channels are one and no entry of it is further than kCurveError away.
  void FitCurve();
  bool RampOptions(uint32_t guest_format, uint32_t width, uint32_t height, uint32_t swizzle, BlitOptions& options);

  Diligent::IRenderDevice* device_ = nullptr;
  GpuHooks* graphics_ = nullptr;
  GammaRamp ramp_{};
  std::optional<uint64_t> uploaded_version_;
  std::optional<uint32_t> logged_format_;
  bool curve_wanted_ = false;
  std::optional<std::array<float, 6>> curve_;
  // Row 0: the 256-entry table; rows 1-3: the piecewise linear ramp's red, green and blue entries.
  Diligent::RefCntAutoPtr<Diligent::ITexture> ramp_texture_;
  Diligent::RefCntAutoPtr<Diligent::ITexture> target_;
};

}  // namespace native_x_renderer

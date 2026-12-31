// NativeXRenderer - the game's blurs and reductions with fewer texture reads (internal, D-next-14).

#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <tuple>
#include <vector>

#include "RefCntAutoPtr.hpp"

#include "Buffer.h"
#include "DeviceContext.h"
#include "PipelineState.h"
#include "RenderDevice.h"
#include "Shader.h"
#include "ShaderResourceBinding.h"
#include "TextureView.h"

namespace native_x_renderer {

// One read of a filter: at the pixel's place in the texture plus an offset in texels, times a weight.
struct FilterTap {
  double x = 0.0, y = 0.0, weight = 0.0;
};

// The place of a target's pixels in the texture, along one axis: `ratio` texels a pixel, the first pixel's center at
// ratio / 2. `linear`: the game's sampler filters between texels, else it takes the nearest.
struct FilterAxis {
  double ratio = 1.0;
  bool linear = true;
  // Every pixel's center is at the same place within a texel: each read then weighs the same texels for every pixel.
  bool aligned() const;
  // The nearest texel changes from pixel to pixel: the shader has to find it.
  bool nearest() const { return !linear && !aligned(); }
};

// The same sum with as few bilinear reads as it takes: along an aligned axis, what each texel weighs in all the reads
// together, then two neighbors with one read between them. The texels outside clamp to the edge's either way. Empty
// if it cannot be done (a negative weight).
std::vector<FilterTap> MergeFilterTaps(std::span<const FilterTap> taps, const FilterAxis& x, const FilterAxis& y);

class TextureFilter {
 public:
  static constexpr uint32_t kMaxTaps = 8;

  struct Pipeline {
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> pso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb;
  };
  struct Pass {
    Diligent::ITextureView* source = nullptr;  // its size `width` x `height`, one level
    uint32_t width = 0, height = 0;
    std::array<FilterTap, kMaxTaps> taps{};
    uint32_t tap_count = 0;
    bool nearest_x = false, nearest_y = false;
    uint32_t swizzle = 0;     // 3 bits a component, as the fetch constant's, 0-3
    bool alpha_zero = false;  // the game's shader writes 0 there
    const Pipeline* pipeline = nullptr;  // Prepare's
  };

  bool Initialize(Diligent::IRenderDevice* device);
  // On the renderer's thread: the pass's pipeline, created on first use. False if it could not be.
  bool Prepare(Pass& pass, Diligent::TEXTURE_FORMAT target_format);
  // Where the commands are recorded: every pixel of `target`, `width` x `height`.
  void Draw(Diligent::IDeviceContext* context, const Pass& pass, Diligent::ITextureView* target, uint32_t width,
            uint32_t height);

 private:
  // The target's format, the reads, bit 0 and 1 the nearest axes and bit 2 the zero alpha, the swizzle.
  using Key = std::tuple<Diligent::TEXTURE_FORMAT, uint32_t, uint32_t, uint32_t>;
  Pipeline Create(const Pass& pass, Diligent::TEXTURE_FORMAT target_format);

  Diligent::IRenderDevice* device_ = nullptr;
  Diligent::RefCntAutoPtr<Diligent::IShader> vertex_shader_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> constants_;
  std::map<Key, Pipeline> pipelines_;
};

}  // namespace native_x_renderer

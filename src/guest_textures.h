// NativeXRenderer - guest textures: the SDK's TextureCache with DiligentCore textures (internal, D23).
//
// The SDK's TextureCache does what is backend-independent: texture keys from the fetch constants, the guest
// layout (tiling, packed mips, pitch), which memory to request, invalidation when the CPU writes the pages
// (through the guest memory mirror's watches), the LRU. This subclass gives it the host side, ported from
// the SDK's Vulkan backend:
//   - host formats: the D3D12 backend's table (DXGI-like formats are DiligentCore's), adjusted where
//     DiligentCore's Vulkan mapping differs from DXGI (see guest_textures.cpp);
//   - loading: the SDK's precompiled SPIR-V load shaders (untiling, endian swap, format conversion), run
//     as DiligentCore compute pipelines that read the guest memory mirror and write a scratch buffer, then
//     copied into the texture level by level.
// Textures that resolves wrote are not loaded: their host copies (targets.h) are bound instead. A texture
// made outdated whose guest data did not change is not loaded again (its data is hashed, D23).

#pragma once

#include "gpu/xenos/pipeline/texture/cache.h"
#include "sdk.h"
#include <rex/xenos/format.h>
#include <rex/xenos/fetch.h>
#include <rex/xenos/state.h>
#include <rex/xenos/packet.h>

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_set>

#include "Buffer.h"
#include "DeviceContext.h"
#include "record_queue.h"
#include "PipelineState.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "ShaderResourceBinding.h"
#include "texture_replacements.h"
#include "Texture.h"
#include "TextureView.h"

namespace native_x_renderer {

class GuestMemory;
class ResolvedTextures;

class GuestTextures final : public rex::gpu::TextureCache {
 public:
  GuestTextures(const rex::xenos::RegisterFile& registers, GuestMemory& memory, ResolvedTextures& resolved,
                Diligent::IRenderDevice* device, RecordQueue& queue);
  ~GuestTextures() override;

  bool Initialize();

  // Before a draw binds its textures. The tracker does not report fetch constant writes one by one: the used
  // fetch constants whose contents differ from what this cache last saw are marked written (D83), as the SDK's
  // command processors mark those the guest writes, and only their bindings are computed again.
  void RequestTextures(uint32_t used_texture_mask) override;
  // Changes whenever a binding was computed again or reset, or a frame began (D83): what GetView,
  // GetActiveTextureHostSwizzle and GetActiveTextureSwizzledSigns return may have changed.
  uint64_t generation() const { return generation_; }

  // The view a texture binding of the translated shaders samples (2D array, 3D or cube), or nullptr when
  // the fetch constant has no loadable texture, or (`other_dimension` set) has a texture of another
  // dimension: the translator binds a stacked and a 3D texture for the same fetch and picks one at run
  // time, so one of the two bindings never matches. A signed binding (`is_signed`) gets the texture's bits
  // read as signed normalized values when its format has such a reading (D85). `image_mips`: the view is an image's in
  // the texture's place, with mips (D-next-10).
  Diligent::ITextureView* GetView(uint32_t fetch_constant, rex::xenos::FetchOpDimension dimension,
                                  bool is_signed, bool& other_dimension, bool& image_mips);

  // Once per frame: `frame` is the frame starting, `completed_frame` the last one the GPU finished (the
  // SDK's LRU destroys textures only after their last use completed).
  void BeginFrame(uint64_t frame, uint64_t completed_frame);

  // Since the start, for the log.
  struct Stats {
    uint64_t loads = 0, loaded_bytes = 0;
    uint64_t textures = 0, host_bytes = 0;  // host textures alive now, and their size
    uint64_t unchanged = 0;    // loads skipped: the guest data had not changed
    uint64_t unsupported = 0;  // textures not created: no host format or load shader
  };
  const Stats& stats() const { return stats_; }

 protected:
  uint32_t GetHostFormatSwizzle(TextureKey key) const override;
  uint32_t GetMaxHostTextureWidthHeight(rex::xenos::DataDimension dimension) const override;
  uint32_t GetMaxHostTextureDepthOrArraySize(rex::xenos::DataDimension dimension) const override;
  std::unique_ptr<Texture> CreateTexture(TextureKey key) override;
  bool TryLoadTextureDataFromResolveCache(Texture& texture, bool load_base, bool load_mips) override;
  bool LoadHostTextureDataFromResidentMemory(Texture& texture, bool load_base, bool load_mips) override;
  void UpdateHostTextureBindings(uint32_t fetch_constant_mask) override;

 private:
  struct HostFormat {
    Diligent::TEXTURE_FORMAT format;
    LoadShaderIndex load_shader;
    bool block_compressed;  // the host keeps the guest's blocks
    uint32_t swizzle;       // guest components to host components
    // The same bits read as signed, for the translated shaders' signed bindings (D85); unknown when the format
    // has no such reading on the host.
    Diligent::TEXTURE_FORMAT signed_format = Diligent::TEX_FORMAT_UNKNOWN;
  };
  static const HostFormat kHostFormats[64];
  const HostFormat& GetHostFormat(TextureKey key) const;

  class HostTexture;
  bool LoadFromMemory(HostTexture& texture, bool load_base, bool load_mips);

  struct LoadPipeline {
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> pso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb;
    Diligent::IShaderResourceVariable* dest = nullptr;
    Diligent::IShaderResourceVariable* source = nullptr;
    Diligent::IShaderResourceVariable* constants = nullptr;
  };

  GuestMemory& memory_;
  ResolvedTextures& resolved_;
  Diligent::IRenderDevice* device_;
  RecordQueue& queue_;
  std::array<LoadPipeline, kLoadShaderCount> load_pipelines_;
  // The load shaders' output, copied into the textures: one buffer for every load, grown as a texture needs (D108).
  Diligent::RefCntAutoPtr<Diligent::IBuffer> scratch_;
  uint64_t scratch_size_ = 0;
  bool block_compression_ = false;  // the device has the BC formats
  // The fetch constants as RequestTextures last saw them, for the ones in `seen_mask_` (D83).
  std::array<std::array<uint32_t, 6>, 32> seen_{};
  uint32_t seen_mask_ = 0;
  uint64_t generation_ = 1;
  Stats stats_;
  // Images that replace guest textures by their base level's hash: the folders' (D176, D-next-10) and D177's choices of
  // the game.
  std::unique_ptr<TextureReplacements> replacements_;
  std::unordered_set<uint64_t> dumped_;  // the hashes native_x_renderer_texture_dump has written
};

}  // namespace native_x_renderer

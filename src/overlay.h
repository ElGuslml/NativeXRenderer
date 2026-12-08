// NativeXRenderer - the SDK's ImGui overlays on NativeXRenderer's swap chain (internal).
//
// The SDK draws its dialogs (XamShowKeyboardUI's keyboard, message boxes, the quit prompt, achievements) with Dear
// ImGui. With SDK 0.13 its present thread hands the frame's ImGui draw data to the graphics driver
// (IOverlayRenderer::RenderOverlays); NativeXRenderer's driver passes it to Record, which turns it into this drawer's
// calls through the SDK's ImGuiOverlay (its textures uploaded through CreateTexture) and keeps a record of what it
// draws (vertices, indices, the draws and their textures). The renderer's thread draws the latest record over the
// frame before presenting it (D75, D195).
#pragma once

#include "gpu/xenos/host/imgui_overlay.h"
#include "gpu/xenos/host/overlay.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include "Buffer.h"
#include "DeviceContext.h"
#include "PipelineState.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "ShaderResourceBinding.h"
#include "Texture.h"
#include "TextureView.h"

struct ImDrawData;

namespace native_x_renderer {

class Overlay final : public rex::gpu::IOverlayDrawer {
 public:
  Overlay();
  ~Overlay() override;

  // The renderer's thread, at startup: the device and the swap chain's format.
  bool Initialize(Diligent::IRenderDevice* device, Diligent::TEXTURE_FORMAT target_format);
  // The renderer's thread, once per presented frame, before Present: draws the latest record, if a dialog is open,
  // over `target` (the swap chain's back buffer, `width` x `height`).
  void Present(Diligent::IDeviceContext* context, Diligent::ITextureView* target, uint32_t width, uint32_t height);
  // The SDK's present thread, once per of its presents (the driver's RenderOverlays): records the frame's ImGui draw
  // data, for an output of `width` x `height`.
  void Record(ImDrawData& draw_data, uint32_t width, uint32_t height);

  // rex::gpu::IOverlayDrawer, on the SDK's present thread (from Record).
  rex::Result<std::unique_ptr<rex::gpu::OverlayTexture>> CreateTexture(uint32_t width, uint32_t height,
                                                                       rex::gpu::OverlayTextureFilter filter,
                                                                       bool repeat,
                                                                       std::span<const uint8_t> rgba8) override;
  void Begin(rex::gpu::OverlayDrawContext& context, float width, float height) override;
  void BeginBatch(const rex::gpu::OverlayBatch& batch) override;
  void Draw(const rex::gpu::OverlayDraw& draw) override;
  void EndBatch() override;
  void End() override;

 private:
  // A texture's data, created on the UI thread; its host texture is made on the renderer's thread when first
  // drawn. Shared by the ImmediateTexture the SDK owns and by the records that draw with it.
  struct TextureEntry {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;
    Diligent::RefCntAutoPtr<Diligent::ITexture> texture;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb;
  };
  struct Texture final : rex::gpu::OverlayTexture {
    Texture(uint32_t width, uint32_t height) : rex::gpu::OverlayTexture(width, height) {}
    std::shared_ptr<TextureEntry> data;
  };
  struct DrawCommand {
    uint32_t first_index = 0, index_count = 0;
    int32_t base_vertex = 0;
    std::shared_ptr<TextureEntry> texture;  // nullptr: color only
    bool scissor = false;
    float left = 0, top = 0, right = 0, bottom = 0;  // in the coordinate space
  };
  struct Frame {
    float width = 0, height = 0;  // the coordinate space
    std::vector<rex::gpu::OverlayVertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<DrawCommand> draws;
  };

  // The renderer's thread.
  bool Prepare(TextureEntry& texture);
  void Render(Diligent::IDeviceContext* context, Diligent::ITextureView* target, uint32_t width, uint32_t height,
              const Frame& frame);

  Diligent::IRenderDevice* device_ = nullptr;
  Diligent::RefCntAutoPtr<Diligent::IPipelineState> pipeline_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> constants_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> vertices_, indices_;
  uint32_t vertex_capacity_ = 0, index_capacity_ = 0;
  std::shared_ptr<TextureEntry> white_;  // for the draws without a texture
  // The SDK's ImGui draw data turned into this drawer's calls (Record).
  std::unique_ptr<rex::gpu::ImGuiOverlay> imgui_;
  Frame drawing_;  // the renderer's copy of the latest record

  // The UI thread.
  Frame recording_;
  uint32_t batch_vertex_base_ = 0, batch_index_base_ = 0;

  // Between the two.
  std::mutex mutex_;
  Frame published_;            // guarded by mutex_
  bool has_published_ = false;  // guarded by mutex_
};

}  // namespace native_x_renderer

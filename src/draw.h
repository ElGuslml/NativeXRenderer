// NativeXRenderer - guest draws on DiligentCore (internal).
//
// A draw call (DrawIndexedVertices, DrawVertices...) returns; the state tracker holds the GPU state the
// draw runs with (D12). DrawPath draws it on the host, as the SDK's Vulkan command processor does in
// IssueDraw, with the SDK's own pieces where they are backend-independent:
//   - shaders: the last microcode loaded, translated to SPIR-V by the SDK (shaders.h);
//   - primitives and indices: the SDK's PrimitiveProcessor (primitives.h);
//   - vertex and index data: the guest memory mirror (guest_memory.h), uploaded as pages change;
//   - viewport, scissor, depth and color normalization, system constants: the SDK's draw utilities and a
//     port of UpdateSystemConstantValues;
//   - fixed-function state: a DiligentCore pipeline (pipelines.h);
//   - textures: the SDK's TextureCache (guest_textures.h), resolved textures and placeholders (textures.h).
// Render targets are the host targets of the surfaces the D3D device has bound (targets.h).

#pragma once

#include "gpu/xenos/pipeline/shader/spirv_translator.h"
#include "sdk.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <thread>
#include <vector>

#include "Buffer.h"
#include "DeviceContext.h"
#include "internal.h"
#include "RefCntAutoPtr.hpp"
#include "TextureView.h"
#include "camera_vote.h"
#include "ao.h"
#include "motion.h"
#include "pipelines.h"
#include "scale.h"
#include "state.h"
#include "textures.h"
#include "texture_filter.h"

namespace rex::gpu {
class RegisterFile;
}  // namespace rex::gpu
namespace rex::memory {
class Memory;
}  // namespace rex::memory

namespace rex::gpu {
class DrawExtentEstimator;
}

namespace native_x_renderer {

class Device;
struct DrawContext;
class GuestMemory;
class GuestTextures;
class PipelineCache;
class PipelineStorage;
class Primitives;
class ResolvedTextures;
class ShaderCache;
class Textures;
struct HostTarget;
struct ResolvedTexture;

// The draw in the registers writes its first color target with a blend other than One, Zero, Add (the guest's
// RB_BLENDCONTROL; D69's host blend for alpha to coverage does not count): it shows what is behind it.
bool DrawBlendsRt0(const rex::xenos::RegisterFile& regs);
// The draw in the registers tests depth, writes none, and blends into its first color target: light beams, haze,
// particles, glows (D188, the ambient occlusion's copies). `untested` (D-next): one that tests no depth too (its test
// off or always): light volumes, flares, a full-screen haze.
bool DrawIsTranslucent(const rex::xenos::RegisterFile& regs, bool untested = false);

class DrawPath {
 public:
  DrawPath();
  ~DrawPath();

  // `registers`: the renderer's copy of the register file (D71), which outlives the draw path.
  // `storage`: where the shaders and pipelines are kept between runs, a path without extension (D42);
  // empty for none.
  // The guest's memory is the driver's (internal::Guest).
  bool Initialize(Device& device, rex::xenos::RegisterFile& registers, ResolvedTextures& resolved,
                  const RenderScale& scale, const std::filesystem::path& storage);

  // Guest memory a draw reads that the game may have reused since the draw was captured (D71): an inline draw's
  // vertices and indices, in the command buffer. `data` holds them as they were.
  struct Copy {
    uint32_t address = 0;  // GPU address
    const uint8_t* data = nullptr;
    uint32_t size = 0;
  };
  // Draws a finished draw call with its programs and the copies of its inline data. `targets`: the host targets
  // of the surfaces the device has bound (RT0-3, then depth), null where none. `tiled`: inside
  // BeginTiling/EndTiling, where the per-tile window registers are not in the tracker; the draw covers every tile
  // once, the targets being of their size (D60).
  // Whether it was drawn: not while a shader is translated or the pipeline compiles, nor with nothing to draw.
  bool Draw(const StateTracker::Program& vertex_program, const StateTracker::Program& pixel_program,
            std::span<const Copy> copies, const std::array<HostTarget*, 5>& targets, bool tiled);
  // D-next-13: whether the draw in the registers replaces every pixel of `target`, its only color target, with all its
  // components: one triangle, rectangle or quad over all of it, its vertex shader run on the CPU for its three or four
  // vertices (the SDK's DrawExtentEstimator), with no blending, no discarded pixels and no depth or stencil test
  // (`depth_bound`: a depth surface is bound). False when that is not certain.
  // `index`: the render target it is, when the draw has several.
  bool Overwrites(const StateTracker::Program& vertex_program, const StateTracker::Program& pixel_program,
                  std::span<const Copy> copies, const HostTarget& target, bool depth_bound, uint32_t index = 0);
  // D-next-14: right after Overwrites() said yes of a draw with a pixel shader the profile says is `filter`: the pass
  // that gives the same picture with fewer reads. False if what the draw reads or writes is not as that needs it.
  bool FilterPass(const FilterShader& filter, const HostTarget& target, TextureFilter::Pass& pass);
  // D-next-20: right after Overwrites() said yes of a draw with a pixel shader the profile says is `shader`: what it puts
  // back into `target`, the texture with the picture as big as it, and the one with the depth. False if what the draw reads
  // or writes is not as that needs it.
  struct Restore {
    ResolvedTexture* color = nullptr;
    ResolvedTexture* depth = nullptr;  // none without a depth
    bool swap_red_blue = false;        // the draw writes them the other way round than the texture's view has them
    float alpha = 1.0f;                // what it multiplies the alpha by
  };
  bool RestorePass(const RestoreShader& shader, const HostTarget& target, Restore& restore);

  // Uploads ahead (D98): a draw whose own requests copied (ending the render pass) calls `callback` before it
  // draws, which looks at the draws queued behind it: AddDrawRanges adds the guest memory ranges a draw reads as
  // vertices and indices, `regs` being its registers, if its vertex shader has been analyzed already (a new one is
  // analyzed at its draw); then UploadAhead requests them all at once, so that their copies are recorded with the
  // draw's own, and the draws find their data uploaded.
  void SetUploadAhead(void (*callback)()) { upload_ahead_ = callback; }
  // Whether it knew the draw's vertex shader and added its ranges.
  bool AddDrawRanges(const StateTracker::Program& vertex_program, const rex::xenos::RegisterFile& regs,
                     std::vector<std::pair<uint32_t, uint32_t>>& ranges);
  // D151: the next draw's vertex ranges were requested by its window (AddDrawRanges): it does not request them again.
  void SetRequestedAhead(bool requested) { requested_ahead_ = requested; }
  void UploadAhead(const std::vector<std::pair<uint32_t, uint32_t>>& ranges, uint32_t draws);
  // The window UploadAhead opened is over: the next command was not in it.
  void EndAheadWindow();

  // After the frame was presented. `view_continues`: the frame paused its main 3D view, which the next frame takes up
  // (D159): the draws matched for D48 stay this frame's, the next frame's are added to them, and they become the last
  // frame's together at the end of the frame the view ends in.
  void EndFrame(bool view_continues = false);
  // Something else bound render targets (a clear, a resolve, Present): the next draw binds its own again, sets
  // its viewport and scissor again (DiligentCore resets the viewport with the render targets, D81), and commits
  // its shader resources again (D82: the other work committed its own, or submitted the command buffer).
  void TargetsChanged() {
    bound_valid_ = false;
    viewport_valid_ = false;
    committed_ = nullptr;
  }
  // The address of a depth resolve whose words (D64) the draws since the last call read, 0 if none (D113).
  uint32_t TakePackedRead();
  // The next draws are a 2D layer kept at the game's aspect ratio (native_x_renderer::SetGameAspectBox, D43).
  void SetAspectBox(bool on) { aspect_box_ = on; }
  // The next draws are the main 3D view's (D47): those into targets of this guest size are shifted by the
  // jitter, in host pixels.
  // The depth range of the last jittered draw's viewport (z of the near plane, of the far plane): reversed
  // when near is above far, as in games that clear depth to 0.
  float jittered_z_min() const { return jittered_z_[0]; }
  float jittered_z_max() const { return jittered_z_[1]; }
  // The last draw's depth test and depth write, and whether it had a perspective matrix when it was looked for (a view
  // waited for): for D159's log of how a second frame's view starts.
  bool last_depth_test() const { return last_depth_test_; }
  bool last_depth_write() const { return last_depth_write_; }
  bool last_perspective() const { return last_perspective_; }
  // D161: the next draws come after this frame's jittered view, with its depth target bound; one of the jitter's size
  // that tests depth with a perspective matrix gets the view's jitter, brought from the scale of the view's targets to
  // its target's (last_jittered_after_view).
  void SetJitterAfterView(bool on) { jitter_after_view_ = on; }
  bool last_jittered_after_view() const { return last_jittered_after_view_; }
  void SetJitter(bool on, float x, float y, uint32_t guest_width, uint32_t guest_height) {
    jitter_on_ = on;
    jitter_[0] = x;
    jitter_[1] = y;
    jitter_size_[0] = guest_width;
    jitter_size_[1] = guest_height;
  }
  // The motion of objects that move on their own (D48, motion.h): the jittered draws that write depth are
  // matched with the last frame's, and those that moved are kept for DrawObjectMotion.
  void SetObjectMotion(bool on) { object_motion_on_ = on; }
  // The camera's reprojection by a vote of the same draws (D118, camera_vote.h): each offers the matrix its
  // world-view-projection gives from this frame's clip space to the last frame's.
  void SetCameraVote(bool on) { camera_vote_on_ = on; }
  // D178: the ambient occlusion's camera, from the view's start on: the first draw of the output's size that tests or
  // writes depth with a perspective matrix that is a camera a game draws with (AmbientOcclusion::CameraFromMatrix; the
  // view's first draw may be a backdrop's or a quad's). False until one is found in the view.
  void SetViewCameraWanted(bool on) { view_camera_wanted_ = on; }
  bool view_camera(AmbientOcclusion::Camera& camera, float& z_min, float& z_max) const {
    if (!view_camera_found_) return false;
    camera = view_camera_;
    z_min = view_camera_z_[0];
    z_max = view_camera_z_[1];
    return true;
  }
  // D178: a mip level bias added to the samplers of a draw into a target of the output's size (the main 3D view's,
  // which the renderer only sets while that view is drawn), on top of the reduced targets' own (D49).
  void SetViewLodBias(float bias) { view_lod_bias_ = bias; }
  // The main 3D view found from the draws (D119): while waiting, the first draw into a target of the jitter's size that
  // writes depth with a perspective matrix in its vertex constants starts it (it and the next ones are jittered, as
  // after SetJitter(true), when `jitter`). With `testing_depth` (D159: a paused view's second frame), a draw that only
  // tests depth starts it too. TakeSceneStarted: whether a draw started it since the last call.
  void SetSceneStart(bool waiting, bool jitter, bool testing_depth = false) {
    waiting_for_scene_ = waiting;
    jitter_scene_ = jitter;
    scene_testing_depth_ = testing_depth;
  }
  bool TakeSceneStarted() {
    bool started = scene_started_;
    scene_started_ = false;
    return started;
  }
  // The perspective matrix of the draw that started it (column form: clip = m x position), its world-view-projection:
  // the camera's planes and field of view for frame generation (D124).
  const Mat4d& scene_start_matrix() const { return scene_start_matrix_; }
  // That draw's viewport depth range (the ambient occlusion's depth, D178).
  float scene_start_z_min() const { return scene_start_z_[0]; }
  float scene_start_z_max() const { return scene_start_z_[1]; }
  // The vote of the main view's draws since the last call (column form: last clip = r x this clip), and starts the
  // next. False when no draw offered one. The winner is also kept for DrawObjectMotion (D120).
  bool TakeCameraVote(Mat4d& reprojection, uint32_t& votes, uint32_t& offers) {
    bool voted = camera_vote_.Result(reprojection, votes, offers);
    camera_vote_.Begin();
    camera_winner_valid_ = voted;
    if (voted) camera_winner_ = reprojection;
    return voted;
  }
  // The next draw waits for its shaders' translation and its pipeline instead of being skipped (D101): a draw into
  // an offscreen target, which may be drawn once and resolved (a mask, a blurred copy of the scene).
  void SetWaitForPipelines(bool on, bool steady_pass) {
    wait_for_pipelines_ = on;
    steady_pass_ = steady_pass;
  }
  // The float constants that hold a texture's size (Profile::texture_size_constants, D93).
  void SetTextureSizeConstants(const Profile::TextureSizeConstant* constants, uint32_t count) {
    texture_size_constants_ = std::span(constants, count);
  }
  // The float constants that hold sample offsets in a texture's texels (Profile::texel_offset_constants, D143).
  void SetTexelOffsetConstants(const Profile::TexelOffsetConstants* constants, uint32_t count) {
    texel_offset_constants_ = std::span(constants, count);
  }
  // Draws the motion of the kept draws into `motion` (kMotionVectorFormat), where their depth equals
  // `depth`'s (the depth-stencil view of the main view's depth target), over the camera's motion. Returns
  // how many were drawn. Binds its own targets (the next draw binds its own again).
  uint32_t DrawObjectMotion(Diligent::ITextureView* motion, Diligent::ITextureView* depth);

  struct Stats {
    uint32_t draws = 0, drawn = 0, no_targets = 0, failed = 0;
    uint32_t translating = 0;  // skipped: a shader was still being translated (D34)
    uint32_t compiling = 0;    // skipped: their pipeline was still compiling (D28)
    // Draws that waited for their shaders or pipeline instead (D101), and how long.
    uint32_t waited = 0;
    double waited_ms = 0.0, max_waited_ms = 0.0;
    uint32_t steady_skipped = 0;  // D126: draws of passes drawn frame after frame skipped instead of waiting
    // Texture bindings: resolved, guest, placeholders, and placeholders for the other dimension's binding.
    uint32_t textures_resolved = 0, textures_guest = 0, textures_placeholder = 0, textures_other_dimension = 0;
    uint32_t copies = 0;  // buffer copies (guest memory pages, converted indices)
    uint32_t copies_without_barrier = 0;  // of the guest memory copies, those with no barrier before them (D149)
    // Texture and sampler variables set, and draws that committed their shader resources (D82); binding sets
    // created, and kept now (D111).
    uint32_t bindings_set = 0, committed = 0;
    uint32_t binding_sets_created = 0, binding_sets_kept = 0;
    // Inline draws whose data the game had reused by the time they were drawn, restored from their copy (D71).
    uint32_t inline_restored = 0;
    // Object motion (D48): main view draws matched with the last frame's, of those the ones that moved,
    // and their motion draws drawn; those that moved with the camera only, left to the camera's motion (D120).
    uint32_t motion_matched = 0, motion_moved = 0, motion_drawn = 0, motion_camera = 0;
    uint64_t uploaded_bytes = 0;
    uint64_t unchanged_bytes = 0;  // requested again, not copied: unchanged (D35)
    // Guest memory pages rewritten every frame, left unwatched: compared at each request (D97), how many now, and
    // the memory their copy on the CPU takes (D110).
    uint64_t unwatched_hashed_bytes = 0;
    uint32_t unwatched_pages = 0;
    uint64_t unwatched_copy_bytes = 0;
    // Uploads ahead (D98): the batches requested and the draws they covered.
    uint32_t ahead_batches = 0, ahead_draws = 0;
    // D146: draws whose pixel shader can be specialized, and those drawn with their specialized pipeline.
    uint32_t specializable = 0, specialized = 0;
    // Shader analyses and pipelines (render thread), translations with their host shaders (worker threads).
    internal::CreationTime analyses, translations, pipelines;
  };
  Stats TakeStats();
  // Totals for the log.
  size_t shader_count() const;
  size_t pipeline_count() const;
  // D146: specialized pixel shaders and pipelines made so far.
  size_t specialized_shader_count() const;
  size_t specialized_pipeline_count() const;
  // Guest texture loads since the start.
  uint64_t texture_loads() const;
  uint64_t texture_loaded_bytes() const;
  uint64_t texture_loads_unchanged() const;
  uint64_t textures_unsupported() const;
  // Guest textures on the host now: count and bytes.
  uint64_t texture_count() const;
  uint64_t texture_host_bytes() const;
  // D181, for the log: the guest memory's watches since the last call (GuestMemory::TakeWatchStats) and the end of
  // the highest page ever uploaded into the mirror, in bytes.
  struct MemoryWatchStats {
    uint64_t invalidations = 0, invalidated_pages = 0, protections = 0, protected_pages = 0, highest_uploaded = 0;
  };
  MemoryWatchStats TakeMemoryWatchStats();

 private:
  bool requested_ahead_ = false;  // D151
  bool DrawInternal(const StateTracker::Program& vertex_program, const StateTracker::Program& pixel_program,
                    std::span<const Copy> copies, const std::array<HostTarget*, 5>& targets, bool tiled);
  // ShaderCache::Get and GetHostShader through the caches below (D81).
  rex::gpu::SPIRVShader* FindShader(rex::xenos::ShaderType type, const StateTracker::Program& program,
                                         bool* new_failure);
  Diligent::IShader* FindHostShader(rex::gpu::SPIRVShader& shader, uint64_t modification, bool& pending);
  // The stored shaders and pipelines (D42): read, then the pipelines created as their shaders get ready.
  void OpenStorage(const std::filesystem::path& storage);
  void PrepareStored();
  void SavePipelineCache();
  void FillSystemConstants(const DrawContext& draw);
  // D146: the pipeline the draw binds: its variant for the shaders specialized to the system constants just filled,
  // once compiled (requested on first use); the pipeline's own until then. Per stage (vertex, pixel; no pixel shader
  // in a draw that writes depth alone), the shader and its modification.
  Diligent::IPipelineState* ChoosePipeline(Pipeline& pipeline, const PipelineState& state,
                                           const std::array<rex::gpu::SPIRVShader*, 2>& shaders,
                                           const std::array<uint64_t, 2>& modifications);
  // Keeps a draw that moved for DrawObjectMotion (D48).
  struct MotionDraw;
  void KeepMotionDraw(rex::gpu::SPIRVShader& vertex_shader, uint64_t vertex_modification,
                      const PipelineState& state, const uint8_t* previous_constants,
                      const Diligent::Viewport& viewport, const Diligent::Rect& scissor,
                      Diligent::IBuffer* index_buffer, uint64_t index_offset, Diligent::VALUE_TYPE index_type,
                      uint32_t vertex_count, const Mat4d* reprojection);

  Device* device_ = nullptr;
  rex::xenos::RegisterFile* registers_ = nullptr;
  RenderScale scale_;  // D37
  bool aspect_box_ = false;  // D43
  bool wait_for_pipelines_ = false;  // D101
  bool steady_pass_ = false;         // D126
  bool jitter_on_ = false;   // D47
  float jitter_[2] = {};
  uint32_t jitter_size_[2] = {};
  float jittered_z_[2] = {0.0f, 1.0f};
  float view_jitter_scale_[2] = {};                                    // D161: the last jittered draw's target's scale
  bool jitter_after_view_ = false, last_jittered_after_view_ = false;  // D161
  bool last_depth_test_ = false, last_depth_write_ = false, last_perspective_ = false;  // D159's log
  ResolvedTextures* resolved_ = nullptr;  // watching memory_ (D70)
  std::unique_ptr<GuestMemory> memory_;
  std::unique_ptr<GuestTextures> guest_textures_;  // after memory_: destroyed first
  std::unique_ptr<Primitives> primitives_;
  std::unique_ptr<ShaderCache> shaders_;
  std::unique_ptr<PipelineCache> pipelines_;
  // The last draw's pipeline state and its pipeline (D139): consecutive draws mostly share it, and the cache's hash
  // and look-up were 2 % of the renderer thread. The cache never frees a pipeline.
  PipelineState last_state_{};
  Pipeline* last_pipeline_ = nullptr;
  // D146: the pipeline state object last bound: a switch between a pipeline and its variant commits the shader
  // resources again. Variants per pipeline at most (the rest draw with the pipeline's own).
  Diligent::IPipelineState* bound_pso_ = nullptr;
  static constexpr size_t kMaxVariants = 16;
  // The last draw's texture look-ups (D139): its binding set and, in the system constants, its textures' swizzles,
  // signs and scales, kept for a next draw with its pipeline, the same words in the used fetch constants, the same
  // sampler bias and anisotropic override, while the look-ups' generation (Textures::Generation, changed at every
  // frame) is unchanged. Two draws in three in Kameo; each looked up some eight views and as many samplers.
  struct TextureMemo {
    const Pipeline* pipeline = nullptr;
    BindingSet* set = nullptr;
    uint64_t generation = 0;
    uint32_t used_mask = 0;
    float lod_bias = 0.0f;
    int32_t anisotropic = 0;
    std::array<std::array<uint32_t, 6>, 32> fetch{};  // the used ones
    Textures::DrawRecord record;
  } texture_memo_;
  std::unique_ptr<Textures> textures_;
  // Kept between runs (D42).
  std::unique_ptr<PipelineStorage> storage_;
  struct Stored {
    rex::gpu::SPIRVShader* vertex_shader;
    uint64_t vertex_modification;
    rex::gpu::SPIRVShader* pixel_shader;
    uint64_t pixel_modification;
    PipelineState state;
  };
  std::vector<Stored> stored_;  // stored pipelines not created yet
  uint32_t stored_total_ = 0;
  std::chrono::steady_clock::time_point stored_start_;
  Diligent::RefCntAutoPtr<Diligent::IPipelineStateCache> pipeline_cache_;
  std::filesystem::path pipeline_cache_path_;
  uint32_t pipelines_unsaved_ = 0;   // created since the pipeline cache was last saved
  uint32_t frames_since_created_ = 0;
  uint32_t frames_since_saved_ = UINT32_MAX / 2;  // the first save does not wait (D52)
  // The pipeline cache is saved on a thread of its own: tens of MB that the driver serializes and that are
  // written to disk took 30-80 ms on the render thread (D45).
  std::thread save_thread_;
  std::atomic<bool> saving_{false};
  std::atomic<bool> save_failed_{false};
  Diligent::RefCntAutoPtr<Diligent::IBuffer> system_constants_buffer_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> bool_loop_constants_buffer_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> fetch_constants_buffer_;
  // Object motion (D48) and the camera vote (D118).
  bool object_motion_on_ = false;
  bool camera_vote_on_ = false;
  CameraVote camera_vote_;
  bool waiting_for_scene_ = false, jitter_scene_ = false, scene_started_ = false;  // D119
  bool scene_testing_depth_ = false;                                               // D159
  Mat4d scene_start_matrix_{};
  float scene_start_z_[2] = {0.0f, 1.0f};
  float view_lod_bias_ = 0.0f;  // D178
  bool view_camera_wanted_ = false, view_camera_found_ = false;  // D178
  AmbientOcclusion::Camera view_camera_{};
  float view_camera_z_[2] = {0.0f, 1.0f};
  // The last vote's winner, the camera's reprojection (D120).
  bool camera_winner_valid_ = false;
  Mat4d camera_winner_{};
  std::span<const Profile::TextureSizeConstant> texture_size_constants_;
  std::span<const Profile::TexelOffsetConstants> texel_offset_constants_;
  // native_x_renderer_alpha_to_coverage (D69, D114): blended by the alpha on surfaces the game draws with MSAA
  // (`msaa`), at 1x (`one`); else the shader's dither.
  struct {
    bool msaa = true, one = false;
  } alpha_to_coverage_blend_;
  ObjectMotion object_motion_;
  Diligent::RefCntAutoPtr<Diligent::IShader> motion_pixel_shader_;  // created on first use
  bool motion_pixel_shader_failed_ = false;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> motion_constants_buffer_;
  std::vector<uint8_t> vertex_constants_;  // this draw's vertex shader float constants, packed
  std::vector<uint8_t> vertex_registers_;  // the registers they come from
  std::vector<MotionDraw> motion_draws_;
  std::vector<uint8_t> motion_data_;  // their constants
  // Kept between draws, as the SDK does: some fields are written only when they apply.
  rex::gpu::SPIRVShaderTranslator::SystemConstants system_constants_{};
  // The render targets the last draw bound (RT0-3, depth), so that a draw with the same ones does not
  // bind them again: DiligentCore puts a barrier after every transition out of a writable state, even to
  // the same state, and the barrier ends the render pass (D30).
  std::array<Diligent::ITextureView*, 5> bound_{};
  uint32_t bound_count_ = 0;
  bool bound_valid_ = false;
  // The pipeline whose shader resources the last draw committed (D82): a draw with the same pipeline and the
  // same textures and samplers draws with them, unless the render targets changed since (TargetsChanged, the
  // draw path's own binds) or one of its textures is no longer readable. With binding sets (D111), the set.
  const void* committed_ = nullptr;
  // A draw's textures and samplers as its binding set lists them (D111), kept to reuse the memory; whether the
  // binding sets went over their limit once.
  std::vector<Diligent::IDeviceObject*> binding_objects_;
  bool many_sets_logged_ = false;
  // What the draws look up again and again (D81), direct-mapped, only what was found: the analyzed shader by its
  // microcode's hash and type (ShaderCache's map), the host shader of a translation by the shader and its
  // modification (the shader's translations, then ShaderCache's map; kept once ready, which they stay).
  struct ShaderEntry {
    uint64_t hash = 0;
    uint32_t type = UINT32_MAX;
    rex::gpu::SPIRVShader* shader = nullptr;
  };
  std::array<ShaderEntry, 256> shader_entries_{};
  std::unique_ptr<rex::gpu::DrawExtentEstimator> extent_estimator_;  // D-next-13
  void (*upload_ahead_)() = nullptr;  // D98
  struct HostShaderEntry {
    const rex::gpu::SPIRVShader* shader = nullptr;
    uint64_t modification = 0;
    Diligent::IShader* host = nullptr;
  };
  std::array<HostShaderEntry, 1024> host_shader_entries_{};
  // The viewport and scissor the last draw set: a draw with the same ones does not set them again while the
  // render targets stay bound (D81). DiligentCore records both into the command buffer on every call.
  Diligent::Viewport viewport_{};
  Diligent::Rect scissor_{};
  bool viewport_valid_ = false;
  // The bool/loop constants last uploaded, and in which frame: the same ones are not uploaded again within the
  // frame (a dynamic buffer keeps its data until the frame ends, D81). Object motion's draws upload their own into
  // the same buffer.
  std::array<uint8_t, (8 + 32) * 4> uploaded_bool_loop_{};
  uint64_t uploaded_frame_ = UINT64_MAX;
  Stats stats_;
};

}  // namespace native_x_renderer

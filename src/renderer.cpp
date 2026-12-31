// NativeXRenderer - the renderer.
//
// With --native_x_renderer=true (read once, at startup), NativeXRenderer draws the game instead of the SDK's
// Xenos emulation:
//   - the SDK's command processor keeps executing the game's command buffer for synchronization only
//     (the SDK's recomp change 27: fences, interrupts, swaps, queries with fake sample counts), and
//     draws nothing on the host;
//   - the SDK's presenter is detached from the game's window, and NativeXRenderer presents there through
//     its own DiligentCore (Vulkan) swap chain. The SDK's ImGui overlays (its dialogs) are drawn over the frame
//     there (overlay.h, D75).
//
// Every D3D call is captured on the game's render thread, after the original ran, in the game's order, from
// the call's arguments and the state tracker (state.h), into a command (commands.h); the renderer's own thread
// runs the commands (D71): render targets, clears, resolves and presenting here, draws in draw.cpp. With
// native_x_renderer_thread off, each command runs right away on the game's thread.

#include "renderer.h"
#include "sdk.h"
#include "settings.h"

#include "aa.h"
#include "ao.h"
#include "upscaler.h"
#include "framegen.h"
#include "overlay_motion.h"
#include "blit.h"
#include "commands.h"
#include "device.h"
#include "draw.h"
#include "gamma.h"
#include "overlay.h"
#include "queries.h"
#include "scaling.h"
#include "internal.h"
#include "machine.h"
#include "state.h"
#include "targets.h"

#include <rex/xenos/texture.h>
#include <rex/xenos/register.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/context.h>
#include "gpu_hooks.h"
#include <rex/ui/window.h>

#include "GraphicsAccessories.hpp"
#include "Query.h"
#include "RenderDeviceVk.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <xxhash.h>

#if defined(_M_X64) || defined(__x86_64__)
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <x86intrin.h>
#endif
#endif


namespace native_x_renderer::renderer {
namespace {

using namespace internal;
using namespace Diligent;

constexpr uint32_t kRbCopyDestInfo = 0x231B;
constexpr uint32_t kRbDepthClear = 0x231D;

const Profile* g_profile = nullptr;
std::unique_ptr<Device> g_device;
RenderTargets g_targets;
// The order of the writes to host targets: each draw or clear stamps the targets it writes (D95).
uint64_t g_target_writes = 0;

// D126: a target the game has drawn into on more than this many frames, each at most kSteadyPassGap frames after the
// one before, holds a pass that it draws frame after frame. Frames, not time: such passes follow the game's frames.
constexpr uint32_t kSteadyPassFrames = 16;
constexpr uint32_t kSteadyPassGap = 4;
ResolvedTextures g_resolved;
Blitter g_blit;
TextureFilter g_filter;  // D-next-14
// The SDK's dialogs over the presented frame (D75). Never destroyed: the runtime's ImGuiDrawer keeps a pointer.
Overlay& g_overlay = *new Overlay;
DisplayGamma g_gamma;  // the guest's display gamma ramp, applied when presenting (D36)
Scaling g_scaling;     // the image scaled into the window by FSR 1 or NIS, and sharpened (D115)
Antialiasing g_aa;     // on the finished scene (D41)
bool g_scene_antialiased = false;  // this frame's scene copy antialiased already (Profile::scene_resolve_once, D94)
// Copies of the scene's size left without antialiasing since the last log: in the middle of the scene (the profile's
// skipped outer callers, D185) and after the frame's first (scene_resolve_once, D94).
uint64_t g_aa_skipped_mid_scene = 0, g_aa_skipped_once = 0;
Upscaler g_upscaler;   // NVIDIA DLSS (Phase 5, D46)
// D174: the main 3D view at native_x_renderer_scene_scale, scaled up at the upscale point by a spatial filter (FSR 1,
// NIS or bilinear) through the reduced targets DLSS uses (D49, D121), without jitter or motion vectors. Where the
// upscale point is the copy the antialiasing takes (the profile's scene_resolve_caller), the reduced image is
// antialiased before the filter instead (AMD's order for FSR 1), and that copy is not antialiased again
// (g_scene_aa_before_upscale, for ExecuteResolve's copy).
bool g_spatial = false;
Scaling g_scene_scaling;
Antialiasing g_scene_aa;  // on only where it takes the scene copy's antialiasing
bool g_scene_aa_before_upscale = false;
uint32_t g_scene_scaled = 0;  // applications since the last stats line
// Ambient occlusion of our own on the main 3D view (D178).
bool g_ao = false;
AmbientOcclusion g_ambient_occlusion;
uint32_t g_ao_applied = 0, g_ao_no_camera = 0;  // since the last stats line
// D191: a solid draw (no blend) wrote the view's depth; for a view over two frames (D159), its first frame's; views left
// without the occlusion for want of one, since the stats line.
bool g_ao_solid_depth = false, g_paused_solid_depth = false;
uint32_t g_ao_no_solid = 0;
// D188: the view's surfaces copied in this view, a depth-writing draw into it since the last copy, its copies; since
// the stats line, the copies.
bool g_ao_surfaces_copied = false, g_ao_solid_since_copy = false;
uint32_t g_ao_copies_in_view = 0, g_ao_copies = 0;
// D-next: since the stats line, the copies taken before a blended draw that tests no depth, and such draws that came
// after a depth-writing one with no copy before them (native_x_renderer_ao_spare_untested off).
uint32_t g_ao_untested_copies = 0, g_ao_untested_left = 0;
// D-next-2: the occlusion applied at this view's first copy, a depth-writing draw into the view since; since the stats
// line, the views applied at their copy, and of those the ones whose end applied nothing (nothing solid since) and the
// ones whose end applied it where the depth changed.
bool g_ao_at_copy = false, g_ao_solid_since_at_copy = false;
uint32_t g_ao_applied_at_copy = 0, g_ao_end_skipped = 0, g_ao_end_after_copy = 0;
constexpr uint32_t kMaxAoCopiesInView = 32;
uint32_t g_ao_last_camera_used = 0;              // views with the last view's camera, since the stats line
bool g_ao_last_camera_valid = false;             // the last camera a view's draws gave, for a view without one
AmbientOcclusion::Camera g_ao_last_camera{};
float g_ao_last_z[2] = {0.0f, 1.0f};
uint32_t g_ao_frame = 0;                          // the noise's index with a temporal upscaler
// D178: the main 3D view's mip bias (native_x_renderer_texture_lod_bias, and native_x_renderer_upscaler_lod_bias with
// a temporal upscaler).
float g_view_lod_bias = 0.0f;
// Frame generation (D123): AMD's, and whether it is on; this frame's view inputs, taken at its end and prepared at
// Present, after the 2D layer's motion (D124) is drawn over them; whether the view ended this frame; the 2D layer's
// motion and its vertices' positions (a draw's).
FrameGeneration g_framegen;
bool g_frame_generation = false;
Upscaler::FrameInputs g_frame_inputs;
bool g_frame_inputs_valid = false;
bool g_view_ended = false;
OverlayMotion g_overlay_motion;
std::vector<float> g_overlay_positions;
OcclusionQueries g_queries;  // the guest's occlusion queries (D32)
bool g_queries_on = false;
// D192: Query GetData answers each use with its own count. On the game's D3D thread: each guest query object's last
// use (from 1) and the frame it was ended in; the frames ended so far; GetData's arguments, from its entry.
bool g_queries_per_use = false;
// D193: each query's end submits the commands so far (with g_queries_per_use); the submissions since the stats line.
bool g_queries_submitted = false;
uint32_t g_query_submits = 0;
struct QueryUse {
  uint64_t use = 0;
  uint32_t frame = 0;
};
std::unordered_map<uint32_t, QueryUse> g_query_uses;
uint64_t g_last_query_use = 0;
uint32_t g_game_frame = 0;
struct QueryGetDataCall {
  uint32_t query = 0, data = 0, size = 0;
  bool on = false;
};
thread_local QueryGetDataCall t_get_data;
RenderScale g_scale;  // host pixels per guest pixel (D37), per axis when filling the output (D43)
double g_aspect_factor = 1.0;  // g_scale.x / g_scale.y: how much wider the image is than the game's
bool g_aspect_box = false;     // the draws are a 2D layer kept at the game's aspect ratio (D43)
// DLSS or FSR 3.1 (D47, D49, D116): on when native_x_renderer_antialiasing is dlaa, a DLSS mode, fsr_native or an FSR
// mode, and the provider is available. Between BeginView with a matrix and EndViewGeometry the draws into targets of
// the game's output size are the main 3D view's: jittered, and their color and depth targets kept for the upscaler.
// With an upscaling mode those targets are the reduced ones (targets.h), at g_reduced_scale; EndViewGeometry brings
// them to the render scale.
bool g_temporal = false;
bool g_object_motion = false;  // D48, with DLSS or FSR 3.1
bool g_camera_vote = false;    // D118: the camera's reprojection from a vote of the main view's draws
// D119: the main 3D view found from the draws (no view hooks): from its first depth-writing draw of the output size
// with a perspective matrix to the profile's upscale_resolve_caller; then none again until the next Present.
bool g_auto_views = false;
bool g_auto_view_done = false;
// Whether the last frame's view reached the upscale point: only then is this frame's jittered (as King Kong's
// renderer does), so that a 3D scene that never gets there (GH Metallica's loading screen) is not shaken.
bool g_auto_upscaled_last_frame = false;
// The vote's results since the last stats line: applications with a vote, their offers and the top candidate's votes,
// and the difference from the view hook's reprojection where both were there (output pixels).
struct {
  uint32_t applications = 0, voted = 0, compared = 0;
  double offers = 0.0, votes = 0.0, difference = 0.0, max_difference = 0.0;
} g_vote_stats;
bool g_reduced = false;        // D49: the main 3D view at a lower scale
RenderScale g_reduced_scale;
// D121: with the views found from the draws, the view's first draw is known only once drawn, after its targets were
// chosen and cleared: the targets of the output size are the reduced ones from the frame's start when the last
// frame's view reached the upscale point (King Kong Recompiled's way), up to that point; a frame that does not reach
// it has them brought back at Present.
bool g_auto_reduced = false;
// D159: a game whose main 3D view spans two frames (Profile::view_pause_outer_caller, with the views found from the
// draws). Its first frame pauses the view at the copy the profile names: no upscaler there, the rest of that frame
// at the render scale (g_view_paused, and whether its targets were the reduced ones); the frame after it
// (g_pair_continues, from that Present to the next) starts with the same targets and jitter and takes the view up at
// its first perspective draw, up to the upscale point. The targets' scale is the frame start's only (no g_scene_view
// term in TargetFor): a pair is reduced or not as a whole. Pauses and applications since the last stats line.
bool g_pair_views = false;
bool g_view_paused = false;
bool g_paused_reduced = false;
bool g_pair_continues = false;
// The paused view's depth, for a second frame that draws nothing of the view (GH Warriors of Rock's menus, a shot
// without the band): its upscale point takes the view up there, its targets holding the restored scene.
bool g_paused_view = false;
GuestSurface g_paused_depth;
// D-next-2: frames since one paused its view; the ambient occlusion is not applied at a copy while views come in
// pairs (the second frame restores the first's scene, already occluded there, and would occlude it again).
uint32_t g_frames_since_pause = 1000;
constexpr uint32_t kAoAtCopyAfterPairs = 8;
// Frames in a row that paused their view, up to the last Present: at most two (GH Warriors of Rock's frame counter, set
// back, gives two first frames in a row), and a third ends the pair, so that D48's frame and the vote, which grow until
// the application, stay bounded while a game keeps pausing.
constexpr uint32_t kMaxPausedFrames = 2;
uint32_t g_paused_frames = 0;
struct {
  uint32_t paused = 0, resumed = 0, taken_up_at_copy = 0, single = 0;
  // How the second frames' views started: at a draw that wrote depth, at one that only tested it; the 3D draws (with a
  // perspective matrix) into the scene's targets with its depth bound before that, not jittered.
  uint32_t started_writing = 0, started_testing = 0, before = 0;
} g_pair_stats;
// D92: the shadow maps' scale, higher than the render scale when native_x_renderer_shadow_scale asks for it.
RenderScale g_shadow_scale;
bool g_shadow_scaled = false;
// D127: the profile's reduced copies of the screen at scale 1 (Profile::unscaled_screen_fractions), with a render
// scale above 1.
bool g_unscaled_fractions = false;
// D-next-11: Present shows the picture's first drawn row and column in place of those the game's full-screen draws do
// not reach (Profile::fill_screen_edge), with a render scale above 1.
bool g_fill_screen_edge = false;
// D175: a render scale below 1 (native_x_renderer_resolution_scale): only the targets of the game's output size are drawn
// at it; every smaller one (shadow maps, the screen effects' copies, reflections, luminance) at least at the game's
// own size, kNative's scale 1, and the shadow maps at least at 1.
bool g_below_guest = false;
constexpr double kLowestScale = 0.25;
// D137: resolves of 2_10_10_10_FLOAT targets keep their alpha at the host's precision (Profile::float_7e3_full_alpha).
bool g_float_7e3_full_alpha = false;
// D-next-13 (native_x_renderer_exchange_resolves): a resolve of a whole target gives its image to the destination, and a
// resolve's clears wait (HostTarget::content, pending_clear). Off with what reads the main view's targets at other times.
bool g_exchange_resolves = false;
// Since the stats line: images given, resolves that found their target's image in the destination already (the other
// tiles of a tiled pass), images copied back, clears that waited, and those done in the end.
struct {
  uint32_t given = 0, held = 0, returned = 0, clears = 0, cleared = 0;
} g_exchanges;
constexpr uint32_t kCopiesAfterReturn = 120;  // frames
// D-next-14 (native_x_renderer_fast_filters): the profile's filter shaders done by the library. Since the stats line: the
// draws done so, the reads of the game's shaders in them and those made, and the draws left to the game's shader.
bool g_fast_filters = false;
// D-next-20 (native_x_renderer_fast_restores): the profile's restore shaders done by the library. Since the stats line: the
// images given back, those copied, the depths left where they were, those copied, and the draws left to the game's shader.
bool g_fast_restores = false;
struct {
  uint32_t given = 0, copied = 0, depths_kept = 0, depths_copied = 0, left = 0;
} g_restores;
// The library put this depth back in one of the last frames, and nothing read its words (D64) since: a resolve into it does
// not write them.
constexpr uint32_t kRestoredFrames = 4;
// D-next-17 (native_x_renderer_submit_before_wait), and how long the frames lately waited for an image of the window.
bool g_submit_before_wait = false;
double g_recent_image_wait_ms = 0.0;
double g_last_image_wait_ms = 0.0;  // the last one, for DisplayQueueDrain (D-next-19)
struct {
  uint32_t passes = 0, game_taps = 0, taps = 0, left = 0;
} g_filter_stats;
bool g_scene_view = false;
std::array<float, 16> g_scene_view_projection{};
HostTarget* g_scene_color = nullptr;
HostTarget* g_scene_depth = nullptr;
GuestSurface g_scene_color_surface;
GuestSurface g_scene_depth_surface;  // D159: the paused view's depth, for its second frame
// D161 (Profile::jitter_after_view): after the upscale point, the draws that test depth against a jittered view's depth
// get its jitter; whether this frame's view was jittered, and those draws since the last stats line.
bool g_jitter_after_view = false;
bool g_view_jittered = false;
uint32_t g_jittered_after_view = 0;
// The reduced targets drawn or cleared in this view (D49), with their surfaces.
std::vector<std::pair<GuestSurface, HostTarget*>> g_reduced_used;
std::filesystem::path g_cache_root;  // the runtime's cache directory (D42)
std::unique_ptr<DrawPath> g_draw;  // created on the first draw (it needs the tracker's register file)
bool g_draw_failed = false;
bool g_tiling = false;  // between BeginTiling and EndTiling
// The size of a tiled pass's image, from BeginTiling's tile rectangles: the GPU draws the pass once per tile
// into a surface of one tile's size, NativeXRenderer once into targets of every tile's (D60).
uint32_t g_tiled_width = 0, g_tiled_height = 0;
// The largest tile's size: a surface bound in the pass that cannot hold it is not the pass's but a texture the game
// renders to in the middle of it, its draws predicated to one tile (Rock Band 2's album art and song list panels,
// D169).
uint32_t g_tile_width = 0, g_tile_height = 0;
// On the game's thread, inside BeginTiling: its own clear, captured after the BeginTiling command (D170).
bool g_in_begin_tiling = false;
// D171, on the game's thread: the GPU addresses of the textures resolved into since a TextureLock last read them back.
std::mutex g_unread_mutex;
std::unordered_set<uint32_t> g_unread_resolves;
uint32_t g_read_backs_logged = 0;  // on the renderer's thread
uint32_t g_frames_presented = 0;

// The renderer's thread (D71): the commands the game's thread captures, run in order.
CommandQueue g_queue;
// Presenting with the guest's swaps (D86): on; the swaps the command processor has executed (its observer, on
// its thread); the oldest swap a composed frame waits for (0: none); the last tag given at capture (the game's
// thread). The game's CPU runs a frame ahead of the command processor: a frame's swap executes after the next
// frame's Present has run, so up to two composed frames wait, each in an image of its own (three, one being
// composed), copied into the swap chain's back buffer when shown.
GpuHooks* g_graphics = nullptr;
bool g_present_with_swaps = false;
// Uploads ahead (D98): the draws to look ahead (native_x_renderer_upload_ahead, read once a frame), the registers
// the ranges come from as they will be at each queued command (the fetch constants and the index buffer's; the
// queued records applied to a copy, the rest of which is not read), the ranges gathered, and the command up to which
// the data has been requested.
int32_t g_upload_ahead = 0;
std::unique_ptr<rex::xenos::RegisterFile> g_ahead_registers;
std::vector<std::pair<uint32_t, uint32_t>> g_ahead_ranges;
uint64_t g_ahead_until = 0;
// D151: per command of the window (from g_ahead_first), whether its ranges were requested with it.
uint64_t g_ahead_first = 0;
std::vector<uint8_t> g_ahead_requested;
std::atomic<uint64_t> g_swaps_executed{0}, g_pending_swap{0};
uint64_t g_last_swap_tag = 0;
struct PendingFrame {
  uint64_t tag;
  uint32_t image;
  std::chrono::steady_clock::time_point since;
};
constexpr uint32_t kMaxPendingFrames = 2;
std::array<PendingFrame, kMaxPendingFrames> g_pending_frames{};
uint32_t g_pending_count = 0;
struct FrameImage {
  Diligent::RefCntAutoPtr<Diligent::ITexture> texture;
  Diligent::ITextureView *rtv = nullptr, *srv = nullptr;
};
std::array<FrameImage, kMaxPendingFrames + 1> g_frame_images;
uint32_t g_next_frame_image = 0;
// Frame generation (D123): the game's frame, composed; where the picture is in the window (PresentFrontBuffer's
// letterbox); the interval between the game's frames (for the log).
FrameImage g_frame_generation_image;
// The scene before the HUD (the profile's scene resolve, copied when it is resolved this frame) and its picture,
// composed as the frame is: FidelityFX takes the HUD from where the frame differs from it, and does not move it.
Diligent::RefCntAutoPtr<Diligent::ITexture> g_hudless_copy;
bool g_hudless_this_frame = false;
FrameImage g_hudless_image;
int32_t g_present_area[4] = {};
double g_game_frame_ms = 16.7;
std::chrono::steady_clock::time_point g_last_game_frame{};
// A composed frame not shown within this long (the command processor stopped) is shown.
constexpr auto kSwapTimeout = std::chrono::milliseconds(100);
// The game's hooks' commands (BeginView, EndViewGeometry, SetGameAspectBox), which may run on another thread than
// the D3D calls': kept here until the next D3D call's command (D140).
struct HookCommand {
  Command::Type type = Command::Type::kNone;
  bool on = false, has_matrix = false;
  std::array<float, 16> matrix{};
};
std::mutex g_hook_commands_mutex;
std::vector<HookCommand> g_hook_commands, g_hook_commands_taken;
std::atomic<bool> g_hook_commands_pending{false};
// The renderer's copy of the GPU registers, on its thread: what the draw path reads. The tracker's records
// are applied to it (D73).
std::unique_ptr<rex::xenos::RegisterFile> g_registers;
uint32_t g_captured = 0;  // commands captured since the last frame end, on the game's thread
// ResetTemporalHistory (D158): safe from any thread; the next command captured carries it to the renderer's thread
// (Command::reset_history), which holds it for the next application of DLSS or FSR 3.1 (Upscaler::RequestHistoryReset).
// That command decides which frame resets: asked for while the D3D thread still draws the frame before the cut, the
// reset is that frame's and the cut frame keeps the last shot, so the game asks on its D3D thread as the cut frame
// starts.
std::atomic<bool> g_history_reset_asked{false};

// The arguments of the outermost call in progress (the renderer acts when it returns).
struct Arguments {
  Call call{};
  std::array<uint32_t, 8> r{};  // r3..r10
  double f1 = 0;
  uint32_t lr = 0;  // the return address in the caller
  uint32_t outer_lr = 0;  // its caller's, for a Resolve when the profile checks it (D65, D159)
};
Arguments g_call;
uint32_t g_front_buffer = 0;  // the texture object Present was given this frame
// EndTiling with a destination (D167): render target 0 as the call found it, the surface its tile resolves read.
GuestSurface g_end_tiling_surface{};

// Per frame, for the log.
struct FrameStats {
  uint32_t clears = 0, resolves = 0, skipped_resolves = 0;
} g_stats;

// GPU time per frame: a duration query around each frame's commands (from one Present to the next), read
// when the query is reused, kQueries frames later. A query not finished by then is counted as late: the
// GPU is more than kQueries frames behind the CPU.
class FrameTimer {
 public:
  void Initialize(IRenderDevice* device) {
    if (device->GetDeviceInfo().Features.DurationQueries != DEVICE_FEATURE_STATE_ENABLED) return;
    for (auto& parts : queries_) {
      for (auto& query : parts) {
        QueryDesc desc;
        desc.Name = "NativeXRenderer frame time";
        desc.Type = QUERY_TYPE_DURATION;
        device->CreateQuery(desc, &query);
        if (!query) return;
      }
    }
    enabled_ = true;
  }
  void Begin(IDeviceContext* context) {
    if (!enabled_) return;
    if (pending_[index_]) {
      // Begin and End may run on the record thread (D154), Take on the renderer's.
      std::lock_guard<std::mutex> lock(mutex_);
      double ms = 0.0;
      bool read = true;
      for (uint32_t part = 0; part < pending_[index_]; ++part) {
        QueryDataDuration data;
        read = queries_[index_][part]->GetData(&data, sizeof(data), true) && data.Frequency && read;
        if (read) ms += double(data.Duration) * 1000.0 / double(data.Frequency);
      }
      if (read) {
        total_ms_ += ms;
        max_ms_ = std::max(max_ms_, ms);
        ++frames_;
        recent_ms_ = recent_ms_ > 0.0 ? recent_ms_ + (ms - recent_ms_) * 0.1 : ms;
      } else {
        ++late_;
      }
      pending_[index_] = 0;
    }
    context->BeginQuery(queries_[index_][0]);
    active_ = true;
  }
  // Around a wait in the middle of the frame, once at most (D-next-17): what the GPU does not work is not counted.
  void Pause(IDeviceContext* context) {
    if (active_ && !paused_ && !pending_[index_]) {
      context->EndQuery(queries_[index_][0]);
      pending_[index_] = 1;
      paused_ = true;
    }
  }
  void Resume(IDeviceContext* context) {
    if (paused_) context->BeginQuery(queries_[index_][1]);
    paused_ = false;
  }
  void End(IDeviceContext* context) {
    if (!active_) return;
    context->EndQuery(queries_[index_][pending_[index_]]);
    ++pending_[index_];
    index_ = (index_ + 1) % kQueries;
    active_ = false;
  }
  struct Result {
    double average_ms = 0, max_ms = 0;  // 0 if no frame was measured
    uint32_t frames = 0, late = 0;
  };
  // Since the last call.
  Result Take() {
    std::lock_guard<std::mutex> lock(mutex_);
    Result result{frames_ ? total_ms_ / frames_ : 0.0, max_ms_, frames_, late_};
    total_ms_ = max_ms_ = 0;
    frames_ = late_ = 0;
    return result;
  }
  // The GPU time of the frames read lately, the newest weighing most (D172); 0 before the first.
  double RecentMs() {
    std::lock_guard<std::mutex> lock(mutex_);
    return recent_ms_;
  }

 private:
  static constexpr uint32_t kQueries = 32;
  std::array<std::array<RefCntAutoPtr<IQuery>, 2>, kQueries> queries_;
  std::array<uint8_t, kQueries> pending_{};  // the parts of a frame's time ended and not read yet
  uint32_t index_ = 0;
  bool enabled_ = false, active_ = false, paused_ = false;
  double total_ms_ = 0, max_ms_ = 0, recent_ms_ = 0;
  uint32_t frames_ = 0, late_ = 0;
  std::mutex mutex_;
} g_timer;

// GPU time per kind of pass, for measuring (native_x_renderer_gpu_passes): a timestamp whenever what the renderer
// records changes (the draws' first target, the clears, a resolve, the antialiasing, the upscaler, the uploads, the
// present), read kFrames frames later. The time between two timestamps goes to the pass recorded between them. The
// timestamps are written at the bottom of the pipe, so a pass's time is from the end of the work before it to the end
// of its own: work that overlaps the next pass goes to that one.
class PassTimer {
 public:
  enum Kind : uint8_t {
    kFrameStart, kDraw, kClear, kResolve, kAntialiasing, kUpscaler, kUploads, kPresent, kMotion, kAmbientOcclusion
  };
  // A draw's flags in its key.
  static constexpr uint32_t kDepthOnly = 1, kReduced = 2, kShadow = 4, kNative = 8;
  // And where it is: rectangle lists (the game's 2D passes), in the main 3D view, after the view's upscale point.
  static constexpr uint32_t kRectangles = 16, kInView = 32, kAfterView = 64;

  void Initialize(IRenderDevice* device) {
    if (!GetSettings().gpu_passes.Get()) return;
    if (device->GetDeviceInfo().Features.TimestampQueries != DEVICE_FEATURE_STATE_ENABLED) {
      REXLOG_WARN("[native_x_renderer] native_x_renderer_gpu_passes: the device has no timestamp queries");
      return;
    }
    for (auto& frame : frames_) {
      frame.queries.resize(kMarks);
      frame.keys.resize(kMarks);
      for (auto& query : frame.queries) {
        QueryDesc desc;
        desc.Name = "NativeXRenderer pass time";
        desc.Type = QUERY_TYPE_TIMESTAMP;
        device->CreateQuery(desc, &query);
        if (!query) return;
      }
    }
    enabled_ = true;
    current_ = Key(kFrameStart);
    REXLOG_INFO("[native_x_renderer] GPU time per pass on (native_x_renderer_gpu_passes): up to {} timestamps a frame, "
                "read {} frames later; the DiligentCore calls recorded on the renderer's thread (no record thread, "
                "D154)",
                kMarks, kFrames);
  }
  // Off (the default), every call below returns before it touches the context or the timer's state. On, the record
  // thread is not started (ExecuteFrameEnd), so all of it runs on the renderer's thread.
  bool enabled() const { return enabled_; }
  uint32_t current() const { return current_; }

  // `detail`: a draw's pixel shader and target format, told apart in the log.
  uint32_t Key(Kind kind, uint32_t width = 0, uint32_t height = 0, uint32_t flags = 0, uint64_t detail = 0,
               uint32_t format = 0) {
    if (!enabled_) return 0;
    uint64_t packed = uint64_t(kind) << 56 | uint64_t(flags & 0xFF) << 48 | uint64_t(width & 0xFFFFFF) << 24 |
                      (height & 0xFFFFFF);
    auto it = keys_.find({packed, detail ^ (uint64_t(format) << 56)});
    if (it != keys_.end()) return it->second;
    static const char* const kNames[] = {"frame start", "draws", "clears", "resolve", "antialiasing", "upscaler",
                                         "uploads", "present", "upscaler's motion draws",
                                         "ambient occlusion"};
    std::string label = kNames[kind];
    if (width && height) label += std::format(" {}x{}", width, height);
    if (flags & kDepthOnly) label += " depth";
    if (flags & kReduced) label += " reduced";
    if (flags & kShadow) label += " shadow";
    if (flags & kNative) label += " native";
    if (flags & kRectangles) label += " rects";
    if (flags & kInView) label += " in-view";
    if (flags & kAfterView) label += " after-view";
    if (format) label += std::format(" {}", GetTextureFormatAttribs(TEXTURE_FORMAT(format)).Name);
    if (detail) label += std::format(" ps {:016x}", detail);
    uint32_t key = uint32_t(labels_.size());
    labels_.push_back(std::move(label));
    sums_.push_back(0.0);
    segments_.push_back(0);
    draws_.push_back(0);
    keys_.emplace(std::make_pair(packed, detail ^ (uint64_t(format) << 56)), key);
    return key;
  }
  void CountDraw() {
    if (enabled_) ++draws_[current_];
  }
  uint32_t DrawKey(const HostTarget* target, uint32_t where, uint64_t pixel_shader) {
    if (!enabled_) return 0;
    if (!target) return Key(kDraw, 0, 0, where);
    uint32_t flags = (target->depth ? kDepthOnly : 0) | (target->reduced ? kReduced : 0) |
                     (target->shadow ? kShadow : 0) | (target->native ? kNative : 0) | where;
    // The 2D passes of the output's size one by one, by their pixel shader.
    bool output = target->guest_width == g_profile->output_width && target->guest_height == g_profile->output_height;
    return Key(kDraw, target->width, target->height, flags, output && (where & kRectangles) ? pixel_shader : 0,
               uint32_t(target->format));
  }

  // What is recorded from here on: a timestamp ends the pass before when it changes.
  void Mark(IDeviceContext* context, uint32_t key) {
    if (!enabled_ || key == current_) return;
    Stamp(context);
    current_ = key;
  }
  // The frame being recorded is of the heavy kind: the upscaler was applied in it (the band frame of a split pair).
  void MarkHeavy() {
    if (enabled_) frames_[index_].heavy = true;
  }
  // Before the swap chain's Present: the frame's last timestamp (after the copy into the back buffer and the overlay),
  // with the frame's renderer CPU time and the time since the last frame's present command.
  void FrameEnd(IDeviceContext* context, double cpu_ms, double present_interval_ms) {
    if (!enabled_) return;
    Frame& frame = frames_[index_];
    frame.cpu_ms = cpu_ms;
    frame.present_interval_ms = present_interval_ms;
    Stamp(context, true);
    index_ = (index_ + 1) % kFrames;
  }
  // After it: the frame recorded kFrames frames ago is read, and the next frame's first timestamp written.
  void FrameBegin(IDeviceContext* context) {
    if (!enabled_) return;
    Frame& frame = frames_[index_];
    if (frame.count > 1) {
      bool read = true;
      uint64_t previous = 0, frequency = 0, first = 0;
      thread_local std::vector<double> times;
      times.assign(frame.count, 0.0);
      for (uint32_t i = 0; i < frame.count && read; ++i) {
        QueryDataTimestamp data;
        if (!frame.queries[i]->GetData(&data, sizeof(data), true) || !data.Frequency) {
          read = false;
          break;
        }
        frequency = data.Frequency;
        if (i) times[i] = double(data.Counter - previous) * 1000.0 / double(frequency);
        if (!i) first = data.Counter;
        previous = data.Counter;
      }
      if (read) {
        for (uint32_t i = 1; i < frame.count; ++i) {
          sums_[frame.keys[i]] += times[i];
          ++segments_[frame.keys[i]];
        }
        ++frames_read_;
        overflowed_ += frame.overflowed;
        // By kind of frame: its GPU time (first to last timestamp of its command buffer), its renderer CPU time, the
        // interval between the present commands; and the interval from its end on the GPU to the next frame's end.
        FrameKind& kind = kinds_[frame.heavy ? 1 : 0];
        double gpu = double(previous - first) * 1000.0 / double(frequency);
        ++kind.frames;
        kind.gpu += gpu;
        kind.gpu_max = std::max(kind.gpu_max, gpu);
        kind.cpu += frame.cpu_ms;
        if (frame.present_interval_ms > 0.0) {
          kind.present += frame.present_interval_ms;
          ++kind.presents;
        }
        if (last_end_ && previous > last_end_) {
          double interval = double(previous - last_end_) * 1000.0 / double(frequency);
          FrameKind& before = kinds_[last_heavy_ ? 1 : 0];
          ++before.completions;
          before.completion += interval;
          before.completion_squares += interval * interval;
        }
        last_end_ = previous;
        last_heavy_ = frame.heavy;
      } else {
        ++late_;
        last_end_ = 0;
      }
    } else {
      last_end_ = 0;
    }
    frame.count = 0;
    frame.overflowed = false;
    frame.heavy = false;
    current_ = Key(kFrameStart);
    Stamp(context);
  }

  // The log line since the last call: per frame, the measured total and the passes above 0.05 ms, largest first.
  std::string Take() {
    std::string text;
    if (!enabled_) return text;
    double n = std::max(1.0, double(frames_read_));
    double total = 0.0;
    std::vector<uint32_t> order;
    for (uint32_t k = 0; k < sums_.size(); ++k) {
      total += sums_[k];
      if (sums_[k] / n >= 0.05) order.push_back(k);
    }
    std::sort(order.begin(), order.end(), [this](uint32_t a, uint32_t b) { return sums_[a] > sums_[b]; });
    text = std::format("{} frames read ({} late, {} with too many passes), {:.2f} ms a frame measured:", frames_read_,
                       late_, overflowed_, total / n);
    for (uint32_t k : order) {
      text += std::format(" {} {:.2f} ({:.1f}x, {:.1f} draws);", labels_[k], sums_[k] / n, double(segments_[k]) / n,
                          double(draws_[k]) / n);
    }
    std::fill(sums_.begin(), sums_.end(), 0.0);
    std::fill(segments_.begin(), segments_.end(), 0);
    std::fill(draws_.begin(), draws_.end(), 0);
    frames_read_ = late_ = overflowed_ = 0;
    return text;
  }

  // The kinds of frame since the last call: heavy (the upscaler applied in it) and light (the rest).
  std::string TakeKinds() {
    std::string text;
    if (!enabled_) return text;
    const char* const names[] = {"light", "heavy (upscaler applied)"};
    for (int k = 1; k >= 0; --k) {
      FrameKind& kind = kinds_[k];
      double n = std::max(1.0, double(kind.frames));
      double c = std::max(1.0, double(kind.completions));
      double mean = kind.completion / c;
      double sd = std::sqrt(std::max(0.0, kind.completion_squares / c - mean * mean));
      text += std::format(" {} {} frames: GPU {:.2f} ms average, {:.2f} max; renderer CPU {:.2f}; present commands "
                          "{:.2f} ms apart; the next frame done on the GPU {:.2f} ms after it (sd {:.2f}, {} intervals);",
                          names[k], kind.frames, kind.gpu / n, kind.gpu_max, kind.cpu / n,
                          kind.presents ? kind.present / double(kind.presents) : 0.0, mean, sd, kind.completions);
      kind = {};
    }
    return text;
  }

 private:
  static constexpr uint32_t kFrames = 4;
  static constexpr uint32_t kMarks = 384;
  struct Frame {
    std::vector<RefCntAutoPtr<IQuery>> queries;
    std::vector<uint32_t> keys;  // keys[i]: the pass that ran up to timestamp i
    uint32_t count = 0;
    bool overflowed = false;
    bool heavy = false;
    double cpu_ms = 0.0, present_interval_ms = 0.0;
  };
  struct FrameKind {
    uint64_t frames = 0, presents = 0, completions = 0;
    double gpu = 0.0, gpu_max = 0.0, cpu = 0.0, present = 0.0, completion = 0.0, completion_squares = 0.0;
  };
  // The last slot is kept for the frame's end.
  void Stamp(IDeviceContext* context, bool end = false) {
    Frame& frame = frames_[index_];
    if (frame.count >= kMarks - (end ? 0 : 1)) {
      frame.overflowed = true;
      return;
    }
    context->EndQuery(frame.queries[frame.count]);
    frame.keys[frame.count] = current_;
    ++frame.count;
  }
  std::array<Frame, kFrames> frames_;
  uint32_t index_ = 0;
  uint32_t current_ = 0;
  bool enabled_ = false;
  std::map<std::pair<uint64_t, uint64_t>, uint32_t> keys_;
  std::vector<std::string> labels_;
  std::vector<double> sums_;
  std::vector<uint64_t> segments_, draws_;
  uint32_t frames_read_ = 0, late_ = 0, overflowed_ = 0;
  std::array<FrameKind, 2> kinds_;
  uint64_t last_end_ = 0;  // the last frame read's end on the GPU (its counter)
  bool last_heavy_ = false;
} g_passes;
// For the kinds of frame (with native_x_renderer_gpu_passes): the renderer CPU total at the last frame's end, and the
// time between the last two present commands as the renderer thread took them.
double g_kind_cpu_total = 0.0;
double g_present_command_interval = 0.0;
std::chrono::steady_clock::time_point g_last_present_command{};

// A pass within another (the upscaler or the antialiasing inside a resolve, the uploads inside a draw): its own key
// while it runs, the one before after it.
class PassScope {
 public:
  PassScope(PassTimer::Kind kind) {
    if (!g_passes.enabled()) return;
    on_ = true;
    saved_ = g_passes.current();
    g_passes.Mark(g_device->context(), g_passes.Key(kind));
  }
  ~PassScope() {
    if (on_) g_passes.Mark(g_device->context(), saved_);
  }

 private:
  bool on_ = false;
  uint32_t saved_ = 0;
};

// Frame pacing on the CPU side, for the log: time spent in the renderer (on the render thread, inside the
// game's D3D calls), time waiting for the GPU (Device::Present), interval between presents.
struct Pacing {
  using Clock = std::chrono::steady_clock;
  double renderer_ms = 0, wait_ms = 0, max_wait_ms = 0, interval_ms = 0, max_interval_ms = 0;
  double image_wait_ms = 0;  // for an image of the window (D-next-17); part of renderer_ms without the record thread
  uint64_t renderer_ticks = 0;  // RendererTime's, added to renderer_ms for the log (D139)
  uint32_t frames = 0;
  Clock::time_point last_present{};
  // With native_x_renderer_present_with_swaps (D86): frames shown at their swap; shown earlier because two
  // newer frames were waiting, or because the swap did not come in time; not shown (a newer one's swap had
  // executed too).
  uint32_t at_swap = 0, before_swap = 0, timed_out = 0, skipped = 0;
  // The interval between presents lately, the newest weighing most, kept across log lines (D172); 0 before the first.
  double recent_interval_ms = 0;
  // D181: the window's intervals one by one (its 99th percentile), and its frames in the game's main activity.
  std::vector<float> intervals;
  uint32_t main_frames = 0;

  static double Ms(Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }
} g_pacing;
// FinishPresent's fields of g_pacing are written on the record thread when Present runs there (D154).
std::mutex g_pacing_mutex;

// D181: the summary line's figures, for the frames presented while the game's main activity was on (SetMainActivity)
// and for all frames. Each frame interval goes into a histogram (0.1 ms bins up to 100 ms, the last bin the rest), so the
// lows come from every frame; the CPU, GPU and the rest from the 600-frame windows, a window being the main activity's
// when most of its frames were. Under g_pacing_mutex.
struct SummarySet {
  static constexpr uint32_t kBins = 1000;
  static constexpr double kBinMs = 0.1;
  uint64_t frames = 0;
  double interval_ms = 0.0, max_ms = 0.0;
  std::array<uint32_t, kBins + 1> bins{};
  uint64_t windows = 0, window_frames = 0, gpu_frames = 0;
  double renderer_ms = 0.0, record_ms = 0.0, gpu_ms = 0.0, process_ms = 0.0, wall_ms = 0.0;
  uint64_t not_shown = 0, skipped_for_pipelines = 0, texture_loads = 0, device_mb_peak = 0;

  void AddFrame(double ms) {
    ++frames;
    interval_ms += ms;
    max_ms = std::max(max_ms, ms);
    ++bins[std::min<uint32_t>(kBins, uint32_t(std::max(0.0, ms) / kBinMs))];
  }
  // The interval that a fraction q of the frames are no longer than (the bin's upper edge; the longest past the bins).
  double Percentile(double q) const {
    if (!frames) return 0.0;
    const uint64_t target = std::max<uint64_t>(1, uint64_t(std::ceil(q * double(frames))));
    uint64_t seen = 0;
    for (uint32_t b = 0; b < kBins; ++b) {
      seen += bins[b];
      if (seen >= target) return std::min(max_ms, double(b + 1) * kBinMs);
    }
    return max_ms;
  }
};
struct Summary {
  SummarySet main, all;
} g_summary;
// SetMainActivity's (D181), read at each Present.
std::atomic<bool> g_main_activity{false};

// Host objects created since the last log line: shader analyses and pipelines on the render thread,
// translations on worker threads (D34).
struct Creation {
  CreationTime analyses, translations, pipelines;
  uint64_t translating_draws = 0;  // skipped while a shader was translated (D34)
  uint64_t compiling_draws = 0;    // skipped while their pipeline compiled (D28)
  // Draws into offscreen targets that waited for their shaders and pipeline instead (D101), and how long.
  uint64_t waited_draws = 0;
  double waited_ms = 0.0, max_waited_ms = 0.0;
  uint32_t steady_skipped = 0;  // D126
} g_creation;

// Buffer copies (each ends the render pass) and guest memory uploads per frame, since the last log line.
struct Uploads {
  uint64_t frames = 0, copies = 0, max_copies = 0, uploaded_bytes = 0, unchanged_bytes = 0;
  uint64_t copies_without_barrier = 0;  // D149
  uint64_t unwatched_hashed_bytes = 0, unwatched_pages = 0;  // D97
  uint64_t unwatched_copy_bytes = 0;                         // D110
  uint64_t ahead_batches = 0, ahead_draws = 0;               // D98
} g_uploads;

// Object motion (D48) since the last log line: main view draws matched with the last frame's, those that
// moved, and their motion draws.
struct MotionCounts {
  uint64_t matched = 0, moved = 0, drawn = 0, max_drawn = 0, camera = 0;
} g_motion;

// The renderer's own time, read twice per command (D139): the processor's time stamp counter where there is one
// (invariant on the x86-64 processors Windows runs on), in place of the steady clock, whose two reads per draw were
// 2 % of the renderer thread. Converted to milliseconds with the rate the steady clock measures over the session.
uint64_t Ticks() {
#if defined(_M_X64) || defined(__x86_64__)
  return __rdtsc();
#else
  return uint64_t(Pacing::Clock::now().time_since_epoch().count());
#endif
}

const uint64_t g_start_ticks = Ticks();
const Pacing::Clock::time_point g_start_time = Pacing::Clock::now();

double MsPerTick() {
  uint64_t ticks = Ticks() - g_start_ticks;
  return ticks ? Pacing::Ms(Pacing::Clock::now() - g_start_time) / double(ticks) : 0.0;
}

class RendererTime {
 public:
  RendererTime() : start_(Ticks()) {}
  ~RendererTime() { g_pacing.renderer_ticks += Ticks() - start_; }

 private:
  uint64_t start_;
};

// A surface the device has bound (render targets 0-3, 4 the depth), as its object says: read on the game's
// thread when a call is captured.
GuestSurface ReadBoundSurface(const uint8_t* base, uint32_t device, uint32_t index) {
  const DeviceLayout& d = g_profile->device;
  const ObjectLayout& o = g_profile->objects;
  return index < 4 ? ReadSurface(base, Load32(base, device + d.render_targets + 4 * index), false, o)
                   : ReadSurface(base, Load32(base, device + d.depth_stencil), true, o);
}

// A bound surface as NativeXRenderer draws it: in a tiled pass, at the size of every tile (D60); one smaller than a
// tile at its own (D169).
GuestSurface Tiled(GuestSurface s) {
  if (g_tiling && s && s.width >= g_tile_width && s.height >= g_tile_height) {
    s.width = std::max(s.width, g_tiled_width);
    s.height = std::max(s.height, g_tiled_height);
  }
  return s;
}

float GuestFloat(const uint8_t* base, uint32_t address) { return LoadFloat(base, address); }

// <cache root>/native_x_renderer/<title id>: the stored shaders and pipelines of this game (D42).
std::filesystem::path StoragePath(uint32_t title_id) {
  if (g_cache_root.empty() || !GetSettings().pipeline_storage.Get()) return {};
  return g_cache_root / "native_x_renderer" / std::format("{:08X}", title_id);
}

// The host target a draw, a clear or a resolve uses for a guest surface: in the main 3D view, while DLSS
// draws it at a lower scale, the reduced one for the targets of the game's output size (D49); with a shadow scale,
// the shadow map's for a depth surface bound with no color surface (a draw's or a clear's binding) that is not of
// the game's output size, and from then on for that surface, except in a draw with a color surface, which gets the
// target at the render scale, of the same scale as the color's (D92). A clear of a shadow map gets its target
// whatever is bound: the XDK's ClearF clears depth through an aliased color surface (POTCAWE's). With the profile's
// unscaled_screen_fractions, a surface of the output size divided by a whole number is native, at scale 1 (D127).
// For a view over two frames (D159) the reduced targets are chosen at the frame's start only (g_auto_reduced): with the
// view's own term, a frame that started at the render scale had its view's first draw in the render scale's target and
// the next ones in reduced targets nobody had cleared that frame (D121's first view), and the second frame of a pair
// would draw the band into reduced targets without the stage it had just restored into the render scale's.
enum class Binding { kUnknown, kDepthOnly, kWithColor };

// A reduced copy of the screen (D127): the game's output size divided by a whole number of 2 or more on both axes,
// within a pixel (1280x720: 640x360, 427x240 or 426x240, 320x180, 160x90...).
bool IsScreenFraction(const GuestSurface& surface) {
  uint32_t width = g_profile->output_width, height = g_profile->output_height;
  if (!surface || !surface.width || !surface.height || surface.width * 2 > width || surface.height * 2 > height) {
    return false;
  }
  uint32_t divisor = (height + surface.height / 2) / surface.height;
  if (divisor < 2) return false;
  auto within = [divisor](uint32_t size, uint32_t output) {
    int64_t difference = int64_t(size) * divisor - int64_t(output);
    return difference > -int64_t(divisor) && difference < int64_t(divisor);
  };
  return within(surface.width, width) && within(surface.height, height);
}

Binding BindingOf(const Command& c) {
  bool color = c.surfaces[0] || c.surfaces[1] || c.surfaces[2] || c.surfaces[3];
  return color ? Binding::kWithColor : Binding::kDepthOnly;
}

HostTarget* TargetFor(const GuestSurface& surface, Binding binding = Binding::kUnknown) {
  bool output_size =
      surface && surface.width == g_profile->output_width && surface.height == g_profile->output_height;
  bool reduced = g_reduced && (g_auto_reduced || (g_scene_view && !g_pair_views)) && output_size;
  bool fraction = !output_size && g_profile->unscaled_screen_fractions && IsScreenFraction(surface);
  bool shadow = false;
  // A reduced copy of the screen is never a shadow map, also at the render scale 1, where D127 leaves it at that scale
  // (D144: GH Warriors of Rock's 640x360 depth pass, drawn with no color target).
  if (g_shadow_scaled && !fraction && surface && surface.depth && !output_size && binding != Binding::kWithColor) {
    shadow = g_targets.IsShadow(surface);
    if (!shadow && binding == Binding::kDepthOnly) {
      g_targets.MarkShadow(surface);
      shadow = true;
      REXLOG_INFO("[native_x_renderer] shadow map: the {}x{} depth surface at EDRAM base {} (pitch {}), drawn with no "
                  "color target, at the shadow scale {:.4f} (D92)",
                  surface.width, surface.height, surface.edram_base(), surface.pitch(), g_shadow_scale.x);
    }
  }
  // D175: below the game's resolution, every surface not of the output size at least at its guest size.
  bool native = (g_unscaled_fractions && fraction) || (g_below_guest && surface && !output_size && !shadow);
  using Kind = RenderTargets::Kind;
  HostTarget* target = g_targets.Get(
      surface, reduced ? Kind::kReduced : native ? Kind::kNative : shadow ? Kind::kShadow : Kind::kRender);
  auto same = [&](const auto& used) { return used.second == target; };
  if (reduced && target && std::none_of(g_reduced_used.begin(), g_reduced_used.end(), same)) {
    g_reduced_used.emplace_back(surface, target);
  }
  return target;
}

// Queues `op(IDeviceContext*)` on the record queue (record_queue.h): the DiligentCore work of the record stage.
template <typename Op>
void Record(Op&& op) {
  g_device->queue().Push(std::forward<Op>(op));
}

// The reduced targets of the view that ended, at the render scale for what follows (D49): the color DLSS
// upscaled (`upscaled`) is there already; the others are scaled, color filtered and depth nearest.
void PromoteReduced(const HostTarget* upscaled) {
  if (g_reduced_used.empty()) return;
  // D159: for a view over two frames, in the order they were last written, each with the depth resolve its words came
  // from (D113): the render scale's targets keep the reduced ones' order of writes. GH Warriors of Rock's second frame
  // restores its depth through a k_8_8_8_8 alias and then draws the band into the depth; its screen effects then draw
  // with that depth bound at the render scale, where an alias promoted after the depth was taken for a newer write of
  // it, and its scaled words for the depth.
  if (g_pair_views) {
    std::stable_sort(g_reduced_used.begin(), g_reduced_used.end(),
                     [](const auto& a, const auto& b) { return a.second->written < b.second->written; });
  }
  for (const auto& [surface, reduced] : g_reduced_used) {
    HostTarget* full = g_targets.Get(surface);
    // D160: the upscaler wrote its image into the full target (UpscaleScene's output), now newer than the reduced one,
    // for what finds a surface's newest write: a copy through an MSAA alias of it after the upscale point
    // (FindMsaaAlias) took the reduced target, the jittered image before DLSS.
    if (reduced == upscaled) {
      if (full) full->written = ++g_target_writes;
      continue;
    }
    if (!full || reduced->samples > 1) continue;
    full->depth_taken_by = 0;
    Blitter::Rect from{0, 0, reduced->width, reduced->height}, to{0, 0, full->width, full->height};
    Record([srv = reduced->srv, view = full->view, from, to,
            kind = reduced->depth ? Blitter::Source::kDepthToDepth : Blitter::Source::kColorScaled](
               IDeviceContext* context) { g_blit.Copy(context, srv, kind, from, view, to); });
    full->written = ++g_target_writes;
    if (g_pair_views) {
      full->words_from = reduced->words_from;
      full->words_from_resolve = reduced->words_from_resolve;
    }
  }
  g_reduced_used.clear();
  if (g_draw) g_draw->TargetsChanged();
}

// The frame's view state reset at its Present, on the renderer's thread, by both of ExecutePresent's paths: the one
// whose frame's end is an operation of the record thread (D155) and ExecutePresentSynced.
void ResetFrameView() {
  g_aspect_box = false;
  PromoteReduced(nullptr);  // a view without EndViewGeometry (D49)
  g_scene_view = false;
  // D159: a frame that paused its view (the first of a pair) hands the next one its jitter and the upscaler's frame,
  // unchanged, whether to jitter (the last pair's), and its targets' scale; the history then goes from one pair's
  // application to the next (Upscaler::Apply's frame before), the jitter changing once a pair. Other frames as before.
  bool paused = g_view_paused;
  g_view_paused = false;
  // One pause too many in a row: the pair given up, as a frame whose view did not reach the upscale point (the next
  // frame unjittered at the render scale, the history started again at the next application).
  if (paused && ++g_paused_frames > kMaxPausedFrames) {
    paused = false;
    g_auto_view_done = false;
  }
  if (!paused) g_paused_frames = 0;
  // D-next-2: frames since the last that paused its view (a pair's first), saturated.
  g_frames_since_pause = paused ? 0 : std::min<uint32_t>(g_frames_since_pause + 1, 1000);
  g_pair_continues = paused;
  if (!paused) g_auto_upscaled_last_frame = g_auto_view_done;
  g_auto_reduced = g_reduced && (paused ? g_paused_reduced : g_auto_view_done);
  g_view_ended = false;
  g_auto_view_done = false;
  g_scene_antialiased = false;
  g_scene_aa_before_upscale = false;
  g_view_jittered = false;
  if (g_temporal && !paused) g_upscaler.NextFrame();
}

// Called by a draw whose own requests copied, ending the render pass (D98): the draws queued behind it, up to the
// frame's end, have their vertex and index ranges requested now, at once, their copies recorded with the draw's. The
// game's thread has written their data before queueing them, and does not reuse it before the command processor's
// next signal, which waits for this thread; each draw still requests its own ranges when it runs, finding them
// uploaded. A resolve in between needs no stop: it writes the mirror on the GPU after these copies, and the pages a
// resolve made valid are not uploaded again. A draw that copies nothing costs nothing here: in games that upload
// little (GRAW, POTCAWE) a window at every draw, of the 2 or 3 draws queued behind it, cost more than it saved.
void UploadAhead() {
  if (g_upload_ahead <= 0 || !g_queue.threaded() || !g_draw) return;
  uint64_t index = g_queue.running_index();
  if (index + 1 < g_ahead_until) return;  // the next draws are in this window already
  const Command* next = g_queue.Peek(1);
  if (!next) return;
  PassScope pass(PassTimer::kUploads);
  if (!g_ahead_registers) g_ahead_registers = std::make_unique<rex::xenos::RegisterFile>();
  uint32_t* ahead_values = g_ahead_registers->values;
  const uint32_t* values = g_registers->values;
  constexpr uint32_t kFetch = rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0, kFetchCount = 32 * 6;
  std::memcpy(ahead_values + kFetch, values + kFetch, kFetchCount * sizeof(uint32_t));
  ahead_values[rg::XE_GPU_REG_VGT_DRAW_INITIATOR] = values[rg::XE_GPU_REG_VGT_DRAW_INITIATOR];
  ahead_values[rg::XE_GPU_REG_VGT_DMA_BASE] = values[rg::XE_GPU_REG_VGT_DMA_BASE];
  g_ahead_ranges.clear();
  g_ahead_first = index + 1;
  g_ahead_requested.clear();
  uint32_t draws = 0, ahead = 1;
  for (; next && draws < uint32_t(g_upload_ahead); next = g_queue.Peek(++ahead)) {
    if (next->type == Command::Type::kPresent || next->type == Command::Type::kFrameEnd) break;
    ApplyRecord(next->registers.data(), next->registers.size(), ahead_values);
    bool requested = false;
    if (next->type == Command::Type::kDraw && next->programs[0]) {
      requested = g_draw->AddDrawRanges(*next->programs[0], *g_ahead_registers, g_ahead_ranges);
      ++draws;
    }
    g_ahead_requested.push_back(requested);
  }
  g_ahead_until = index + ahead;
  g_draw->UploadAhead(g_ahead_ranges, draws);
}

Blitter::Rect HostRect(const RenderScale& scale, const Blitter::Rect& r);
void MakeCurrent(HostTarget* target);

// D113: a draw into a k_8_8_8_8 color surface at a depth surface's EDRAM base wrote 32-bit words where the depth
// surface's are, which on the console it then holds as its depth: Guitar Hero 5 restores the last frame's depth so,
// its depth resolve read as k_8_8_8_8 (D64) and drawn into such a color surface, each pixel from the other half of
// its EDRAM tile (a depth surface's tiles have their 40-sample halves swapped). Before the depth target is drawn
// with or resolved, the depth of a color target drawn there since its last write is copied into it: when that
// draw read a depth resolve's words, the resolve's own depth, pixel for pixel (the game's offset of 40 pixels is
// a fraction of a host pixel at most scales, and taking the words back would shift half the columns by a pixel);
// else the words, with the halves of each tile swapped back.
void CarryColorIntoDepth(const GuestSurface& surface, HostTarget* depth) {
  using Kind = RenderTargets::Kind;
  Kind kind = depth->reduced  ? Kind::kReduced
              : depth->shadow ? Kind::kShadow
              : depth->native ? Kind::kNative
                              : Kind::kRender;
  HostTarget* color = g_targets.FindColorOverDepth(surface, kind, depth->written);
  if (!color) return;
  MakeCurrent(color);
  MakeCurrent(depth);
  Blitter::Rect r{0, 0, std::min(color->guest_width, depth->guest_width),
                  std::min(color->guest_height, depth->guest_height)};
  ResolvedTexture* words = color->words_from ? g_resolved.FindNewest(color->words_from) : nullptr;
  bool resolved = words && words->last_resolve == color->words_from_resolve && words->srv && !words->shadow;
  if (resolved) {
    r.width = std::min(r.width, words->guest_width);
    r.height = std::min(r.height, words->guest_height);
    Record([srv = words->srv, view = depth->view, from = HostRect(words->scale, r),
            to = HostRect(depth->scale, r)](IDeviceContext* context) {
      g_blit.Copy(context, srv, Blitter::Source::kDepthToDepth, from, view, to);
    });
  } else {
    Blitter::Options options;
    options.depth_float24 = depth->depth_float24;
    options.tile_scale_x = color->scale.x;
    Record([srv = color->srv, view = depth->view, from = HostRect(color->scale, r), to = HostRect(depth->scale, r),
            options](IDeviceContext* context) {
      g_blit.Copy(context, srv, Blitter::Source::kPackedToDepth, from, view, to, options);
    });
  }
  depth->written = ++g_target_writes;
  depth->depth_taken_by = resolved && r.width == depth->guest_width && r.height == depth->guest_height &&
                                  words->width == depth->width && words->height == depth->height
                              ? words->last_resolve
                              : 0;
  if (g_draw) g_draw->TargetsChanged();
  static bool logged[2] = {};
  if (!logged[resolved]) {
    logged[resolved] = true;
    REXLOG_INFO("[native_x_renderer] the {}x{} depth at EDRAM base {} takes the words a {}x{} k_8_8_8_8 color target "
                "drawn at the same base wrote: {} (D113)",
                depth->guest_width, depth->guest_height, surface.edram_base(), color->guest_width,
                color->guest_height,
                resolved ? "the depth of the resolve those words were read from"
                         : "the words' depth, tile halves swapped");
  }
}

// D178: the main 3D view's camera for the ambient occlusion: from the first of the view's draws with a camera
// (DrawPath::view_camera; a view without one, a backdrop and quads only or a camera the checks reject, takes the last
// view's, whose planes and field of view a shot rarely changes), or the game's view hook's matrix. False: none.
bool AmbientOcclusionCamera(AmbientOcclusion::Camera& camera, float& z_min, float& z_max) {
  z_min = 0.0f;
  z_max = 1.0f;
  if (g_auto_views) {
    if (g_draw && g_draw->view_camera(camera, z_min, z_max)) {
      g_ao_last_camera = camera;
      g_ao_last_z[0] = z_min;
      g_ao_last_z[1] = z_max;
      g_ao_last_camera_valid = true;
      return true;
    }
    if (g_ao_last_camera_valid) {
      camera = g_ao_last_camera;
      z_min = g_ao_last_z[0];
      z_max = g_ao_last_z[1];
      ++g_ao_last_camera_used;
      return true;
    }
    return false;
  }
  // The hook's matrix is in rows (a row vector times it): its transpose is the column form.
  Mat4d m;
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) m[c * 4 + r] = double(g_scene_view_projection[r * 4 + c]);
  }
  return AmbientOcclusion::CameraFromMatrix(m, camera);
}

// D-next-20: a draw with one of the profile's restore shaders, done here. The picture: the texture's image given to the
// target, which leaves the texture the target's old one until the game resolves into it again; copied where the shader
// changes it (its alpha), or while something else reads the texture after (ResolvedTexture::unread_restores). The depth: where the resolve took it
// from, while nothing has been drawn into that target since, not even the clear that waits, which is then forgotten; else
// copied from the resolve, as D113 does. False, with nothing done, for the caller to draw.
bool RestoreTargets(const Command& c, const RestoreShader& shader, const DrawPath::Restore& restore,
                    const std::array<HostTarget*, 5>& targets) {
  using Kind = RenderTargets::Kind;
  HostTarget* color = targets[shader.color_target];
  HostTarget* words = restore.depth ? targets[shader.depth_target] : nullptr;
  HostTarget* depth = nullptr;
  if (words) {
    depth = g_targets.FindDepthUnderColor(Tiled(c.surfaces[shader.depth_target]),
                                          words->native ? Kind::kNative : Kind::kRender);
    if (!depth || depth->samples != 1 || depth->width != restore.depth->width || depth->height != restore.depth->height) {
      return false;
    }
  }
  const bool swapped = restore.color->red_blue_swapped != restore.swap_red_blue;
  HostTarget* holder = g_targets.HolderOf(restore.color->texture);
  if (holder && holder != color) MakeCurrent(holder);
  const Blitter::Rect all{0, 0, color->width, color->height};
  if (!swapped && restore.alpha == 1.0f && restore.color->unread_restores >= ResolvedTexture::kUnreadRestores &&
      restore.color->ExchangeImage(*color, false)) {
    restore.color->image_given_back = true;
    ++g_restores.given;
  } else {
    Blitter::Options options;
    options.swap_red_blue = restore.swap_red_blue;
    options.alpha_scale = restore.alpha;
    Record([srv = restore.color->srv, view = color->view, all, options](IDeviceContext* context) {
      g_blit.Copy(context, srv, Blitter::Source::kColorAlpha, all, view, all, options);
    });
    ++g_restores.copied;
  }
  restore.color->put_back = true;
  ++restore.color->unread_restores;
  g_resolved.Changed();  // so that a fetch of it is looked up again, and noted
  color->content.Release();
  color->pending_clear.on = false;
  color->words_from = 0;
  color->written = ++g_target_writes;
  if (depth) {
    words->content.Release();
    words->pending_clear.on = false;
    words->words_from = restore.depth->address;
    words->words_from_resolve = restore.depth->last_resolve;
    words->written = ++g_target_writes;
    if (depth->depth_taken_by == restore.depth->last_resolve) {
      depth->pending_clear.on = false;
      ++g_restores.depths_kept;
    } else {
      MakeCurrent(depth);  // the stencil
      Record([srv = restore.depth->srv, view = depth->view, all](IDeviceContext* context) {
        g_blit.Copy(context, srv, Blitter::Source::kDepthToDepth, all, view, all);
      });
      depth->depth_taken_by = restore.depth->last_resolve;
      ++g_restores.depths_copied;
    }
    depth->written = ++g_target_writes;
    if (!restore.depth->packed_read) restore.depth->read_packed = false;
    restore.depth->packed_read = false;
    restore.depth->restored_frame = g_frames_presented + 1;
  }
  g_draw->TargetsChanged();
  static bool logged = false;
  if (!logged) {
    logged = true;
    REXLOG_INFO("[native_x_renderer] the game's shader {:016x} puts back a {}x{} picture{}: done by the library (D-next-20)",
                shader.pixel_shader, color->guest_width, color->guest_height, depth ? " and its depth" : "");
  }
  return true;
}

void ExecuteDraw(const Command& c) {
  RendererTime time;
  if (!g_draw) {
    if (g_draw_failed) return;
    auto draw = std::make_unique<DrawPath>();
    if (!internal::Guest().memory ||
        !draw->Initialize(*g_device, *g_registers, g_resolved, g_scale, StoragePath(internal::Guest().title_id))) {
      REXLOG_ERROR("[native_x_renderer] could not set up the draw path; draws are skipped");
      g_draw_failed = true;
      return;
    }
    g_draw = std::move(draw);
    g_draw->SetUploadAhead(UploadAhead);
    g_draw->SetTextureSizeConstants(g_profile->texture_size_constants, g_profile->texture_size_constant_count);
    g_draw->SetTexelOffsetConstants(g_profile->texel_offset_constants, g_profile->texel_offset_constant_count);
  }
  std::array<HostTarget*, 5> targets;
  HostTarget* first_target = nullptr;
  for (uint32_t i = 0; i < 5; ++i) targets[i] = TargetFor(Tiled(c.surfaces[i]), BindingOf(c));
  std::array<DrawPath::Copy, 2> copies;
  for (uint32_t i = 0; i < c.copy_count; ++i) {
    copies[i] = {c.copies[i].address, c.data.data() + c.copies[i].offset, c.copies[i].size};
  }
  const StateTracker::Program& vertex_program = c.programs[0] ? *c.programs[0] : StateTracker::kNoProgram;
  const StateTracker::Program& pixel_program = c.programs[1] ? *c.programs[1] : StateTracker::kNoProgram;
  // D-next-20: a draw that only puts back what a resolve took.
  if (g_fast_restores && c.programs[1] && !g_tiling && !targets[4]) {
    for (const RestoreShader& shader : g_profile->restore_shaders) {
      if (!shader.pixel_shader || shader.pixel_shader != pixel_program.hash) continue;
      const std::span<const DrawPath::Copy> inline_copies(copies.data(), c.copy_count);
      bool whole = true;
      for (uint32_t i = 0; i < 4 && whole; ++i) {
        const bool written = i == shader.color_target || (shader.depth_fetch >= 0 && i == shader.depth_target);
        whole = written ? targets[i] && g_draw->Overwrites(vertex_program, pixel_program, inline_copies, *targets[i], false, i)
                        : !targets[i];
      }
      DrawPath::Restore restore;
      if (whole && g_draw->RestorePass(shader, *targets[shader.color_target], restore)) {
        if (g_passes.enabled()) {
          g_passes.Mark(g_device->context(), g_passes.DrawKey(targets[shader.color_target], PassTimer::kRectangles,
                                                              shader.pixel_shader));
          g_passes.CountDraw();
        }
        if (RestoreTargets(c, shader, restore, targets)) return;
      }
      ++g_restores.left;
    }
  }
  // D-next-13: what the targets hold brought into their images, but for a draw that replaces all of it. D-next-14: such a
  // draw with one of the profile's filter shaders is done by the library.
  bool overwrites = false;
  TextureFilter::Pass filter_pass;
  if (targets[0] && !targets[1] && !targets[2] && !targets[3] && !g_tiling) {
    const FilterShader* filter = nullptr;
    if (g_fast_filters && c.programs[1]) {
      for (const FilterShader& shader : g_profile->filter_shaders) {
        if (shader.pixel_shader && shader.pixel_shader == pixel_program.hash) filter = &shader;
      }
    }
    if (filter || !targets[0]->current()) {
      overwrites = g_draw->Overwrites(vertex_program, pixel_program, std::span(copies.data(), c.copy_count),
                                      *targets[0], targets[4] != nullptr);
    }
    if (filter) {
      if (overwrites && g_draw->FilterPass(*filter, *targets[0], filter_pass) &&
          g_filter.Prepare(filter_pass, targets[0]->format)) {
        ++g_filter_stats.passes;
        g_filter_stats.game_taps += filter->taps;
        g_filter_stats.taps += filter_pass.tap_count;
      } else {
        filter_pass.pipeline = nullptr;
        ++g_filter_stats.left;
      }
    }
  }
  for (uint32_t i = 0; i < 5; ++i) {
    if (targets[i] && !targets[i]->current() && !(i == 0 && overwrites)) MakeCurrent(targets[i]);
  }
  if (targets[4]) CarryColorIntoDepth(Tiled(c.surfaces[4]), targets[4]);
  for (uint32_t i = 0; i < 5; ++i) {
    if (targets[i]) targets[i]->written = ++g_target_writes;
    if (targets[i] && !first_target) first_target = targets[i];
  }
  if (targets[4]) {
    const auto control = g_registers->Get<rg::reg::RB_DEPTHCONTROL>();
    if ((control.z_enable && control.z_write_enable) || control.stencil_enable) targets[4]->depth_taken_by = 0;
  }
  if (g_passes.enabled()) {
    uint32_t primitive = g_registers->values[rg::XE_GPU_REG_VGT_DRAW_INITIATOR] & 0x3F;
    uint32_t where = (primitive == 8 ? PassTimer::kRectangles : 0) | (g_scene_view ? PassTimer::kInView : 0) |
                     (g_view_ended ? PassTimer::kAfterView : 0);
    g_passes.Mark(g_device->context(),
                  g_passes.DrawKey(first_target, where, c.programs[1] ? c.programs[1]->hash : 0));
    g_passes.CountDraw();
  }
  // D101: a draw into a target of another size than the game's output (the first color target, else depth) waits for
  // its pipeline. Such passes may be drawn once and resolved: GH Metallica's post-processing mask, drawn at the
  // career's first song load, showed garbage for the session when its draw was skipped on a first run.
  // D126: a pass drawn frame after frame does not: skipped, it mends itself as soon as the pipeline is ready, and a
  // pipeline can take the driver most of a second, which stopped the whole game.
  const bool offscreen = first_target && (first_target->guest_width != g_profile->output_width ||
                                          first_target->guest_height != g_profile->output_height);
  bool steady = false;
  if (offscreen) {
    if (first_target->drawn_frame != g_frames_presented) {
      const bool follows = g_frames_presented - first_target->drawn_frame <= kSteadyPassGap;
      first_target->drawn_frames = follows ? first_target->drawn_frames + 1 : 1;
      first_target->drawn_frame = g_frames_presented;
    }
    steady = first_target->drawn_frames > kSteadyPassFrames && GetSettings().skip_steady_passes.Get();
  }
  g_draw->SetWaitForPipelines(GetSettings().wait_offscreen_pipelines.Get() && offscreen && !steady, steady);
  g_draw->SetAspectBox(g_aspect_box);
  // The main view's draws: their targets kept for the upscaler, and jittered (a view found from the draws only after a
  // frame whose view reached the upscale point, D119). D174's spatial filter keeps the targets, without jitter.
  bool scene = g_scene_view && (g_temporal || g_spatial || g_ao || g_view_lod_bias != 0.0f);
  // D159's log: a draw of a second frame while its view is awaited.
  const bool awaiting_pair_view = g_pair_views && g_pair_continues && !g_scene_view && !g_auto_view_done;
  bool jitter = scene && g_temporal && (!g_auto_views || g_auto_upscaled_last_frame);
  g_draw->SetJitter(jitter, g_upscaler.jitter_x(), g_upscaler.jitter_y(), g_profile->output_width,
                    g_profile->output_height);
  // D159: a paused view goes on at the second frame's first perspective draw into the scene with its depth bound,
  // whether it writes depth or not (GH Warriors of Rock draws lights and sprites before the band that only test it).
  g_draw->SetSceneStart(g_auto_views && !g_scene_view && !g_auto_view_done, g_temporal && g_auto_upscaled_last_frame,
                        g_pair_continues);
  // D161: after this frame's jittered view reached the upscale point, with the view's depth bound.
  g_view_jittered = g_view_jittered || jitter;
  g_draw->SetJitterAfterView(g_jitter_after_view && g_view_ended && g_view_jittered && targets[4] &&
                             Tiled(c.surfaces[4]).object == g_scene_depth_surface.object);
  g_draw->SetObjectMotion(g_object_motion);
  // D174 and the ambient occlusion (D178): the view found from the draws needs their vertex constants, which the vote
  // keeps (it offers nothing without jitter).
  g_draw->SetCameraVote(g_camera_vote || ((g_spatial || g_ao || g_view_lod_bias != 0.0f) && g_auto_views));
  g_draw->SetViewLodBias(scene ? g_view_lod_bias : 0.0f);
  g_draw->SetViewCameraWanted(g_ao && g_auto_views);
  g_draw->TakePackedRead();
  // D188: before the view's first translucent draw into it, and the first after solid ones, its surfaces copied for the
  // ambient occlusion (each keeps its color from before any translucent draw over it). D-next: with
  // native_x_renderer_ao_spare_untested also before a blended draw that tests no depth (its depth target the view's, or
  // none bound); with it off, such a draw after a solid one is only counted for the log.
  if (g_ao && g_scene_view && (!g_ao_surfaces_copied || g_ao_solid_since_copy) &&
      g_ao_copies_in_view < kMaxAoCopiesInView && g_ambient_occlusion.settings().spare_translucent && g_scene_color &&
      g_scene_depth && targets[0] == g_scene_color && (targets[4] == g_scene_depth || !targets[4]) &&
      g_scene_color->srv && g_scene_depth->srv && g_scene_color->samples == 1 && g_scene_depth->samples == 1 &&
      g_scene_color->width == g_scene_depth->width && g_scene_color->height == g_scene_depth->height) {
    const bool tested = targets[4] == g_scene_depth && DrawIsTranslucent(*g_registers);
    const bool untested = !tested && DrawIsTranslucent(*g_registers, true);
    if (untested && !g_ambient_occlusion.settings().spare_untested) {
      ++g_ao_untested_left;
    } else if (tested || untested) {
      if (auto ao_targets = g_ambient_occlusion.TargetsFor(g_scene_color->width, g_scene_color->height)) {
        // D-next-2: at the view's first copy the occlusion applied to its color there, from the depth then, before the
        // translucent draws; not while an occlusion query is open (its full-screen composite would be counted).
        AmbientOcclusion::Camera camera;
        float z_min = 0.0f, z_max = 1.0f;
        // D191 holds here too: a view with no solid surface drawn yet gets none.
        const bool at_copy = !g_ao_surfaces_copied && g_ambient_occlusion.settings().at_copy && g_scene_color->view &&
                             g_ao_solid_depth &&
                             !(g_queries_on && g_queries.open()) &&
                             (!g_pair_views || (!g_pair_continues && g_frames_since_pause >= kAoAtCopyAfterPairs)) &&
                             AmbientOcclusionCamera(camera, z_min, z_max);
        if (at_copy) {
          PassScope pass(PassTimer::kAmbientOcclusion);
          Record([ao_targets, view = g_scene_color->view, srv = g_scene_color->srv, depth_srv = g_scene_depth->srv,
                  camera, z_min, z_max, frame = g_ao_frame++, temporal = g_temporal](IDeviceContext* context) {
            g_ambient_occlusion.CopySurfaces(context, *ao_targets, srv, depth_srv, true);
            g_ambient_occlusion.Apply(context, *ao_targets, view, srv, depth_srv, camera, z_min, z_max, frame,
                                      temporal, true);
            g_ambient_occlusion.KeepAppliedDepth(context, *ao_targets);
          });
          g_ao_at_copy = true;
          g_ao_solid_since_at_copy = false;
          ++g_ao_applied_at_copy;
        } else {
          Record([ao_targets, srv = g_scene_color->srv, depth_srv = g_scene_depth->srv,
                  first = !g_ao_surfaces_copied](IDeviceContext* context) {
            g_ambient_occlusion.CopySurfaces(context, *ao_targets, srv, depth_srv, first);
          });
        }
        g_draw->TargetsChanged();
        g_ao_surfaces_copied = true;
        g_ao_solid_since_copy = false;
        ++g_ao_copies_in_view;
        ++g_ao_copies;
        if (untested) ++g_ao_untested_copies;
      }
    }
  }
  // D191: whether this draw blends into its color (the guest's registers, before the draw changes any for itself).
  const bool blends_rt0 = g_ao && DrawBlendsRt0(*g_registers);
  {
    // D151: its vertex ranges requested with its window's.
    const uint64_t index = g_queue.running_index();
    g_draw->SetRequestedAhead(index < g_ahead_until && index >= g_ahead_first &&
                              index - g_ahead_first < g_ahead_requested.size() &&
                              g_ahead_requested[index - g_ahead_first]);
  }
  bool drawn = true;
  if (filter_pass.pipeline) {
    Record([pass = filter_pass, view = targets[0]->view, width = targets[0]->width,
            height = targets[0]->height](IDeviceContext* context) { g_filter.Draw(context, pass, view, width, height); });
    g_draw->TargetsChanged();
  } else {
    drawn = g_draw->Draw(vertex_program, pixel_program, std::span(copies.data(), c.copy_count), targets, g_tiling);
  }
  if (drawn && overwrites) {
    targets[0]->content.Release();
    targets[0]->pending_clear.on = false;
  }
  if (g_ao_surfaces_copied && g_scene_view && targets[0] == g_scene_color && g_draw->last_depth_write()) {
    g_ao_solid_since_copy = true;  // D188: the next translucent draw copies again
    if (g_ao_at_copy) g_ao_solid_since_at_copy = true;  // D-next-2: the view's end applies it where the depth changed
  }
  // D161: the draws given the view's jitter after the upscale point, and the first of each primitive type in the log,
  // to see which kinds of draw it takes (a 2D pass, a rectangle list, should never be among them).
  if (g_draw->last_jittered_after_view()) {
    ++g_jittered_after_view;
    static uint64_t logged_primitives = 0;
    uint32_t initiator = g_registers->values[rg::XE_GPU_REG_VGT_DRAW_INITIATOR];
    uint64_t primitive = uint64_t(1) << (initiator & 0x3F);
    if (!(logged_primitives & primitive)) {
      logged_primitives |= primitive;
      REXLOG_INFO("[native_x_renderer] the first draw of primitive {:#x} given the view's jitter after the upscale "
                  "point (D161): {} vertices, depth write {}",
                  initiator & 0x3F, initiator >> 16, g_draw->last_depth_write());
    }
  }
  // D113: which depth resolve's words the draw read, for a depth target at a color target's EDRAM.
  uint32_t packed = g_draw->TakePackedRead();
  const ResolvedTexture* words = packed ? g_resolved.FindNewest(packed) : nullptr;
  for (uint32_t i = 0; i < 4; ++i) {
    if (!targets[i]) continue;
    targets[i]->words_from = words ? packed : 0;
    targets[i]->words_from_resolve = words ? words->last_resolve : 0;
  }
  // D124: a draw of the 2D layer after the view, its inline vertices' positions (big-endian floats, x and y first) for
  // frame generation's motion; its kind: its shaders, vertex count, stride and primitive type.
  if (g_frame_generation && !g_present_with_swaps && g_profile->overlay_motion && g_view_ended && c.copy_count == 1 &&
      c.programs[0]) {
    uint32_t initiator = g_registers->values[rg::XE_GPU_REG_VGT_DRAW_INITIATOR];
    uint32_t primitive = initiator & 0x3F, count = initiator >> 16;
    const Command::Copy& copy = c.copies[0];
    uint32_t stride = count ? copy.size / count : 0;
    if (stride >= 8) {
      g_overlay_positions.resize(size_t(count) * 2);
      const uint8_t* data = c.data.data() + copy.offset;
      for (uint32_t i = 0; i < count * 2; ++i) {
        uint32_t word;
        std::memcpy(&word, data + size_t(i / 2) * stride + (i & 1) * 4, 4);
        word = rex::byte_swap(word);
        std::memcpy(&g_overlay_positions[i], &word, 4);
      }
      struct {
        uint64_t vertex_shader, pixel_shader;
        uint32_t count, stride, primitive, unused;
      } kind{c.programs[0]->hash, c.programs[1] ? c.programs[1]->hash : 0, count, stride, primitive, 0};
      g_overlay_motion.Add(XXH3_64bits(&kind, sizeof(kind)), c.programs[0]->hash, primitive, g_overlay_positions.data(),
                           count);
    }
  }
  if (g_auto_views && g_draw->TakeSceneStarted()) {  // D119: this draw started the main 3D view
    g_scene_view = scene = true;
    g_ao_surfaces_copied = g_ao_solid_since_copy = false;  // D188
    g_ao_at_copy = g_ao_solid_since_at_copy = false;       // D-next-2
    g_ao_copies_in_view = 0;
    g_ao_solid_depth = g_pair_continues && g_paused_solid_depth;  // D191: a paused view goes on with its first frame's
    g_scene_color = g_scene_depth = nullptr;
    if (awaiting_pair_view) {
      ++(g_draw->last_depth_write() ? g_pair_stats.started_writing : g_pair_stats.started_testing);
    }
  } else if (awaiting_pair_view && targets[0] && targets[4] && targets[0]->guest_width == g_profile->output_width &&
             targets[0]->guest_height == g_profile->output_height && g_draw->last_perspective()) {
    // D159: a 3D draw into the scene before the second frame's view started, so without the pair's jitter.
    ++g_pair_stats.before;
    static uint32_t logged = 0;
    if (logged < 3) {
      ++logged;
      uint32_t initiator = g_registers->values[rg::XE_GPU_REG_VGT_DRAW_INITIATOR];
      REXLOG_INFO("[native_x_renderer] a second frame's 3D draw into the scene before its view (D159, not jittered): "
                  "primitive {:#x}, {} vertices, depth test {}, depth write {}",
                  initiator & 0x3F, initiator >> 16, g_draw->last_depth_test(), g_draw->last_depth_write());
    }
  }
  if (scene && targets[0] && targets[0]->guest_width == g_profile->output_width &&
      targets[0]->guest_height == g_profile->output_height) {
    g_scene_color = targets[0];
    g_scene_color_surface = Tiled(c.surfaces[0]);
    if (targets[4]) {
      g_scene_depth = targets[4];
      g_scene_depth_surface = Tiled(c.surfaces[4]);
    }
  }
  // D191: a solid surface in the view's depth. Cards drawn with alpha blending that write depth over their whole
  // rectangle (The Beatles: Rock Band's menu, its band as flat silhouettes) are no surfaces to occlude one another.
  if (scene && !blends_rt0 && targets[4] && targets[4] == g_scene_depth && g_draw->last_depth_write()) {
    g_ao_solid_depth = true;
  }
}

// ClearF(dev, flags, rect, color*, Z (f1), stencil): bits 0-3 clear RT0-3, 0x10 depth, 0x20 stencil. The
// targets are the ones bound when ClearF ran, and the color what it pointed to then.
// A rectangle of guest pixels on a host target at its scale (the render scale, D37; the reduced one in an upscaled
// view, D49).
Blitter::Rect HostRect(const RenderScale& scale, const Blitter::Rect& r) {
  int32_t x0 = scale.HostX(r.x), y0 = scale.HostY(r.y);
  return Blitter::Rect{x0, y0, uint32_t(scale.HostX(int64_t(r.x) + r.width) - x0),
                       uint32_t(scale.HostY(int64_t(r.y) + r.height) - y0)};
}

// `r` (guest pixels) within the target, and whether it covers it whole.
bool ClipToTarget(const HostTarget& target, Blitter::Rect& r) {
  int32_t x1 = std::clamp(r.x, 0, int32_t(target.guest_width));
  int32_t y1 = std::clamp(r.y, 0, int32_t(target.guest_height));
  int32_t x2 = std::clamp(int32_t(int64_t(r.x) + r.width), x1, int32_t(target.guest_width));
  int32_t y2 = std::clamp(int32_t(int64_t(r.y) + r.height), y1, int32_t(target.guest_height));
  r = {x1, y1, uint32_t(x2 - x1), uint32_t(y2 - y1)};
  return x1 == 0 && y1 == 0 && r.width == target.guest_width && r.height == target.guest_height;
}

// The blitter's fills are single-sampled (D80): a multisampled target's part is not cleared, logged once.
bool FillableTarget(const HostTarget& target) {
  if (target.samples <= 1) return true;
  static bool logged = false;
  if (!logged) {
    logged = true;
    REXLOG_WARN("[native_x_renderer] a clear of part of a {}x{} target with {} samples was skipped: not supported",
                target.guest_width, target.guest_height, target.samples);
  }
  return false;
}

// D-next-13: brings what a target holds into its image: copied back from the texture a resolve gave the image to, then
// the clear that waited. Before anything reads the target, or draws or clears only a part of it.
void ClearColorRect(HostTarget* target, Blitter::Rect r, const float color[4]);
void ClearDepthStencilRect(HostTarget* target, Blitter::Rect r, bool depth, float z, bool stencil, uint8_t s);
void MakeCurrent(HostTarget* target) {
  if (!target || target->current()) return;
  PassScope pass(PassTimer::kResolve);
  if (target->content) {
    const Blitter::Rect all{0, 0, target->width, target->height};
    Record([content = target->content, all, view = target->view](IDeviceContext* context) {
      g_blit.Copy(context, content, Blitter::Source::kColor, all, view, all);
    });
    target->content.Release();
    target->copies_until[target->content_address] = g_frames_presented + kCopiesAfterReturn;
    ++g_exchanges.returned;
    if (g_draw) g_draw->TargetsChanged();
  }
  if (const HostTarget::PendingClear clear = std::exchange(target->pending_clear, {}); clear.on) {
    // The clear was written when the game asked for it: the order of the writes (D95, D113) stays.
    const uint64_t written = target->written;
    const Blitter::Rect r{clear.x, clear.y, clear.width, clear.height};
    if (target->depth) {
      ClearDepthStencilRect(target, r, true, clear.z, true, clear.stencil);
    } else {
      ClearColorRect(target, r, clear.color.data());
    }
    target->written = written;
    ++g_exchanges.cleared;
  }
}

// D-next-13: a resolve's clear of a target's rectangle (guest pixels), of its color or of its depth and stencil, left for
// MakeCurrent. The clears of a tiled pass's tiles, one beside the other with the same value, are one; one of the whole
// target makes what it held unnecessary.
void DeferClear(HostTarget* target, Blitter::Rect r, HostTarget::PendingClear clear) {
  bool whole = ClipToTarget(*target, r);
  if (!r.width || !r.height) return;
  const HostTarget::PendingClear& pending = target->pending_clear;
  if (pending.on && !whole) {
    const bool same = pending.color == clear.color && pending.z == clear.z && pending.stencil == clear.stencil;
    const int32_t right = pending.x + int32_t(pending.width), bottom = pending.y + int32_t(pending.height);
    if (same && pending.y == r.y && pending.height == r.height && (right == r.x || r.x + int32_t(r.width) == pending.x)) {
      r = {std::min(pending.x, r.x), r.y, pending.width + r.width, r.height};
    } else if (same && pending.x == r.x && pending.width == r.width &&
               (bottom == r.y || r.y + int32_t(r.height) == pending.y)) {
      r = {r.x, std::min(pending.y, r.y), r.width, pending.height + r.height};
    } else {
      MakeCurrent(target);
    }
    whole = ClipToTarget(*target, r);
  }
  if (whole) target->content.Release();
  clear.on = true;
  clear.x = r.x, clear.y = r.y, clear.width = r.width, clear.height = r.height;
  target->pending_clear = clear;
  target->written = ++g_target_writes;
  ++g_exchanges.clears;
}

// Clears a color target's rectangle (guest pixels, within it): the whole target through DiligentCore, a part of it
// filled by the blitter (D80).
void ClearColorRect(HostTarget* target, Blitter::Rect r, const float color[4]) {
  const std::array<float, 4> rgba{color[0], color[1], color[2], color[3]};
  const bool whole = ClipToTarget(*target, r);
  if (whole) {
    target->content.Release();  // D-next-13
    target->pending_clear.on = false;
  } else {
    MakeCurrent(target);
  }
  if (whole) {
    Record([view = target->view, rgba](IDeviceContext* context) {
      ITextureView* views[1] = {view};
      context->SetRenderTargets(1, views, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->ClearRenderTarget(view, rgba.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    });
  } else if (r.width && r.height && FillableTarget(*target)) {
    Record([view = target->view, rect = HostRect(target->scale, r), rgba](IDeviceContext* context) {
      g_blit.FillColor(context, view, rect, rgba.data());
    });
  }
  target->written = ++g_target_writes;
  if (g_draw) g_draw->TargetsChanged();
}

// The same for a depth-stencil target's depth and/or stencil.
void ClearDepthStencilRect(HostTarget* target, Blitter::Rect r, bool depth, float z, bool stencil, uint8_t s) {
  const bool whole = ClipToTarget(*target, r);
  if (whole && depth && stencil) {
    target->pending_clear.on = false;  // D-next-13
  } else {
    MakeCurrent(target);
  }
  if (whole) {
    CLEAR_DEPTH_STENCIL_FLAGS clear_flags = CLEAR_DEPTH_FLAG_NONE;
    if (depth) clear_flags |= CLEAR_DEPTH_FLAG;
    if (stencil) clear_flags |= CLEAR_STENCIL_FLAG;
    Record([view = target->view, clear_flags, z, s](IDeviceContext* context) {
      context->SetRenderTargets(0, nullptr, view, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->ClearDepthStencil(view, clear_flags, z, s, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    });
  } else if (r.width && r.height && FillableTarget(*target)) {
    Record([view = target->view, rect = HostRect(target->scale, r), depth, z, stencil, s](IDeviceContext* context) {
      g_blit.FillDepthStencil(context, view, rect, depth, z, stencil, s);
    });
  }
  target->written = ++g_target_writes;
  target->depth_taken_by = 0;
  if (g_draw) g_draw->TargetsChanged();
}

// A clear of the game's (D-next-20): one of a whole target waits, as a resolve's does, for the use that needs it.
void ClearColor(HostTarget* target, Blitter::Rect r, const std::array<float, 4>& color) {
  Blitter::Rect clipped = r;
  if (g_exchange_resolves && ClipToTarget(*target, clipped)) {
    DeferClear(target, r, {.color = color});
  } else {
    ClearColorRect(target, r, color.data());
  }
}
void ClearDepthStencil(HostTarget* target, Blitter::Rect r, bool depth, float z, bool stencil, uint8_t s) {
  Blitter::Rect clipped = r;
  if (g_exchange_resolves && depth && stencil && ClipToTarget(*target, clipped)) {
    DeferClear(target, r, {.z = z, .stencil = s});
  } else {
    ClearDepthStencilRect(target, r, depth, z, stencil, s);
  }
}

void ExecuteClear(const Command& c) {
  RendererTime time;
  if (g_passes.enabled()) g_passes.Mark(g_device->context(), g_passes.Key(PassTimer::kClear));
  uint32_t flags = c.r[1], stencil = c.r[5];
  // A rectangle (x1, y1, x2, y2): a target it covers is cleared whole (D78; Kameo clears its scene with the
  // target's own rectangle), a part of one is filled (D80). BeginTiling's own clear has one tile's rectangle, in the
  // tile's EDRAM: every tile starts cleared (the first by it, the others by the clears of the tile resolves before
  // them), so the targets that hold every tile are cleared whole (D170).
  auto rect = [&](const HostTarget* target) {
    if (!c.has_rect || (c.on && g_tiling)) return Blitter::Rect{0, 0, target->guest_width, target->guest_height};
    return Blitter::Rect{c.rect[0], c.rect[1], uint32_t(std::max(0, c.rect[2] - c.rect[0])),
                         uint32_t(std::max(0, c.rect[3] - c.rect[1]))};
  };
  for (uint32_t i = 0; i < 4; ++i) {
    if (!(flags & (1u << i))) continue;
    HostTarget* target = TargetFor(Tiled(c.surfaces[i]));
    if (!target || !c.has_color) continue;
    ClearColor(target, rect(target), c.color);
  }
  if (flags & 0x30) {
    Binding binding = BindingOf(c) == Binding::kDepthOnly ? Binding::kDepthOnly : Binding::kUnknown;
    const GuestSurface depth = Tiled(c.surfaces[4]);
    HostTarget* target = TargetFor(depth, binding);
    if (target) {
      ClearDepthStencil(target, rect(target), (flags & 0x10) != 0, float(c.f1), (flags & 0x20) != 0,
                            uint8_t(stencil));
    }
    // D173: a shadow map's depth surface the game also draws into with a color target has a second host target, at the
    // render scale (TargetFor gives draws with color the render scale's). On the console both are the same EDRAM, which
    // this clear leaves uniform: the other copy is cleared too. GH Warriors of Rock draws its characters' silhouettes
    // for the floor's shadows into the shadow map's 400x400 depth surface with a color target; never cleared, that copy
    // kept the nearest depth of every frame and its LessEqual test let fewer and fewer silhouettes through, until the
    // floor's shadows were gone with the shadow quality above Original.
    if (g_shadow_scaled && g_targets.IsShadow(depth)) {
      using Kind = RenderTargets::Kind;
      // D175: below the game's resolution the copy drawn with color is the guest size's.
      const Kind other = g_below_guest ? Kind::kNative : Kind::kRender;
      HostTarget* twin = g_targets.Find(depth, target && target->shadow ? other : Kind::kShadow);
      if (twin && twin != target) {
        ClearDepthStencil(twin, rect(twin), (flags & 0x10) != 0, float(c.f1), (flags & 0x20) != 0,
                              uint8_t(stencil));
        static bool logged = false;
        if (!logged) {
          logged = true;
          REXLOG_INFO("[native_x_renderer] shadow map: the {}x{} depth surface at EDRAM base {} is also drawn into with a "
                      "color target; its two host copies cleared together (D173)",
                      depth.width, depth.height, depth.edram_base());
        }
      }
    }
  }
  ++g_stats.clears;
}

// The bytes a resolve destination covers in guest memory from its address: the base level, every slice or face,
// laid out as its fetch constant says (dword 0 the pitch and tiling, dword 5 the packed mips). Resolves write
// level 0 only (below).
uint32_t ResolveGuestBytes(uint32_t fetch0, uint32_t fetch5, uint32_t format, uint32_t width, uint32_t height,
                           uint32_t slices, bool cube, bool volume = false) {
  rg::texture_util::TextureGuestLayout layout = rg::texture_util::GetGuestTextureLayout(
      cube     ? rg::xenos::DataDimension::kCube
      : volume ? rg::xenos::DataDimension::k3D
               : rg::xenos::DataDimension::k2DOrStacked,
      (fetch0 >> 22) & 0x1FF, width, height, cube ? 6 : slices, (fetch0 >> 31) != 0, rg::xenos::TextureFormat(format),
      ((fetch5 >> 11) & 1) != 0, true, 0);
  return layout.base.level_data_extent_bytes;
}

// The clears a resolve does after its copy (D80), over the rectangle it copied (guest pixels of the source):
// 0x100 its color source with the call's color, 0x200 the depth-stencil surface with Z (f1) and RB_DEPTH_CLEAR's
// stencil, as the EDRAM copy does them (the SDK's resolve: the color one only when the source is a color target).
void ResolveClears(const Command& c, HostTarget* source, const Blitter::Rect& copied) {
  uint32_t flags = c.r[1];
  if ((flags & 0x100) && c.has_color && source && !source->depth && (flags & 7) < 4) {
    if (g_exchange_resolves) {
      DeferClear(source, copied, {.color = c.color});
    } else {
      ClearColorRect(source, copied, c.color.data());
    }
  }
  if (flags & 0x200) {
    HostTarget* depth = (flags & 7) == 4 ? source : TargetFor(Tiled(c.surfaces[4]));
    if (depth && depth->depth) {
      if (g_exchange_resolves) {
        DeferClear(depth, copied, {.z = float(c.f1), .stencil = uint8_t(c.clear_stencil)});
      } else {
        ClearDepthStencilRect(depth, copied, true, float(c.f1), true, uint8_t(c.clear_stencil));
      }
    }
  }
}

// Resolve(dev, flags, srcRect*, destTexture, destPoint*, level, slice, clearColor*, Z (f1), stencil, ...).
// flags: 0-3 = RT0-3, 4 = depth; 0x10-0x80 = one sample (fragment 0-3) instead of the average; 0x100, 0x200:
// clear the color, the depth and stencil afterwards (ResolveClears).
void UpscaleScene();

// D159: the first frame of a view over two frames ends its part of the view at the copy the profile names
// (view_pause_outer_caller), after the copy and its clears. No upscaler and no vote there: the next frame restores the
// scene from that copy and goes on with the view, with the same jitter. The reduced targets are brought to the render
// scale as at a view's end (D49), and the rest of the frame (the HUD over the last pair's image) is drawn at the render
// scale without jitter; no view starts again in it. Present then keeps the jitter and the upscaler's frame for the next
// frame, which it starts with the reduced targets when these were (the pair's scale is its first frame's).
void PauseView() {
  g_paused_reduced = g_reduced && g_auto_reduced;
  g_paused_view = g_scene_view && g_scene_color && g_scene_depth;
  g_paused_solid_depth = g_paused_view && g_ao_solid_depth;  // D191
  g_paused_depth = g_scene_depth_surface;
  g_view_paused = true;
  g_scene_view = false;
  g_scene_color = g_scene_depth = nullptr;
  g_auto_view_done = true;
  g_auto_reduced = false;
  PromoteReduced(nullptr);
  ++g_pair_stats.paused;
  // Frame generation (D123) takes its inputs from each frame's view: a game that turns its split off for it never gets
  // here; one that keeps it is told once that nothing is generated (FrameGeneration::Generate: no inputs in the first
  // frame, so the second's dispatch is a reset, which shows nothing).
  static bool logged = false;
  if (g_frame_generation && !logged) {
    logged = true;
    REXLOG_WARN("[native_x_renderer] frame generation with the view over two frames (D159): the first frame of each "
                "pair has no view to give it, so FidelityFX starts again at every pair and generates no frame; turn "
                "the game's split off for frame generation");
  }
}

// D-next-13: what a resolve can do instead of copying: nothing, where the destination's image is the one the target gave
// it and nobody wrote either since (the tiles of a tiled pass after the first), or give the target's image to the
// destination, and take the destination's older one. `plain`: the copy changes no value and no position's scale; it may
// swap red and blue (`swap_red_blue`), which the destination's views then do.
// `guest`: the rectangle copied, in guest pixels; `from`, `to`: in the host's. False: the caller copies, from
// HostTarget::ContentView. The target then holds what it did (HostTarget::content) until it is written.
bool ExchangeResolve(HostTarget* source, ResolvedTexture* target, const Blitter::Rect& guest, const Blitter::Rect& from,
                     const Blitter::Rect& to, bool plain, bool swap_red_blue) {
  if (!g_exchange_resolves) return false;
  const HostTarget::PendingClear& clear = source->pending_clear;
  if (clear.on && guest.x < clear.x + int32_t(clear.width) && clear.x < guest.x + int32_t(guest.width) &&
      guest.y < clear.y + int32_t(clear.height) && clear.y < guest.y + int32_t(guest.height)) {
    MakeCurrent(source);
  }
  plain = plain && source->samples == 1 && source->format == target->format && source->width == target->width &&
          source->height == target->height && from.x == to.x && from.y == to.y;
  if (source->content && plain && source->content->GetTexture() == target->texture &&
      target->red_blue_swapped == swap_red_blue) {
    ++g_exchanges.held;
    return true;
  }
  // A target's content in the image about to be written.
  if (HostTarget* holder = g_targets.HolderOf(target->texture)) MakeCurrent(holder);
  // The image in another texture already: that one is copied, and the target keeps its content there.
  if (!plain || clear.on || source->content) return false;
  if (auto it = source->copies_until.find(target->address); it != source->copies_until.end()) {
    if (g_frames_presented < it->second) return false;
    source->copies_until.erase(it);
  }
  // The whole target; or one tile of a tiled pass, drawn once for all of them (D60), each of which the game resolves.
  bool whole = from.x == 0 && from.y == 0 && from.width == source->width && from.height == source->height;
  if (!whole && g_tiling && g_tile_width && g_tile_height) {
    whole = uint32_t(guest.x) % g_tile_width == 0 && uint32_t(guest.y) % g_tile_height == 0 &&
            (guest.width == g_tile_width || guest.x + guest.width == source->guest_width) &&
            (guest.height == g_tile_height || guest.y + guest.height == source->guest_height) &&
            g_tiled_width == source->guest_width && g_tiled_height == source->guest_height;
  }
  if (!whole || !target->ExchangeImage(*source, swap_red_blue)) return false;
  source->content = target->ImageView();
  source->content_address = target->address;
  source->content_antialiased = false;
  ++g_exchanges.given;
  return true;
}

void ExecuteResolve(const Command& c) {
  RendererTime time;
  uint32_t flags = c.r[1], level = c.r[5], slice = c.r[6];
  GuestSurface surface = Tiled(c.surfaces[0]);
  const bool output_color = surface && !surface.depth && surface.width == g_profile->output_width &&
                            surface.height == g_profile->output_height;
  // D159: the copy that pauses a view over two frames, of the output's size through the upscale point's caller from the
  // place the profile names; never the upscale point itself.
  const bool pause_copy = g_pair_views && output_color && c.caller == g_profile->upscale_resolve_caller &&
                          c.outer_caller == g_profile->view_pause_outer_caller;
  // D119: the profile's upscale point, the copy of the finished 3D scene of the output size: DLSS or FSR 3.1 on the
  // view first, so that the copy takes their image. No view again until the next Present. Before the copy's source is
  // chosen: with reduced targets (D121) it is then the upscaled image's, at the render scale. With an outer caller in
  // the profile, only the copy from there (D159: the game's other copies of that size through the same function, its
  // composite's after the screen effects, a material's copy in the middle of the scene, do not end the view).
  const bool upscale_copy =
      g_auto_views && !pause_copy && output_color && c.caller == g_profile->upscale_resolve_caller &&
      (!g_profile->upscale_resolve_outer_caller || c.outer_caller == g_profile->upscale_resolve_outer_caller);
  // D159: a second frame that drew nothing of the paused view (no perspective draw into the scene with its depth bound:
  // GH Warriors of Rock's menus, a shot without the band) takes it up at its upscale point, the copy's source and the
  // paused view's depth holding the restored scene (the depth from its alias, D113, which no draw has carried yet).
  if (upscale_copy && g_pair_continues && g_paused_view && !g_scene_view && !g_auto_view_done) {
    g_scene_color = TargetFor(surface);
    g_scene_color_surface = surface;
    g_scene_depth = TargetFor(g_paused_depth);
    if (g_scene_depth) CarryColorIntoDepth(g_paused_depth, g_scene_depth);
    g_scene_view = g_scene_color && g_scene_depth;
    g_ao_solid_depth = g_paused_solid_depth;  // D191: the restored scene is the first frame's
    if (g_scene_view) ++g_pair_stats.taken_up_at_copy;
  }
  // D174: the scene antialiased on its reduced image before the spatial filter: not again at this copy.
  bool antialiased_before = false;
  if (upscale_copy && g_scene_view) {
    UpscaleScene();
    g_auto_view_done = true;
    g_auto_reduced = false;
    antialiased_before = std::exchange(g_scene_aa_before_upscale, false);
  }
  HostTarget* source = TargetFor(surface);
  if (g_passes.enabled()) {
    g_passes.Mark(g_device->context(), source ? g_passes.Key(PassTimer::kResolve, source->width, source->height)
                                              : g_passes.Key(PassTimer::kResolve));
  }
  // D159: the pause comes after the copy, which reads the reduced target, and after its clears (`clears` below, which
  // is destroyed first); also when the copy is skipped.
  struct PauseAfter {
    bool on;
    ~PauseAfter() {
      if (on) PauseView();
    }
  } pause_after{pause_copy};
  // The rectangle the copy reads, then narrowed to what it copied: the clears' rectangle, which they get however
  // the copy goes.
  Blitter::Rect copied{0, 0, surface.width, surface.height};
  if (c.has_source_rect) {
    copied = {c.source_rect[0], c.source_rect[1], uint32_t(std::max(0, c.source_rect[2] - c.source_rect[0])),
              uint32_t(std::max(0, c.source_rect[3] - c.source_rect[1]))};
  }
  struct Clears {
    const Command& c;
    HostTarget*& source;  // the target read, which a multisampled surface's alias can replace (D95)
    const Blitter::Rect& copied;
    ~Clears() {
      if (c.r[1] & 0x300) ResolveClears(c, source, copied);
    }
  } clears{c, source, copied};
  if (!source || !c.has_texture || level) {
    ++g_stats.skipped_resolves;
    return;
  }
  if (surface.depth) CarryColorIntoDepth(surface, source);
  // The destination texture's fetch constant: dword 1 base and format, dword 2 size, dword 5 the dimension. The
  // header holds the CPU address; draws sample the GPU address the device puts in the fetch constant.
  uint32_t fetch1 = c.fetch[1], fetch2 = c.fetch[2];
  uint32_t dimension = (c.fetch[5] >> 9) & 3;
  // A cube's faces are the slices of a host cube texture, `slice` the face (D51); its size is encoded as a
  // 2D texture's, with a stack depth of 6.
  bool cube = dimension == uint32_t(rex::xenos::DataDimension::kCube);
  // D-next-3: a 3D texture, `slice` the depth slice written (GH Warriors of Rock's light volume, 32x32x16: the engine's
  // LightVolume stage draws each slice and resolves it there; its smoke cones read the volume, and without it they
  // drew nothing).
  bool volume = dimension == uint32_t(rex::xenos::DataDimension::k3D);
  if (dimension != uint32_t(rex::xenos::DataDimension::k2DOrStacked) && !cube && !volume) {
    // 1D destinations: not yet.
    static bool logged = false;
    if (!logged) {
      logged = true;
      REXLOG_WARN("[native_x_renderer] resolve to a texture of dimension {}: not supported yet", dimension);
    }
    ++g_stats.skipped_resolves;
    return;
  }
  uint32_t address = GpuAddress(fetch1 & 0xFFFFF000u), format = fetch1 & 0x3F;
  uint32_t width = (fetch2 & 0x1FFF) + 1, height = ((fetch2 >> 13) & 0x1FFF) + 1, slices = (fetch2 >> 26) + 1;
  if (volume) {
    // A 3D texture's size: 11 bits of width, 11 of height, 10 of depth.
    width = (fetch2 & 0x7FF) + 1;
    height = ((fetch2 >> 11) & 0x7FF) + 1;
    slices = (fetch2 >> 22) + 1;
    static bool logged_volume = false;
    if (!logged_volume) {
      logged_volume = true;
      REXLOG_INFO("[native_x_renderer] resolves into a {}x{}x{} 3D texture, a depth slice each, at scale 1 (D-next-3)",
                  width, height, slices);
    }
  }
  // From a shadow map, into a texture at its scale (D92); through a native reduced copy of the screen, into one at
  // scale 1 (D127), whatever target the copy then reads (a larger one, through an aliased MSAA surface: D95).
  // D159: for a view over two frames, from a reduced target of the output size into a texture of that size, into the
  // texture's reduced variant, at the reduced scale. The second frame restores the scene from those copies (GH Warriors
  // of Rock's color, and its depth through the words, D64, D113): 1:1, where a copy to the render scale and back took
  // two filters, and wrote no words (a scaled copy writes none). Later in the pair the same address gets the render
  // scale's copies (the upscaled scene, the composite), a texture of their own; fetches take the newest.
  const bool reduced_variant = g_pair_views && source->reduced && width == g_profile->output_width &&
                               height == g_profile->output_height;
  // A volume at scale 1 (a light volume's few texels, sampled by position, not by the screen's pixels).
  ResolvedTexture* target = g_resolved.GetOrCreate(address, format, width, height, slices, cube, source->shadow,
                                                   source->native || volume, reduced_variant && !volume, volume);
  ITextureView* target_view = target ? target->SliceView(slice) : nullptr;
  if (!target_view) {
    ++g_stats.skipped_resolves;
    return;
  }

  Blitter::Rect from{0, 0, surface.width, surface.height};
  if (c.has_source_rect) {
    int32_t x1 = c.source_rect[0], y1 = c.source_rect[1], x2 = c.source_rect[2], y2 = c.source_rect[3];
    from = {x1, y1, uint32_t(std::max(0, x2 - x1)), uint32_t(std::max(0, y2 - y1))};
  }
  Blitter::Rect to{0, 0, from.width, from.height};
  if (c.has_dest_point) {
    to.x = c.dest_point[0];
    to.y = c.dest_point[1];
  }
  // Clip to both textures, in guest pixels.
  from.width = std::min({from.width, source->guest_width - std::min(source->guest_width, uint32_t(from.x)),
                         target->guest_width - std::min(target->guest_width, uint32_t(to.x))});
  from.height = std::min({from.height, source->guest_height - std::min(source->guest_height, uint32_t(from.y)),
                          target->guest_height - std::min(target->guest_height, uint32_t(to.y))});
  to.width = from.width;
  to.height = from.height;
  copied = from;
  // A multisampled color surface whose EDRAM was last written through a single-sampled one (D95): the copy reads
  // that target, its pixels averaged by the filtered copy at half the size (2x2 for 4x MSAA, 1x2 for 2x) as the
  // resolve averages the samples, and the resolve's clears go there too. A depth surface likewise (D112), with one
  // pixel of each block taken (the nearest copy), not the average, whichever sample the resolve asked for.
  uint32_t samples_x = 1, samples_y = 1;
  HostTarget* alias = g_targets.FindMsaaAlias(surface, samples_x, samples_y);
  bool aliased = alias && alias != source && alias->written > source->written;
  if (aliased) {
    Blitter::Rect a{from.x * int32_t(samples_x), from.y * int32_t(samples_y), from.width * samples_x,
                    from.height * samples_y};
    ClipToTarget(*alias, a);
    static bool logged[2] = {};
    if (!logged[surface.depth]) {
      logged[surface.depth] = true;
      REXLOG_INFO("[native_x_renderer] a {} resolve through a {}x{} surface with {}x MSAA reads the {}x{} target "
                  "drawn at the same EDRAM (base {}): {} ({})",
                  surface.depth ? "depth" : "color", surface.width, surface.height, surface.samples(),
                  alias->guest_width, alias->guest_height, surface.edram_base(),
                  surface.depth ? "one sample of each pixel" : "its samples averaged", surface.depth ? "D112" : "D95");
    }
    if (!surface.depth && ((flags >> 4) & 0xF) != 0) {
      static bool logged_fragment = false;
      if (!logged_fragment) {
        logged_fragment = true;
        REXLOG_WARN("[native_x_renderer] a resolve of one sample through an aliased MSAA surface: averaged instead");
      }
    }
    source = alias;
    copied = from = a;
  }
  // Then on the host: the source at its scale (the render scale, D37; the reduced one in an upscaled view,
  // D49; a shadow map's, D92; 1 for a native one, D127), the destination at its own (the render scale, the shadow
  // maps', or 1). At one scale, with a fractional scale the two rectangles' rounded sizes can differ by a pixel: the
  // copy takes the smaller. From a reduced target (but into a reduced variant, D159), an aliased one, or into a texture
  // at another scale, the copy scales: color filtered, each destination texel the average of the source texels it
  // covers (D127: from the render scale into a native texture through an aliased surface, 2 x the render scale across),
  // depth nearest.
  from = HostRect(source->scale, from);
  to = HostRect(target->scale, to);
  bool scaled = (source->reduced && !target->reduced) || aliased || source->scale.x != target->scale.x ||
                source->scale.y != target->scale.y;
  if (scaled && source->samples > 1) {
    ++g_stats.skipped_resolves;  // reduced targets have no MSAA (NativeXRenderer draws without it)
    return;
  }
  from.width = std::min(from.width, source->width - std::min(source->width, uint32_t(from.x)));
  from.height = std::min(from.height, source->height - std::min(source->height, uint32_t(from.y)));
  to.width = std::min(to.width, target->width - std::min(target->width, uint32_t(to.x)));
  to.height = std::min(to.height, target->height - std::min(target->height, uint32_t(to.y)));
  if (!scaled) {
    from.width = to.width = std::min(from.width, to.width);
    from.height = to.height = std::min(from.height, to.height);
  }

  // What the copy itself does, from the RB_COPY_DEST_INFO the call wrote.
  uint32_t dest_info = c.dest_info;
  Blitter::Options options;
  options.samples = source->samples;
  if (uint32_t fragments = (flags >> 4) & 0xF) {
    options.sample = int32_t(std::countr_zero(fragments));
  }
  options.swap_red_blue = (dest_info >> 24) & 1;
  // A 2_10_10_10_FLOAT target is RGBA16F on the host, which keeps what its format would not: an alpha above
  // 1 that a draw wrote, for one (POTCAWE's journal, D50). The copy takes the guest's range, as the EDRAM's
  // packing does on the Xenos path.
  options.float_7e3 =
      !source->depth && xenos::GetStorageColorFormat(xenos::ColorRenderTargetFormat(surface.format())) ==
                            xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT;
  // Its alpha at the host's precision instead of the format's 2 bits, for a profile that asks for it (D137).
  options.float_7e3_alpha_bits = !g_float_7e3_full_alpha;
  int32_t exp_bias = int32_t(dest_info << 10) >> 26;  // bits 16-21, signed
  options.scale = std::ldexp(1.0f, exp_bias);

  Blitter::Source kind = source->depth ? (source->samples > 1 ? Blitter::Source::kDepthMsaa : Blitter::Source::kDepth)
                                       : (source->samples > 1 ? Blitter::Source::kColorMsaa : Blitter::Source::kColor);
  if (scaled) kind = source->depth ? Blitter::Source::kDepthScaled : Blitter::Source::kColorBox;
  // The copy of the finished scene (the profile's scene_resolve_caller), of the game's output size (D65), is antialiased
  // (D41): not in the middle of the scene (the profile's skipped outer callers, D185), nor a second one of the frame with
  // scene_resolve_once (D94).
  if (antialiased_before) g_scene_antialiased = true;
  bool antialiases = false;
  if (g_aa.mode() != Antialiasing::Mode::kOff && c.scene_caller && slice == 0 && !antialiased_before &&
      target->guest_width == g_profile->output_width && target->guest_height == g_profile->output_height) {
    const auto& skip = g_profile->scene_resolve_skip_outer_callers;
    if (c.outer_caller && std::find(skip.begin(), skip.end(), c.outer_caller) != skip.end()) {
      ++g_aa_skipped_mid_scene;
    } else if (g_profile->scene_resolve_once && g_scene_antialiased) {
      ++g_aa_skipped_once;
    } else {
      antialiases = true;
    }
  }
  // D-next-20: SMAA in place needs no copy of the image, so the scene's too can be the target's, given; FXAA reads the
  // target and writes the texture, its pass being the copy.
  const bool plain = !scaled && !source->depth && !cube && !volume && slices == 1 && slice == 0 && !options.float_7e3 &&
                     options.scale == 1.0f;
  const bool exchanged =
      ExchangeResolve(source, target, copied, from, to, plain && (!antialiases || g_aa.in_place()), options.swap_red_blue);
  const bool antialiases_from_source =
      antialiases && !exchanged && g_aa.from_source() && plain && !options.swap_red_blue && !target->red_blue_swapped &&
      source->samples == 1 && from.x == 0 && from.y == 0 && to.x == 0 && to.y == 0 && from.width == source->width &&
      from.height == source->height && to.width == target->width && to.height == target->height;
  if (!exchanged && !antialiases_from_source) {
    // D-next-20: a copy of a whole target keeps its red and blue, so that the image can be given back.
    if (g_fast_restores && plain && !antialiases && to.x == 0 && to.y == 0 && to.width == target->width &&
        to.height == target->height) {
      target->SetRedBlueSwapped(options.swap_red_blue);
    }
    target_view = target->SliceView(slice);
    options.swap_red_blue ^= target->red_blue_swapped;
    Record([srv = source->ContentView(), kind, from, view = target_view, to, options](IDeviceContext* context) {
      g_blit.Copy(context, srv, kind, from, view, to, options);
    });
  }
  // A depth resolve that a fetch reads as k_8_8_8_8 (for the stencil): the words too (D64). Into a reduced variant
  // (D159) always: the next frame's restore reads them (D113), and a new variant has not been fetched yet, so its first
  // restore would otherwise find no words and take the depth from nothing.
  // For a view over two frames, any depth copy of the output's size: a texture at the render scale created again after
  // it went unused while the pairs were reduced has not been fetched yet either.
  const bool pair_words = target->reduced || (g_pair_views && width == g_profile->output_width &&
                                              height == g_profile->output_height);
  const bool words_unread = target->restored_frame && !target->packed_read &&
                            g_frames_presented + 1 - target->restored_frame <= kRestoredFrames;
  if (source->depth && words_unread) target->packed_written = false;
  if (source->depth && (target->read_packed || pair_words) && !words_unread && !scaled && !cube && source->stencil_srv) {
    if (ITextureView* packed = target->PackedSliceView(g_device->device(), slice)) {
      Blitter::Options packed_options;
      packed_options.stencil = source->stencil_srv;
      packed_options.depth_float24 = source->depth_float24;
      Record([srv = source->srv, from, packed, to, packed_options](IDeviceContext* context) {
        g_blit.Copy(context, srv, Blitter::Source::kDepthStencilPacked, from, packed, to, packed_options);
      });
      target->packed_written = true;
    }
  }
  // Frame generation (D123): the finished scene, before the HUD, copied for the frame's HUD-less picture.
  if (g_frame_generation && !g_profile->overlay_motion && c.scene_caller && slice == 0 &&
      target->guest_width == g_profile->output_width &&
      target->guest_height == g_profile->output_height && target->texture) {
    const TextureDesc& resolved = target->texture->GetDesc();
    if (!g_hudless_copy || g_hudless_copy->GetDesc().Width != resolved.Width ||
        g_hudless_copy->GetDesc().Height != resolved.Height || g_hudless_copy->GetDesc().Format != resolved.Format) {
      g_hudless_copy.Release();
      TextureDesc copy = resolved;
      copy.Name = "NativeXRenderer HUD-less scene";
      copy.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
      copy.MipLevels = 1;
      copy.ArraySize = 1;
      copy.Type = RESOURCE_DIM_TEX_2D;
      copy.MiscFlags = MISC_TEXTURE_FLAG_NONE;
      g_device->device()->CreateTexture(copy, nullptr, &g_hudless_copy);
    }
    // Drawn, as the renderer's other copies are: with a transfer (CopyTexture) here, POTCAWE's frames came 60 ms apart
    // every few seconds, for a reason not found.
    if (g_hudless_copy && target->srv) {
      Blitter::Rect all{0, 0, resolved.Width, resolved.Height};
      Record([srv = target->srv, all, copy = g_hudless_copy](IDeviceContext* context) {
        g_blit.Copy(context, srv, Blitter::Source::kColor, all, copy->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), all);
      });
      g_hudless_this_frame = true;
    }
  }
  if (antialiases && exchanged && source->content_antialiased) antialiases = false;
  if (antialiases) {
    if (exchanged) source->content_antialiased = true;
    PassScope pass(PassTimer::kAntialiasing);
    Record([image = Antialiasing::Image{target->texture, target->SliceView(slice), target->srv, target->ImageView()},
            source = antialiases_from_source ? source->ContentView() : nullptr](IDeviceContext* context) {
      g_aa.Apply(context, image, source);
    });
    g_scene_antialiased = true;
  }
  if (g_draw) g_draw->TargetsChanged();
  g_resolved.Touch(target, ResolveGuestBytes(c.fetch[0], c.fetch[5], format, width, height, slices, cube, volume));
  // D-next-20: the depth the target holds is this resolve's.
  if (source->depth && !scaled && source->samples == 1 && !source->pending_clear.on && from.x == 0 && from.y == 0 &&
      to.x == 0 && to.y == 0 && from.width == source->width && from.height == source->height &&
      to.width == target->width && to.height == target->height) {
    source->depth_taken_by = target->last_resolve;
  }
  ++g_stats.resolves;
}

// BeginTiling(dev, flags, count, tileRects*, clearColor*, Z (f1), stencil). The tile rectangles are
// D3DRECTs (x1, y1, x2, y2) in the coordinates of the whole image. The GPU replays the pass once per tile
// into surfaces of one tile's size, and the game resolves each tile's rectangle (POTCAWE, GRAW). NativeXRenderer
// draws the pass once: the surfaces bound in it get host targets of the size the tiles cover together, and
// each tile's resolve copies its own rectangle from there (D60).
void ExecuteBeginTiling(const Command& c) {
  RendererTime time;
  g_tiling = true;
  g_tiled_width = c.width;
  g_tiled_height = c.height;
  g_tile_width = c.r[0];
  g_tile_height = c.r[1];
  static uint32_t logged_width = 0, logged_height = 0;
  if (g_tiled_width != logged_width || g_tiled_height != logged_height) {
    logged_width = g_tiled_width;
    logged_height = g_tiled_height;
    REXLOG_INFO("[native_x_renderer] a tiled pass of {} tiles: drawn once, into targets of {}x{}", c.count,
                g_tiled_width, g_tiled_height);
  }
}

// EndTiling(dev, resolveFlags, resolveRects*, destTexture, clearColor*, Z (f1), stencil, params): a game can
// let it resolve the tiles. POTCAWE and GRAW resolve each tile themselves and pass no destination; with one (D167)
// the whole tiled area is resolved into it here, while the targets still have the tiles' size (Tiled()).
void ExecuteEndTiling(const Command& c) {
  if (c.on) {
    static bool logged = false;
    if (!logged) {
      logged = true;
      REXLOG_INFO("[native_x_renderer] EndTiling resolves the tiles into its destination: one copy of the tiled "
                  "area (D167)");
    }
    ExecuteResolve(c);
  }
  RendererTime time;
  g_tiling = false;
}

// D171: a texture the game locked, which the GPU resolved into since the last time. The CPU reads what the GPU drew
// (Rock Band 2 builds its characters' faces and its instruments' finishes on the GPU and locks them to read them);
// here the host holds it. Its newest resolve is copied back into the guest memory at its address, in the guest's
// layout (tiled or linear, the fetch constant's endianness), through the view the watches do not protect: the texture
// stays valid. The renderer waits for the GPU for it (once per lock of a texture resolved into since the last).
// RGBA8 textures (k_8_8_8_8 and its variants); one at another scale is sampled at the centers of its guest pixels.
void ExecuteReadBack(const Command& c) {
  RendererTime time;
  const uint32_t format = c.fetch[1] & 0x3F;
  const uint32_t width = (c.fetch[2] & 0x1FFF) + 1, height = ((c.fetch[2] >> 13) & 0x1FFF) + 1;
  if (((c.fetch[5] >> 9) & 3) != uint32_t(rg::xenos::DataDimension::k2DOrStacked)) return;
  ResolvedTexture* texture = g_resolved.FindNewest(c.address, false);
  if (!texture || !texture->texture || texture->guest_format != format || texture->guest_width != width ||
      texture->guest_height != height) {
    return;
  }
  if (texture->format != TEX_FORMAT_RGBA8_UNORM ||
      HostTextureFormat(texture->guest_format) != TEX_FORMAT_RGBA8_UNORM) {
    static bool logged = false;
    if (!logged) {
      logged = true;
      REXLOG_WARN("[native_x_renderer] a resolved texture of guest format {} locked by the game: not read back "
                  "(RGBA8 only, D171)",
                  format);
    }
    return;
  }
  uint8_t* guest = g_resolved.GuestData(c.address);
  if (!guest) return;
  const bool tiled = (c.fetch[0] >> 31) != 0;
  const uint32_t pitch_div_32 = (c.fetch[0] >> 22) & 0x1FF;
  const auto endian = rg::xenos::Endian((c.fetch[1] >> 6) & 3);
  const rg::texture_util::TextureGuestLayout layout = rg::texture_util::GetGuestTextureLayout(
      rg::xenos::DataDimension::k2DOrStacked, pitch_div_32, width, height, 1, tiled, rg::xenos::TextureFormat(format),
      ((c.fetch[5] >> 11) & 1) != 0, true, 0);
  const uint32_t extent = layout.base.level_data_extent_bytes, row_pitch = layout.base.row_pitch_bytes;

  TextureDesc desc;
  desc.Name = "NativeXRenderer read-back";
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = texture->width;
  desc.Height = texture->height;
  desc.Format = TEX_FORMAT_RGBA8_UNORM;
  desc.Usage = USAGE_STAGING;
  desc.CPUAccessFlags = CPU_ACCESS_READ;
  desc.BindFlags = BIND_NONE;
  RefCntAutoPtr<ITexture> staging;
  g_device->device()->CreateTexture(desc, nullptr, &staging);
  if (!staging) return;
  const auto start = std::chrono::steady_clock::now();
  bool written = false;
  g_device->queue().Sync([&](IDeviceContext* context) {
    // The resolve left the texture bound as the render target (as in aa.cpp).
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    CopyTextureAttribs copy{texture->texture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, staging,
                            RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
    context->CopyTexture(copy);
    context->WaitForIdle();
    MappedTextureSubresource mapped{};
    context->MapTextureSubresource(staging, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);  // waited above
    if (!mapped.pData) return;
    const auto* host = static_cast<const uint8_t*>(mapped.pData);
    for (uint32_t y = 0; y < height; ++y) {
      const uint32_t host_y =
          std::min(texture->height - 1, uint32_t(uint64_t(2 * y + 1) * texture->height / (2 * uint64_t(height))));
      const uint8_t* row = host + size_t(host_y) * size_t(mapped.Stride);
      for (uint32_t x = 0; x < width; ++x) {
        const uint32_t host_x =
            std::min(texture->width - 1, uint32_t(uint64_t(2 * x + 1) * texture->width / (2 * uint64_t(width))));
        // The host texel holds the components as the guest's fetch reads them: the memory is that, endian-swapped.
        uint32_t value;
        std::memcpy(&value, row + 4 * size_t(host_x), 4);
        if (texture->red_blue_swapped) {  // D-next-13
          value = (value & 0xFF00FF00u) | (value >> 16 & 0xFF) | (value & 0xFF) << 16;
        }
        value = rg::xenos::GPUSwap(value, endian);
        const uint32_t offset =
            tiled ? uint32_t(rg::texture_util::GetTiledOffset2D(int32_t(x), int32_t(y), pitch_div_32 * 32, 2))
                  : y * row_pitch + 4 * x;
        if (offset + 4 <= extent) std::memcpy(guest + offset, &value, 4);
      }
    }
    context->UnmapTextureSubresource(staging, 0, 0);
    written = true;
  });
  if (!written) return;
  g_resolved.ReadBackDone(*texture);
  if (g_draw) g_draw->TargetsChanged();
  if (g_read_backs_logged < 16) {
    ++g_read_backs_logged;
    REXLOG_INFO("[native_x_renderer] read back for the game's lock (D171): {:#x} {}x{} guest format {} ({}), {:.2f} "
                "ms{}",
                c.address, width, height, format, tiled ? "tiled" : "linear",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
                g_read_backs_logged == 16 ? " (not logged again)" : "");
  }
}

// Query Issue(query, flags): D3DISSUE_BEGIN (2) or D3DISSUE_END (1). An occlusion query's Issue points an
// EVENT_WRITE_ZPD at its sample counts (RB_SAMPLE_COUNT_ADDR: a normal packet with one tile, one
// bin-predicated packet per tile with several; the last is the last tile's block, which the end marker
// is in); other query types write none.
void ExecuteQuery(const Command& c) {
  RendererTime time;
  uint32_t flags = c.r[1];
  if (flags & 2) {
    // Samples are reported at the game's scale: from the scale of the targets the query's draws go to, the
    // reduced one in an upscaled view (D49; for a view over two frames, the frame start's choice, D159).
    const RenderScale& scale =
        g_reduced && (g_auto_reduced || (g_scene_view && !g_pair_views)) ? g_reduced_scale : g_scale;
    g_queries.SetSampleScale(double(scale.x) * double(scale.y));
    // A synchronization point of the record queue: whether a query is open is read by prepare (UpscaleScene).
    g_device->queue().Sync([](IDeviceContext* context) { g_queries.Begin(context); });
  } else if (flags & 1) {
    // D193: a use the game asks for a frame later is submitted now, so that the GPU measures it while the game goes on
    // with this frame. DiligentCore resets the command buffer's bindings: the next draw binds its own again.
    const bool submit = c.query_use && g_queries_submitted;
    g_device->queue().Sync([&c, submit](IDeviceContext* context) {
      g_queries.End(context, c.address, c.query_use);
      if (submit) context->Flush();
    });
    if (submit) {
      ++g_query_submits;
      if (g_draw) g_draw->TargetsChanged();
    }
  }
}

// D192: collects the occlusion query results until `use`'s has arrived or `deadline` has passed, waiting for the frames
// presented so far to finish on the GPU (the game asks for a use of a frame it has presented). On the thread that runs
// the commands: the renderer's (its poller, at the game's request), or the game's without it.
void CollectQueryUse(uint64_t use, std::chrono::steady_clock::time_point deadline) {
  uint64_t samples = 0;
  for (;;) {
    g_queries.Collect();
    if (g_queries.Find(use, &samples) != OcclusionQueries::UseResult::kPending) return;
    if (std::chrono::steady_clock::now() >= deadline) return;
    // A Present the record thread has not run yet (D154) counts once it has: until then, the frames before it. With
    // D193 the use's commands were submitted at its end, before the frame's: its count is looked for until it comes.
    const uint64_t presented = g_device->frames_presented();
    if (!g_queries_submitted && g_device->frames_completed() < presented) {
      g_device->WaitForFrame(presented);
    } else {
      std::this_thread::yield();
    }
  }
}

// The renderer's poller (D86's, woken by the game's GetData): collects for the use the game waits for, if any.
void PollQueryWaits() {
  uint64_t use = 0;
  std::chrono::steady_clock::time_point deadline;
  if (g_queries.Wanted(&use, &deadline)) CollectQueryUse(use, deadline);
}

// The game's aspect box (D43) and its views (D47), in the order of its draws.
void ExecuteAspectBox(const Command& c) { g_aspect_box = c.on && g_aspect_factor != 1.0; }

// With the views found from the draws (D119) the hooks' are not followed; the matrix is kept for the log's comparison
// with the camera vote (D118).
void ExecuteBeginView(const Command& c) {
  if (g_auto_views) {
    if (c.has_matrix) g_scene_view_projection = c.matrix;
    return;
  }
  g_scene_view = c.has_matrix;
  if (g_scene_view) g_scene_view_projection = c.matrix;
  g_scene_color = g_scene_depth = nullptr;
  g_ao_solid_depth = false;  // D191
}

// D178: the ambient occlusion on the main 3D view's color, from its depth, as one operation of the record queue (its
// working textures held by it). The camera from the view's first draw (D119, D124), or the game's view hook's matrix.
void ApplyAmbientOcclusion() {
  HostTarget* color = g_scene_color;
  HostTarget* depth = g_scene_depth;
  if (!color || !depth || !color->view || !color->srv || !depth->srv || color->samples != 1 || depth->samples != 1 ||
      color->width != depth->width || color->height != depth->height) {
    return;
  }
  // D-next-2: applied at the view's first copy and nothing solid drawn since: done.
  if (g_ao_at_copy && !g_ao_solid_since_at_copy) {
    ++g_ao_end_skipped;
    // D159's log, as below.
    if (g_pair_views && !g_temporal && !g_spatial) ++(g_pair_continues ? g_pair_stats.resumed : g_pair_stats.single);
    return;
  }
  // D191: a view whose depth only blended draws wrote (flat cards with transparent parts) has no surface to occlude.
  if (!g_ao_solid_depth) {
    ++g_ao_no_solid;
    return;
  }
  AmbientOcclusion::Camera camera;
  float z_min = 0.0f, z_max = 1.0f;
  if (!AmbientOcclusionCamera(camera, z_min, z_max)) {
    ++g_ao_no_camera;
    return;
  }
  static bool logged = false;
  if (!logged) {
    logged = true;
    REXLOG_INFO("[native_x_renderer] ambient occlusion: the camera from {}: near {:.3f}, far {:.1f}, fields of view "
                "{:.1f} x {:.1f} degrees{}, depth range {:.2f}-{:.2f}; at {}x{} (D178)",
                g_auto_views ? "the view's draws" : "the view hook's matrix", camera.near_plane, camera.far_plane,
                2.0 * std::atan(camera.tan_half_fov_x) * 57.29578, 2.0 * std::atan(camera.tan_half_fov_y) * 57.29578,
                camera.reversed ? ", reversed depth" : "", z_min, z_max, color->width, color->height);
  }
  std::shared_ptr<const AmbientOcclusion::Targets> targets = g_ambient_occlusion.TargetsFor(color->width, color->height);
  if (!targets) return;
  PassScope pass(PassTimer::kAmbientOcclusion);
  // D-next-2: after an application at the copy, only where the depth changed since.
  const auto mode = g_ao_at_copy ? AmbientOcclusion::ApplyMode::kAfterCopy : AmbientOcclusion::ApplyMode::kWhole;
  if (g_ao_at_copy) ++g_ao_end_after_copy;
  Record([targets, view = color->view, srv = color->srv, depth_srv = depth->srv, camera, z_min, z_max,
          frame = g_ao_frame++, temporal = g_temporal, surfaces = g_ao_surfaces_copied, mode](IDeviceContext* context) {
    g_ambient_occlusion.Apply(context, *targets, view, srv, depth_srv, camera, z_min, z_max, frame, temporal,
                              surfaces, mode);
  });
  ++g_ao_applied;
  // D159's log, when nothing else at the view's end counts it.
  if (g_pair_views && !g_temporal && !g_spatial) ++(g_pair_continues ? g_pair_stats.resumed : g_pair_stats.single);
  if (g_draw) g_draw->TargetsChanged();
}

// The main 3D view's end: DLSS or FSR 3.1 on its color and depth, before the game's post-processing reads them.
void UpscaleScene() {
  if (!g_scene_view) return;
  g_scene_view = false;
  g_view_ended = true;
  RendererTime time;
  PassScope pass(PassTimer::kUpscaler);
  // DLSS submits the command buffer (upscaler.cpp), which an open occlusion query forbids.
  bool upscaled = false;
  // With an upscaling mode, a view drawn at the render scale (the first after a frame without one, D121) is left as
  // drawn: the upscaler takes the reduced size.
  bool sized = !g_reduced || (g_scene_color && g_scene_color->reduced);
  if (!sized && g_camera_vote && g_draw) {
    Mat4d unused;
    uint32_t votes = 0, offers = 0;
    g_draw->TakeCameraVote(unused, votes, offers);  // its offers are not the next view's
  }
  // D178: the ambient occlusion first, so that the upscaler and the game's post-processing take the occluded view.
  if (g_ao) ApplyAmbientOcclusion();
  g_ao_surfaces_copied = g_ao_solid_since_copy = false;  // D188
  g_ao_at_copy = g_ao_solid_since_at_copy = false;       // D-next-2
  g_ao_copies_in_view = 0;
  if (g_temporal && sized && g_scene_color && g_scene_depth && g_scene_depth->srv &&
      !(g_queries_on && g_queries.open())) {
    // DLSS's result goes to the scene color at the render scale: the target itself, or for a reduced one the
    // surface's target at the render scale (D49).
    HostTarget* output = g_scene_color->reduced ? g_targets.Get(g_scene_color_surface) : g_scene_color;
    // The camera vote of this view's draws (D118).
    Mat4d vote;
    bool voted = false;
    if (g_camera_vote && g_draw) {
      uint32_t votes = 0, offers = 0;
      voted = g_draw->TakeCameraVote(vote, votes, offers);
      ++g_vote_stats.applications;
      if (voted) {
        ++g_vote_stats.voted;
        g_vote_stats.offers += offers;
        g_vote_stats.votes += votes;
      }
    }
    // A synchronization point of the record queue: prepare needs the result, and the upscaler calls back into the
    // draw path for the motion draws (queued, they run at once inside it).
    upscaled = output && g_device->queue().Sync([&](IDeviceContext* context) {
      return g_upscaler.Apply(context, g_scene_color->texture, g_scene_depth->texture, g_scene_depth->srv,
                              output->texture, g_scene_view_projection, g_draw ? g_draw->jittered_z_min() : 0.0f,
                              g_draw ? g_draw->jittered_z_max() : 1.0f, [](ITextureView* motion) {
                                PassScope pass(PassTimer::kMotion);
                                if (g_draw) g_draw->DrawObjectMotion(motion, g_scene_depth->view);
                              }, voted ? &vote : nullptr);
    });
    // D159: for the log, a view over two frames upscaled in its second frame, or a view within one frame.
    if (upscaled && g_pair_views) ++(g_pair_continues ? g_pair_stats.resumed : g_pair_stats.single);
    if (upscaled) g_passes.MarkHeavy();
    // Frame generation's inputs (D123), prepared at Present.
    if (upscaled && g_frame_generation && g_upscaler.frame_inputs().depth) {
      g_frame_inputs = g_upscaler.frame_inputs();
      g_frame_inputs_valid = true;
      // A view found from the draws has no view matrix: the camera from its first draw's (D124).
      if (g_auto_views && g_draw) {
        const Mat4d& m = g_draw->scene_start_matrix();
        std::array<float, 16> rows;
        for (int r = 0; r < 4; ++r) {
          for (int c = 0; c < 4; ++c) rows[r * 4 + c] = float(m[c * 4 + r]);
        }
        CameraFromViewProjection(rows, g_frame_inputs.camera_near, g_frame_inputs.camera_far, g_frame_inputs.fov_y);
        static bool logged = false;
        if (!logged) {
          logged = true;
          REXLOG_INFO("[native_x_renderer] frame generation: the camera from the view's first draw: near {:.3f}, far "
                      "{:.1f}, vertical field of view {:.1f} degrees (D124)",
                      g_frame_inputs.camera_near, g_frame_inputs.camera_far, g_frame_inputs.fov_y * 57.29578f);
        }
      }
    }
    if (upscaled && g_upscaler.last_vote_difference_px() >= 0.0) {
      ++g_vote_stats.compared;
      g_vote_stats.difference += g_upscaler.last_vote_difference_px();
      g_vote_stats.max_difference = std::max(g_vote_stats.max_difference, g_upscaler.last_vote_difference_px());
    }
    if (g_draw) g_draw->TargetsChanged();
  } else if (g_spatial && sized && g_scene_color && g_scene_color->reduced && g_scene_color->samples == 1 &&
             g_scene_color->srv) {
    // D174: the reduced color antialiased (SMAA or FXAA, before the filter, as AMD asks of FSR 1's input), then scaled
    // up by FSR 1, NIS or bilinear into the surface's target at the render scale; the view's other reduced targets are
    // brought there by PromoteReduced, as with DLSS.
    HostTarget* output = g_targets.Get(g_scene_color_surface);
    if (output && output->view && !output->reduced) {
      const bool antialias = g_scene_aa.mode() != Antialiasing::Mode::kOff;
      Blitter::Rect from{0, 0, g_scene_color->width, g_scene_color->height}, to{0, 0, output->width, output->height};
      Record([texture = g_scene_color->texture, view = g_scene_color->view, srv = g_scene_color->srv,
              target = output->view, from, to, antialias](IDeviceContext* context) {
        if (antialias) g_scene_aa.Apply(context, {texture, view, srv, srv});
        if (!g_scene_scaling.Apply(context, g_blit, srv, from.width, from.height, target, to)) {
          g_blit.Copy(context, srv, Blitter::Source::kColorScaled, from, target, to);
        }
      });
      upscaled = true;
      g_scene_aa_before_upscale = antialias;
      ++g_scene_scaled;
      if (g_pair_views) ++(g_pair_continues ? g_pair_stats.resumed : g_pair_stats.single);
      if (g_draw) g_draw->TargetsChanged();
    }
  }
  PromoteReduced(upscaled ? g_scene_color : nullptr);
  g_scene_color = g_scene_depth = nullptr;
}

void ExecuteEndViewGeometry() {
  if (!g_auto_views) UpscaleScene();
}

// The window's next image, asked for where a frame needs it: with V-Sync it is there once the display has let go of one,
// which can be most of a frame later (Intel's driver, or a frame made as fast as it is shown). The frame drawn so far is
// submitted first then (D-next-17). It went out with Present before, after the wait, the GPU standing still meanwhile with
// a frame recorded. The caller sets all the state it draws with, and the draw path's is bound again after Present.
ITextureView* AcquireBackBuffer() {
  constexpr double kWaitMs = 0.5;  // less is an image that was free: one submission a frame, as ever
  auto* context = g_device->context();
  if (g_submit_before_wait && g_recent_image_wait_ms > kWaitMs) {
    g_timer.Pause(context);
    context->Flush();
  }
  const auto start = std::chrono::steady_clock::now();
  ITextureView* back_buffer = g_device->swap_chain()->GetCurrentBackBufferRTV();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  g_timer.Resume(context);
  g_recent_image_wait_ms += (ms - g_recent_image_wait_ms) * 0.1;
  g_last_image_wait_ms = ms;
  std::lock_guard<std::mutex> lock(g_pacing_mutex);
  g_pacing.image_wait_ms += ms;
  return back_buffer;
}

// Composes the frame into `back_buffer` (the swap chain's, or a frame image of its size, D86).
bool EnsureFrameImage(FrameImage& image);

// The guest's picture `srv` (`width` x `height`, at `picture_scale`, of guest texture format `format`, read with
// `swizzle`) into `target` (the window's size): through the guest's gamma ramp at the picture's size (D36), then scaled
// into the window, letterboxed to its aspect ratio; the area it covers into g_present_area. Black alone without a
// picture.
void ComposePicture(ITextureView* srv, uint32_t width, uint32_t height, const RenderScale& picture_scale,
                    uint32_t format, uint32_t swizzle, ITextureView* target) {
  auto* context = g_device->context();
  const uint32_t undrawn_columns = g_fill_screen_edge ? picture_scale.UndrawnColumns() : 0;
  const uint32_t undrawn_rows = g_fill_screen_edge ? picture_scale.UndrawnRows() : 0;
  // D163: of the window's size with nothing to scale or sharpen it, the ramp straight into the target.
  // Without the row below the display (D-next-18), which stays black.
  const uint32_t hidden_rows = g_device->HiddenRows();
  auto window = g_device->swap_chain()->GetDesc();
  window.Height -= hidden_rows;
  static constexpr float black[4] = {0, 0, 0, 1};
  auto clear = [&] {
    context->SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->ClearRenderTarget(target, black, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  };
  // Only the row: clearing the whole image costs an Intel UHD Graphics 630 as much as drawing it (D-next-20).
  if (srv && hidden_rows) {
    g_blit.FillColor(context, target, {0, int32_t(window.Height), window.Width, hidden_rows}, black);
  }
  if (srv && width == window.Width && height == window.Height && !g_scaling.active() &&
      GetSettings().present_one_pass.Get() &&
      g_gamma.ApplyInto(context, g_blit, srv, width, height, format, swizzle, undrawn_columns, undrawn_rows, target)) {
    g_present_area[0] = g_present_area[1] = 0;
    g_present_area[2] = int32_t(width);
    g_present_area[3] = int32_t(height);
    return;
  }
  Blitter::Options options;
  ITextureView* source = nullptr;
  bool gamma_applied = false;
  if (srv) {
    options.swizzle = swizzle;
    options.undrawn_columns = undrawn_columns;
    options.undrawn_rows = undrawn_rows;
    source = srv;
    if (ITextureView* gamma = g_gamma.Apply(context, g_blit, srv, width, height, format, options.swizzle,
                                            undrawn_columns, undrawn_rows)) {
      source = gamma;
      options = Blitter::Options{};
      gamma_applied = true;
    }
  }
  if (!srv) return clear();
  // Letterbox: keep the picture's aspect ratio in the window.
  float scale = std::min(float(window.Width) / float(width), float(window.Height) / float(height));
  uint32_t scaled_width = uint32_t(float(width) * scale), scaled_height = uint32_t(float(height) * scale);
  Blitter::Rect from{0, 0, width, height};
  Blitter::Rect to{int32_t((window.Width - scaled_width) / 2), int32_t((window.Height - scaled_height) / 2), scaled_width,
                   scaled_height};
  g_present_area[0] = to.x;
  g_present_area[1] = to.y;
  g_present_area[2] = int32_t(to.width);
  g_present_area[3] = int32_t(to.height);
  // Only where the picture leaves bars (D-next-16).
  if (to.width < window.Width || to.height < window.Height) clear();
  // FSR 1, NIS or CAS (D115) take the image after the gamma ramp, its swizzle applied; the stretch otherwise.
  if (gamma_applied && g_scaling.Apply(context, g_blit, source, width, height, target, to)) return;
  g_blit.Copy(context, source, Blitter::Source::kColorScaled, from, target, to, options);
}

void PresentFrontBuffer(const Command& c, ITextureView* back_buffer) {
  if (g_draw) g_draw->TargetsChanged();
  ResolvedTexture* front = nullptr;
  uint32_t fetch1 = 0;
  if (c.has_texture) {
    fetch1 = c.fetch[1];
    front = g_resolved.FindNewest(GpuAddress(fetch1 & 0xFFFFF000u));
    if (front) g_resolved.MarkUsed(front);
  }
  const auto& desc = g_device->swap_chain()->GetDesc();
  g_present_area[0] = g_present_area[1] = 0;
  g_present_area[2] = int32_t(desc.Width);
  g_present_area[3] = int32_t(desc.Height);
  // The front buffer is read through its fetch constant, swizzle included: a resolve with the red/blue swap
  // (RB_COPY_DEST_INFO) writes BGRA, and the front buffer's swizzle swaps it back.
  ComposePicture(front ? front->srv : nullptr, front ? front->width : 0, front ? front->height : 0,
                 front ? front->scale : g_scale, fetch1 & 0x3F, (c.fetch[3] >> 1) & 0xFFF, back_buffer);
  // Frame generation (D123): the scene before the HUD, composed the same way.
  if (g_frame_generation && g_hudless_this_frame && front && g_hudless_copy && EnsureFrameImage(g_hudless_image)) {
    const TextureDesc& hudless = g_hudless_copy->GetDesc();
    ComposePicture(g_hudless_copy->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE), hudless.Width, hudless.Height,
                   g_scale, fetch1 & 0x3F, (c.fetch[3] >> 1) & 0xFFF, g_hudless_image.rtv);
  } else {
    g_hudless_this_frame = false;
  }
}

// Shows the composed frame: the swap chain's Present, the frame fence, the pacing. Present ends DiligentCore's
// command buffer: the draw path binds its state again (D86: this may come between the next frame's draws).
// `on_record_thread`: run by Present's operation (D154), the renderer's thread having counted the Present
// (ExpectPresent) and told the draw path already. `show` false: the frame ended without being shown (D172).
void FinishPresent(bool on_record_thread = false, bool show = true) {
  if (!on_record_thread) g_device->ExpectPresent();
  // D162: the pass timer keeps the record thread off, so with it on this runs on the renderer's thread.
  if (g_passes.enabled()) {
    double cpu = g_pacing.renderer_ms + double(g_pacing.renderer_ticks) * MsPerTick();
    g_passes.FrameEnd(g_device->context(), cpu >= g_kind_cpu_total ? cpu - g_kind_cpu_total : cpu,
                      g_present_command_interval);
    g_kind_cpu_total = cpu;
  }
  g_timer.End(g_device->context());
  double wait_ms = g_device->Present(!on_record_thread, show);
  g_timer.Begin(g_device->context());
  if (g_passes.enabled()) g_passes.FrameBegin(g_device->context());
  // D164: the last view's evaluation, before anything of this frame touches its inputs. With the record thread (D154)
  // it is part of Present's operation, after the frame's last queued operation and before the next frame's first, and
  // the draw path was told before that operation was queued (ExecutePresent) that its state must be bound again, which
  // NGX's evaluation also requires (InvalidateState). Without it, part of the synchronized Present, before the
  // TargetsChanged below.
  if (g_temporal) {
    PassScope pass(PassTimer::kUpscaler);
    g_upscaler.RunPending(g_device->context());
  }
  if (!on_record_thread && g_draw) g_draw->TargetsChanged();
  std::lock_guard<std::mutex> lock(g_pacing_mutex);
  g_pacing.wait_ms += wait_ms;
  g_pacing.renderer_ms -= wait_ms;
  g_pacing.max_wait_ms = std::max(g_pacing.max_wait_ms, wait_ms);
  auto now = Pacing::Clock::now();
  if (g_pacing.last_present != Pacing::Clock::time_point{}) {
    double interval = Pacing::Ms(now - g_pacing.last_present);
    g_pacing.interval_ms += interval;
    g_pacing.max_interval_ms = std::max(g_pacing.max_interval_ms, interval);
    ++g_pacing.frames;
    // D181: for the 99th percentile and the summary.
    g_pacing.intervals.push_back(float(interval));
    g_summary.all.AddFrame(interval);
    if (g_main_activity.load(std::memory_order_relaxed)) {
      ++g_pacing.main_frames;
      g_summary.main.AddFrame(interval);
    }
    if (interval < 100.0) {  // not a load's pause
      double& recent = g_pacing.recent_interval_ms;
      recent = recent > 0.0 ? recent + (interval - recent) * 0.1 : interval;
    }
  }
  g_pacing.last_present = now;
}

// D172: the display's queue a frame deeper than it needs. With V-Sync (FIFO) the game makes a frame at each vertical
// blank and the display shows one. After a long frame on the way (a stall of the record thread, a load), the frames
// queued behind it reach the display's queue two deep instead of one, and as frames are made and shown at the same
// rate the extra one stays: each frame's composition waits on the GPU for the swap chain image the next refresh frees,
// the renderer's thread waits for the GPU (WaitForExpectedFrames), the picture is a frame later, the presents'
// intervals alternate (RTSS's frame time a sawtooth), and on a slower PC refreshes are missed (about one a second at
// 120 Hz on an RTX 4060 Laptop). Seen from the record thread, at a Present the frame presented before is still
// unfinished; in the normal state it is done. After kFrames such Presents in a row, with the GPU's own time under
// kGpuShare of the interval between presents (a GPU that cannot keep up looks the same and is left alone), one frame is
// ended without being shown: the display takes the queued ones and the queue is one deep again. With the record thread
// (D154), whose Present operation is where the state was seen.
// D-next-19: with Intel's driver the same state shows as a wait for the window's image (AcquireBackBuffer), with or
// without the record thread: over kImageWait of the interval at every Present, with the frames before finished, so the
// GPU keeps up and kGpuShare has nothing to tell. Should the wait go on after kTries frames not shown, its cause is
// another one (a game faster than its display), and it is left alone for kPause Presents, twice as many each time.
class DisplayQueueDrain {
 public:
  static constexpr uint32_t kFrames = 16;
  static constexpr double kGpuShare = 0.8;
  static constexpr double kImageWait = 0.25;
  static constexpr uint32_t kTries = 2;
  static constexpr uint32_t kPause = 1800;

  // At a Present, before the frame's image is asked for: whether to end it unshown. On the record thread or, without
  // it, on the renderer's, where a frame before still unfinished is no sign: it is drawn as this one is prepared.
  bool Skip(bool on_record_thread) {
    double interval;
    {
      std::lock_guard<std::mutex> lock(g_pacing_mutex);
      interval = g_pacing.recent_interval_ms;
    }
    if (pause_ > 0) --pause_;
    const bool unfinished = g_device->frames_completed() < g_device->frames_presented();
    const bool waited = !unfinished && pause_ == 0 && interval > 0.0 && g_last_image_wait_ms > kImageWait * interval;
    if (!g_device->fifo() || !(waited || (unfinished && on_record_thread))) {
      behind_ = 0;
      if (pause_ == 0 && ++in_order_ >= kFrames) {
        tries_ = 0;
        next_pause_ = kPause;
      }
      return false;
    }
    in_order_ = 0;
    if (++behind_ < kFrames) return false;
    behind_ = 0;
    if (waited) {
      if (tries_ == kTries) {
        tries_ = 0;
        pause_ = next_pause_;
        next_pause_ = std::min(next_pause_ * 2, kPause * 64);
        return false;
      }
      ++tries_;
    } else {
      const double gpu = g_timer.RecentMs();
      if (gpu <= 0.0 || interval <= 0.0 || gpu >= kGpuShare * interval) return false;
    }
    g_last_image_wait_ms = 0.0;
    skipped_.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  // Frames not shown since the last call, for the log.
  uint32_t TakeSkipped() { return skipped_.exchange(0, std::memory_order_relaxed); }

 private:
  // Of the thread that presents: the Presents in a row in that state, and out of it; the frames not shown for the
  // image's wait since it was last out of it; the Presents left without looking at that wait, and the next such pause.
  uint32_t behind_ = 0, in_order_ = 0, tries_ = 0, pause_ = 0, next_pause_ = kPause;
  std::atomic<uint32_t> skipped_{0};
} g_display_drain;
// native_x_renderer_display_queue_drain, set at each frame's end (ExecuteFrameEnd).
std::atomic<bool> g_display_drain_on{false};

// A frame image at the swap chain's size and format (created again when it changes).
bool EnsureFrameImage(FrameImage& image) {
  const auto& desc = g_device->swap_chain()->GetDesc();
  if (!image.texture || image.texture->GetDesc().Width != desc.Width ||
      image.texture->GetDesc().Height != desc.Height) {
    TextureDesc texture;
    texture.Name = "NativeXRenderer frame image";
    texture.Type = RESOURCE_DIM_TEX_2D;
    texture.Width = desc.Width;
    texture.Height = desc.Height;
    texture.Format = desc.ColorBufferFormat;
    texture.BindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;
    image = {};
    g_device->device()->CreateTexture(texture, nullptr, &image.texture);
    if (!image.texture) return false;
    image.rtv = image.texture->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    image.srv = image.texture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  }
  return true;
}

// The frame image to compose into (D86).
FrameImage* NextFrameImage() {
  FrameImage& image = g_frame_images[g_next_frame_image];
  g_next_frame_image = (g_next_frame_image + 1) % g_frame_images.size();
  return EnsureFrameImage(image) ? &image : nullptr;
}

// Frame generation (D123): the frame composed into g_frame_generation_image, a frame generated between the last
// one and it, both copied into the swap chain's back buffer and presented, the generated one first: with V-Sync,
// which frame generation turns on, the swap chain shows them a refresh apart. False when there is no image to
// compose into.
bool PresentWithGeneratedFrame(const Command& c) {
  if (!EnsureFrameImage(g_frame_generation_image)) return false;
  auto* context = g_device->context();
  const auto& swap_desc = g_device->swap_chain()->GetDesc();
  if (g_frame_inputs_valid) {
    // The 2D layer's motion over the view's (D124), then FidelityFX's prepare pass on them.
    if (g_profile->overlay_motion) {
      g_overlay_motion.Draw(g_device->device(), context, g_frame_inputs.motion, g_frame_inputs.depth,
                            g_profile->output_width, g_profile->output_height, g_profile->overlay_motion_adjust);
    }
    FrameGeneration::View view;
    view.depth = g_frame_inputs.depth;
    view.motion = g_frame_inputs.motion;
    view.jitter_x = g_frame_inputs.jitter_x;
    view.jitter_y = g_frame_inputs.jitter_y;
    view.camera_near = g_frame_inputs.camera_near;
    view.camera_far = g_frame_inputs.camera_far;
    view.fov_y = g_frame_inputs.fov_y;
    view.reset = g_frame_inputs.reset;
    g_framegen.Prepare(context, view, swap_desc.Width, swap_desc.Height);
  } else {
    g_overlay_motion.Clear();
  }
  g_frame_inputs_valid = false;
  PresentFrontBuffer(c, g_frame_generation_image.rtv);
  auto now = std::chrono::steady_clock::now();
  if (g_last_game_frame != std::chrono::steady_clock::time_point{}) {
    double ms = std::chrono::duration<double, std::milli>(now - g_last_game_frame).count();
    if (ms < 100.0) g_game_frame_ms += (ms - g_game_frame_ms) * 0.1;
  }
  g_last_game_frame = now;
  bool generated = g_framegen.Generate(context, g_frame_generation_image.texture,
                                       g_hudless_this_frame ? g_hudless_image.texture.RawPtr() : nullptr,
                                       g_present_area);
  g_hudless_this_frame = false;
  auto show = [&](ITextureView* srv) {
    const auto& desc = g_device->swap_chain()->GetDesc();
    ITextureView* back_buffer = AcquireBackBuffer();
    Blitter::Rect all{0, 0, desc.Width, desc.Height};
    g_blit.Copy(context, srv, Blitter::Source::kColor, all, back_buffer, all);
    g_overlay.Present(context, back_buffer, desc.Width, desc.Height);
    FinishPresent();
  };
  if (generated) show(g_framegen.output_srv());
  show(g_frame_generation_image.srv);
  g_framegen.EndFrame();
  return true;
}

// Shows the waiting frame `index` (D86): its image copied into the back buffer, then FinishPresent. The frames
// before it are dropped.
void ShowPendingFrameSynced(uint32_t index);
void ShowPendingFrame(uint32_t index) {
  // A synchronization point of the record queue: the frame's end.
  g_device->queue().Sync([index](IDeviceContext*) { ShowPendingFrameSynced(index); });
}
void ShowPendingFrameSynced(uint32_t index) {
  RendererTime time;
  FrameImage& image = g_frame_images[g_pending_frames[index].image];
  if (image.srv) {
    auto* context = g_device->context();
    auto* back_buffer = AcquireBackBuffer();
    const auto& desc = g_device->swap_chain()->GetDesc();
    const auto& from_desc = image.texture->GetDesc();
    Blitter::Rect from{0, 0, from_desc.Width, from_desc.Height}, to{0, 0, desc.Width, desc.Height};
    g_blit.Copy(context, image.srv,
                from_desc.Width == desc.Width && from_desc.Height == desc.Height ? Blitter::Source::kColor
                                                                                 : Blitter::Source::kColorScaled,
                from, back_buffer, to);
  }
  FinishPresent();
  for (uint32_t i = index + 1; i < g_pending_count; ++i) g_pending_frames[i - index - 1] = g_pending_frames[i];
  g_pending_count -= index + 1;
  g_pending_swap.store(g_pending_count ? g_pending_frames[0].tag : 0, std::memory_order_relaxed);
}

// The waiting frames (D86): the newest whose swap has executed is shown (older ones are skipped); with `room`,
// the oldest is shown anyway if the queue is full; one that waited kSwapTimeout is shown. On the renderer's
// thread: before every command, at Present, and when the queue wakes it (the swap observer, or every few
// milliseconds while it waits).
// `check_time`: whether the oldest frame's wait is checked against kSwapTimeout (a clock read).
void PresentPending(bool room = false, bool check_time = true) {
  if (!g_pending_count) return;
  uint64_t executed = g_swaps_executed.load(std::memory_order_acquire);
  int ready = -1;
  for (uint32_t i = 0; i < g_pending_count; ++i) {
    if (executed >= g_pending_frames[i].tag) ready = int(i);
  }
  if (ready >= 0) {
    ++g_pacing.at_swap;
    g_pacing.skipped += uint32_t(ready);
    ShowPendingFrame(uint32_t(ready));
  } else if (room && g_pending_count == kMaxPendingFrames) {
    ++g_pacing.before_swap;
    ShowPendingFrame(0);
  } else if (check_time && std::chrono::steady_clock::now() - g_pending_frames[0].since > kSwapTimeout) {
    ++g_pacing.timed_out;
    ShowPendingFrame(0);
  }
}

void ExecutePresentSynced(const Command& c);
void ExecutePresent(const Command& c) {
  // D162: how far apart the present commands come, for the kinds of frame. The pass timer keeps the record thread
  // off, so with it on the frame's end below is always the synchronized one.
  if (g_passes.enabled()) {
    auto now = std::chrono::steady_clock::now();
    g_present_command_interval =
        g_last_present_command != std::chrono::steady_clock::time_point{}
            ? std::chrono::duration<double, std::milli>(now - g_last_present_command).count()
            : 0.0;
    g_last_present_command = now;
  }
  // With the record thread (D154), the frame's end of the common case is an operation: the renderer's thread goes on
  // with the next frame while the record thread composes and presents this one. The rest (frame generation, the
  // guest's swaps, a window resized or minimized, no record thread) is a synchronization point of the record queue.
  if (g_device->queue().threaded() && !g_frame_generation && !(g_present_with_swaps && c.swap_tag) &&
      !g_pending_count && g_device->SizeUnchanged()) {
    RendererTime time;
    ResetFrameView();
    // PresentFrontBuffer's look-up, on the renderer's thread.
    ResolvedTexture* front = nullptr;
    uint32_t fetch1 = 0;
    if (c.has_texture) {
      fetch1 = c.fetch[1];
      front = g_resolved.FindNewest(GpuAddress(fetch1 & 0xFFFFF000u));
      if (front) g_resolved.MarkUsed(front);
    }
    if (g_draw) g_draw->TargetsChanged();
    g_device->ExpectPresent();
    Record([srv = front ? front->srv : nullptr, width = front ? front->width : 0u,
            height = front ? front->height : 0u, scale = front ? front->scale : g_scale, format = fetch1 & 0x3F,
            swizzle = (c.fetch[3] >> 1) & 0xFFF](IDeviceContext*) {
      // D172: not shown when the display's queue is a frame deeper than it needs; before the back buffer is asked for.
      if (g_display_drain_on.load(std::memory_order_relaxed) && g_display_drain.Skip(true)) {
        FinishPresent(true, false);
        return;
      }
      const auto& desc = g_device->swap_chain()->GetDesc();
      ITextureView* target = AcquireBackBuffer();
      g_present_area[0] = g_present_area[1] = 0;
      g_present_area[2] = int32_t(desc.Width);
      g_present_area[3] = int32_t(desc.Height);
      ComposePicture(srv, width, height, scale, format, swizzle, target);
      g_overlay.Present(g_device->context(), target, desc.Width, desc.Height);
      FinishPresent(true);
    });
    // D165: the batch handed over with the Present. Held until 32 more commands were queued, a light frame's Present (a
    // menu, a video: a batch every 2 to 3 frames) waited for the next frames' commands and went out with them, two or
    // three Presents in a row and then none: the presents' intervals uneven (0.5 ms, then 12), the image a frame or two
    // late.
    g_device->queue().HandOver();
    // The wait for the GPU kMaxFramesInFlight frames back is the renderer's thread's, so that the record thread goes on.
    const double wait_ms = g_device->WaitForExpectedFrames();
    std::lock_guard<std::mutex> lock(g_pacing_mutex);
    g_pacing.wait_ms += wait_ms;
    g_pacing.renderer_ms -= wait_ms;
    g_pacing.max_wait_ms = std::max(g_pacing.max_wait_ms, wait_ms);
    return;
  }
  // A synchronization point of the record queue: the frame's end (composition, Present, pacing, frame generation).
  g_device->queue().Sync([&c](IDeviceContext*) { ExecutePresentSynced(c); });
}
void ExecutePresentSynced(const Command& c) {
  bool with_swap = g_present_with_swaps && c.swap_tag;
  if (with_swap) PresentPending(true);  // room for this frame
  RendererTime time;
  ResetFrameView();
  if (!g_device->UpdateSize()) {
    // Minimized: the frame drawn but not shown is still ended (D125). Returning without it left every frame's work
    // unsubmitted and its uploads held, and after Alt+Tab from exclusive fullscreen DiligentCore's dynamic heap ran
    // out within seconds in a song (16 MB host-visible pages created every 30-80 ms, ~1 GB; then a crash in memcpy).
    if (g_passes.enabled()) g_passes.FrameEnd(g_device->context(), 0.0, 0.0);
    g_timer.End(g_device->context());
    g_device->ExpectPresent();
    g_device->FinishHiddenFrame();
    g_timer.Begin(g_device->context());
    if (g_passes.enabled()) g_passes.FrameBegin(g_device->context());
    if (g_temporal) g_upscaler.RunPending(g_device->context());
    if (g_draw) g_draw->TargetsChanged();
    return;
  }
  const auto& desc = g_device->swap_chain()->GetDesc();
  // With the guest's swaps (D86): composed into a frame image now, shown when the command processor executes the
  // frame's swap, which comes after this command has run (the swap passes the signal gate).
  // Frame generation (D123); not with the guest's swaps (D86) for now.
  if (g_frame_generation && !with_swap && PresentWithGeneratedFrame(c)) return;
  // D-next-19: as with the record thread (D172), before the back buffer is asked for.
  if (!with_swap && g_display_drain_on.load(std::memory_order_relaxed) && g_display_drain.Skip(false)) {
    FinishPresent(false, false);
    return;
  }
  FrameImage* image = with_swap ? NextFrameImage() : nullptr;
  ITextureView* target = image ? image->rtv : AcquireBackBuffer();
  if (g_passes.enabled()) g_passes.Mark(g_device->context(), g_passes.Key(PassTimer::kPresent));
  PresentFrontBuffer(c, target);
  g_overlay.Present(g_device->context(), target, desc.Width, desc.Height);
  if (!image) {
    FinishPresent();
    return;
  }
  g_pending_frames[g_pending_count++] = {c.swap_tag, uint32_t(image - g_frame_images.data()),
                                         std::chrono::steady_clock::now()};
  g_pending_swap.store(g_pending_frames[0].tag, std::memory_order_relaxed);
  PresentPending();
}

// Runs a command on the renderer's thread (or right away without it).
void Execute(Command& c);

// ---------------------------------------------------------------------------------------------------
// Capturing, on the game's render thread (D71): what each call needs from guest memory and the tracker, read
// before the call returns to the game.

void PublishHookCommands();

// One command of the game's D3D calls: filled, then published when it goes out of scope. Without a lock: the D3D
// device is used by one thread at a time, and the game's hooks' commands wait in g_hook_commands (D140). A draw
// publishes without a fence (`urgent` false, CommandQueue::Publish).
class Capture {
 public:
  explicit Capture(Command::Type type, bool urgent = true) : command(Start(type)), urgent_(urgent) {}
  ~Capture() { g_queue.Publish(urgent_); }
  Capture(const Capture&) = delete;
  Capture& operator=(const Capture&) = delete;

  Command& command;

 private:
  static Command& Start(Command::Type type) {
    if (g_hook_commands_pending.load(std::memory_order_acquire)) PublishHookCommands();
    Command& c = g_queue.Next();
    c.type = type;
    ++g_captured;
    // A history reset the game asked for (D158): a load first, so that the usual capture costs no exchange.
    if (g_history_reset_asked.load(std::memory_order_relaxed)) {
      c.reset_history = g_history_reset_asked.exchange(false, std::memory_order_relaxed);
    }
    return c;
  }
  bool urgent_;
};

// The game's hooks' commands, in the order they came, before the D3D call's command that follows them: on the same
// thread, the order they had among the game's calls.
void PublishHookCommands() {
  {
    std::lock_guard lock(g_hook_commands_mutex);
    std::swap(g_hook_commands, g_hook_commands_taken);
    g_hook_commands_pending.store(false, std::memory_order_relaxed);
  }
  for (const HookCommand& h : g_hook_commands_taken) {
    Command& c = g_queue.Next();
    c.type = h.type;
    c.on = h.on;
    c.has_matrix = h.has_matrix;
    if (h.has_matrix) c.matrix = h.matrix;
    ++g_captured;
    g_queue.Publish();
  }
  g_hook_commands_taken.clear();
}

void AddHookCommand(const HookCommand& h) {
  std::lock_guard lock(g_hook_commands_mutex);
  g_hook_commands.push_back(h);
  g_hook_commands_pending.store(true, std::memory_order_release);
}

void CaptureClear(PPCContext& ctx, const uint8_t* base) {
  uint32_t device = ctx.r3.u32, flags = ctx.r4.u32, rect = ctx.r5.u32, color = ctx.r6.u32;
  Capture capture(Command::Type::kClear);
  Command& c = capture.command;
  c.r = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32};
  c.f1 = ctx.f1.f64;
  c.has_rect = rect != 0;
  if (c.has_rect) {
    for (uint32_t i = 0; i < 4; ++i) c.rect[i] = int32_t(Load32(base, rect + 4 * i));
  }
  c.on = g_in_begin_tiling;  // D170
  for (uint32_t i = 0; i < 4; ++i) {
    if (flags & (1u << i)) c.surfaces[i] = ReadBoundSurface(base, device, i);
  }
  if (flags & 0x30) c.surfaces[4] = ReadBoundSurface(base, device, 4);
  if (color) {
    c.has_color = true;
    for (uint32_t i = 0; i < 4; ++i) c.color[i] = GuestFloat(base, color + 4 * i);
  }
}

// An inline draw's vertices and indices are in the command buffer, which the library reuses on its own
// schedule: they are copied into the command. Its stream is vertex fetch constant 95 (fetch slot 31, rule 3 of
// xdk-d3d-reference.md); DMA indices are at VGT_DMA_BASE. The draw's own packets write both, and the draw
// initiator (rule 11): they are read from its scan, the register file being on the renderer's thread (D73).
void CaptureInlineData(const StateTracker& tracker, const uint8_t* base, Command& c) {
  auto copy = [&](uint32_t address, uint32_t size) {
    constexpr uint32_t kMaxSize = 1u << 20;
    if (!size || size > kMaxSize || c.copy_count >= c.copies.size()) return;
    const uint8_t* source = base + (0xA0000000u | (address & 0x1FFFFFFFu));
    c.copies[c.copy_count++] = {address, uint32_t(c.data.size()), size};
    c.data.insert(c.data.end(), source, source + size);
  };
  uint32_t fetch0, fetch1;
  if (tracker.LastWrite(rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 31 * 6 + 4, fetch0) &&
      tracker.LastWrite(rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 31 * 6 + 5, fetch1) &&
      (fetch0 & 3) == uint32_t(rg::xenos::FetchConstantType::kVertex)) {
    copy(fetch0 & ~3u, ((fetch1 >> 2) & 0xFFFFFF) * 4);
  }
  uint32_t initiator, dma_base;
  if (tracker.LastWrite(rg::XE_GPU_REG_VGT_DRAW_INITIATOR, initiator) && ((initiator >> 6) & 3) == 0 &&
      tracker.LastWrite(rg::XE_GPU_REG_VGT_DMA_BASE, dma_base)) {  // DMA indices: 16 or 32 bits each
    copy(dma_base, (initiator >> 16) * ((initiator >> 11) & 1 ? 4 : 2));
  }
}

void CaptureDraw(const TrackedCall& tracked, StateTracker& tracker, const uint8_t* base) {
  Capture capture(Command::Type::kDraw, false);
  Command& c = capture.command;
  c.call = tracked.call;
  tracker.TakeRecord(c.registers);
  for (uint32_t i = 0; i < 5; ++i) c.surfaces[i] = ReadBoundSurface(base, tracked.device, i);
  c.programs[0] = tracker.vertex_program_ptr();
  c.programs[1] = tracker.pixel_program_ptr();
  if ((Info(tracked.call).flags & kInlineEnd) || tracked.call == Call::kDrawVerticesUP) {
    CaptureInlineData(tracker, base, c);
  }
}

void CaptureResolve(const uint8_t* base, const Arguments& a, const PacketScan& scan) {
  uint32_t device = a.r[0], flags = a.r[1], source_rect = a.r[2], texture = a.r[3], dest_point = a.r[4];
  Capture capture(Command::Type::kResolve);
  Command& c = capture.command;
  c.r = a.r;
  c.f1 = a.f1;
  c.surfaces[0] = ReadBoundSurface(base, device, std::min(flags & 7u, 4u));
  if (texture) {
    // The destination texture's fetch constant (ObjectLayout::texture_fetch).
    c.has_texture = true;
    uint32_t fetch = texture + g_profile->objects.texture_fetch;
    for (uint32_t i = 0; i < 6; ++i) c.fetch[i] = Load32(base, fetch + 4 * i);
    std::lock_guard lock(g_unread_mutex);  // D171
    g_unread_resolves.insert(GpuAddress(c.fetch[1] & 0xFFFFF000u));
  }
  if (source_rect) {
    c.has_source_rect = true;
    for (uint32_t i = 0; i < 4; ++i) c.source_rect[i] = int32_t(Load32(base, source_rect + 4 * i));
  }
  if (dest_point) {
    c.has_dest_point = true;
    c.dest_point = {int32_t(Load32(base, dest_point)), int32_t(Load32(base, dest_point + 4))};
  }
  // The RB_COPY_DEST_INFO the call wrote: its last non-zero value (the library resets the copy registers
  // afterwards); the stencil a depth clear writes, from RB_DEPTH_CLEAR (D80).
  for (const auto& [reg, value] : scan.writes) {
    if (reg == kRbCopyDestInfo && value) c.dest_info = value;
    if (reg == kRbDepthClear) c.clear_stencil = value & 0xFF;
  }
  // The clears after the copy (D80): the color (a D3DVECTOR4 at r10) and the depth surface.
  if ((flags & 0x100) && a.r[7]) {
    c.has_color = true;
    for (uint32_t i = 0; i < 4; ++i) c.color[i] = GuestFloat(base, a.r[7] + 4 * i);
  }
  if (flags & 0x200) c.surfaces[4] = ReadBoundSurface(base, device, 4);
  c.scene_caller = a.lr == g_profile->scene_resolve_caller &&
                   (!g_profile->scene_resolve_outer_caller || a.outer_lr == g_profile->scene_resolve_outer_caller);
  c.caller = a.lr;
  c.outer_caller = a.outer_lr;
}

// BeginTiling(dev, flags, count, tileRects*, clearColor*, Z (f1), stencil): the size of the image the tiles
// cover together.
void CaptureBeginTiling(const uint8_t* base, const Arguments& a) {
  constexpr uint32_t kMaxTiles = 32;  // EDRAM holds 2048 of its own tiles; games use two or three
  constexpr int32_t kMaxSize = 8192;  // the largest guest surface
  uint32_t count = a.r[2], rects = a.r[3];
  Capture capture(Command::Type::kBeginTiling);
  Command& c = capture.command;
  c.count = count;
  c.width = c.height = 0;  // a reused slot keeps the last command's (Command::Reset)
  c.r = {};                // r[0], r[1]: the largest tile's width and height (D169)
  for (uint32_t i = 0; rects && i < std::min(count, kMaxTiles); ++i) {
    int32_t x1 = int32_t(Load32(base, rects + 16 * i)), y1 = int32_t(Load32(base, rects + 16 * i + 4));
    int32_t x2 = int32_t(Load32(base, rects + 16 * i + 8)), y2 = int32_t(Load32(base, rects + 16 * i + 12));
    x1 = std::clamp(x1, 0, kMaxSize), y1 = std::clamp(y1, 0, kMaxSize);
    x2 = std::clamp(x2, 0, kMaxSize), y2 = std::clamp(y2, 0, kMaxSize);
    c.width = std::max(c.width, uint32_t(x2));
    c.height = std::max(c.height, uint32_t(y2));
    c.r[0] = std::max(c.r[0], uint32_t(std::max(0, x2 - x1)));
    c.r[1] = std::max(c.r[1], uint32_t(std::max(0, y2 - y1)));
  }
}

// EndTiling(dev, resolveFlags, resolveRects*, destTexture, clearColor*, Z (f1), stencil, params). With a destination
// the library resolves the tiles itself (D167): per tile, SetPredication of its bins and a Resolve of its rectangle into
// destTexture at the tile's corner, clearing with the tiling's values on every tile but the last, which takes the
// caller's flags. NativeXRenderer draws the pass once, into targets the tiles cover together (D60), so that is one
// Resolve of the whole tiled area into the destination at (0, 0) with the caller's flags: captured here in a Resolve's
// shape (its r3..r10, surfaces, fetch constant, RB_COPY_DEST_INFO), for ExecuteEndTiling. Rock Band 2 ends each frame
// so, into its front buffer (flags 0); GH Metallica's code does the same (flags 0x300) but its trace never tiled.
void CaptureEndTiling(const uint8_t* base, const Arguments& a, const PacketScan& scan) {
  uint32_t device = a.r[0], flags = a.r[1], texture = a.r[3], clear_color = a.r[4];
  Capture capture(Command::Type::kEndTiling);
  Command& c = capture.command;
  c.on = texture != 0;
  if (!c.on) return;
  // Resolve(dev, flags, srcRect, destTexture, destPoint, level, slice, clearColor): the whole area, at (0, 0).
  c.r = {device, flags, 0, texture, 0, 0, 0, clear_color};
  c.f1 = a.f1;
  c.surfaces[0] = g_end_tiling_surface;
  c.has_texture = true;
  uint32_t fetch = texture + g_profile->objects.texture_fetch;
  for (uint32_t i = 0; i < 6; ++i) c.fetch[i] = Load32(base, fetch + 4 * i);
  for (const auto& [reg, value] : scan.writes) {
    if (reg == kRbCopyDestInfo && value) c.dest_info = value;
    if (reg == kRbDepthClear) c.clear_stencil = value & 0xFF;
  }
  if ((flags & 0x100) && clear_color) {
    c.has_color = true;
    for (uint32_t i = 0; i < 4; ++i) c.color[i] = GuestFloat(base, clear_color + 4 * i);
  }
  if (flags & 0x200) c.surfaces[4] = ReadBoundSurface(base, device, 4);
  c.caller = a.lr;
}

// Query Issue(query, flags): the address its EVENT_WRITE_ZPD points at (see ExecuteQuery).
void CaptureQuery(const Arguments& a, const PacketScan& scan) {
  constexpr uint32_t kRbSampleCountAddr = 0x2325;
  uint32_t address = 0;
  for (const auto* writes : {&scan.writes, &scan.predicated_writes}) {
    for (const auto& [reg, value] : *writes) {
      if (reg == kRbSampleCountAddr) address = value;
    }
  }
  if (!address) return;
  Capture capture(Command::Type::kQuery);
  capture.command.r = a.r;
  capture.command.address = address;
  // D192: an end is the query object's next use, which its GetData answers.
  if (g_queries_per_use && (a.r[1] & 1) && !(a.r[1] & 2)) {
    QueryUse& use = g_query_uses[a.r[0]];
    use.use = ++g_last_query_use;
    use.frame = g_game_frame;
    capture.command.query_use = use.use;
  }
}

// Present: the front buffer's fetch constant. The tracker's record goes too, so that it stays short in
// frames without draws.
void CapturePresent(StateTracker& tracker, const uint8_t* base) {
  Capture capture(Command::Type::kPresent);
  Command& c = capture.command;
  // The swap that shows this frame (D86): the game's Present has called VdSwap by now; one that calls it later
  // gets the next number all the same.
  if (g_present_with_swaps) {
    uint64_t issued = 0, executed = 0;
    g_graphics->GetSwapCounts(issued, executed);
    c.swap_tag = std::max(issued, g_last_swap_tag + 1);
    g_last_swap_tag = c.swap_tag;
  }
  tracker.TakeRecord(c.registers);
  if (g_front_buffer) {
    c.has_texture = true;
    uint32_t fetch = g_front_buffer + g_profile->objects.texture_fetch;
    for (uint32_t i = 0; i < 6; ++i) c.fetch[i] = Load32(base, fetch + 4 * i);
  }
}

}  // namespace

void DetachTitle() {
  // The game's threads have stopped: no command comes after the ones queued. The thread stops first, the command
  // processor next (the driver's base): its gate's waits return once the thread has stopped, and the thread's poller
  // reads the command processor's swap counts.
  g_queue.Stop();
  // D-next-4: the record thread (D154) runs what is still queued and stops here, while the targets, the resolved
  // textures, the blitter and the draw it uses are alive; left to the device's destructor at the process's exit, it ran
  // after those globals' destructors (declared after g_device, destroyed before it) and crashed in a queued resolve's
  // copy (GH Warriors of Rock closed with Alt+F4, exit code 0xC0000005). After it, an operation runs where it is pushed.
  if (g_device) {
    g_device->queue().SetThreaded(false);
    g_device->queue().SetDelay(0);
  }
  g_graphics = nullptr;
  // The guest memory's mirror, the primitive processor and the resolved textures' watch each hold a write listener of
  // the title's context, which the SDK's unload waits for (D196).
  g_draw.reset();
  g_resolved.Watch(nullptr);
}

void RecordOverlays(ImDrawData& draw_data) {
  if (!g_device || !g_device->swap_chain()) return;
  const auto& desc = g_device->swap_chain()->GetDesc();
  g_overlay.Record(draw_data, desc.Width, desc.Height);
}

bool Initialize(const Profile& profile, GpuHooks* graphics, void* native_window,
                const std::filesystem::path& cache_root) {
  g_profile = &profile;
  g_cache_root = cache_root;
  // Before taking the window's swap chain: if the profile is incomplete, the Xenos path draws.
  if (!DeviceLayoutComplete(profile.device, "renderer")) {
    return false;
  }
  const ObjectLayout& o = profile.objects;
  if (o.texture_fetch == kUnknown || o.surface_info == kUnknown || o.surface_color_depth_info == kUnknown ||
      o.surface_size == kUnknown || !o.surface_width_minus_one.bits || !o.surface_height_minus_one.bits) {
    REXLOG_WARN("[native_x_renderer] renderer: the profile's object layout lacks the texture or surface fields; off");
    return false;
  }
  if (!graphics || !native_window) {
    REXLOG_ERROR("[native_x_renderer] renderer: needs the command processor's hooks and the game's window; off");
    return false;
  }

  // The window holds NativeXRenderer's swap chain: the native driver gives the SDK no presenter (D195). No fallback
  // to the Xenos path here: the driver's start fails, and the launcher offers the Xenos path.
  auto device = std::make_unique<Device>();
  auto fall_back = [&](const char* reason) {
    g_blit = Blitter();
    device.reset();
    REXLOG_ERROR("[native_x_renderer] renderer: {}", reason);
    return false;
  };
  // FSR 3.1 picks 16-bit shaders where the GPU has them: the device enables them then (D116).
  bool fsr = GetSettings().antialiasing.Get().rfind("fsr", 0) == 0;
  if (!device->Create(native_window, fsr) || !g_blit.Initialize(device->device()) ||
      !g_filter.Initialize(device->device())) {
    return fall_back("no host device");
  }
  if (!graphics->SetHostRendering(false)) {
    return fall_back("the command processor cannot turn host rendering off");
  }
  // The render scale (D37): the largest at which the game's image fits the output, which is the swap chain
  // (the monitor in fullscreen, the window's client area otherwise), at least 1, at most what the largest
  // texture allows; or the native_x_renderer_resolution_scale override.
  // Filling the output (D43): when the game widens its cameras, the scale is per axis, so that the image
  // has the output's aspect ratio; the vertical scale is the one computed or forced, and the horizontal one
  // follows from the output's aspect ratio. native_x_renderer_aspect (D104) asks for another ratio than the
  // output's: the image has that one, as large as fits the output, and the presentation centers it with bars.
  {
    const auto& output = device->swap_chain()->GetDesc();
    uint32_t guest_width = std::max(profile.output_width, 1u), guest_height = std::max(profile.output_height, 1u);
    double guest_aspect = double(guest_width) / guest_height;
    double output_aspect = output.Height ? double(output.Width) / output.Height : guest_aspect;
    double asked_aspect = GetSettings().aspect.Get();
    double image_aspect = asked_aspect > 0.0 ? asked_aspect : output_aspect;
    bool fill = profile.widens_cameras && GetSettings().fill_screen.Get() &&
                std::abs(image_aspect / guest_aspect - 1.0) > 0.01;
    double fit = fill ? std::min(double(output.Height) / guest_height,
                                 double(output.Width) / (guest_width * image_aspect / guest_aspect))
                      : std::min(double(output.Width) / guest_width, double(output.Height) / guest_height);
    double forced = GetSettings().resolution_scale.Get();
    uint32_t max_dimension = device->device()->GetAdapterInfo().Texture.MaxTexture2DDimension;
    double factor = fill ? image_aspect / guest_aspect : 1.0;
    double max_scale =
        max_dimension ? double(max_dimension) / std::max(guest_width * std::max(factor, 1.0), double(guest_height))
                      : 1.0;
    double highest = std::max(max_scale, 1.0);
    // D175: a forced scale may go below 1 (the whole image below the game's resolution), down to kLowestScale; the one
    // from the output stays at least 1 (D37).
    double lowest = forced > 0.0 ? kLowestScale : 1.0;
    double scale = std::clamp(forced > 0.0 ? forced : fit, std::min(lowest / std::min(factor, 1.0), highest), highest);
    // A taller output keeps the horizontal scale at least 1 (the vertical one grows instead).
    g_scale.y = float(scale);
    g_scale.x = float(scale * factor);
    g_aspect_factor = double(g_scale.x) / double(g_scale.y);
    REXLOG_INFO("[native_x_renderer] render scale {:.4f} x {:.4f} ({}{}): the game's {}x{} rendered at {}x{}, for a {}x{} "
                "output",
                g_scale.x, g_scale.y, forced > 0.0 ? "native_x_renderer_resolution_scale" : "from the output",
                fill ? std::format(", filling it: the game's cameras widened by {:.4f}", g_aspect_factor) : "",
                guest_width, guest_height, g_scale.HostWidth(guest_width), g_scale.HostHeight(guest_height),
                output.Width, output.Height);
  }
  g_targets.Initialize(device->device(), g_scale);
  g_resolved.Initialize(device->device(), g_scale);
  g_below_guest = g_scale.x < 1.0f || g_scale.y < 1.0f;
  if (g_below_guest) {
    REXLOG_INFO("[native_x_renderer] the render scale is below 1 (D175): the targets of the game's {}x{} output at "
                "{}x{}, every smaller one at least at its own size (scale 1), the shadow maps at least at scale 1",
                profile.output_width, profile.output_height, g_scale.HostWidth(profile.output_width),
                g_scale.HostHeight(profile.output_height));
  }
  // The shadow maps' scale (D92): at least native_x_renderer_shadow_scale on both axes, when that is above the render
  // scale; at most what the largest texture allows for a 2048x2048 map.
  {
    double asked = GetSettings().shadow_scale.Get();
    if (g_below_guest) asked = std::max(asked, 1.0);  // D175
    uint32_t max_dimension = device->device()->GetAdapterInfo().Texture.MaxTexture2DDimension;
    double highest = max_dimension ? double(max_dimension) / 2048.0 : 1.0;
    double shadow = std::min(asked, highest);
    g_shadow_scaled = shadow > double(std::max(g_scale.x, g_scale.y));
    if (g_shadow_scaled) {
      g_shadow_scale.x = g_shadow_scale.y = float(shadow);
      g_targets.SetShadowScale(g_shadow_scale);
      g_resolved.SetShadowScale(g_shadow_scale);
      REXLOG_INFO("[native_x_renderer] shadow maps at scale {:.4f} (native_x_renderer_shadow_scale; the render scale is "
                  "{:.4f} x {:.4f}): a 1024x1024 map is {}x{} on the host",
                  shadow, g_scale.x, g_scale.y, g_shadow_scale.HostWidth(1024), g_shadow_scale.HostHeight(1024));
    }
  }
  // The alpha of 2_10_10_10_FLOAT resolves at the host's precision (D137), when the profile asks for it.
  g_float_7e3_full_alpha = profile.float_7e3_full_alpha && GetSettings().float_7e3_full_alpha.Get();
  if (g_float_7e3_full_alpha) {
    REXLOG_INFO("[native_x_renderer] resolves of 2_10_10_10_FLOAT targets keep their alpha at the host's precision "
                "(D137)");
  }
  // The reduced copies of the screen at scale 1 (D127), when the profile asks for it and the render scale is above 1.
  g_unscaled_fractions = profile.unscaled_screen_fractions &&
                         GetSettings().unscaled_screen_fractions.Get() && g_scale.scaled();
  if (g_unscaled_fractions) {
    REXLOG_INFO("[native_x_renderer] reduced copies of the screen at the game's resolution (D127): the surfaces of the "
                "{}x{} output divided by a whole number ({}x{}, {}x{}...) and the textures resolved through them at "
                "scale 1",
                profile.output_width, profile.output_height, profile.output_width / 2, profile.output_height / 2,
                profile.output_width / 4, profile.output_height / 4);
  }
  // The picture's first row and column (D-next-11), when the profile asks for it and the render scale is above 1.
  g_fill_screen_edge = profile.fill_screen_edge && GetSettings().fill_screen_edge.Get() &&
                       (g_scale.UndrawnColumns() || g_scale.UndrawnRows());
  if (g_fill_screen_edge) {
    REXLOG_INFO("[native_x_renderer] the picture's edge (D-next-11): the first {} columns and {} rows, which the game's "
                "full-screen backgrounds do not reach at this scale, show the next one's",
                g_scale.UndrawnColumns(), g_scale.UndrawnRows());
  }
  // Occlusion queries measured here and answered to the command processor (D32); without them it
  // reports its fake sample count. The SDK's occlusion_query_enable (on by default) decides, as on the Xenos
  // path: a game that turns it off keeps the fake count (D67). Unregistered (no GPU plugin): on.
  bool measure_queries = !internal::Guest().settings || internal::Guest().settings->occlusion_query_enable.Get();
  g_queries_on = measure_queries && g_queries.Initialize(device->device()) &&
                 graphics->SetOcclusionQueryResolver(&OcclusionQueries::Resolve, &g_queries);
  // D192: GetData answers each use with its own count, for a game that reads its queries a frame later and gives its
  // query objects to different things.
  g_queries_per_use = g_queries_on && profile.queries_answered_per_use && GetSettings().queries_per_use.Get();
  g_queries_submitted = g_queries_per_use && GetSettings().query_submit.Get();
  if (g_queries_per_use) {
    REXLOG_INFO("[native_x_renderer] occlusion queries answered per use (D192): Query GetData gives each use its own "
                "count, waiting up to {} ms for the GPU, else \"not ready\"; {}",
                GetSettings().query_wait_ms.Get(),
                g_queries_submitted ? "each query's end submits the commands so far (D193)"
                                    : "the frame's commands submitted at its Present");
  }
  // Samples are counted at the render scale and reported at the game's (D32, D37).
  g_queries.SetSampleScale(double(g_scale.x) * double(g_scale.y));
  if (!measure_queries) {
    REXLOG_INFO("[native_x_renderer] occlusion queries not measured (gpu.xenos.occlusion_query_enable = false): the command "
                "processor's fake sample count, as on the Xenos path");
  } else if (!g_queries_on) {
    REXLOG_WARN("[native_x_renderer] occlusion queries not measured (no device support)");
  }
  // The guest's display gamma ramp (D36); without it the front buffer is presented as it is.
  g_gamma.Initialize(device->device(), graphics, GetSettings().fast_gamma.Get());
  // The SDK's dialogs (D75): without them a game that asks for text (GRAW's new game) waits on a black screen.
  if (!g_overlay.Initialize(device->device(), device->swap_chain()->GetDesc().ColorBufferFormat)) {
    REXLOG_WARN("[native_x_renderer] the SDK's dialogs cannot be drawn (no overlay pipeline)");
  }
  // Antialiasing (D41), where the profile names the finished scene's resolve.
  {
    std::string name = GetSettings().antialiasing.Get();
    // DLSS or FSR 3.1 on the main 3D view, before the game's post-processing, in place of the antialiasing of the
    // finished scene: DLAA or FSR's native AA at the render resolution (D47, D116), or an upscaling mode from a lower
    // one (D49). SMAA where the provider is not available.
    using Provider = Upscaler::Provider;
    static constexpr struct {
      const char* name;
      Upscaler::Mode mode;
      Provider provider;
    } kTemporalModes[] = {{"dlaa", Upscaler::Mode::kDlaa, Provider::kDlss},
                          {"dlss_quality", Upscaler::Mode::kQuality, Provider::kDlss},
                          {"dlss_balanced", Upscaler::Mode::kBalanced, Provider::kDlss},
                          {"dlss_performance", Upscaler::Mode::kPerformance, Provider::kDlss},
                          {"dlss_ultra_performance", Upscaler::Mode::kUltraPerformance, Provider::kDlss},
                          {"fsr_native", Upscaler::Mode::kDlaa, Provider::kFsr},
                          {"fsr_quality", Upscaler::Mode::kQuality, Provider::kFsr},
                          {"fsr_balanced", Upscaler::Mode::kBalanced, Provider::kFsr},
                          {"fsr_performance", Upscaler::Mode::kPerformance, Provider::kFsr},
                          {"fsr_ultra_performance", Upscaler::Mode::kUltraPerformance, Provider::kFsr}};
    for (const auto& entry : kTemporalModes) {
      if (name != entry.name) continue;
      uint32_t guest_width = std::max(profile.output_width, 1u), guest_height = std::max(profile.output_height, 1u);
      uint32_t width = g_scale.HostWidth(guest_width), height = g_scale.HostHeight(guest_height);
      g_upscaler.SetFrameGenerationInputs(GetSettings().frame_generation.Get());
      // DLSS's model (D156): NGX's render preset hint, and NGX's own log when asked for.
      if (entry.provider == Provider::kDlss) {
        g_upscaler.SetDlssModel(GetSettings().dlss_model.Get(), GetSettings().dlss_log.Get());
      }
      g_temporal = g_upscaler.Initialize(device->device(), width, height, entry.mode, entry.provider);
      const char* provider = entry.provider == Provider::kFsr ? "FSR 3.1" : "DLSS";
      // D164: the evaluation one frame late, with a DLSS mode that upscales and without frame generation only. DLAA
      // has no reduced targets: its color is the scene's own target, also its output, which the frame draws into after
      // the upscale point, so a late evaluation would read the frame's last image instead of the view.
      if (GetSettings().upscale_late.Get()) {
        bool late = g_temporal && entry.provider == Provider::kDlss && g_upscaler.upscales() &&
                    !GetSettings().frame_generation.Get();
        g_upscaler.SetLate(late);
        REXLOG_INFO("[native_x_renderer] native_x_renderer_upscale_late: {} (D164)",
                    late ? "DLSS's evaluation one frame late, first thing in the next frame"
                         : "not applied: it needs a DLSS mode that upscales (not DLAA), without frame generation");
      }
      name = g_temporal ? "off" : "smaa";
      g_object_motion = g_temporal && GetSettings().object_motion.Get();
      g_camera_vote = g_temporal && GetSettings().camera_vote.Get();
      // D119: the main 3D view from the game's hooks, or found from the draws up to the profile's upscale point (with
      // the camera vote; an upscaling mode's reduced targets from the frame's start, D121). Neither: SMAA, as DLSS
      // would never run.
      std::string views = GetSettings().views.Get();
      bool hooks = views == "hooks" || (views != "auto" && profile.view_hooks);
      g_auto_views = g_temporal && !hooks && profile.upscale_resolve_caller;
      if (g_auto_views) {
        g_camera_vote = true;
      } else if (g_temporal && !hooks) {
        REXLOG_WARN("[native_x_renderer] {}: the game marks no views and its profile names no upscale point (D119): "
                    "SMAA instead", g_upscaler.Name());
        g_temporal = false;
      }
      g_object_motion = g_object_motion && g_temporal;
      g_camera_vote = g_camera_vote && g_temporal;
      name = g_temporal ? "off" : "smaa";
      if (g_temporal && g_upscaler.upscales()) {
        g_reduced = true;
        g_reduced_scale.x = float(g_upscaler.input_width()) / float(guest_width);
        g_reduced_scale.y = float(g_upscaler.input_height()) / float(guest_height);
        g_targets.SetReducedScale(g_reduced_scale);
        g_resolved.SetReducedScale(g_reduced_scale);  // D159's reduced variants
      }
      std::string what = !g_temporal ? std::format("{} not available, SMAA instead", provider)
                         : g_reduced ? std::format("{} (experimental, D53): the 3D view drawn at {}x{} (scale "
                                                   "{:.3f}x{:.3f}), upscaled to {}x{} by {}",
                                                   g_upscaler.Name(), g_upscaler.input_width(),
                                                   g_upscaler.input_height(), g_reduced_scale.x, g_reduced_scale.y,
                                                   width, height, provider)
                         : entry.provider == Provider::kFsr
                             ? std::string("FSR 3.1 Native AA (AMD FSR 3.1 at the render resolution)")
                             : std::string("DLAA (NVIDIA DLSS at the render resolution)");
      REXLOG_INFO("[native_x_renderer] antialiasing: {}{}{}", what,
                  g_temporal ? (g_object_motion ? ", with the motion of objects that move on their own"
                                            : ", with the camera's motion only")
                         : "",
                  g_auto_views    ? "; the main 3D view and the camera's motion found from the draws (D118, D119)"
                  : g_camera_vote ? "; the camera's motion from a vote of the main view's draws (D118)"
                                  : "");
      // D161: the view's jitter for the draws after the upscale point that test depth against it.
      g_jitter_after_view = g_temporal && profile.jitter_after_view;
      if (g_jitter_after_view) {
        REXLOG_INFO("[native_x_renderer] {}: after the upscale point, a perspective draw of the output's size that "
                    "tests depth against the main 3D view's depth gets the view's jitter (D161)",
                    g_upscaler.Name());
      }
      // D159: the main 3D view over two frames, for a game whose profile names the copy that pauses it.
      g_pair_views = g_auto_views && profile.view_pause_outer_caller != 0;
      if (g_pair_views) {
        std::string point = profile.upscale_resolve_outer_caller
                                ? std::format("at the copy from {:#x}", profile.upscale_resolve_outer_caller)
                                : std::string("at the next copy of that size through it");
        REXLOG_INFO("[native_x_renderer] {}: the main 3D view may span two frames (D159): the copy of the output's "
                    "size returning to {:#x} from {:#x} pauses it, without {}, and the rest of that frame is drawn at "
                    "the render scale; the next frame takes the view up with the same jitter{}, and {} runs once a "
                    "pair, {}; its history, the draws' matching (D48) and the camera vote (D118) go from pair to pair; "
                    "a frame the game draws whole is one view, as before",
                    g_upscaler.Name(), profile.upscale_resolve_caller, profile.view_pause_outer_caller, provider,
                    g_reduced ? " and the reduced targets" : "", provider, point);
      }
    }
    // D174: the main 3D view smaller, scaled up at the upscale point by FSR 1, NIS or bilinear: the reduced targets and
    // the views as the upscaling modes have them (D49, D119, D121, D159), without jitter, motion vectors or the vote.
    double scene_scale = GetSettings().scene_scale.Get();
    if (scene_scale > 0.0 && scene_scale < 0.999) {
      std::string views = GetSettings().views.Get();
      bool hooks = views == "hooks" || (views != "auto" && profile.view_hooks);
      if (g_temporal) {
        REXLOG_INFO("[native_x_renderer] native_x_renderer_scene_scale ignored with {} (D174)", g_upscaler.Name());
      } else if (g_below_guest) {
        REXLOG_INFO("[native_x_renderer] native_x_renderer_scene_scale ignored: the whole image is below the game's "
                    "resolution already (D175)");
      } else if (!hooks && !profile.upscale_resolve_caller) {
        REXLOG_WARN("[native_x_renderer] native_x_renderer_scene_scale: the game marks no views and its profile names "
                    "no upscale point (D119): the 3D view at the render resolution");
      } else {
        uint32_t guest_width = std::max(profile.output_width, 1u), guest_height = std::max(profile.output_height, 1u);
        uint32_t width = g_scale.HostWidth(guest_width), height = g_scale.HostHeight(guest_height);
        double fraction = std::max(scene_scale, 0.125);
        uint32_t input_width = std::max(1u, uint32_t(std::lround(width * fraction)));
        uint32_t input_height = std::max(1u, uint32_t(std::lround(height * fraction)));
        g_spatial = true;
        g_auto_views = !hooks;
        g_pair_views = g_auto_views && profile.view_pause_outer_caller != 0;
        g_reduced = true;
        g_reduced_scale.x = float(input_width) / float(guest_width);
        g_reduced_scale.y = float(input_height) / float(guest_height);
        g_targets.SetReducedScale(g_reduced_scale);
        g_resolved.SetReducedScale(g_reduced_scale);
        Scaling::Filter filter = Scaling::ParseFilter(GetSettings().scaling.Get());
        g_scene_scaling.Initialize(device->device(), filter, float(GetSettings().sharpness.Get()),
                                   "the 3D view (D174)");
        REXLOG_INFO("[native_x_renderer] the main 3D view drawn at {}x{} ({:.0f} % of the render resolution, scale "
                    "{:.3f}x{:.3f}; native_x_renderer_scene_scale, D174), scaled up to {}x{} by {} {}; the HUD and "
                    "the game's effects at {}x{}",
                    input_width, input_height, fraction * 100.0, g_reduced_scale.x, g_reduced_scale.y, width, height,
                    Scaling::FilterName(filter),
                    g_auto_views ? std::format("at the copy from {:#x} (the view found from the draws, D119{})",
                                               profile.upscale_resolve_caller, g_pair_views ? ", over two frames: D159"
                                                                                            : "")
                                 : std::string("at the view's end (the game's view hooks)"),
                    width, height);
      }
    }
    // D178: ambient occlusion of our own at the main 3D view's end, which it finds from the draws as D174 does when
    // nothing else does.
    AmbientOcclusion::Settings ao;
    ao.quality = AmbientOcclusion::ParseQuality(GetSettings().ao.Get());
    if (ao.quality != AmbientOcclusion::Quality::kOff) {
      std::string views = GetSettings().views.Get();
      bool hooks = views == "hooks" || (views != "auto" && profile.view_hooks);
      double radius = GetSettings().ao_radius.Get();
      ao.radius = float(radius > 0.0 ? radius : profile.ao_radius);
      ao.strength = float(GetSettings().ao_strength.Get());
      ao.bright = float(GetSettings().ao_bright.Get());
      ao.debug = GetSettings().ao_debug.Get();
      ao.spare_translucent = GetSettings().ao_spare_translucent.Get();
      ao.spare_untested = GetSettings().ao_spare_untested.Get();
      ao.at_copy = GetSettings().ao_at_copy.Get();
      ao.denoise_passes = std::clamp(GetSettings().ao_denoise.Get(), 0, 4);
      ao.denoise_blur = float(std::clamp(GetSettings().ao_denoise_blur.Get(), 0.05, 10.0));
      ao.noise_moves = GetSettings().ao_noise_moves.Get();
      {
        std::string resolution = GetSettings().ao_resolution.Get();
        ao.half = resolution == "half";
        if (resolution != "half" && resolution != "full") {
          REXLOG_WARN("[native_x_renderer] native_x_renderer_ao_resolution \"{}\" unknown: full", resolution);
        }
      }
      if (!hooks && !profile.upscale_resolve_caller) {
        REXLOG_WARN("[native_x_renderer] native_x_renderer_ao: the game marks no views and its profile names no upscale "
                    "point (D119): off");
      } else if (g_ambient_occlusion.Initialize(device->device(), ao)) {
        g_ao = true;
        if (!hooks && !g_auto_views) {
          g_auto_views = true;
          g_pair_views = profile.view_pause_outer_caller != 0;
        }
      }
    }
    // D178: the main 3D view's mip bias, the view found from the draws when nothing else finds it.
    {
      float bias = float(GetSettings().texture_lod_bias.Get());
      if (g_temporal) bias += float(GetSettings().upscaler_lod_bias.Get());
      if (bias != 0.0f) {
        std::string views = GetSettings().views.Get();
        bool hooks = views == "hooks" || (views != "auto" && profile.view_hooks);
        if (!hooks && !profile.upscale_resolve_caller) {
          REXLOG_WARN("[native_x_renderer] the 3D view's mip bias: the game marks no views and its profile names no "
                      "upscale point (D119): none");
        } else {
          g_view_lod_bias = std::clamp(bias, -4.0f, 4.0f);
          if (!hooks && !g_auto_views) {
            g_auto_views = true;
            g_pair_views = profile.view_pause_outer_caller != 0;
          }
          REXLOG_INFO("[native_x_renderer] the main 3D view's textures with a mip bias of {:+.2f} (D178{}){}",
                      g_view_lod_bias, g_temporal ? ", with the upscaler's" : "",
                      g_reduced ? ", added to the reduced targets' own (D49)" : "");
        }
      }
    }
    // Frame generation (D123): the temporal upscaler's view and motion vectors are its inputs.
    if (GetSettings().frame_generation.Get()) {
      if (!g_temporal) {
        REXLOG_WARN("[native_x_renderer] frame generation needs DLSS or FSR 3.1 on (their 3D view and motion vectors): "
                    "off");
      } else if (g_framegen.Load(device->device())) {
        g_frame_generation = true;
        device->ForceVsync(true);
        REXLOG_INFO("[native_x_renderer] frame generation: AMD FSR 3.1's, a frame between each two of the game's, with "
                    "V-Sync (D123)");
      }
    }
    Antialiasing::Mode mode = Antialiasing::ParseMode(name);
    if (mode != Antialiasing::Mode::kOff && !profile.scene_resolve_caller) {
      REXLOG_INFO("[native_x_renderer] antialiasing: off, the game's profile names no scene resolve");
      mode = Antialiasing::Mode::kOff;
    }
    g_aa.Initialize(device->device(), mode, GetSettings().fast_antialiasing.Get());
    // D174: where the upscale point is the copy antialiased, the reduced image is antialiased before the filter.
    if (g_spatial && g_auto_views && mode != Antialiasing::Mode::kOff &&
        profile.upscale_resolve_caller == profile.scene_resolve_caller) {
      g_scene_aa.Initialize(device->device(), mode, GetSettings().fast_antialiasing.Get());
      REXLOG_INFO("[native_x_renderer] antialiasing ({}) on the main 3D view's reduced image, before it is scaled up "
                  "(D174)",
                  Antialiasing::ModeName(mode));
    }
  }
  g_exchange_resolves = GetSettings().exchange_resolves.Get() && !g_temporal && !g_spatial && !g_ao && !g_reduced &&
                        !g_pair_views && !g_frame_generation;
  g_resolved.SetEightBit2101010(g_exchange_resolves && profile.resolve_2_10_10_10_as_8_8_8_8);
  REXLOG_INFO("[native_x_renderer] resolves give their image instead of copying it where they can, and their clears wait "
              "(D-next-13): {}{}",
              g_exchange_resolves ? "on" : "off",
              g_exchange_resolves && profile.resolve_2_10_10_10_as_8_8_8_8 ? ", 2_10_10_10 textures as RGBA8" : "");
  g_fast_restores = g_exchange_resolves && GetSettings().fast_restores.Get() &&
                    std::any_of(profile.restore_shaders.begin(), profile.restore_shaders.end(),
                                [](const RestoreShader& shader) { return shader.pixel_shader != 0; });
  g_submit_before_wait = GetSettings().submit_before_wait.Get();
  g_fast_filters = GetSettings().fast_filters.Get() &&
                   std::any_of(profile.filter_shaders.begin(), profile.filter_shaders.end(),
                               [](const FilterShader& shader) { return shader.pixel_shader != 0; });
  // The filter that scales the image into the window, and sharpens it (D115). With the 3D view scaled up on its own
  // (D174) the filter and the sharpening are the view's: the image is presented as it is.
  if (g_spatial) {
    g_scaling.Initialize(device->device(), Scaling::Filter::kBilinear, 0.0f);
  } else {
    g_scaling.Initialize(device->device(), Scaling::ParseFilter(GetSettings().scaling.Get()),
                         float(GetSettings().sharpness.Get()));
  }
  g_timer.Initialize(device->device());
  g_timer.Begin(device->context());
  g_passes.Initialize(device->device());
  if (g_passes.enabled()) g_passes.FrameBegin(device->context());
  g_device = std::move(device);
  g_registers = std::make_unique<rex::xenos::RegisterFile>();
  // The renderer's thread (D71), only where the command processor can wait for it before it signals the game
  // (SetSignalGate(nullptr) answers whether it can, and sets nothing).
  bool threaded = GetSettings().thread.Get();
  if (threaded && !graphics->SetSignalGate(nullptr, nullptr)) {
    REXLOG_WARN("[native_x_renderer] the command processor has no signal gate (SDK patch 0006 missing): the renderer "
                "runs on the game's render thread");
    threaded = false;
  }
  // Presenting with the guest's swaps (D86): the renderer's thread, and the command processor's swap counts
  // (SDK patch 0008).
  g_graphics = graphics;
  if (GetSettings().present_with_swaps.Get()) {
    uint64_t issued = 0, executed = 0;
    if (!threaded) {
      REXLOG_WARN("[native_x_renderer] native_x_renderer_present_with_swaps needs the renderer's own thread: frames "
                  "are shown when the game calls Present");
    } else if (!graphics->GetSwapCounts(issued, executed)) {
      REXLOG_WARN("[native_x_renderer] the command processor does not count the guest's swaps (SDK patch 0008 "
                  "missing): frames are shown when the game calls Present");
    } else {
      g_present_with_swaps = true;
      g_last_swap_tag = issued;
      g_swaps_executed.store(executed, std::memory_order_relaxed);
    }
  }
  CommandQueue::Poller poller = nullptr;
  if (g_present_with_swaps || g_queries_per_use) {
    poller = [] {
      if (g_present_with_swaps) PresentPending();
      if (g_queries_per_use) PollQueryWaits();  // D192
    };
  }
  g_queue.Start(threaded, &Execute, poller);
  bool precise_gate = false;
  if (threaded) {
    // D142: each signal told the submission it came in (the SDK's change 88), where the SDK can. Occlusion queries
    // still wait for everything (their answer comes from their command), and so do the swaps when frames are shown at
    // their swap (D86: the frame's Present must have run).
    precise_gate = GetSettings().precise_gate.Get() &&
                   graphics->SetSignalGateTagged(
                       [](void*) { return g_queue.SubmissionTag(); },
                       [](void*, uint64_t tag, GpuSignalKind kind) {
                         const bool everything = kind == GpuSignalKind::kOcclusionQuery ||
                                                 (kind == GpuSignalKind::kSwap && g_present_with_swaps);
                         g_queue.WaitGate(everything || tag == kGpuSignalTagUnknown
                                              ? CommandQueue::kUnknownTag
                                              : tag);
                       },
                       nullptr);
    if (!precise_gate) graphics->SetSignalGate([](void*) { g_queue.WaitIdle(); }, nullptr);
    std::atexit([] { g_queue.Stop(); });
  }
  if (g_present_with_swaps) {
    graphics->SetSwapObserver(
        [](void*, uint64_t executed) {
          g_swaps_executed.store(executed, std::memory_order_release);
          uint64_t pending = g_pending_swap.load(std::memory_order_relaxed);
          if (pending && executed >= pending) g_queue.Wake();
        },
        nullptr);
  }
  REXLOG_INFO("[native_x_renderer] renderer on: the SDK runs the command buffer for synchronization only; the "
              "renderer runs {}; frames are shown {}",
              threaded ? (precise_gate ? "on a thread of its own (D71), the game's signals waiting for what came before "
                                         "each (D142)"
                                       : "on a thread of its own (D71)")
                       : "on the game's render thread",
              g_present_with_swaps ? "when the command processor executes their swaps (D86)"
                                   : "when the game calls Present");
  return true;
}

void OnEnter(Call call, PPCContext& ctx, uint8_t* base, bool nested) {
  if (call == Call::kClearF) {
    // Captured right away (ClearF is also called from inside Clear): the bound targets are the ones to clear.
    CaptureClear(ctx, base);
    return;
  }
  if (nested) return;
  // The arguments of the calls the renderer acts on; the setters' are not needed (D72).
  switch (call) {
    case Call::kResolve:
    case Call::kPresent:
    case Call::kBeginTiling:
    case Call::kEndTiling:
    case Call::kQueryIssue:
      break;
    default:
      if (!(Info(call).flags & kDraw)) return;
      break;
  }
  g_call.call = call;
  g_call.r = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32};
  g_call.f1 = ctx.f1.f64;
  g_call.lr = uint32_t(ctx.lr);
  // D65; D159's outer callers of the upscale point and the pause.
  g_call.outer_lr = call == Call::kResolve && (g_profile->scene_resolve_outer_caller ||
                                               g_profile->upscale_resolve_outer_caller ||
                                               g_profile->view_pause_outer_caller ||
                                               g_profile->scene_resolve_skip_outer_callers[0])
                        ? OuterReturnAddress(base, ctx.r1.u32)
                        : 0;
  if (call == Call::kPresent) g_front_buffer = ctx.r4.u32;
  // D170: BeginTiling captured when it starts, so that its own clear (a ClearF inside it, of the first tile's
  // rectangle) comes after it, into the targets of the tiled pass.
  if (call == Call::kBeginTiling) {
    CaptureBeginTiling(base, g_call);
    g_in_begin_tiling = true;
  }
  // D167: the surface EndTiling's own tile resolves read, before the call can change the targets.
  if (call == Call::kEndTiling) g_end_tiling_surface = ctx.r6.u32 ? ReadBoundSurface(base, ctx.r3.u32, 0) : GuestSurface{};
}

void OnLeave(const TrackedCall& tracked, StateTracker& tracker, PPCContext& ctx, uint8_t* base) {
  (void)ctx;
  if (tracked.call != g_call.call) return;
  if (tracked.draw) {
    CaptureDraw(tracked, tracker, base);
    return;
  }
  switch (tracked.call) {
    case Call::kBeginTiling:
      g_in_begin_tiling = false;  // captured when it started (D170)
      break;
    case Call::kEndTiling:
      CaptureEndTiling(base, g_call, *tracked.scan);
      break;
    case Call::kResolve:
      CaptureResolve(base, g_call, *tracked.scan);
      break;
    case Call::kQueryIssue:
      if (g_queries_on) CaptureQuery(g_call, *tracked.scan);
      break;
    case Call::kPresent:
      CapturePresent(tracker, base);
      break;
    default:
      break;  // the call's state is in the tracker; nothing to do here
  }
}

// D192: Query GetData(query, data, size, flags) on the game's D3D thread. Its arguments, kept for its end.
void OnQueryGetDataEnter(const PPCContext& ctx) {
  t_get_data.on = g_queries_per_use;
  if (!t_get_data.on) return;
  t_get_data.query = ctx.r3.u32;
  t_get_data.data = ctx.r4.u32;
  t_get_data.size = ctx.r5.u32;
}

// The answer for the query's last use: its own count (S_OK, the count in `data`), "not ready" (S_FALSE) while it has
// not arrived after the wait, or the guest's (the command processor's, D32) for a use of a frame not presented yet:
// a game that reads in the same frame waits for the GPU the host has not been given yet.
void OnQueryGetDataLeave(PPCContext& ctx, uint8_t* base) {
  if (!t_get_data.on) return;
  t_get_data.on = false;
  auto it = g_query_uses.find(t_get_data.query);
  if (it == g_query_uses.end()) return;  // not an occlusion query measured here
  const QueryUse use = it->second;
  if (use.frame >= g_game_frame) {
    g_queries.CountAnswer(&OcclusionQueries::Stats::use_left);
    return;
  }
  uint64_t samples = 0;
  OcclusionQueries::UseResult result = g_queries.Find(use.use, &samples);
  double waited_ms = -1.0;
  const double wait_ms = GetSettings().query_wait_ms.Get();
  if (result == OcclusionQueries::UseResult::kPending && wait_ms > 0) {
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                      std::chrono::duration<double, std::milli>(wait_ms));
    if (g_queue.threaded()) {
      result = g_queries.WaitFor(use.use, deadline, &samples, [] { g_queue.Wake(); });
    } else {
      CollectQueryUse(use.use, deadline);
      result = g_queries.Find(use.use, &samples);
    }
    waited_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  }
  constexpr uint32_t kSOk = 0, kSFalse = 1;
  if (result != OcclusionQueries::UseResult::kArrived) {
    ctx.r3.u64 = kSFalse;
    g_queries.CountAnswer(&OcclusionQueries::Stats::use_not_ready, waited_ms);
    return;
  }
  if (t_get_data.data && t_get_data.size >= 8) {
    *reinterpret_cast<uint64_t*>(base + t_get_data.data) = rex::byte_swap(samples);
  } else if (t_get_data.data && t_get_data.size >= 4) {
    *reinterpret_cast<uint32_t*>(base + t_get_data.data) =
        rex::byte_swap(uint32_t(std::min<uint64_t>(samples, UINT32_MAX)));
  }
  ctx.r3.u64 = kSOk;
  g_queries.CountAnswer(waited_ms < 0 ? &OcclusionQueries::Stats::use_at_once : &OcclusionQueries::Stats::use_after_wait,
                        waited_ms);
}

void OnTextureLock(PPCContext& ctx, const uint8_t* base) {
  if (!GetSettings().read_back_locks.Get()) return;
  // TextureLock(texture, 0, slice, level, flags): resolves write the base level.
  const uint32_t texture = ctx.r3.u32, level = ctx.r6.u32;
  if (!texture || level) return;
  std::array<uint32_t, 6> fetch;
  const uint32_t at = texture + g_profile->objects.texture_fetch;
  for (uint32_t i = 0; i < 6; ++i) fetch[i] = Load32(base, at + 4 * i);
  const uint32_t address = GpuAddress(fetch[1] & 0xFFFFF000u);
  {
    std::lock_guard lock(g_unread_mutex);
    if (!g_unread_resolves.erase(address)) return;
  }
  {
    Capture capture(Command::Type::kReadBack);
    capture.command.fetch = fetch;
    capture.command.address = address;
  }
  g_queue.WaitIdle();
}

void OnFrameEnd(uint32_t frame) {
  if (!g_device) return;
  g_game_frame = frame;  // D192: the uses ended before this are in presented frames
  Capture capture(Command::Type::kFrameEnd);
  capture.command.frame = frame;
  capture.command.captured = g_captured;
  g_captured = 0;
}

double AspectFactor() { return g_aspect_factor; }

void SetGameAspectBox(bool on) {
  HookCommand h;
  h.type = Command::Type::kAspectBox;
  h.on = on;
  AddHookCommand(h);
}

void BeginView(const float* scene_view_projection) {
  HookCommand h;
  h.type = Command::Type::kBeginView;
  h.has_matrix = scene_view_projection != nullptr;
  if (scene_view_projection) std::memcpy(h.matrix.data(), scene_view_projection, 16 * sizeof(float));
  AddHookCommand(h);
}

void EndViewGeometry() {
  HookCommand h;
  h.type = Command::Type::kEndViewGeometry;
  AddHookCommand(h);
}

void ResetTemporalHistory() {
  if (g_temporal) g_history_reset_asked.store(true, std::memory_order_relaxed);
}

void SetMainActivity(bool on) { g_main_activity.store(on, std::memory_order_relaxed); }

namespace {

// D181: what a measurement of the game on another PC needs, every 600 frames, and the summary every 3,000: the frame
// interval's 99th percentile, the processor time of the process and of the renderer's and record threads (read once
// here, from the threads' cycle counts), how often those threads went to sleep, the CPU's invalidations of mirrored
// pages and the protections that follow them (D97's faults), the mirror's use; and over the game's main activity and
// over all frames, the lows from every frame's interval. Nothing here runs per draw.
void LogMeasured(uint32_t frame, const Pacing& pacing, const FrameTimer::Result& gpu, uint32_t not_shown,
                 uint64_t record_sleeps, uint64_t skipped_for_pipelines, uint64_t device_used_mb) {
  static uint64_t last_ticks = 0, last_process = 0, last_renderer = 0, last_record = 0, last_texture_loads = 0;
  const uint64_t ticks = Ticks(), process = machine::ProcessCycles(), renderer = machine::ThreadCycles(),
                 record = g_device ? g_device->queue().ThreadCycles() : 0;
  const uint64_t texture_loads = g_draw ? g_draw->texture_loads() : 0;
  const double ms_per_tick = MsPerTick();
  const double wall_ms = last_ticks ? double(ticks - last_ticks) * ms_per_tick : 0.0;
  // A thread's processor time over the window, in ms (0 for a thread started or stopped meanwhile).
  auto busy_ms = [&](uint64_t now, uint64_t last) {
    return wall_ms > 0.0 && last && now >= last ? double(now - last) * ms_per_tick : 0.0;
  };
  const double process_ms = busy_ms(process, last_process), renderer_ms = busy_ms(renderer, last_renderer),
               record_ms = busy_ms(record, last_record);
  const uint64_t window_texture_loads = texture_loads - std::min(texture_loads, last_texture_loads);
  last_ticks = ticks;
  last_process = process;
  last_renderer = renderer;
  last_record = record;
  last_texture_loads = texture_loads;
  const DrawPath::MemoryWatchStats watches = g_draw ? g_draw->TakeMemoryWatchStats() : DrawPath::MemoryWatchStats{};
  const uint64_t sleeps = g_queue.TakeConsumerSleeps();
  if (!pacing.frames || wall_ms <= 0.0) return;

  const double n = pacing.frames;
  std::vector<float> intervals = pacing.intervals;
  double p99 = 0.0;
  if (!intervals.empty()) {
    const size_t k = std::min(intervals.size() - 1, size_t(std::ceil(0.99 * double(intervals.size()))) - 1);
    std::nth_element(intervals.begin(), intervals.begin() + ptrdiff_t(k), intervals.end());
    p99 = intervals[k];
  }
  uint64_t mask = 0;
  const uint32_t allowed = machine::Affinity(mask);
  // D181: a sample, once per line; parking follows the load, so a held measurement with any parked is not one.
  const int parked = machine::Parked(mask);
  REXLOG_INFO("[native_x_renderer] renderer: frame {}: measured (D181): frame interval {:.2f} ms at the 99th "
              "percentile (1 % low {:.1f} FPS), {} of {} frames in the game's main activity; the process {:.2f} cores, "
              "on {} logical processors (mask {:#x}, {} parked now); the renderer's thread {:.1f} % of a core, the record thread "
              "{:.1f} %; per frame, the renderer's thread went to sleep {:.2f} times, the record thread {:.2f} times; "
              "per frame, {:.1f} invalidations of mirrored pages by the CPU ({:.1f} pages), {:.1f} protections again "
              "({:.1f} pages); the mirror used up to {} MB",
              frame, p99, p99 > 0.0 ? 1000.0 / p99 : 0.0, pacing.main_frames, pacing.frames, process_ms / wall_ms,
              allowed, mask, parked < 0 ? std::string("unknown how many") : std::to_string(parked), 100.0 * renderer_ms / wall_ms, 100.0 * record_ms / wall_ms, double(sleeps) / n,
              double(record_sleeps) / n, double(watches.invalidations) / n, double(watches.invalidated_pages) / n,
              double(watches.protections) / n, double(watches.protected_pages) / n, watches.highest_uploaded >> 20);

  Summary summary;
  bool write = false;
  {
    std::lock_guard<std::mutex> lock(g_pacing_mutex);
    const bool in_main = pacing.main_frames * 2 > pacing.frames;
    for (SummarySet* set : {&g_summary.all, in_main ? &g_summary.main : nullptr}) {
      if (!set) continue;
      ++set->windows;
      set->window_frames += pacing.frames;
      set->renderer_ms += pacing.renderer_ms + double(pacing.renderer_ticks) * ms_per_tick;
      set->record_ms += record_ms;
      set->gpu_ms += gpu.average_ms * double(gpu.frames);
      set->gpu_frames += gpu.frames;
      set->process_ms += process_ms;
      set->wall_ms += wall_ms;
      set->not_shown += not_shown;
      set->skipped_for_pipelines += skipped_for_pipelines;
      set->texture_loads += window_texture_loads;
      set->device_mb_peak = std::max(set->device_mb_peak, device_used_mb);
    }
    write = g_frames_presented % 3000 == 0;
    if (write) summary = g_summary;
  }
  if (!write) return;
  const std::pair<const SummarySet*, const char*> sets[] = {{&summary.main, "the game's main activity"},
                                                            {&summary.all, "all frames"}};
  for (const auto& [set, name] : sets) {
    if (!set->frames || !set->window_frames) continue;
    const double p99_ms = set->Percentile(0.99), p999_ms = set->Percentile(0.999);
    const double w = double(set->window_frames);
    REXLOG_INFO("[native_x_renderer] renderer: frame {}: summary so far (D181), {}: {} frames, {:.1f} FPS average, "
                "1 % low {:.1f} FPS, 0.1 % low {:.1f} FPS (frame intervals of {:.2f} and {:.2f} ms at the 99th and "
                "99.9th percentiles), the longest {:.1f} ms; per frame (over {} windows of {} frames), the renderer's "
                "work {:.2f} ms, the record thread {:.2f} ms, the GPU {:.2f} ms; the process {:.2f} cores; {} frames "
                "not shown (D172), {} draws skipped while their pipeline compiled, {} guest texture loads; device "
                "memory up to {} MB",
                frame, name, set->frames, set->interval_ms > 0.0 ? 1000.0 * double(set->frames) / set->interval_ms : 0.0,
                p99_ms > 0.0 ? 1000.0 / p99_ms : 0.0, p999_ms > 0.0 ? 1000.0 / p999_ms : 0.0, p99_ms, p999_ms,
                set->max_ms, set->windows, set->window_frames, set->renderer_ms / w, set->record_ms / w,
                set->gpu_frames ? set->gpu_ms / double(set->gpu_frames) : 0.0,
                set->wall_ms > 0.0 ? set->process_ms / set->wall_ms : 0.0, set->not_shown, set->skipped_for_pipelines,
                set->texture_loads, set->device_mb_peak);
  }
}

void ExecuteFrameEnd(const Command& c) {
  uint32_t frame = c.frame;
  ++g_frames_presented;
  g_upload_ahead = GetSettings().upload_ahead.Get();
  if (g_device) {
    const uint32_t delay = uint32_t(std::max(0, GetSettings().record_delay.Get()));
    static uint32_t logged_delay = 0;
    if (delay != logged_delay) {
      logged_delay = delay;
      REXLOG_INFO("[native_x_renderer] record queue: DiligentCore operations run every {} commands (a test of the "
                  "record stage)",
                  delay);
    }
    g_device->queue().SetDelay(delay);
    // D162: not while the pass timer measures (native_x_renderer_gpu_passes, read at startup): its state and its
    // timestamps are the renderer's thread's, and with no record thread every operation runs where it is queued.
    const bool asked = GetSettings().record_thread.Get();
    const bool threaded = asked && !g_passes.enabled();
    static bool logged_kept_off = false;
    if (asked && !threaded && !logged_kept_off) {
      logged_kept_off = true;
      REXLOG_INFO("[native_x_renderer] record thread (D154): kept off while native_x_renderer_gpu_passes measures "
                  "(D162)");
    }
    if (threaded != g_device->queue().threaded()) {
      g_device->queue().SetThreaded(threaded);
      REXLOG_INFO("[native_x_renderer] record thread (D154): {}", threaded ? "on" : "off");
    }
    const bool drain = GetSettings().display_queue_drain.Get();
    if (drain != g_display_drain_on.load(std::memory_order_relaxed)) {
      g_display_drain_on.store(drain, std::memory_order_relaxed);
      REXLOG_INFO("[native_x_renderer] display queue drain (D172): {}", drain ? "on, with V-Sync" : "off");
    }
  }
  // Render targets and resolved textures unused for a minute are freed (D52): 3600 frames at 60 FPS, and as many
  // more as the frame rate since the last log is above that (D74; at 120 FPS 3600 frames were half a minute). The
  // resolved textures that still hold their resolve, only above native_x_renderer_resolved_memory_mb (D96).
  {
    uint64_t unused_frames = 3600;
    {
      std::lock_guard<std::mutex> pacing_lock(g_pacing_mutex);
      if (g_pacing.frames && g_pacing.interval_ms > 0) {
        unused_frames = std::max<uint64_t>(unused_frames, uint64_t(60000.0 * g_pacing.frames / g_pacing.interval_ms));
      }
    }
    uint64_t keep_bytes = uint64_t(std::max(0, GetSettings().resolved_memory_mb.Get())) << 20;
    Freed targets = g_targets.EndFrame(unused_frames), resolved = g_resolved.EndFrame(unused_frames, keep_bytes);
    if (targets.count || resolved.count) {
      if (g_draw) g_draw->TargetsChanged();
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: freed after a minute unused: {} render targets ({} MB), {} "
                  "resolved textures ({} MB); {} and {} left",
                  frame, targets.count, targets.bytes >> 20, resolved.count, resolved.bytes >> 20, g_targets.count(),
                  g_resolved.count());
    }
  }
  // The frame was submitted at Present: collect the occlusion query results that arrived.
  if (g_queries_on) g_queries.Poll();
  DrawPath::Stats draws = g_draw ? g_draw->TakeStats() : DrawPath::Stats{};
  g_creation.analyses.Merge(draws.analyses);
  g_creation.translations.Merge(draws.translations);
  g_creation.pipelines.Merge(draws.pipelines);
  g_creation.translating_draws += draws.translating;
  g_creation.compiling_draws += draws.compiling;
  g_creation.waited_draws += draws.waited;
  g_creation.steady_skipped += draws.steady_skipped;
  g_creation.waited_ms += draws.waited_ms;
  g_creation.max_waited_ms = std::max(g_creation.max_waited_ms, draws.max_waited_ms);
  ++g_uploads.frames;
  g_uploads.copies += draws.copies;
  g_uploads.copies_without_barrier += draws.copies_without_barrier;
  g_uploads.max_copies = std::max<uint64_t>(g_uploads.max_copies, draws.copies);
  g_uploads.uploaded_bytes += draws.uploaded_bytes;
  g_uploads.unchanged_bytes += draws.unchanged_bytes;
  g_uploads.unwatched_hashed_bytes += draws.unwatched_hashed_bytes;
  g_uploads.unwatched_pages = draws.unwatched_pages;
  g_uploads.unwatched_copy_bytes = draws.unwatched_copy_bytes;
  g_uploads.ahead_batches += draws.ahead_batches;
  g_uploads.ahead_draws += draws.ahead_draws;
  g_motion.matched += draws.motion_matched;
  g_motion.moved += draws.motion_moved;
  g_motion.drawn += draws.motion_drawn;
  g_motion.camera += draws.motion_camera;
  g_motion.max_drawn = std::max<uint64_t>(g_motion.max_drawn, draws.motion_drawn);
  if (g_frames_presented == 1 || g_frames_presented % 600 == 0) {
    REXLOG_INFO("[native_x_renderer] renderer: frame {}: {} clears, {} resolves ({} skipped); {} render targets, {} "
                "resolve targets ({} invalidated by guest memory changes, {} kept with their memory unchanged; {} fetches in "
                "600 frames read guest memory a resolve had written)",
                frame, g_stats.clears, g_stats.resolves, g_stats.skipped_resolves, g_targets.count(),
                g_resolved.count(), g_resolved.TakeInvalidated(), g_resolved.TakeKept(), g_resolved.TakeGoneReads());
    if (g_exchange_resolves) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: since the last line (D-next-13): {} resolves gave their image, "
                  "{} found it given, {} images copied back; {} clears waited, {} of them done",
                  frame, g_exchanges.given, g_exchanges.held, g_exchanges.returned, g_exchanges.clears,
                  g_exchanges.cleared);
      g_exchanges = {};
    }
    if (g_fast_restores) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: since the last line (D-next-20): pictures put back: {} given, {} "
                  "copied, {} left to the game's shader; depths: {} left in place, {} copied",
                  frame, g_restores.given, g_restores.copied, g_restores.left, g_restores.depths_kept,
                  g_restores.depths_copied);
      g_restores = {};
    }
    if (g_fast_filters) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: since the last line (D-next-14): {} filter draws done with {} "
                  "reads a pixel in all for the game's {}, {} left to the game's shader",
                  frame, g_filter_stats.passes, g_filter_stats.taps, g_filter_stats.game_taps, g_filter_stats.left);
      g_filter_stats = {};
    }
    FrameTimer::Result gpu = g_timer.Take();
    REXLOG_INFO("[native_x_renderer] renderer: frame {}: {} draw calls, {} drawn, {} without targets, {} failed, {} waiting for "
                "their pipeline; "
                "{} KB uploaded in {} copies; textures: {} resolved, {} guest, {} placeholders (and {} for the "
                "other dimension); {} texture and sampler bindings set, shader resources committed in {} draws "
                "(binding sets: {} created, {} kept, D111); {} "
                "shaders, {} pipelines; specialized (D146): {} of {} draws, {} pipelines from {} shaders; GPU {:.2f} "
                "ms average, {:.2f} ms max over {} frames ({} more than 32 frames late)",
                frame, draws.draws, draws.drawn, draws.no_targets, draws.failed, draws.compiling,
                draws.uploaded_bytes >> 10,
                draws.copies, draws.textures_resolved, draws.textures_guest, draws.textures_placeholder,
                draws.textures_other_dimension, draws.bindings_set, draws.committed, draws.binding_sets_created,
                draws.binding_sets_kept,
                g_draw ? g_draw->shader_count() : 0, g_draw ? g_draw->pipeline_count() : 0, draws.specialized,
                draws.specializable, g_draw ? g_draw->specialized_pipeline_count() : 0,
                g_draw ? g_draw->specialized_shader_count() : 0, gpu.average_ms, gpu.max_ms, gpu.frames, gpu.late);
    if (g_passes.enabled()) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: [gpu passes] {}", frame, g_passes.Take());
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: [frame kinds]{}", frame, g_passes.TakeKinds());
    }
    if (g_aa.mode() != Antialiasing::Mode::kOff) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: antialiasing ({}) applied {} times in {} frames; copies left "
                  "as they are: {} in the middle of the scene (D185), {} after the frame's first (D94)",
                  frame, Antialiasing::ModeName(g_aa.mode()), g_aa.TakeApplied(), g_uploads.frames,
                  std::exchange(g_aa_skipped_mid_scene, 0), std::exchange(g_aa_skipped_once, 0));
    }
    if (g_scaling.active()) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: scaling into the window applied {} times in {} frames",
                  frame, g_scaling.TakeApplied(), g_uploads.frames);
    }
    if (g_temporal) {
      uint32_t applied = g_upscaler.TakeApplied();
      Upscaler::Resets resets = g_upscaler.TakeResets();
      uint32_t late = g_upscaler.TakeLate(), late_gaps = g_upscaler.TakeLateGaps();
      if (late || late_gaps) {
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: {} evaluated {} times first thing in the next frame, {} "
                    "at once after a frame without the view (native_x_renderer_upscale_late, D164)",
                    frame, g_upscaler.Name(), late, late_gaps);
      }
      double n = std::max(double(applied), 1.0);
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: {} applied {} times in {} frames, its history started "
                  "again {} times ({} asked for by the game, D158); object motion (D48), "
                  "per application: {:.0f} draws matched with the last frame's, {:.0f} moved, {:.0f} motion draws "
                  "({} max), {:.0f} with the camera's motion (D120)",
                  frame, g_upscaler.Name(), applied, g_uploads.frames, resets.all, resets.requested,
                  g_motion.matched / n, g_motion.moved / n, g_motion.drawn / n, g_motion.max_drawn,
                  g_motion.camera / n);
      g_motion = {};
      // D161: the draws after the upscale point given the view's jitter.
      if (g_jitter_after_view) {
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: {} draws after the upscale point given the view's jitter "
                    "for their depth test (D161)",
                    frame, g_jittered_after_view);
        g_jittered_after_view = 0;
      }
      if (g_frame_generation) {
        FrameGeneration::Stats generation = g_framegen.TakeStats();
        OverlayMotion::Stats overlay = g_overlay_motion.TakeStats();
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: frame generation (D123): {} frames generated, {} game "
                    "frames without one; the game's frames {:.2f} ms apart; the 2D layer's motion (D124): {} draws, "
                    "{} matched with the last frame's",
                    frame, generation.generated, generation.skipped, g_game_frame_ms, overlay.draws, overlay.matched);
      }
      if (g_camera_vote) {
        double voted = std::max(double(g_vote_stats.voted), 1.0);
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: camera vote (D118): {} of {} views voted, {:.0f} offers "
                    "and {:.0f} votes for the winner per view; its difference from the view hook's: {:.3f} px average, "
                    "{:.3f} px max ({} views compared)",
                    frame, g_vote_stats.voted, g_vote_stats.applications, g_vote_stats.offers / voted,
                    g_vote_stats.votes / voted,
                    g_vote_stats.compared ? g_vote_stats.difference / g_vote_stats.compared : 0.0,
                    g_vote_stats.max_difference, g_vote_stats.compared);
        g_vote_stats = {};
      }
    }
    if (g_ao) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: ambient occlusion (D178) applied {} times in {} frames "
                  "({} with the last view's camera, {} views without one, {} without a solid surface: D191); its "
                  "surfaces copied before translucent draws {} times (D188), {} of them before a draw that tests no "
                  "depth; {} draws that test no depth after a depth-writing one left without a copy (D-next); applied "
                  "at a view's first copy {} times, of those {} views' ends applying nothing and {} where the depth "
                  "changed since (D-next-2)",
                  frame, std::exchange(g_ao_applied, 0u), g_uploads.frames, std::exchange(g_ao_last_camera_used, 0u),
                  std::exchange(g_ao_no_camera, 0u), std::exchange(g_ao_no_solid, 0u), std::exchange(g_ao_copies, 0u),
                  std::exchange(g_ao_untested_copies, 0u), std::exchange(g_ao_untested_left, 0u),
                  std::exchange(g_ao_applied_at_copy, 0u), std::exchange(g_ao_end_skipped, 0u),
                  std::exchange(g_ao_end_after_copy, 0u));
    }
    if (g_spatial) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: the 3D view scaled up on its own (D174) {} times in {} "
                  "frames",
                  frame, std::exchange(g_scene_scaled, 0u), g_uploads.frames);
    }
    // D159: the views over two frames. A pause not followed by an application leaves the next pair at the render
    // scale, without jitter.
    if (g_pair_views) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: the view over two frames (D159): paused {} times at the "
                  "first frame's copy, {} applied {} times in the second frame of a pair ({} of them taken up at "
                  "its copy, the second frame having drawn nothing of the view) and {} times within one frame (a "
                  "frame the game drew whole)",
                  frame, g_pair_stats.paused,
                  g_temporal  ? g_upscaler.Name()
                  : g_spatial ? "the 3D view's scaling (D174)"
                              : "the ambient occlusion (D178)",
                  g_pair_stats.resumed, g_pair_stats.taken_up_at_copy, g_pair_stats.single);
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: the second frames' views (D159) started at a draw that "
                  "wrote depth {} times and at one that only tested it {} times; {} 3D draws into the scene before "
                  "them{}",
                  frame, g_pair_stats.started_writing, g_pair_stats.started_testing, g_pair_stats.before,
                  g_temporal ? ", without jitter" : "");
      g_pair_stats = {};
    }
    if (g_uploads.frames) {
      double n = double(g_uploads.frames);
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: per frame, {:.1f} buffer copies average, {} max ({:.1f} "
                  "with no barrier before them, D149); guest memory {:.0f} KB copied, {:.0f} KB requested again but "
                  "unchanged (not copied); {} pages rewritten every frame left unwatched (D97), {:.0f} KB of them "
                  "compared per frame (their copy on the CPU {} MB, D110); uploads ahead (D98): {:.1f} batches per "
                  "frame, {:.1f} draws each",
                  frame, g_uploads.copies / n, g_uploads.max_copies, g_uploads.copies_without_barrier / n,
                  g_uploads.uploaded_bytes / n / 1024,
                  g_uploads.unchanged_bytes / n / 1024, g_uploads.unwatched_pages,
                  g_uploads.unwatched_hashed_bytes / n / 1024, g_uploads.unwatched_copy_bytes >> 20,
                  g_uploads.ahead_batches / n,
                  g_uploads.ahead_batches ? double(g_uploads.ahead_draws) / g_uploads.ahead_batches : 0.0);
      g_uploads = {};
    }
    if (g_draw) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: since the start, {} guest texture loads ({} MB), {} skipped "
                  "(data unchanged), {} textures not created (unsupported format); {} guest textures on the host "
                  "({} MB)",
                  frame, g_draw->texture_loads(), g_draw->texture_loaded_bytes() >> 20, g_draw->texture_loads_unchanged(),
                  g_draw->textures_unsupported(), g_draw->texture_count(), g_draw->texture_host_bytes() >> 20);
    }
    // Device memory (D55): what DiligentCore's memory manager has in use and in its pages, next to what
    // NativeXRenderer knows it holds. Used below allocated is memory kept in partly empty pages; used above
    // the parts is memory held by something else (released resources still referenced, among others).
    uint64_t device_used_mb = 0;  // D181
    if (RefCntAutoPtr<IRenderDeviceVk> vulkan{g_device->device(), IID_RenderDeviceVk}) {
      Uint64 used = 0, allocated = 0, host_used = 0, host_allocated = 0;
      Uint32 pages = 0;
      vulkan->GetMemoryUsage(&used, &allocated, &host_used, &host_allocated, &pages);
      device_used_mb = used >> 20;
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: device memory {} MB used in {} MB of pages ({} pages), "
                  "host-visible {} MB in {} MB; of it: guest textures {} MB, render targets {} MB ({}), resolved "
                  "textures {} MB ({})",
                  frame, used >> 20, allocated >> 20, pages, host_used >> 20, host_allocated >> 20,
                  g_draw ? g_draw->texture_host_bytes() >> 20 : 0, g_targets.bytes() >> 20, g_targets.count(),
                  g_resolved.bytes() >> 20, g_resolved.count());
    }
    // A copy: FinishPresent may add to it on the record thread meanwhile (D154).
    Pacing pacing;
    {
      std::lock_guard<std::mutex> pacing_lock(g_pacing_mutex);
      pacing = g_pacing;
    }
    // D181: D172's frames not shown and the record thread's sleeps, taken once for this line and the measured one.
    const uint32_t not_shown = g_display_drain.TakeSkipped();
    uint64_t record_sleeps = 0;
    if (pacing.frames) {
      double n = pacing.frames;
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: frame interval {:.2f} ms average, {:.2f} ms max; renderer "
                  "CPU {:.2f} ms per frame; waiting for the GPU {:.2f} ms per frame, {:.2f} ms max; for an image of the "
                  "window {:.2f} ms per frame",
                  frame, pacing.interval_ms / n, pacing.max_interval_ms,
                  (pacing.renderer_ms + double(pacing.renderer_ticks) * MsPerTick()) / n,
                  pacing.wait_ms / n, pacing.max_wait_ms, pacing.image_wait_ms / n);
      if (g_present_with_swaps) {
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: shown with the guest's swaps (D86): {} at their swap, {} "
                    "before it (two newer frames waiting), {} after waiting {} ms for it; {} skipped (a newer one's "
                    "swap had executed too)",
                    frame, pacing.at_swap, pacing.before_swap, pacing.timed_out, kSwapTimeout.count(),
                    pacing.skipped);
      }
      if (g_queue.threaded()) {
        CommandQueue::Waits producer = g_queue.TakeProducerWaits(), gate = g_queue.TakeGateWaits();
        CommandQueue::Spared spared = g_queue.TakeGateSpared();
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: on its own thread (D71): {} commands in the last frame; "
                    "per frame, the game's thread waited {:.2f} ms for room in the queue ({:.1f} times), the command "
                    "processor {:.2f} ms at its signals ({:.1f} times; {:.1f} of its signals spared {:.1f} commands "
                    "queued after their submission, D142); {} inline draws' data restored",
                    frame, c.captured, producer.ms / n, producer.count / n, gate.ms / n, gate.count / n,
                    spared.signals / n, spared.signals ? double(spared.commands) / double(spared.signals) : 0.0,
                    draws.inline_restored);
      }
      if (g_device && g_device->queue().threaded()) {
        RecordQueue::Stats record = g_device->queue().TakeStats();
        record_sleeps = record.sleeps;
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: record thread (D154): per frame, {:.1f} batches of {:.1f} "
                    "operations; the renderer's thread waited for it {:.1f} times, {:.3f} ms (at its synchronization "
                    "points), and {:.2f} times for room; {} frames not shown, the display's queue a frame too deep "
                    "(D172)",
                    frame, record.batches / n, record.batches ? double(record.operations) / double(record.batches) : 0.0,
                    record.waits / n, record.wait_ms / n, record.full_waits / n, not_shown);
      }
    }
    REXLOG_INFO("[native_x_renderer] renderer: frame {}: created on the render thread: {} shader analyses ({:.1f} ms, "
                "max {:.1f}), {} pipelines ({:.1f} ms, max {:.1f}); on worker threads: {} translations ({:.1f} ms, "
                "max {:.1f}); draws skipped: {} while a shader was translated, {} while their pipeline compiled; "
                "offscreen draws that waited for theirs (D101): {} ({:.1f} ms, max {:.1f}), of steady passes that "
                "did not (D126): {}",
                frame, g_creation.analyses.count, g_creation.analyses.ms, g_creation.analyses.max_ms,
                g_creation.pipelines.count, g_creation.pipelines.ms, g_creation.pipelines.max_ms,
                g_creation.translations.count, g_creation.translations.ms, g_creation.translations.max_ms,
                g_creation.translating_draws, g_creation.compiling_draws, g_creation.waited_draws,
                g_creation.waited_ms, g_creation.max_waited_ms, g_creation.steady_skipped);
    const uint64_t skipped_for_pipelines = g_creation.compiling_draws;  // D181
    g_creation = {};
    if (g_device->pipeline_library()) {
      const std::array<uint32_t, 5> library = g_device->PipelineLibraryStats();
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: pipelines linked from parts (D132), since the start: {} parts "
                  "made, {} reused, {} pipelines linked, {} replaced by their whole pipeline, {} made whole for want "
                  "of parts",
                  frame, library[0], library[1], library[2], library[3], library[4]);
    }
    if (g_queries_on) {
      OcclusionQueries::Stats q = g_queries.TakeStats();
      // The first few addresses (GRAW has hundreds).
      std::string max;
      size_t listed = 0;
      for (const auto& [address, samples] : q.max_samples) {
        if (listed++ == 8) break;
        max += std::format(" {:#x}: {}", address, samples);
      }
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: occlusion queries: {} begun ({} most in a frame, {} over the "
                  "frame's budget), {} ended, {} results arrived for {} addresses (most samples per query:{}{}); {} "
                  "answered to the command processor, {} before any result",
                  frame, q.begun, q.most_in_a_frame, q.over_budget, q.ended, q.arrived, q.max_samples.size(),
                  max.empty() ? " none" : max, q.max_samples.size() > 8 ? " ..." : "", q.answered, q.unanswered);
      if (g_queries_per_use) {
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: Query GetData per use (D192): {} with its count at once, "
                    "{} after waiting, {} not ready, {} left to the command processor (a frame not presented); {} "
                    "waits, {:.2f} ms in all, {:.2f} ms the longest; {} submissions at query ends (D193)",
                    frame, q.use_at_once, q.use_after_wait, q.use_not_ready, q.use_left, q.waits, q.wait_ms,
                    q.max_wait_ms, std::exchange(g_query_submits, 0u));
      }
    }
    Device::FenceState fences = g_device->GetFenceState();
    REXLOG_INFO("[native_x_renderer] renderer: frame {}: frames presented {}, completed {}; DiligentCore queue fence "
                "next {}, completed {}",
                frame, fences.frames_presented, fences.frames_completed, fences.queue_next, fences.queue_completed);
    // DiligentCore ignores Vulkan errors in release builds: after VK_ERROR_DEVICE_LOST, waits return at once
    // (frames look complete) while the queue fence stops advancing (it only reads fence status).
    static bool reported_loss = false;
    if (!reported_loss && fences.queue_next - fences.queue_completed > 64) {
      reported_loss = true;
      REXLOG_ERROR("[native_x_renderer] DiligentCore's command queue is {} submissions behind while frames complete: "
                   "the Vulkan device is probably lost (DiligentCore does not report it in release builds)",
                   fences.queue_next - fences.queue_completed);
      g_device->ReportDeviceFault();  // D190
    }
    LogMeasured(frame, pacing, gpu, not_shown, record_sleeps, skipped_for_pipelines, device_used_mb);
    {
      std::lock_guard<std::mutex> pacing_lock(g_pacing_mutex);
      auto last_present = g_pacing.last_present;
      g_pacing = {};
      g_pacing.last_present = last_present;
    }
  }
  // D159: a frame that paused its view keeps its draws for the matching (set at its Present, which runs first).
  if (g_draw) g_draw->EndFrame(g_pair_continues);
  g_stats = {};
}

void Execute(Command& c) {
  // Before every command; the timeout is checked one command in 16, a few microseconds apart (D139: a clock read per
  // command was 0.4 % of the renderer thread).
  static uint32_t pending_polls = 0;
  if (g_pending_count) PresentPending(false, (++pending_polls & 15) == 0);
  // A command past the last uploads-ahead window (D98): its data is no longer known to be as the window found it.
  if (g_draw && g_queue.running_index() >= g_ahead_until) g_draw->EndAheadWindow();
  ApplyRecord(c.registers.data(), c.registers.size(), g_registers->values);
  if (c.reset_history) g_upscaler.RequestHistoryReset();  // D158
  switch (c.type) {
    case Command::Type::kDraw:
      ExecuteDraw(c);
      break;
    case Command::Type::kClear:
      ExecuteClear(c);
      break;
    case Command::Type::kResolve:
      ExecuteResolve(c);
      break;
    case Command::Type::kBeginTiling:
      ExecuteBeginTiling(c);
      break;
    case Command::Type::kEndTiling:
      ExecuteEndTiling(c);
      break;
    case Command::Type::kReadBack:
      ExecuteReadBack(c);
      break;
    case Command::Type::kQuery:
      ExecuteQuery(c);
      break;
    case Command::Type::kPresent:
      ExecutePresent(c);
      break;
    case Command::Type::kFrameEnd:
      ExecuteFrameEnd(c);
      break;
    case Command::Type::kBeginView:
      ExecuteBeginView(c);
      break;
    case Command::Type::kEndViewGeometry:
      ExecuteEndViewGeometry();
      break;
    case Command::Type::kAspectBox:
      ExecuteAspectBox(c);
      break;
    case Command::Type::kNone:
      break;
  }
  if (g_device) g_device->queue().EndCommand();
}

}  // namespace

}  // namespace native_x_renderer::renderer

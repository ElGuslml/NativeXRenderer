// NativeXRenderer - native renderer for Xbox 360 games recompiled with the ReXGlue SDK.
//
// Replaces the drawing done through the game's XDK Direct3D library with host rendering on
// DiligentCore (Vulkan), keeping the SDK's Xenos emulation as the fallback. See native_x_renderer/README.md
// and native_x_renderer/docs/.
//
// Phase 1: the trace and the observer. The game reports its D3D entry points through hooks.h,
// describes its D3D device layout in a Profile, and calls Initialize() once before the guest starts.
// Nothing is drawn yet: the Xenos path draws.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include <rex/result.h>

#include <native_x_renderer/version.h>

namespace rex {
class IModule;
class ISettingsRegistry;
}  // namespace rex

namespace native_x_renderer {

// The version (version.h, CHANGELOG.md): MAJOR.MINOR the interface the game side uses, bumped when it changes;
// PATCH a release that needs no change in the game.
inline constexpr int kVersionMajor = NATIVE_X_RENDERER_VERSION_MAJOR;
inline constexpr int kVersionMinor = NATIVE_X_RENDERER_VERSION_MINOR;
inline constexpr int kVersionPatch = NATIVE_X_RENDERER_VERSION_PATCH;
inline constexpr const char* kVersionString = NATIVE_X_RENDERER_VERSION_STRING;

// One line for the game's startup log: the version, the commit it was built from (git describe, when the source is a
// git checkout) and what the library does at this stage.
const char* Describe();

// The D3D entry points a game can report (calls.inc).
enum class Call : uint8_t {
#define NATIVE_X_RENDERER_CALL(id, arguments, flags) k##id,
#include <native_x_renderer/calls.inc>
#undef NATIVE_X_RENDERER_CALL
  kCount
};
inline constexpr size_t kCallCount = size_t(Call::kCount);

const char* CallName(Call call);

// Where the D3D device structure keeps what NativeXRenderer reads, as byte offsets from the device
// pointer (r3 of every device call). The values depend on the XDK version the game was built with:
// see docs/xdk-d3d-reference.md. kUnknown means "not known for this game".
inline constexpr uint32_t kUnknown = 0xFFFFFFFFu;

struct DeviceLayout {
  // The 64-bit dirty masks that a draw's flush uploads from the shadow. Their number and order change
  // between XDK versions (POTCAWE, 5426: six masks from +0, fetch slots in the fourth; GRAW, 2417: five from
  // +16, fetch slots in the third). NativeXRenderer reads three of them. The float constants: one bit per
  // group of 4 vec4, group 0 in the most significant bit. The fetch constants: one bit per slot, slot s in
  // bit fetch_dirty_slot0_bit - s (bit 0 the least significant).
  uint32_t vs_constants_dirty = kUnknown;     // u64
  uint32_t ps_constants_dirty = kUnknown;     // u64
  uint32_t fetch_constants_dirty = kUnknown;  // u64
  uint32_t fetch_dirty_slot0_bit = kUnknown;  // 31 to 63
  uint32_t command_buffer_write = kUnknown;  // u32: address of the last dword written (pre-increment)
  uint32_t fetch_constants = kUnknown;       // 32 slots x 6 dwords (register 0x4800)
  uint32_t vs_float_constants = kUnknown;    // 256 vec4 (0x4000)
  uint32_t ps_float_constants = kUnknown;    // 256 vec4 (0x4400)
  uint32_t bool_loop_constants = kUnknown;   // 0x4900

  // The register shadow, in contiguous groups of registers.
  struct RegisterGroup {
    uint32_t offset = 0;
    uint16_t first_register = 0;
    uint16_t count = 0;
  };
  std::array<RegisterGroup, 8> register_groups{};

  uint32_t fence_counter = kUnknown;     // u32: fence of the command buffer segment being written
  uint32_t write_back_block = kUnknown;  // u32 pointer: [+0] last fence the GPU reached
  uint32_t flags = kUnknown;             // u32: tiling and predication flag bytes

  uint32_t vertex_declaration = kUnknown;
  uint32_t index_buffer = kUnknown;
  uint32_t render_targets = kUnknown;  // 4 surface pointers
  uint32_t depth_stencil = kUnknown;
  uint32_t vertex_buffers = kUnknown;  // one pointer per stream
  uint32_t textures = kUnknown;        // one pointer per sampler
  uint32_t viewport = kUnknown;        // x, y, width, height, min z, max z (floats)
  uint32_t pixel_shader = kUnknown;
  uint32_t vertex_shader = kUnknown;
  uint32_t predication_mask = kUnknown;
  uint32_t tile_count = kUnknown;
  uint32_t tile_rects = kUnknown;  // x1, y1, x2, y2 per tile
  // Only for a game that commits inline draws itself (an EndVertices inlined into the engine, D77): where
  // BeginVertices and BeginIndexedVertices save the address of the last dword of their packets, which EndVertices
  // copies into the write pointer (Kameo, XDK 2099: +13620). The next call that finds the write pointer there
  // draws the inline draw first. kUnknown when the game calls EndVertices (hooked) or never begins one itself.
  uint32_t inline_draw_end = kUnknown;
};

// A bit field of a u32: (value >> shift) & ((1 << bits) - 1).
struct BitField {
  uint8_t shift = 0;
  uint8_t bits = 0;
  uint32_t Get(uint32_t value) const { return (value >> shift) & ((1u << bits) - 1u); }
};

// Where the XDK's resource objects keep what NativeXRenderer reads, as byte offsets in the object. Like the
// device layout, they depend on the XDK version (docs/xdk-d3d-reference.md).
struct ObjectLayout {
  // A texture's fetch constant: 6 dwords, as in the device's fetch constants (the front buffer, resolve
  // destinations).
  uint32_t texture_fetch = kUnknown;
  // A surface (render target, depth stencil): its RB_SURFACE_INFO (pitch, MSAA), its RB_COLOR_INFO or
  // RB_DEPTH_INFO, and a u32 with its width and height minus one.
  uint32_t surface_info = kUnknown;
  uint32_t surface_color_depth_info = kUnknown;
  uint32_t surface_size = kUnknown;
  BitField surface_width_minus_one;
  BitField surface_height_minus_one;
  // A vertex or index buffer's base address and size (the trace prints them).
  uint32_t buffer_address = kUnknown;
  uint32_t buffer_size = kUnknown;
};

// Everything NativeXRenderer needs to know about one game's D3D library.
// A draw of the 2D layer after the main 3D view (Profile::overlay_motion, D124), as the profile's overlay_motion_adjust
// sees it: its vertex shader (the microcode's XXH3 hash), its vertex count, its vertices' positions this frame and the
// last (x then y, pixels of the canvas), and whether the last ones are a matched draw's (else they are this frame's:
// no movement). The adjustment may write `previous`.
struct OverlayDraw {
  uint64_t vertex_shader;
  uint32_t vertex_count;
  const float* positions;
  float* previous;
  bool matched;
};

// A pixel shader of the game's that only filters one texture: a blur, or a copy to a smaller size. It adds up `taps`
// reads of the texture at interpolator 0's x and y plus an offset, each times a weight, and writes the sum
// (Profile::filter_shaders). Its fetches must take the fetch constant's filter and read normalized coordinates.
struct FilterShader {
  uint64_t pixel_shader = 0;    // the hash of its microcode, as the trace prints it
  uint32_t fetch_constant = 0;
  uint32_t taps = 0;
  // The first of its float constants with each read's offset (x, y, in texture coordinates) and with each one's weight
  // (the same in the four components). offset_constant 0: four reads half a texel away in each diagonal, all with
  // the weight constant's x, or with weight_xy its x times its y.
  uint32_t offset_constant = 0;
  uint32_t weight_constant = 0;
  bool weight_xy = false;
  bool alpha_zero = false;      // it writes 0 in the alpha
};

// A full-screen draw of the game's that only puts back a picture a resolve took: each pixel of a render target from the same
// pixel of a texture (Profile::restore_shaders). It may put a depth back too, from a depth resolve read as k_8_8_8_8 (D64)
// and drawn into a k_8_8_8_8 color surface at the depth surface's EDRAM (D113).
struct RestoreShader {
  uint64_t pixel_shader = 0;     // the hash of its microcode, as the trace prints it
  uint32_t color_fetch = 0;      // the fetch constant of the texture with the picture
  uint32_t color_target = 0;     // the render target it goes to
  int32_t alpha_constant = -1;   // the float constant whose w the alpha is multiplied by; -1: none
  bool by_position = false;      // it reads the texel at the pixel's position, not at interpolator 0's x and y (0 to 1)
  int32_t depth_fetch = -1;      // the fetch constant of the texture with the depth resolve's words; -1: no depth
  uint32_t depth_target = 0;     // the render target at the depth surface's EDRAM they go to
};

struct Profile {
  const char* game = "";
  const char* xdk_version = "";  // as read from the XEX (for example "2.0.5426")
  DeviceLayout device;
  ObjectLayout objects;
  // The game's output resolution (its front buffer): the image the render scale fits to the screen.
  uint32_t output_width = 1280, output_height = 720;
  // The return address of the Resolve call that copies the finished scene: after the game's
  // post-processing, before its HUD is composited. NativeXRenderer's antialiasing (FXAA or SMAA) is applied to
  // that copy, a texture of the game's output size (resolves from the same caller to other sizes are not
  // the scene). 0: no antialiasing.
  uint32_t scene_resolve_caller = 0;
  // When the game resolves through a function of its own that every resolve goes through (GRAW), the return
  // address one level up as well, in the function that called that one (D65; the trace prints both, as
  // "from <caller> < <its caller>"). It is read from the frame's LR slot, which __savegprlr fills: a game
  // built with the codegen's non_volatile_as_local needs the shared SDK patch that keeps that store. 0: not
  // checked.
  uint32_t scene_resolve_outer_caller = 0;
  // When such copies come more than once a frame (Kameo: the scene with its fog, then the bloom composite, into the
  // same texture), only the first one of each frame is antialiased (D94): the post-processing after it adds no edges.
  // False: every one.
  bool scene_resolve_once = false;
  // Outer return addresses (as scene_resolve_outer_caller's) of copies of the output's size through
  // scene_resolve_caller that are not the scene: copies in the middle of it, which only the game's own passes read
  // (D185; GH Warriors of Rock: stage 12's and two materials', one read by a 128x128 downsample). Never antialiased,
  // and with scene_resolve_once they do not count as the frame's first copy. 0: unused.
  std::array<uint32_t, 4> scene_resolve_skip_outer_callers{};
  // The game's hooks mark its views (BeginView with the scene's matrix, EndViewGeometry): DLSS and FSR 3.1 jitter the
  // main 3D view between them and run at its end (D47). False: the view is found from the draws, with
  // upscale_resolve_caller (D119).
  bool view_hooks = false;
  // The return address of the Resolve call that copies the finished 3D scene before the game's post-processing reads
  // it, for a game whose views are found from the draws (D119): the main 3D view starts at its first draw of the
  // output size that writes depth with a perspective matrix in its vertex constants (the camera vote's, D118), and
  // ends here, where DLSS or FSR 3.1 runs on it before the copy. It may be scene_resolve_caller (GH Metallica: its
  // copy comes before its HUD and note highway, which stay out of the view). 0: no DLSS or FSR 3.1 without hooks.
  uint32_t upscale_resolve_caller = 0;
  // When the game copies its scene through that caller from more than one place (a function every resolve goes
  // through, as scene_resolve_outer_caller's), the return address one level up as well: only the copy from there is
  // the upscale point (D159; GH Warriors of Rock: its whole scene's copy before the screen effects, not the composite's
  // after them). 0: not checked, any copy of the output's size through upscale_resolve_caller.
  uint32_t upscale_resolve_outer_caller = 0;
  // For a game that draws its main 3D view over two frames (D159; GH Warriors of Rock's split render, as GH5's, D113:
  // the stage and the crowd in one frame, copied and shown nowhere; the next restores them from that copy, draws the
  // band and copies the whole scene for its post-processing): the outer return address (as above) of the first frame's
  // copy of its part of the scene, of the output's size through upscale_resolve_caller. There the view pauses, without
  // DLSS or FSR 3.1, and the rest of that frame (the HUD over the last pair's image) is drawn at the render scale; the
  // next frame takes the view up again with the same jitter and, in the upscaling modes, the reduced targets, and the
  // upscaler runs once, at the upscale point (set upscale_resolve_outer_caller too, so that only the second frame's
  // copy is that point). The history, the draws' matching (D48) and the camera vote (D118) then go from one pair to
  // the next. A frame the game draws whole (no pause) is one view, as without it. 0: every view within one frame.
  uint32_t view_pause_outer_caller = 0;
  // The game draws its 2D layer after the main 3D view (its HUD; GH Metallica's note highway and notes) with inline
  // vertices whose first two floats are their position in pixels of the output canvas (output_width x output_height).
  // With frame generation those draws' motion comes from their vertices, each draw matched with the last frame's
  // (D124), and the HUD-less picture is not used: the 2D layer moves as it moved, the scene's motion behind it.
  bool overlay_motion = false;
  // With overlay_motion: called on the renderer's thread at the frame's end with its 2D layer's draws in order, before
  // their motion is drawn, where the vertices do not show the movement (GH Metallica's board stands still while its
  // texture scrolls): the game sets their last positions. nullptr: none.
  void (*overlay_motion_adjust)(OverlayDraw* draws, size_t count) = nullptr;
  // The game's hooks widen its 16:9 cameras by AspectFactor() (D43): NativeXRenderer then fills an output of any
  // aspect ratio, with a separate render scale per axis, instead of showing the 16:9 image with bars.
  bool widens_cameras = false;
  // The game's post-processing works on reduced copies of the screen, surfaces of the output size divided by a whole
  // number on both axes (1280x720: 640x360, 320x180, 160x90...), whose blurs and downsamples step by the guest's texel
  // in their shader constants: at the render scale those steps skip host texels, and the bloom shows a lattice. With
  // this, those surfaces and the textures resolved through them stay at the guest's size, scale 1, as on the console;
  // resolves into them from a larger target average the texels each one covers (D127; the cvar
  // native_x_renderer_unscaled_screen_fractions turns it off).
  bool unscaled_screen_fractions = false;
  // The game draws its full-screen backgrounds from pixel 0, without Direct3D 9's half pixel: above the guest's
  // resolution they do not reach the picture's first row and column, where the 3D scene behind a menu shows. With this,
  // Present shows the first row and column drawn in their place (D-next-11; the setting
  // native_x_renderer.fill_screen_edge turns it off).
  bool fill_screen_edge = false;
  // DLSS, DLAA and FSR 3.1 (D161): after the upscale point, a draw of the output's size with a perspective matrix that
  // tests depth against the main 3D view's depth, which was drawn jittered, gets the view's jitter, brought to its
  // target's scale, so that its depth test meets the view's surfaces as the view drew them in every frame. GH Warriors
  // of Rock's bloom draws the lit parts of the stage again after its upscale point, testing the scene's depth: without
  // the jitter, a lit window drawn over its wall passed and failed in turn with the view's jitter, and flickered. The
  // jitter moves those draws by a fraction of a pixel, which their game blurs; a game that draws a sharp 3D layer over
  // its upscaled scene with that depth would see it move. false: those draws without jitter.
  bool jitter_after_view = false;
  // The reach of NativeXRenderer's ambient occlusion (native_x_renderer_ao, D178) in the game's world units: about
  // the size of a hand or a step, so that a corner, a fold or a foot on the floor is shaded and a whole wall is not.
  // The cvar native_x_renderer_ao_radius overrides it. 0: no ambient occlusion unless the cvar gives one.
  float ao_radius = 0.0f;
  // A resolve of a 2_10_10_10_FLOAT render target (RGBA16F on the host) brings its values to the guest format's range
  // (D50): RGB within 0-31.875, alpha within 0-1 and rounded to the format's 2 bits, as the console's EDRAM stores it.
  // With this, the alpha keeps the host's precision, only clamped: for a game whose 2D art drawn into such a target
  // looked worse for those 2 bits (POTCAWE's journal page: the text's soft shadow came out as a hard light halo, D137;
  // the cvar native_x_renderer_float_7e3_full_alpha turns it off).
  bool float_7e3_full_alpha = false;
  // The textures the game resolves its 2_10_10_10 surfaces into are RGBA8 on the host, as those surfaces are, so that
  // such a resolve can give its image instead of copying it (D-next-13). The colors are the surface's own; the alpha
  // keeps 8 bits, where the guest's format has 2: for a game that does not read that alpha as 4 steps.
  bool resolve_2_10_10_10_as_8_8_8_8 = false;
  // The game's blurs and reductions, which the library then does itself with fewer reads of the texture, for the same
  // sum, where a draw covers all of its target (D-next-14).
  std::array<FilterShader, 8> filter_shaders{};
  // The game's draws that put back a picture a resolve took (and its depth), which the library then does itself where one
  // covers all of its targets: the image given back instead of drawn, and the depth left where it is (D-next-20).
  std::array<RestoreShader, 4> restore_shaders{};
  // The game reads each occlusion query with Query GetData a frame or more after issuing it, and gives its query
  // objects to different things from use to use (The Beatles: Rock Band's flares: a ring of 256 query ids, a new one
  // per test, each read in the next frame). The latest count for a query's address (D32) is then another thing's, and
  // the flares flickered. With this, GetData answers each use with its own count, measured on the host, waiting for the
  // GPU up to native_x_renderer_query_wait_ms when it has not arrived, else "not ready" (D192). The game hooks
  // QueryGetData. false: D32's answer (the latest count for the address, written by the command processor).
  bool queries_answered_per_use = false;
  // Float constants in which the game gives its shaders the size of a texture they sample, as (width, height,
  // 1 / width, 1 / height), to compute texel positions themselves (POTCAWE's shadow maps: a bilinear filter of four
  // point samples on the map's texels). A resolve result is larger on the host (the render scale, the shadow scale,
  // D92): when the texture bound to `fetch_constant` is one, and the constant holds exactly its guest size, the draw
  // gets its host size instead, so the game's filter works on the host's texels (D93).
  struct TextureSizeConstant {
    bool pixel_shader = true;     // in the pixel shader's float constants, else the vertex shader's
    uint32_t constant = 0;        // the float constant (0-255)
    uint32_t fetch_constant = 0;  // the texture's fetch constant (0-31)
  };
  const TextureSizeConstant* texture_size_constants = nullptr;
  uint32_t texture_size_constant_count = 0;
  // Float constants in which the game gives a filter's sample offsets in texels of a texture it samples, as fractions of
  // its size (GH Warriors of Rock's shadows: nine samples of the shadow map, c10-c13 = +-1 / 400). A resolve result is
  // larger on the host (the shadow scale, D92): with the game's offsets the samples fell several host texels apart,
  // stepped copies of each edge (a lattice on the characters' skin). When the texture bound to `fetch_constant` is one,
  // and every component of the `count` constants from `first_constant` is a whole number of its guest texels (at most
  // 8, not all 0), the draw gets them divided by its host size over its guest size (the smaller of the two axes'), so
  // the samples are as many host texels apart as the game's were guest texels (D143).
  struct TexelOffsetConstants {
    bool pixel_shader = true;     // in the pixel shader's float constants, else the vertex shader's
    uint32_t first_constant = 0;  // the first float constant (0-255)
    uint32_t count = 1;           // how many, consecutive (1-8)
    uint32_t fetch_constant = 0;  // the texture's fetch constant (0-31)
  };
  const TexelOffsetConstants* texel_offset_constants = nullptr;
  uint32_t texel_offset_constant_count = 0;
  // The pipeline list (D129). The title's ID (the stored pipelines' file names: <TITLEID>.pipelines in the cache, the
  // list <TITLEID>.pipelines.list beside the executable), and the game's files that hold its compiled shaders (XDK
  // shader containers; GH Metallica's DATA/FXFILES/MaterialLibrary.bin.xen), relative to the game data root: the
  // list names shaders by hash, and their microcode is read from the player's copy of the game. None, and no
  // read_shader_archives: no list.
  uint32_t title_id = 0;
  const char* const* shader_files = nullptr;
  uint32_t shader_file_count = 0;
  // For a game whose compiled shaders are inside archives NativeXRenderer cannot read (POTCAWE's compressed level
  // packages, D136): the game's own reader, which the tool modes call with the game data root. It passes `add` each
  // buffer that holds XDK shader containers, decompressed; NativeXRenderer keeps their microcode (once each) and nothing
  // else, so a buffer may be dropped when `add` returns. With shader_files or without them. nullptr: none.
  void (*read_shader_archives)(const std::filesystem::path& game_data_root,
                               const std::function<void(const uint8_t* data, size_t size)>& add) = nullptr;
};

// With SDK 0.13 NativeXRenderer is a Xenos graphics driver of its own (D195), selected by gpu.driver = native: the
// game registers its settings and its module, and gives it the profile, in its app (rex::app::App):
//   - RegisterSettings, in OnConfigure: the native_x_renderer.* settings, their old flat names as aliases;
//   - SetProfile, before the graphics driver starts (OnConfigure): the profile must outlive the run;
//   - RegisterModules, in OnRegisterModules: the module that serves the "native" driver.
// When the game launches, the driver takes the guest's memory and starts the trace, the observer and the renderer,
// which presents to the game's window through its own swap chain; the renderer's shaders and pipelines are kept in the
// app's cache root (app.cache_root). If the renderer cannot start, the game does not launch (no fallback).
rex::Result<void> RegisterSettings(rex::ISettingsRegistry& registry);
void SetProfile(const Profile& profile);
void RegisterModules(std::vector<rex::IModule*>& modules);
// Whether the player asked for NativeXRenderer (native_x_renderer.enabled, the old native_x_renderer): the game then
// sets gpu.driver = native before the app chooses its drivers (its GetRequirements).
bool Requested();

// The tool modes (D129), run instead of the game, without a window:
//   --native_x_renderer_prepare_pipelines=<progress file>: the launcher's "Compiling shaders": the pipeline list beside
//     the executable and the player's own stored pipelines compiled for this machine's GPU and driver, before the game
//     starts, so that its draws find them made. The progress is written to that file; a stamp beside the storage
//     (<TITLEID>.prepared) says for which executable, list and driver it was done.
//   --native_x_renderer_make_pipeline_list=<list>, with --native_x_renderer_pipeline_list_inputs=<storage>|<storage>:
//     a list from stored pipelines (the developers' tool): their shaders by hash, those the game's files have.
// ToolModeRequested: whether one was asked for (after the configuration is loaded). RunToolMode: runs it; returns the
// process's exit code (0: done).
bool ToolModeRequested();
int RunToolMode(const Profile& profile, const std::filesystem::path& game_data_root,
                const std::filesystem::path& cache_root);

// Whether NativeXRenderer draws the game (the native driver chose it and the renderer started).
// For game settings that NativeXRenderer does not support yet (for example POTCAWE's 2x MSAA, rendered in two
// EDRAM tiles).
bool Renders();

// How much wider the rendered image is than the game's (output aspect ratio over the game's), when
// NativeXRenderer fills an output that is not 16:9 (Profile::widens_cameras, D43): above 1 for a wider output,
// below 1 for a taller one. The game's camera hooks widen its 16:9 views by it. 1 otherwise. Fixed when the
// renderer starts.
double AspectFactor();

// Whether the draws from now on are a 2D layer laid out for the game's aspect ratio (a HUD, menus, a video
// behind them). While NativeXRenderer fills an output of another aspect ratio (AspectFactor() != 1, D43), those
// draws go into a box of the game's aspect ratio in the middle of their render target instead of being
// stretched with the 3D view. Set by the game's hooks around its 2D views; off again at every Present.
void SetGameAspectBox(bool on);

// The game starts drawing a view: a camera's image (its 3D scene, a reflection, a shadow map, a 2D layer).
// `scene_view_projection`: for a view of the 3D world, its view-projection matrix (16 floats, rows, as the
// game gives them to its shaders, for a row vector); null for any other view. With DLAA
// (native_x_renderer_antialiasing = dlaa, D47), the 3D view drawn into targets of the game's output size (the
// main one: reflections and shadow maps are smaller) is jittered from frame to frame.
void BeginView(const float* scene_view_projection);

// The view's 3D drawing is done and its post-processing starts. For the main 3D view, DLAA runs here on its
// color and depth, and the game's post-processing then reads the antialiased image.
void EndViewGeometry();

// The camera cut to another shot: the next application of DLSS or FSR 3.1 (and frame generation's next frame) starts
// its history again, with no motion, as after a frame without the view (D158). DLSS and FSR keep the last frames'
// image wherever the motion vectors say a pixel came from; across a cut the camera's reprojection joins two unrelated
// shots, and the last shot shows through the new one for a few frames (ghosting). It is a request, safe from any
// thread, taken by the next command the game's D3D thread captures and applied at the next application of DLSS or FSR
// after that command. So it helps only when it is asked for on the game's D3D thread after the frame before the cut
// has been presented (or at least upscaled) and before the cut frame's draws: the cut frame's application then resets.
// A reset that lands on the frame before the cut is useless, not cheap: that frame's own image (the last shot) becomes
// the history, and the cut frame reprojects it as with no reset at all. A game whose cut is decided on a thread that
// runs ahead of its D3D thread (its scripts a frame ahead, as in GH Warriors of Rock) must carry the cut with its frame
// to the D3D thread and ask there as that frame starts (GH Warriors of Rock's src/camera_cuts.cpp); calling it from
// the thread that cuts is not enough. A reset that comes late costs only that frame's quality (DLSS's first image):
// when the frame the new shot first shows in is not known, reset the cut frame and the next one. Nothing without DLSS
// or FSR 3.1.
void ResetTemporalHistory();

// D181: whether the game's main activity is on now (a song in a rhythm game, a level in others): the renderer's
// summary line (written every 3,000 frames) counts the frames presented while it is on apart from all frames, so that a
// player's log measures the play itself and not the menus and loading screens. A game calls it once a frame, from any
// thread; nothing without NativeXRenderer.
void SetMainActivity(bool on);

// D177: an image drawn instead of the guest texture whose base level hashes to `hash` (the hash
// native_x_renderer_texture_log gives, D176), from now on; an empty path: the texture's own again (or D176's folder
// image). `brightness`: the image's colors times it, toward black (1 = as it is), or kAutoBrightness: darkened only as
// much as its average luminance is above kAutoLuminance, to at most kAutoLeast. The image (PNG, JPEG, BMP or TGA, any
// size) is decoded on a worker thread; until it is ready the texture keeps what it showed, so a game asks a little
// before it draws the texture (or preloads). From any thread; nothing without NativeXRenderer.
inline constexpr float kAutoBrightness = -1.0f;
inline constexpr float kAutoLuminance = 0.20f;
inline constexpr float kAutoLeast = 0.35f;
void ReplaceTexture(uint64_t hash, const std::filesystem::path& image, float brightness);
// The same image decoded now, not shown, so a later ReplaceTexture with it is at once. Two at most are kept.
void PreloadTextureImage(const std::filesystem::path& image, float brightness);
// D-next-9: the texture whose base level hashes to `copy` is the game's own copy of `original` with other bytes. While
// ReplaceTexture chose nothing for the copy, and the folder has no image named by its hash, it is drawn with the folder's
// image for the original (D176). A copy of a copy is not followed. From any thread; nothing without NativeXRenderer.
void SetTextureCopy(uint64_t copy, uint64_t original);
// D-next-10: folders of images over the game's textures, each image named by a texture's hash as in D176's folder: a
// game's mod packs. A later pack's image wins over an earlier one's; D176's own folder wins over all of them, and
// ReplaceTexture over everything. `name`: the pack's, for the log. Called before the renderer starts; nothing without
// NativeXRenderer.
struct TexturePack {
  std::string name;
  std::filesystem::path folder;
};
void SetTexturePacks(std::vector<TexturePack> packs);

}  // namespace native_x_renderer

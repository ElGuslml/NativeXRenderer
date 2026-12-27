/**
 * NativeXRenderer's settings (native_x_renderer.*), one owner registered by the NativeXRenderer module. The
 * flat names of the old SDK's cvars (native_x_renderer_<name>) are aliases (D195).
 */

#pragma once

#include <string>

#include <rex/setting.h>
#include <rex/types.h>

namespace native_x_renderer {

using rex::f64;
using rex::i32;

class Settings final : public rex::SettingOwner {
 public:
  Settings() : SettingOwner("native_x_renderer") {}

  REX_SETTING(bool, enabled, false,
              "Draw the game with NativeXRenderer instead of the SDK's Xenos emulation (read at startup): the game "
              "then chooses the native graphics driver (gpu.driver = native). Off in the library; a game that is "
              "ready turns it on in its own configuration. If it cannot start, the game does not launch: the "
              "launcher offers the Xenos path",
              ::rex::kInitOnly);

  // device.cpp
  REX_SETTING(std::string, present_mode, "",
              "How frames reach the screen (D106, D107): empty = MAILBOX (no tearing, no wait for the "
                      "display), else IMMEDIATE (tearing); \"vsync\" = FIFO, each frame shown once, never torn; "
                      "\"mailbox\" = MAILBOX, else FIFO; \"immediate\" = IMMEDIATE (tearing, or a variable refresh "
                      "rate display following the game), else MAILBOX. FIFO where the driver offers none of them");
  // device.cpp
  REX_SETTING(i32, swap_chain_images, 3,
              "The swap chain's images (2 or 3; D-mac-8). With V-Sync each frame waits for the ones before it to be "
                    "shown: 3 lets the GPU work a frame further ahead (fewer missed refreshes when a frame is slow), 2 "
                    "shows each frame up to a refresh sooner (less latency between a frame's end and the screen)",
              ::rex::kInitOnly);
  // device.cpp
  REX_SETTING(std::string, window_present_mode, "vsync",
              "With V-Sync (native_x_renderer_present_mode \"vsync\") in a window that does not cover its "
                      "display (D182): \"vsync\" = FIFO as everywhere else; \"mailbox\" or \"immediate\" = that "
                      "mode there, and the display queue drain (D172) not acting. Such a window is on a display plane "
                      "or, with something animating the desktop behind it, composed by Windows, where FIFO held "
                      "frames back. Borderless and full screen keep FIFO");
  // nvidia_profile.cpp
  REX_SETTING(std::string, nvidia_present_method, "",
              "NVIDIA's \"Vulkan/OpenGL present method\" for this executable, written into the driver's profile "
                      "before the device is made (D197): \"native\" (prefer native: overlays name Vulkan from the "
                      "start), \"dxgi\" (prefer layered on DXGI swapchain), \"auto\" (the driver's choice: DXGI "
                      "until the window loses the display, native afterwards); empty leaves the driver's profiles "
                      "alone");
  // device.cpp
  REX_SETTING(bool, dynamic_rendering, true,
              "Draw with Vulkan's dynamic rendering (VK_KHR_dynamic_rendering, core in 1.3) where the device has "
                    "it, without render pass objects (D130): a pipeline names its targets' formats only, the first "
                    "step to pipelines linked from parts. False: DiligentCore's render passes, as before. Read at "
                    "startup");
  // device.cpp
  REX_SETTING(std::string, pipeline_library, "auto",
              "Game pipelines linked from parts (Vulkan's graphics pipeline libraries, D132): a draw whose "
                      "pipeline is new gets one linked from parts in microseconds, and the whole pipeline, compiled "
                      "behind it, replaces it. auto = on an NVIDIA GPU (an AMD one lost its device with it in King Kong "
                      "Recompiled), on, off. Needs dynamic rendering (D130) and the resource signature (D131). Read at "
                      "startup", ::rex::Allowed{"auto", "on", "off"});
  // device.cpp
  REX_SETTING(std::string, unoptimized_kills, "auto",
              "The pipelines whose pixel shader discards pixels compiled without the driver's optimization (D-next-7). "
                      "auto = on AMD's own driver older than Vulkan 1.3 (22.6.1, the last for its GCN 1 to 3 GPUs), whose "
                      "optimizer crashes on some of them; on, off. Read at startup",
              ::rex::Allowed{"auto", "on", "off"});
  // draw.cpp
  REX_SETTING(i32, draw_log, 0,
              "Bring-up: log the first N draws NativeXRenderer processes (primitive, indices, shaders)");
  // draw.cpp
  REX_SETTING(std::string, alpha_to_coverage, "auto",
              "Alpha to coverage on targets without MSAA (D69, D114, D138): auto (blend on surfaces the game "
                      "draws with MSAA, dither on those it draws at 1x), blend (the color blended by its alpha, depth "
                      "written where the alpha is at least 0.5: close to the game's MSAA) or dither (the shader's 2x2 "
                      "pattern, as on the console without MSAA; it needs the GPU's sample rate shading, without which "
                      "alpha to coverage is off there)");
  // draw.cpp
  REX_SETTING(bool, texel_offset_constants, true,
              "For a game whose profile lists them (D143): a filter's sample offsets in a texture's texels follow "
                    "the texture's size on the host (a shadow map drawn larger by the shadow quality: its samples stay "
                    "neighbours, smooth edges); false = the game's offsets, which step over host texels");
  // draw.cpp, tools.cpp
#if defined(__APPLE__)
  static constexpr bool kPipelineCacheDefault = false;
#else
  static constexpr bool kPipelineCacheDefault = true;
#endif
  REX_SETTING(bool, pipeline_cache, kPipelineCacheDefault,
              "DiligentCore's pipeline cache, the driver's binaries of the pipelines compiled before (<title>.vkcache; "
                    "read at startup, D-mac-4). Off by default on macOS: MoltenVK locks the whole cache while it compiles "
                    "each pipeline, and Metal keeps its own cache of the compiled shaders");
  // device.cpp, platform.cpp
  REX_SETTING(std::string, macos_driver, "moltenvk",
              "macOS: the Vulkan driver (read at startup, D-mac-3): moltenvk (MoltenVK: half KosmicKrisp's GPU power with "
                      "D-mac-2, frames shown direct to the display), kosmickrisp (LunarG's Mesa driver on Metal) or loader "
                      "(the Vulkan loader's choice). VK_DRIVER_FILES, when set, wins",
              ::rex::Allowed{"moltenvk", "kosmickrisp", "loader"});
  // shaders.cpp
#if defined(__APPLE__)
  static constexpr bool kNoContractionDefault = false;
#else
  static constexpr bool kNoContractionDefault = true;
#endif
  REX_SETTING(bool, no_contraction, kNoContractionDefault,
              "The translated shaders' arithmetic decorated NoContraction (read at startup, D-mac-2): the console's "
                    "rounding, no fused multiply-adds. Off by default on macOS: Apple GPUs pay for every such "
                    "operation (SPIRV-Cross's MSL makes each a call that is not inlined; Mesa keeps each unfused); "
                    "the position output stays invariant");
  // draw.cpp
  REX_SETTING(bool, scale_in_constants, true,
              "The translated shaders read the render scale they revert from each draw's constants (read at "
                    "startup, D128): one translation, and so one driver pipeline cache, for every window size and "
                    "internal resolution, and a draw at another scale (reduced, a shadow map, a native copy of the "
                    "screen) reads its pixel position right; false: the scale is written into each translation");
  // guest_memory.cpp
  REX_SETTING(bool, unwatch_rewritten, true,
              "Guest memory pages the game rewrites every frame are compared by hash at each use instead of "
                    "being watched for writes (D97)");
  // guest_memory.cpp
  REX_SETTING(bool, map_guest_memory, true,
              "Every guest memory page read once on a thread of its own when the draw path starts, so that the "
                    "renderer's copies of new data (a screen's textures) do not map each page as they read it (D108)");
  // guest_memory.cpp
  REX_SETTING(bool, compare_unwatched, true,
              "Pages left unwatched (D97) are compared with a copy of what the mirror holds, kept on the CPU, "
                    "instead of by hash (D110)");
  // guest_memory.cpp
  REX_SETTING(i32, memory_check_threads, -1,
              "Threads that compare and copy the guest memory pages a batch of draws needs, with the renderer's "
                     "(D150): -1 from the processor's threads (none below 8, up to 3), 0 none");
  // native_x_renderer.cpp
  REX_SETTING(bool, lean_setters, true,
              "Follow the D3D state setters lean (D140): with the renderer alone, a setter's packets are read "
                    "only if it wrote some; off, every setter goes through the state tracker's full path");
  // observer.cpp
  REX_SETTING(bool, verify, false,
              "Observer: the verify key (or native_x_renderer_verify_at) compares the GPU state of every "
                    "draw with the D3D device's, through the SDK's draw observer");
  // observer.cpp
  REX_SETTING(i32, verify_frames, 1,
              "Observer: how many frames one verification covers");
  // observer.cpp
  REX_SETTING(i32, verify_at, 0,
              "Observer: verify from the frame with this number without pressing the key (0 = off)");
  // pipelines.cpp
  REX_SETTING(bool, binding_cache, true,
              "Each set of textures and samplers a pipeline draws with keeps a shader resource binding of its "
                    "own, written once, instead of a descriptor set written at every commit (read at startup, D111)");
  // pipelines.cpp
  REX_SETTING(bool, resource_signature, true,
              "The game pipelines share one resource signature, their textures and samplers named by their place "
                    "(read at startup, D131): one pipeline layout for all of them. False: each pipeline's own layout "
                    "from its shaders, as before");
  // renderer.cpp
  REX_SETTING(std::string, antialiasing, "smaa",
              "Antialiasing (read at startup): smaa or fxaa on the finished scene, before the HUD (needs the "
                      "game's profile to name the scene's resolve); dlaa, NVIDIA DLSS at the render resolution before "
                      "the game's post-processing (needs the game's hooks to mark its views; SMAA where DLSS is not "
                      "available); or off. Experimental, not finished (D53): dlss_quality, dlss_balanced, "
                      "dlss_performance or dlss_ultra_performance, the 3D view drawn at a lower resolution and "
                      "upscaled by DLSS; fsr_native, AMD FSR 3.1 at the render resolution, and fsr_quality, "
                      "fsr_balanced, fsr_performance or fsr_ultra_performance, upscaled by FSR 3.1 (D116)");
  // renderer.cpp
  REX_SETTING(std::string, dlss_model, "",
              "DLSS's model, for dlaa and the dlss_* modes (read at startup, D156): empty or transformer, "
                      "NVIDIA's default for the mode (render preset 0, a Transformer model in DLSS 310: K for DLAA, "
                      "Quality and Balanced, M for Performance, L for Ultra Performance); cnn, the CNN model (render "
                      "preset F, which DLSS 310.9 takes, E too; 310.5.3 has no E); a letter A to Z, that render "
                      "preset (for tests). A hint to NGX: the NVIDIA App's DLSS override wins over it, and NGX takes "
                      "the mode's default for a preset its DLSS does not have");
  // renderer.cpp
  REX_SETTING(bool, dlss_log, false,
              "NGX's own log at its verbose level, in the game's log (read at startup, D156): the DLSS it loaded "
                    "and the render preset it used, which native_x_renderer_dlss_model asked for");
  // renderer.cpp
  REX_SETTING(bool, object_motion, true,
              "DLSS (DLAA and the DLSS modes): motion vectors of their own for the objects that move on "
                    "their own, characters and animated props (read at startup); false: the camera's motion only");
  // renderer.cpp
  REX_SETTING(bool, camera_vote, false,
              "DLSS and FSR 3.1: the camera's motion found by a vote of the main view's draws (their "
                    "world-view-projection this frame and the last, D118) instead of the matrix the game's view hook "
                    "gives (read at startup); the log compares the two where the game has the hook");
  // renderer.cpp
  REX_SETTING(std::string, views, "",
              "DLSS and FSR 3.1: where the main 3D view starts and ends (read at startup): hooks (the game's "
                      "BeginView / EndViewGeometry, D47), auto (found from the draws, up to the profile's "
                      "upscale_resolve_caller, with the camera vote: D119), or empty for the profile's choice");
  // renderer.cpp
  REX_SETTING(bool, frame_generation, false,
              "AMD FSR 3.1 frame generation (read at startup, D123): a frame between each two of the game's, "
                    "presented before the game's. Needs DLSS or FSR 3.1 (their 3D view and motion vectors) and a game "
                    "running at half the display's refresh rate; with V-Sync the two are shown a refresh apart");
  // renderer.cpp
  REX_SETTING(bool, pipeline_storage, true,
              "Keep the shaders and pipelines used between runs, and prepare them at startup (read at startup)");
  // renderer.cpp
  REX_SETTING(bool, wait_offscreen_pipelines, true,
              "A draw into a target not of the game's output size (post-processing, masks, shadows) waits for "
                    "its shaders and pipeline instead of being skipped (D101); false: skipped, as the scene's draws");
  // renderer.cpp
  REX_SETTING(bool, read_back_locks, true,
              "A texture the GPU resolved into, locked by the game, is copied back into guest memory before the "
                    "lock returns, as the console's memory holds the resolve (D171): the CPU reads what the GPU drew "
                    "(Rock Band 2's faces and instrument finishes). Needs the game's TextureLock hook");
  // renderer.cpp
  REX_SETTING(bool, queries_per_use, true,
              "For a game whose profile asks for it (The Beatles: Rock Band's flares), Query GetData answers each "
                    "use of an occlusion query with its own count (D192); false: the latest count for its address, as "
                    "the command processor writes it (D32)");
  // renderer.cpp
  REX_SETTING(f64, query_wait_ms, 4.0,
              "D192: how long Query GetData waits for the GPU when a use's count has not arrived; then it "
                      "answers \"not ready\", as the console's GPU does when it has not finished the query");
  // renderer.cpp
  REX_SETTING(bool, query_submit, true,
              "D193: with D192's answers per use, each occlusion query's end submits the frame's commands so far "
                    "to the GPU, which then measures the query while the game goes on with the frame; false: the "
                    "frame's commands go at its Present, and a slower GPU may not have measured a query when the game "
                    "asks a frame later");
  // renderer.cpp
  REX_SETTING(bool, skip_steady_passes, true,
              "A pass the game draws frame after frame does not wait for its pipelines as other offscreen draws "
                    "do: skipped until they are ready, it mends itself, and a slow pipeline does not stop the game "
                    "(D126); false: every offscreen draw waits");
  // renderer.cpp
  REX_SETTING(bool, fill_screen, true,
              "Fill an output that is not 16:9, with a render scale per axis, when the game's hooks widen its "
                    "cameras (read at startup); false: the 16:9 image with bars");
  // renderer.cpp
  REX_SETTING(f64, aspect, 0.0,
              "With native_x_renderer_fill_screen, the image's aspect ratio (read at startup, D104): 0 = the "
                      "output's, which it fills; another (2.3889 for 21:9, 3.5556 for 32:9) renders the game at that "
                      "ratio, with bars where the output is narrower or wider");
  // renderer.cpp
  REX_SETTING(bool, thread, true,
              "Run the renderer on a thread of its own (read at startup, D71): the game's render thread only "
                    "captures what each D3D call needs, and the renderer's thread draws, through DiligentCore and the "
                    "driver. Off: all of it on the game's render thread, inside its D3D calls");
  // renderer.cpp
  REX_SETTING(bool, precise_gate, true,
              "With the renderer's own thread (read at startup, D142): the command processor's signals to the "
                    "game wait only for the commands the game had submitted before each one (the SDK's change 88), "
                    "not for everything it has queued since, so the game's waits for the GPU overlap with the "
                    "renderer's work. Off: every signal waits for everything (D71)");
  // renderer.cpp
  REX_SETTING(bool, present_with_swaps, false,
              "Show each frame when the command processor executes the game's swap for it, as the SDK's "
                    "presenters do, instead of when the game calls Present (read at startup, D86): the game's CPU "
                    "runs a frame ahead, and its delays (Kameo's Bink videos) then do not reach the screen. Needs "
                    "the renderer's own thread (native_x_renderer_thread)");
  // renderer.cpp
  REX_SETTING(std::string, scaling, "bilinear",
              "How the image is scaled into the window when the internal resolution is lower (read at "
                      "startup, D115): bilinear; fsr, AMD FidelityFX Super Resolution 1; nis, NVIDIA Image Scaling");
  // renderer.cpp
  REX_SETTING(f64, sharpness, -1.0,
              "Sharpening when presenting, 0 to 1 (read at startup, D115): with bilinear AMD CAS, with fsr "
                      "FSR 1's RCAS, with nis NIS's own; 0 none; negative, the filter's default (bilinear none, fsr "
                      "RCAS at 0.2 stops, nis 0.5)");
  // renderer.cpp
  REX_SETTING(f64, resolution_scale, 0.0,
              "Render scale, host pixels per guest pixel (read at startup). 0: from the screen, the largest "
                      "at which the game's image fits the monitor or the window (at least 1). Below 1, down to 0.25 "
                      "(D175): only the game's output-size targets are drawn at it, every smaller one at least at its "
                      "own size");
  // renderer.cpp
  REX_SETTING(f64, scene_scale, 0.0,
              "The main 3D view's resolution as a fraction of the render resolution on each axis, 0.125 to 1 "
                      "(read at startup, D174): drawn smaller, then scaled up where DLSS would be by "
                      "native_x_renderer_scaling (fsr, nis or bilinear) and sharpened by native_x_renderer_sharpness, "
                      "so the HUD and the game's effects stay at the render resolution; it may go below the game's "
                      "own resolution. 0 or 1: the render resolution. Needs the game's views (an upscale point or "
                      "view hooks); not with DLSS or FSR 3.1");
  // renderer.cpp
  REX_SETTING(std::string, ao, "off",
              "Ambient occlusion of NativeXRenderer's own on the main 3D view (read at startup, D178): off, "
                      "low, medium, high or ultra (XeGTAO's quality levels). At the view's end, before DLSS, FSR 3.1 "
                      "or the scene's scaling and before the game's post-processing. Needs the game's views (an upscale "
                      "point or view hooks) and a radius (the game's profile, or native_x_renderer_ao_radius)");
  // renderer.cpp
  REX_SETTING(f64, ao_radius, 0.0,
              "The ambient occlusion's reach in the game's world units (read at startup, D178). 0: the game's "
                      "profile's");
  // renderer.cpp
  REX_SETTING(f64, ao_strength, 1.0,
              "The ambient occlusion's strength (read at startup, D178): 1 as computed, 0.5 half, 2 doubled");
  // renderer.cpp
  REX_SETTING(f64, ao_bright, 0.85,
              "The luminance (0-1) from which the ambient occlusion fades out, to none on white (read at "
                      "startup, D178): lamps, screens and fire are not darkened. 1: never");
  // renderer.cpp
  REX_SETTING(bool, ao_spare_translucent, true,
              "The ambient occlusion spares the light that translucent draws (light beams, haze) added over a "
                    "surface: the view's color copied before each run of them (read at startup, D188). False: the "
                    "whole pixel darkened, as before");
  // renderer.cpp
  REX_SETTING(bool, ao_spare_untested, false,
              "With native_x_renderer_ao_spare_translucent: the view's color also copied before a blended draw "
                    "that tests no depth (its depth test off or always, none written: light volumes, flares, a "
                    "full-screen haze), so that the light it adds over the surfaces drawn before it is spared too "
                    "(read at startup, D-next). False: such draws not seen, as in D188");
  // renderer.cpp
  REX_SETTING(bool, ao_at_copy, false,
              "With native_x_renderer_ao_spare_translucent: the ambient occlusion applied to the view's color at "
                    "its first copy, before its translucent draws, so that haze, light volumes and washes drawn over a "
                    "surface (whatever their blending) cover the occluded surface; at the view's end only where the "
                    "depth changed since (read at startup, D-next-2). False: applied at the view's end with D188's "
                    "share");
  // renderer.cpp
  REX_SETTING(bool, ao_debug, false,
              "The ambient occlusion's multiplier drawn in place of the 3D view, to tune its radius (read at "
                    "startup, D178)");
  // renderer.cpp
  REX_SETTING(std::string, ao_resolution, "full",
              "The resolution the ambient occlusion is computed at (read at startup, D184): full (the 3D "
                      "view's) or half (half its width and height, a quarter of the work, enlarged by depth onto the "
                      "view)");
  // renderer.cpp
  REX_SETTING(i32, ao_denoise, 0,
              "The ambient occlusion's denoise passes, the last included (read at startup, D187): 1-4, each one "
                     "more edge-aware 3x3 blur of its noise (smoother, a little softer). 0: one with a temporal "
                     "upscaler (DLSS, FSR 3.1), which accumulates the noise away, two without");
  // renderer.cpp
  REX_SETTING(f64, ao_denoise_blur, 1.2,
              "The ambient occlusion's denoise: the weight of a pixel against its neighbors' (read at startup, "
                      "D187; XeGTAO's denoise blur beta): 1.2 XeGTAO's; lower blurs the grain more");
  // renderer.cpp
  REX_SETTING(bool, ao_noise_moves, false,
              "The ambient occlusion's noise pattern changed in every frame without a temporal upscaler too "
                    "(read at startup, D187): at a high frame rate the eye averages the grain away; it may shimmer");
  // renderer.cpp
  REX_SETTING(f64, texture_lod_bias, 0.0,
              "The main 3D view's textures sharper (negative) or softer (positive), in mip levels, on top of "
                      "what its resolution gives (read at startup, D178): -0.5 or -1 sharpen the venue's textures, "
                      "and may make fine patterns shimmer in motion. Needs the game's views (an upscale point or view "
                      "hooks). 0: as the resolution gives");
  // renderer.cpp
  REX_SETTING(f64, upscaler_lod_bias, 0.0,
              "With DLSS, DLAA or FSR 3.1, a bias added to the main 3D view's textures, in mip levels (read at "
                      "startup, D178): -1 is AMD's and Arm's advice for temporal upscalers (log2 of the render to the "
                      "display resolution, which the reduced targets already get, minus one), whose accumulation over "
                      "frames resolves the detail a single frame would show as shimmer. 0: the resolution's alone");
  // renderer.cpp
  REX_SETTING(f64, shadow_scale, 0.0,
              "The shadow maps' scale, host pixels per guest pixel on both axes (read at startup, D92): the "
                      "depth passes with no color target that are not of the game's output size are drawn at least "
                      "at this scale (2: twice the game's resolution, 4: four times). 0, or below the render scale: "
                      "the render scale, as everything else");
  // renderer.cpp
  REX_SETTING(bool, unscaled_screen_fractions, true,
              "For a game whose profile asks for it (read at startup, D127): the reduced copies of the screen its "
                    "post-processing works on (the output size divided by a whole number, as 640x360 and 320x180) "
                    "are drawn at the game's resolution, as on the console, so that its bloom and blurs show no "
                    "lattice; false: at the render scale, as everything else");
  // renderer.cpp
  REX_SETTING(bool, fill_screen_edge, true,
              "For a game whose profile asks for it (read at startup, D-next-11): above the game's resolution, the "
                    "picture's first row and column, which its full-screen backgrounds do not reach, show the next one's "
                    "colors; false: what was drawn there before, such as the 3D scene behind a menu");
  // renderer.cpp
  REX_SETTING(bool, float_7e3_full_alpha, true,
              "For a game whose profile asks for it (read at startup, D137): a resolve of a 2_10_10_10_FLOAT "
                    "render target keeps its alpha at the host's precision, clamped to 0-1; false: rounded to the "
                    "format's 2 bits, as the console's EDRAM stores it");
  // renderer.cpp
  REX_SETTING(i32, resolved_memory_mb, 384,
              "Resolved textures unused for a minute that still hold the game's resolve are kept while all the "
                     "resolved textures take at most this many MB, as the console's memory keeps a resolve until "
                     "something writes there; above it the least recently used are freed (D96). 0: freed after a "
                     "minute unused, as before D96");
  // renderer.cpp
  REX_SETTING(bool, record_thread, false,
              "The DiligentCore calls recorded on a thread of their own while the renderer's thread prepares the "
                    "next commands (D154)");
  // renderer.cpp
#if defined(__APPLE__)
  static constexpr bool kDisplayQueueDrainDefault = false;  // D-mac-5
#else
  static constexpr bool kDisplayQueueDrainDefault = true;
#endif
  REX_SETTING(bool, display_queue_drain, kDisplayQueueDrainDefault,
              "With the record thread (D154) and V-Sync: when the display's queue holds a frame more than it "
                    "needs (the frame before still unfinished at 16 Presents in a row while the GPU works under 80 % of "
                    "the interval), one frame is not shown, which ends the frame of latency and the uneven frame times "
                    "it brought (D172); false: never. Off by default on macOS (D-mac-5): MoltenVK's queue is not that deep, "
                    "and the frames it left out were the stutters");
  // renderer.cpp
#if defined(__APPLE__)
  static constexpr bool kSubmitBeforePresentDefault = true;
#else
  static constexpr bool kSubmitBeforePresentDefault = false;
#endif
  REX_SETTING(bool, submit_before_present, kSubmitBeforePresentDefault,
              "A frame's drawing is given to the GPU on its own as soon as it is recorded, before the window's image "
                    "is asked for, and only the last pass (the picture into the window) waits for the display (D-mac-9). "
                    "On by default on macOS, where MoltenVK holds the whole submission until the display frees an image: "
                    "the GPU began each frame a refresh late. false: one submission a frame, at Present");
  // renderer.cpp
  REX_SETTING(i32, record_delay, 0,
              "Testing the record stage (record_queue.h): the DiligentCore calls the renderer has turned into "
                     "operations run every this many commands instead of at once, on the same thread; 0: at once");
  // renderer.cpp
  REX_SETTING(i32, upload_ahead, 256,
              "Uploads ahead (D98): the vertex and index data of up to this many draws queued behind a draw are "
                     "uploaded with its own, up to the frame's end, so that their copies end the render pass once; 0: "
                     "each draw uploads its own");
  // renderer.cpp
  REX_SETTING(bool, present_one_pass, true,
              "The front buffer through the gamma ramp straight into the window's image when it is of the "
                    "window's size and nothing scales it (D163): one pass instead of the ramp into a texture, a clear "
                    "and a copy. The same picture (the ramp's result rounded as the texture held it); false: as before");
  // renderer.cpp, record_queue.cpp
  REX_SETTING(bool, clears_in_pass, true,
              "A clear of a whole target done as the next draw's render pass starts (its load action) when that draw "
                    "binds the target (D-mac-1), not in a pass of its own: on a tile GPU (Apple's) each pass stores its "
                    "targets whole and the next loads them again. false: as before");
  // renderer.cpp
  REX_SETTING(bool, upscale_late, false,
              "DLSS's evaluation one frame late (D164): at the upscale point the motion vectors are drawn and the "
                    "last evaluated image is used, and this view's evaluation runs first thing in the next frame. Evens "
                    "the GPU time of a game whose frames alternate a light and a heavy one (a view over two frames, "
                    "D159); the 3D image then shows one view later. Not with DLAA, FSR 3.1 nor frame generation; read "
                    "at startup (experimental)");
  // renderer.cpp
  REX_SETTING(bool, gpu_passes, false,
              "For measuring: the GPU time of each kind of pass in the log every 600 frames (a timestamp at each "
                    "change of the draws' target, the clears, the resolves, the antialiasing, the upscaler, the uploads "
                    "and the present; read at startup). While it is on the record thread (D154) is not started: the "
                    "DiligentCore calls are recorded on the renderer's thread");
  // shaders.cpp
  REX_SETTING(bool, specialize, true,
              "Pixel shaders specialized to what each draw sets per texture and per state (the textures' signs "
                    "and swizzles, the textures at the render scale, the flags), compiled behind the generic ones and "
                    "drawn with once ready (read at startup, D146). False: the generic shaders only, as before");
  // state.cpp
  REX_SETTING(bool, packet_data_physical, true,
              "The data a command buffer packet points at (a shader's microcode, its literal constants) read "
                    "through the SDK's view of physical memory, as the GPU reads it (D186); false: through the guest's "
                    "view, as before (a game that frees a shader its frame still uses then faults: Guitar Hero II)");
  // texture_replacements.cpp
  REX_SETTING(std::string, texture_replacements, "",
              "A folder of images that replace the game's textures (D176): each named by the hash "
                      "native_x_renderer_texture_log gives (16 hexadecimal digits, then anything), .dds, .png, .jpg, "
                      ".jpeg, .bmp or .tga, subfolders too; relative to the game's executable. Empty: none");
  // texture_replacements.cpp
  REX_SETTING(i32, texture_memory_mb, 0,
              "The video memory the images that replace the game's textures may take, in MB (D-next-10): above it, the "
                    "ones not drawn for a while are given up for the ones the game draws. 0: a quarter of the GPU's, "
                    "from 256 MB to 4 GB (an eighth of a GPU's that shares the PC's memory, 1 GB at most)");
  // texture_replacements.cpp
  REX_SETTING(bool, texture_reload, false,
              "Look at the folders of images that replace the game's textures twice a second and read again what "
                    "changed, to see an image as it is drawn (D-next-10)");
  // texture_replacements.cpp
  REX_SETTING(bool, texture_log, false,
              "Log each texture the first time it loads: the hash of its base level that names a replacement "
                    "image (D176), its format, size and levels");
  // texture_replacements.cpp
  REX_SETTING(bool, texture_dump, false,
              "Write each 2D DXT1, DXT3, DXT5 or 8_8_8_8 texture's base level the first time it loads, as a DDS "
                    "file named by its hash in texture_dump next to the executable (D176), or in the user data folder "
                    "for a macOS .app (D-mac-11)");
  // tools.cpp
  REX_SETTING(std::string, prepare_pipelines, "",
              "Tool mode (D129): compile the pipeline list beside the executable and the stored pipelines for "
                      "this GPU and driver, write the progress to this file, and quit without starting the game (the "
                      "launcher's \"Compiling shaders\")", ::rex::kInitOnly);
  // tools.cpp
  REX_SETTING(std::string, make_pipeline_list, "",
              "Tool mode (D129): write a pipeline list to this file from the stored pipelines named by "
                      "native_x_renderer_pipeline_list_inputs, and quit without starting the game", ::rex::kInitOnly);
  // tools.cpp
  REX_SETTING(std::string, pipeline_list_inputs, "",
              "The stored pipelines (<TITLEID>.pipelines files) a pipeline list is made from, separated by '|' "
                      "(D129)", ::rex::kInitOnly);
  // trace.cpp
  REX_SETTING(bool, trace, false,
              "Count the game's D3D calls per frame and log a summary; the trace key or "
                    "native_x_renderer_trace_dump_at dumps whole frames, call by call");
  // trace.cpp
  REX_SETTING(i32, trace_interval, 300,
              "Trace: log the call counts of one frame every this many frames (0 = never)");
  // trace.cpp
  REX_SETTING(i32, trace_dump_frames, 1,
              "Trace: how many consecutive frames one dump covers");
  // trace.cpp
  REX_SETTING(i32, trace_dump_at, 0,
              "Trace: dump the frame with this number without pressing the key (0 = off)");
};

/** The settings, created on first use. */
Settings& GetSettings();

/** The flat names of the old SDK (native_x_renderer_<name>) and the scoped names they stand for. */
inline constexpr struct {
  const char* flat;
  const char* scoped;
} kSettingAliases[] = {
    {"native_x_renderer", "native_x_renderer.enabled"},
    {"native_x_renderer_present_mode", "native_x_renderer.present_mode"},
    {"native_x_renderer_swap_chain_images", "native_x_renderer.swap_chain_images"},
    {"native_x_renderer_window_present_mode", "native_x_renderer.window_present_mode"},
    {"native_x_renderer_nvidia_present_method", "native_x_renderer.nvidia_present_method"},
    {"native_x_renderer_dynamic_rendering", "native_x_renderer.dynamic_rendering"},
    {"native_x_renderer_pipeline_library", "native_x_renderer.pipeline_library"},
    {"native_x_renderer_unoptimized_kills", "native_x_renderer.unoptimized_kills"},
    {"native_x_renderer_draw_log", "native_x_renderer.draw_log"},
    {"native_x_renderer_alpha_to_coverage", "native_x_renderer.alpha_to_coverage"},
    {"native_x_renderer_texel_offset_constants", "native_x_renderer.texel_offset_constants"},
    {"native_x_renderer_scale_in_constants", "native_x_renderer.scale_in_constants"},
    {"native_x_renderer_no_contraction", "native_x_renderer.no_contraction"},
    {"native_x_renderer_macos_driver", "native_x_renderer.macos_driver"},
    {"native_x_renderer_pipeline_cache", "native_x_renderer.pipeline_cache"},
    {"native_x_renderer_unwatch_rewritten", "native_x_renderer.unwatch_rewritten"},
    {"native_x_renderer_map_guest_memory", "native_x_renderer.map_guest_memory"},
    {"native_x_renderer_compare_unwatched", "native_x_renderer.compare_unwatched"},
    {"native_x_renderer_memory_check_threads", "native_x_renderer.memory_check_threads"},
    {"native_x_renderer_lean_setters", "native_x_renderer.lean_setters"},
    {"native_x_renderer_verify", "native_x_renderer.verify"},
    {"native_x_renderer_verify_frames", "native_x_renderer.verify_frames"},
    {"native_x_renderer_verify_at", "native_x_renderer.verify_at"},
    {"native_x_renderer_binding_cache", "native_x_renderer.binding_cache"},
    {"native_x_renderer_resource_signature", "native_x_renderer.resource_signature"},
    {"native_x_renderer_antialiasing", "native_x_renderer.antialiasing"},
    {"native_x_renderer_dlss_model", "native_x_renderer.dlss_model"},
    {"native_x_renderer_dlss_log", "native_x_renderer.dlss_log"},
    {"native_x_renderer_object_motion", "native_x_renderer.object_motion"},
    {"native_x_renderer_camera_vote", "native_x_renderer.camera_vote"},
    {"native_x_renderer_views", "native_x_renderer.views"},
    {"native_x_renderer_frame_generation", "native_x_renderer.frame_generation"},
    {"native_x_renderer_pipeline_storage", "native_x_renderer.pipeline_storage"},
    {"native_x_renderer_wait_offscreen_pipelines", "native_x_renderer.wait_offscreen_pipelines"},
    {"native_x_renderer_read_back_locks", "native_x_renderer.read_back_locks"},
    {"native_x_renderer_queries_per_use", "native_x_renderer.queries_per_use"},
    {"native_x_renderer_query_wait_ms", "native_x_renderer.query_wait_ms"},
    {"native_x_renderer_query_submit", "native_x_renderer.query_submit"},
    {"native_x_renderer_skip_steady_passes", "native_x_renderer.skip_steady_passes"},
    {"native_x_renderer_fill_screen", "native_x_renderer.fill_screen"},
    {"native_x_renderer_aspect", "native_x_renderer.aspect"},
    {"native_x_renderer_thread", "native_x_renderer.thread"},
    {"native_x_renderer_precise_gate", "native_x_renderer.precise_gate"},
    {"native_x_renderer_present_with_swaps", "native_x_renderer.present_with_swaps"},
    {"native_x_renderer_scaling", "native_x_renderer.scaling"},
    {"native_x_renderer_sharpness", "native_x_renderer.sharpness"},
    {"native_x_renderer_resolution_scale", "native_x_renderer.resolution_scale"},
    {"native_x_renderer_scene_scale", "native_x_renderer.scene_scale"},
    {"native_x_renderer_ao", "native_x_renderer.ao"},
    {"native_x_renderer_ao_radius", "native_x_renderer.ao_radius"},
    {"native_x_renderer_ao_strength", "native_x_renderer.ao_strength"},
    {"native_x_renderer_ao_bright", "native_x_renderer.ao_bright"},
    {"native_x_renderer_ao_spare_translucent", "native_x_renderer.ao_spare_translucent"},
    {"native_x_renderer_ao_spare_untested", "native_x_renderer.ao_spare_untested"},
    {"native_x_renderer_ao_at_copy", "native_x_renderer.ao_at_copy"},
    {"native_x_renderer_ao_debug", "native_x_renderer.ao_debug"},
    {"native_x_renderer_ao_resolution", "native_x_renderer.ao_resolution"},
    {"native_x_renderer_ao_denoise", "native_x_renderer.ao_denoise"},
    {"native_x_renderer_ao_denoise_blur", "native_x_renderer.ao_denoise_blur"},
    {"native_x_renderer_ao_noise_moves", "native_x_renderer.ao_noise_moves"},
    {"native_x_renderer_texture_lod_bias", "native_x_renderer.texture_lod_bias"},
    {"native_x_renderer_upscaler_lod_bias", "native_x_renderer.upscaler_lod_bias"},
    {"native_x_renderer_shadow_scale", "native_x_renderer.shadow_scale"},
    {"native_x_renderer_unscaled_screen_fractions", "native_x_renderer.unscaled_screen_fractions"},
    {"native_x_renderer_float_7e3_full_alpha", "native_x_renderer.float_7e3_full_alpha"},
    {"native_x_renderer_resolved_memory_mb", "native_x_renderer.resolved_memory_mb"},
    {"native_x_renderer_record_thread", "native_x_renderer.record_thread"},
    {"native_x_renderer_display_queue_drain", "native_x_renderer.display_queue_drain"},
    {"native_x_renderer_submit_before_present", "native_x_renderer.submit_before_present"},
    {"native_x_renderer_record_delay", "native_x_renderer.record_delay"},
    {"native_x_renderer_upload_ahead", "native_x_renderer.upload_ahead"},
    {"native_x_renderer_present_one_pass", "native_x_renderer.present_one_pass"},
    {"native_x_renderer_clears_in_pass", "native_x_renderer.clears_in_pass"},
    {"native_x_renderer_upscale_late", "native_x_renderer.upscale_late"},
    {"native_x_renderer_gpu_passes", "native_x_renderer.gpu_passes"},
    {"native_x_renderer_specialize", "native_x_renderer.specialize"},
    {"native_x_renderer_packet_data_physical", "native_x_renderer.packet_data_physical"},
    {"native_x_renderer_texture_replacements", "native_x_renderer.texture_replacements"},
    {"native_x_renderer_texture_memory_mb", "native_x_renderer.texture_memory_mb"},
    {"native_x_renderer_texture_reload", "native_x_renderer.texture_reload"},
    {"native_x_renderer_texture_log", "native_x_renderer.texture_log"},
    {"native_x_renderer_texture_dump", "native_x_renderer.texture_dump"},
    {"native_x_renderer_prepare_pipelines", "native_x_renderer.prepare_pipelines"},
    {"native_x_renderer_make_pipeline_list", "native_x_renderer.make_pipeline_list"},
    {"native_x_renderer_pipeline_list_inputs", "native_x_renderer.pipeline_list_inputs"},
    {"native_x_renderer_trace", "native_x_renderer.trace"},
    {"native_x_renderer_trace_interval", "native_x_renderer.trace_interval"},
    {"native_x_renderer_trace_dump_frames", "native_x_renderer.trace_dump_frames"},
    {"native_x_renderer_trace_dump_at", "native_x_renderer.trace_dump_at"},
};

}  // namespace native_x_renderer

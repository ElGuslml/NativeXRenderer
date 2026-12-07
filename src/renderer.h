// NativeXRenderer - the renderer (internal). See renderer.cpp.

#pragma once

#include <filesystem>
#include <native_x_renderer/native_x_renderer.h>

#include "gpu_hooks.h"

struct ImDrawData;

struct PPCContext;

namespace native_x_renderer {
class StateTracker;
struct TrackedCall;
}  // namespace native_x_renderer

namespace native_x_renderer::renderer {

// Reads the native_x_renderer cvar. On: creates the host device on the game's window (detaching the SDK's
// presenter from it) and turns the SDK's host rendering off. Returns true if the renderer is on, so the
// hooks must report the calls.
// `native_window`: the game's window (an HWND), which the renderer presents to through its own swap chain.
bool Initialize(const Profile& profile, GpuHooks* graphics, void* native_window,
                const std::filesystem::path& cache_root);
// The title ends (the native driver's DetachTitle, after the game's threads and before the command processor stop;
// D196): the renderer's thread stops and the draw path goes, with the guest memory's write listeners it holds, which
// the SDK waits for before the title's memory goes. The device and its swap chain stay until the process ends.
void DetachTitle();
// The SDK's ImGui overlays of the frame (the driver's RenderOverlays, on the SDK's present thread): recorded, and drawn
// over the renderer's next presented frame.
void RecordOverlays(ImDrawData& draw_data);

// See native_x_renderer::AspectFactor and native_x_renderer::SetGameAspectBox.
double AspectFactor();
void SetGameAspectBox(bool on);
// See native_x_renderer::BeginView and native_x_renderer::EndViewGeometry.
void BeginView(const float* scene_view_projection);
void EndViewGeometry();
// See native_x_renderer::ResetTemporalHistory: safe from any thread, useful only when asked for on the game's D3D
// thread between the last frame's present and the cut frame's draws.
void ResetTemporalHistory();
// See native_x_renderer::SetMainActivity (D181): from any thread.
void SetMainActivity(bool on);

// From the hook dispatch (native_x_renderer.cpp), on the render thread: each captures a command for the
// renderer (D71). OnEnter: before the original runs;
// OnLeave: an outermost device call finished, and the tracker holds the state after it.
void OnEnter(Call call, PPCContext& ctx, uint8_t* base, bool nested);
void OnLeave(const TrackedCall& tracked, StateTracker& tracker, PPCContext& ctx, uint8_t* base);
void OnFrameEnd(uint32_t frame);
// D171: TextureLock on the thread that draws: a texture the GPU resolved into since it was last read back is copied
// back into guest memory, and the call returns once it is there.
void OnTextureLock(PPCContext& ctx, const uint8_t* base);
// D192: Query GetData on the thread that draws, with Profile::queries_answered_per_use: its arguments at its entry, and
// at its end the answer for the query's last use, its own count (or "not ready"), in place of the guest's.
void OnQueryGetDataEnter(const PPCContext& ctx);
void OnQueryGetDataLeave(PPCContext& ctx, uint8_t* base);

}  // namespace native_x_renderer::renderer

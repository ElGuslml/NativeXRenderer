// NativeXRenderer - NVIDIA's "Vulkan/OpenGL present method" for the game's executable (D197).
#pragma once

#include <string_view>

namespace native_x_renderer {

// Sets the driver profile setting "Vulkan/OpenGL present method" (NVAPI DRS 0x20D690F8) of the running executable to
// `mode`: "native" (prefer native), "dxgi" (prefer layered on DXGI swapchain), "auto" (the driver's choice); empty
// leaves the driver's profiles alone. Through NVAPI (nvapi64.dll, with NVIDIA's driver only): the profile that holds
// the executable, or a new one with it; written only when its value differs. Before the Vulkan instance is created, so
// that the driver reads it in this run. Windows only; does nothing elsewhere or without NVAPI.
void ApplyNvidiaPresentMethod(std::string_view mode);

}  // namespace native_x_renderer

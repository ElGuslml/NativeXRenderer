// NativeXRenderer - what differs between the host systems (internal): the Vulkan loader's own functions, the renderer's
// threads, and on macOS the game window's Metal layer.
//
// The loader is asked directly (before DiligentCore creates its instance, and for the physical device's properties it
// does not keep): vulkan-1.dll on Windows; on macOS the loader the game already loaded (the Vulkan SDK's
// libvulkan.1.dylib, or MoltenVK alone), the same names volk tries, so the same image DiligentCore uses.

#pragma once

#include <cstdint>

namespace native_x_renderer::platform {

// macOS: makes the Vulkan loader loadable by name before DiligentCore's volk asks for it ("libvulkan.dylib",
// "libvulkan.1.dylib"): a program started outside the Vulkan SDK's shell, or from an .app, has no DYLD_LIBRARY_PATH, and
// with gpu.driver = native the SDK has not loaded its own. Found as the SDK finds it ($REX_VULKAN_SDK, $VULKAN_SDK, next
// to the executable or in its bundle, /usr/local, Homebrew) and loaded by its full path: a later dlopen of its leaf name
// returns that image. Returns the path loaded (empty when one was loaded already or none was found). Elsewhere a no-op.
const char* PreloadVulkanLoader();

// A function of the Vulkan loader (vkCreateInstance, vkGetPhysicalDeviceProperties, ...), null without a loader.
void* VulkanProc(const char* name);

// The calling thread's name, for debuggers and profilers.
void NameThisThread(const char* name);

// The calling thread below normal priority (background work).
void LowerThisThreadPriority();

#if defined(__APPLE__)
// The NSView a CAMetalLayer backs (a layer-backed view is its layer's delegate), for DiligentCore's MacOSNativeWindow.
void* ViewOfMetalLayer(void* layer);

// The Metal layer's drawable size in pixels; false when it has none yet.
bool MetalLayerDrawableSize(void* layer, uint32_t& width, uint32_t& height);
#endif

}  // namespace native_x_renderer::platform

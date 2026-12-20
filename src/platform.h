// NativeXRenderer - what differs between the host systems (internal): the Vulkan loader's own functions, the renderer's
// threads, and on macOS the game window's Metal layer.
//
// The loader is asked directly (before DiligentCore creates its instance, and for the physical device's properties it
// does not keep): vulkan-1.dll on Windows; on macOS the loader the game already loaded (the Vulkan SDK's
// libvulkan.1.dylib, or MoltenVK alone), the same names volk tries, so the same image DiligentCore uses.

#pragma once

#include <cstdint>
#include <string>

namespace native_x_renderer::platform {

// macOS: makes the Vulkan loader loadable by name before DiligentCore's volk asks for it ("libvulkan.dylib",
// "libvulkan.1.dylib"): a program started outside the Vulkan SDK's shell, or from an .app, has no DYLD_LIBRARY_PATH, and
// with gpu.driver = native the SDK has not loaded its own. Found as the SDK finds it ($REX_VULKAN_SDK, $VULKAN_SDK, next
// to the executable or in its bundle, /usr/local, Homebrew) and loaded by its full path: a later dlopen of its leaf name
// returns that image. Returns the path loaded (empty when one was loaded already or none was found). Elsewhere a no-op.
const char* PreloadVulkanLoader();

// macOS: the Vulkan driver the instance will load (D-next-8): "moltenvk" or "kosmickrisp" sets VK_DRIVER_FILES to that
// driver's manifest, found where the loader is looked for (share/vulkan/icd.d under each place); anything else leaves
// the loader's choice. A VK_DRIVER_FILES or VK_ICD_FILENAMES naming a manifest is kept; one naming a folder (the
// Vulkan SDK's setup-env.sh) is where the driver is looked for first. Before the instance is created.
// Returns what was chosen, for the log. Elsewhere a no-op (empty).
std::string ChooseVulkanDriver(const std::string& driver);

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

#include "platform.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#else
#include <dlfcn.h>
#include <pthread.h>
#include <sys/resource.h>
#endif

#if defined(__APPLE__)
#include <mach-o/dyld.h>

#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <CoreGraphics/CGGeometry.h>
#include <objc/message.h>
#include <objc/runtime.h>
#endif

namespace native_x_renderer::platform {

namespace {

#ifdef _WIN32
HMODULE Loader() {
  static HMODULE loader = [] {
    HMODULE module = GetModuleHandleW(L"vulkan-1.dll");
    return module ? module : LoadLibraryW(L"vulkan-1.dll");
  }();
  return loader;
}
#else
void* Loader() {
  static void* loader = [] {
#if defined(__APPLE__)
    static const char* const kNames[] = {"libvulkan.dylib", "libvulkan.1.dylib", "libMoltenVK.dylib"};
#else
    static const char* const kNames[] = {"libvulkan.so.1", "libvulkan.so"};
#endif
    // The image already loaded first (the game's, DiligentCore's), then any.
    for (const char* name : kNames) {
      if (void* handle = dlopen(name, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD)) return handle;
    }
    for (const char* name : kNames) {
      if (void* handle = dlopen(name, RTLD_NOW | RTLD_LOCAL)) return handle;
    }
    return static_cast<void*>(nullptr);
  }();
  return loader;
}
#endif

}  // namespace

const char* PreloadVulkanLoader() {
#if defined(__APPLE__)
  static std::string loaded;
  static bool done = false;
  if (done) return loaded.c_str();
  done = true;
  for (const char* leaf : {"libvulkan.dylib", "libvulkan.1.dylib"}) {
    if (dlopen(leaf, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD)) return loaded.c_str();
  }
  namespace fs = std::filesystem;
  std::vector<fs::path> roots;
  for (const char* variable : {"REX_VULKAN_SDK", "VULKAN_SDK"}) {
    if (const char* value = std::getenv(variable); value && *value) {
      roots.emplace_back(value);
      roots.emplace_back(fs::path(value) / "macOS");
    }
  }
  char executable[4096];
  uint32_t size = sizeof(executable);
  if (_NSGetExecutablePath(executable, &size) == 0) {
    std::error_code error;
    const fs::path folder = fs::weakly_canonical(fs::path(executable), error).parent_path();
    roots.push_back(folder);
    roots.push_back(folder / "vulkan");
    if (folder.filename() == "MacOS") {  // Contents/MacOS in an .app
      roots.push_back(folder.parent_path());
      roots.push_back(folder.parent_path() / "Resources" / "vulkan");
    }
  }
  roots.emplace_back("/usr/local");
  roots.emplace_back("/opt/homebrew");
  for (const fs::path& root : roots) {
    for (const char* relative : {"lib/libvulkan.1.dylib", "Frameworks/libvulkan.1.dylib", "libvulkan.1.dylib"}) {
      const fs::path candidate = root / relative;
      std::error_code error;
      if (!fs::exists(candidate, error)) continue;
      if (dlopen(candidate.c_str(), RTLD_NOW | RTLD_GLOBAL)) {
        loaded = candidate.string();
        return loaded.c_str();
      }
    }
  }
  return loaded.c_str();
#else
  return "";
#endif
}

void* VulkanProc(const char* name) {
#ifdef _WIN32
  HMODULE loader = Loader();
  return loader ? reinterpret_cast<void*>(GetProcAddress(loader, name)) : nullptr;
#else
  void* loader = Loader();
  return loader ? dlsym(loader, name) : nullptr;
#endif
}

void NameThisThread(const char* name) {
#ifdef _WIN32
  std::wstring wide(name, name + std::char_traits<char>::length(name));
  SetThreadDescription(GetCurrentThread(), wide.c_str());
#elif defined(__APPLE__)
  pthread_setname_np(name);
#else
  pthread_setname_np(pthread_self(), name);
#endif
}

void LowerThisThreadPriority() {
#ifdef _WIN32
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__APPLE__)
  // A utility thread: the system keeps it on the efficiency cores when the performance ones are busy.
  pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#else
  setpriority(PRIO_PROCESS, 0, 5);
#endif
}

#if defined(__APPLE__)
void* ViewOfMetalLayer(void* layer) {
  if (!layer) return nullptr;
  using Send = void* (*)(void*, SEL);
  return reinterpret_cast<Send>(objc_msgSend)(layer, sel_registerName("delegate"));
}

bool MetalLayerDrawableSize(void* layer, uint32_t& width, uint32_t& height) {
  if (!layer) return false;
  using Send = CGSize (*)(void*, SEL);
  const CGSize size = reinterpret_cast<Send>(objc_msgSend)(layer, sel_registerName("drawableSize"));
  if (size.width < 1.0 || size.height < 1.0) return false;
  width = uint32_t(size.width + 0.5);
  height = uint32_t(size.height + 0.5);
  return true;
}
#endif

}  // namespace native_x_renderer::platform

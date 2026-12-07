// NativeXRenderer - NVIDIA's "Vulkan/OpenGL present method" for the game's executable (D197).
//
// With "Auto" (the driver's default) NVIDIA presents a Vulkan swap chain through a DXGI swap chain while the window may
// go to the display without the compositor; once the window loses that (Alt+Tab, a window over it) it presents natively
// and stays so for the rest of the run. Overlays name the API of the present they hooked, so the same game showed
// D3D12 and then Vulkan. The frame pacing was the same both ways (D197). NVAPI's driver settings (DRS) are reached
// through nvapi_QueryInterface and the functions' IDs of NVIDIA's public NVAPI SDK (nvapi_interface.h); the structures
// are the SDK's, version 1.

#include "nvidia_profile.h"

#include <rex/logging/log_category.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <string>
#include <type_traits>

#ifdef _WIN32
#include <windows.h>
#endif

namespace native_x_renderer {

#ifdef _WIN32
namespace {

constexpr uint32_t kPresentMethodSetting = 0x20D690F8;  // OGL_CPL_PREFER_DXPRESENT
constexpr uint32_t kPreferNative = 0, kPreferDxgi = 1, kAuto = 2;
constexpr int kOk = 0;
constexpr int kExecutableNotFound = -166;  // NVAPI_EXECUTABLE_NOT_FOUND
constexpr int kProfileNotFound = -163;     // NVAPI_PROFILE_NOT_FOUND
constexpr int kSettingNotFound = -160;     // NVAPI_SETTING_NOT_FOUND
constexpr size_t kUnicodeMax = 2048;       // NVAPI_UNICODE_STRING_MAX

using UnicodeString = uint16_t[kUnicodeMax];
using Handle = void*;

struct DrsSetting {  // NVDRS_SETTING_V1
  uint32_t version;
  UnicodeString setting_name;
  uint32_t setting_id;
  uint32_t setting_type;  // NVDRS_DWORD_TYPE = 0
  uint32_t setting_location;
  uint32_t is_current_predefined;
  uint32_t is_predefined_valid;
  uint8_t predefined_value[4 + 4096];
  uint8_t current_value[4 + 4096];
};

struct DrsProfile {  // NVDRS_PROFILE_V1
  uint32_t version;
  UnicodeString profile_name;
  uint32_t gpu_support;
  uint32_t is_predefined;
  uint32_t num_of_apps;
  uint32_t num_of_settings;
};

struct DrsApplication {  // NVDRS_APPLICATION_V1
  uint32_t version;
  uint32_t is_predefined;
  UnicodeString app_name;
  UnicodeString user_friendly_name;
  UnicodeString launcher;
};

template <typename T>
constexpr uint32_t Version() {
  return uint32_t(sizeof(T)) | (1u << 16);
}

void Copy(UnicodeString& out, const std::wstring& text) {
  std::memset(out, 0, sizeof(out));
  const size_t n = std::min(text.size(), kUnicodeMax - 1);
  for (size_t i = 0; i < n; ++i) out[i] = uint16_t(text[i]);
}

const char* Name(uint32_t value) {
  switch (value) {
    case kPreferNative:
      return "prefer native";
    case kPreferDxgi:
      return "prefer layered on DXGI swapchain";
    case kAuto:
      return "auto";
    default:
      return "unknown";
  }
}

struct Nvapi {
  using QueryInterface = void*(__cdecl*)(uint32_t);
  int(__cdecl* initialize)() = nullptr;
  int(__cdecl* create_session)(Handle*) = nullptr;
  int(__cdecl* destroy_session)(Handle) = nullptr;
  int(__cdecl* load_settings)(Handle) = nullptr;
  int(__cdecl* save_settings)(Handle) = nullptr;
  int(__cdecl* find_application)(Handle, UnicodeString*, Handle*, DrsApplication*) = nullptr;
  int(__cdecl* find_profile)(Handle, UnicodeString*, Handle*) = nullptr;
  int(__cdecl* create_profile)(Handle, DrsProfile*, Handle*) = nullptr;
  int(__cdecl* create_application)(Handle, Handle, DrsApplication*) = nullptr;
  int(__cdecl* get_setting)(Handle, Handle, uint32_t, DrsSetting*) = nullptr;
  int(__cdecl* set_setting)(Handle, Handle, DrsSetting*) = nullptr;

  bool Load() {
    HMODULE module = LoadLibraryW(L"nvapi64.dll");
    if (!module) return false;
    auto query = reinterpret_cast<QueryInterface>(GetProcAddress(module, "nvapi_QueryInterface"));
    if (!query) return false;
    auto get = [query](auto& out, uint32_t id) {
      out = reinterpret_cast<std::remove_reference_t<decltype(out)>>(query(id));
      return out != nullptr;
    };
    return get(initialize, 0x0150E828) && get(create_session, 0x0694D52E) && get(destroy_session, 0xDAD9CFF8) &&
           get(load_settings, 0x375DBD6B) && get(save_settings, 0xFCBC7E14) && get(find_application, 0xEEE566B2) &&
           get(find_profile, 0x7E4A9A0B) && get(create_profile, 0xCC176068) && get(create_application, 0x4347A9DE) &&
           get(get_setting, 0x73BF8338) && get(set_setting, 0x577DD202);
  }
};

std::wstring ExecutableName() {
  wchar_t path[MAX_PATH] = {};
  const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::wstring name(path, n);
  if (const size_t slash = name.find_last_of(L"\\/"); slash != std::wstring::npos) name.erase(0, slash + 1);
  std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
  return name;
}

std::string Narrow(const std::wstring& text) {
  std::string out;
  for (wchar_t c : text) out += c < 128 ? char(c) : '?';
  return out;
}

}  // namespace
#endif

void ApplyNvidiaPresentMethod(std::string_view mode) {
  if (mode.empty()) return;
#ifdef _WIN32
  uint32_t wanted;
  if (mode == "native") {
    wanted = kPreferNative;
  } else if (mode == "dxgi") {
    wanted = kPreferDxgi;
  } else if (mode == "auto") {
    wanted = kAuto;
  } else {
    REXLOG_WARN("[native_x_renderer] nvidia_present_method \"{}\" is none of native, dxgi, auto: the driver is left "
                "as it is", mode);
    return;
  }
  Nvapi api;
  if (!api.Load() || api.initialize() != kOk) return;  // not NVIDIA's driver
  Handle session = nullptr;
  if (api.create_session(&session) != kOk) return;
  const std::wstring exe = ExecutableName();
  auto done = [&](int status, const char* step) {
    if (status != kOk) {
      REXLOG_WARN("[native_x_renderer] NVIDIA's present method for {} not set: {} failed ({}) (D197)", Narrow(exe),
                  step, status);
    }
    api.destroy_session(session);
  };
  if (int status = api.load_settings(session); status != kOk) return done(status, "loading the driver's settings");

  UnicodeString name;
  Copy(name, exe);
  Handle profile = nullptr;
  DrsApplication app{};
  app.version = Version<DrsApplication>();
  int status = api.find_application(session, &name, &profile, &app);
  if (status == kExecutableNotFound) {
    // A profile of its own, named after the executable, holding it.
    const std::wstring profile_name = exe + L" (NativeXRenderer)";
    UnicodeString profile_text;
    Copy(profile_text, profile_name);
    status = api.find_profile(session, &profile_text, &profile);
    if (status == kProfileNotFound) {
      DrsProfile info{};
      info.version = Version<DrsProfile>();
      Copy(info.profile_name, profile_name);
      status = api.create_profile(session, &info, &profile);
    }
    if (status != kOk) return done(status, "making its profile");
    DrsApplication added{};
    added.version = Version<DrsApplication>();
    Copy(added.app_name, exe);
    Copy(added.user_friendly_name, profile_name);
    if (status = api.create_application(session, profile, &added); status != kOk) {
      return done(status, "adding the executable to its profile");
    }
  } else if (status != kOk) {
    return done(status, "finding the executable's profile");
  }

  DrsSetting current{};
  current.version = Version<DrsSetting>();
  status = api.get_setting(session, profile, kPresentMethodSetting, &current);
  uint32_t was = kAuto;
  const bool had = status == kOk;
  if (had) {
    std::memcpy(&was, current.current_value, sizeof(was));
    if (was == wanted) {
      REXLOG_INFO("[native_x_renderer] NVIDIA's Vulkan/OpenGL present method for {}: {} (D197)", Narrow(exe),
                  Name(wanted));
      return done(kOk, "");
    }
  } else if (status != kSettingNotFound) {
    return done(status, "reading the setting");
  }
  DrsSetting setting{};
  setting.version = Version<DrsSetting>();
  setting.setting_id = kPresentMethodSetting;
  setting.setting_type = 0;
  std::memcpy(setting.current_value, &wanted, sizeof(wanted));
  if (status = api.set_setting(session, profile, &setting); status != kOk) return done(status, "setting it");
  if (status = api.save_settings(session); status != kOk) return done(status, "saving the driver's settings");
  REXLOG_INFO("[native_x_renderer] NVIDIA's Vulkan/OpenGL present method for {} set to {} (was {}; "
              "native_x_renderer.nvidia_present_method, D197)",
              Narrow(exe), Name(wanted), had ? Name(was) : "not set");
  done(kOk, "");
#endif
}

}  // namespace native_x_renderer

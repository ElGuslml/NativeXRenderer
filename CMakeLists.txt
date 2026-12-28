# NativeXRenderer - native renderer for Xbox 360 games recompiled with the ReXGlue SDK (see README.md).
#
# Phase 1: the trace (src/trace.cpp) and the observer (src/observer.cpp, with the SDK's draw observer
# of its recomp branch, D89). Phase 2: DiligentCore (Vulkan) and the renderer (docs/plan.md). This repository
# contains no game-specific code or addresses (docs/decisions.md, D3); a game adds it as a submodule
# (docs/integrating-a-game.md).
#
# A game's hook definitions (NATIVE_X_RENDERER_HOOK, include/native_x_renderer/hooks.h) are compiled into the
# game's executable, never into this static library: the generated functions are weak, and a strong
# definition inside an archive member is not guaranteed to be pulled in when the weak one is already
# defined.
#
# Add this repository after the ReXGlue SDK (the game's generated/rexglue.cmake): DiligentCore reuses the
# SDK's Vulkan-Headers, SPIRV-Headers and xxHash targets instead of defining its own.

# ---------------------------------------------------------------------------------------------------
# The version (include/native_x_renderer/version.h, CHANGELOG.md, D198): NATIVE_X_RENDERER_VERSION for the game's
# CMake, and the commit as `git describe` names it (NATIVE_X_RENDERER_REVISION, in the startup log's line), read when
# the build is configured. Not a git checkout (a copy inside another repository): the version alone.
# A new version in version.h configures again, so that the variable and the revision follow it.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/include/native_x_renderer/version.h")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/include/native_x_renderer/version.h" _nxr_version_lines
    REGEX "^#define NATIVE_X_RENDERER_VERSION_(MAJOR|MINOR|PATCH) [0-9]+$")
foreach(_nxr_line IN LISTS _nxr_version_lines)
  string(REGEX MATCH "_(MAJOR|MINOR|PATCH) ([0-9]+)$" _nxr_match "${_nxr_line}")
  set(_nxr_version_${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
endforeach()
if(NOT DEFINED _nxr_version_MAJOR OR NOT DEFINED _nxr_version_MINOR OR NOT DEFINED _nxr_version_PATCH)
  message(FATAL_ERROR "NativeXRenderer: no version in include/native_x_renderer/version.h")
endif()
set(NATIVE_X_RENDERER_VERSION "${_nxr_version_MAJOR}.${_nxr_version_MINOR}.${_nxr_version_PATCH}")
set(NATIVE_X_RENDERER_REVISION "")
find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
  execute_process(COMMAND "${GIT_EXECUTABLE}" describe --tags --always --match "v[0-9]*"
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      OUTPUT_VARIABLE NATIVE_X_RENDERER_REVISION OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
endif()
if(NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  set(NATIVE_X_RENDERER_VERSION "${NATIVE_X_RENDERER_VERSION}" PARENT_SCOPE)
  set(NATIVE_X_RENDERER_REVISION "${NATIVE_X_RENDERER_REVISION}" PARENT_SCOPE)
endif()
message(STATUS "NativeXRenderer ${NATIVE_X_RENDERER_VERSION} (${NATIVE_X_RENDERER_REVISION})")

# ---------------------------------------------------------------------------------------------------
# DiligentCore: the Vulkan backend only.
#
# The integration problems Hell's Gate documented (docs/credits.md), and what is done about them:
# - glslang and SPIRV-Tools: the SDK builds glslang (its targets would collide), and NativeXRenderer gives
#   Diligent SPIR-V from the SDK's translator, never GLSL or HLSL source: DILIGENT_NO_GLSLANG and
#   DILIGENT_NO_HLSL, which also skip SPIRV-Tools.
# - AVX2: Diligent adds -mavx2 to its release builds through a normal variable that a cache value
#   cannot override; the project builds for x86-64-v2, so the flag is removed from
#   Diligent-BuildSettings after the subdirectory is added.
# - VSync and BC1: handled where the swap chain and the texture formats are created (src/).
set(NATIVE_X_RENDERER_DILIGENT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/diligent-core" CACHE PATH
    "DiligentCore source tree (a submodule of this repository)")
foreach(_option
    DILIGENT_NO_DIRECT3D11 DILIGENT_NO_DIRECT3D12 DILIGENT_NO_OPENGL DILIGENT_NO_METAL DILIGENT_NO_WEBGPU
    DILIGENT_NO_ARCHIVER DILIGENT_NO_GLSLANG DILIGENT_NO_HLSL DILIGENT_NO_DSR DILIGENT_NO_FSR)
  set(${_option} ON CACHE BOOL "Set by native_x_renderer" FORCE)
endforeach()
# DLSS (Phase 5, D46): DiligentCore's SuperResolution module, with NVIDIA's NGX SDK fetched when configuring
# (DiligentGraphics/DLSS-Headers; the DLSS runtime itself from NVIDIA's repository, D157, below). DirectSR (D3D12)
# and FSR 1 (its shaders need the HLSL compiler) are left out. The module enables DLSS only with a Windows SDK of
# 10.0.26100 or later, which it reads from the WindowsSDKVersion variable that Visual Studio's prompts set; these
# Ninja builds have none, so the newest installed SDK is passed that way.
if(WIN32 AND NOT DEFINED ENV{WindowsSDKVersion})
  cmake_host_system_information(RESULT _nxr_kits_root QUERY WINDOWS_REGISTRY
      "HKLM/SOFTWARE/Microsoft/Windows Kits/Installed Roots" VALUE KitsRoot10)
  if(NOT _nxr_kits_root)
    set(_nxr_kits_root "C:/Program Files (x86)/Windows Kits/10")
  endif()
  file(GLOB _nxr_sdk_versions RELATIVE "${_nxr_kits_root}/Include" "${_nxr_kits_root}/Include/10.*")
  if(_nxr_sdk_versions)
    list(SORT _nxr_sdk_versions COMPARE NATURAL ORDER DESCENDING)
    list(GET _nxr_sdk_versions 0 _nxr_sdk_version)
    set(ENV{WindowsSDKVersion} "${_nxr_sdk_version}")
  endif()
endif()
set(DILIGENT_NO_SUPER_RESOLUTION OFF CACHE BOOL "Set by native_x_renderer" FORCE)  # DLSS, below
set(DILIGENT_BUILD_TESTS OFF CACHE BOOL "Set by native_x_renderer" FORCE)
set(DILIGENT_INSTALL_CORE OFF CACHE BOOL "Set by native_x_renderer" FORCE)
set(DILIGENT_NO_FORMAT_VALIDATION ON CACHE BOOL "Set by native_x_renderer" FORCE)
# DiligentCore reuses the SDK's Vulkan headers (SDK 0.13 names them rex-vulkan-headers).
if(TARGET rex-vulkan-headers AND NOT TARGET Vulkan::Headers)
  add_library(Vulkan::Headers ALIAS rex-vulkan-headers)
endif()
# NativeXRenderer's changes to DiligentCore (diligent_patches/, decision D22), applied before it is added.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_diligent_patches.cmake")
add_subdirectory("${NATIVE_X_RENDERER_DILIGENT_DIR}" "${CMAKE_BINARY_DIR}/diligent-core" EXCLUDE_FROM_ALL)

get_target_property(_diligent_options Diligent-BuildSettings INTERFACE_COMPILE_OPTIONS)
if(_diligent_options)
  list(TRANSFORM _diligent_options REPLACE "-mavx2" "")
  list(TRANSFORM _diligent_options REPLACE "/arch:AVX2" "")
  set_property(TARGET Diligent-BuildSettings PROPERTY INTERFACE_COMPILE_OPTIONS "${_diligent_options}")
endif()

# ---------------------------------------------------------------------------------------------------
# The SDK's graphics code NativeXRenderer uses in process (decisions D15, D195). SDK 0.13 builds its shared Xenos
# code (command processor, shared memory, primitive processor, texture cache, shaders, draw state, the driver base)
# into the static rexgpu-xenos-base, linked here as into each of its driver modules; NativeXRenderer is a Xenos
# graphics driver of its own (src/driver.cpp, gpu.driver = native). The SPIR-V translator is compiled only into the
# SDK's Vulkan driver, so it is compiled here again, with glslang's default resource limits for NativeXRenderer's
# utility shaders (src/glsl.cpp, D16). REX_GPU_XENOS_STATIC: the shared code's symbols are this executable's own.
set(_nxr_sdk_gpu "${REXSDK_DIR}/src/gpu/xenos")
add_library(native_x_renderer_sdk STATIC
    ${_nxr_sdk_gpu}/pipeline/shader/spirv.cpp
    ${_nxr_sdk_gpu}/pipeline/shader/spirv_builder.cpp
    ${_nxr_sdk_gpu}/pipeline/shader/spirv_translator.cpp
    ${_nxr_sdk_gpu}/pipeline/shader/spirv_translator_alu.cpp
    ${_nxr_sdk_gpu}/pipeline/shader/spirv_translator_fetch.cpp
    ${_nxr_sdk_gpu}/pipeline/shader/spirv_translator_memexport.cpp
    ${_nxr_sdk_gpu}/pipeline/shader/spirv_translator_rb.cpp
    ${REXSDK_DIR}/thirdparty/glslang/StandAlone/ResourceLimits.cpp
)
target_compile_definitions(native_x_renderer_sdk PUBLIC REX_GPU_XENOS_STATIC)
target_compile_features(native_x_renderer_sdk PUBLIC cxx_std_23)
target_compile_options(native_x_renderer_sdk PRIVATE -Wno-unused-variable)
# The SDK's private sources and its generated headers (the build's version header).
target_include_directories(native_x_renderer_sdk PUBLIC "${REXSDK_DIR}/src" "${REXSDK_DIR}"
    "${ReXGlue_BINARY_DIR}/include" "${REXSDK_DIR}/thirdparty/renderdoc" "${REXSDK_DIR}/thirdparty/glslang")
target_link_libraries(native_x_renderer_sdk PUBLIC rexgpu-xenos-base rex::sdk rexgpu rex-vulkan-headers glslang
    glslang::SPIRV PRIVATE xxHash::xxhash)
rexglue_apply_target_settings(native_x_renderer_sdk)

# ---------------------------------------------------------------------------------------------------
# The library.

add_library(native_x_renderer STATIC
    src/native_x_renderer.cpp
    src/trace.cpp
    src/observer.cpp
    src/state.cpp
    src/renderer.cpp
    src/commands.cpp
    src/device.cpp
    src/pipeline_crash.cpp
    src/targets.cpp
    src/blit.cpp
    src/overlay.cpp
    src/aa.cpp
    src/ao.cpp
    src/scaling.cpp
    src/upscaler.cpp
    src/framegen.cpp
    src/overlay_motion.cpp
    src/fsr.cpp
    src/motion.cpp
    src/camera_vote.cpp
    src/glsl.cpp
    src/guest_memory.cpp
    src/record_queue.cpp
    src/primitives.cpp
    src/shaders.cpp
    src/spirv_patch.cpp
    src/pipelines.cpp
    src/textures.cpp
    src/gamma.cpp
    src/guest_textures.cpp
    src/texture_images.cpp
    src/texture_replacements.cpp
    src/queries.cpp
    src/storage.cpp
    src/pipeline_list.cpp
    src/tools.cpp
    src/draw.cpp
    src/machine.cpp
    src/nvidia_profile.cpp
    src/settings.cpp
    src/hotkeys.cpp
    src/driver.cpp
)
add_library(native_x_renderer::native_x_renderer ALIAS native_x_renderer)
# The commit, on the one file that names it (Describe), so that a new commit rebuilds only that file.
if(NATIVE_X_RENDERER_REVISION)
  set_property(SOURCE src/native_x_renderer.cpp APPEND PROPERTY COMPILE_DEFINITIONS
      "NATIVE_X_RENDERER_REVISION=\"${NATIVE_X_RENDERER_REVISION}\"")
endif()

target_include_directories(native_x_renderer PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
# The SDK's precompiled SPIR-V shaders (texture loading), included by guest_textures.cpp.
target_include_directories(native_x_renderer PRIVATE "${REXSDK_DIR}/src/gpu/xenos/shaders")
# The SDK's ImGui headers (overlay.cpp draws its dialogs, D75): rexruntime does not pass them on when the SDK is
# built from source; the symbols come from its DLL.
target_include_directories(native_x_renderer PRIVATE "${REXSDK_DIR}/thirdparty/imgui")
# stb_image's raw deflate decoder, private to src/pipeline_list.cpp: the Neversoft engines' CHNK files (D129); and its
# PNG and JPEG decoders, private to src/texture_images.cpp (D176).
target_include_directories(native_x_renderer PRIVATE "${REXSDK_DIR}/thirdparty/stb")
# SMAA (thirdparty/smaa, MIT): its lookup textures are headers, and its shader source is compiled at startup
# (src/aa.cpp), so it is embedded as a string, regenerated when the file changes.
set(_nxr_smaa_hlsl "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/smaa/SMAA.hlsl")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_nxr_smaa_hlsl}")
file(READ "${_nxr_smaa_hlsl}" _nxr_smaa_source)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated/smaa_source.h"
     "// Generated by native_x_renderer/CMakeLists.txt from thirdparty/smaa/SMAA.hlsl.\n#pragma once\n"
     "constexpr const char kSmaaSource[] = R\"SMAA(${_nxr_smaa_source})SMAA\";\n")
# The spatial upscalers and sharpening of presenting (src/scaling.cpp, D115): AMD FSR 1 and CAS (thirdparty/fsr1,
# thirdparty/cas) and NVIDIA Image Scaling (thirdparty/nis), all MIT. Their shader headers are compiled at startup
# too, embedded the same way; NIS_Config.h is included as C++.
set(_nxr_scaling_header
    "// Generated by native_x_renderer/CMakeLists.txt from thirdparty/fsr1, cas and nis.\n#pragma once\n")
foreach(_nxr_entry "kFfxASource=fsr1/ffx_a.h" "kFsr1Source=fsr1/ffx_fsr1.h" "kCasSource=cas/ffx_cas.h"
                   "kNisScalerSource=nis/NIS_Scaler.h")
  string(REPLACE "=" ";" _nxr_pair "${_nxr_entry}")
  list(GET _nxr_pair 0 _nxr_name)
  list(GET _nxr_pair 1 _nxr_path)
  set(_nxr_file "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/${_nxr_path}")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_nxr_file}")
  file(READ "${_nxr_file}" _nxr_content)
  string(APPEND _nxr_scaling_header "constexpr const char ${_nxr_name}[] = R\"NXR(${_nxr_content})NXR\";\n")
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated/scaling_sources.h" "${_nxr_scaling_header}")
target_include_directories(native_x_renderer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/smaa"
                                                "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/nis"
                                                "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(native_x_renderer PUBLIC cxx_std_23)
# Settings, logging, the UI, the PPC context the hooks receive, and the Xenos driver base.
target_link_libraries(native_x_renderer PUBLIC rex::sdk native_x_renderer_sdk)
target_link_libraries(native_x_renderer PRIVATE
    native_x_renderer_sdk
    Diligent-GraphicsEngineVk-static
    Diligent-GraphicsEngineVkInterface
    Diligent-GraphicsEngineInterface
    Diligent-GraphicsAccessories
    Diligent-PlatformInterface
    Diligent-Common
    xxHash::xxhash
)
# Linux: the window's size and display from SDL (src/device.cpp), the SDK's SDL window.
if(NOT WIN32)
  target_link_libraries(native_x_renderer PRIVATE SDL3::SDL3)
endif()
# The SuperResolution interfaces are included even without DLSS (src/upscaler.cpp).
target_include_directories(native_x_renderer PRIVATE
    "${NATIVE_X_RENDERER_DILIGENT_DIR}/Graphics/SuperResolution/interface")
if(TARGET Diligent-SuperResolution-static AND DILIGENT_DLSS_SUPPORTED)
  target_link_libraries(native_x_renderer PRIVATE Diligent-SuperResolution-static)
  target_compile_definitions(native_x_renderer PRIVATE NATIVE_X_RENDERER_DLSS=1)
endif()
# NVIDIA's DLSS runtime 310.9.16 (D157), from NVIDIA's own DLSS SDK repository (tag v310.9.16), fetched when configuring
# and checked by its hash (Authenticode-signed by NVIDIA Corporation), then copied next to the game's executable
# (native_x_renderer_copy_runtime) in place of DLSS-Headers' 310.5.3, on which the DLSS model setting's CNN preset F
# was never run (D156: 310.9.1 and 310.9.16 take it). The NGX headers and the static NGX library stay
# DLSS-Headers' (310.5.3, NGX API 0x15): the 310.9 runtime asks for at least 0x13 ("NGX CORE API version : 0x15,
# Snippet requires at least : 0x13" in NGX's log). When the download fails or its hash differs, DLSS-Headers' runtime
# is copied instead, with a warning. The hash is checked with file(SHA256), not file(DOWNLOAD)'s EXPECTED_HASH: a
# failed download or a wrong hash under EXPECTED_HASH is a CMake error even with STATUS given ("file DOWNLOAD cannot
# compute hash on failed download status", "HASH mismatch"), and the configure ends incomplete instead of falling back.
if(DILIGENT_DLSS_SUPPORTED)
  # The version in the folder's name: a new tag and hash download into a folder of their own, not over a build's
  # cached copy (which is not hashed again once there).
  set(_nxr_dlss_dll "${CMAKE_BINARY_DIR}/_deps/dlss-runtime-310.9.16/nvngx_dlss.dll")
  if(NOT EXISTS "${_nxr_dlss_dll}")
    file(DOWNLOAD
         "https://raw.githubusercontent.com/NVIDIA/DLSS/v310.9.16/lib/Windows_x86_64/rel/nvngx_dlss.dll"
         "${_nxr_dlss_dll}.part" STATUS _nxr_dlss_status)
    list(GET _nxr_dlss_status 0 _nxr_dlss_code)
    set(_nxr_dlss_hash "none")
    if(_nxr_dlss_code EQUAL 0)
      file(SHA256 "${_nxr_dlss_dll}.part" _nxr_dlss_hash)
      string(TOUPPER "${_nxr_dlss_hash}" _nxr_dlss_hash)
    endif()
    if(_nxr_dlss_hash STREQUAL "D00B5B0AB29C3CA101B70C3A5ECB3A01B7EF33766A3383A28A18623083E6123E")
      file(RENAME "${_nxr_dlss_dll}.part" "${_nxr_dlss_dll}")
    else()
      file(REMOVE "${_nxr_dlss_dll}.part")
      message(WARNING "NativeXRenderer: NVIDIA DLSS 310.9.16 could not be downloaded, or is not the pinned file "
                      "(${_nxr_dlss_status}, SHA-256 ${_nxr_dlss_hash}): DLSS-Headers' runtime (310.5.3) instead")
    endif()
  endif()
endif()
if(DILIGENT_DLSS_SUPPORTED AND EXISTS "${_nxr_dlss_dll}")
  set(NATIVE_X_RENDERER_DLSS_DLL "${_nxr_dlss_dll}" CACHE INTERNAL "NVIDIA's DLSS runtime (310.9.16, D157)")
else()
  unset(NATIVE_X_RENDERER_DLSS_DLL CACHE)
endif()
# AMD FidelityFX Super Resolution 3.1 (src/fsr.cpp, D116): the FidelityFX API's headers (thirdparty/ffx_api, MIT) and
# AMD's signed amd_fidelityfx_vk.dll from the FidelityFX SDK 1.1.4 (MIT), fetched when configuring and checked by its
# hash (file(SHA256), as the DLSS runtime's above), then copied next to the game's executable
# (native_x_renderer_copy_runtime); loaded at run time. Without it (no network, another hash), a warning and no FSR 3.1.
target_include_directories(native_x_renderer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/ffx_api")
set(_nxr_ffx_dll "${CMAKE_BINARY_DIR}/_deps/fidelityfx/amd_fidelityfx_vk.dll")
if(WIN32 AND NOT EXISTS "${_nxr_ffx_dll}")
  file(DOWNLOAD
       "https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/v1.1.4/PrebuiltSignedDLL/amd_fidelityfx_vk.dll"
       "${_nxr_ffx_dll}.part" STATUS _nxr_ffx_status)
  list(GET _nxr_ffx_status 0 _nxr_ffx_code)
  set(_nxr_ffx_hash "none")
  if(_nxr_ffx_code EQUAL 0)
    file(SHA256 "${_nxr_ffx_dll}.part" _nxr_ffx_hash)
    string(TOUPPER "${_nxr_ffx_hash}" _nxr_ffx_hash)
  endif()
  if(_nxr_ffx_hash STREQUAL "A1624CC4238FEF046F30C4D80CE3F47BE63FC5F5373F49E3EE9EDB9960F54C78")
    file(RENAME "${_nxr_ffx_dll}.part" "${_nxr_ffx_dll}")
  else()
    file(REMOVE "${_nxr_ffx_dll}.part")
    message(WARNING "NativeXRenderer: AMD FidelityFX could not be downloaded, or is not the pinned file "
                    "(${_nxr_ffx_status}, SHA-256 ${_nxr_ffx_hash}): no FSR 3.1")
  endif()
endif()
if(EXISTS "${_nxr_ffx_dll}")
  target_compile_definitions(native_x_renderer PRIVATE NATIVE_X_RENDERER_FSR=1)
  set(NATIVE_X_RENDERER_FFX_DLL "${_nxr_ffx_dll}" CACHE INTERNAL "AMD FidelityFX's Vulkan library (FSR 3.1)")
else()
  unset(NATIVE_X_RENDERER_FFX_DLL CACHE)
endif()
rexglue_apply_target_settings(native_x_renderer)

# Copies what NativeXRenderer needs at run time next to a game's executable: NVIDIA's DLSS runtime
# (nvngx_dlss.dll), which NGX loads from the application's folder, and AMD's FidelityFX library
# (amd_fidelityfx_vk.dll, FSR 3.1), which fsr.cpp loads from there. The DLSS runtime is NVIDIA's 310.9.16 (D157);
# DLSS-Headers' copy_dlss_dlls only when it could not be downloaded, so that the two never write the same file.
function(native_x_renderer_copy_runtime target)
  if(NATIVE_X_RENDERER_DLSS_DLL)
    add_custom_command(TARGET ${target} POST_BUILD
                       COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NATIVE_X_RENDERER_DLSS_DLL}"
                               "$<TARGET_FILE_DIR:${target}>/nvngx_dlss.dll"
                       COMMENT "Copying nvngx_dlss.dll (DLSS 310.9.16) for ${target}")
  elseif(COMMAND copy_dlss_dlls)
    copy_dlss_dlls(${target})
  endif()
  if(NATIVE_X_RENDERER_FFX_DLL)
    add_custom_command(TARGET ${target} POST_BUILD
                       COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NATIVE_X_RENDERER_FFX_DLL}"
                               "$<TARGET_FILE_DIR:${target}>"
                       COMMENT "Copying amd_fidelityfx_vk.dll for ${target}")
  endif()
endfunction()

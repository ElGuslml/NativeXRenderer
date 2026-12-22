# Credits and licenses

## Projects this design builds on

- **[Hell's Gate](https://github.com/florinp93/hells-gate-recomp)** by florinp93: a PC port of Dante's
  Inferno on the ReXGlue SDK. Its native renderer replaces the game's Direct3D layer with an
  implementation on DiligentCore (Vulkan), while keeping the SDK's Xenos path as a fallback. NativeXRenderer
  follows the same architecture. Hell's Gate's design documents (`docs/NATIVE_RENDERER_DESIGN.md` and
  `docs/NATIVE_D3D_MAP.md`, read on 2026-10-13 at commit `f43bb48`) were the source of these ideas:
  - hooking the XDK D3D entry points and running the original body;
  - rebuilding draw state from the device's register shadow at draw time;
  - keeping the command processor as a sync engine;
  - render targets keyed by the guest surface, and resolves as host textures registered at the
    destination address;
  - the milestone method: a map of the D3D layer, then an observer at 100 %, then rendering;
  - the observer's rules for shader literal constants (they persist in the GPU) and for inline draws, and
    reading the vertex shader variant from the flush's `IM_LOAD`; NativeXRenderer found the same rules in
    POTCAWE, and reads them from the draw call's packets (decision D12);
  - write-pointer attribution: matching the GPU's draw packets to the D3D calls that wrote them;
  - the DiligentCore integration problems and their fixes;
  - the layout facts about Dante's Inferno's D3D library quoted in
    [`xdk-d3d-reference.md`](xdk-d3d-reference.md).

  The repository has no license, so **no code was taken from it**. Thank you.
- **[Unleashed Recompiled](https://github.com/hedge-dev/UnleashedRecomp)** by hedge-dev: the first
  recompiled Xbox 360 game to replace the D3D layer with a native renderer. Hell's Gate's design names it
  as its model.
- **[ReXGlue SDK](https://github.com/rexglue/rexglue-sdk)** by Tom Clay and contributors: the recompiler
  and runtime this project runs on, including the Xenos shader translator and the texture loaders
  NativeXRenderer reuses. Its license covers portions derived from Xenia.
- **[Xenia](https://github.com/xenia-project/xenia)**: the Xbox 360 emulator whose GPU code (shader
  translation, texture formats, the knowledge of Xenos) is the base of the SDK's.
- **[XenonRecomp](https://github.com/hedge-dev/XenonRecomp)** by hedge-dev: the static recompilation
  approach that ReXGlue's code generator is based on.
- **[King Kong Recompiled](https://github.com/TekRantGaming/king-kong-recompiled)** by TekRantGaming and
  contributors (MIT): a native renderer of the same design for Peter Jackson's King Kong, read on 2026-11-03
  (`GHMetalRecomp/local_docs/26`). Its fallback for the loader's KHR functions (D116) and its camera vote and
  perspective test (`src/camera_vote.cpp`, D118, adapted: its notice in
  `thirdparty/king-kong-recompiled/LICENSE`).

## Libraries

| Library | License | Used for |
|---|---|---|
| [DiligentCore](https://github.com/DiligentGraphics/DiligentCore) | Apache 2.0 | Host graphics API layer (Vulkan). To be added in Phase 2, together with its notice in `THIRD_PARTY_NOTICES.md`. |
| ReXGlue SDK and its third-party libraries | see `thirdparty/rexglue-sdk/LICENSE` and the project's `THIRD_PARTY_NOTICES.md` | Runtime, shader translator, texture code, Vulkan headers and loader, glslang, SPIR-V tools; the FXAA shader NativeXRenderer ports (from the SDK's Vulkan presenter) |
| NVIDIA DLSS SDK (NGX), from [DiligentGraphics/DLSS-Headers](https://github.com/DiligentGraphics/DLSS-Headers) | NVIDIA RTX SDKs license (in that repository's `LICENSE.txt`) | DLSS (D46): the NGX headers and loader (310.5.3); fetched when configuring, not committed |
| [NVIDIA DLSS](https://github.com/NVIDIA/DLSS) 310.9.16, NVIDIA's DLSS SDK repository | NVIDIA RTX SDKs license (that repository's `LICENSE.txt`) | DLSS (D157): the runtime `nvngx_dlss.dll` (tag `v310.9.16`, `lib/Windows_x86_64/rel/`), fetched when configuring, checked by its SHA-256 and copied next to the game's executable; not committed |
| [SMAA](https://github.com/iryoku/smaa) by Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego Gutierrez | MIT (`native_x_renderer/thirdparty/smaa/LICENSE.txt`) | Antialiasing (D41): `SMAA.hlsl` and its lookup textures, unchanged |
| [AMD FidelityFX Super Resolution 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR) and [CAS](https://github.com/GPUOpen-Effects/FidelityFX-CAS), Advanced Micro Devices | MIT (`native_x_renderer/thirdparty/fsr1/LICENSE.txt`, `thirdparty/cas/LICENSE.txt`) | Scaling into the window and sharpening (D115): `ffx_a.h`, `ffx_fsr1.h`, `ffx_cas.h`, unchanged |
| [AMD FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) 1.1.4, Advanced Micro Devices | MIT (`native_x_renderer/thirdparty/ffx_api/LICENSE.txt`) | FSR 3.1 (D116) and frame generation (D123): the FidelityFX API's headers, unchanged, and AMD's signed `amd_fidelityfx_vk.dll`, fetched when configuring and copied next to the game's executable |
| [NVIDIA Image Scaling](https://github.com/NVIDIAGameWorks/NVIDIAImageScaling) 1.0.3, NVIDIA | MIT (`native_x_renderer/thirdparty/nis/LICENSE.txt`) | Scaling into the window and sharpening (D115): `NIS_Scaler.h`, `NIS_Config.h`, unchanged |
| [XeGTAO](https://github.com/GameTechDev/XeGTAO) 1.30, Intel Corporation (Filip Strugar, Steve Mccalla), after GTAO (Jimenez et al. 2016) | MIT (`native_x_renderer/thirdparty/xegtao/LICENSE`) | Ambient occlusion (D178): `XeGTAO.hlsli` and `vaGTAO.hlsl`'s compute passes ported to GLSL in `src/ao.cpp` |

## NativeXRenderer

Written by Gustavo Garcia ([@ElGuslml](https://github.com/ElGuslml)) with Claude (Anthropic). License: GPL 3.0
([`LICENSE`](../LICENSE), [additional terms](../ADDITIONAL-TERMS.md)).

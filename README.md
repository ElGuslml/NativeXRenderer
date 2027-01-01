# NativeXRenderer

<p align="center">
  <a href="https://github.com/ElGuslml/NativeXRenderer/tags"><img alt="Version" src="https://img.shields.io/github/v/tag/ElGuslml/NativeXRenderer?sort=semver&label=version&style=for-the-badge"></a>
  <a href="LICENSE"><img alt="License: GPL 3.0" src="https://img.shields.io/badge/license-GPL--3.0-blue?style=for-the-badge"></a>
  <a href="https://discord.gg/XQtM5TmNs8"><img alt="Discord: join the server" src="https://img.shields.io/badge/Discord-Join%20the%20server-5865F2?style=for-the-badge&logo=discord&logoColor=white"></a>
  <a href="https://ko-fi.com/elguslml"><img alt="Ko-fi: support me" src="https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=kofi&logoColor=white"></a>
</p>

<p align="center">
  <a href="https://github.com/ElGuslml/ElGusRecomps"><img alt="My other work: ElGus Recomps" src="https://img.shields.io/badge/My%20other%20work-ElGus%20Recomps-2f6b45?style=for-the-badge&logo=github"></a>
</p>

**A native Vulkan renderer for Xbox 360 games statically recompiled with the [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk).**

Every Xbox 360 game links Microsoft's XDK Direct3D library into its executable. NativeXRenderer hooks that library's
entry points (draws, clears, resolves, Present) and draws each call directly on the host GPU through
[DiligentCore](https://github.com/DiligentGraphics/DiligentCore) (Vulkan). The ReXGlue SDK's own renderer emulates the
console's GPU (Xenos) instead: its command stream, its 10 MB of EDRAM, its resolves and its tiling.

The game's code stays unchanged. NativeXRenderer is a graphics driver the game selects (`gpu.driver = native`), and the
SDK's Xenos emulation remains available as the other choice.

> [!NOTE]
> This README describes **NativeXRenderer 0.12**, the `main` branch, for the ReXGlue SDK 0.13. Projects on the SDK's
> older `recomp` branch use the [`0.11.x`](https://github.com/ElGuslml/NativeXRenderer/tree/0.11.x) branch and its README.

## Features

- **Any resolution and aspect ratio.** Nothing is tied to the console's 720p or its EDRAM layout. That includes
  ultrawide, a render scale that is not a whole multiple, and the post-processing's reduced copies kept at 1x where a
  game needs it.
- **Antialiasing and upscaling:**
  - SMAA and FXAA;
  - NVIDIA DLAA;
  - AMD FSR 1 and NVIDIA Image Scaling for a lower internal resolution, with sharpening (AMD CAS, RCAS, NIS).
- **Experimental (not finished):**
  - DLSS and FSR 3.1 upscaling modes;
  - AMD FSR 3.1 frame generation.
- **Ambient occlusion.** Its own, based on XeGTAO, on the game's main 3D view.
- **No shader compilation stutter.** A persistent pipeline cache, and a pipeline list shipped beside the game and
  compiled before it starts. Graphics pipeline libraries are used where the driver supports them.
- **Faithful output.** The game's own textures, occlusion queries (answered per use, as the console does), display
  gamma, and resolves the game's CPU reads back.
- **Texture replacements.**
- **Presentation control.** V-Sync modes for a window and for fullscreen, NVIDIA's Vulkan present method for the
  game's executable, and the SDK's overlays (dialogs, achievements) drawn over the frame.
- **Diagnostics.** A lost Vulkan device logs the driver's fault report (`VK_EXT_device_fault`). The startup log names
  the version, the commit and the machine.
- **Bring-up tools.** A call trace and a draw-state observer for mapping a new game ([below](#bring-up-tools)).

Measured against the SDK's Xenos path in the first game, *Pirates of the Caribbean: At World's End*, at the same
resolution on an RTX 4070 Ti: **38-56 % less GPU time**. The scene is drawn once instead of once per EDRAM tile; a
resolve is a reference to a texture, not a copy through guest memory; and no copies keep emulated EDRAM in sync. How the
numbers were measured: [`docs/plan.md`](docs/plan.md#baseline-to-beat) and
[`docs/architecture.md`](docs/architecture.md#expected-gains).

## How it works

```
 game code (recompiled PPC)
   │ calls
   ▼
 XDK D3D entry point (sub_XXXXXXXX) ─── hooked (NATIVE_X_RENDERER_HOOK)
   │                                   │
   │ the original body still runs      │ after it returns
   ▼                                   ▼
 PM4 packets into the ring           NativeXRenderer reads the D3D device's state
   │                                 (registers, constants, fetch constants,
   ▼                                  shaders, surfaces) and records a host draw
 NativeXRenderer's graphics driver        │
 (gpu.driver = native): the packets       ▼
 run for synchronization only:       DiligentCore (Vulkan): pipelines from the SDK's
 fences, interrupts, queries         SPIR-V translator, host textures and render
                                     targets, its own swap chain
```

The game writes its command buffer exactly as on the console, and the work that only exists for synchronization still
runs: fences, vertical blank and swap callbacks, the D3D library's waits. Only the drawing moves to the host.
[`docs/architecture.md`](docs/architecture.md) has the design.

What belongs where:

| Layer | Where it lives | Changes with |
|---|---|---|
| **Core**: the device, pipelines, shaders, buffers, textures, render targets, resolves, present | this repository | nothing game-specific; shared by every game |
| **XDK profile**: the D3D entry points' addresses (`NATIVE_X_RENDERER_HOOK`), the layout of the D3D device and of its resource objects (`DeviceLayout`, `ObjectLayout`) | the game's repository | the executable, and the XDK version |
| **Game integration**: engine-specific behavior (tiling, surface aliasing, the 3D view's start and end, videos) | the game's repository | the game or its engine |

This repository contains no game-specific code or addresses.

## Requirements

**To run:** Windows (x64) and a GPU with a Vulkan driver. DLAA and DLSS need an NVIDIA RTX GPU.

**To build:**
- the ReXGlue SDK 0.13 as ElGuslml/rexglue-sdk's [`main`](https://github.com/ElGuslml/rexglue-sdk) has it: upstream's
  0.13 with the changes that reach into the SDK's private GPU code (`RequestRanges` without the lock,
  `SkipNextIndexRequest`, the translator's dynamic resolution scale, the texture cache's resolve hook, the executed
  packet's address);
- the SDK's toolchain: LLVM/Clang, Ninja and CMake;
- a Windows SDK of 10.0.26100 or later, for DLSS;
- network access when configuring: NVIDIA's DLSS runtime and AMD's FidelityFX runtime are downloaded and checked
  against their hashes.

DiligentCore is a submodule. NativeXRenderer's patches to it ([`diligent_patches/`](diligent_patches/)) are applied by
this repository's CMake, and it reuses the SDK's Vulkan headers.

## Getting started

The complete checklist, with how to find a game's D3D entry points and verify them before anything is drawn, is
[`docs/integrating-a-game.md`](docs/integrating-a-game.md). In short:

**1. Add the repository at a tagged version.**

```sh
git submodule add https://github.com/ElGuslml/NativeXRenderer.git native_x_renderer
git -C native_x_renderer checkout v0.12.1
git submodule update --init --recursive
```

**2. Build it with the game.** In the game's CMake, after the SDK (`generated/rexglue.cmake`):

```cmake
add_subdirectory(native_x_renderer)
target_sources(my_game PRIVATE src/native_x_renderer_my_game.cpp)  # the hooks and the profile
target_link_libraries(my_game PRIVATE native_x_renderer)
native_x_renderer_copy_runtime(my_game)  # the DLLs the renderer needs, next to the executable
```

The hook definitions must be compiled into the executable, not into a static library: the generated functions are
weak, and a strong definition inside an archive is not guaranteed to be linked. `NATIVE_X_RENDERER_VERSION` holds the
version for the game's CMake.

**3. Describe the game.** One line per D3D entry point, and a profile with the D3D device's layout for the game's XDK
version:

```cpp
#include <native_x_renderer/hooks.h>

NATIVE_X_RENDERER_HOOK(8266C3D8, DrawIndexedVertices)
NATIVE_X_RENDERER_HOOK(82669C18, SetRenderTarget)
NATIVE_X_RENDERER_HOOK(82678D40, Resolve)
// ... the calls in include/native_x_renderer/calls.inc

const native_x_renderer::Profile& NativeXRendererProfile();  // DeviceLayout, ObjectLayout, the game's choices
```

If a game with the same XDK version is already mapped, its profile is the place to start.
[`docs/xdk-d3d-reference.md`](docs/xdk-d3d-reference.md) has what is known across XDK versions.

**4. Register it in the app** (`rex::app::TitleApp`):

```cpp
#include <native_x_renderer/native_x_renderer.h>

rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
  REX_TRY_VOID(rex::app::TitleApp::OnConfigure(settings));
  REX_TRY_VOID(native_x_renderer::RegisterSettings(settings));    // the native_x_renderer.* settings
  native_x_renderer::SetProfile(my_game::NativeXRendererProfile());  // must outlive the run
  return rex::Ok();
}

void OnRegisterModules(std::vector<rex::IModule*>& modules) override {
  rex::app::TitleApp::OnRegisterModules(modules);
  native_x_renderer::RegisterModules(modules);  // serves gpu.driver = native
}

rex::AppSysRequirements GetRequirements() const override {
  if (native_x_renderer::Requested()) {  // native_x_renderer.enabled
    static_cast<void>(REX_SETTINGS().SetText(rex::SettingLayer::kLock, "gpu.driver", "native"));
  }
  return rex::app::TitleApp::GetRequirements();
}
```

Log `native_x_renderer::Describe()` at startup. When a launcher's "compiling shaders" step or a pipeline list is asked
for, `ToolModeRequested()` and `RunToolMode()` run instead of the game.

If the renderer cannot start, the title does not launch and says why: there is no silent fallback to the Xenos path.
A launcher offers that choice to the player. *The Beatles: Rock Band*
([TBRBRecomp](https://github.com/ElGuslml/TBRBRecomp): `src/tbrb_app.h`, `src/native_x_renderer_tbrb.cpp`) is a
complete example.

## Configuration

Every option is a `native_x_renderer.*` setting of the ReXGlue SDK, read from the game's settings file or the command
line. The names from before SDK 0.13 (`native_x_renderer_*`) are still read as aliases. Each setting's description is in
[`src/settings.h`](src/settings.h), and which ones are public in [`docs/public-interface.md`](docs/public-interface.md).
The ones players change most:

| Setting | Default | What it does |
|---|---|---|
| `enabled` | `false` | Draw with NativeXRenderer (`gpu.driver = native`) |
| `antialiasing` | `smaa` | `smaa`, `fxaa`, `dlaa`, `off`; experimental `dlss_*` and `fsr_*` modes |
| `resolution_scale` | `0` | Host pixels per game pixel. `0` is the largest scale at which the game's image fits the window or monitor; below 1 is a lower internal resolution |
| `scaling`, `sharpness` | `bilinear`, `-1` | Upscaling filter (`bilinear`, `fsr`, `nis`) and its sharpening |
| `ao` | `off` | Ambient occlusion: `low`, `medium`, `high`, `ultra` |
| `frame_generation` | `false` | AMD FSR 3.1 frame generation (experimental) |
| `present_mode` | empty (MAILBOX) | `vsync`, `mailbox` or `immediate` |
| `window_present_mode` | `vsync` | With V-Sync, the mode in a window that does not cover its display (`mailbox` avoids the compositor's stalls) |
| `nvidia_present_method` | empty | NVIDIA's Vulkan present method for the game's executable: `native`, `dxgi`, `auto` |
| `texture_replacements` | empty | A folder of images that replace the game's textures, named by their hash |
| `texture_memory_mb` | `0` | The video memory those images may take, in MB; 0 is a share of the GPU's |
| `texture_reload` | `false` | Read again the images that change while the game runs |

## Bring-up tools

Two features of the library, off by default and free when off, take a new game from "mapped" to "verified" before
anything is drawn:

| Feature | Setting | Hotkey | Does |
|---|---|---|---|
| Trace | `native_x_renderer.trace` | F9 dumps a frame | Counts the game's D3D calls per frame; dumps a frame call by call, with arguments and draw state |
| Observer | `native_x_renderer.verify` | F10 verifies a frame | Rebuilds every draw's GPU state from the D3D device and compares it with the packets the command processor executed |

The scripts for indexing the generated code and finding the D3D library's functions are in [`tools/`](tools/README.md).

## Versioning

NativeXRenderer is released as tagged versions `vMAJOR.MINOR.PATCH`. [`CHANGELOG.md`](CHANGELOG.md) lists each release
and what a game must change for it.

- **`MINOR` goes up when the interface a game uses changes.** That interface is the headers in
  [`include/native_x_renderer/`](include/native_x_renderer/) and the public `native_x_renderer.*` settings:
  [`docs/public-interface.md`](docs/public-interface.md) says what is public and what is internal.
- **`PATCH` goes up for a release a game takes as it is.**
- **`MAJOR` stays 0** until that interface is declared stable.

Pin a tag. When you report a problem, quote the startup line, for example `NativeXRenderer 0.12.1 (v0.12.1)`.

## Projects using NativeXRenderer

| Project | Game |
|---|---|
| [TBRBRecomp](https://github.com/ElGuslml/TBRBRecomp) | The Beatles: Rock Band |
| [RB2Recomp](https://github.com/ElGuslml/RB2Recomp) | Rock Band 2 |
| [GHWoRRecomp](https://github.com/ElGuslml/GHWoRRecomp) | Guitar Hero: Warriors of Rock |
| [GH5Recomp](https://github.com/ElGuslml/GH5Recomp) | Guitar Hero 5 |
| [GHMetalRecomp](https://github.com/ElGuslml/GHMetalRecomp) | Guitar Hero: Metallica |
| [GHVanHRecomp](https://github.com/ElGuslml/GHVanHRecomp) | Guitar Hero: Van Halen |
| [GHSmashHRecomp](https://github.com/ElGuslml/GHSmashHRecomp) | Guitar Hero: Smash Hits |
| [GHAeroRecomp](https://github.com/ElGuslml/GHAeroRecomp) | Guitar Hero: Aerosmith |
| [KameoRecomp](https://github.com/ElGuslml/KameoRecomp) | Kameo: Elements of Power |
| [PiratesAtWorldsEndRecomp](https://github.com/ElGuslml/PiratesAtWorldsEndRecomp) | Pirates of the Caribbean: At World's End |
| [Brick Band](https://github.com/ArtixXery/brickband) | LEGO Rock Band |

Using it in your project? Open a pull request to add it.

## Documentation

| Document | Contents |
|---|---|
| [`CHANGELOG.md`](CHANGELOG.md) | The releases, and what a game changes for each |
| [`docs/public-interface.md`](docs/public-interface.md) | What a game may depend on: the headers, the profile, the public settings |
| [`CONTRIBUTING.md`](CONTRIBUTING.md) | How to report a problem and send a change |
| [`docs/integrating-a-game.md`](docs/integrating-a-game.md) | The checklist for adding NativeXRenderer to a game |
| [`docs/xdk-d3d-reference.md`](docs/xdk-d3d-reference.md) | The XDK Direct3D library across versions, and how to find its entry points in a new executable |
| [`docs/architecture.md`](docs/architecture.md) | The design: data flow, components, threads, the resolution model |
| [`docs/performance.md`](docs/performance.md) | Where the CPU and GPU time goes, and what is left to gain |
| [`docs/decisions.md`](docs/decisions.md) | The decision log (`Dn`): what was decided, when and why |
| [`docs/plan.md`](docs/plan.md) | The work plan and its phases |
| [`tools/README.md`](tools/README.md) | The analysis scripts for bringing up a game |

Some documents refer to paths in the games' repositories (`src/`, `launcher/`, `docs/native-x-renderer-<game>.md`).
Those are the games' own.

## Contributing

Bug reports, integration questions and pull requests are welcome: [`CONTRIBUTING.md`](CONTRIBUTING.md) says what a
report needs and what a change must keep true. In short:
- Pull requests target `main`.
- No game-specific code or addresses in this repository.
- New behavior is off by default.
- Decisions are written as `D-next` entries in [`docs/decisions.md`](docs/decisions.md).
- If you keep a copy with your own changes, number your decisions apart from this log, and send back what is not
  specific to your game.

## Support

If NativeXRenderer helps your project, you can support the work on [Ko-fi](https://ko-fi.com/elguslml) ☕.

My other work, the Xbox 360 games I have recompiled for PC, is at [ElGus Recomps](https://github.com/ElGuslml/ElGusRecomps).

## Credits

NativeXRenderer is written by Gustavo Garcia ([@ElGuslml](https://github.com/ElGuslml)).

The idea of replacing the D3D layer of a recompiled Xbox 360 game comes from
[Unleashed Recompiled](https://github.com/hedge-dev/UnleashedRecomp). Doing it on top of ReXGlue with DiligentCore
comes from [Hell's Gate](https://github.com/florinp93/hells-gate-recomp) (Dante's Inferno), whose design documents
shaped this one. No code was taken from either project. Full credits are in [`docs/credits.md`](docs/credits.md).

## License

NativeXRenderer's own code is under the GNU General Public License version 3 only ([`LICENSE`](LICENSE)), copyright
Gustavo Garcia ([@ElGuslml](https://github.com/ElGuslml)) and contributors, with
[two additional terms](ADDITIONAL-TERMS.md). A game you share that includes it has to be open source under GPL 3.0.
Versions published before this change were released under the [MIT license](licenses/MIT-before-gpl.txt). DiligentCore, NVIDIA DLSS, SMAA, AMD FSR 1,
CAS and FidelityFX (FSR 3.1), NVIDIA Image Scaling, XeGTAO and the parts of the ReXGlue SDK it compiles keep their own
licenses: see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

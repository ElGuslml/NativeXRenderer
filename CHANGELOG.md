# Changelog

NativeXRenderer's releases, newest first.

A version is `MAJOR.MINOR.PATCH` ([`include/native_x_renderer/version.h`](include/native_x_renderer/version.h)):

- **`MAJOR.MINOR` is the interface a game uses.** That interface is the headers in
  [`include/native_x_renderer/`](include/native_x_renderer/) (the hooks, the calls, the profile, the setup calls) and the
  `native_x_renderer.*` settings. `MINOR` goes up whenever that interface changes. `MAJOR` stays 0 until the interface is
  declared stable.
- **`PATCH` goes up for a release that a game takes without changing its side.**

Each release is a git tag `vX.Y.Z`. The game's log names the version and the commit at the start, for example
`NativeXRenderer 0.12.0 (v0.12.0-3-g1a2b3c4)`. When you report a problem, quote that line. The decision numbers (`Dn`,
[`docs/decisions.md`](docs/decisions.md)) are this repository's own: a copy of it inside another project may give the
same numbers to other decisions.

## Lines

| Line | Branch | The ReXGlue SDK it builds with |
|---|---|---|
| 0.12 | `main` | v0.13.1 with ElGuslml/rexglue-sdk's [`feat/sdk-0.13`](https://github.com/ElGuslml/rexglue-sdk/tree/feat/sdk-0.13) changes (D195) |
| 0.11 | `0.11.x` | ElGuslml/rexglue-sdk's [`recomp`](https://github.com/ElGuslml/rexglue-sdk/tree/recomp) branch: upstream's nightly of 2026-10-02 with the shared fixes and changes 26-33 (D89) |

New work goes to `main`. A fix also goes to `0.11.x`, as a `PATCH` release there, while games that need it are still on
that line.

## 0.11.0 (2026-12-08)

The first tagged release, on the `0.11.x` branch: decisions D1 to D194. It builds with ElGuslml/rexglue-sdk's `recomp`
branch. The games call `Initialize(profile, graphics, window, cache_root)`, and the Xenos path stays as the fallback if
the renderer cannot start.

What it does:

- **Drawing.** It draws the game's XDK Direct3D calls on DiligentCore (Vulkan), at any resolution and aspect ratio, with:
  - the game's textures, occlusion queries and display gamma;
  - a persistent pipeline cache, and a pipeline list compiled before the game starts (D129).
- **Image quality.** SMAA, FXAA, NVIDIA DLAA and DLSS, AMD FSR 3.1, AMD FSR 1 and NVIDIA Image Scaling.
- **Ambient occlusion.** Its own, XeGTAO.
- **Tools.** The trace and the observer, for mapping a new game's D3D layer.
- **The last decisions before the tag:**
  - the pipeline list's shader scan looks at every byte (D189);
  - a lost Vulkan device logs the driver's fault (D190);
  - no ambient occlusion on a view whose depth only blended draws wrote (D191);
  - occlusion queries answered per use, with each query's end submitting the frame's commands so far (D192, D193);
  - a query's count is not rounded to 0 at the game's resolution (D194).

The interface's versions before the tags (`kVersionMinor`; no releases were made of them):

| Version | Date | What changed for the game |
|---|---|---|
| 0.11 | 2026-11-21 | The log measures the PC it runs on (D181) |
| 0.10 | 2026-11-11 | The view's jitter for the draws after the upscale point that test its depth (D161) |
| 0.9 | 2026-11-10 | A view over two frames: DLSS and FSR 3.1 run once a pair (D159) |
| 0.8 | 2026-11-10 | DLSS's model, and the history reset at camera cuts (D156-D158) |
| 0.7 | 2026-11-08 | The pipeline list beside the game, and its tool modes (D129) |
| 0.6 | 2026-10-16 | Depth resolves, and the scene resolve named by two return addresses (D64, D65) |
| 0.5 | 2026-10-15 | The profile describes what changes between XDK versions (D59, GRAW) |
| 0.4 | 2026-10-14 | The launcher's renderer row |
| 0.3 | 2026-10-13 | The sync-only command processor and the swap chain (Phase 2) |
| 0.2 | 2026-10-13 | The trace, the observer and the hooks (Phase 1) |
| 0.1 | 2026-10-13 | The project (Phase 0) |

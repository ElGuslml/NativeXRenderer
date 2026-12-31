# NativeXRenderer — decision log

One entry per decision: date, what was decided, why, and what would make us revisit it. Add entries at the
end, and do not rewrite old ones. If a decision changes, add a new entry that supersedes the old one.

The project was called **XenosNative** until D58. Entries D1–D57 keep that name: read `XenosNative` as
NativeXRenderer, and `xenos_native` (folders, cvars, namespace) as `native_x_renderer`.

---

## D1 — Replace the D3D layer, not the GPU (2026-10-13)

**Decision:** XenosNative hooks the game's XDK Direct3D library and draws on the host. It does not change
the SDK's Xenos emulation.

**Why:** the remaining GPU cost of POTCAWE on the Xenos path is largely emulation:
- EDRAM ownership transfers;
- resolves through the EDRAM buffer and guest memory;
- texture reloads of resolve results;
- the scene drawn twice because of predicated tiling.

SDK patches 0017–0019 showed how far optimizing the emulator goes: 0019 (lazy resolves) measured no gain.
A renderer that sees D3D calls has none of these costs.

**Revisit if:** Phase 1 shows that the engine bypasses the D3D library for a large part of its rendering.

## D2 — DiligentCore with its Vulkan backend (2026-10-13, Gustavo)

**Decision:** the host API layer is DiligentCore (Apache 2.0), Vulkan backend.

**Why:**
- Hell's Gate proved the combination with the same SDK version (v0.10.0) and the SDK's SPIR-V translator.
- Less of our own code for devices, swap chains, pipelines and resource binding than raw Vulkan.
- A D3D12 backend remains possible later.

**Cost accepted:** a large dependency, and its build integration (known issues, see the plan, Phase 2
step 1).

**Revisit if:** the integration costs more than writing the needed Vulkan code directly on the SDK's
Vulkan device.

## D3 — One repository, the library in its own folder (2026-10-13, Gustavo)

**Decision:** `POTCAWERecompVulkan` is a clone of POTCAWERecomp. XenosNative lives in `xenos_native/`, with
its own CMake target and documents, and with no game-specific code. Once a second game uses it, it is
extracted with `git subtree split --prefix=xenos_native` and used as a submodule.

**Why:** developing a library with one user in two repositories doubles every change. Keeping the folder
clean keeps the extraction a mechanical step.

## D4 — Reuse the SDK's translator and texture code (2026-10-13)

**Decision:** shaders are translated with the SDK's `SpirvShaderTranslator`, and textures are loaded with
the SDK's texture loaders. XenosNative does not write its own.

**Why:** they are proven on these games, through the SDK's Vulkan backend and through Hell's Gate.

**Revisit if:** the translator's `loop { switch }` control flow corrupts shaders on Vulkan (see the plan's
risks). The fix would then be an option in the translator, not a new translator.

## D5 — Keep the Xenos path as fallback and reference; sync-only command processor (2026-10-13)

**Decision:** the original D3D bodies keep running, and the SDK command processor keeps executing the ring
in a sync-only mode. A cvar selects the renderer at startup.

**Why:**
- Synchronization stays correct without reimplementing it: fences, swap and vblank callbacks, waits,
  queries.
- Every comparison has a reference.
- Users keep a working game while parity is incomplete.

**Revisit if:** frame pacing above 60 FPS needs the ring removed (as Hell's Gate found).

## D6 — Starting point: POTCAWERecomp `rt-to-texture` at `c6be8a3` (2026-10-13)

**Decision:** the clone starts from `rt-to-texture`, not `main`.

**Why:** SDK patch 0020 (occlusion queries, the sun flare) exists only there, and it is applied on top of
patch 0019. Patch 0019 (lazy resolves) is an option that is off and harmless.

## D7 — Hell's Gate as a design reference only (2026-10-13)

**Decision:** no code is copied from Hell's Gate. Its documents inform the design, and it is credited.

**Why:** its repository has no license (checked 2026-10-13 through the GitHub API: `license: null`), which
means all rights are reserved. Its documents are kept for personal reference in `local_docs/reference/`,
which is gitignored.

**Revisit if:** the author adds a license or gives permission. Then record which code was adopted, under
which terms.

## D8 — Name: XenosNative (2026-10-13, Gustavo)

**Decision:** folder `xenos_native/`, namespace `xenos_native`, CMake target `xenos_native`, cvars prefixed
`xenos_native`.

## D9 — The game files are copied (2026-10-13, Gustavo)

**Decision:** `assets/` holds a full copy of the game files (6.4 GB), so the project does not depend on
POTCAWERecomp's folder.

## D10 — XenosNative's SDK patches travel with the library (2026-10-13, proposed)

**Decision (to confirm with the first such patch):**
- SDK changes that only XenosNative needs go into `xenos_native/sdk_patches/` and are applied after the
  shared series. Examples: the sync-only command processor mode, the draw callback for the observer, and
  exports of translator and texture code if that route is chosen.
- `cmake/apply_sdk_patches.cmake` applies both folders.
- The shared `patches/` series stays identical to GRAWRecomp's and KameoRecomp's.

**Why:** when `xenos_native/` is extracted, its SDK requirements go with it. Games that do not use
XenosNative do not carry its patches.

**Note:** the observer and the trace mode are part of the library, not debug instrumentation. Every new
game goes through them, so project rule 2 (no debug instrumentation in the repository) does not apply to
them. They are off by default and cost nothing when off.

## D11 — D10 confirmed: the draw observer is XenosNative's first SDK patch (2026-10-13)

**Decision:**
- D10 holds. `xenos_native/sdk_patches/0001` adds `IGraphicsSystem::SetDrawObserver`: an optional
  callback the command processor calls for every draw packet it executes.
- `cmake/apply_sdk_patches.cmake` applies `xenos_native/sdk_patches/` after `patches/`, in one series: one
  stamp, and the same "start over" message if anything changed.
- The patch bumps `kGpuPluginAbiVersion` to 2, because the plugin interface gained a virtual function.

**Why:**
- The observer needs the command processor's register file at each draw, and the command processor lives
  in the GPU plugin DLL.
- A plain C callback with a plain-data structure crosses the DLL boundary safely.
- With no observer set, the patch costs one relaxed atomic load per type-3 packet.
- The shared series stays identical to GRAWRecomp's and KameoRecomp's.

**Revisit if:** the SDK gains its own draw hook upstream; then drop the patch.

## D12 — A draw's state: the device shadow, plus the packets the draw call itself wrote (2026-10-13)

**Decision:** XenosNative rebuilds a draw's GPU state from the device structure (register shadow,
constants, fetch constants, current objects) **and** from the packets the D3D call wrote. It reads those
packets right after the call returns, to get what the library writes only into the command buffer:
- the program control registers;
- the shader microcode actually loaded (`IM_LOAD`);
- the shaders' literal constants (`LOAD_ALU_CONSTANT`), kept in a small persistent model;
- `VGT_INDX_OFFSET`;
- fetch constants written outside the flush.

The rules are in [`xdk-d3d-reference.md`](xdk-d3d-reference.md#rebuilding-a-draws-gpu-state).

**Why:**
- The shadow alone matched 92 % of POTCAWE's draws in the observer. The shadow plus the call's own packets
  match 100 % in every verified scene.
- The alternative for the program registers and the literals was to reimplement the XDK's program flush
  from the shader objects. That is more code, more version-specific, and needs its own verification.
- Hell's Gate reached the same conclusion for the vertex shader variant: it reads the last `IM_LOAD`.
- The packet reader is small and follows only register writes, constant and shader loads, and indirect
  buffers. It is not a second command processor: no draws, predication, events or EDRAM.

**Revisit if:** a game writes the same state through a path the reader does not follow (for example an
engine constant buffer outside the call's range). The observer would show it as a mismatch.

## D13 — Bring-up features share one hook per entry point (2026-10-13)

**Decision:**
- The game declares each entry point once (`XENOS_NATIVE_HOOK(address, Call)`, in its own executable).
- The library dispatches every hooked call to its features (trace, observer, later the renderer) with
  whether it is nested in another hooked call, and ends the frame at Present.
- The list of calls is one table (`include/xenos_native/calls.inc`): name, argument names for the trace,
  flags.
- Features are off by default:
  - cvars `xenos_native_trace` and `xenos_native_verify`;
  - keys F9 and F10, through the SDK's rebindable keybinds.

  With all features off a hook is one branch around the original.

**Why:**
- A new game writes one line per function and gets the trace and the observer for free.
- The nesting flag tells the engine's calls from the library's internal ones (Clear → ClearF,
  DrawVerticesUP → BeginVertices, EndTiling → SetPredication).
- The renderer of Phase 2 will plug into the same dispatch.

## D14 — Go for Phase 2 (2026-10-13, Gustavo)

**Decision:** Phase 1 met its exit criterion, so XenosNative goes on to the core renderer (Phase 2).

**Why:** every draw of POTCAWE is visible at the D3D layer, and its GPU state is rebuilt exactly (100 % in
every verified scene). The costs D1 targets are all there and reachable:
- the aliased clears are library calls;
- the tiled scene is issued once by the CPU;
- the resolves are explicit calls with a destination texture.

**Also decided:** the analysis tools of Phase 1 move into the library (`xenos_native/tools/`), generic and
tracked, so the next game uses them as they are.

## D15 — The SDK's graphics code compiled into XenosNative, the cvars left to the plugin (2026-10-13)

**Decision (Phase 2, step 2):**
- XenosNative compiles the part of the SDK's graphics code it needs into its own static target
  `xenos_native_sdk`:
  - the SPIR-V shader translator and `SpirvShader`;
  - the register file;
  - the ucode, texture and draw utilities.
- The GPU plugin keeps its own copy, as it is.
- The cvars stay the plugin's: three cvars the code reads get accessors that forward to the plugin's
  registered value (`src/sdk_cvars.cpp`), and `util/draw.cpp`, which defines two cvars, is compiled
  through a wrapper (`src/sdk_draw.cpp`) that turns those definitions into forwarders.
- `util/draw_extent_estimator.cpp` (it defines `execute_unclipped_draw_vs_on_cpu`) and `flags.cpp` are
  not compiled.

**Why:**
- The plugin is a DLL with hidden symbols; exporting C++ classes from it would need a large SDK patch.
  Hell's Gate also compiles the SDK sources into its executable.
- The cvar registry ignores a second registration of a name. The executable's static initializers run
  before the plugin is loaded, so a second copy of the definitions would win, and the settings
  (`potcawe.toml`, the command line, `src/startup.cpp`'s defaults such as
  `execute_unclipped_draw_vs_on_cpu = true`) would stop reaching the plugin, which still runs the Xenos
  path. Forwarders keep one registration, the plugin's.

**Revisit if:** the SDK exports a shader translation interface from the plugin, or moves the cvar
definitions out of the sources XenosNative needs.

## D16 — XenosNative's utility shaders: GLSL, compiled at startup with the SDK's glslang (2026-10-13)

**Decision:**
- XenosNative's own shaders are written in GLSL: the copies of resolves, presenting, later clears of
  rectangles.
- They are compiled to SPIR-V when the renderer starts, with the glslang library the SDK already builds
  (`src/glsl.cpp`, with glslang's default resource limits).
- DiligentCore receives SPIR-V only, as for the game's shaders.

**Why:**
- DiligentCore is built without its compilers (`DILIGENT_NO_GLSLANG`, D15). Turning them on would bring
  a second glslang and SPIRV-Tools next to the SDK's.
- Writing the utility shaders with the SPIR-V builder, as the SDK does for its own, is much more code
  for a handful of small shaders.
- Precompiled SPIR-V would need a build step and a glslang executable the SDK does not build.

**Cost:** a few milliseconds at startup.

## D17 — Guest memory and primitives: the SDK's SharedMemory and PrimitiveProcessor on DiligentCore (2026-10-13)

**Decision:**
- Vertex and index data reach the GPU the way the SDK's backends do it: one 512 MB storage buffer mirrors
  guest physical memory, the translated vertex shaders fetch vertices from it, and indexed draws use it
  as their index buffer.
- XenosNative does not reimplement this. It subclasses the SDK's `SharedMemory` (`src/guest_memory.cpp`)
  and `PrimitiveProcessor` (`src/primitives.cpp`), which are backend-independent, and gives them
  DiligentCore buffers. Both base classes are compiled into `xenos_native_sdk` (D15).
- Each draw requests the ranges its vertex fetch constants and its index buffer cover. Pages already
  valid cost nothing. A page is uploaded again after the CPU writes it, which the base class learns
  through the memory's write watches.

**Why:**
- The page watches cover every CPU write, with or without Unlock. The planned alternative, hooking the
  Unlock cache flush, misses the Bink planes (written without Unlock) and the dynamic data written into
  the command buffer.
- The primitive processor already knows every conversion the host needs: triangle fans, quad lists and
  line loops to lists and strips, points and rectangles expanded in the vertex shader, primitive reset
  values. Index endianness is swapped by the vertex shader, so guest index buffers are used in place.
- The SDK's own `SharedMemory` stays idle on this path (host rendering is off, D5). The memory's
  invalidation callbacks support several listeners, so the two coexist.

**Cost:** about 170 small copies per frame at the dock (1.5 MB, mostly vertex data the game writes every
frame). Each copy ends the render pass in progress. To revisit in Phase 3.

**Rejected:** the Unlock hook as the only invalidation source (incomplete, above). It stays a possible
optimization: it names exact ranges where page watches need an access violation.

## D18 — Resources bound by name through DiligentCore's SPIR-V reflection (2026-10-13)

**Decision:**
- The translator's SPIR-V is given to DiligentCore unchanged except for one instruction (below).
  DiligentCore reflects it and remaps its descriptor sets to its own layout.
- XenosNative binds by the names DiligentCore reports:
  - storage and uniform buffers by their block type: `XeSharedMemory`, `XeSystemConstants`,
    `XeFloatConstants`, `XeBoolLoopConstants`, `XeFetchConstants`;
  - textures and samplers by their variable names, `xe_texture{N}_{2d|3d|cube}_{u|s}` and
    `xe_sampler{N}_...`, in the order of the shader's bindings.
- The buffers are static variables, one per stage; textures and samplers are dynamic variables, set per
  draw.
- The translator's `Features` describe the DiligentCore device: SPIR-V 1.5, one shared memory binding,
  full 32-bit indices, no clip or cull distances, swizzles applied in the shader.
- `OpSource Unknown 0` is added to every module.

**Why:**
- DiligentCore names a buffer by its block type unless the module says it is HLSL.
- `XeFloatConstants` exists in both stages with different contents, so it must not become one resource.
- DiligentCore refuses a module without `OpSource`, and glslang's builder writes none for an unknown
  source language.
- DiligentCore does not enable shader clip and cull distances. Image views with a swizzle would need one
  view per swizzle.

**Rejected:** declaring an explicit pipeline resource signature with the translator's set and binding
numbers. It is more code, and DiligentCore would remap the bindings anyway.

## D19 — Viewport: the translated shaders produce Direct3D-style Y (2026-10-13)

**Decision:** draws use `draw_util::GetHostViewportInfo` with `origin_bottom_left = true`, as the SDK's
D3D12 backend does, and pass the viewport to DiligentCore unchanged.

**Why:** DiligentCore's Vulkan backend flips Y with a negative viewport height, to behave like Direct3D.
The SDK's Vulkan backend expects an unflipped viewport. With the flag, the two flips cancel, and the pixels
(and so the winding rule) are those of the SDK's Vulkan path.

## D20 — D12 completed: the draw packet's registers, and microcode copied when loaded (2026-10-13)

**Decision:** two additions to the rebuild of D12, found when draws first ran:
- `VGT_DRAW_INITIATOR`, `VGT_DMA_BASE` and `VGT_DMA_SIZE` come from the draw packet itself, which the
  command processor decodes into those registers. The tracker reads every draw packet, including
  bin-predicated ones: the XDK predicates all draw packets, tiled or not.
- The tracker copies the vertex and pixel microcode when the call that loads it (`IM_LOAD`) returns, and
  keeps the copy.

**Why:**
- The observer compared the register shadow's groups only. These three registers are outside them, so
  Phase 1's 100 % did not cover them. Without them, every draw used the initiator of the last internal
  rectangle (a clear or a resolve).
- The GPU copies the microcode when it executes the `IM_LOAD`; later draws run the copy. While a level
  loads, the game frees and reuses that memory: reading it at draw time gave microcode the SDK's
  disassembler threw on, and the game crashed while the dock loaded. With the copy, no shader has failed
  analysis since.

## D21 — Packets read when each command buffer segment ends; D20's explanation corrected (2026-10-13)

**Decision:**
- The tracker reads a call's packets as soon as each command buffer segment ends (the nested
  `KickSegment`), and the rest when the call returns. Before, it read everything when the call returned.
- Shader microcode (`IM_LOAD`, `IM_LOAD_IMMEDIATE`) and `LOAD_ALU_CONSTANT` data are copied at the moment
  the packet is read.
- The shader cache protects the SDK's analysis against access violations as well as exceptions (some
  invalid microcode makes it dereference null), and logs where a rejected program came from.

**Why:** D20 said the vertex shader memory was reused while a level loads. The diagnostics showed
something more specific:
- the failing programs are vertex shaders loaded inline (`IM_LOAD_IMMEDIATE`, 105–192 dwords) by
  `DrawIndexedVertices`;
- our copy matches the shader the SDK dumps (`--dump_shaders`) for its first 16–22 dwords, then holds a
  coherency packet sequence (`COHER_STATUS_HOST`, `COHER_SIZE_HOST`, `COHER_BASE_HOST`, `WAIT_REG_MEM`, as
  `sub_822B0010` writes it) where the microcode should be.

Reading each finished segment early removed most of these, but not all: one load in three still shows a
few (3 in `potcawe_046`). Something writes that sequence into the command buffer over the inline
microcode. The Xenos path, which reads the microcode later (when the command processor executes the
packet), has never failed on these shaders, so the final contents are probably right, but that is not
verified packet by packet. The writer is not identified yet (open point in `local_docs/05-phase2.md`). Meanwhile the draws that get such a program are skipped and logged,
not crashed on.

## D22 — DiligentCore patched for robust buffer access; frames in flight bounded (2026-10-14)

**Decision:**
- XenosNative's changes to DiligentCore are a `git format-patch` series in `xenos_native/diligent_patches/`,
  applied to the submodule at configure time (`xenos_native/cmake/apply_diligent_patches.cmake`), as the
  SDK's patches are (D10). It is made on the submodule's branch `xenos-native`, in a worktree.
- Patch 0001 enables Vulkan's `robustBufferAccess` when the device supports it.
- `Device::Present` waits for the GPU to finish the frame two frames back (a DiligentCore fence).
- The renderer logs an error when DiligentCore's command queue fence falls more than 64 submissions behind
  while frames complete.

**Why:**
- Without the feature the device was lost (`VK_ERROR_DEVICE_LOST`) on the first frames of the Port Royal
  dock; with it, it is not. So some buffer access goes out of range. Which one is not identified: the
  translated shaders read guest memory (vertices, indices) at addresses taken from the game's fetch
  constants, and the bound views and buffers have fixed sizes. The SDK's Vulkan backend enables
  `robustBufferAccess` too; DiligentCore does not, and has no option for it.
- DiligentCore ignores Vulkan errors in release builds. After the loss, its waits returned at once and the
  game kept running at 60 FPS, but its command queue fence stopped advancing (it reads fence status, which
  reported the loss), so its dynamic heap was only reclaimed when it filled up and DiligentCore forced a
  GPU idle (every 1.4 s), the duration queries never completed, and the GPU sat at 8.6 %. That looked like
  a GPU that could not keep up; it was a lost device. The check above makes the next one visible.
- Without vertical sync DiligentCore's swap chain uses mailbox presentation, which never blocks: nothing
  bounded how far the CPU could run ahead of a slow GPU.

**Evidence:** `local_docs/05-phase2.md`, runs 20–26: `vkGetFenceStatus` returned -4 from the first dock
frames on; with the feature enabled, no loss, no heap exhaustion, the queue fence 3 submissions behind, GPU
utilization 69 % for 10.7 ms of GPU time per frame.

**Rejected:** creating the Vulkan device in XenosNative and attaching DiligentCore to it
(`AttachToVulkanDevice`): more code to keep in step with DiligentCore's own device setup, for one feature.

## D23 — Guest textures: the SDK's TextureCache on DiligentCore, unchanged data not loaded again (2026-10-14)

**Decision:**
- `GuestTextures` (`src/guest_textures.cpp`) is a subclass of the SDK's `TextureCache`, as `GuestMemory` is
  of `SharedMemory` (D17). The base class keeps doing what does not depend on the backend: texture keys from
  the fetch constants, guest layouts (tiling, packed mips, pitch), the memory a load needs, invalidation
  through the guest memory mirror's page watches, the LRU.
- The host side is ported from the SDK's Vulkan backend:
  - the host formats are the D3D12 backend's table (DiligentCore's formats are DXGI's), changed where
    DiligentCore's Vulkan mapping does not match the DXGI layout: 2_10_10_10 swaps red and blue in the
    host swizzle; 5_6_5 and 4_4_4_4 are expanded to RGBA8; DXT1 is decompressed to RGBA8, because
    DiligentCore's `BC1_UNORM` is Vulkan's BC1 without alpha; 1_5_5_5 and DXT3A_AS_1_1_1_1 are not
    supported yet;
  - the loads are the SDK's precompiled SPIR-V load shaders (untiling, endian swap, format conversion),
    run as DiligentCore compute pipelines. They read the guest memory mirror and write a scratch buffer,
    which `UpdateTexture` copies into the texture, level by level and slice by slice.
- A texture binding samples, in this order: the host copy of a resolve to its address (D11), the guest
  texture, or a placeholder.
- Each draw requests its textures before its vertex data. The tracker does not report fetch constant
  writes one by one, so the 32 bindings are checked again at each draw (cheap when nothing changed).
- When a texture is outdated, its guest data is hashed first (XXH3, base and mips separately). A part that
  hashes as at its last load is not loaded again.

**Why:**
- The SDK's texture code is what the Xenos path runs, so formats, layouts and invalidation behave the same.
  Only the host objects and the dispatches are XenosNative's.
- The hash: `SharedMemory` invalidates the whole 256 KB block around a CPU write, which costs fewer access
  violations. POTCAWE's engine writes reference counts in pages of those blocks every frame, so 31
  textures (16 MB of host data) were reloaded at the dock every frame with their data unchanged. Hashing
  their 5 MB of guest data per frame on the CPU replaces all of those loads. Textures whose data does
  change (the Bink planes) are still loaded.

**Evidence:** `local_docs/05-phase2.md`, runs 27–35:
- every reload at the dock had unchanged data (run 34);
- the writer is game code, not the D3D library (run 32);
- loads stopped at the dock once the hash was in place (run 35).

**Rejected:**
- A CPU path with `texture_util`: slower, and the load shaders already exist.
- Narrower invalidation in `SharedMemory`: the memory callbacks are shared with the Xenos path. It stays
  an option.
- Hooking the engine's writes: game-specific, and the hash covers every game.

## D24 — Float24 depth keeps the guest's values on the host (2026-10-14)

**Decision:** the draw path calls `draw_util::GetHostViewportInfo` with `full_float24_in_0_to_1` false, so
24-bit float depth (`kD24FS8`) keeps its guest value on the host.

**Why:**
- The SDK's Vulkan backend halves float24 depth, mapping its [0, 2) range to [0, 1). This lets EDRAM data
  move through depth attachments, and the backend doubles the values back when it resolves.
- XenosNative has no EDRAM, and its resolves copy host depth as it is. A halved shadow map was therefore
  compared with the full-range depth that the shader computes, and POTCAWE's character shadows disappeared
  (run 42).
- Guest depth above 1, which float24 can hold, is clipped or clamped on the host. It has not been seen.

**Evidence:** `local_docs/05-phase2.md`, run 42: the shadows match the Xenos path.

## D25 — The launcher offers XenosNative before parity; game settings it lacks are turned off (2026-10-14, Gustavo)

**Decision:**
- POTCAWE Launcher gets its "Renderer" row now, in Phase 2: "Xenos (emulated)" or "XenosNative
  (experimental)", saved as `xenos_native` in `potcawe_options.toml`. It is offered only when Vulkan is
  installed.
- With XenosNative, the render quality, antialiasing and graphics API rows show what XenosNative uses
  (1280×720, no MSAA, Vulkan) and are disabled; the choices for Xenos are kept. `draw_resolution_scale` is
  saved as 1, since the SDK's backend only keeps the GPU in sync then.
- The library gets `xenos_native::Renders()`. POTCAWE's MSAA hooks (`src/msaa.cpp`) apply when it is true,
  whatever `potcawe_no_msaa` says, so the command line gets the same result as the launcher.

**Why:**
- Gustavo wants to play with XenosNative to find what still differs from the Xenos path, which was planned
  for Phase 3. Playing through the launcher is the normal way to start the game.
- With 2× MSAA the engine renders the scene in two EDRAM tiles of a 1280×416 surface. XenosNative draws
  each pass once at the surface's size and does not join the tiles yet, so only the top 416 rows showed
  (run 46). Joining them is Phase 3.
- `Renders()` is a general query, not a POTCAWE feature: any game can turn off what XenosNative does not
  support yet.

**Evidence:** `local_docs/05-phase2.md`, runs 46–48.

## D26 — Every segment change read, NewSegment hooked; D21's cause corrected (2026-10-14)

**Decision:**
- A new hooked call, `NewSegment`: the library function that moves the write pointer to a newly
  allocated command buffer segment (POTCAWE `sub_822AE950`). The tracker treats it like `KickSegment`: it
  reads the packets written so far, then continues from the new segment.
- Whichever segment change comes first reads up to the write pointer; the next one reads only what was
  written since, so nothing is read twice when `KickSegment` calls `NewSegment`.
- The observer compares the programs too: the hash of the microcode the tracker copied against the
  command processor's (`ucode_data_hash`, the same XXH3 over the guest's bytes).

**Why:** `KickSegment` is not the only way to a new segment. The library's reservation (POTCAWE
`sub_822AEE50`) calls `KickSegment`, and if what it reserves still does not fit, calls `NewSegment` again
directly. Before this decision, such a call's packets continued in a segment the tracker did not know
about, and one of two things happened:
- The new segment was below the old one in memory: the call was "not fully read" and its packets were lost
  (one or two calls per frame). When those were a draw's program flush, that draw and the following ones
  kept the previous programs (up to 24 draws in a row). A vertex shader that does not match its vertex
  data draws stretched triangles. That is what Gustavo saw at the dock, for a few seconds at a time.
- The new segment was above it: the tracker read the memory in between as packets. That memory holds old
  packets from earlier frames, including stale `IM_LOAD_IMMEDIATE` headers whose microcode had since been
  partly overwritten by newer packets, such as `sub_822B0010`'s coherency sequence. That explains D21's
  "overwritten" inline vertex shaders: no writer overwrote them; the tracker read memory that was no longer
  part of the command buffer.

**Evidence:** `local_docs/05-phase2.md`, runs 49–52. At the dock, 30 observer verifications of 2 frames:
- before: 2–6 calls "not fully read" and up to 33 draws with the wrong vertex program per verification,
  each run of wrong draws starting at a call that was not fully read;
- after: every draw matches (about 68,000), 0 calls not fully read, 0 program mismatches.

With the renderer, 2.5 minutes at the dock after the load: no shader analysis or translation failures (they
appeared in one load in three, and during play), and the shader and pipeline counts stay flat.

## D27 — With XenosNative, the SDK runs its Vulkan backend (2026-10-14)

**Decision:** when `xenos_native` is on, POTCAWE's startup sets `gpu_backend` to `vulkan` before the SDK
loads its GPU plugin (`src/options.cpp`), whatever the launcher or `potcawe.toml` say. The launcher
already shows "Vulkan" in its API row with XenosNative (D25).

**Why:**
- With XenosNative the SDK's backend only keeps the GPU in sync (sync-only command processor), which both
  of its backends support. With D3D12 the process held an idle D3D12 device beside DiligentCore's Vulkan
  device.
- Overlays such as RTSS can attach to that D3D12 device and report "D3D12". Gustavo read that as
  XenosNative not being on, although his logs show it drawing every frame (`potcawe_085`–`087`).
- With one graphics API in the process the overlay reports what presents, and nothing is created that is
  not used.

**Evidence:** `local_docs/05-phase2.md`, run 54: the SDK's Vulkan backend in sync-only mode, XenosNative
drawing, the overlay reports Vulkan, 60 FPS, the same renderer CPU time as with D3D12 underneath.

## D28 — Pipelines compiled asynchronously; draws wait by being skipped (2026-10-14)

**Decision:**
- DiligentCore compiles XenosNative's pipelines in its thread pool (the `AsyncShaderCompilation` feature,
  4 threads, `PSO_CREATE_FLAG_ASYNCHRONOUS`).
- A draw whose pipeline is still compiling is skipped. The pipeline's resources (static variables, the
  resource binding) are set up on the first draw after it is ready.
- Shader analysis and translation (the SDK's) stay on the render thread.
- The renderer's log reports what was created on the render thread (count, time, the longest one) and how
  many draws were skipped while their pipeline compiled.

**Why:**
- A pipeline the driver has not compiled before took up to 205 ms on the render thread (run 56): a
  245 ms frame when the camera turned at the dock. Pipelines the driver has cached take under 1.5 ms.
- Skipping a draw for a frame or two is what the Xenos path does with asynchronous pipelines, which
  POTCAWE already uses (`gpu_async_pipelines_no_frame_wait`, `src/startup.cpp`). A new object appears a
  frame late instead of the whole image stopping.
- Translation costs at most 2.7 ms per shader and happens about a hundred times while a level loads, so
  moving it off the thread can wait.

**Evidence:** `local_docs/05-phase2.md`, runs 56–58. Walking and turning at the dock, the longest frame
went from 245 ms to 18.5 ms, and pipeline creation on the render thread from 300 ms to 0.3 ms per
600 frames. In 12 minutes at the dock, 409 draws were skipped during the load and a few during play, and no
frame took over 20 ms after the load.

## D29 — Phase 2 closed; go for Phase 3, performance first (2026-10-14, Gustavo)

**Decision:** Phase 2 is closed on its exit check (`plan.md`), and Phase 3 starts. Its order, agreed with
Gustavo: GPU time first, then the occlusion queries (the sun glare), then resolution, MSAA and the rest of
the game.

**Why:**
- The exit criteria hold: the three scenes match the Xenos path, the fallback is unchanged, and 12 minutes
  at the dock passed with no crash and no frame over 20 ms after the load.
- XenosNative exists to be faster than the emulation, and at the dock it is not yet: 12 ms of GPU time
  facing the town against about 5 ms for the Xenos path at the same settings. That has to be understood
  before more features are built on the current draw path.

## D30 — Render targets bound only when they change (2026-10-14)

**Decision:** the draw path remembers the render targets it bound last and calls `SetRenderTargets` only
when a draw's targets differ. The renderer tells it (`DrawPath::TargetsChanged`) when a clear, a resolve or
Present binds other targets.

**Why:** DiligentCore's Vulkan backend adds a barrier after every transition out of a writable state, even
to the same state (`TransitionTextureState`: "Always add barrier after writes"). Binding the same render
targets again therefore placed a barrier, and a barrier ends the render pass (dynamic rendering). Every one
of the dock's ~1,100 draws ran in its own render pass and stored and reloaded the RGBA16F scene target and
its depth buffer: about 10 µs per draw on an RTX 4070 Ti, whatever the draw. That was the "80 % of the GPU
facing the town" Gustavo saw.

**Evidence:** `local_docs/06-phase3-performance.md`. At the dock, 1280×720, AA Off:
- GPU time 12.1 → 3.3 ms per frame facing the town, 2.8 → 1.8 ms facing the sea;
- renderer CPU time 5.35 → 4.3 ms;
- render passes per frame 1,145 → 173, barriers 1,325 → 320.

The image is unchanged.

**Rejected:** a DiligentCore patch that skips same-state barriers for render targets. Not binding what is
already bound is enough, and keeps the patch series at one entry.

## D31 — Phase 3 holds the renderer's own work; POTCAWE's polish moves to Phase 4, the second game to Phase 5 (2026-10-14, Gustavo)

**Decision:**
- **Phase 3** is the work that changes how XenosNative renders, in this order:
  1. the occlusion queries (the sun glare);
  2. DXT1 textures kept compressed on the host (BC1);
  3. shader translation off the render thread;
  4. the guest memory uploads, step A (one batch at the start of the frame); step B (the draws of a pass
     recorded after all of their uploads) only if step A's measurements call for it;
  5. the render resolution chosen from the window, at any scale, not only whole multiples of 1280×720.
- **The game's MSAA is not brought to XenosNative.** The antialiasing XenosNative offers will be its own,
  a modern post-process AA (FXAA or SMAA) or host MSAA, applied to the scene before the HUD is composited.
  Until then the Antialiasing option stays forced off with XenosNative (D25).
- **Phase 4** is POTCAWE's polish: that antialiasing, every level compared with the Xenos path, the
  known limits from Phase 2 as scenes need them, a persistent pipeline cache, long sessions, ultrawide
  output. It ends with the decision to make XenosNative POTCAWE's default.
- **Phase 5** is the old Phase 4: a second game (GRAW) and the library's extraction.

**Why:**
- The game's 2× MSAA exists to fit EDRAM: it is what splits the scene into two tiles, and POTCAWERecomp
  needs hooks to make it work (`src/msaa.cpp`). XenosNative draws the scene once into a plain texture, so
  its antialiasing can be any host technique. Gustavo prefers a modern one of XenosNative's own.
- Whole multiples are a limit of the Xenos path's EDRAM emulation. XenosNative's render targets and
  resolve results are ordinary textures, so the scale can follow the window (a 1920×1080 window wants
  1.5×). The SDK's translator bakes the scale into shaders as an integer in three places, which a patch
  will have to turn into a constant.
- Resolution comes last because it touches almost every part of the renderer: the earlier items are
  validated at 1× first, and the occlusion queries already scale their counts (D32).
- The old Phase 3 mixed renderer work with walking the whole game; the old Phase 4 was the second game.
  With polish as its own phase, Phase 3 has a measurable end and Phase 5 starts from a finished POTCAWE.

Gustavo agreed to the list, the order and the split after a viability analysis (2026-10-14: "Me parece
bien ese orden y la división en Fase 4 y 5").

## D32 — Occlusion queries measured on the host and answered when the command processor ends them (2026-10-14)

**Decision:**
- **The tracker reads Query Issue's packets.** Issue's first argument is the query, not the device, but
  the library writes its packets into the device's command buffer. A new call flag, `kPackets`, makes the
  state tracker read such a call with the device of the last device call. The tracker also records the
  register writes of bin-predicated `SET_CONSTANT` packets (`PacketScan::predicated_writes`), because the
  library writes the query's `RB_SAMPLE_COUNT_ADDR` (0x2325) in them, one per tile. They are not applied
  to the register file.
- **Host queries bracket the guest's.** `Issue(BEGIN)` (flags & 2) begins a DiligentCore occlusion query.
  `Issue(END)` (flags & 1) ends it and keys it by the end event's sample count address: the last 0x2325
  write of the call.
- **Outside any render pass.** A Vulkan query begun outside a render pass must end outside it, and the
  draws in a guest query can span several render passes. DiligentCore's API has no call that only ends
  the render pass, so a state change on a 16-byte buffer forces a barrier, and a barrier ends it (D30).
- **No waiting.** Once per frame, after the submit, the results that arrived are collected in order
  without waiting. The latest count per sample count address is kept.
- **The command processor writes the answer.** A new SDK patch, `xenos_native/sdk_patches/0003`, adds
  `IGraphicsSystem::SetOcclusionQueryResolver`:
  - at an `EVENT_WRITE_ZPD` whose block holds the end marker (`0xFFFFFEED`), the command processor asks
    the resolver;
  - the answer becomes `Total_A` and `ZPass_A`, with every other count zeroed;
  - `ZPass_A` and `ZPass_B` are written last, in one 8-byte store after a release fence, so the D3D
    library never sees half a result: it takes a query as finished as soon as either word loses the
    marker.
  - Without a resolver, or if it declines, the fake count stays as before. The Xenos path never sets one.
- **The answer is the latest count that arrived** for that address, one or two frames old. Before the
  first result it is 0 samples (not visible).
- **Counts are reported at the guest's resolution:** divided by the render scale's area
  (`OcclusionQueries::SetSampleScale`). It is 1 until the resolution work (D31).

**Why:**
- POTCAWE's sun flare draws a quad at the sun inside a query (`sub_8244F4A8`), reads the previous frame's
  result (`sub_824521F8`), and sets the glare's strength from the visible fraction. In sync-only mode the
  command processor reported its fake 1000 samples, more than the quad can produce, so the glare was at
  full strength and drawn over the geometry in front of the sun. Gustavo saw this at the dock after D26.
- **The SDK has to write the answer.** The command processor executes the end event later than the
  game's Issue call, on its own thread, and overwrites the block with the fake count. If XenosNative
  wrote guest memory itself, the two writers would race. With the resolver, the command processor is the
  only writer, as on the Xenos path.
- **Waiting for the exact result would stall the game.** At the end event the host GPU has not run the
  query yet: XenosNative records on the game's thread and submits at the end of the frame, with up to two
  frames in flight. Waiting would hold the command processor, and with it the game, for up to two frames
  per query. The Xenos path's own host queries do a full GPU wait per query end (patch 0020); that is
  what XenosNative avoids. A result one or two frames late cannot be seen in a flare's strength, and
  POTCAWE reads last frame's result anyway.
- **Keyed by address.** The game reuses its query objects every frame, and the end event's address is
  what the command processor sees. At the dock the same two blocks come back every frame.
- **Several tiles.** XenosNative draws a tiled pass once, so the whole count belongs in one block: the
  last tile's, which is the one that holds the end marker. The other tiles' blocks get 0 from the
  command processor's unchanged path, and GetData adds the blocks. This is not exercised yet: with
  XenosNative the scene has one tile (Antialiasing forced off, D25).

**Evidence:** `local_docs/06-phase3-performance.md`, runs 101–108. At the dock, 1280×720, AA Off:
- every frame: 2 queries begun, ended, measured and answered; 1,200 per 600 frames, none unanswered once
  the first results arrived;
- samples: 0 with the sun hidden or off screen, up to 104 per query facing it;
- three views of the sun, compared with the Xenos path at the same spot: the glare matches, and the
  white-out over the geometry is gone;
- 10 observer verifications of 2 frames on the Xenos path: every draw matches, 0 calls not fully read;
  reading Issue's packets did not disturb the tracker.

**Rejected:**
- Writing the counts into guest memory from XenosNative: two writers, as above.
- Exact, same-frame results by waiting on the host GPU: the stall above.
- Ending the render pass through a DiligentCore patch: the barrier needs no patch, and keeps the patch
  series at one entry.

## D33 — DXT1 kept compressed as BC1 with 1-bit alpha; textures counted at their host size (2026-10-14)

**Decision:**
- **A second DiligentCore patch.** `xenos_native/diligent_patches/0002` maps `TEX_FORMAT_BC1_*` to
  `VK_FORMAT_BC1_RGBA_*`, and those back to `TEX_FORMAT_BC1_*`. DiligentCore's D3D11 and D3D12 backends
  get the same decoding from DXGI's BC1.
- **DXT1 is loaded as BC1.** `k_DXT1` and `k_DXT1_AS_16_16_16_16` load into `BC1_UNORM` through the
  SDK's 64bpb load shader, which only untiles and byte-swaps the 8-byte blocks. This is what both of the
  SDK's backends do.
- **Fallbacks.** A texture whose size is not a multiple of 4 is decompressed to RGBA8, as before and as
  for the other block formats. Every block format is decompressed when the device has no BC formats (the
  `TextureCompressionBC` feature is optional), as the SDK's Vulkan backend does.
- **Host sizes.** Host textures report their real size to the SDK's texture cache: every mip and slice,
  from DiligentCore's `GetMipLevelProperties`. Before, they reported the base level at the guest's bits
  per pixel. The log shows how many guest textures are on the host and their size.

**Why:**
- **Memory.** DXT1 is 4 bits per texel. Decompressed to RGBA8 it takes 8 times the memory, and its load
  writes 8 times the data.
- **Alpha.** Vulkan's BC1_RGB formats decode the fourth color of a three-color block (first color not
  greater than the second) as opaque black. DXT1, like Direct3D's BC1, decodes it as transparent:
  alpha-tested DXT1 textures would get black borders with BC1_RGB. That is why D23 decompressed DXT1.
- **The memory limits.** The SDK's texture cache destroys textures unused for 30 s above its soft limit
  (384 MB), and any unused texture above its hard limit (768 MB). Counting decompressed textures at
  4 bits per texel and without their mips hid most of their real size from those limits.

**Evidence:** `local_docs/06-phase3-performance.md`, runs 109–113. At the dock, 1280×720, AA Off:

| | DXT1 decompressed (run 109) | DXT1 as BC1 (runs 110, 111, 113) |
|---|---|---|
| Guest textures on the host | 412–460, **276–318 MB** | 412–458, **128–139 MB** |
| Video memory in use (RTSS) | 3,968 MB | 3,763 MB |
| Data written by texture loads, from the start to the dock | 1,821 MB | 1,673 MB |
| GPU time facing the town | 3.14–3.30 ms (135–145 copies) | 3.14–3.17 ms (118–135 copies), 3.5–3.6 ms (159–170 copies) |

- The GPU time follows the number of guest memory copies of the run (the render pass breaks, D30), not
  the texture format.
- The data written by loads hardly changes: most of it is the menus' video planes, which are not DXT1.
- The image is the same: at the start view, 57.6 % of the pixels are identical before and after, and
  41.9 % differ by less than 16 levels. Two runs of the same build give 83.1 % and 16.6 %. The extra
  small differences are the hardware's BC1 interpolation against the SDK's decompression shader. The
  alpha-tested foliage has no black borders.

**Rejected:** keeping DXT1 decompressed until a DiligentCore release decodes BC1 with alpha. The patch
changes a few lines and decodes BC1 the way DiligentCore's D3D backends already do.

## D34 — Shaders translated on worker threads; draws wait by being skipped (2026-10-14)

**Decision:**
- **Translation leaves the render thread.** Two worker threads translate guest shaders to SPIR-V and
  create their DiligentCore shaders. Each worker has its own `SpirvShaderTranslator`, which keeps
  per-translation state. On a machine with fewer than four hardware threads there is one worker.
- **Analysis stays on the render thread.** The SDK's analysis runs when a draw first uses a microcode. It
  costs about 0.02 ms, and the draw needs its results right away to choose the shader modifications.
- **The handoff.** The render thread creates the `Translation` object (`GetOrCreateTranslation`) and
  queues it. The worker translates it and stores the shader, then publishes the state (pending, ready or
  failed) with a release store. The render thread reads that state with an acquire load.
- **Draws wait by being skipped.** Until both of its shaders are ready, a draw is skipped, as when its
  pipeline is still compiling (D28). The log counts the two cases apart. Analyses and pipelines are timed
  on the render thread, translations on the workers.
- **Shutdown.** The destructor sets an atomic flag, wakes the workers and joins them, without taking the
  queue's lock. Workers also wake every 50 ms on their own, so a missed notification cannot hang the exit.

**Why:**
- **The cost at a level load.** D28 measured translation at up to 2.7 ms per shader, about a hundred
  times per level load. At the dock that is 93 translations and 75 ms of the render thread, in the frames
  where the game is also loading.
- **Same treatment as pipelines.** Skipping draws for a few frames is already how new pipelines are
  handled (D28) and how the Xenos path handles asynchronous pipelines. An object appearing a frame or two
  late during a load cannot be seen.
- **Thread safety.** The translator only reads the analysis of the translation's shader, which no longer
  changes, and writes into the `Translation` it was given. The render thread may add translations to the
  same shader meanwhile, but the worker never touches that map. DiligentCore creates device objects from
  any thread.
- **Two workers.** The load's 93 translations take about 90 ms of CPU, so two workers finish within a
  few frames. More would compete with the game's threads and DiligentCore's four compilation threads,
  which work at the same moment.
- **Precedent in the SDK.** It gives each thread its own translator when it loads its shader storage
  (`d3d12/pipeline_cache.cpp`), and both of its backends compile pipelines on creation threads.

**Evidence:** `local_docs/06-phase3-performance.md`, runs 109–116. At the dock, 1280×720:

| | Translation on the render thread (runs 109, 110, 113) | On worker threads (runs 114, 116) |
|---|---|---|
| Translations at the dock's load | 93, 75.3 ms on the render thread (max 2.6 ms) | 93, 84.7–87.6 ms on the workers (max 3.1 ms), none on the render thread |
| Longest frame in the 600 frames with the load | 79.6–83.2 ms | 51.9–53.9 ms |
| Draws skipped in those frames | 382 while their pipeline compiled | 1,368–1,496 while a shader was translated, 595–631 while their pipeline compiled |
| Longest frame during play at the dock | 18.4–19.0 ms | 18.4–20.0 ms |

- The image at the start view, 25 s after the load, differs from earlier runs no more than two runs of
  one build differ from each other.
- A normal window close exits in 0.5 s with the workers running (run 115).
- No translation failures.

**Rejected:**
- **Analysis on the workers too.** It would add a second wait for no gain: it is 1.7 ms for the whole
  load.
- **One translator behind a lock.** That serializes the translations, and the render thread would block
  on the lock whenever it needs the translator's default modifications.

## D35 — Guest memory pages are copied only when their data changed; this replaces upload step A (2026-10-14)

**Decision:**
- **A hash per page.** The guest memory mirror keeps a 64-bit hash (XXH3) of the data last copied into
  each 4 KB page (1 MB for the 512 MB mirror).
- **Unchanged pages are not copied.** When the SDK's `SharedMemory` uploads invalid pages, a page whose
  current data has the same hash is marked valid without a copy. The others are copied in contiguous
  runs.
- **Copies come from a snapshot.** The pages are copied into a CPU buffer first, hashed there, and
  uploaded from it. The CPU may write a page at any moment, so the recorded hash must describe exactly
  the bytes the mirror received.
- **The log**, every 600 frames: buffer copies per frame (average and maximum), the guest memory copied,
  and the guest memory requested again but unchanged.
- **This replaces step A** as D31 planned it (one batch of uploads at the start of the frame). Step B
  (the draws of a pass recorded after all of their uploads) is not needed for now.

**Why: the measurement that changed the plan.** A probe, since removed, logged every upload of frames
4000–4005 at the dock, with the draw and what requested it, and hashed every uploaded page (runs
117–118):
- **The uploads.** About 133–178 per frame, about 3 MB: 105 for index data, 33–47 for vertex data,
  25–26 for texture data.
- **The same ranges every frame.** 131 of about 150 ranges were uploaded again in the next frame, at the
  same draws.
- **Few real changes.** Only 6–7 uploads per frame (13–16 pages) held data that had changed. They are
  vertex data the CPU writes just before draws 41, 607 and 1062–1122, and one index range. Over 600
  frames at the dock, 2.5 % of the uploaded pages had changed.
- **The cause.** The pages are invalidated without being changed: `SharedMemory` invalidates more than
  the CPU writes. POTCAWE writes reference counts next to its data every frame (`sub_8242D218`), which
  D23 had already found for textures.
- **Step A would only have moved the copies.** It would have moved about 130 copies of unchanged data to
  the start of the frame, still 3 MB per frame. It could not have moved the few that change, because the
  CPU writes them during the frame, right before their draws.
- **Skipping them removes the copies**, and it needs no knowledge of when the game writes.

**Correctness:**
- **The mirror holds the last snapshot.** Nothing on the GPU writes the mirror (no memory export;
  resolves write host textures), so each page holds exactly the last snapshot copied into it.
- **Writes during the check.** Pages are made valid (write-protected) before they are hashed, as they
  were before being copied. A write during or after the hash invalidates the page again, and its next
  use checks it again.
- **First use.** A hash of 0 means unknown, so a page is always copied the first time.

**Evidence:** `local_docs/06-phase3-performance.md`, runs 117–121. At the dock, 1280×720, AA Off:

| | Before (runs 109–116) | After (runs 119, 120) |
|---|---|---|
| Buffer copies per frame, start view | 118–170 | 7–9 (9.4–12.2 on average over 600 frames) |
| Guest memory copied per frame | 2,664–3,192 KB | 60–80 KB, and about 2,500 KB found unchanged |
| GPU time facing the town | 3.14–3.60 ms | 1.55–1.66 ms |
| Renderer CPU time per frame | 4.34–4.48 ms | 3.99–4.11 ms |
| Longest frame during play | 18.4–20.0 ms | 18.3–19.0 ms |

- **The image is unchanged.** The start view is within run-to-run variation.
- **A three-minute walk** around the dock (run 120): NPCs, subtitles, HUD and shadows are correct, no
  errors, 1.0–1.7 ms of GPU time.
- **The main menu's video** still plays (run 121).
- **Over the session**, XenosNative's GPU time at the dock went from 12.1 ms (Phase 2's close) to 3.3 ms
  (D30) to 1.65 ms. RTSS shows 14–19 % of the GPU, against about 30 % for the Xenos path at the same
  settings.

**Rejected:**
- **Step A as planned**, for the reasons above.
- **Finer invalidation in `SharedMemory`.** That is an SDK change to a design the Xenos path shares;
  hashing solves it in XenosNative without a patch.
- **Hashing the guest memory and copying it directly**, without a snapshot. It saves one memcpy, but a
  CPU write between the hash and the copy could leave the mirror and its recorded hash disagreeing.

## D36 — XenosNative applies the guest's display gamma ramp when presenting (2026-10-14, Gustavo)

**Decision:**
- **SDK patch 0004.** `xenos_native/sdk_patches/0004` adds `IGraphicsSystem::GetGammaRamp`. It copies
  the ramps the command processor tracks from the DC_LUT register writes: the 256-entry table and the
  piecewise linear (PWL) ramp, with a version that changes on every write. A mutex taken only where those
  writes change an entry makes the copy safe from the render thread.
- **A gamma pass before the scaling.** Present maps the front buffer through the ramp, texel by texel and
  at the front buffer's size, into an RGBA16F texture. That texture is then scaled into the window as
  before. This is the order of the SDK's presenters.
- **The SDK's arithmetic and choice.** The pass computes what the SDK's `apply_gamma` shaders compute:
  - the table maps each 8-bit channel to 10 bits;
  - the PWL takes the 10-bit value, picks an entry with its 7 high bits and interpolates with the low 3.
  As the SDK does, the table is used for 8_8_8_8 front buffers and the PWL for 2_10_10_10 ones.
- **Updates.** The ramp texture (R32_UINT, 256×4: the table, then the PWL's red, green and blue) is
  rewritten only when the version and the content changed. The log shows both ramps at a few levels
  whenever they change, and which ramp the front buffer's format selects.
- Done in Phase 3 rather than Phase 4, where the plan had put it, at Gustavo's request: he found the image
  flat compared with the Xenos path.

**Why:**
- **The image was too light.** Without the ramp the image was lighter in the darks than on the Xenos
  path. A level of 48 came out as 32 there, and 128 as 116 (the D33 checks). Gustavo also saw less
  contrast while playing.
- **POTCAWE's ramp.** It presents a `2_10_10_10_AS_16_16_16_16` front buffer (format 54), and writes a PWL
  ramp that darkens the low levels. Red at 32, 64, 128 and 192 of 255 gives 67, 196, 467 and 748 of 1023;
  a straight line gives 129, 259, 518 and 776. The 256-entry table stays at its default (linear).
- **The GPU applies it after the frame.** The display controller applies the ramp to the front buffer
  after the frame is finished. So it belongs to presenting, not to the draws, and only the command
  processor sees the register writes.
- **Thread safety.** The command processor writes the ramp on its own thread, and the SDK's presenters
  read it there. XenosNative presents on the game's render thread, hence the copy under a lock.

**Evidence:** `local_docs/06-phase3-performance.md`, runs 123–125. The start view at the dock, compared
with the Xenos path:
- **Tone curve, XenosNative to the Xenos path** (green, average per level):
  - before: 24 → 10, 48 → 32, 128 → 116, 192 → 186;
  - after: 24 → 23.8, 48 → 47.1, 128 → 127.1, 192 → 191.8, the diagonal.
- **Pixels differing by 16 levels or more:** 30–31 % before, 1.9–2.4 % after.
- **Pixels within 6 levels:** 2.8 % before, 87 % after. The remaining small differences are the two
  renderers'; the same comparison between two runs of one build gives 97–98 %.
- **The Xenos path is unchanged** with the patch (run 125): no errors, 87.7 % of the pixels identical to
  its earlier screenshot.

**Rejected:**
- **Applying the ramp in the scaled copy**, after the bilinear filter. The ramp would act on filtered
  values, and the result would differ from the SDK's whenever the window is not 1:1.
- **Hooking the D3D library's gamma functions.** That needs addresses per game. The register writes reach
  the command processor in every game.

## D37 — The render resolution follows the screen, at any scale, with no selector (2026-10-14, Gustavo)

**Decision:**
- **The scale comes from the output.** XenosNative renders at the largest scale at which the game's 16:9
  image fits the output: the monitor in fullscreen, the window's client area otherwise. The scale is
  `min(output width / guest width, output height / guest height)`, and the guest size comes from the
  game's profile (POTCAWE: 1280×720). It need not be a whole number:

  | Output | Scale | Rendered |
  |---|---|---|
  | 1366×768 | 1.067 | 1365×768 |
  | 1920×1080, 1920×1200, 2560×1080 | 1.5 | 1920×1080 |
  | 2560×1440, 2560×1600, 3440×1440 | 2 | 2560×1440 |
  | 3840×2160 | 3 | 3840×2160 |

- **No scale selector with XenosNative.** The launcher shows the resulting resolution instead of the
  scale row, which stays for the Xenos path. A setting outside the launcher (`potcawe.toml`) can force a
  scale, for a weak GPU behind a large monitor.
- **Bounds.** The scale is at least 1: in a window smaller than the game's resolution the game still
  renders at 1280×720, and Present reduces the image. The scale is at most what the device's largest
  texture allows.
- **Chosen at startup.** A window resized during play scales the presented image; the render resolution
  changes at the next start.
- **Everything the game renders is scaled, shadow maps included,** as the Xenos path does at 2×2 and 3×3.
  Textures loaded from guest memory keep their size, except those that resolves produce.
- **Separate scales per axis** throughout the renderer, equal for now, so that a later change of aspect
  ratio only has to give them different values.
- **Other aspect ratios move to Phase 4.** Filling a screen that is not 16:9 (no bars on 16:10, ultrawide
  or the Steam Deck) needs the game's camera projection, its HUD and menus, and any effect that assumes
  16:9 to change. That is game-side work, done together for every aspect ratio. Until then the image is
  16:9 with bars.
- **The translator's scale.** SDK patch `xenos_native/sdk_patches/0005` lets the SPIR-V translator revert
  a fractional scale (`SetFractionalResolutionScale`). The translated shaders revert the scale in two
  places, both of which XenosNative needs:
  - the pixel position of parameter generation;
  - the texel offsets and weights of resolution-scaled textures.
  The whole-number scale keeps its uses in EDRAM emulation and memory export, which XenosNative does not
  use. The SDK's own backends do not call it, so the Xenos path is unchanged.

**Why:**
- **Gustavo's requests (2026-10-14).**
  - No fixed scales: "que todo se calcule en base a resoluciones". A 1366×768 or 1920×1200 monitor
    should get exactly its resolution, not the next multiple.
  - Shadows scaled like the rest, as on the Xenos path.
  - No bars, but together with the ultrawide work.
- **Integer scales waste GPU time.** They are a limit of the Xenos path's EDRAM emulation. For 1600×900
  or 1920×1200, its automatic scale renders 2560×1440: 2.6 and 1.8 times the pixels needed. For 1366×768
  it stays at 1× and stretches the image.
- **XenosNative can do any scale.** It has no EDRAM: its render targets and resolve results are plain
  textures of any size. Vulkan viewports take fractional positions and sizes, so the SDK's viewport
  helper can run at scale 1 and its result be multiplied.
- **A minimum of 1** keeps the game's smallest targets (its luminance and bloom chain) at least their
  guest size, for almost no saving below it.

**Evidence:** to come with the implementation (`local_docs/06-phase3-performance.md`). The first check is
at exactly 2× against the Xenos path at 2×2, then fractional scales (1.067, 1.25, 1.5).

## D38 — How the renderer applies the render scale (2026-10-14)

**Decision:**
- **One rounding rule.** `RenderScale` (`src/scale.h`) holds a float per axis, fixed at startup. A guest
  pixel coordinate becomes a host one as `floor(guest × scale + 0.5)`. The rule is the same for both edges
  of every rectangle and for sizes counted from 0.
- **Host sizes.** Render targets and resolve textures are created at that size, at least 1 pixel. They
  stay keyed by the guest's surface and texture.
- **Viewports.** The SDK's viewport helper runs at scale 1, in guest pixels. Its NDC transform is
  relative to the viewport, so XenosNative multiplies the viewport's offset and extent by the scale as
  floats. Vulkan takes fractional viewports.
- **Point sizes** keep `1 / guest extent`, which equals the SDK's `scale / host extent`.
- **Scissors** are converted edge by edge with the rule.
- **Resolves** are clipped in guest pixels, as before, and both rectangles are then converted. With a
  fractional scale, their rounded sizes can differ by one pixel when their offsets differ; the copy takes
  the smaller.
- **Textures from resolves.** The system constant `textures_resolution_scaled` has a bit set for every
  fetch constant bound to a resolve result, so that the translated shaders revert the scale in texel
  offsets and weights, as the SDK does.
- **The translators**, on the render thread and on the workers, get the scale through
  `SetFractionalResolutionScale` (`sdk_patches/0005`).
- **Occlusion queries** divide their counts by `scale x × scale y` (D32's sample scale).
- **The output and the guest size.** The output is the swap chain at startup: the monitor in
  fullscreen, the client area in a window. The guest size is the profile's `output_width/height`
  (POTCAWE: 1280×720).
- **Bounds and override.** The scale is clamped to 1 and to `MaxTexture2DDimension / max(guest width,
  height)`. The cvar `xenos_native_resolution_scale` (a double, 0 = from the output) forces a scale.
- **Present** is unchanged. The front buffer comes out at the render size, the gamma pass runs at that
  size (D36), and the copy to the window is 1:1 when the output's 16:9 rectangle is the render size.

**Why:**
- **No gaps or overlaps.** A single rounding rule for edges means two rectangles that touch in guest
  pixels touch on the host. That covers per-tile resolves of one texture, and viewports and scissors
  that tile a target.
- **Viewports.** Scaling them as floats keeps the SDK's half-pixel offset and its handling of the
  guest's viewport in guest units: one tested code path, at every scale.
- **Texel offsets in resolved textures are host texels in the SDK** (it divides them by the scale), so
  manual filtering in game shaders stays consistent with the larger textures. Doing the same keeps
  XenosNative equal to the Xenos path at 2×2.
- **Everything scales uniformly**, the smallest targets included (the 1×1 luminance targets become 2×2
  at 2×), as on the Xenos path. That is what the 2× comparison checks.

**Evidence:** `local_docs/06-phase3-performance.md`, runs 127–139:
- **Scales.** Automatic from windows of 1366×768 (1.067 → 1365×768), 1600×900 (1.25) and 1920×1080
  (1.5), and fullscreen on a 2560×1440 monitor (2.0). Forced 1, 1.4, 1.6 and 2 in other windows.
- **No errors in any run.** The render targets and resolve textures are logged at their host sizes.
- **Parity at exactly 2×.** XenosNative fullscreen at 2560×1440 against the Xenos path at 2×2 on the
  same monitor, 1:1, start view below the overlay:
  - the tone curve is the diagonal;
  - 70.0 % of the pixels are within 2 levels, 22.5 % within 3–6, and 7.5 % differ by 7 or more;
  - at 1× the same comparison gave 55.5 %, 31.3 % and 13.3 %.
- **GPU time facing the town:**

  | Scale | 1 | 1.067 | 1.25 | 1.4 | 1.5 | 1.6 | 2 |
  |---|---|---|---|---|---|---|---|
  | ms | 1.55–1.65 | 1.68–1.74 | 1.95–1.99 | 2.19–2.29 | 2.35–2.51 | 2.53–2.74 | 3.32–3.84 |

- **Occlusion queries:** at most 92–98 samples per query facing the sun at 1.067, 1.25 and 2, in the
  range of 1× (104, a different framing). The counts are at the guest's scale.
- **Not the renderer:** captures of a 1920×1080 window come out posterized on both paths, the Xenos path
  at 1×1 too. Other window sizes and fullscreen do not. It is in this machine's display or capture,
  and the tests avoid that window size.

**Rejected:**
- **Rounding sizes up and edges to nearest.** Two rules would disagree on where a rectangle that starts
  at 0 ends.
- **Keeping the smallest targets (1×1, 4×4) at 1×.** The Xenos path scales them too, and the 2×
  comparison matches.

## D39 — Phase 3 closed; Phase 4 (POTCAWE polish) next (2026-10-14, Gustavo)

**Decision:** Phase 3 is closed on its exit check (`plan.md`), and Phase 4 starts. Gustavo chooses the
order of its items.

**What Phase 3 changed**, at the dock:
- GPU time 12.1 → 1.65 ms per frame at 1×: render targets bound once (D30), guest memory copied only
  when it changed (D35);
- the sun's occlusion queries measured on the host (D32);
- DXT1 kept compressed (D33);
- shader translation off the render thread (D34);
- the display gamma ramp applied (D36);
- the render resolution following the screen at any scale (D37, D38).

**Why:**
- **Every item is done.** The last was the A/B against the Xenos path, with both paths in one session.
- **XenosNative is faster at the same resolution.** It uses 38–56 % less of the GPU without
  antialiasing, and holds 60 FPS at 3× where the Xenos path with 2× MSAA drops to 33.
- **No frame over 20 ms at the dock after the load:** 18.4–19.0 ms at most in every run.
- **What remains is polish, not renderer work:** antialiasing of its own, the rest of the game, other
  aspect ratios, a persistent pipeline cache and long sessions.

Gustavo: "Dala por cerrada!" (2026-10-14).

## D40 — Phase 4 starts with antialiasing, aspect ratios and a pipeline cache; temporal upscaling and frame generation become Phase 5 (2026-10-14, Gustavo)

**Decision:**
- **Phase 4 (POTCAWE polish) starts with three items:**
  - XenosNative's own antialiasing, FXAA and SMAA, on the scene before the HUD;
  - any aspect ratio without bars (ultrawide, 16:10, the Steam Deck);
  - a persistent pipeline cache.
  Its other items follow: every level compared with the Xenos path, long sessions, and the known limits
  from Phase 2.
- **The order of work:**
  1. antialiasing, which needs the frame's HUD composite located (the aspect ratio work needs it too);
  2. the pipeline cache, which is self-contained;
  3. aspect ratios, the largest and least certain item: it needs the game's camera, its HUD and its
     menus.
- **A new Phase 5: temporal upscaling and frame generation.** It covers:
  - the motion vectors these need (camera motion first, then moving objects);
  - DLSS / DLAA and FSR 3 as quality options (DiligentCore's SuperResolution module already has DLSS on
    Vulkan);
  - frame generation, to show more than 60 FPS without touching the game's timing.
- **The old Phase 5** (a second game and the library's extraction) **becomes Phase 6.**

**Why:**
- **Gustavo's request** (2026-10-14): "deja lo del DLSS y FrameGen para una Fase 5. De momento
  enfoquémonos en el Antialiasing propio (FXAA, SMAA), la proporción de pantalla sin bandas (ultrawide,
  16:10, Steam Deck) y la caché persistente de pipelines".
- **Temporal techniques need motion vectors,** which a 2007 game does not produce. Making them is
  research of its own, while FXAA and SMAA need only the final image.
- **Upscaling buys little speed here:** XenosNative already takes 3.3 ms at 1440p and 5.85 ms at 4K on
  an RTX 4070 Ti. Their value is image quality (DLAA) and frame rates above 60 (frame generation), both
  after the polish.

## D41 — XenosNative's antialiasing: SMAA or FXAA on the copy of the finished scene, named by the profile (2026-10-14)

**Decision:**
- **Two methods**, chosen at startup by the cvar `xenos_native_antialiasing` (`smaa` by default, `fxaa`,
  `off`), and by POTCAWE's launcher in its Antialiasing row when XenosNative is the renderer:
  - **SMAA 1x**, preset High, from its authors' reference implementation, vendored unchanged in
    `xenos_native/thirdparty/smaa` (iryoku/smaa `71c806a`, MIT). CMake embeds `SMAA.hlsl` as a string
    and it is compiled as GLSL (`SMAA_GLSL_4`) at startup. Three passes: luma edges, blending weights
    with the area and search lookup textures, neighborhood blending.
  - **FXAA**, the SDK's (its Vulkan presenter's normal quality), as one pixel shader that computes the luma
    itself.
- **Where: on the copy of the finished scene.** The game's profile names the Resolve that copies the scene
  after the post-processing and before the HUD (`Profile::scene_resolve_caller`, the call's return
  address); POTCAWE's is `0x824583EC`. Right after that copy, its texture is antialiased in place: a copy
  of it is the input, and the last pass writes the texture. Without a named resolve there is no
  antialiasing.
- **The trace now prints each call's caller** (" from 0x…", the return address), to find such a call in a
  new game.

**Why:**
- **The HUD must stay sharp.** The game's MSAA is not brought over (D31), so the antialiasing works on the
  image. Applied to the front buffer it would blur the HUD and the menus' text. POTCAWE copies the
  finished scene to `0x09B2E000`, then draws the HUD in the same EDRAM, then composites that copy and the
  HUD into the back buffer (traced frame below). The copy is the last point before the HUD.
- **A return address names the point without a game hook.** It identifies the engine's call, it lives in
  the game's profile with its other addresses (rule 1), and the library stays general: a callback would
  need a hook in the game's code for the same information.
- **SMAA is the default.** It smooths edges as well as FXAA with less blur on textures, at a cost of about
  0.15 ms at 2560×1440. FXAA stays as the cheaper choice.
- **The images are gamma-encoded,** which both methods expect.

**Evidence:** `local_docs/07-phase4.md`, runs 156–163:
- **The trace of a frame at the dock** (run 156): the copy to `0x09B2E000` from `0x824583EC` (the scene
  blended with the last frame's copy), then the HUD in its surface, then two full-screen draws: that copy,
  then the HUD texture.
- **Applied once per frame at the dock** (600 times in 600 frames). In the menus it is applied somewhat
  more often (717 in 600 frames), and the menus' text is as sharp as without antialiasing.
- **Edges:** the dock's ropes and railings lose their stair-steps with both methods. FXAA also softens
  the textures; SMAA keeps them.
- **GPU time facing the town:** at 1×, 1.56–1.65 ms off, 1.61–1.72 SMAA, 1.59–1.69 FXAA. At 2×, 3.30 ms
  off (the A/B), 3.46 SMAA, 3.39 FXAA.

**Rejected:**
- **Host MSAA,** rendering the scene's targets with samples. It costs much more GPU (the Xenos path's 2×
  MSAA added 60 % at 2×2), it does nothing for the alpha-tested foliage, and every target, resolve and
  shader with MSAA would have to be handled.
- **Antialiasing the front buffer,** which blurs the HUD.
- **A temporal method (TAA, DLAA):** it needs motion vectors, which is Phase 5 (D40).

## D42 — The shaders, translations and pipelines are kept between runs and prepared at startup (2026-10-14)

**Decision:**
- **A record of what the game used.** XenosNative appends every new guest shader (its microcode), every new
  translation (shader and modification) and every new pipeline (its shaders, their modifications, and the
  fixed-function state without the host shader pointers) to a file per title:
  `<runtime cache directory>/xenos_native/<title id>.pipelines` (`src/storage.cpp`).
  - The file is a versioned header followed by records.
  - New records are written at the end of the frame they appeared in.
  - A record cut short (the process killed while writing) ends the file, and another version starts it
    again.
- **Prepared at the next start.** At the first draw the stored shaders are analyzed (render thread, about
  1.3 ms) and the stored translations queued to the workers. Each stored pipeline is created, up to 64 per
  frame, as soon as its shaders are translated. The draws then find everything ready.
- **DiligentCore's pipeline cache** (Vulkan's `VkPipelineCache`, the driver's binaries) is kept next to it
  (`<title id>.vkcache`). It is given to every pipeline creation, and saved once no new pipeline appeared
  for 600 frames, so not in the middle of a load. Vulkan ignores data from another device or driver.
- **On by default:** the cvar `xenos_native_pipeline_storage`. The game passes the runtime's cache
  directory to `xenos_native::Initialize`.

**Why:**
- **First use still showed.** Since D28 and D34 nothing stalls the frame, but every shader and pipeline
  seen for the first time in a run made its draws wait a few frames. At the dock's load that was about
  1,350–1,600 draws skipped while translating and 570–1,700 while compiling: objects appearing late in
  every session, not only the first.
- **Not depending on the driver's cache.** The plan asked that a new run not depend on the driver's cache,
  which a driver update clears.
- **Translations are recorded on their own, not only through pipelines.** With pipelines only, the second
  and third runs still translated 13 and 6 shaders at the dock's load. Those were draws whose translation
  never led to a pipeline (no target bound, for one), and they were translated again every run.

**Evidence:** `local_docs/07-phase4.md`, runs 164–169. At the dock's load (the 600 frames that contain it):

| Run | Stored before | Translations at the load | Pipelines at the load | Draws skipped (translating + compiling) |
|---|---|---|---|---|
| 164 (pipelines only, empty) | nothing | 93 | 91 | 1,611 + 1,678 |
| 165 | 97 shaders, 112 pipelines | 13 | 4 | 638 + 128 |
| 166 | 117 pipelines | 6 | 8 | 347 + 231 |
| 167 (with translations, empty) | nothing | 93 | 104 | 1,356 + 569 |
| 168 | 97 shaders, 108 translations, 125 pipelines | 0 | 3 | 0 + 6 |
| 169 | 128 pipelines | 0 | 0 | **0 + 0** |

- **The cost of preparing them:** at startup, 47 ms after the first draw to create the 128 pipelines, of
  which 1.3 ms of analyses and 1.5–1.9 ms of creations are on the render thread. The 108 translations
  (about 88 ms) run on the workers while the menus show.
- **The files:** 77 KB of records, and 5.3 MB of pipeline cache.
- **The longest frame of the load is unchanged** (44–53 ms): that is the game's own loading, not
  XenosNative's.

**Rejected:**
- **The SDK's shader storage.** It belongs to the Xenos path's backends: it stores their pipeline
  descriptions and creates their pipelines, which XenosNative does not use.
- **Saving the pipeline cache at exit.** The game may be killed, and a save during play happens only
  after things are quiet.

## D43 — Screens of any aspect ratio are filled: wider 3D views, 2D layers in a 16:9 box (2026-10-14)

**Decision:**
- **The renderer fills the output.** When the game's profile says its hooks widen its cameras
  (`Profile::widens_cameras`) and the output is not the game's aspect ratio, the render scale is per axis
  (D37's `RenderScale` had an x and a y for this). The vertical scale is the one D37 computes from the
  output's height (or the override), the horizontal one follows from the output's aspect ratio, and the
  game's 1280×720 image becomes, for example, 3440×1440 or 1280×800. Neither scale goes below 1.
  - `xenos_native::AspectFactor()` is the result: the output's aspect ratio over the game's, above 1 for a
    wider output and below 1 for a taller one. It is 1 otherwise, and always on the Xenos path.
  - The cvar `xenos_native_fill_screen` (on by default, read at startup) turns it off: the 16:9 image with
    bars, as before.
- **The game widens its 3D views.** A game hook multiplies the tangent of the half angle of every 16:9
  perspective camera by the factor: the width on a wider output (Hor+), the height on a taller one (Vert+).
  It does so before the game builds both the projection and the culling frustum, so its culling follows.
- **2D layers go into a box.** `xenos_native::SetGameAspectBox(bool)` marks the draws that follow as a 2D
  layer laid out for the game's aspect ratio (a HUD, menus, a video). In a box, the draw path maps guest
  pixels to host pixels with the smaller of the two scales on both axes, plus an offset that centers the
  render target's guest area in its host size. That applies to viewports and scissors; clears and resolves
  are not boxed. The game's hooks set the box around its 2D views, and Present clears it.
- **Fill-rate rectangles are opened.** A 3D effect the game clips to a screen rectangle computed for 16:9
  gets the whole viewport on the wider axis (a game hook).
- **POTCAWE** (`src/aspect.cpp`): four midasm hooks.
  - The camera builder's perspective branch (`sub_823288C8`).
  - The view setup, which reads the view's matrix: a square parallel projection is a 2D view.
  - The start of a view's post-processing (box off, since the composite covers the screen).
  - The scissor of a draw's screen rectangle (opened on the wider axis outside 2D views).

**Why:**
- **Gustavo asked for no bars** on ultrawide, 16:10 and the Steam Deck (2026-10-14). His primary monitor is
  3440×1440.
- **The camera is the only reliable place for the 3D views.** The game's own culling then agrees with what
  is drawn. Changing the matrices in shader constants would leave the culling at 16:9 and pop objects at
  the edges. It also could not tell the 3D views from the 2D ones and the shadow maps.
- **The box is the renderer's job, not the camera's.** Narrowing the 2D views' parallel camera
  (`P00 / factor`) was tried first (run 177). The HUD and the menus were right, but the game's text layout
  measures in screen pixels through that camera. It kept the glyphs at their stretched width and dropped
  what no longer fit: the pause menu showed "Reiniciar desde punto de" without "control". In the box, the
  game lays everything out exactly as at 16:9.
- **A centered 16:9 box is the usual treatment** for HUDs, menus and videos on wide screens. Anchoring
  each HUD element to the screen's edges needs per-element knowledge of the game's layout. It remains
  possible later.
- **The rectangle is only an optimization in POTCAWE.** The sun's haze at Port Royal is a large mesh
  clipped to a screen rectangle the game computes for fill rate. At 21:9 the rectangle fell short of the
  mesh, and a vertical seam showed in the sky (RenderDoc pixel history, event 1433: a scissor 2340 pixels
  wide). At 16:9, removing the clipping changes nothing (runs 182, 183).

**Evidence:** `local_docs/07-phase4.md`, runs 170–188.

| Output | Render size | GPU at the dock | Draws per frame | Result |
|---|---|---|---|---|
| 1600×900 (16:9, reference) | 1600×900 | 2.02–2.05 ms | 1,128–1,143 | no change: no fill, no hook active |
| 2560×1080 (21:9) | 2560×1080 | 2.85–2.91 ms | 1,178–1,199 | 3D Hor+ (camera ×1.3333), HUD and menus in a 16:9 box, no seam |
| 1280×800 (16:10) | 1280×800 | 1.75 ms | 1,124–1,147 | 3D Vert+ (×0.9), HUD and menus in a 16:9 box |

- **The wider view draws about 5 % more objects** (the sides). Nothing pops at the edges: the game's
  culling uses the widened frustum.
- **The Xenos path is unchanged** (run 188). The hooks do nothing when `AspectFactor()` is 1.
- **The launcher's render quality row** shows the filled size, for example 3440×1440 on the ultrawide.

**Rejected:**
- **Widening the matrices in the shader constants** (in the renderer): culling stays at 16:9, and the
  views cannot be told apart.
- **Narrowing the 2D views' camera:** the game's text layout drops words (above).
- **Hooking `sub_822FC610` and `sub_82303D60`**, the camera class with the "Projection Angle
  Width/Height" properties. Neither runs in the menus or at the dock (run 171).

## D44 — XenosNative applies the SDK's anisotropic filtering override; POTCAWE defaults to 16x (2026-10-14)

**Decision:**
- **XenosNative honors `anisotropic_override`**, the SDK's cvar, as the SDK's texture caches do. It forces
  the level on textures with mipmaps, linear filtering and no base map, and keeps what the game asks
  elsewhere. The device's maximum caps the result (`textures.cpp`; the sampler cache key already holds
  the level, so a change at run time makes new samplers).
- **POTCAWE defaults to 16x on both paths.** The value is `anisotropic_override = 5` in `potcawe.toml`
  (`src/startup.cpp`), and the launcher has an "Anisotropic filtering" row (16×, 8×, 4× (original), 2×,
  off). That part is a game setting, so it was made in POTCAWERecomp first (`f3b67db`, branch
  `rt-to-texture`, not pushed) and merged here.

**Why:**
- **A parity gap.** XenosNative used only what the game asks for. POTCAWE asks for 4x on few textures (one
  sampler: a texture with 11 mip levels, only in the run that turns toward the sea). At the dock its textures (5 and 8 mip levels)
  are plain trilinear. The SDK forces 4x on those by default (`anisotropic_override = 3`), so on the Xenos
  path the dock's planks kept their grain at an angle, and on XenosNative they blurred to a gray smear.
- **16x costs nothing measurable**, on either path (below). Gustavo asked for 16x if it was cheap.

**Evidence:** `local_docs/07-phase4.md`, runs 189–198 (`tools/gpu_ab.ps1`, the dock, 60 FPS, RTX 4070 Ti).

| Configuration | XenosNative GPU per frame | GPU % | Xenos path GPU % |
|---|---|---|---|
| 2×, what the game asks | 3.46 ms | 28.7 | — |
| 2× (2×2), 4x | 3.50 ms | 28.0 | 51.9 |
| 2× (2×2), 16x | 3.46 ms | 28.1 | 50.4 |
| 3× (3×3), 4x | 6.22 ms | 44.1 | 96.5 |
| 3× (3×3), 16x | 6.22 ms | 44.7 | 96.6 |

- **The planks** (`local_docs/evidence/aniso_compare.png`, the default view enlarged): blurred with what the
  game asks, grain with 4x, slightly sharper far away with 16x. XenosNative at 4x matches the Xenos path at
  4x.

**Rejected:**
- **A XenosNative-only cvar.** It would duplicate the SDK's, and the two paths would need two settings
  for one option.
- **Keeping 4x as the default.** It matches the Xenos path as it was, but 16x is sharper at no measured
  cost. The other launcher options keep the console's behavior by default, and this one is the exception
  (POTCAWERecomp's README says why).

## D45 — The Vulkan pipeline cache is saved on a thread of its own (2026-10-14)

**Decision:** D42's save of DiligentCore's (Vulkan's) pipeline cache runs on a thread of its own:
- the driver's serialization (`GetData`) and the file write leave the render thread;
- the file is written next to the cache and renamed over it, so a process killed while writing leaves the
  last complete cache;
- a save that fails (a pipeline added between `GetData`'s two calls makes it return nothing) is tried again
  600 frames later;
- the log line gives the save's duration.

When it is saved does not change: 600 frames after the last new pipeline.

**Why:**
- **Gustavo noticed short stutters** every few minutes in a session of about 10 minutes (`potcawe_200`,
  3840×2160, 60 FPS).
- **Each one was a save.** The six saves in the session each fall in a 600-frame window whose longest
  frame is 32–83 ms, against 18.4–19 ms in the others. The three longest (78, 81 and 83 ms) are 2–3 minutes
  apart.
- **The cache had grown to 24–25 MB.** D42 measured 5.3 MB. It probably grew with the render scales tried
  since: the translator writes the scale into the shaders (D38), so each scale adds its own binaries.
- **A save follows every few new pipelines** (2–9 when an area shows something new). So in a new area a
  save came about 10 s later, in the middle of play.

**Evidence:** `local_docs/07-phase4.md`, runs 200–202.
- Run 201 started without the records, to provoke saves while playing:
  - five saves, 28–73 ms each on their own thread;
  - the windows after them at 18.4–18.9 ms.
- Run 202 is a normal start with the records:
  - the menus' window at 30.5 ms, as before;
  - the dock at 18.4–19.0 ms, its load at 52 ms.

**Open:** in run 201 (no records, so everything new at the title screen) one frame took 460 ms and the
window averaged 21 ms, against 43–149 ms in D42's runs without records. It came a second after the save had
ended, and the save thread does not touch the render thread. Not investigated yet. It only concerns the
first start, before the records exist.

**Rejected:**
- **Saving less often only.** It would make the stutter rarer, not shorter.
- **Saving at exit.** As in D42: the game may be killed.

## D46 — Phase 5 starts with DLSS before Phase 4 closes; DLSS through DiligentCore's SuperResolution module (2026-10-14)

**Decision:**
- **Phase 5 starts now, with DLSS,** at Gustavo's request. Phase 4's remaining items stay open: every level
  compared with the Xenos path, the hour-long session, and the known limits when a scene needs them.
- **DLSS comes through DiligentCore's SuperResolution module.** That is its NGX provider for Vulkan.
  - **NVIDIA's NGX SDK:** the headers, the loader library and the DLSS runtime `nvngx_dlss.dll` (310.5.3)
    come from DiligentGraphics/DLSS-Headers, which DiligentCore fetches when configuring.
  - **The runtime** is copied next to the game's executable (`xenos_native_copy_runtime`).
  - **Not built in:** DirectSR (D3D12) and FSR 1 (its shaders need the HLSL compiler, which is not built).
- **The build passes the Windows SDK version.** The module enables DLSS only with a Windows SDK of
  10.0.26100 or later, read from `WindowsSDKVersion`, which only Visual Studio's prompts set. XenosNative's
  CMake passes the newest installed SDK that way.
- **The order of work** (`docs/plan.md`, Phase 5):
  1. find DLSS and report it (this entry);
  2. jitter the 3D views;
  3. motion vectors from depth and the camera's matrices;
  4. DLAA (DLSS at the render resolution) as an antialiasing mode;
  5. the upscaling modes;
  6. then FSR and frame generation.
- **Where DLSS goes:** before the game's post-processing, at the start of the view's post-processing (the
  point POTCAWE's hook from D43 already marks). The game's bloom and its blend with the last frame then work
  on a clean image. The 3D views are known from their matrices, and only they are jittered.
- **The cvar:** `xenos_native_antialiasing = dlaa` looks for DLSS and reports it. Until DLAA draws, SMAA is
  used meanwhile.

**Why:**
- **DiligentCore already supports it.** Its module has a DLSS provider on Vulkan, the device extensions
  NGX needs (DiligentCore enables them whenever the GPU has them), and an interface for the inputs:
  color, depth, motion vectors, jitter, exposure and reset.
- **DLAA first:** it needs no second render scale. The upscaling modes need the 3D views rendered smaller
  than the HUD and the output, which XenosNative's single scale (D37) does not do yet.
- **Before post-processing:** that is where DLSS is meant to run, and the game's post-processing starts at
  one known point.

**Evidence:** `local_docs/08-phase5.md`, run 203 (1600×900, RTX 4070 Ti): "NVIDIA DLSS is available: NGX:
DLSS", native resolution supported. The input sizes for that output:
- quality 1067×600;
- balanced 928×522;
- performance 800×450;
- ultra performance 533×300.

"Max quality" (NGX's ultra quality) is not offered and falls back to quality.

**The license:** NVIDIA's RTX SDK license allows distributing the runtime in object form as part of an
application. This repository is private. The runtime is fetched, not committed, so a published repository
would not carry it.

## D47 — DLAA: the main 3D view jittered through its viewport, camera motion vectors, DLSS before the post-processing (2026-10-14)

**Decision:**
- **The game marks its views.** `xenos_native::BeginView(matrix)` starts a view, with its view-projection
  matrix for a 3D view and null otherwise. `xenos_native::EndViewGeometry()` is called where the view's
  post-processing starts. POTCAWE calls both from `src/views.cpp`: the view setup that uploads the matrix,
  and the start of the post-processing, the same points as D43's box.
- **The jitter.** Between the two calls, the draws into targets of the game's output size (the main view's;
  reflections and shadow maps are smaller) are shifted by a sub-pixel offset through their host viewport,
  in host pixels. The offset is a Halton (2, 3) sequence of 64, one per frame. The viewport also gives the
  view's depth range.
- **The motion vectors.** At `EndViewGeometry` a pixel pass computes them from the view's depth, its matrix
  this frame and the last, its depth range (reversed when the near plane is above the far one) and the
  jitter. They follow the camera's motion only.
- **DLSS at the native resolution.** Its preset (K) is chosen by NGX for DLAA. DLSS takes the color, the
  depth (with NGX's inverted-depth flag when reversed), the vectors and the jitter. Its result is copied
  over the color, and the game's post-processing then reads the antialiased image.
  - After NGX records its commands, the command buffer is submitted and DiligentCore's state cache cleared
    (NGX binds its own compute pipelines).
  - DLAA is skipped while an occlusion query is open.
  - History starts again after a frame without the view.
- **`xenos_native_antialiasing = dlaa`** replaces the antialiasing of the finished scene. SMAA is used
  where DLSS is not available. The launcher's antialiasing row with XenosNative offers SMAA, DLAA (NVIDIA
  RTX), FXAA and off; SMAA stays the default.
- **Two DiligentCore patches:**
  - `0003`: DLSS at the output resolution is created with NGX's DLAA quality value;
  - `0004`: NGX's messages are routed to DiligentCore's log when NGX logging is on (NVIDIA's registry
    settings). The minimum level stays off, because at ON NGX writes log files next to the executable.

**Why:**
- **The viewport, not the matrix.** The game builds its matrices on the CPU and the main view shares them
  with its reflection. A sub-pixel shift of the viewport moves the rasterized image exactly, for every draw
  of the view, without knowing which constant is the projection. It also leaves the matrix unjittered for
  the motion vectors.
- **Before the post-processing.** That is where DLSS is meant to run. POTCAWE's post-processing (bloom, a
  blend with the last frame) then works on a stable image.
- **The depth range is the key.** POTCAWE clears depth to 0 and tests `GreaterEqual`: reversed depth, which
  its viewport gives as z from 1 to 0.
  - **What it caused:** the first version read depth as 0 near, 1 far. The motion vectors were noise,
    DLSS took the depth upside down, and the result was blurred (dumps of DLSS's input, vectors and output,
    run 225).
  - **Ruled out on the way:** the jitter's sign (four combinations), a one-frame offset of the jitter, the
    model (preset M or K), the HDR and exposure flags, and jittered draws that re-composite a copy of the
    scene. None changed it (runs 206–224).
  - **With the depth range:** the image is sharp. With the vectors at zero or negated it is softer again
    (runs 226–229): the vectors are right and needed, because POTCAWE's camera moves a little every frame.
- **Why the submission:** DiligentCore does not know what NGX binds. Without clearing its cache the scene
  was black (run 204). Clearing it with commands pending makes DiligentCore warn and loses track of them,
  hence the submission first.

**Evidence:** `local_docs/08-phase5.md`, runs 204–233, and the image dumps.

| Run | 1600×900, the dock | Result |
|---|---|---|
| 204 | first version, no submission | the 3D scene black |
| 205 | submission and cache cleared | correct image, but blurred |
| 206–224 | the experiments above | all blurred, except without jitter |
| 225 | dumps | DLSS's input sharp, its output blurred; the motion vectors noise |
| 226 | the depth range (reversed) | sharp; softer than SMAA only where SMAA keeps the aliasing |
| 228, 229 | vectors at zero, negated | softer: the computed vectors are needed |

| Cost (`gpu_ab`, 60 FPS) | SMAA | DLAA |
|---|---|---|
| 2× (2560×1440) | 28.1 % of the GPU, 70 W | 35.2 %, 85 W (about +1.2 ms per frame) |
| 3× (3840×2160) | 43.9 %, 122 W | 58.8 %, 161 W (about +2.5 ms per frame) |

**The log while DLAA runs:**
- **NGX:** DLSS 310.9.16, from the driver's override (`C:\ProgramData\NVIDIA\NGX\models`), not the
  bundled 310.5.3. Preset K for DLAA.
- **XenosNative's GPU timer** is not reliable with DLAA: the mid-frame submission puts the GPU's idle time
  between the two halves of the frame into the measurement. GPU utilization is the measure.

**Limits:**
- **Objects moving on their own** (characters, animated objects, water) have only the camera's motion
  vectors, so they may ghost or soften while they move. Their vectors need the last frame's transforms per
  draw: a later step.
- **Draws that sample a copy of the scene** at screen positions (POTCAWE's haze, the water) are jittered
  with the rest. That shifts their copied content twice; it showed nothing in the tests.
- **The upscaling modes** are not built: they need the 3D view at a second, lower render scale.

**Rejected:**
- **Jitter in the projection matrix** (a game hook): it needs to know the projection constant, and the
  reflection and the main view share the matrix.
- **DLSS on the finished scene,** where SMAA runs: after the game's post-processing, with a blend of
  the last frame already in it.

## D48 — DLAA: motion vectors of their own for the objects that move on their own (2026-10-14)

**Decision:**
- **Draws matched across frames.** With DLAA, each draw of the main 3D view that writes depth is matched
  with the last frame's. The key is its vertex shader, its first vertex fetch address, its index address
  and type, and its vertex count. Several draws with one key (a mesh drawn in several places) are told
  apart by their constants: the closest of the last frame's is the same object.
- **Moved or not.** A draw moved if its vertex shader's float constants changed, apart from the registers
  the whole view shares. Those are the registers that every draw using them sees with one value, and that
  half of the view's draws or more use. They are found in each frame for the next. In POTCAWE they are
  c0–c3 (the view-projection), c8, c9 and c27.
- **A motion vertex shader per translation.** The translated SPIR-V is patched
  (`spirv::MakeMotionVertexShader`):
  - a new entry point calls the shader's `main` twice;
  - in the first call every load of a float constant reads a second uniform block, the last frame's
    constants (`XeFloatConstantsPrevious`); in the second, this frame's. A select on a private flag
    chooses between the two blocks;
  - the clip-space position of each call goes to two extra outputs, locations 30 and 31.
  It is made on the shader workers, once the draw's own vertex shader is ready.
- **The motion draws.** A draw that moved is kept: its constants of both frames, the system, bool/loop
  and fetch constants, the viewport, the scissor and the index buffer.
  - **When.** It is drawn again at `EndViewGeometry`, after the camera's motion pass and before DLSS.
  - **How.** Its own state, with the depth tested equal to the scene's and not written, no stencil and no
    blending, into the motion vectors. A pixel shader turns the two positions into host pixels.
  - **Result.** Where the draw is what the scene shows, its motion replaces the camera's.
- **Left to the camera's motion:**
  - vertex shaders that sample textures (the motion pipeline binds none);
  - shaders that use the float constants other than through loads;
  - SPIR-V before 1.4.
- **`xenos_native_object_motion`** (default true) turns it off.

**Why:**
- **The draw's own shader, not the game's matrices.** POTCAWE skins its characters on the GPU. Their
  vertex shaders take all 256 constant registers: the bones in c31–c219, the world matrix in c4–c7. Running
  the draw's own vertex shader with the last frame's constants gives each vertex's exact motion, bones
  included, without knowing the game's constant layout. So the pass is a library feature, with nothing
  game-specific.
- **One function, called twice.** Cloning the function would mean telling every operand id from a literal,
  opcode by opcode. The select only rewrites loads. The driver inlines both calls and folds the flag, so
  each call reads one block.
- **Drawn at the end, depth equal.** The translator marks the position invariant and its arithmetic
  NoContraction (for multipass rendering). So the second call rebuilds, bit for bit, the depth the draw
  wrote. Testing equal against the final depth keeps only what the scene shows: what a later draw covered,
  and what alpha test discarded, keep the camera's motion. This needs no second depth target, and the
  targets change once per frame, not twice per moving draw.
- **The shared registers.** With the camera moving, every draw's constants change in c0–c3 and c9 (probe,
  run 236). Without the shared registers, every draw would be a motion draw. With them, about 150 of ~960
  draws are: Jack, the NPCs and animated props, whether the camera moves or not.

**Evidence:** `local_docs/08-phase5.md`, runs 234–245.
- **Constants probe (run 236).**
  - Camera still: 811 of ~1,019 draws per frame unchanged. About 150 changed: the skinned draws (189–191
    registers each, the bones and the world) and about 30 props (c4–c7).
  - Camera moving: every draw differs in c0–c3 and c9.
- **Reprojection test (run 239).** Frame B's color was compared with frame A's, fetched where the motion
  vectors point. Over the 81,006 pixels the objects' motion changed (5.6 %):

  | Vectors | Mean error | Median |
  |---|---|---|
  | zero | 0.093 | 0.045 |
  | camera only | 0.064 | 0.022 |
  | camera and objects | 0.032 | 0.007 |

- **Screenshots (runs 244, 245).** Jack runs toward the camera. With the camera's motion only, his hair
  leaves a trail over the pier and the dreadlocks smear; with the objects' motion they do not
  (`local_docs/evidence/object_motion_dlaa.png`).

| Cost (`gpu_ab`, 60 FPS, the dock) | Camera's motion only | With the objects' motion |
|---|---|---|
| 2× (2560×1440) | 35.5 % of the GPU | 34.9 % |
| 3× (3840×2160) | 59.3 % | 59.3 % |
| Render thread (CPU) | 4.8 ms per frame | 5.5 ms per frame (~150 motion draws) |

**Limits:**
- **Vertex data the CPU rewrites** (CPU skinning, particles in a dynamic buffer) is not followed. With the
  same constants it looks still; at a new address it is a new draw.
- **Not followed:**
  - transparent draws (no depth write), the water among them;
  - objects new this frame;
  - the frame after a history reset.
  All of them keep the camera's motion.
- **The motion pipelines are not in the stored records (D42).** They compile when a moving object first
  shows, so it has the camera's motion for a few frames. DiligentCore's pipeline cache keeps them for the
  next run.
- **A view with many moving objects** costs render thread time in proportion: about 4 µs per motion draw.

**Rejected:**
- **A motion output on every draw** (a second render target on every pipeline): it changes every pipeline
  and every guest pixel shader, and most draws stand still.
- **Comparing world matrices:** the library does not know which constants they are. The shared registers
  come from the data.
- **Cloning the vertex shader's function:** see above.

## D49 — The DLSS modes: the main 3D view at a reduced scale, upscaled before the post-processing (2026-10-14)

**Decision:**
- **The modes.** `xenos_native_antialiasing` takes `dlss_quality`, `dlss_balanced`, `dlss_performance` and
  `dlss_ultra_performance` besides `dlaa`. The launcher's antialiasing row with XenosNative offers them as
  DLSS Quality, Balanced, Performance and Ultra Performance. The input resolution is NGX's recommendation
  for the mode and the output: at 1600×900, 1067×600, 928×522, 800×450 and 533×300; at 3840×2160,
  2560×1440, 2227×1253, 1920×1080 and 1280×720.
- **The reduced targets.** While a 3D view is open (`BeginView` with a matrix, until `EndViewGeometry`), the
  targets of the game's output size get a second host texture at the reduced scale: the input size over
  the guest size, per axis. That view's draws, clears and resolves use it. Every other target (shadow
  maps, the reflection, the post-processing's) keeps the render scale. The same surfaces are used at the
  render scale after the view.
- **Resolves from a reduced target scale** into resolved textures, which stay at the render scale: color
  filtered, depth nearest.
- **At `EndViewGeometry`:**
  - DLSS takes the reduced color, depth and motion vectors, and writes its result into the surface's
    target at the render scale;
  - the view's other reduced targets are copied to theirs: the depth nearest, through a depth-writing pass;
  - if DLSS cannot run (an occlusion query open), the color is copied, filtered.
- **The view's draws:**
  - their viewports and scissors use their target's scale;
  - their samplers take the mip bias `log2(reduced / render scale)` (NVIDIA's guide);
  - the jitter keeps its Halton sequence, with `max(64, 8 × output pixels / input pixels)` phases.
- **The occlusion queries** report their samples at the game's scale from the scale of the phase they began
  in (each query keeps its own).
- **DiligentCore patch `0005`:** `SuperResolutionDesc::OptimizationType`, passed to NGX as the quality value
  when the input is smaller than the output. NGX picks the model (render preset) by it.

**Why:**
- **Resolved textures at one scale.** The translator bakes the render scale into the shaders where they
  revert it (D37, SDK patch 0005): in resolved textures' texel offsets and weights, and in the pixel position
  of parameter generation.
  - With every resolved texture at the render scale, the first stays right for every draw. The resolves
    inside the view (the scene copy and its depth, for the haze and the water) are upscaled on the way.
  - The second (VPOS) would be off by the ratio in a reduced view. No draw at the dock reads it (probe,
    run 248); a one-time warning names it if a game does.
  - So one translation, one pipeline and one stored record still serve every scale.
- **By phase, not by surface.** The scene's surfaces (`0x40243E70`, `0x40243EB0`) are drawn in the view,
  and resolved and drawn again by the post-processing after it (run 248). A second host texture per surface,
  chosen by the phase, keeps both right.
- **The depth is brought back.** The post-processing resolves the scene's depth again after the view (from
  `0x82457ED8`, for its blend with the last frame), so the target at the render scale needs it.
- **The quality value matters.** Without it, NGX created every mode as MaxPerf. With it, NGX picks its
  default model for each mode (DLSS 310: K for Quality and Balanced, M for Performance, L for Ultra
  Performance).

**Evidence:** `local_docs/08-phase5.md`, runs 248–266.
- **The frame (run 248)**, logged by a probe:
  - the reflection view (128²);
  - in the main view, the shadow maps (1024²), then the scene's clear (inside the view), 994 draws, the color
    and depth copies, and 25 more draws;
  - after `EndViewGeometry`, the post-processing's resolves of the scene's depth and color;
  - then the HUD view, which clears its own depth;
  - no draw with parameter generation.
- **Images (runs 249–253, 1600×900):** every mode gives the dock's whole image, haze, water, sun glare and
  HUD as DLAA does. The detail drops gradually down to Ultra Performance.
- **The sun's occlusion query:** its sample counts stay comparable in every mode (92–114 at the game's
  scale). Without the per-query scale, Ultra Performance would report about a tenth of them.

| Cost (`gpu_ab`, 60 FPS, the dock) | 2× (2560×1440) | 3× (3840×2160) |
|---|---|---|
| SMAA | 28.0 %, 70 W | 45.9 %, 122 W |
| DLAA | 36.8 %, 86 W | 60.5 %, 161 W |
| DLSS Quality | 32.2 %, 78 W | 51.4 %, 140 W |
| DLSS Balanced | 31.1 %, 76 W | 49.4 %, 136 W |
| DLSS Performance | 31.3 %, 81 W | 52.2 %, 146 W |
| DLSS Ultra Performance | 29.4 %, 75 W | 46.3 %, 130 W |

- **The saving is moderate.** POTCAWE's own rendering is light (about 6 ms at 3×, D38). Part of it does not
  shrink: the shadow maps, the reflection, the post-processing and the HUD at the output resolution. DLSS
  itself costs more at a larger output.
- **Performance costs more than Balanced:** NGX's default for it is the heavier model M.

**Limits:**
- **Only the main 3D view's output-sized targets are reduced.** The shadow maps stay at the render scale,
  3072² at 3×.
- **The pixel position of parameter generation** is not reverted for the reduced scale (warned once).
- **The scene copy inside the view is upscaled**, so the haze and the water sample it at the render scale
  from data at the reduced one: softer, as everything in the view.
- **The stencil of the reduced depth is not copied** to the target at the render scale. POTCAWE's HUD view
  clears it.

**Rejected:**
- **Resolved textures at the source's scale:** the baked scale would be wrong for the reduced ones.
- **A per-draw scale in the system constants** (a change to SDK patch 0005): not needed while no draw in
  the view reads its pixel position.
- **A shader per scale:** twice the translations and pipelines for the view's shaders, for the same reason
  as above.

## D50 — Resolves of 2_10_10_10_FLOAT targets take the guest format's range; SMAA unbinds its image (2026-10-15)

**Decision:**
- **The range at the resolve.** When a resolve copies a `2_10_10_10_FLOAT` render target, which is
  RGBA16F on the host, the copy first brings each value to what the guest format holds:
  - RGB clamped to the 7e3 range, 0 to 31.875;
  - alpha clamped to 0 to 1 and rounded to its 2 bits.

  The blitter's color sources (texel, MSAA and filtered) apply it when the resolve asks
  (`BlitOptions::float_7e3`).
- **SMAA unbinds the image it antialiases** before copying it and after writing it. The resolve's copy
  leaves the image bound as the render target, and SMAA's `CopyTexture` made DiligentCore unbind it with an
  info message every frame.

**Why:**
- **POTCAWE's journal** (Back), found by Gustavo in his long session: the pages showed the paused scene
  through them, in negative.
- **How the journal is drawn.** The journal is a 3D view drawn into the scene's surface (`2_10_10_10_FLOAT`),
  cleared to alpha 0.627. It is copied to a texture, and the frame's last composite blends it over the
  scene and HUD by that alpha.
- **What went wrong.** The pages' draws leave alpha above 1, which the guest's 2-bit alpha cannot hold. On
  the Xenos path the resolve packs the target into its EDRAM format, which clamps it. XenosNative copied
  the RGBA16F as it was, and the composite's `(1 - alpha)` subtracted the scene from the pages.
- **The SDK's backends do the same.** They draw `2_10_10_10_FLOAT` targets as RGBA16F with unclamped
  outputs (its "host render target path"), and their resolves read through the EDRAM format. Clamping at
  XenosNative's resolve matches what the Xenos path shows. RGB keeps its 16-bit precision (no 7e3 rounding),
  and only its range is the guest's.
- **The message flood** filled 5 MB of log in five minutes of play with SMAA and made the log rotate. It
  is older than D49: the runs that showed none had SMAA off.

**Evidence:** `local_docs/07-phase4.md`, runs 267–277.
- **The page textures are right:** dumps of the page's composition and of its 1024×512 target, before
  their resolve, show the parchment, the map and the text, nothing else.
- **The trace of the journal frame:**
  - the two pages composed and resolved;
  - the reflection, the shadows, the scene, the post-processing and the HUD;
  - the journal view (clear alpha 0.627, 46 draws, resolved as `k_16_16_16_16_EXPAND`);
  - the final composite.
- **After the change:** the journal matches the Xenos path. The dock with SMAA and with DLSS Quality
  differs from before only by run-to-run noise. No DiligentCore message with SMAA.

**Limits:**
- **Draws still blend with the unclamped values inside the target,** as on the SDK's host render target
  path. A draw whose result depends on alpha clamped before blending would still differ from the console,
  on both paths.
- **Other formats whose range the host format exceeds** (`16_16` and `16_16_16_16`, fixed point from -32 to
  32) are not brought to their range at the resolve. None has shown a problem.

## D51 — Resolves into cube textures (2026-10-15)

**Decision:**
- **The resolve.** A resolve whose destination is a cube texture writes one face: the call's `slice`
  argument. The face goes to that slice of a host cube texture, a six-slice 2D array created as a cube.
  The destination's size is decoded as a 2D texture's: width and height, and a stack depth of 6.
- **The registry.** Resolved textures are keyed by cube or not as well, and a lookup asks for one kind:
  - a cube fetch is given the newest cube texture resolved to its address, through its cube view;
  - a flat fetch is given the newest texture of the other kind, through its 2D array view.

  Presenting and the guest texture cache's "already resolved" check still take the newest of either kind.
- **Still skipped:** resolves into 3D textures. A 3D texture's size is encoded differently.

**Why:**
- **Gustavo's long session** (run 278) met a cube in an area of level 3 (01:54–02:00). There the game
  renders a 256×256 target (`k_32_FLOAT`) and resolves it into the six faces of a cube texture every frame,
  likely a point light's shadow map. XenosNative skipped all six resolves, so whatever sampled the cube got
  no data.
- **The face order** is the same in D3D and Vulkan (+X, −X, +Y, −Y, +Z, −Z). Cubes loaded from guest memory
  already reach the translated shaders as host cubes in that order.

**Evidence:**
- At the dock (run 279) nothing changed. The comparison against the last run differs only by an NPC that
  walked through the view, and there is no warning.
- The cube's area has not been checked yet: Gustavo is to compare it with the Xenos path.

**Limits:**
- **Resolves into 3D textures** are still skipped (logged once).
- **A cube texture is not presented.** A front buffer is never one.

## D52 — Unused render targets and resolved textures are freed after a minute; the pipeline cache is saved at most every 5 minutes (2026-10-15)

**Decision:**
- **Freeing.** Every host render target and resolved texture records the last frame it was used:
  - a render target when it is drawn to, cleared or resolved from;
  - a resolved texture when it is resolved to, bound to a draw or presented.

  Every 600 frames, those unused for 3600 frames (a minute at 60 FPS) are freed, and the log says how many
  and how much. A later use creates them again. Entries without a texture (an unsupported format) stay, so
  their warning is not repeated.
- **The pipeline cache.** It is saved 10 s after new pipelines, as in D45, and then at most every
  5 minutes. A failed save is tried again 10 s later. What is not saved yet is in the pipeline records
  (D42), compiled again at the next start.

**Why:**
- **Gustavo's long session** (run 278, 54 minutes, levels 1 to 3, 3840×2160).
  - **Nothing freed these.** Resolved textures grew from 44 to 101 (about 470 MB at 3×) and render targets
    from 12 to 19 (about 200 MB). New areas bring surfaces and resolve destinations of their own: the
    journal's page textures are at a new address in each level, 18 MB each at 3×.
  - **About 50 pipeline cache saves** of 32–43 MB were written while new areas brought pipelines every few
    seconds: some 2 GB. They were harmless to the frame rate (D45).
- **A minute is long enough.** What the game samples or presents stays used every frame. What it resolves
  only now and then (the journal's pages, a cube map) is resolved again before it is sampled.

**Evidence:** `local_docs/07-phase4.md`, run 280.
- The journal was opened, closed for 80 s and opened again. A minute after closing, 2 render targets
  (9 MB) and 8 resolved textures (6 MB) were freed.
- On reopening they were created again and the journal was right; the dock after it was right too.
- The pipeline cache was saved right after the first new pipelines.

**Limits:**
- **Device memory still grew in the session:** 1.42 GB after the first load, 2.16 GB at the end, 65 pages
  of DiligentCore's memory manager created and 6 freed.
  - The targets explain only part of it. The guest textures the SDK's cache keeps stay at about 383 MB,
    while 21 GB of them were loaded over the session.
  - Two possible causes, not measured yet:
    - fragmentation of the memory manager's pages;
    - textures the SDK's cache freed but that the pipelines' resource bindings still reference until those
      pipelines draw again.
- **A process killed between saves** loses the unsaved pipelines' binaries, not their records.

## D53 — The DLSS modes leave the launcher: experimental, from potcawe_options.toml only (2026-10-15)

**Decision:**
- **The launcher's antialiasing row** with XenosNative offers SMAA, DLAA (NVIDIA RTX), FXAA and off. DLSS
  Quality, Balanced, Performance and Ultra Performance (D49) are no longer in it.
- **`xenos_native_antialiasing` still takes the four DLSS values**, written by hand in
  `potcawe_options.toml`:
  - the file says so, in a comment the launcher writes above the key: experimental, for testing only, not
    finished;
  - when the file names one, the row shows it last, as "DLSS Quality (experimental)" (the word in the
    launcher's five languages), so that saving keeps it;
  - the cvar's description and the renderer's log line call them experimental.
- **Merged from POTCAWERecomp** (`b782265`): the launcher's Save writes the options at once and keeps the
  window open, its button reading "Saved" for a moment.

**Why:**
- **Gustavo's call:** the modes are not finished.
  - The image is right, but the saving against DLAA is moderate (D49) and Performance costs more than
    Balanced.
  - The resolution choices are being redesigned ("internal resolution").
- **Keeping them reachable** lets them be tested without a launcher that silently replaces them: before
  this change, an unknown value in the file became SMAA at the next save.

**Evidence:** a test copy of the launcher, in a folder of its own with a test options file (Gustavo's
launcher was open):
- with `dlss_quality`, the row shows five entries, "DLSS Quality (experimental)" selected, and Save keeps
  `dlss_quality`, the window staying open;
- with `dlaa`, four entries, and Save keeps `dlaa`.

## D54 — The launcher chooses XenosNative's image format and internal resolution (2026-10-15)

**Decision:**
- **The internal resolution row.** "Render quality" is now "Internal resolution" (made in POTCAWERecomp,
  `594be5e`, and merged). With XenosNative it is no longer disabled:
  - "Automatic", the screen's or the window's size as before;
  - then the usual heights below it (2160, 1800, 1440, 1080, 900, 720), down to the lowest the image
    allows: 720 lines, or 800 for an output narrower than 16:9, where the width keeps at least 1280;
  - nothing above the output (Gustavo: no supersampling);
  - a height the options file names is offered as well when it is in range. A height no longer offered
    (another monitor, another window size) becomes automatic.
- **A new "Image format" row**, enabled with XenosNative when the screen or the window is not 16:9: "Fill
  the screen" (D43) or "16:9 with bars". Otherwise it shows "16:9", disabled; for Xenos, "16:9 with bars".
- **The internal resolution follows the format.** Its widths are computed as the renderer computes them, by
  `NativeRenderSize(output, fill, height)`:
  - on a 3440×1440 screen, filling: 3440×1440, 2580×1080, 2150×900 and 1720×720;
  - with bars: 2560×1440, 1920×1080, 1600×900 and 1280×720.
- **The same in a window**, relative to the window's size.
- **The options file:** the launcher writes `xenos_native_fill_screen` and `xenos_native_resolution_scale`
  (the height over 720; 0 for automatic), with a comment saying so. The renderer already took both (D38,
  D43), and needs no change.

**Why:**
- **Gustavo's request.** A 4K screen should be able to render at 1440p. His ultrawide should be able to show
  the game at 2560×1440, which is a 16:9 image with bars: the image format and the internal resolution are
  two choices, hence two rows (his choice among three proposals).
- **Heights, not percentages.** They name the resolutions people know (1440p, 1080p), and give the exact
  1:1 case: 2560×1440 with bars on a 3440×1440 screen is not scaled at all.

**Evidence:** `local_docs/07-phase4.md`, runs 281 and 282, and a test copy of the launcher (Gustavo's was
open):
- **The rows** for Gustavo's 3440×1440 monitor, filling and with bars; for a 1600×900 window (format
  disabled); and for Xenos. Selecting 2150×900 saves `xenos_native_resolution_scale = 1.25`; with bars and
  1.5, 1920×1080 is selected.
- **The renderer in a 1600×1000 window:**
  - with bars and 1.25, it renders 1600×900 with bars above and below;
  - filling and 1.111111, 1280×800, the lowest for 16:10, as the launcher offers it.

**Limits:**
- **A lower internal resolution is scaled to the screen with a bilinear filter**, the HUD included (the game
  composes it into the same image): softer text. A sharpening filter could come later.
- **Outputs that are not 16:9 need `Profile::widens_cameras`** to fill (D43). Without it, the format row is
  only a label.

## D55 — Pipelines not drawn for 10 s let go of their textures; device memory in the log (2026-10-15)

**Decision:**
- **Idle pipelines let go of their textures.**
  - Every pipeline records the frame it last drew in.
  - Every 600 frames, the pipelines not drawn in those 600 frames set their texture variables to null.
    This happens at the end of the frame, after the object motion draws, which commit the frame's bindings
    again (D48).
  - Nothing needs those bindings again: every draw sets all of its pipeline's textures before it commits
    them.
  - The log says how many pipelines let go, and how many textures only they held were freed, with their
    size (watched with weak pointers through the reset).
- **Device memory in the log.**
  - DiligentCore patch `0006` adds `IRenderDeviceVk::GetMemoryUsage`. It reports what the device's global
    memory manager has in use and in its pages, device-local and host-visible, and the page count.
  - Every 600 frames the renderer logs it next to what XenosNative knows it holds: guest textures, render
    targets and resolved textures.
- **Texture sizes count mips and compressed blocks** (`TextureBytes`, from DiligentCore's mip level
  properties). Render targets and resolved textures have one mip, so D52's figures do not change.

**Why:**
- **The long session's growth** (run 278, D52's limits): 1.42 → 2.16 GB.
  - That figure was the memory manager's pages, not what is in them. A page is freed only when it is empty,
    so the pages follow the highest use.
  - **The parts at the end, at 3840×2160:**
    - guest textures at the SDK cache's soft limit, about 383 MB (`texture_cache_memory_limit_soft`, 384 MB,
      the same budget as the Xenos path);
    - resolved textures never freed, about 470 MB (D52 frees them now);
    - render targets, about 200 MB;
    - the fixed part: the 512 MB guest memory mirror, the 32 MB converted index buffer, and the output-size
      textures of the gamma ramp and the antialiasing.
  - **The rest could not be told apart in that log:** partly empty pages, or textures still held.
- **A resource binding holds its views, and a view holds its texture.**
  - In DiligentCore, a texture's default view shares the texture's reference counters, and any other view
    holds the texture.
  - So a pipeline that is not drawn again keeps the textures of its last draw alive. The SDK's texture
    cache may have evicted them, or D52 freed them: their memory stays taken while the game is elsewhere,
    and in a new level that is for good.

**Evidence:** `local_docs/07-phase4.md`, runs 283–287. All at the dock, in a 1600×900 window, turning the
camera for 3–8 minutes:
- **Default limits (283):** flat.
  - 851 MB in use in 880 MB of pages (28 pages);
  - of it: guest textures 142 MB, render targets 41 MB, resolved textures 64 MB, and about 604 MB fixed.
- **The SDK's cache evicting hard** (soft limit 64 MB, 2 s; runs 284, 285 and 287):
  - the guest textures swing between 74 and 128 MB, and the memory in use follows them;
  - the pages stay at 864–928 MB: no growth, and little fragmentation.
- **The journal (286):** opened, closed for 80 s, opened again.
  - Its pipelines let go of their textures once it closed.
  - A minute later D52 freed 2 render targets (9 MB) and 8 resolved textures (6 MB), and the memory in
    use dropped by those 15 MB (865 → 850 MB).
  - Reopened, it was right.
- **What the release frees by itself (287, the cache evicting hard):**
  - 16 textures (2 MB) of the menus' pipelines when the dock loaded;
  - then 0–10 textures (up to 1 MB) every 10 s at the dock.

  At the default limits (286) none: the SDK's cache still held them.

**Limits:**
- **At the dock few textures were held.** The release matters where the game leaves an area for good: a
  new level, which the automated drivers cannot reach. Gustavo's next long session will show it in the new
  log lines.
- **Partly empty pages are not compacted.** DiligentCore frees a page only when it is empty; at the dock
  the pages exceed the use by 30–100 MB.
- **The guest textures may still take up to the SDK cache's limits**: 384 MB soft, 768 MB hard, as on the
  Xenos path.

## D56 — XenosNative is POTCAWE's default renderer; the Xenos path stays as a choice and as the fallback (2026-10-15)

**Decision:**
- **POTCAWE draws with XenosNative by default.**
  - `src/startup.cpp` writes `xenos_native = true` into `potcawe.toml`. An existing file that lacks the key
    gets it appended, with its comment, as with every default there.
  - The launcher selects XenosNative when no file names a renderer.
  - The launcher no longer marks it "(experimental)". Its hint now offers Xenos for when something looks
    wrong, in the five languages.
  - Without `vulkan-1.dll` the launcher offers only Xenos, as before.
  - The library keeps `xenos_native` off: a game turns it on in its own configuration once it is ready.
- **The Xenos path stays**, through the launcher's Renderer row or `xenos_native = false`.
- **A fallback when XenosNative cannot start.**
  - XenosNative takes the window from the SDK's presenter before it creates its device.
  - If the device, the blitter or the switch that turns host rendering off fails, it now releases what it
    created and gives the window back to the SDK's presenter (`IGraphicsSystem::presenter()`). The Xenos
    path then draws.
  - Before, the window was left without a presenter.
- **Anchoring the HUD to the screen's edges moves to a later phase.** It means anchoring HUD elements to
  the screen's edges at wide aspect ratios, where the 2D layers are now drawn in a centered 16:9 box (D43).
  Gustavo's call; `plan.md`, "Later".

**Why:**
- **Gustavo's call:** Phase 4's exit question, "make XenosNative the default for POTCAWE, or keep it
  optional".
- **Performance:** at the same resolution without antialiasing, XenosNative uses 38–56 % less of the GPU
  (D39). At 3× it holds 60 FPS where the Xenos path with 2× MSAA drops to 33.
- **Features the Xenos path does not have:**
  - any internal resolution (D37, D54) and any aspect ratio (D43);
  - SMAA or FXAA (D41), and NVIDIA DLAA (D47);
  - a persistent pipeline cache (D42).
- **Four long sessions** through the first levels (runs 278, 288 and 291), the last one 64 minutes without
  any problem:
  - the memory in use stays bounded (D52, D55);
  - 60 FPS;
  - no message from the renderer.

  The only crash, in run 288, was the game's: the setjmp/longjmp fix.

**Evidence:** `local_docs/07-phase4.md`, run 292 and a clean copy.
- **The defaults, from an empty folder:** the exe, the launcher and their DLLs, with no toml file.
  - The launcher shows "Renderizador: XenosNative", SMAA and Vulkan, and the new hint.
  - The game logs `xenos_native=true` and `gpu_backend=vulkan`, renders with SMAA, and its new
    `potcawe.toml` ends with `xenos_native = true`.
- **An existing `potcawe.toml`** (the build's) got the key appended with its comment.
- **The fallback (run 292):** a temporary probe made the start fail after XenosNative had created its
  device. The log says "no host device; the Xenos path draws", the SDK's presenter creates its swap chain
  again, and the menus and the dock are drawn by the Xenos path at 60 FPS. The probe was removed.

**Limits:**
- **Not every level has been compared side by side with the Xenos path** (Phase 4's remaining item).
  Gustavo has played the first levels on XenosNative without finding a difference.
- **The fallback covers XenosNative's own start, not a machine without Vulkan.** With XenosNative on, the
  game runs the SDK's Vulkan backend (D27), which then has to work too. The launcher offers XenosNative
  only where `vulkan-1.dll` exists.
- **The known limits from Phase 2 stand** (`plan.md`).

## D57 — Phase 4 closed; its open checks move to "Later" (2026-10-15, Gustavo)

**Decision:** Phase 4 (POTCAWE polish) is closed. Phase 5 (temporal techniques) continues. Four checks were
not done as written, and move to the plan's "Later" section, to be done when a scene needs them or a
difference is reported:
- **Every level compared side by side with the Xenos path.** Gustavo played the first levels on
  XenosNative in four long sessions without seeing a difference. What those sessions found was fixed: the
  journal (D50), a cube map (D51), and the memory (D52, D55). The script error was the game's: the
  setjmp/longjmp fix.
- **The known limits from Phase 2:** partial clears, signed formats with separate data, 1_5_5_5 and
  DXT3A_AS_1_1_1_1, and resolves into 3D textures. Only the cube resolves were met (D51).
- **Other levels and the cutscenes at 21:9.** D43 was checked in the menus, the dock and the pause menu.
  The long sessions ran at 3840×2160 (16:9).
- **HUD elements anchored to the screen's edges**, already moved there by D56.

**What Phase 4 changed:**
- **Antialiasing:**
  - its own: SMAA (the default) or FXAA on the finished scene (D41);
  - NVIDIA DLAA (D47, from Phase 5).
- **A persistent pipeline cache** (D42): saved on a thread of its own (D45), and at most every 5 minutes
  (D52).
- **Any aspect ratio** without bars (D43).
- **Anisotropic filtering** at 16x (D44).
- **The launcher:**
  - the image format and the internal resolution (D54);
  - the DLSS modes made experimental (D53).
- **Long sessions:**
  - resolves of 2_10_10_10_FLOAT targets (D50) and into cube textures (D51);
  - unused targets freed (D52);
  - idle pipelines' textures released, and device memory in the log (D55).
- **XenosNative is POTCAWE's default renderer**, with a fallback to the Xenos path (D56).

**Why:**
- **The hour-long session is done:** 64 minutes with no problem, the memory in use bounded, 60 FPS, and no
  message from the renderer (run 291).
- **XenosNative is the default** (D56).
- **What remains are checks,** not known problems.

Gustavo: "Demos por cerrada la Fase 4." (2026-10-15).

## D58 — XenosNative becomes NativeXRenderer, a public project in a repository of its own (2026-10-15, Gustavo)

**Decision:**
- **The name.** XenosNative is now **NativeXRenderer**.
  - The identifiers are the name in snake_case, as D8 did: the folder, CMake target, namespace and include
    path `native_x_renderer`, the cvars `native_x_renderer` and `native_x_renderer_*`, and the log prefix
    `[native_x_renderer]`.
  - The submodules' branches are `native-x-renderer`.
  - POTCAWE's side follows: `src/native_x_renderer_potcawe.cpp` and `docs/native-x-renderer-potcawe.md`.
  - The trace reader is `tools/frame_trace.py`, and `ppc_index.py`'s variable is `PPC_INDEX`.
- **The decision log keeps the old name** in D1–D57, as its rule says (old entries are not rewritten). Read
  `XenosNative` there as NativeXRenderer, and `xenos_native` as `native_x_renderer`.
- **Not renamed:**
  - "the Xenos path", which is the SDK's emulation of the Xbox 360's GPU, Xenos;
  - the pipeline storage's internal magic (`XNPS`).
- **The project is public,** in a repository of its own (`ElGuslml/NativeXRenderer`), with DiligentCore as
  its own submodule. POTCAWE uses it as a submodule. Its history is kept: 49 commits, split out of this
  repository with `git subtree split` before the rename. This brings forward the extraction that Phase 6
  planned.
- **POTCAWE's first release** is published on the public POTCAWERecomp repository, built from public
  sources.

**Why:**
- **Gustavo's call: no "Xenos" in the name,** to avoid confusion with the SDK's Xenos emulation and with
  other projects. XenosRecomp, the Xbox 360 shader recompiler of Unleashed Recompiled, is one.
- **Public, so that the release can be built from the published sources.**

**What changes for a user:**
- The old keys in `potcawe_options.toml` (`xenos_native*`) are no longer read. The launcher writes the new
  ones at its next Save, and until then the defaults apply: NativeXRenderer, SMAA, filling the screen,
  automatic resolution.
- The pipeline storage moves to `userdata/cache/native_x_renderer/`. It is prepared again once, at the first
  run.

## D59 — GRAW is the second game; the profile describes what changes between XDK versions (2026-10-15, Gustavo)

**Decision:**
- **GRAW goes second, then Kameo,** as Phase 6 planned. Gustavo first asked for Kameo (XDK 2.0.2099), then
  chose to follow the plan.
- **The profile describes what NativeXRenderer had taken from POTCAWE's XDK (5426).** GRAW's XDK (2417)
  differs in the device and in the resource objects:
  - **The dirty masks** (`DeviceLayout`): `dirty_masks`, six masks from one offset, becomes the three masks
    the state tracker reads, each with its offset (VS constants, PS constants, fetch slots), and
    `fetch_dirty_slot0_bit`, the bit of fetch slot 0. POTCAWE: `+0`, `+8`, `+24`, bit 31. GRAW: `+16`,
    `+24`, `+32`, bit 63.
  - **The resource objects** (`ObjectLayout`, new in `Profile`): a texture's fetch constant, a surface's
    RB_SURFACE_INFO, its color or depth info and its size (a u32 with two bit fields), a buffer's address
    and size. They were constants in `targets.cpp`, `renderer.cpp` and `trace.cpp`.
  - **An incomplete profile turns a feature off.** The observer and the renderer check that the profile has
    what they read; if not, they log what is missing, and the Xenos path draws.
- **Inline draws the game fills itself.** New flags in `calls.inc`: `kInlineBegin` for BeginVertices and
  the new `BeginIndexedVertices`, `kInlineEnd` for EndVertices, which is now the draw (`kDraw`). The begin is
  tracked as an ordinary call (its flush commits the state and the programs) and keeps its dirty masks for
  the end, which reads the fetch constant and the draw packet the begin left after the write pointer.
- **Two state tracker rules, generalized:**
  - a fetch dword that a draw's own packets write with the shadow's value comes from the shadow: the
    override from an earlier packet ends there;
  - a segment change inside another one (the kick calling the new-segment function) reads nothing.
- Interface version 0.5 (`kVersionMinor`). POTCAWE's profile names the masks and its object layout, which
  were the library's constants.

**Why:**
- **The masks.** In XDK 2417 the fetch slots are the high half of the third mask, slot s in bit 63 − s;
  the library read the low half of the fourth (POTCAWE). The first observer run on GRAW gave 78.5 % of the
  draws matching.
- **The objects.** A surface's info is at `+48`/`+52` in GRAW, `+24`/`+28` in POTCAWE, and its size is
  encoded differently; a texture's fetch constant is at `+16`, not `+28`. The renderer would have read wrong
  surfaces and front buffers.
- **Inline draws.** GRAW's engine calls BeginVertices, BeginIndexedVertices and EndVertices itself (7 per
  frame in training: the present's quads and particles). POTCAWE only reaches BeginVertices from
  DrawVerticesUP, so a draw at BeginVertices' return never mattered there. In GRAW it saw no draw packet,
  and taking only the end missed the programs the begin's flush loaded.
- **The fetch rule.** GRAW's SetStreamSource records the stream only; the draw's flush writes the vertex
  fetch constant into the shadow and sets its dirty bit after the tracker read the masks. The override an
  inline draw's packets left on slot 31 survived every later draw: 1346 mismatches on vertex fetch 95.
- **The segment rule.** GRAW's kick writes the segment's fence and leaves a submission record past the
  submitted range before it calls the new-segment function. Reading those as packets made the scan stop
  (or misparse) in the middle of draws, Present and BeginTiling.

**Results:**
- **GRAW, training mission** (`tools/nav_training.ps1`, frames 2100–2102): 3888 of 3888 draw calls match
  the rebuilt state (100 %), no call read incompletely, no program, register, constant or fetch mismatch.
  The 95 draw packets per frame without a call are the library's own (clears, resolves,
  SetShaderGPRAllocation's one-point draws).
- **POTCAWE, Port Royal dock**: 1132 of 1132 (100 %), as before; with NativeXRenderer drawing, the same
  image at 60 FPS.

**Revisit if:** a third XDK needs another mask (the bool and loop constants, the register groups): the
tracker reads them from the shadow at every draw today, so it has not needed their masks.

## D60 — A tiled pass is drawn once, at the size of all its tiles, without the game's MSAA (2026-10-16)

**Decision:**
- **A tiled pass** (BeginTiling…EndTiling) is drawn once into host targets of the size its tiles cover
  together. BeginTiling's rectangles (D3DRECTs in the whole image's coordinates) give that size; every
  surface bound inside the bracket gets a host target at least that large. Each tile's resolve copies its
  own rectangle from there, so the per-tile resolves need no merging.
- **Host render targets have one sample**, whatever MSAA the guest surface has (D31: the game's MSAA is not
  brought over). Each draw shows the translated shaders a surface without MSAA (RB_SURFACE_INFO's MSAA field
  cleared for the draw): alpha to coverage dithers as it does at 1× on the console, and no interpolator is
  centroid.
- An EndTiling that resolves into a texture is logged once and not supported (no game has one yet).
- **The SDK's shader storage is turned off** (`store_shaders = false`) when NativeXRenderer draws: it holds
  the Xenos path's pipelines, and the runtime creates them all before the game's first instruction.

**Why:**
- GRAW renders its scene in three tiles of 1280×256 with 4× MSAA (`2_10_10_10_FLOAT`). The library drew the
  pass once at the surface's size, so only the top 256 rows would show (POTCAWE's D25, with its 2× MSAA).
  POTCAWE avoided it with its own hooks, which turn its MSAA off and leave one tile; the tiles' size makes that
  unnecessary for any game.
- GRAW resolves each tile with its rectangle and a destination point at the tile's corner (the engine's
  `sub_821959F8`), as POTCAWE does: copying each rectangle from one full-size target rebuilds the image.
- With one sample per pixel the shaders must not compute coverage for four.
- GRAW waited more than 14 s at startup while the runtime created 400 Vulkan pipelines of the Xenos path's
  `fsi` mode, which NativeXRenderer never uses.

**Results:** GRAW's training mission (`tools/nav_training.ps1`, 1280×720): the three bands form one image with
no seam; 1272–1346 draws per frame, all drawn; 60 FPS, 1.7–1.8 ms of GPU time per frame. The game starts in
about a second. Evidence: GRAWRecomp `local_docs/03-native-x-renderer-first-frames.md`.

**Revisit if:** a game reads MSAA samples itself, or host MSAA becomes one of NativeXRenderer's antialiasing
choices.

## D61 — Only device calls, and what they call, reach the state tracker and the renderer (2026-10-16)

**Decision:** whether a call goes to the state tracker and the renderer is decided per thread, at its
outermost call: a device call (first argument the device) or a call that writes into the device's command
buffer (`kPackets`) does, with every call nested in it. Other outermost calls (the resource Lock and Unlock,
the cache flush) only reach the trace.

**Why:**
- GRAW locks and unlocks vertex and index buffers from another thread (the engine's `sub_821A1000`), while
  the render thread is inside a D3D call. The tracker pushed an inactive entry for every call onto its call
  stack, one `std::vector` for all threads: two threads pushing and popping at once corrupted the heap. The
  renderer's record of the outermost call's arguments was overwritten too.
- The crashes had many faces, all within seconds of the first frame: heap corruption found by SPIRV-Cross and
  the SPIR-V builder on the shader workers, an access violation in the runtime's `WaitMultiple`, a packet scan
  of unmapped memory, and the tracker's own stack. 6 runs in 7 crashed, with and without D60's changes.
- On one thread nothing changes: neither the tracker nor the renderer used those calls.

**Results:** 3 runs of 45 s with no crash, then the training mission (D60's results).

**Revisit if:** a game makes device calls from two threads; the tracker assumes one thread at a time inside the
device, which the XDK requires anyway.

## D62 — The occlusion query pool holds GRAW's queries; a frame has a budget (2026-10-16)

**Decision:**
- DiligentCore's occlusion query pool has 4096 slots (its default is 128).
- A frame begins at most 2048 host queries. Past that, a guest query gets none, and the command processor
  answers it with its address's latest count.
- At most 1024 queries wait for their results (32 before). A query dropped from the wait, or abandoned, is
  kept for reuse instead of destroyed.
- The log reports the most queries begun in a frame and the ones over the budget, and lists at most 8
  addresses.

**Why:**
- GRAW begins up to 367 occlusion queries in a frame, for 300–370 addresses (POTCAWE: two).
- DiligentCore takes a pool slot at each begin and gets the slots back only when the command buffer is
  submitted, at Present. With 128 the pool ran out in the middle of a frame; the query had no slot, and
  reading its result crashed (`QueryVkImpl::GetData`).
- With 32 waiting, the results of all but the last 32 queries of each frame were dropped, and those addresses
  would have answered 0 samples: not visible.
- The queries alive (at most 1025) and the slots a frame takes (at most 2048) fit in the pool together.

**Results:** GRAW's training mission: 31095 queries in 600 frames, 367 at most in a frame, none over the budget,
results for 367 addresses, no errors.

**Revisit if:** a game begins more than 2048 queries in a frame.

## D63 — GRAW's false colors: cube maps sampled with gradients on NVIDIA; fixed in the SDK, not with "if blocks" (2026-10-16, Gustavo)

**Decision:**
- **The SDK's SPIR-V translator samples cube maps at a LOD it computes** (shared SDK patch 0021, in the games'
  `patches/`, since the SDK's own Vulkan path needs it too): `log2(max(|ddx|, |ddy|) * width / 2)` from the
  gradients of the direction, which include the LOD bias as a scale, sampled with an explicit LOD instead of
  the gradients. The bias scale's LOD is clamped to ±32.
- **The "if blocks" mode** that the plan's risk proposed for the translator's `loop { switch (pc) }` was
  written and tried at Gustavo's request, and dropped: it changed the false colors without removing them,
  and the switch turned out not to be their cause. Its diff is kept in GRAWRecomp's
  `local_docs/evidence/03_first_frames/`.

**Why:**
- In a RenderDoc capture of GRAW, the shader debugger computes the right color for a green pixel from the
  same SPIR-V and inputs. Replacing the draw's pixel shader with patched SPIR-V and reading the GPU's
  intermediate values (GRAWRecomp `local_docs/03`) showed every value right but one: the cube map sample of
  the ambient light, garbage in the first pixel of each 2×2 quad (negative values from an RGBA16 UNORM
  texture). It stays garbage with the gradients scaled by 1, and becomes right with an explicit LOD.
- The guest asks for LOD 150 (the cube's smallest mip) through `setTexLOD`; the translator applies it as a
  gradient scale, 2^150, which is infinite: zero derivatives became NaN gradients.
- The Xenos path's Vulkan `fbo` mode showed the same false colors in GRAW; with the patch it draws the
  training mission with the D3D12 path's colors. NativeXRenderer translates with the same code.

**Results:** GRAW's training mission with NativeXRenderer has the Xenos path's colors (no green surfaces, no
dot pattern but the fence's alpha-to-coverage dither); POTCAWE's dock is unchanged.

**Revisit if:** a driver gets cube map gradients right (anisotropic filtering then comes back to cube maps),
or a game's cube coordinates are unnormalized (the LOD assumes the face spans 2 units).

## D64 — A depth resolve read as k_8_8_8_8 binds its depth and stencil words (2026-10-16)

**Decision:**
- A resolve of a depth-stencil surface into a `k_24_8` or `k_24_8_FLOAT` texture writes, in the guest's
  memory, 32-bit words: the depth in bits 8–31 (float24 for D24FS8, unorm24 for D24S8) and the stencil in
  0–7. When a fetch reads that texture's address as `k_8_8_8_8`, NativeXRenderer binds those words as an RGBA8
  texture (R the stencil, G, B, A the depth's bytes, low first) instead of the resolve's depth (R32_FLOAT).
- The words are written on demand: the first such fetch marks the resolved texture, and from then on every
  depth resolve into it also packs the host depth and stencil into the words (a blit,
  `Blitter::Source::kDepthStencilPacked`, through a stencil view of the depth target). Until then the fetch
  gets zero words (no stencil). Depth resolves nobody reads that way (shadow maps) cost nothing more.
- Other reinterpretations of a resolve (another format than the one resolved to) are not handled yet.

**Why:** GRAW marks its objective in the stencil, resolves the depth-stencil surface to memory as
`k_24_8_FLOAT` and reads that memory as `k_8_8_8_8` to get the stencil, whose edges a full-screen pass
draws in yellow: the objective outline, and through the same mask, whether the reticle shows the objective's
arrow. The resolve registry found the texture by address only and bound the depth, so the pass read the
depth the last frame's HUD had left as "stencil": large yellow outlines around the HUD, and no arrow. The
Xenos path's capture showed the pass reading an RGBA8 texture with the stencil in R.

**Results:** GRAW's training mission: no yellow outlines, the objective's arrow and line in the reticle, as
on the Xenos path.

**Revisit if:** a game reads a resolve with another format than these two (the words would have to be
written for that format too).

## D65 — The scene resolve can be named by two return addresses; it is of the game's output size (2026-10-16)

**Decision:**
- The profile's `scene_resolve_outer_caller` (interface 0.6): the return address one level above
  `scene_resolve_caller`, for games whose resolves all go through a function of their own. It is read from
  the guest stack: the back chain gives the caller's stack pointer, 8 bytes below which the Xbox 360
  compiler saves the return address (`__savegprlr`, `internal.h`'s `OuterReturnAddress`). 0: not checked.
- The trace prints both addresses for every call: `from <caller> < <its caller>`.
- The scene resolve must also be of the game's output size (`output_width` × `output_height`).

**Why:** GRAW resolves through one engine function, `sub_82114588`, reached through function pointers:
its return address into Resolve is the same for 25 of the frame's 31 resolves. One level up, the post-processing
passes share one (`sub_82194CC0`): among them only the scene copy is 1280×720, and the other 1280×720 resolve
through `sub_82114588`, the front buffer's, comes from the Present. The size rule only states what the
finished scene is; POTCAWE's scene resolve already is of its output size.

**Results:** GRAW: SMAA applied once per frame in the mission, before the HUD (its text stays sharp), 0.1 ms of
GPU time at 1280×720.

**Revisit if:** a game's finished scene is not of its output size (a game that renders at a lower size and
upscales itself), or the compiler saved the return address elsewhere.

## D66 — GRAW's launcher offers NativeXRenderer as experimental; GRAW fills ultrawide screens with its own hooks (2026-10-16, Gustavo)

**Decision:**
- GRAW Launcher gets POTCAWE's rows (D25, D54): "Renderer" (Xenos, or NativeXRenderer marked experimental,
  offered when Vulkan is installed), NativeXRenderer's internal resolution, its antialiasing (SMAA, FXAA or
  off) in place of the game's 4× MSAA, anisotropic filtering (D44, 16× by default), and Save keeps the window
  open. Xenos stays the default.
- DLAA is not offered: GRAW does not mark its views yet (`BeginView` / `EndViewGeometry`). Chosen without
  them, DLAA leaves the image without antialiasing: the scene resolve's SMAA is off while DLSS is on, and
  DLSS runs at `EndViewGeometry`.
- GRAW sets `Profile::widens_cameras`. Its ultrawide hooks for the Xenos path widen the 16:9 projections and
  narrow the HUD around its center, for an image the presenter stretches. When NativeXRenderer draws they
  take `AspectFactor()`, and the renderer stretches instead of the presenter. `SetGameAspectBox` is not used.
- GRAW's defaults keep `native_x_renderer_fill_screen` off. The launcher turns it on with "Ultrawide" on an
  output wider than 16:9 only: the HUD hook narrows on x only, so a taller output would distort the HUD
  (GRAW warns once).

**Why:**
- Gustavo asked for POTCAWE's launcher in GRAW: the renderer, the resolution, the antialiasing and 16×
  anisotropic filtering. He plays on a 3440×1440 monitor, where the Xenos path already offers ultrawide.
- GRAW's hooks already do what D43 asks of a game for wider outputs: the camera is widened before the
  culling, and the HUD stays at 16:9. Reusing them gives NativeXRenderer the Xenos path's ultrawide image,
  menus included (the hook narrows them too, with black at the sides).

**Results:** the training mission and the campaign menu in a 2580×1080 window: NativeXRenderer filling it
(rendered at 2580×1080, cameras ×1.3438) against the Xenos path's ultrawide on D3D12 at 2×: the same framing,
HUD and menus, 60 FPS in both. GRAWRecomp `local_docs/06-launcher.md`.

**Revisit if:** GRAW's HUD should anchor to the screen's edges, or a taller output (16:10, the Steam Deck)
should fill: the HUD hook would then need the vertical axis, or the box.

## D67 — Occlusion queries are measured only with the SDK's occlusion_query_enable on; GRAW keeps the fake count (2026-10-16, Gustavo)

**Decision:** the renderer measures the guest's occlusion queries (D32) only when the SDK's
`occlusion_query_enable` is on, its default. With it off, the resolver is not set, and the command processor
answers its fake sample count, as on the Xenos path. GRAW's defaults turn it off (`yeti.toml`); POTCAWE keeps
it on, for its sun's glare.

**Why:**
- Gustavo saw elements vanish for a few frames in GRAW's training mission, with NativeXRenderer only, the
  camera still: the objective's arrow and its line in the reticle, a barred window across the street. A
  burst of 80 screenshots caught the line missing in 4 of them, the arrow in 3.
- D32 answers a query with the latest count that arrived for its sample count address, one or two frames
  old. That holds in POTCAWE, whose two query objects measure the same thing every frame. GRAW keeps a pool
  of about 400 query objects (300–430 addresses in 600 frames, 150–430 begun per frame) and gives them to
  different objects from frame to frame: an object can get the count of another one that was hidden, or 0
  before its address has a result, and the game skips it until its query says it is visible again.
- The Xenos path never measured GRAW's queries: its host queries make the game wait (44–50 FPS, GRAWRecomp's
  step 0), so GRAW's defaults already turned them off there. One cvar now means the same for both paths.

**Results:** GRAW's training mission, 1280×720: a burst of 120 screenshots with the arrow and the line in
every one (before: missing in 4 of 80). GPU time 1.83 → 1.50 ms per frame at 1×, with the same draws: the
queries no longer end the render pass (D32's barrier). GRAWRecomp `local_docs/07-flicker-occlusion-queries.md`.

**Revisit if:** a game needs measured counts and reuses its query objects for different things. Each answer
would then have to come from the same use of the query, by waiting for it (the cost D32 avoided) or by the
game reading its results later than it does.

## D68 — The render thread's per-call costs cut: clock reads, cvar lookups, shader hashes, the shadow copy (2026-10-17, Gustavo)

**Decision:** five changes on the render thread, none of them visible in the image.
- **Only the calls that do work are timed.** `RendererTime` (the log's "renderer CPU") read the clock on entry
  and exit of every hooked call. It now covers ClearF, the draws, BeginTiling, EndTiling, Resolve, Query Issue
  and Present. The other calls only feed the state tracker.
- **The SDK cvars are looked up once per frame.** The forwarding accessors (D15, `sdk_cvars.h`) looked the
  plugin's value up by name on every read: the registry's lock, a `std::string` key, a conversion from text.
  `anisotropic_override` was read per sampler and `half_pixel_offset` per draw. Each accessor now keeps its own
  value per thread and looks it up again when the frame changes (`sdk::NextFrame`, at the renderer's frame end).
  A cvar changed at run time reaches the renderer from the next frame on.
- **A program's hash is computed once per load.** The state tracker hashes the microcode (XXH3) when it applies
  an `IM_LOAD`, and the draw path passes it to `ShaderCache::Get`, which hashed both programs on every draw.
- **The shadow copy is precomputed.** A draw copies the device's register groups, fetch constants and
  bool/loop constants from the shadow. The groups become runs without the packet registers when the tracker
  is created, and every run is one byte-swapping loop the compiler vectorizes; before, each register was
  checked against the packet register list with `std::find`. The fetch constants are copied whole and the
  overridden ones patched after.
- **The shader loads' microcode goes into one buffer** of the packet scan, which keeps its capacity, instead
  of a `std::vector` per load.

**Why:** a sampling profile of GRAW's render thread in the training mission (GRAWRecomp
`local_docs/05-performance.md`): NativeXRenderer took 62 % of the thread's busy time. The clock reads were
6.2 %, the cvar lookups 3.5 % with their allocations, `Apply` 8.9 %, the shader hashes 2.6 %. The game's
D3D calls are mostly state calls that do nothing in the renderer, and every one of them paid for two clock
reads.

**Results:** GRAW's training mission, the same spot, two runs each, library D67 against D68: the render
thread 55.8 / 57.6 % of a core → 46.4 / 44.4 % (about 1.9 ms less per frame at 60 FPS); the process 0.91 /
0.92 → 0.81 / 0.79 cores; the same 1327 draws, the same GPU time (5.8 ms at 3×) and the same image. The
observer on the Xenos path: 3750 of 3750 draws fully match, 1,961,208 float constants compared, the programs
equal. POTCAWE at the dock: the same image.

**Left:** the guest memory hashing of D35 (about 6 % of the render thread: every range a draw reads is
hashed to find what changed), DiligentCore's and the driver's per-draw work (descriptor sets, pipeline
binds, about 15 %), and the packet scan's per-dword record of the flush's constant writes.

## D69 — Alpha to coverage without MSAA: blended by the alpha, depth where the alpha is at least 0.5 (2026-10-17, Gustavo)

**Decision:** a draw with alpha to coverage (`RB_COLORCONTROL.alpha_to_mask_enable`) on NativeXRenderer's host
targets, which have one sample (D60), no longer uses the translated shader's 2×2 dither:
- a color target that does not blend blends by the shader's alpha (`SRC_ALPHA`, `INV_SRC_ALPHA`, for color and
  alpha); a target that blends already keeps its blend;
- a draw that writes depth tests the alpha against 0.5 (`>=`), or keeps the game's test where it is a
  `>`/`>=` test with a higher reference;
- the cvar `native_x_renderer_alpha_to_coverage` chooses: `blend` (the default) or `dither` (as before).

**Why:**
- With the game's MSAA, alpha to coverage covers a fraction of each pixel's samples equal to the alpha, and the
  resolve blends them with what is behind. With one sample the shader dithers it in 2×2 pixels: GRAW's
  chain-link fences turned into scattered dark dots, the trees' edges and the cables dotted (Gustavo, the
  open item of D60). Blending by the alpha is what the resolve gives, without the pattern.
- **Depth.** GRAW draws these objects twice (about 125 draws a frame in the training mission): a depth-only
  pass with alpha to coverage and an alpha test (`>` 0.235, 0.3, 0.8...), then the color pass with the depth
  test `>=` against it (reversed depth: GRAW clears depth to 0) and no depth write. Written where the alpha
  is at least 0.5, the depth keeps the color pass to the front layer where the object is mostly covered, and
  later geometry behind it hidden there. Where the alpha is lower, the color pass still passes against what
  is behind and blends over it; geometry drawn behind it later is drawn over it, as through the uncovered
  samples of the MSAA.
- **Draws that blend already.** GRAW fades some objects in with alpha blending and alpha to coverage together.
  With MSAA each covered sample is blended too, so the result is closer to alpha × alpha; a fixed-function
  blend cannot square the alpha, so they keep their blend, and come out somewhat more opaque.

**Results:** GRAW's training mission at 1× (SMAA off for the comparison), against the Xenos path at 1× with
the game's 4× MSAA (D3D12 and Vulkan): the fence a faint mesh as on the Xenos path instead of dots, the tree's
and the cables' edges without the pattern; the same GPU time (1.43–1.50 ms). POTCAWE at the dock: the same
image (its palms are alpha tested, without coverage). GRAWRecomp `local_docs/08-alpha-to-coverage.md`.

**Not solved by it:** thin geometry and thin alpha-tested lines narrower than a pixel (GRAW's barred windows)
stay aliased and dotted at 1×: the Xenos path's MSAA smooths their edges. A higher internal resolution,
host MSAA or DLAA would.

## D70 — Resolved textures are dropped when their guest memory is allocated again or written (2026-10-17, Gustavo)

**Decision:** a resolved texture is invalidated when the guest memory it stands for changes, and fetches read
the guest's data there again, as on the Xenos path:
- each resolve records the bytes its destination covers in guest memory (the base level and every slice or
  face, laid out as its fetch constant says), and marks them in the guest memory mirror as valid and written
  by the GPU (`GuestMemory::ResolveWritten`, the SDK's `MakeRangeValid`, as `RangeWrittenByGpu` does for the
  Xenos path without firing the watches): the pages become write-watched;
- `ResolvedTextures` registers a global watch on the mirror. The mirror fires it on guest threads for a CPU
  write to a watched page, a new physical allocation (shared SDK patch, `invalidate_physical_on_alloc`) and a
  protection change; the callback queues the range, and the render thread applies the queue before each
  lookup and resolve. A texture whose range it overlaps is invalidated; the next resolve into it makes it
  valid again;
- `FindNewest` returns nothing when the newest texture at the address is invalidated, so the fetch binds the
  guest texture and the texture cache loads it (its own watch has marked it outdated);
- a fetch of a block-compressed format (DXT, DXN, CTX1: 4×4 blocks) never binds a resolved texture: a resolve
  does not write them.

**Why:**
- Resolved textures were found by exact address forever. Games free a resolve destination's memory and use it
  for textures they fill with the CPU. Seen in GRAW: a DXT3 128×32 texture at `0x1E5D4000` was bound to a
  stale 64×64 `k_24_8_FLOAT` depth resolve every run; the Cross-Com video (Bink planes `k_8` written by the
  CPU, drawn into a 160×120 target and resolved) gets a block of its own for each video, freed when it ends
  (the resolve at `0xE102000`, invalidated with the block `0xE102000`–`0xE125FFF`). A plane fetched at the
  address of the last video's resolve read that RGBA texture instead of the plane: the likely cause of the
  green-tinted video Gustavo saw at 120 FPS (not reproduced in four loads of his save before or after).
- **The mirror's watches.** They are what the Xenos path's caches use, and they see every CPU write (Unlock or
  not) and every allocation. Marking the pages GPU-written is what keeps a resolve from being invalidated by
  writes next to it: the mirror widens the invalidation around a CPU write up to 256 KB, but stops at
  GPU-written pages. The mirror's data in those pages stays what was last uploaded; a draw reading them as
  vertices read the guest's memory before, which a resolve did not write either.

**Results:** GRAW, the save Gustavo loaded (`yeti_158`) and the training mission (`yeti_159`): three
invalidations each, all at reallocations: the menus' 1280×720 resolve while the mission loads, the 64×64 depth
resolve, and the Cross-Com's 160×120 resolve when its video ends. The Cross-Com video, the HUD's objective
outline (D64) and the scene as before; the frame time and the renderer's CPU time unchanged (12.9 ms and
5.6 ms per frame in the mission at 120 Hz, as before). GRAWRecomp `local_docs/10-crosscom-stale-resolve.md`.

**Rejected:** watching the resolve destinations with a memory invalidation callback of NativeXRenderer's
own: it would get the exact pages of a CPU write, but its unwatch range would either narrow the mirror's
256 KB unprotection (many more access violations, which the SDK's comment measures) or let the mirror's
widening unprotect a resolve's pages without notice.

## D71 — The renderer on a thread of its own; the command processor waits for it before it signals the game (2026-10-17, Gustavo)

**Decision:**
- Every hooked call is captured on the game's render thread into a command (`src/commands.h`): the register
  changes since the last command, the programs (shared copies, kept by the hash of their microcode), the
  surfaces bound as their objects say, the call's arguments and what they point to (a clear's color, a
  resolve's rectangles, its texture's fetch constant and RB_COPY_DEST_INFO, the size of a tiled pass, a query's
  sample count address, the front buffer's fetch constant), and an inline draw's vertices and indices.
- A thread of its own (`NativeXRenderer`) runs the commands in order with the code that ran inside the calls
  before: render targets, clears, resolves, the draw path, tiling, queries, the views (BeginView,
  EndViewGeometry, the aspect box), Present and the frame's end. It owns its copy of the register file,
  DiligentCore's context and the driver. The queue holds 4096 commands, which keep their memory from one use
  to the next; the game's thread waits when it is full.
- SDK patch 0006 (`IGraphicsSystem::SetSignalGate`): the command processor calls the renderer before every
  signal to the guest: the packets that write guest memory (EVENT_WRITE_SHD fences, MEM_WRITE, COND_WRITE,
  REG_TO_MEM, EVENT_WRITE_EXT and _ZPD), the scratch register and read pointer write-backs, and the interrupts
  (INTERRUPT, XE_SWAP). The renderer returns once every command queued so far has run.
- When an inline draw is drawn, its copy is compared with guest memory; if the game reused that memory, the
  copy goes into the mirror and those pages are invalidated.
- The tracker notes the registers whose value changes, comparing as it copies (in blocks of 16, which one
  vectorized pass finds unchanged); a command takes exactly those.
- `native_x_renderer_thread` (on by default, read at startup). Off, every command runs as soon as it is
  captured, on the game's thread. Without patch 0006 the renderer stays on the game's thread.

**Why:**
- GRAW, a mission from Gustavo's save at 120 Hz: 79 FPS with the GPU mostly idle. The game's render thread was
  93 % busy, 11.6 ms a frame: 4.2 ms of the game's own code, about 7 ms of NativeXRenderer inside its calls,
  spread over 1800-2000 draws with no single hot spot. The Xenos path, whose work runs on the command
  processor's thread, ran the same spot at 118 FPS. Per-draw cuts on the game's thread were estimated at
  90-95 FPS.
- **Reading guest memory later is safe because of the gate.** The game reuses vertex buffers, index buffers,
  textures and command buffer memory only after the GPU has signalled that it is done: a resource carries the
  fence of its last use (stamped when it is unbound), segments end with fences, swaps and callbacks are
  interrupts. With the gate the game never sees the GPU further along than the renderer's thread. A resource is
  stamped by a later call than the draws that used it, so its fence comes after them. The one gap: a segment
  kicked from inside a call, whose packets the command processor can reach before that call is queued; only
  command buffer memory is at risk there, which is why inline draws' data is copied.
- **Deadlocks.** The renderer's thread waits only for the queue and the GPU, never for a game thread or the
  command processor; the command processor holds no lock while it waits; the CPU's own register writes (MMIO)
  do not reach the gate.

**Results:**
- GRAW, the same mission (RTSS's frame rate, 1280×720 window): 120 Hz: 79 → 117 FPS. 144 Hz: 119 FPS with the
  first version, 128 once programs were shared and the registers taken in one pass, 131 with the vectorized
  comparison. The training mission at 120 Hz: 120 FPS (8.33 ms), 112 with the thread off.
- At 144 Hz the game's thread is the limit again (92 % busy, the tracker 18 % of it); the renderer's thread is
  about 60 % busy (the rest is its spin while the queue is empty). The command processor waits about 1.2 ms a
  frame at its signals in that mission; in POTCAWE's dock at 60 FPS, never.
- The images as before: GRAW's training, the mission, the Cross-Com video, the menus, the team screen;
  POTCAWE's dock with SMAA and with DLAA (applied every frame, object motion as before). No inline draw's data
  needed restoring in these runs. The game exits cleanly.
- Not a hang: loads that stopped on a black screen at 120-144 Hz were the SDK's keyboard dialog (a new game's
  save name, `XamShowKeyboardUI`), which the test's keys opened at those frame rates and which NativeXRenderer
  does not show (the SDK's ImGui overlays, plan "Later"). The same happened before this decision.
- GRAWRecomp `local_docs/11-cpu-120fps.md`.

**Rejected:**
- Copying everything a draw reads from guest memory on the game's thread: the texture cache and the primitive
  processor read guest memory inside the SDK's code, and the gate makes it unnecessary.
- Holding the command processor until the game's call in progress returns, to close the kicked-segment gap: that
  call can itself be waiting for the command processor (ring space).

**Revisit if:** a game reads GPU results back with the CPU without a signal in between, or polls GPU progress
other than through the command processor's signals.

## D72 — Less of the renderer's work on the game's render thread: the tracker skips what it would not use (2026-10-17, Gustavo)

**Decision:** on the game's render thread, after D71:
- A call that is not a draw and wrote nothing into the command buffer leaves the tracker at once: no scan, no
  Apply, no tracked call (`StateTracker::set_skip_empty_calls`, on unless the observer verifies). The dirty
  masks are read for draws and inline begins only; the renderer keeps the arguments of the calls it acts on only.
- A draw's scan leaves out its float, bool and loop constant writes: the tracker takes those from the shadow
  anyway (float constants by dirty group, bool and loop all forty).
- Fetch constants are copied from the shadow for the slots the draw's flush uploads (dirty when the call
  started), not all 32; the others keep what the GPU has. A slot the flush dirties as it goes is in the draw's
  packets.
- The tracker notes its changes as runs of registers (a changed block of the shadow is one run), and a command
  carries them as runs, copied in bulk on both sides.
- Programs: kept by the tracker for its lifetime (one replaced by the same hash loaded otherwise too) and passed
  to the renderer's thread as plain pointers; a direct-mapped cache of 256 finds most loads before the map; a
  load read when its call returns is hashed where it is in guest memory instead of being copied (a load read
  when a segment ends is still copied, D21).
- The queue's two positions sit on cache lines of their own; the producer reads the consumer's position only
  when its last reading says the queue is full.

**Why:**
- At 240 Hz GRAW's mission ran at 133.5 FPS: the game's render thread was the limit again, 2.1 ms of its 7.5 ms
  frame in the tracker and the capture, and 1.3 ms waiting for the game's main thread.
- A trace of one frame: 1,800 draws and about 17,500 setters (SetVertexShaderConstantF 5,500, SetTexture 3,700,
  the shader, declaration, stream and index setters); a count over 600 frames: those setters never wrote a
  packet (0 of millions), only the shadow.
- Counted per draw: 203 packet writes, 147 of them float constants and 18 bool and loop constants, which Apply
  skipped (float) or overwrote with the shadow (bool, loop); 9.4 dirty constant groups, 1.6 shader loads of
  245 dwords; 45 registers changed. Timed with the TSC: Apply's constants 37 %, shader loads 28 %, the shadow's
  render state and fetch constants 17 %, packet writes 15 %.

**Results:**
- GRAW's mission at 240 Hz (RTSS): 133.5 -> 135.3 (setters) -> 143.2 (constant writes skipped; the fetch slots
  alone changed nothing measurable) -> 146 (runs, plain program pointers, the queue) -> 147.7 FPS (program cache,
  no microcode copies). The training mission: 214 FPS.
- The observer: 100 % of GRAW's draws in the mission (5,178 over three frames), fetch slots and programs
  included, after each step; POTCAWE's dock 100 % (3,384), and its image as before with the fast path on.
- The game's render thread at 147.7 FPS: its own code 3.75 ms, NativeXRenderer about 1.4 ms, 1.4 ms waiting for
  the main thread (whose own code is about 4.2 ms). Further gains are in the game's code.

**Revisit if:** a game's setters write packets (they then take the normal path: the fast path only skips calls
that wrote nothing), or the observer finds fetch constants that differ from the shadow in a slot that was not
dirty.

## D73 — The register file on the renderer's thread: the tracker records what changed (2026-10-17, Gustavo)

**Decision:**
- The tracker no longer keeps a register file of its own for the renderer. For each call it records the
  registers that change (`RegisterRecord`): runs of the shadow's dwords, big-endian as the guest stores them,
  and runs of packet values. It finds them by comparing the shadow with a big-endian image of the file the
  records build, in blocks of 16 dwords, and skips packet writes that change nothing.
- It resolves the fetch constant overrides (D59's rule 3) itself, so a record holds only those two kinds of
  runs.
- A draw or a Present takes the record into its command. The renderer's thread writes it into its own file,
  byte-swapping the shadow's runs.
- The tracker keeps a file of its own only for the observer (`set_apply_locally`). Without a renderer it drops
  the records (`set_keep_record`).
- An inline draw's stream (fetch 95) and its initiator and DMA base come from the draw's own scan, where rule 11
  puts them, not from a register file.

**Why:**
- After D72 and the SDK's counters (151.4 FPS at 240 Hz in GRAW's mission), the game's render thread spent
  about 1.15 ms a frame in the tracker's Apply and the capture of the changed registers: two passes over the
  same data, one on each side of the command.

**Results:**
- The observer: 100 % of GRAW's draws in the mission (5,311 over three frames) and in training (4,080); POTCAWE's
  dock 100 % (3,357, with 66 DrawVerticesUP); POTCAWE's image as with D72.
- A temporary comparison over 276,480 of GRAW's inline draws: the values from the scan and from the register
  file never differed.
- GRAW at 240 Hz: training 216 -> 220.7 FPS; the mission 151.4 -> 151.4-153.0 FPS.
- The game's render thread does about 0.25 ms less: the capture is lighter. Comparing the shadow still costs
  what Apply cost (0.76 ms), because the shadow can only be read on the game's thread. A first version that
  copied the shadow into the record without comparing cost the same: it wrote about 2 KB a draw into memory
  that was not in the cache.
- The mission gains little because its frame is no longer set by the render thread alone. The main thread waits
  for five events of its worker threads, the render thread among them (`sub_82244EB8`, 2.4 ms a frame), while
  the render thread waits for the main thread's frame (1.4 ms). Only the render thread's work while the main
  thread waits shortens the frame.

**Revisit if:** a consumer needs the register file on the game's thread (it can use `set_apply_locally`, as the
observer does), or a renderer wants to drop a record (the image assumes every record reaches the file in
order).

## D74 — A resolved texture outlives an allocation or release of its memory; unused textures are freed by time (2026-10-18, Gustavo)

**Decision:**
- The resolved textures watch guest memory through the memory's physical invalidation callbacks instead of the
  mirror's global watch. The callback says whether the range is a CPU write (the page written, widened) or an exact
  range (an allocation, a release, a protection change, a file read). A CPU write invalidates the texture as before
  (D70). For an exact range the guest bytes the texture covers are hashed and compared with the hash taken at the
  resolve: unchanged, the texture is kept and its memory watched again; changed, invalidated. The log counts both.
- A fetch that finds no valid resolved texture where a resolve once wrote is counted ("fetches in 600 frames read
  guest memory a resolve had written") and the first such addresses are logged with when and why the texture went.
- Unused render targets and resolved textures are freed after a minute of wall time, not after 3600 frames.

**Why:**
- GRAW's checkpoint reload releases and re-allocates the memory of its Cross-Com pictures (five 128x128 textures)
  without writing it; D70 invalidated them at the allocation, so later draws read guest memory that holds the data
  of a resolve the host never wrote (the console keeps the resolve in memory across an allocation). The 3600-frame
  limit was half a minute at 120 FPS, so a texture resolved once and sampled for a minute was freed as well.
- Investigated for the scene fading to black at the Angel (GRAW, local_docs/13); not its cause, the bug reproduced
  with this in place. Right on its own.

**Results:** GRAW: at a reload the five Cross-Com textures are kept ("kept: ... allocated, released or reprotected with
its data unchanged"); the observer 100 % (5,311 draws in the mission; 2,259 in the Angel run). Cost: a hash of the
texture's guest bytes at each resolve that starts watching it, and at each exact-range event.

**Revisit if:** a game allocates a resolve destination and expects it cleared without writing it (the hash then
matches a stale resolve: the game would see the old image where the console would see the allocator's contents).

## D75 — The SDK's dialogs are drawn over NativeXRenderer's frames (2026-10-18, Gustavo)

**Decision:**
- NativeXRenderer hands the runtime's ImGuiDrawer a drawer of its own (`Overlay`, `src/overlay.cpp`), with no
  presenter: the SDK's "bring your own renderer" contract (`ui::ImmediateDrawer`, `ui::AppUIDrawContext`).
- Dear ImGui stays on the UI thread, where the window's input reaches it, as in the SDK's own mode: once per
  presented frame the renderer's thread asks the UI thread (fire and forget, one request in flight) to run
  `ImGuiDrawer::Draw` if a dialog is open. The drawer only records what Dear ImGui draws: vertices, indices, draws,
  scissors and textures (the font atlas, kept as data until the renderer's thread makes its texture).
- The renderer's thread draws the latest record over the back buffer before Present: one pipeline (position,
  texture coordinates, RGBA8 color; alpha blending; scissor), dynamic vertex and index buffers, a texture per
  ImmediateTexture. While no dialog is open nothing is drawn.

**Why:**
- The SDK draws its dialogs (XamShowKeyboardUI's keyboard, message boxes, its F3 overlay) with ImGui from its
  presenter, which NativeXRenderer detaches from the window (plan, Phase 2 step 4). A game that asks for text
  waited for an answer on a black screen: GRAW's new game asks for the save's name (D71's results).
- Calling ImGuiDrawer::Draw on the renderer's thread would race the UI thread's input events on Dear ImGui's
  state; recording on the UI thread and drawing the record keeps every ImGui call where the SDK makes them.

**Results:** GRAW, new game: the save-name dialog shows at the same size and place as on the Xenos path; the
name typed in it is taken (Enter) and the game goes on to the difficulty menu. No cost without a dialog: one
deferred call on the UI thread per frame.

**Revisit if:** a game stops presenting while a dialog is open (the record would not be drawn: the renderer would
have to present by itself), or a dialog draws with textures of its own in formats other than RGBA8.

## D76 — Guest memory read by its virtual address goes through the SDK's translation (2026-10-18, Gustavo)

**Decision:** every read of guest memory by a virtual address (`Load32`, `Load64`, `LoadFloat`, a shader load's
microcode, the device's shadow) goes through `GuestPointer` (`src/internal.h`), the SDK's `rex::memory::GuestPtr`:
above 0xE0000000 it adds the 4 KB the SDK's mapping takes off on hosts whose allocation granularity is coarser
than 4 KB (Windows). Physical addresses read through the 0xA0000000 view or `TranslatePhysical` are unchanged.

**Why:**
- The SDK maps the 0xE0000000 view (physical memory in 4 KB pages) 4 KB lower on Windows, and the recompiled
  code adds the 4 KB back on every access (`PhysicalHostOffset`). `base + address` read 4 KB away from what the
  game wrote there.
- Kameo (XDK 2099) writes its command buffer at 0xEF0Axxxx. The first observer runs found 0 % of the draws
  matching: the tracker read other packets than the calls wrote (SetViewport's 16 bytes held the gamma table
  that Present writes further on), so the shader loads, the SQ registers and the fetch constants were wrong, and
  3,199 of a level frame's 22,905 calls were read incompletely. POTCAWE and GRAW keep their command buffers and
  devices below 0xE0000000, which is why it never showed.

**Results:** Kameo, the same four spots: 100 % of the draws a hooked call writes match (the title video 174, the
menu 329, a video 1, the first level 3,035); no call read incompletely in the level. Addresses below 0xE0000000
read as before: with this decision and D77, GRAW's training mission (3,843 draws over three frames at 120 Hz) and
POTCAWE's dock (1,137 draws) stay at 100 %, their images unchanged.

**Revisit if:** the SDK changes how it maps the 0xE0000000 view.

## D77 — A game that inlines EndVertices: the begin is the draw, handed on when the game commits it (2026-10-18, Gustavo)

**Decision:**
- `DeviceLayout::inline_draw_end`: where BeginVertices and BeginIndexedVertices save the last dword of their packets
  (Kameo: +13620), for a game whose engine commits inline draws itself. kUnknown otherwise (POTCAWE, GRAW).
- With it, a top-level BeginVertices is tracked as the draw when it returns: its scan reaches the fetch constant
  and draw packets it left after the write pointer, and the state is the one its flush uploaded. The tracked call
  is kept, not handed on.
- Before the next device call, if the write pointer is at that saved dword, the game has committed the draw: the
  kept call goes to the observer and the renderer as an EndVertices (the renderer copies the vertices then, filled
  by the game). If the write pointer is elsewhere, the game dropped it: it is discarded (logged once).

**Why:**
- Kameo's XDK library was linked with link-time code generation: EndVertices does not exist as a function, the
  engine does `[dev+0] = [dev+13620]` itself at 43 sites. Its particles and sprites are BeginVertices quads: about
  860 a frame in the first level. Without this, the observer counted them as draw packets written outside any
  hooked call, and the renderer would not draw them.
- A first version tracked the EndVertices at the next device call: 8 of the level's inline draws then took render
  states the engine had already set for the next draw (RB_DEPTHCONTROL, RB_BLENDCONTROL, PA_CL_CLIP_CNTL), through
  render-state handlers that only write the shadow. The begin's own state is the one the GPU draws with.
- One rule in the core instead of 43 `[[midasm_hook]]`s in the game: any game with the same inlining needs only the
  offset. The engine fills and commits an inline draw before its next D3D call (Kameo: in the same function).

**Results:** Kameo's observer at 100 % with the inline draws: the title video 177 of 177 (3 inline), the menu 330 of
330 (1), a video 3 of 3 (2), the first level 3,851 of 3,851 (818 inline); none dropped. GRAW and POTCAWE leave the
field unset: unchanged (D76's results).

**Revisit if:** a game makes another D3D call between a BeginVertices and its inlined end (the draw is then
dropped and the log says so), or inlines EndVertices without the begin saving its end in the device.

## D78 — A clear given a rectangle that covers its target clears it whole (2026-10-18, Gustavo)

**Decision:** a Clear/ClearF with a rectangle is no longer skipped as a whole: the rectangle is captured with the
call, and each target it covers (x1 ≤ 0, y1 ≤ 0, x2 ≥ the guest width, y2 ≥ the guest height) is cleared as before.
A target the rectangle covers only in part is still skipped, logged once with the rectangle and the size.

**Why:** Kameo clears its scene with `Clear(1, &rect, 0x3F, ...)`, the rectangle being the target's own 1280×720. The
skipped clear left the scene's depth as the previous frame left it: in the first level the geometry failed the depth
test and only a sky gradient drawn without it showed, and every occlusion query got 0 samples. POTCAWE and GRAW pass
no rectangle, which is why it had not shown.

**Results:** Kameo's first level draws as on the Xenos path (no more "partial clear" in the log). None of GRAW's 415
and POTCAWE's 328 logs had a partial clear; with this decision and D79 GRAW's training mission (3,843 draws over three
frames) and POTCAWE's dock (1,128) stay at 100 %, their images unchanged.

**Revisit if:** a game clears part of a target (a viewport, a split screen): that needs a scissored clear or a quad.

## D79 — Inside an occlusion query, a depth test that always passes is kept (2026-10-18, Gustavo)

**Decision:** while an occlusion query is open, a draw whose depth test always passes without writing keeps that test
(`DrawPath::SetCountingSamples`), instead of the SDK's normalization that turns it off: the draw then rasterizes into
the depth target, writing nothing, and the host query counts its samples.

**Why:** the SDK's `GetNormalizedDepthControl` turns off a depth test that is ALWAYS without writes (to skip depth
target work), and a draw that then writes no color has no target and is skipped. The guest GPU rasterizes it and
counts its samples. Kameo's light glows measure how much of each glow is on screen with such a quad (no color writes,
depth always, alpha test off, inside a query) and draw the glow by the count: skipped, every count was 0 and the
glows never showed (the Xenos path shows the same: its backends skip the draw the same way).

**Results:** Kameo's first level: the queries count 25-49 samples per glow at the traced spot and the torches glow;
without the queries' answers (`occlusion_query_enable = false`, every glow "visible") the same glows show, plus a few
that the measured counts hide. POTCAWE's sun flare queries count what they counted before at its dock; GRAW measures
none (`occlusion_query_enable = false`).

**Revisit if:** a game counts samples of draws with depth disabled altogether (the guest GPU may count those too; here
only a test that is enabled and always passes is kept).

## D80 — A resolve's clears are done after its copy, over the rectangle it copied; partial clears are filled (2026-10-20, Gustavo)

**Decision:**
- **Resolve.** Flags `0x100` (clear the render target) and `0x200` (clear the depth and stencil) are done after the
  copy, as the EDRAM copy does them (the SDK's resolve, `GetResolveInfo`): the color one on the resolved color
  target with the call's color (a `D3DVECTOR4` at `r10`); the depth one on the depth-stencil surface bound (the
  source itself for a depth resolve) with Z (`f1`) and the stencil in `RB_DEPTH_CLEAR` bits 0-7, which the call
  writes (its own stencil argument is on the stack). Both cover the rectangle the copy read, narrowed to what it
  copied, and run even when the copy itself is skipped.
- **Clears of a part of a target** are filled by the blitter (`Blitter::FillColor`, `FillDepthStencil`: a
  triangle over the rectangle, a constant color or `gl_FragDepth` and the stencil reference), since DiligentCore's
  clears take no rectangle. A rectangle that covers the target is still a DiligentCore clear (D78). This closes
  "partial clears", a known limit since Phase 2.

**Why:** Kameo's flying dragons in the distance are billboards of a 128×128 picture the game renders every frame:
twelve dragons at different moments of their wing beat drawn one after the other into the same 512×512 target,
each resolved into its own texture with `0x300`, which clears the target for the next one. The clears were
ignored, each picture held every dragon drawn before it, and the billboards showed the wings in two or three
positions at once (Gustavo). GRAW's tiled pass resolves each tile with `0x300` too; since D60 draws the pass once,
those clears had not mattered there. No game had logged a partial clear, apart from Kameo before D78.

**Results:** Kameo's first cinematic and the spot after it: one dragon per billboard, as on the Xenos path (RenderDoc:
the impostor target held three wing poses before). GRAW's training mission: the observer 3,843/3,843, the same image
(its tiles' clears now run, on rectangles the copies have already read). POTCAWE's dock: 1,128/1,128, the same image.

**Revisit if:** a game clears part of a multisampled target (the fills are single-sampled: such a clear is skipped and
logged once), or depends on the region outside a resolve's copy being cleared as well.

## D81 — The draws' repeated look-ups and state cut: shaders cached by draw, viewport and scissor when they change (2026-10-20, Gustavo)

**Decision:** step 1 of the renderer thread's CPU work (plan, "The renderer thread's CPU time"):
- **Shaders.** The draw path keeps two direct-mapped caches of what it found: the analyzed shader by its
  microcode's hash and type (256 entries, before `ShaderCache::Get`'s map) and the host shader of a translation by
  the shader and its modification (1,024 entries, before the shader's translations and `GetHostShader`'s map).
  Only shaders found are kept, and host shaders only once ready, which they stay.
- **Viewport and scissor** are set when they differ from the last draw's: DiligentCore records both into the
  command buffer on every call. The cache is dropped where the render targets are (D30's `TargetsChanged`, and
  the draw path's own binds: DiligentCore resets the viewport with the targets).
- **The bool/loop constants** are uploaded when they differ from the last upload of the frame (a dynamic buffer
  keeps its data until the frame ends; object motion's draws upload their own and drop the cache). The fetch
  constants are uploaded every draw: they change with nearly every draw, and comparing them cost more (1.3 % of
  the thread) than the upload it saved.
- Not done: stencil reference, blend factors and an unchanged pipeline, which DiligentCore already filters; the index
  buffer, which shares the guest memory buffer with the vertex fetches (its state transitions go with step 2).

**Why:** the profile of Kameo's first level (plan, the table "Group / Share / What"): the shader look-ups were about
4.5 % of the renderer thread's busy time, `SetViewports` 1.7 %, the constants' maps 1.9 %.

**Results:** Kameo's first level, the same spot and protocol as the profile: the renderer's CPU 9.6–9.9 → 9.2–9.4 ms a
frame (about −5 %); in the profile the shader look-ups 4.5 → 0.7 % and `SetViewports` gone. GRAW's training mission
at 120 FPS: 3.05 → 2.90 ms, the observer 3,843/3,843, the same image. POTCAWE's dock: 4.5 → 4.4 ms, 1,128/1,128, the
same image.

## D82 — Textures and samplers set when they change, shader resources committed when something changed (2026-10-20, Gustavo)

**Decision:** step 2 of the renderer thread's CPU work (plan, "The renderer thread's CPU time"):
- **Bindings.** Each pipeline keeps, next to its texture and sampler variables, the object each one holds; a draw
  sets a variable only when its view or sampler is another object. The variable holds a reference to its object, so
  the pointer cannot belong to another object while it is kept. D55's release forgets them with the variables.
- **The commit.** The draw path keeps the pipeline whose shader resources the last draw committed, and a draw with
  that pipeline draws with them when none of its variables changed and every texture they hold is readable in the
  state it is in (DiligentCore's own test: shader resource, depth read for depth textures; a texture loaded, copied or
  drawn into since is not). The kept pipeline is dropped where the render targets change (D30's `TargetsChanged`,
  and the draw path's own binds, after which a commit transitions what was a target): all the other work on the
  context (clears, resolves, the blitter, antialiasing, DLSS and its object motion draws, Present and its submission)
  goes through there. The guest texture loads inside a draw's view look-ups are compute work, on the other bind point,
  and leave their textures' states for the test above.
- The log's draw line counts both: texture and sampler bindings set, and the draws that committed.

**Why:** after D81 the binding was the largest part of the renderer thread in Kameo's first level: `ShaderVariable::Set`
11.3 % (AddRef, Release and DiligentCore's cache for every texture and sampler of every draw) and
`CommitShaderResources` 12.9 % (a descriptor set allocated and written per draw). Measured with a temporary probe at
the same spot: of about 57,000 variables a frame 1.7 % change, and three draws in four have the last draw's pipeline
and resources.

**Results:** Kameo's first level: the renderer's CPU 9.2–9.4 → 7.2–7.5 ms a frame (about −20 %; 9.6–9.9 before D81),
about 950 bindings set and 1,080 commits for 4,100 draws a frame; in the profile `ShaderVariable::Set` 11.3 → 0.2 %,
`CommitShaderResources` 12.9 → 4.3 %, the readable test 1.0 %. The image, the title and level videos, the menu and the
cinematic's dragons unchanged. GRAW's training mission at 120 FPS: 2.78–2.98 → 2.82–2.89 ms (865 of 1,300 draws
commit), the observer 3,843/3,843, the same image. POTCAWE's dock: 4.35–4.40 → 4.28–4.33 ms, 1,128/1,128, the same
image.

**Revisit if:** something binds a pipeline or commits shader resources on the graphics bind point, or submits the
command buffer, without going through `TargetsChanged`; or a texture is written without a state change DiligentCore
tracks (a state set with `STATE_TRANSITION_FLAG_UPDATE_STATE` off).

## D83 — A draw's texture look-ups kept per fetch constant; only changed fetch constants recompute their binding (2026-10-20, Gustavo)

**Decision:** step 3 of the renderer thread's CPU work (plan, "The renderer thread's CPU time"):
- **The SDK's bindings.** `GuestTextures::RequestTextures` marked all 32 fetch constants written before every draw,
  so the SDK's texture cache computed every used binding again (`BindingInfoFromFetchConstant`, the host format's
  swizzle) in every draw. It now keeps the fetch constants as it last saw them and marks written only the used
  ones whose contents differ, as the SDK's command processors mark the ones the guest writes. A binding of
  unchanged contents is the one computed from them; the SDK still resets all bindings at every frame and when a
  texture became outdated or was destroyed.
- **The look-ups.** `Textures` keeps, per fetch constant, what `View` (per binding dimension and sign),
  `HostSwizzle` and `IsResolved` found for its six words, while a generation is unchanged. The generation changes
  when the resolved textures may answer differently (`ResolvedTextures::generation`: a texture created, resolved to,
  invalidated or freed), when the guest texture bindings change (`GuestTextures::generation`: the SDK's
  `UpdateTextureBindingsImpl`, called for every binding computed again or reset, and every frame), and at every
  frame, so that the textures found are marked used again in the new frame (the SDK's LRU, D52). The resolved
  textures' queued invalidations are applied before each look-up as before (`ApplyInvalidations`, now public).
  The look-ups' side effects stay per call: the stats counters, and `NoteGuestRead` for a fetch that reads guest
  memory a resolve had written.
- **Samplers.** A direct-mapped cache of 128 entries before the derivation and the map: keyed by everything the
  derivation reads (the fetch constant's words, the binding's slot and filters, the bias, the anisotropic
  override). Samplers are never freed.

**Why:** after D82, in Kameo's first level: the SDK's `RequestTextures` 7.6 % of the renderer thread's busy time,
`Textures::View` 3.5 %, `Sampler` 3.5 %, `HostSwizzle` 2.4 %, with `ResolvedTextures::FindNewest` (a walk of a map)
twice or three times per texture. About 38,000 views and as many samplers a frame, nearly all the same as the
draw before.

**Results:** Kameo's first level: the renderer's CPU 7.2–7.5 → 6.6–6.7 ms a frame; the texture look-ups about 17 →
9 % of the busy time. The log's texture counts unchanged; the level, the videos (the same frames as the Xenos path),
the menu, the cinematic's dragons, and at a render scale of 2 (where `IsResolved` is used) the level and the menu as
on the Xenos path at 2x. GRAW and POTCAWE: with D84 below.

**Revisit if:** a guest texture's view changes without a binding change (a texture recreated in place), or a
resolved texture changes without `Touch`, `GetOrCreate`, an invalidation or `EndFrame`.

## D84 — The SDK's shared memory keeps its merged ranges between calls (SDK patch 0007, 2026-10-20, Gustavo)

**Decision:** step 4. `SharedMemory::RequestRanges` sorted and merged the requested ranges in a local `std::vector`
reserved on entry: a heap allocation and a free in every call, also for `RequestRange`'s single range, which the
draw path and the SDK's primitive processor make for every vertex and index buffer of every draw. SDK patch
`sdk_patches/0007` makes it a member, cleared on entry and kept with its capacity, as `upload_ranges_` already was
(`RequestRanges` was not reentrant before either). It changes the SDK's own backends the same way.

**Why:** in Kameo's first level the allocation, the free and the vector's growth were about 5 % of the renderer
thread's busy time (`RtlAllocateHeap`, `RtlFreeHeap`, `vector::_Reallocate` under `RequestRanges`), the largest part
of its 13 %.

**Results:** Kameo's first level: 6.6–6.7 → 6.4–6.5 ms a frame; `RequestRanges` 13.2 → 6.9 % of the busy time (the
rest: the lock, and `VirtualProtect` for the pages uploaded, which the watches need). The four steps together:
9.6–9.9 → 6.4–6.5 ms (about −33 %). With D83 and D84: GRAW's training mission at 120 FPS 2.8–2.9 → 2.75–2.85 ms,
the observer 3,843/3,843, the same image; POTCAWE's dock 4.3 → 3.9–4.0 ms, 1,128/1,128, the same image.

## D85 — Signed texture bindings read the bits as signed (2026-10-20, Gustavo)

**Decision:** the translated shaders declare two bindings for a texture whose sign is decided at run time,
`xe_textureN_..._u` and `..._s`, sample both, and pick per component from the fetch constant's signs (the system
constant `texture_swizzled_signs`). The signed binding expects the texture's bits read as signed normalized values.
NativeXRenderer bound the unsigned view to both (`GuestTextures::GetView` ignored `is_signed`). Now:
- the host formats whose bits the SDK's Vulkan backend reads as signed through a view of another format (8- and
  16-bit normalized: `k_8`, `k_8_A`, `k_8_8`, `k_8_8_8_8` and its `_AS_16_16_16_16`, `k_16`, `k_16_16`,
  `k_16_16_16_16`) name their signed format in the format table;
- such textures are created with the typeless format (DiligentCore creates the image with a mutable format and its
  default view of the unsigned format) and get a second view of the signed format;
- a signed binding gets that view; formats without one (block compressed, float, the 10_11_11 family the SDK loads
  separately as signed) keep the unsigned view, as before.

**Why:** Kameo's menu background and loading screen are purple smoke and flames distorted by a 128×128 `k_8_8`
signed map (Gustavo: "las flamas se ven raras, como cortadas"). Read unsigned, a small negative value (0xFF, −0.01)
became +1.0: the distortion jumped at every zero crossing of the map, which cut the smoke into hard-edged shapes
and kept it from fading at the top of the loading screen. Found in a RenderDoc capture of the menu: the draws sample
the same image through `xe_texture0_2d_u` and `xe_texture0_2d_s`.

**Results:** Kameo's menu and loading screen draw the smoke and flames as on the Xenos path (KameoRecomp
`local_docs/15`). GRAW's training mission: the observer 3,847/3,847, the same image; POTCAWE's dock: 1,119/1,119, the
same image (no signed texture at their spots changed visibly).

**Revisit if:** a signed fetch of a format without a signed view shows wrong values (the 10_11_11 family needs the
SDK's separate signed load), or a resolved texture is fetched as signed (resolved textures have one view).

## D86 — Frames shown with the guest's swaps (an option; SDK patch 0008, 2026-10-20, Gustavo)

**Decision:** `native_x_renderer_present_with_swaps` (off by default for now, read at startup, needs the renderer's
own thread): a frame is shown when the command processor executes the game's swap for it, as the SDK's presenters
show it, instead of when the game calls Present.
- SDK patch `sdk_patches/0008`: `IGraphicsSystem::NoteSwapIssued` (VdSwap, after it wrote the `PM4_XE_SWAP`),
  `GetSwapCounts(issued, executed)` and `SetSwapObserver` (called on the GPU thread after every executed swap).
- The Present command carries the number of its swap: the swaps issued when the game's Present returned (it has
  called VdSwap by then; a game that calls it later gets the next number all the same).
- The renderer composes the frame at the Present command, as before, but into a frame image of the back buffer's
  size and format (three, round robin), and queues it. A queued frame is shown (copied into the back buffer, then
  the swap chain's Present) once its swap has executed: checked before every command, and when the queue wakes the
  renderer's thread (the swap observer wakes it; while it waits for commands it also looks every 5 ms). When several
  are ready the newest is shown; with two queued, the next Present shows the oldest first; one queued 100 ms is shown.
- Nothing waits on the renderer's thread: the command processor executes a swap only after the renderer has run
  the commands captured so far (the swap passes D71's signal gate), and those may include the next frame's Present.
- Presenting now ends DiligentCore's command buffer between the next frame's commands: the draw path's state caches
  are dropped then (`TargetsChanged`).

**Why:** Kameo's Bink videos showed isolated 30-50 ms frames on NativeXRenderer and none on the Xenos path. The game's
Bink code locks a video texture and now and then waits a vertical blank for the GPU (~16 ms, 30 times in 30 s at the
title screen, on both renderers: a probe in the game's GPU wait hook with its host stack). Its CPU runs a frame ahead of
the command processor, whose swaps kept an exact 60 Hz during those seconds (a probe in `PM4_XE_SWAP`). The SDK shows
frames at the swaps, so the delay never reaches the screen; NativeXRenderer showed them at the CPU's Present, 30 ms
apart. A first version with one composed frame waiting in the back buffer did not help: every frame's swap executed
after the next frame's Present had run (the CPU a full frame ahead), so every frame was shown early.

**Results:** Kameo's title screen video, 30 s of RTSS frame times: off 9-11 frames over 20 ms (max 33-35 ms), on none
(max 18.4 ms, as the Xenos path: 18.9); every frame shown at its swap, none early, late or skipped. The first level at
60 FPS: max 18.4 ms; at 120 FPS (`video_mode_refresh_rate=120`): max 9.8 ms; Gustavo's options in fullscreen 3440×1440
(ultrawide, fill, SMAA): every frame at its swap. The images as the Xenos path's, the videos' frames now at the same
moments. The cost: a frame is shown up to one frame later than at the Present call, as on the Xenos path. GRAW and
POTCAWE: with the option off, the observer at 3,843/3,843 and 1,128/1,128 and the same images; on (GRAW's training
mission at 120 FPS, POTCAWE's dock at 60), every frame at its swap, the same images.

**Revisit if:** a game presents without VdSwap, or calls VdSwap more than once per Present (the numbering would drift:
frames shown late or by the timeout); the option would then need the numbering per game.

## D87 — D79 withdrawn: a query's draws that write nothing are not counted (2026-10-20, Gustavo)

**Decision:** D79 is undone. Inside an occlusion query, a draw whose depth test always passes without writing is
normalized like any other (the SDK turns the test off); if it writes no color it has no target, is skipped, and
the query counts none of its samples. `DrawPath::SetCountingSamples` is gone. The Xenos path's equivalent, shared
SDK patch 0026, is removed from the series (25 shared patches again).

**Why:** Kameo has two features measured that way, each with two queries over one quad: a "total" query whose quad
writes no color and no depth and is never occluded, and a "visible" one with the scene's depth test. The light glows
(`sub_823550D8`) take their opacity as visible / total × the light's own (depth ALWAYS for the total); the sun
(`sub_8213C240`) takes visible / (0.75 × total) for a lens flare and a dimming of the sunlight (depth disabled
altogether for the total). With D79 and patch 0026 the glows' totals were counted, and in the Enchanted Kingdom's
forest the glows around the sun washed the image out and flickered on both renderers, at any scale and frame rate
(Gustavo). In one session at that spot on the Xenos path, with a temporary switch for 0026's behavior: counted, the
image was overexposed and flickering; not counted, both gone. Counting the sun's total (depth disabled, a temporary
switch too) changed nothing visible there. Xenia Canary's notes for its occlusion queries name Kameo (4D5307D2) among
the titles that look more correct when unresolved results stay zero, and Gustavo recalls the original's torches
without a glow around the flame. The guest GPU evidently counts no samples for
these quads (or the game expects none): both features stay off, as they were before D79.

**Results:** Kameo's first level: the torches without the glow quads (as before D79), the image otherwise unchanged
on both renderers, no new warnings. Gustavo at the forest spot with NativeXRenderer without D79: right, no haze and no
flicker. The sun's total stays 0 (the sun's dimming and flare are not computed, as before);
measured in the first level with a temporary probe of the game's variables: total 0, visible about 4,200 samples.

**Revisit if:** a game's effect measured by a quad that writes nothing is known to show on the console (a capture or
footage of the hardware); then count such draws for that game only.

## D88 — An inline draw followed by the game's own packets is still drawn (2026-10-21, Gustavo)

**Decision:** for a game that commits its inline draws itself (D77), the draw is handed on when the device's write
pointer is at the draw's end, as before, or past it within the same segment (less than 64 KB further): the game
committed the draw and then wrote packets of its own before the next device call. Those packets are not read. A
write pointer short of the end, or in another segment, still drops the draw (the warning of D77).

**Why:** in Kameo, D77's warning showed in two of Gustavo's sessions, once each (it logs once). A temporary probe
logged every case in a session of his: 20 in about 13 minutes, all from the same engine function (`sub_82351F88`, a
quad-list effect begun at `0x82351FE0`), the write pointer always 88 bytes past the end, the next call a SetTexture.
The 88 bytes are a cache coherency sequence the game's inlined D3D code writes right after committing the draw for a
buffer the CPU has just written (`COHER_STATUS_HOST` 0x03000000, `COHER_SIZE_HOST` / `COHER_BASE_HOST` with a 16-20 KB
range such as `0x1F987000`, then a `WAIT_REG_MEM` on the status). The draw was committed; NativeXRenderer dropped it,
and the effect was missing for that frame.

**Results:** Kameo, Gustavo playing the same places and missions again: the case logged once ("followed by 88 bytes
... drawn (D88)"), no draw dropped, no new warning. GRAW and POTCAWE have no such sequence at their spots.

**Revisit if:** a game writes packets that change the state of the next draw (register writes, constants) between
committing an inline draw and its next device call: they would have to be read then.

## D89 — The library's SDK changes are commits of the SDK's `recomp` branch (2026-10-21, Gustavo)

**Decision:** NativeXRenderer's eight changes to the ReXGlue SDK are no longer patch files in `sdk_patches/`: they are
commits 26-33 of the `recomp` branch of [ElGuslml/rexglue-sdk](https://github.com/ElGuslml/rexglue-sdk/tree/recomp),
after the 25 fixes the games share, on top of the official v0.10.0. The games use that branch as their
`thirdparty/rexglue-sdk` submodule; nothing is applied at configure time. The branch's `RECOMP.md` lists every
change. A library change that needs the SDK changed is a commit on `recomp` too, and the games move both submodules.

**Why:** with three games every SDK change was made by hand in several places: the shared series copied byte for
byte into each game's `patches/`, the library's series applied after it, the submodule left modified, and a
`checkout -- .` and a new configure whenever a patch changed. Removing patch 0026 (D87) took a commit, a configure and
a test in each game. One branch is one place: a change is one commit, a new upstream release is one rebase, and the
submodule is a plain checkout. The library gives up working with the official SDK plus its own patches; no project
uses it that way (`git format-patch c94f5eb..recomp` gives patch files back if one does).

**Results:** the branch's tree is the one the games built and tested with (the 54 files the 33 patches touch are
identical). KameoRecomp, GRAWRecomp and POTCAWERecompVulkan on the branch: built from a clean submodule, the same
images, the observers at 100 % (KameoRecomp `local_docs/18`).

**Revisit if:** another project wants NativeXRenderer with a different SDK.

## D90 — The SDK's `recomp` branch on upstream's nightly of 2026-10-02 (2026-10-21, Gustavo)

**Decision:** the `recomp` branch of ElGuslml/rexglue-sdk is rebased from v0.10.0 onto upstream's `development` at
`bd833a2` (the nightly `nightly-20261002-bd833a2a`, v0.10.0 and 24 later commits). The library's eight changes
(26-33) apply without conflicts and unchanged, and the library's code needs no change. The branch as it was on
v0.10.0 is kept as the tag `recomp-v0.10.0`, so the games' older commits still build.

Two shared changes are different on the nightly:
- **Change 5 is dropped** (`fullscreen_borderless_window`). Upstream is borderless at the desktop mode by default, and
  its `fullscreen_exclusive` switches the display mode.
- **Change 34 (the quit prompt) uses upstream's UI input blockers.** Before, it blocked the controller with its own
  code.

**Why:** the next work builds on upstream's new input code: the launchers on SDL3, then remapping the controller. That
code has vibration, dead zones, UI input blockers, hotplug notices and the real device subtype. The nightly also brings:
- **Display:** a fullscreen that switches the display mode; the monitor, window size and fullscreen applied without a
  restart.
- **Codegen:** `stwcx.` as an atomic compare-and-swap, and sync fences.
- **Logging:** the log is configured through `LogConfig`.

Every upstream commit left out makes the next rebase larger.

**Results** (KameoRecomp `local_docs/21`):
- **Codegen:** in KameoRecomp, GRAWRecomp and POTCAWERecompVulkan the same function lists and switch tables, and the
  gap finder finds nothing new. Kameo's reads of uninitialized registers are the same 93 benign cases.
- **The test of every game:** all six runs OK, the observers at 100 %, the CPU and the images within the runs before
  it.
- **The quit prompt and fullscreen:** the quit prompt behaves as before in Kameo and POTCAWE. Borderless and
  exclusive fullscreen work with this library's swap chain and with the Xenos path.

**Revisit if:** the next upstream release or nightly conflicts with one of the library's changes: rebase again, the
same way.

## D91 — The SDK's dialogs make their textures with the drawer they are drawn with (2026-10-22, Gustavo)

**Decision:** no change in the library for the achievement icons. The SDK's `recomp` branch (changes 37 and 38) makes
every texture of its ImGui dialogs with the `ImGuiDrawer`'s current immediate drawer, which is this library's
`Overlay` while NativeXRenderer draws (D75):
- the font atlas, now made on Dear ImGui's request (`ImGuiBackendFlags_RendererHasTextures`): `Overlay::CreateTexture`
  is called again whenever the atlas changes (new glyphs or sizes), and the records keep the old texture alive until
  they are drawn;
- the achievement icons (`AchievementIconCache`), which were made with the SDK presenter's drawer: `Overlay::Draw`
  skipped them (it draws only the textures it made), so the toast and the F7 list had no icons with NativeXRenderer
  (seen in Kameo, 2026-10-22).

**Why:** the plan for the achievements (POTCAWERecompVulkan `local_docs/10`) expected the library to draw
`ImmediateTexture` images of the SDK's drawers on its swap chain. The textures it could not draw belonged to the
presenter's drawer, which NativeXRenderer detaches; making them with the drawer the dialogs are drawn with is the
SDK's contract for "bring your own renderer", and keeps the library free of the SDK's D3D12 and Vulkan objects.

**Results** (POTCAWERecompVulkan `local_docs/14`): the achievement toast and the F7 list with the game's icons and
Barlow text on NativeXRenderer and on the Xenos path; the quit prompt in the same style; the test of every game
(recomp-tools, 2026-10-22): all six runs OK, the observers at 100 % (Kameo 4,129/4,129, GRAW 1,292/1,292, POTCAWE
1,128/1,128), the images within their limits.

**Revisit if:** a dialog draws a texture made outside the `ImGuiDrawer` (for example a game's own `ImmediateDrawer`
calls): it would still be skipped.

## D92 — Shadow maps at a scale of their own: the launcher's shadow quality (2026-10-22, Gustavo)

**Decision:**
- **`native_x_renderer_shadow_scale`** (read at startup; 0 by default): when it is above the render scale, the shadow
  maps are drawn at that scale on both axes. The launchers' "Shadow quality" row writes 0 (Original: the render scale,
  as everything else), 2 (High) or 4 (Ultra): at least twice or four times the game's resolution, never below the
  render scale (Gustavo's choice of fixed sizes over a multiplier: at 1440p POTCAWE's 1024² maps are 2048² in Original
  and High and 4096² in Ultra; the memory stays bounded). It is capped where a 2048² map would exceed the largest
  texture.
- **Which surfaces are shadow maps, with no game code:** a depth surface drawn or cleared with no color surface bound,
  which is not of the game's output size. The first such use marks the surface (`RenderTargets::MarkShadow`, keyed as
  targets are); from then on:
  - a draw with no color surface, a clear (whatever is bound) and a resolve from it use its target at the shadow
    scale;
  - a draw that binds a color surface with it uses its target at the render scale, so that both attachments are at one
    scale.
- **Resolves from a shadow map** go to a resolved texture at the shadow scale (`ResolvedTexture::shadow`, part of its
  key), and the destination rectangle is scaled by that texture's scale. Fetches sample it with normalized
  coordinates, so its size does not matter to them.
- **The slope-scaled depth bias** is multiplied by the target's scale (the larger axis), as the SDK's Xenos path
  multiplies it by its resolution scale: the slope is per host pixel, so at a higher scale the same factor would give
  less bias. At the render scale this changes nothing at 1×; POTCAWE sets no polygon offset at the dock (probe, below).

**Why:**
- **Gustavo's request** (the launcher's row, shown as "coming soon" since Launcher 2's phase 1; his choice of fixed
  sizes).
- **No game hooks needed.** Shadow maps are the passes that draw depth only: POTCAWE's two cascades (a 1024² float24
  surface, pitch 1040, bound with no color target: trace `potcawe_013`, `rt0=0x0`) and Kameo's 768² and 1024² maps. The
  scene, a depth prepass or the HUD are of the output size or bind a color target.
- **The clear goes to the shadow target whatever is bound.** POTCAWE clears its shadow maps with the XDK's ClearF,
  which binds an aliased color surface for its rectangle (pitch 520, 4× MSAA). Taken by the binding, that clear went
  to the target at the render scale; the shadow target was never cleared, the second cascade was drawn over the
  first, and characters got large dark shapes instead of their shadows (runs 398 and 399, 4× and 2×; run 400, a forced
  4× render scale, right; run 401, the clear fixed, right).
- **The translator's baked scale** (D37) reverts the render scale, not the shadow scale, in the texel offsets of
  resolved textures: a fetch offset into a shadow map spans the render scale's host texels. POTCAWE's shadow fetches
  are point samples (`tfetch3D`, four per pixel), whose footprint stays within a guest texel either way; the image at
  Ultra matches a forced 4× render scale (below).

**Results** (POTCAWERecompVulkan `local_docs/19-shadow-quality.md`):
- **Image:** at the dock in a 1280×720 window, Ultra (4096²) gives Jack's and the sailors' shadows smoother edges than
  Original (1024²), and the same shadows as a forced 4× render scale.
- **Cost** (`gpu_ab`, the dock, 60 FPS): at 1×, 1.73 → 1.91 ms of GPU time per frame (17.8 → 19.0 %); at 2×, 3.50 →
  3.64 ms (28.5 → 29.0 %). Memory: +128 MB for the 4096² depth target and +128 MB for its resolved texture (two
  slices).
- **Polygon offset:** a temporary probe saw none at the dock (no draw with a slope or constant bias).
- **The test of every game** (recomp-tools, defaults): all six runs OK, observers at 100 % (Kameo 4,114/4,114, GRAW
  1,381/1,381, POTCAWE 1,128/1,128), the images within their limits. With the shadow scale at 4: Kameo's two maps found
  and at 3072² and 4096², its image within its limit; GRAW's none.

**Limits:**
- **GRAW's shadow pass binds a color target** (a 1024² `8_8_8_8` surface with its 1024² depth): it is not found, and
  GRAW's launcher has no row (`game.h`'s `kShadowQuality`).
- **A shadow map drawn into a color surface** (POTCAWE's point light cube in level 3, `k_32_FLOAT`, D51) keeps the
  render scale.
- **The first frame's clear** of a shadow map, before its first draw marks it, goes to the render scale's target, which
  is then unused and freed after a minute (D52).

**Revisit if:** a game draws depth only into a surface that is not a shadow map and that something else of the render
scale then reads by pixel position, or a game's shadow fetches use offsets of more than a texel.

## D93 — A texture's size in a game's constant: the host's, for a resolve result (2026-10-22, Gustavo)

**Decision:**
- **`Profile::texture_size_constants`:** a game lists the float constants in which it gives its shaders the size of a
  texture they sample, `(width, height, 1 / width, 1 / height)`, with the stage and the texture's fetch constant.
- **At each draw** whose shader of that stage reads the constant and samples that fetch constant: when the texture
  bound there is a resolve result whose host size differs from its guest size (`Textures::Resolved`), and the constant
  holds exactly the guest size, the uploaded constant gets the host size instead (the register file is unchanged). The
  first time, the log says so.
- **POTCAWE's profile:** the pixel shaders' c38, fetch constant 8 (its shadow maps).

**Why:**
- **D92's shadow scale changed nothing to see** (Gustavo, 2026-10-22, at 3440×1440: Original 2752×2048 and Ultra
  4096² looked the same, with the same jagged edges on Jack's shadow). POTCAWE's shadow-receiving pixel shaders (the nine
  dumped at the dock, `6B954BAB187F64D2` and the others with `tfetch3D … tf8`) filter the map themselves:
  `floor(uv × c38.xy) × c38.zw`, four point samples at that texel's corners, blended by `frac(uv × c38.xy)`, with
  c38 = (1024, 1024, 1/1024, 1/1024). On a larger map those samples land on the 1024 grid: one host texel of each block
  is read, and the shadow is the 1024² one whatever the map's size, at the render scale (D37) as with the shadow scale.
- **With the host size in c38** the same filter runs on the host's texels: Original gets the render scale's map (2048²
  at 1440p, which was drawn and wasted until now), High and Ultra theirs.
- **Matched by value and by use:** three other pixel shaders read c38 without sampling fetch constant 8, with another
  meaning; they are left alone, and so would be a constant that does not hold the guest size.
- **The game's knowledge stays in its profile** (rule 1): which constant holds which texture's size is POTCAWE's; the
  library only swaps a size it can check.

**Results** (POTCAWERecompVulkan `local_docs/19-shadow-quality.md`, the dock):
- **At 1×:** Ultra's shadows sharp (Jack's hair, sword hilt and hat drawn), Original's as before (1024², nothing to
  change).
- **At a forced 2×:** Original sharper than before (2048² used), Ultra sharper still.
- **The test of every game** (recomp-tools, 1280×720 windows, where the render scale is 1 and nothing is swapped): all
  six runs OK, observers at 100 % (Kameo 4,160/4,160, GRAW 1,285/1,285, POTCAWE 1,128/1,128), the images within
  their limits. Kameo and GRAW set no entries: D93 does nothing there.

**Limits:** the first frame at a level may sample a map resolved at the render scale before the shadow pass is marked
(D92), with the size it has: right for that frame.

**Revisit if:** a game passes a texture's size in another layout (only the width, texel size first): a field for the
layout.

## D94 — The scene copied twice a frame: antialiased once (2026-10-23, Gustavo)

**Decision:**
- **`Profile::scene_resolve_once`:** when true, only the first resolve of each frame that D41 / D65 take for the
  finished scene (the profile's callers, the game's output size) is antialiased; the flag is reset at each Present.
  False (the default): every one, as before.
- **Kameo's profile sets it.**

**Why:**
- **Kameo copies its scene twice a frame through the same calls:** the first post-processing pass (the scene with its
  fog) and the bloom composite, both from `0x820DC4B0 < 0x8227AE6C`, both 1280×720 into the same texture
  (`0x82758880`; the level trace of KameoRecomp `local_docs/08`). The callers and the destination cannot tell them
  apart, so FXAA or SMAA ran twice in every frame of play.
- **Measured** (KameoRecomp `local_docs/23-gpu-cost-4k.md`, Gustavo's garden at 3840×2160 and 120 FPS, RenderDoc's GPU
  duration per event): the frame 6.31 ms, SMAA 0.91 ms of it in two runs of a copy, the edges, the weights and the
  blending. With the option: one run (~0.32 ms in the first level's frame), about 0.45 ms a frame less at 4K.
- **The first copy rather than the last:** the last one cannot be known when it comes, and between the two Kameo draws
  only the bloom's downsampled passes and one full-screen composite, with no geometry: the edges are the first copy's.
- **Off by default:** GRAW and POTCAWE copy their scene once a frame.

**Results:** the test of every game (recomp-tools), all six runs OK: Kameo with its profile setting it, the observer at
100 % (4,154/4,154) and the image within its limit (the same difference to the baseline as before, 10.35); GRAW
(1,285/1,285) and POTCAWE (1,137/1,137) unchanged. A RenderDoc capture of Kameo's first level at 3840×2160 shows one
SMAA run.

**Revisit if:** a game whose first copy of the frame is not the one with the edges (geometry drawn between two
copies): the copy's index in the frame as the profile's choice.

## D95 — A resolve through an MSAA surface reads the single-sampled target drawn at its EDRAM (2026-10-24)

**Decision:**
- **Each host target stamps its last write** (`HostTarget::written`): every draw stamps the targets bound to it,
  every clear and fill the one it clears, the promotion of a reduced target (D49) the full one, in one increasing
  order (`g_target_writes`).
- **At a resolve from a multisampled color surface**, `RenderTargets::FindMsaaAlias` looks for a single-sampled color
  target at the render scale with the same EDRAM base and storage format and the pitch the samples take: twice the
  surface's for 4x MSAA, the same for 2x. A 4x pixel is 2×2 samples and a 2x one 1×2 (one above the other), stored as
  that many pixels of the 1x surface, as the SDK's EDRAM lays them out. When that target was written after the
  surface's own, the resolve copies from it: the source rectangle times the samples, filtered to the destination's
  size (`kColorScaled`, a factor of 2 per axis that a linear sample at each destination pixel's center averages
  exactly), and the resolve's clears (0x100, 0x200, D80) go to that target too. The first time, the log says so.
- **A resolve of one sample** (fragment bits) through such an alias is averaged, with a warning once.

**Why:**
- **Guitar Hero: Metallica's songs were covered in noise and stripes** with NativeXRenderer (2026-10-24): the engine
  draws its 1280×720 scene into a 1x surface at EDRAM base 0 (pitch 1280), binds a 640×360 4x MSAA surface at base 0
  (pitch 640) and resolves it with no draw in between, a 2×2 average of the scene for its post-processing (the
  RenderDoc capture: that resolve's host target, never drawn, held garbage, which the post-processing spread over the
  scene). On the console both surfaces are the same EDRAM; NativeXRenderer keys host targets by the surface's shape
  (D60), so the 4x surface had a target of its own that nothing drew into.
- **Ordered by writes, not by frames**: the same EDRAM can be drawn through either surface; the target written last
  holds what the EDRAM holds.
- **Color only**: depth through an aliased MSAA surface has not been seen; a resolve averages depth samples, which
  no game reads as a downsample yet.

**Results** (GHMetalRecomp, 1280×720 window): the log names the alias (640×360 4x reads the 1280×720 target, base 0);
the career's opening cinematic and its first song in the arena are clean, at 60 FPS. The observer is unaffected (it
compares the guest's draws, 654 of 654 in a song).

**Limits:** a 1x target at a reduced scale (D49) is found only after its promotion; a surface partly covered by the
alias reads what the alias has there.

**Revisit if:** a game resolves depth through an aliased MSAA surface, or draws through a multisampled surface and
resolves through a single-sampled one (the opposite direction: a copy of each sample).

## D96 — A resolved texture that still holds its resolve is freed by time only above a memory budget (2026-10-24, Gustavo)

**Decision:**
- **D52's check stays** (every 600 frames, the resolved textures unused for a minute), with two outcomes:
  - **an invalidated texture is freed** as before: its guest memory holds newer data (D70, D74), so no fetch finds
    it again;
  - **one that still holds its resolve is kept** while all the resolved textures take at most
    `native_x_renderer_resolved_memory_mb` (384 MB by default, the soft limit of the SDK's cache for guest
    textures). Above it, the least recently used are freed first, until the total is under it.
- **0 restores D52's behavior**: freed after a minute unused.
- **Render targets are unchanged.**

**Why:**
- **Guitar Hero: Metallica's stage under a blocky pattern.** In Gustavo's play with NativeXRenderer (SMAA,
  3440×1440) the pattern appeared now and then, in songs and in the pause menu.
  - The RenderDoc capture: the post-processing's full-screen composite blends the sharp and the blurred scene
    through a 128×64 k_8 mask at 0x76ED000, and read that mask as a guest texture, which held garbage.
  - The engine resolves the mask once, when the career's first song loads. It samples it only in the pause menu,
    on the failed-song screen and in some moments of a song.
  - After a minute without those, D52 freed the mask, which the console's memory would still hold. The log has
    "a draw reads guest memory at 0x76ed000 ... freed unused", and the reads ("fetches ... read guest memory a
    resolve had written") at each of the five moments he dumped a frame.
- **D52's premise does not hold for every game.** D52 assumed that what a game resolves only now and then it
  resolves again before sampling it. That holds for Kameo's journal pages; GRAW's Cross-Com pictures (D74) and
  this mask are resolved once and sampled for minutes.
- **A budget keeps D52's bound.** Kameo's 64-minute session at 3840×2160 freed 90 resolved textures (551 MB).
  GH Metallica's 22 take 117 MB at 3440×1440.

**Results** (GHMetalRecomp, 1280×720 window, the career's first song): reproduced with D52's minute shortened to
120 frames, a local change for the test only.
- **With the budget at 0:**
  - the stage under the blocky pattern in the song and in the pause menu, as in Gustavo's screenshot;
  - the mask and two 512×64 textures read from guest memory: 500 to 3,600 such reads every 600 frames.
- **With 384 MB:** clean, no such read, no resolved texture freed (19 kept), 60 FPS.
- **Gustavo's play** (3440×1440, SMAA): no blocky stage.
- **The test of every game** (recomp-tools): all six runs OK, the observer at 100 % (Kameo 4,114/4,114, GRAW
  1,381/1,381, POTCAWE 1,128/1,128), Kameo's image within its limit (10.01, as before). GRAW and POTCAWE also took
  D94 and D95 with it.

**Limits:** above the budget the least recently used texture that still holds its resolve may be one the game
samples later; the log's line names it when a draw reads there.

**Revisit if:** a game's resolved textures pass the budget in normal play (the log's device memory line), or a
game resolves into ever new addresses without its memory being written in between (they would stay up to the
budget).

## D97 — Guest memory pages rewritten every frame are compared by hash, not watched (2026-10-25)

**Decision:**
- **A page found written again 8 times, each within 16 frames of the last, is left unwatched.** It stays invalid:
  every request hashes it and copies it if it changed (D35's hash), and nothing protects it, so the game's writes
  there no longer fault. After 120 frames unchanged it is watched again. `native_x_renderer_unwatch_rewritten`
  (on) turns it off.
- **Texture data and resolve destinations stay watched**: the texture cache and the resolved textures (D70) learn
  of the game's writes through the watches. Pages the texture cache requests, or a resolve wrote, are always
  watched; one that was unwatched fires the invalidation for its page when it becomes so.
- **Those pages are made valid as written by the GPU.** The SDK widens the invalidation around a CPU write up to
  256 KB, but not across GPU-written pages; the flag has no other use there. Texture pages then stop the widening:
  a write to one texture page no longer invalidates the textures around it.

**Why:**
- **The renderer thread in GH Metallica's songs** (`native_x_renderer_thread`): 4.8 ms of CPU per frame, 56 % of a
  core at 120 FPS (the frame rate GHMetalRecomp now offers), and more than one core at 240. Sampled by function,
  `SharedMemory::RequestRanges` took 59 % of its busy time:
  - VirtualProtect, protecting the requested pages again (`MakeRangeValid`), 26 %;
  - XXH3, hashing pages requested again unchanged, 19 %;
  - the shared memory's lock, held by the game's thread while it handled its faults, 10 %.
- **What was rewritten.** Counted per frame:
  - a ring buffer of about 18 MB, rewritten about every 10 frames (450 pages a frame);
  - 20 single pages of small textures, rewritten every frame (a few of them three times).
  - 35 faults a frame, each invalidating up to 64 pages around it, so about 1,000 pages (450 of them texture pages)
    were protected again and hashed again every frame.
- **Hashing costs less than watching** for such pages: a 4 KB page hashes in a fraction of a microsecond; a
  protection is a system call, and a fault an exception, a system call and the lock.
- **Exact invalidation everywhere was worse:** with every page marked as GPU-written, the ring buffer faulted
  once per page (470 faults a frame) until its pages were unwatched. The widening stays for the other pages.

**Results** (GHMetalRecomp, 1280×720 window, the career's first song, the bot):
- **The renderer thread**: 4.8 → 2.9 ms of CPU per frame; at 120 FPS 56 → 36 % of a core, at 60 FPS 29 → 18 %.
  VirtualProtect 26 → 1.5 % of its busy time, the lock 10 → 3 %.
- **Per frame:** about 6,100 pages unwatched (the ring buffer), 8.5 MB of them hashed; 27 faults (25 on the small
  textures' pages), 33 pages protected again.
- **The whole process:** 2.06 → 1.65 cores at 120 FPS, 1.17 → 0.90 at 60. GHMetalRecomp's own change to its
  D3D library's waits for the GPU is in that count too.
- **The images:** the same (the stage, the band, the highway, the failed-song screen).

**Limits:**
- An unwatched page is hashed at every request, several times a frame when several draws read it.
- A page that is both a vertex buffer and a texture is unwatched until the texture cache requests it: a texture
  there can miss one change (the invalidation is fired when the page becomes watched again).

**Revisit if:** a game rewrites texture data every frame in large amounts (it stays watched: the faults remain), or
its uploads per frame (each ending the render pass) become the larger cost: GH Metallica has about 450 a frame.

## D98 — Uploads ahead: the queued draws' vertex and index data uploaded in one batch (2026-10-25)

**Decision:**
- **A draw whose own requests copied** (its vertices, indices or textures; the render pass is ended for them anyway)
  **looks at the draws queued behind it before it draws** (`CommandQueue::Peek`, the renderer's thread only): their
  register records applied to a copy of the registers the ranges come from (the fetch constants, `VGT_DRAW_INITIATOR`,
  `VGT_DMA_BASE`), the vertex fetch ranges their vertex shaders use and their index ranges gathered
  (`DrawPath::AddDrawRanges`), up to `native_x_renderer_upload_ahead` draws (256) or the frame's end, and requested at
  once (`DrawPath::UploadAhead`): their copies are recorded with the draw's own.
- **Each draw still requests its own ranges when it runs**, finding them uploaded; a draw whose vertex shader was
  not analyzed yet is not looked at (it is analyzed at its own draw).
- **Within a window, an unwatched page (D97) is hashed once**: the draws' requests skip a page the window already
  hashed (`GuestMemory::BeginWindow` / `EndWindow`); an inline draw's restore clears that for its pages.
- **Resolves do not end a window**: a resolve writes the mirror on the GPU after the window's copies, and the pages it
  made valid are not uploaded again. Only the frame's end does.

**Why:**
- **Every upload ended the render pass.** GH Metallica's songs at 3440×1440, 160 FPS: about 440 copies a frame, and
  the draws interrupted by copies 193–223 times a frame (RenderDoc). Each interruption stores and loads the render
  targets again (3440×1440 color and depth), and waits behind barriers.
- **What the copies were** (a temporary count): per 100 draws, 46–51 copies of guest memory read as vertices and
  indices, about 1 of converted indices, about 1.4 of texture data, none of inline data restored.
- **The queue is deep enough:** at a draw, on average 200–250 commands were queued behind it, more than 64 for over
  90 % of the draws (a temporary count).
- **It is safe by the queue's design (D71):** the game's thread writes a draw's data before queueing it and reuses
  it only after the command processor's next signal, which waits until this thread has run every queued command. So
  the data of every queued draw is as it will be when the draw runs. Inline draws (whose memory the D3D library
  reuses on its own schedule) still restore their copies at their draw, as before.

**Results** (GHMetalRecomp, the career's first song, the bot):
- **The GPU, at 3440×1440, 160 FPS, ultrawide, SMAA:** NativeXRenderer's frame timer 4.5–5.6 → 2.7–2.9 ms a frame.
  Two RenderDoc captures: draws interrupted by copies 223 / 193 → 9 / 6 a frame; every event's GPU time 4.41 / 4.23
  → 2.94 / 3.12 ms; the scene's draws at the output's resolution 1.75 / 1.62 → 0.78 / 1.00 ms; the copies 0.84 / 0.72
  → 0.52 / 0.43 ms.
- **The renderer thread, at 1280×720, 120 FPS** (the same session with `native_x_renderer_upload_ahead = 0`): 2.86 →
  2.59 ms of CPU a frame; unwatched pages hashed 10.4 → 5.3 MB a frame; 4.8 windows a frame, about 100 draws each.
- **Earlier versions:**
  - windows ended at resolves (31 a frame in GH Metallica): 37 windows of 13.5 draws, 2.65 ms; without the window's
    hashing rule the unwatched pages were hashed twice (20 MB a frame);
  - a window opened by every draw, copying the whole register file (80 KB): in the test of every game GRAW's renderer
    thread went 2.56 → 3.09 ms and POTCAWE's 3.05 → 3.77 ms, with 607 and 397 windows a frame of 2–3 draws (their
    queues are short, and they upload little: 81 and 66 KB a frame). Opened only by a draw that copied, with the few
    registers it reads: GH Metallica 4.8 windows a frame of about 100 draws, 2.86 → 2.59 ms.
- **The images:** the same (the stage, the band, the highway, the HUD).
- **The CPU at 3440×1440:** at 120 FPS the process 1.54 → 1.45 cores, the renderer thread 34 → 30 % of a core
  (60 s of the song). At 160 FPS the renderer thread rose (57–66 → 86–87 % of a core): without D98 the GPU was nearly
  saturated (4.9–6.0 ms of the 6.25), and the thread was blocked behind it part of the time; per frame it took
  4.4–5.3 ms of CPU without D98 and 5.0–5.6 ms with it. Of that, 2.3–3.4 ms a frame is spent in DiligentCore's
  `Present` at this size, with D98 or without (a temporary timer; not at 1280×720): [performance.md](performance.md).
- **The test of every game** (recomp-tools, run 2026-10-25_133912): all OK, observers 4146/4146 (Kameo), 1285/1285
  (GRAW), 1124/1124 (POTCAWE); renderer CPU Kameo 5.94 → 5.80 ms, GRAW 2.56 → 2.41, POTCAWE 3.05 → 3.14 (within its
  runs' 3.05–3.65); 5.1, 6.6 and 5.4 windows a frame.

**Limits:** a draw whose vertex shader is new is not looked at; texture loads still end the render pass where they
happen (about 1 % of the draws in GH Metallica).

**Revisit if:** a game is found to rewrite a queued draw's data before the command processor's next signal (the draw
would show the data as the window found it), or its queue is shallow (fewer draws per window).

## D99 — The swap chain acquires the next image when it is needed, and waits for it asleep (2026-10-25)

**Decision:**
- **DiligentCore patch `0007`** changes the Vulkan swap chain's image acquisition:
  - **`Present` no longer acquires the next image at its end.** The first `GetCurrentBackBufferRTV()` after it does,
    or the next `Present` (or `Resize`, when the swap chain is minimized). NativeXRenderer draws a frame into its own
    render targets and asks for the back buffer only to compose the frame at its `Present` command, about a frame
    later.
  - **`AcquireNextImage` asks with a timeout of 0.** While no image is free it sleeps 200 µs at a time (a
    high-resolution waitable timer, the way the games' waits sleep) and asks again.
- NativeXRenderer itself is unchanged: `Present(0)`, 3 images, at most 2 frames in flight (D22).

**Why:**
- **Where the time went.** GH Metallica's songs at 3440×1440 in a borderless window, 160 FPS (the display at 160 Hz):
  the renderer thread spent 2.1–3.5 ms of every frame in `vkAcquireNextImageKHR` at the end of `Present` (a temporary
  timer; the flush took 0.06 ms, `vkQueuePresentKHR` 0.09 ms), and it was CPU time: NVIDIA's driver spins inside the
  call while it waits. In a 1280×720 window the call took 0.002 ms.
- **It waits for the display, not for the GPU.** Acquired at the end of the next frame instead, about 6 ms later
  and long after the GPU had finished (2.7–3.2 ms a frame since D98), the call still took 2.1–3.5 ms (4.3 at most).
  With frames presented as fast as the display shows them, the presentation engine holds the images until the
  display's next refresh frees one.
- **The deferral alone saves no CPU, but improves the pacing:** the frame interval's worst per 600 frames went
  7.31 → 6.73 ms (median of the song's windows). The sleeping alone saves the CPU but worsens it (7.50 ms). Together
  they save the CPU and pace better than before (7.04–7.12 ms).

**Results** (GHMetalRecomp, the career's first song, the bot; 3440×1440, 160 FPS, ultrawide, SMAA; per 5 s window
during the song, 19–23 windows a run; the variants compared in one build through a temporary switch):

| Variant | Process | Renderer thread | Interval, worst per 600 frames (median) |
|---|---|---|---|
| Before (acquired at `Present`'s end, waiting in the driver) | 2.17 cores | 0.78 | 7.31 ms |
| Deferred, waiting in the driver | 2.14 | 0.79 | 6.73 ms |
| Acquired at `Present`'s end, sleeping | 1.71 | 0.38 | 7.50 ms |
| **Deferred, sleeping (patch `0007`)** | **1.60, 1.67** (two runs) | **0.37, 0.38** | **7.12, 7.11 ms** |
| Patch `0007`, the clean build | 1.68 | 0.39 | 7.04 ms |

- The average interval stayed at 6.26 ms in every variant; the images are the same.
- After it, 60 % of the renderer thread's stack samples wait on the queue's condition variable (idle), and no stack
  sample is in the acquisition.
- **Earlier tries:**
  - 5 swap chain images: the acquisition still waited in the songs (process 2.05 cores).
  - A sleeping wait for the GPU before `Present` (on the frame fence): 1.67 cores, but the pacing worse (the average
    interval 6.29–6.31 ms, the worst 8.8–9.7 ms): it waited for the wrong thing.
  - Sleeping 100 µs or 50 µs at a time: no change (1.71 and 1.67 cores, 7.23 and 7.14 ms).
- **The test of every game** (recomp-tools, 1280×720 windows, run 2026-10-25_163922): all OK, observers 4171/4171
  (Kameo), 1288/1288 (GRAW), 1128/1128 (POTCAWE); renderer CPU Kameo 5.80 → 5.75 ms, GRAW 2.41 → 2.35, POTCAWE
  3.14 → 3.15.

**Limits:** the composition starts up to 200 µs (and the timer's wake-up) after the display frees an image; the
measured pacing is still better than before.

**Revisit if:** a driver blocks in `vkAcquireNextImageKHR` with a timeout of 0 (the specification says it returns
`VK_NOT_READY`), or presentation moves to a thread of its own or to `VK_KHR_present_wait`.

## D100 — A shader's float constants copied a run at a time (2026-10-26)

**Decision:** before each draw, the float constants a shader uses are copied into its constant buffer one run of
consecutive registers at a time (one `memcpy` per run), not one register at a time. The constant that D93 swaps for a
texture's host size is overwritten in the copy; the object motion's copy (D48) takes the same runs.

**Why:**
- **Where the time went.** Kameo, Gustavo's spot (the save "Kameo" in the Enchanted Kingdom, the camera turned with R3
  twice to the meadow; 3440×1440, 120 FPS), about 3,850 draws a frame: the renderer thread took 5.8–6.0 ms a frame,
  70 % of a frame at 120 FPS. Its stack samples resolved to source lines (a sampler with `SymGetLineFromAddr64`):
  the loop that gathered the float constants register by register (a bit scan and a 16-byte copy for each) took
  about 14 % of the thread's samples, more than any other single part; DiligentCore's `SetPipelineState`,
  `DrawIndexed` and `CommitShaderResources` together 19 %.
- **Shaders use ranges.** Matrices, bones and lights are consecutive registers, which the register file keeps in
  order: a run is copied as it is.

**Results** (the same spot, one session, the old and the new copy switched by a temporary flag file every 18 s,
three rounds; the log's 600-frame windows inside each phase):

| Copy | Renderer CPU per frame | Draws per frame |
|---|---|---|
| Register by register | 6.03, 6.08, 6.01, 6.08, 6.06, 5.93, 6.01 ms | 3,754–3,946 |
| **A run at a time** | **5.10, 5.04, 4.97, 4.95, 5.06, 4.98 ms** | 3,819–3,871 |

After it the copy is 3 % of the thread's samples. What is left of a draw's CPU, by share of the thread's samples:
DiligentCore's pipeline switch, draw and descriptor sets (7.8, 6.8, 4.6 %), the system constants (3.0 %), the
textures' views, requests and samplers (6 %), the vertex data's ranges (2.2 %), the primitive processor (1.8 %), the
pipeline lookup (1.3 %); outside the draw, the register records (5 %) and the timing of every command (2 %).

**Revisit if:** a shader's constants are mostly isolated registers (the runs are then single registers: no worse).

## D101 — Draws into offscreen targets wait for their pipelines (2026-10-27)

**Decision:** a draw whose first target (the first color target, else depth) is not of the game's output size waits
for its shaders' translations (D34) and its pipeline (D28) instead of being skipped, up to 3 s
(`native_x_renderer_wait_offscreen_pipelines`, on). The scene's draws, into targets of the output's size, are still
skipped while theirs are created. The log's creation line counts the draws that waited and for how long.

**Why:**
- **A skipped draw can leave a target undefined for good.** A target is created with undefined contents; the game
  draws or clears it before resolving it. When the draw that fills it is skipped, the resolve copies garbage, and a
  texture the game renders once keeps it: GH Metallica's post-processing mask (128x64, D96), drawn at the career's
  first song load, and its 320x180 blurred copies of the scene. Gustavo's first run of the released beta (an empty
  pipeline storage) showed the song's intro in blocks; the same with an empty storage here covered the whole opening
  cinematic in stripes, for about 25 s.
- **Only a first run, or a new scene, has pipelines to create** (D42 prepares the stored ones at startup), so the
  waits are short and rare; offscreen passes are few next to the scene's draws, which keep D28's "a frame late".

**Evidence:** GHMetalRecomp `local_docs/16-first-run-garbage.md`. GH Metallica, the career's first song at
3440x1440, the pipeline storage deleted before the run: without D101 (`ghmetallica_293`) stripes over the opening
cinematic; with it (`ghmetallica_294`) a clean image, and 1 to 12 offscreen draws waited per 600 frames, 1.5 to 32 ms
in all, at most 7.7 ms for one draw.

**Revisit if:** a game's scene is drawn into a target of another size than its output (the scene's draws would wait),
or a game draws offscreen passes every frame with new shaders often enough for the waits to show.

## D102 — A segment change outside any tracked call is not read as packets (2026-10-27)

**Decision:** the tracker reads nothing for a `KickSegment` or `NewSegment` called outside any tracked call, as it
already did for one inside a call (rule 10 of xdk-d3d-reference.md).

**Why:**
- **The kick's gap.** GH Aerosmith (XDK 2.0.6683) kicks command buffer segments outside the D3D calls the tracker
  hooks, several times a frame. The kick writes ten dwords, `INVALIDATE_STATE` and two `EVENT_WRITE_SHD` marks, and
  continues with the write pointer aligned up to 32 bytes, as XDK 2417's kick does (GRAW). The 4 to 7 dwords in
  between are never written: they hold packets from an earlier lap of the ring, which the GPU does not execute. The
  tracker read such a kick like any call, from the write pointer at its entry to the one at its return, so it read
  them as packets: most often a header whose length runs past the end ("not fully" read calls in the observer's
  report), now and then a complete old register write.
- **The stage dark for a frame.** Such writes were the window offset and scissor (`PA_SC_WINDOW_OFFSET`,
  `PA_SC_WINDOW_SCISSOR_TL`, `PA_SC_WINDOW_SCISSOR_BR`) of an earlier pass: the bloom's 320x180, the crowd sheets'
  256x512, a 128x64 one. The scene's draws up to the next write of the scissor were clipped to that size, so most of
  the stage stayed black, and what came after it (the HUD, part of the scene) was drawn. Gustavo saw the stage flicker
  in songs, with NativeXRenderer only, at 60 and 160 FPS: about one frame in 450.

**Evidence:** GHAeroRecomp, a Quickplay song at 160 FPS, with temporary probes (removed). The scene's brightness read
back at its first resolve: 25 to 43 single dark frames per song. The constants, fetch constants and render state of
every draw into the scene's target, kept for the last 12 frames: in 23 of 25 dark frames, 28 to 212 scene draws had
an earlier pass's `PA_SC_WINDOW_SCISSOR_BR` (0x00B40140, 320x180, in the first) where both neighbors had 0x02D00500,
and nothing else differed. The window registers' writes the tracker read, per frame: the dark frames' came from a
kick's scan, whose bytes were the two marks followed by an old `00022080 00000000 00000000 00B40140` (or 0x02000100,
0x00800040). Not the GPU: with the GPU finishing each frame
before the next, the dark frames stayed. With D102: no dark frame in a whole song, none in 1,000 screenshots (3 to 7
before), and the observer at 100 % over 7 frames of a song, no call "not fully" read.

**Revisit if:** a game writes state packets inside a kick it calls on its own: those would be lost (the observer's
render state mismatches would show them).

## D103 — D24S8 depth on GPUs without D24_UNORM_S8_UINT (2026-10-27)

**Decision:**
- The guest's D24S8 depth targets are `D24_UNORM_S8_UINT` where DiligentCore reports that format as a depth target
  that can also be sampled (`GetTextureFormatInfoExt`), and `D32_FLOAT_S8X24_UINT` otherwise, as D24FS8's always
  are; the SDK's Vulkan backend chooses the same way. The log says so once when it takes the fallback.
- What read the guest's depth format from the host format reads it from the guest's: the packed depth words of D64
  (`HostTarget::depth_float24`), which are unorm24 for D24S8 whatever the host stores.
- Stored pipelines (D42) whose depth format is `D24_UNORM_S8_UINT` are prepared with the fallback on such a device
  (a storage written on another GPU): the same state its draws ask for.
- The depth bias stays the guest format's, as on the SDK's Vulkan backend. With a float depth target Vulkan scales
  the constant factor by the primitive's exponent, `2^(e-23)`: unorm24's step `2^-24` for depths from 0.5 to 1,
  smaller nearer the camera.

**Why:** AMD's Vulkan drivers do not offer `D24_UNORM_S8_UINT` as a depth attachment (the specification requires
it or `D32_SFLOAT_S8_UINT`; Mesa's bug 106528 was closed WONTFIX, and vkd3d falls back the same way).
NativeXRenderer created it without asking, so on AMD the depth targets of the games that use D24S8 (GH Metallica,
GH Van Halen, GH Aerosmith, Kameo; GRAW and POTCAWE use D24FS8 only) would not be created, or would be created by an
invalid call. Found by reading the code; not seen on an AMD machine.

**Evidence:** GHMetalRecomp `local_docs/18-amd-depth-format.md`. On the RTX 4070 Ti with the Khronos profiles layer
hiding `D24_UNORM_S8_UINT` (`exclude_formats`, profile emulation off): GH Metallica's career, its first song drawn
as without the layer (the scene, the band, the highway), the observer 452 of 452 draws; with the validation layer
above it, no error over five depth targets taking the fallback (300 to 470 draws a frame), only the two known ones
(a uniform block's layout in shader modules, a queue family index). Test-Games all OK as it was
(`runs/2026-10-27_185200`), and with the layer hiding the format (`2026-10-27_190525`: Kameo 4152/4152, GRAW
1285/1285, POTCAWE 1128/1128, GH Metallica and GH Van Halen 7/7, the images within their limits).

**Revisit if:** a player with an AMD GPU sees depth problems, the bias first (decals, shadows fighting nearer the
camera), or a game reads a D24S8 depth resolve another way than D64's.

## D104 — The image's aspect ratio can be another than the output's (2026-10-28)

**Decision:**
- The cvar `native_x_renderer_aspect` (0 by default, read at startup) asks for the image's aspect ratio while
  `native_x_renderer_fill_screen` is on: 0 is the output's (D43 as it was); another, such as 2.3889 (21:9) or
  3.5556 (32:9), is rendered at that ratio. The scale is per axis as in D43, its factor that ratio over the game's;
  the vertical scale is the largest at which the image fits the output on both axes,
  `min(output height / 720, output width / (1280 * factor))`, or the resolution scale forced, never below 1.
- The presentation does not change: it already scales the front buffer to fit the swap chain and centers it, so the
  bars are above and below when the image is wider than the output, at the sides when it is narrower.
- `AspectFactor()` is that factor, so a game's hooks widen its cameras and keep its 2D layer at 16:9 for the image,
  not the screen. A game's own overlay that covers parts of the image (GH Metallica's menu bars) computes the image's
  rectangle in the output the same way.
- The launchers' Format row (RecompLauncher 3.0) offers 16:9, 21:9, 32:9 and the output's own; it writes
  `native_x_renderer_fill_screen = false` for 16:9 and the ratio otherwise (0 for the screen's own, so the image
  follows another monitor), and computes the render size the same way.

**Why:** Gustavo asked for the format by name (21:9, 32:9) instead of "fill the screen", for a 32:9 screen to choose
16:9, 21:9 or 32:9, and for a 16:9 screen to show 21:9 with bars (and his 21:9 screen to preview 32:9). Everything
after the render scale already worked for any factor: the targets, the resolves and the presentation take their sizes
from it.

**Evidence:** GH Metallica in a 1720×720 window at 3.5556: render scale 2.0 × 1.0 (2560×720, the vertical scale held
at 1), the image 1720×484 with bars above and below, the boot video and the main menu in their 16:9 box in its
center with the menu bars at its sides, the career's first song with the stage across the image and the notes on
their lanes. In a 1280×720 window at 2.3889: 1720×720 rendered (factor 1.3438), shown at 1280×536; menus and a song
as expected. No error in either log.

**Revisit if:** a game draws something the output's size rather than the image's (a full-screen overlay of its own
outside the hooks would cover the bars), or the ratio needs changing while the game runs (it is read at startup, as
`native_x_renderer_fill_screen`).

## D105 — 1_5_5_5 textures (2026-10-28)

**Decision:**
- Guest textures in k_1_5_5_5 are loaded as the SDK's D3D12 backend does: the load shader
  `texture_load_r5g5b5a1_b5g5r5a1_cs` swaps red and blue into `TEX_FORMAT_B5G5R5A1_UNORM` (DXGI's layout: blue in bits
  0-4, green 5-9, red 10-14, alpha 15), sampled with the RGBA swizzle. Until now the format had no host format (D23)
  and its bindings sampled the white placeholder.
- DiligentCore patch 0008 maps `TEX_FORMAT_B5G5R5A1_UNORM` to `VK_FORMAT_A1R5G5B5_UNORM_PACK16`, which is that layout
  (and the SDK's Vulkan backend's format for 1_5_5_5), instead of `VK_FORMAT_B5G5R5A1_UNORM_PACK16` (alpha in bit 0,
  blue in the top bits). A1R5G5B5 is one of the formats every Vulkan device samples; B5G5R5A1 is optional. Nothing
  else in NativeXRenderer used the format (resolves of 1_5_5_5 surfaces stay RGBA8, `HostTextureFormat`).

**Why:** Guitar Hero: Van Halen's career intro drew Eddie Van Halen's guitar white (lavender under the stage lights)
with only its relief: the instrument's color textures are 1_5_5_5 (2D, tiled, packed mips, 256×128 to 512×256), and
the Xenos path showed the striped finish. Patching the mapping keeps the 16-bit data as it is, like patch 0002 did for
BC1, rather than a new load shader that expands it to RGBA8.

**Evidence:** GHVanHRecomp, Career > Single > Guitar > Easy, the intro: 6 to 10 placeholder bindings a frame, all
fetch constants of format 3 (a temporary log in `Textures::FindView`, removed: base addresses 0x0F250000,
0x117AD000, 0x11845000…, none of them a resolve), the guitar white (`ghvanhalen_029`, `_030`); with the change
0 placeholders a frame and the guitar as on the Xenos path (`ghvanhalen_031`). DXT3A_AS_1_1_1_1 is still not
supported.

**Revisit if:** a 1_5_5_5 texture's alpha looks inverted or its colors swapped (the load shader and the mapping are
the SDK's D3D12 and Vulkan ones), or a device fails to create the format (it must not: it is mandatory).

## D106 — The present mode: V-Sync without tearing, or immediate (2026-10-29)

**Decision:**
- `native_x_renderer_present_mode` (empty by default): how frames reach the screen. Empty keeps D99's: MAILBOX, else
  IMMEDIATE (DiligentCore's order for a sync interval of 0). `"vsync"`: MAILBOX, else FIFO: never torn; FIFO, the
  mode that waits for the display, only on a driver that offers no MAILBOX. `"immediate"`: IMMEDIATE, else MAILBOX: each
  frame shown as it is ready (tearing; what a G-Sync or FreeSync display wants). FIFO where the surface offers none of
  them. `Device::Present` still presents with a sync interval of 0: the game paces itself.
- DiligentCore patch 0009: `ISwapChainVk::SetPresentModes` takes the modes to try, in order, in place of the ones the
  sync interval picks (FIFO_RELAXED, FIFO with VSync; MAILBOX, IMMEDIATE, FIFO without); a change creates the swap
  chain again at the next Present. `Device::ApplyPresentMode` gives it the option's list before each Present when the
  option changed (the log says which: "present mode: ..." then DiligentCore's "Using VK_PRESENT_MODE_... swap chain
  present mode").
- The games' launchers write it: a V-Sync row (RecompLauncher 3.4, on by default: `"vsync"`, off: `"immediate"`), with
  the SDK's presenters' own options for the Xenos path (`d3d12_allow_variable_refresh_rate_and_tearing`,
  `vulkan_allow_present_mode_immediate`, `vulkan_allow_present_mode_fifo_relaxed`: false with V-Sync).

**Why:** a Guitar Hero: Metallica player asked for a V-Sync option. The SDK's `vsync` is the emulated
console's vertical blank (the game's pacing), not the display's. NativeXRenderer presented MAILBOX on NVIDIA (no
tearing), but IMMEDIATE on a driver without MAILBOX; the Xenos path tears by design (Xenia's presenters). DiligentCore's
VSync gives FIFO_RELAXED first, which shows a late frame at once, torn: hence the patch rather than a sync interval of
1.

**Evidence:** GH Metallica at 1280x720 on an RTX 4070 Ti (`ghmetallica_386`-`388`): empty and `"vsync"` MAILBOX,
`"immediate"` IMMEDIATE (the intro drawn). The FIFO fallback is DiligentCore's own preference loop (not seen: NVIDIA
offers MAILBOX).

**Revisit if:** a driver without MAILBOX shows the game's frame rate held below its own with V-Sync (FIFO waits for
the display: a game set above the display's rate is held to it), or a display's variable refresh rate needs the
present interval rather than IMMEDIATE.

## D107 — V-Sync is FIFO (2026-10-30)

**Decision:** `native_x_renderer_present_mode = "vsync"` presents with FIFO only: each frame shown once, at a vertical
blank, never torn. D106's order (MAILBOX, else FIFO) is `"mailbox"`. The launchers' V-Sync row writes `"vsync"` with
the SDK's `vblank_follows_display` (recomp change 61), which marks the game's vertical blank on the monitor's own, so
a game that paces itself by vertical blanks never produces frames faster than the display shows them.

**Why:** measured with PresentMon 2.6.0 in Guitar Hero: Metallica, 30 s of a song at 3440x1440 on a 159.96 Hz display,
RTX 4070 Ti (GHMetalRecomp's `local_docs/24-frame-pacing.md`). NVIDIA presents Vulkan through a DXGI swap chain, and
its MAILBOX behaves as a three-image queue: with the game's timer at 160.000 Hz, a hair faster than the display, the
queue filled and every frame waited about three refreshes, 16-19 ms from present to display (none dropped). FIFO:
5.8 ms; FIFO with the vertical blank following the display: 4.0 ms, no frame dropped or shown twice, presents within
0.5 ms of the period 92 % of the time. MAILBOX's lower latency assumes a game that renders several frames a refresh,
which these games, paced by their own vertical blank, never do.

**Evidence:** runs m160 / m160b (MAILBOX), f160 (FIFO), l160 (MAILBOX + vblank following), lf160 (FIFO + vblank
following) in GHMetalRecomp's `local_docs/evidence/14_frame_pacing`.

**Revisit if:** a driver's FIFO queues frames when the game runs at the display's rate without
`vblank_follows_display` (a game whose launcher does not write it), or a variable refresh rate display with V-Sync on
shows the game held below its frame rate.

## D108 — New data uploaded faster: the guest memory mapped ahead, one scratch buffer for the texture loads (2026-10-30, Gustavo)

**Decision:**
- **The guest memory's pages are read once on a thread of their own when the draw path starts** (`GuestMemory::
  MapAhead`, `native_x_renderer_map_guest_memory`, on): every page of the view the mirror copies from
  (`TranslatePhysical`), 64 KB at a time with `ReadProcessMemory`, below normal priority. A page the SDK keeps
  without access fails the read instead of raising the exception its handlers take for the game's own accesses.
- **A page never copied (or dropped) is not hashed** before its copy: it differs whatever its data. The copy still
  hashes the snapshot it uploads.
- **One scratch buffer for every texture load**, grown to the largest a texture needs (a power of two, at least
  4 MB), instead of one created per load. The loads run one after another; DiligentCore's transitions (the load
  shader's writes, the copies into the texture that read it, the next load's writes) put the barriers between them.

**Why** (Guitar Hero 5, 3440×1440, 160 FPS; GH5Recomp's `local_docs/02-port-from-gh-van-halen.md`):
- **The longest frames outside the start were new screens' data.** When Party Play's song began, one frame took the
  renderer 56–61 ms: 466 draws, 33–36 ms of them in the texture requests, 24.8–27.6 ms of that copying 37.6 MB of
  guest memory into the mirror. Split further with temporary timers: the first read of each page through this view
  14.5 ms (the game wrote the pages through another view, so the system maps each on first touch: reading one byte
  per page alone took 10.9 ms, 1.1 µs a page; copying them all after that 3.1 ms), protecting the pages again
  3.8 ms, DiligentCore's `UpdateBuffer` 3.3 ms. `PrefetchVirtualMemory` and `VirtualLock` did not map them faster
  (15 ms with the latter). Of the texture loads themselves: the buffer created per load 1.1 ms in all (and 54 ms
  once, when DiligentCore took a new block of device memory), the textures created 3.0–4.1 ms, the load shaders
  2.9–3.2 ms, the copies into the textures 2.1–2.3 ms, the textures' own hashes 2.1–2.2 ms.
- **Mapping ahead costs about 130 ms on a thread of its own, once** (16 pages without access in GH5), and memory:
  the pages the game has not used yet become resident then instead of when it fills them (the venue's textures are
  such pages). At GH5's first screen the game took 120–300 MB more of the system's memory (1.42–1.54 GB, 1.25–1.30 GB
  without it; two runs each); its working set shows 380 MB more, as it counts twice a page mapped both through the
  game's views and through this one.

**Results** (GH5, the same route, the slow frame logged by temporary timers): the first read of the new pages
10.9 → 0.2 ms; that frame's renderer time 56–61 → 38 ms, its interval 62–67 → 44 ms. In the song, unchanged. The
images as before (the menus, the song, 0 placeholders).

**Revisit if:** a game's guest memory is larger than the mirror's 512 MB, or a system with little memory trims the
mapped pages (they would be mapped again on first read, as before).

## D109 — D97's frame counts scaled by the frame rate (2026-10-30, Gustavo)

**Decision:** a page is left unwatched when it is found written again 8 times, each within 16 frames **at 60 FPS**,
and watched again after 120 frames **at 60 FPS** unchanged: both counts are multiplied by the frame rate over 60
(from 1 to 4), the frame's time smoothed over about 64 frames (`GuestMemory::EndFrame`).

**Why:** at 160 FPS GH5 made about 275 watched pages valid again every frame, in about 44 calls (protections), and its
threads faulted on them as they rewrote them. Counted by how soon each came back: 180–345 a frame after 17–32 frames,
40–70 within 4, 30–70 after 9–16. The pages a ring buffer rewrites every 17–32 frames at 160 FPS (106–200 ms) were
never left unwatched with D97's 16 frames, which at 60 FPS were 267 ms.

**Results** (GH5, 3440×1440, 160 FPS): pages left unwatched 1,400 → 5,800; the renderer thread in the song about
4.05 → 3.72 ms a frame; the process 3.27 → 3.06 cores in the main menu, 3.29 → 3.11 in the song. The pages are
hashed instead (4.3–5.1 MB a frame, from 0.6) and copied in more runs (about 280 copies a frame, from 131): what
"hash only what a draw reads" ([performance.md](performance.md#what-to-do-next-in-order)) would cut.

**In the other games** (D108 and D109 together, against the same builds without them, the same routes; the renderer
thread's time a frame, and the longest frames of the run):
- GH Metallica (160 FPS, 3440×1440, Ace of Spades): 4.77 → 4.83 ms, frame interval 6.52 → 6.56 ms (the song is
  heavier than 160 FPS allows, with or without them), hashed 4.3 → 5.2 MB a frame. Within the runs' variation.
- GH Van Halen (160 FPS, the career's first song): 4.41 → 4.19 ms; the start's longest frame 254 → 230 ms.
- GH Aerosmith (160 FPS, the first screen): 2.80 → 2.88 ms; the start's 208 → 181 ms and 34 → 23 ms.
- Kameo (the first level, about 85 FPS): 9.84 → 9.59 ms; the opening video's longest frames 31–38 → 32–39 ms.
- GRAW (about 118 FPS): 4.10 → 4.01 ms, hashed 6.1 → 3.0 MB a frame; the loading's 381 → 215 ms, 162 ms → none
  over 20, 127 → 67 ms.
- POTCAWE (60 FPS: D109 changes nothing): 5.80 → 5.86 ms; the loading's 823 → 728, 139 → 133, 108 → 90 ms.
- The same images at each game's spot, no new errors or warnings.

## D110 — Unwatched pages compared with a copy on the CPU, not by hash (2026-10-30, Gustavo)

**Decision:** a page left unwatched (D97) is compared with a copy of what the mirror holds, kept on the CPU, instead
of by hash (`native_x_renderer_compare_unwatched`, on). The copy is an address range of the mirror's size, reserved,
and committed 64 KB at a time as the unwatched pages are first copied through it; each page at its own offset, so a
run of pages is uploaded from it in one `UpdateBuffer`. A changed page's compare stops at its first difference, and
the copy uploaded needs no hash. A page's copy stops counting when the page is watched again, uploaded by the hash
path (`Upload`) or restored by an inline draw (`WriteIfChanged`); a page uploaded through it has no hash, so once
watched again it is copied at its first request. If committing fails, the pages are compared by hash from then on.
The log's uploads line gives the copy's size.

**Why:** Gustavo chose performance.md's "hash only what a draw reads" next. Measured first (the SDK's range request
callback gives every requested byte range): in GH5's and GH Metallica's songs at 160 FPS the draws requested 86–87 %
and 83 % of the bytes hashed (500–800 of 900–1,400 pages whole), so that would have saved a few hundredths of a ms.
The same measurement showed most unwatched pages changed at each request (about 45 % in GH5, 75 % in GH Metallica),
and every changed page was hashed twice: to compare it, then the snapshot uploaded. Per frame in GH5's song, of
`UploadRanges`' 1.0–1.2 ms: the compare hashes 0.34–0.42 ms, `UpdateBuffer` 0.24–0.29, the snapshot hashes 0.12–0.14,
the snapshot copies 0.05, `MakeValid` 0.03.

**Results** (the same build, the option on and off, two runs each, `UploadRanges` timed, every song window):
- GH5, Party Play's song, 3440×1440 / 160 FPS: 1.024 → 0.957 ms a frame (44 windows each), per MB compared 0.219 →
  0.205 ms (−6 %).
- GH Metallica, Ace of Spades, 160 FPS: 1.477 → 1.338 ms (20 windows each), per MB 0.332 → 0.298 ms (−10 %).
- About 1.5 % and 3 % of the renderer thread: less than the hashes' time suggested, as the compare reads the copy
  (not in the cache) as well as the page the game just wrote. The copy took 28 MB in GH5's song.
- The images as before; the other NativeXRenderer games' Test-Games as before.

**Revisit if:** a game leaves unwatched many pages that seldom change (the compare reads twice the memory a hash did:
`native_x_renderer_compare_unwatched=false` to compare), or memory is short: the copy is never decommitted, so it
holds every page ever left unwatched (a ring buffer's, in these games).

## D111 — Binding sets: each set of textures and samplers a pipeline draws with keeps its own shader resource binding (2026-10-30, Gustavo)

**Decision:** `native_x_renderer_binding_cache` (on, read at startup). A guest draw pipeline's textures and samplers
are mutable variables instead of dynamic ones, and each set of objects the pipeline draws with (per stage, the
textures then the samplers, in the order of the shader's bindings) gets a shader resource binding of its own, its
variables set once when it is created (`PipelineCache::FindSet`). A draw first compares its objects with the set the
pipeline used last, then looks for them by their hash, then creates the set. It commits the set's binding when it
is not the one the last draw committed, or one of its textures is no longer readable (D82's test, on the set's
views); DiligentCore then neither allocates nor writes a descriptor set for it. The sets hold their objects, so a
pointer in a key cannot belong to another object while the set is kept. Sets not used for 600 frames are dropped
with D55's release; above 16,384 sets kept, those not used in the last 8 frames are dropped at the end of each
frame (a warning, logged once). The object motion pipelines (D48) keep dynamic variables. The log's draw line gives
the sets created in the frame and the sets kept.

**Why:** Gustavo chose bindless descriptors next (performance.md, item 5). Profiled first (the renderer thread's
busy time, inclusive): in GH5's song at 160 FPS `CommitShaderResources` 6.4 % (the dynamic descriptor set's
allocation 2.0 %, the writes of every texture and sampler descriptor 3.1 %) and the variables' `Set` 1.3 %; in
Kameo's first level (4,100 draws) the commit and the readable test 7.1 %. That is all bindless could remove: the
pipelines' binds (`SetPipelineState` 7.6 and 9.4 %) and the draws with their descriptor sets bound again for the
constants' dynamic offsets (`DrawIndexed` 7.6 and 9.7 %) stay. Bindless needs the translated SPIR-V rewritten,
explicit resource signatures (D18 reversed) and a DiligentCore patch for update-after-bind; binding sets remove the
same allocation and writes with none of that. Gustavo: "Caché primero, bindless después".

**Results** (the same build, the option on and off, two runs each, the windows aligned on the same routes):
- GH5, Party Play's song, 3440×1440 / 160 FPS: the renderer thread 3.78 → 3.59 ms a frame (−5 %), lower in every
  window; about 420–450 sets kept; no variable set in the song (the sets made at its start).
- Kameo's first level: 9.46 → 8.89 ms a frame (−6 %), per 1,000 draws 2.29 → 2.16 ms; at most 321 sets kept.
- The limit's path checked with the limit at 64 (dropping and making sets every frame in GH5's menus and song): the
  same images, no error, the renderer's time as with the cache.
- The images as before; the other NativeXRenderer games' Test-Games as before, their renderer thread lower (GRAW
  4.01 → 3.73 ms, POTCAWE 5.83 → 5.09, GH Aerosmith 2.8–2.9 → 2.6–2.8).
- **The first run compiles every stored pipeline again**: the textures' variable type changes the pipelines'
  descriptor set layouts, so DiligentCore's pipeline cache from earlier runs (D42) does not match. GRAW: its 1,203
  stored pipelines created in 23.4 s instead of 1.0 s, a first frame of 8 s (Test-Games' route went astray); GH5's
  first frame 329 ms. Once: the cache saved then serves the next runs. Turning the option off or on does it again.

**Revisit if:** a game makes new texture views or samplers all the time (a new set per draw: the sets grow to the
limit and hold their textures' memory for up to 600 frames, or 8 past the limit); the binding sets' descriptor sets
fill DiligentCore's descriptor pools (more pools are made, never freed); a draw path change commits a binding set the
release may have dropped (the release forgets the last committed set); or bindless is done (performance.md), which
would replace this.

## D112 — A depth resolve through an MSAA surface reads the single-sampled depth drawn at its EDRAM (2026-10-31, Gustavo)

**Decision:** D95's alias for depth surfaces too. At a resolve from a multisampled depth surface,
`RenderTargets::FindMsaaAlias` looks for a single-sampled depth target at the render scale with the same EDRAM base,
depth format and the pitch the samples take; when it was written after the surface's own target, the copy reads it at
half the size (2×2 blocks for 4x MSAA, 1×2 for 2x) with the nearest pixel of each block (`kDepthScaled`), not the
average, whichever sample the resolve's fragment bits select. The first time, the log says so ("a depth resolve
through a 640x360 surface with 4x MSAA reads the 1280x720 target ... (D112)").

**Why:** Gustavo (2026-10-31): Guitar Hero 5's title screen with NativeXRenderer was blurred all over and its models
looked transparent; not on the Xenos path. GH5's depth of field and motion blur read a 320×180 depth (`k_24_8`) that
the engine makes every other frame: the scene's 1280×720 depth (EDRAM base 720) resolved through a 640×360 4x MSAA
depth surface at the same base (flags `0x14`: the depth, sample 0), a draw that writes that into a 320×180 depth
surface, and a resolve of it. D95 handled color only (depth had not been seen), so the 640×360 resolve read a host
target nothing drew into: the depth of field blurred the whole image, and the motion the game reconstructs from the
depth smeared the models. Found with the trace (the 320×180 texture is resolved only in alternate frames, from
`0x82571D8C`) and the observer (every draw's state matched the device's).

**Results:** GH5's title screen and a Quickplay song, 1720×720 window: the depth of field and the motion blur as on
the Xenos path in the same camera shots of the song (screenshots of both). The pixel taken is one host pixel of each
block at the render scale, not the guest's sample 0: at most a pixel's offset in a depth the game only uses to blur.

**Revisit if:** a game needs a specific sample of such a depth downsample, or resolves depth through a 2x MSAA surface
(1×2 blocks; only 4x seen).

## D113 — A depth target takes the words a color target drew at its EDRAM (2026-10-31, Gustavo)

**Decision:**
- Before a draw uses a single-sampled depth target, or a resolve reads it, `RenderTargets::FindColorOverDepth` looks
  for a k_8_8_8_8 color target of its kind at the same EDRAM base, with its pitch and one sample, drawn after the
  depth target's last write. On the console that draw wrote 32-bit words where the depth surface's are, and the depth
  surface then holds them; here the depth target gets their depth (`CarryColorIntoDepth` in `renderer.cpp`). The
  stencil is not carried.
- In the EDRAM a depth surface's tiles (80 samples wide) have their 40-sample halves swapped from a color surface's,
  so a game writing depth through a color surface swaps them in its shader. Taking the words back
  (`Blitter::Source::kPackedToDepth`) swaps them again, each pixel from the other half of its tile.
- But when the draw into the color target read a depth resolve's words (D64; `Textures::TakePackedRead`, recorded on
  the color target with the resolve's counter), the depth target gets that resolve's own depth instead, pixel for
  pixel (`kDepthToDepth`). At most render scales the game's offset of 40 pixels is not a whole number of host pixels
  (53.75 at 1.34375): its shader reads the words one host pixel off in half of the columns, and the depth taken back
  from them was a pixel off there.
- A fetch of a depth resolve's words as k_8_8_8_8 samples the nearest texel: filtering between texels mixes the bytes
  of different depths, and the game's texel centers fall between the host's at another scale.
- The first time, the log says which way ("the 1280x720 depth at EDRAM base 720 takes the words a 1280x720 k_8_8_8_8
  color target drawn at the same base wrote: the depth of the resolve those words were read from (D113)").

**Why:** Gustavo (2026-10-31), after D112: with NativeXRenderer Guitar Hero 5's band still looked transparent, on the
title screen and in songs; the drum kit too. RenderDoc captures of two frames in a row showed GH5 drawing its scene
over two frames: the first draws the stage and the crowd, resolves the color and the 1280×720 depth (into a `k_24_8`
texture, which a fetch reads as k_8_8_8_8: D64) and shows the last frame's image again; the second clears the color and
the depth, draws one full-screen triangle into a k_8_8_8_8 surface at the depth surface's EDRAM base (720) and the
scene's color surface (RT0 and RT1), from the depth resolve's words and the color resolve, then draws the band over
the depth surface at base 720, and the screen effects. NativeXRenderer kept the color surface at base 720 as a target
of its own: the depth target stayed as the clear left it, and what the second frame drew was tested against that
instead of the first frame's depth (the scene copy the screen effects read already showed the drum kit and the
drummer see-through). Taking the words back without the swap gave the
drum kit bands of wrong depth 40 pixels wide; with the swap, a pixel off in half the columns, still bands on the
cymbals. The Xenos path's render target cache does the same transfer, with the swap, between its EDRAM's color and
depth views.

**Results:** GH5 at 1720×720 (render scale 1.34375 × 1): a Quickplay song's band, drum kit and cymbals solid, as on
the Xenos path in the same camera shots; in a capture of two frames, the depth taken back equal to the first frame's
at all 3,440 pixels of two rows compared. The title screen's drummer and drums solid. One more full-screen depth copy
every other frame.

**Revisit if:** a game writes depth through a color surface at another EDRAM base than the depth surface's, with MSAA,
or in a 64-bit format; or needs its stencil (only the depth is taken); or draws into the color surface from a depth
resolve's words and then changes them (the resolve's depth would be taken instead of the words).

## D114 — Alpha to coverage blended only on surfaces the game draws with MSAA (2026-11-01, Gustavo)

**Decision:** `native_x_renderer_alpha_to_coverage` gets a third value, `auto`, the new default: a draw with alpha to
coverage blends by the alpha (D69) when the guest's surface has MSAA (`RB_SURFACE_INFO.msaa_samples`), and keeps the
translated shader's 2×2 dither when the game draws it at 1x. `blend` (D69 everywhere) and `dither` stay. The log's
line says which.

**Why:** Gustavo (2026-10-31): in GH Metallica James's hair sometimes looked see-through. The same shot of For Whom the
Bell Tolls (career, 1720×720) in three runs: the Xenos path and `dither` drew the hair and the beard's edge solid,
`blend` let the background through them. D69 was made for GRAW, which draws with 4x MSAA in the guest: there alpha to
coverage covers a fraction of the samples and the resolve blends them, which blending by the alpha gives without the
dither's dots. GH Metallica (and Guitar Hero 5) draw their scene at 1x, where the console itself dithers in 2×2 and
the objects look solid at a distance; blending made them translucent where their alpha is below 1.

**Results:** GH Metallica, the same shot: James's hair and beard solid, as on the Xenos path. GRAW (4x MSAA in the
guest) keeps D69's blend.

**Revisit if:** a game draws alpha to coverage at 1x with a pattern that shows (thin geometry dotted at the render
scale): `blend` brings D69 back for it.

## D115 — The image scaled into the window by AMD FSR 1 or NVIDIA Image Scaling, and sharpened (2026-11-03, Gustavo)

**Decision:**
- **Two settings, read at startup.** `native_x_renderer_scaling` (`bilinear`, the default and the old behavior;
  `fsr`; `nis`) is how presenting scales the front buffer into the window when the internal resolution (D54) is
  lower. `native_x_renderer_sharpness` (0 to 1, 0 none; -1, the default, the filter's own) sharpens it, at any
  internal resolution. `src/scaling.{h,cpp}`, called from `PresentFrontBuffer` after the gamma ramp (D36).
- **The filters**, all MIT, vendored under `thirdparty/` unchanged and compiled at startup with glslang (D16):
  - AMD FidelityFX Super Resolution 1 (`thirdparty/fsr1`): EASU, then RCAS. RCAS at 0.2 stops by default (AMD's);
    a sharpness s gives 2 × (1 − s) stops; 0 leaves RCAS out. At the same size, RCAS alone.
  - NVIDIA Image Scaling 1.0.3 (`thirdparty/nis`): NVScaler, a compute shader writing an RGBA16F storage image,
    copied into the window; NVSharpen at the same size. Sharpness 0.5 by default (NVIDIA's). Block and thread
    group sizes from NIS_Config.h's NISOptimizer for the adapter's vendor; its coefficients as two RGBA32F
    textures.
  - With the bilinear stretch, AMD FidelityFX CAS (`thirdparty/cas`) when a sharpness is given: it scales by
    itself up to 4× the pixels; beyond, the image is stretched first.
- **Passes of at most 2× per axis.** EASU and NVScaler are made for up to 2×: a larger ratio (a 720-line image on
  a 4K screen, 3×) is split into as few passes as keep each within it, the ratio shared evenly, sharpening in the
  last. A rectangle smaller than the image (a small window) keeps the stretch: none of them shrinks.
- **Where they read.** The image after the gamma ramp: 16-bit float, the front buffer's swizzle applied, in the
  display's gamma, which is what FSR 1, NIS and CAS expect. HUD included (the game composes it into the front
  buffer); the SDK's overlay is drawn after them. Without the gamma ramp (SDK change missing) the stretch.
- **AMD's constants on the GPU.** FsrEasuCon, FsrRcasCon and CasSetup work on the CPU or the GPU: the shaders call
  them from a small uniform block (input and output sizes, sharpness), so AMD's headers are not compiled as C++.

**Why:** Gustavo (2026-11-03), after reviewing King Kong Recompiled's upscalers (`GHMetalRecomp/local_docs/26`,
`27`): the cheap part first. A lower internal resolution was stretched bilinearly with the HUD (D54's limit), so
text and edges went soft. King Kong does the same in the SDK's presenter (its SDK patch 0008: FSR 1 and CAS built
without AMD's SDK, NIS added); NativeXRenderer presents through its own swap chain, so the filters are its own.

**Results:** GH Metallica, 3440×1440 borderless, internal 1720×720 (2×), the settled main menu (RTX 4070 Ti, 60
FPS; scratchpad `scaling/`):
- **Sharpness of the menu's text** (mean absolute Laplacian of the same crop; the four images aligned to the pixel):
  bilinear 7.9, CAS 0.6 9.7, FSR 1 16.4, NIS 16.0.
- **GPU per frame** (the renderer's timer): bilinear 0.65 ms, CAS 0.69, FSR 1 0.79, NIS 0.85.
- **Checked:** 16:9 with bars (1280×720 into a 2560×1440 rectangle at an offset, a song with FSR 1: highway, band
  and HUD right), the same size (NVSharpen; RCAS alone), the log's line per size ("scaling: 1720x720 into 3440x1440
  with AMD FSR 1: 1 EASU pass, RCAS").
- **Not seen in a game:** the passes beyond 2× (no 4K screen here; the internal resolution cannot go below 720
  lines).

**Revisit if:** a game composes its HUD apart from the 3D image at a different size (the filters would then belong
on the 3D image only); an HDR output (FSR 1 and NIS here assume SDR).

## D116 — AMD FSR 3.1 beside DLSS: its native AA and quality modes, on any GPU (2026-11-03, Gustavo)

**Decision:**
- **A second provider for the temporal upscaler** (D47-D49). `native_x_renderer_antialiasing` takes `fsr_native`
  (FSR 3.1 at the render resolution, in place of DLAA) and `fsr_quality`, `fsr_balanced`, `fsr_performance`,
  `fsr_ultra_performance` (experimental, as the DLSS modes, D53). The same view hooks (`BeginView`,
  `EndViewGeometry`), jitter (through the viewport), motion vectors (the camera's and D48's objects'), reduced
  targets and place in the frame; `Upscaler::Provider`, `src/fsr.{h,cpp}`.
- **AMD's FidelityFX API, not DiligentCore.** DiligentCore's SuperResolution module has no temporal FSR. The API's
  headers are vendored (`thirdparty/ffx_api`, MIT); AMD's signed `amd_fidelityfx_vk.dll` (FidelityFX SDK 1.1.4, FSR
  3.1.4, the last SDK with a Vulkan library) is fetched when configuring, checked by its SHA-256, copied next to the
  game's executable (`native_x_renderer_copy_runtime`) and loaded at run time. Without it, FSR is reported missing and
  SMAA is used.
- **On DiligentCore's command buffer.** FSR records into `IDeviceContextVk::GetVkCommandBuffer()`. The color, the depth
  and the motion vectors are put in DiligentCore's shader resource state and the output in unordered access, and FSR
  is told so: its Vulkan backend returns every external resource to the state it was given (`UnregisterResourcesVK`),
  so DiligentCore's tracking stays true. Then the submission and `InvalidateState`, as for NGX (D47).
- **Its inputs.** The depth copied to R32_FLOAT (FSR makes its own image views; a depth-stencil image would need its
  depth aspect), brought to 0 at the near plane and 1 at the far one with the view's depth range, as the motion
  vectors read it. The motion vectors and the jitter as DLSS takes them (input pixels, scale 1). HDR with auto
  exposure for a float scene, gamma-encoded LDR otherwise. The camera's near and far planes and vertical field of
  view, for FSR's heuristics, found in the view-projection matrix (clip z = a × view z + b). AMD's input sizes (ratios
  1, 1.5, 1.7, 2, 3) and jitter phase count (8 × the ratio squared).
- **The device.** With an `fsr` mode the Vulkan device enables 16-bit float shaders where the GPU has them
  (`ShaderFloat16`): FidelityFX picks its 16-bit shaders by what the GPU supports, not by what the device enabled.
  Other modes create the device as before.
- **The loader's functions with a fallback.** FidelityFX looks some functions up by their extension's name
  (`vkGetBufferMemoryRequirements2KHR`) and calls them unchecked; the core function of the same name is given where
  the device did not enable the extension (King Kong Recompiled found this).

**Why:** Gustavo (2026-11-03), from the review of King Kong Recompiled (`GHMetalRecomp/local_docs/26`, `27`): DLSS runs
only on NVIDIA RTX; FSR 3.1 gives AMD, Intel and GTX players the same antialiasing and upscaling. FSR 4 (King Kong's
other AMD option) is Direct3D 12 only.

**Results:** POTCAWE, Beckett's dock, 3440×1440 borderless (render scale 2.6875 × 2, shadows at 4), 60 FPS, RTX 4070
Ti; GPU load and power from nvidia-smi over 10 s, the renderer's GPU time (with the mid-frame submission, D47; good
for comparing the two providers). POTCAWE's submodule was pointed at a local build for the runs and put back after.

| | GPU | Power | Renderer's GPU time |
|---|---|---|---|
| SMAA | 33.5 % | 75 W | 4.45 ms |
| DLAA | | | 6.15 ms |
| FSR 3.1 Native AA | 41.6 % | 113 W | 6.05 ms |
| DLSS Quality (2293×960) | 37.1 % | 85 W | 5.7 ms |
| FSR 3.1 Quality (2293×960) | 33.9 % | 78 W | 5.35 ms |

- **Images:** FSR 3.1 Native AA as clean as DLAA (the palm fronds, the barrels' edges); FSR 3.1 Quality softer than
  DLSS Quality, as expected of FSR. No warning or error from FidelityFX or DiligentCore. The log names AMD's provider
  ("FSR 3.1: AMD's 3.1.4 upscaler, 2293x960 to 3440x1440, HDR").
- **Not checked:** an AMD or Intel GPU (none here); FSR's own sharpening (off: the presenting's sharpening, D115,
  comes after the HUD instead).

**Revisit if:** an AMD GPU shows FSR's 64-wide shaders failing (FidelityFX asks for a required subgroup size where the
GPU offers it, and DiligentCore does not enable `subgroupSizeControl`); a game's post-processing reads the scene's
alpha (FSR leaves the output's alpha empty; King Kong copied the input's alpha back).

## D117 — The camera's motion vectors through one reprojection matrix made in double precision (2026-11-03, Gustavo)

**Decision:** the camera's motion vector pass (D47) takes one matrix, this frame's clip position to the last frame's:
this frame's view-projection matrix inverted, then the last frame's, multiplied on the CPU in double precision
(`MotionConstants::reprojection`). Before, the pixel shader applied the two in turn in single precision (the inverse
to a position in the world, divided by its w, then the last frame's matrix). After a reset the matrix is the identity.

**Why:** Gustavo (2026-11-03) found DLSS Quality softer than SMAA and FSR 3.1 Quality in D116's comparison images.
POTCAWE's dock with a temporary probe (not committed), DLAA: jitter given to NGX as it was, negated, or zero, the
motion vectors cleared, and D48's objects left out. Cleared motion vectors doubled the texture detail and steadied
the image; the objects' pass changed nothing; zero jitter smeared the rows (DLSS needs it). The camera was still (1959
of 2400 frames with the same matrix, bit for bit), so the camera's motion should have been zero. It was not: the way
to the world and back, in single precision, with a reversed depth near 0 for the far pixels (a far plane far away),
left each pixel a fraction of a pixel off, at random from frame to frame. DLSS and FSR took that for motion: they
moved their history by it and blurred, and DLSS's edges came out toothed. With the matrix made once in double, the
same matrix on both frames gives the identity, and no motion. FSR read the same vectors, so it gains as much.

**Results:** POTCAWE, Beckett's dock, 3440×1440 borderless, the still camera after the route. The variance of the
Laplacian on three 220×140 crops (a barrel, the town, the tower's wall; higher is sharper), and the wall's mean change
between two screenshots 1 s apart (0-255; lower is steadier). Before is the D116 build, after this one; SMAA for
reference: barrel 833, town 134, wall 696.

| | Barrel | Town | Wall | Wall's change |
|---|---|---|---|---|
| DLAA | 263 → 549 | 38 → 73 | 274 → 513 | 1.51 → 0.14 |
| DLSS Quality | 463 → 551 | 54 → 75 | 383 → 368 | 1.25 → 0.11 |
| FSR 3.1 Native AA | 313 → 805 | 59 → 110 | 390 → 820 | 0.96 → 0.08 |
| FSR 3.1 Quality | 164 → 545 | 36 → 81 | 226 → 445 | 1.20 → 0.15 |

- **In motion:** the camera turned with the right stick, screenshots while it turns: DLAA's edges (the pillar, the palm
  fronds) clean, no double image or trail, smoother than SMAA's.
- **D116's "FSR 3.1 Quality softer than DLSS Quality"** came from these motion vectors: FSR suffered more from them.

**Revisit if:** a game's still camera gives a matrix that changes by tiny amounts every frame (an idle sway too small
to see) and DLSS or FSR blur there: that is real motion and is passed on; a threshold under which it counts as none
would be the next step.

## D118 — The camera's reprojection by a vote of the main view's draws (2026-11-03, Gustavo)

**Decision:** the temporal upscalers' camera motion (D47, D117) can come from the draws instead of the game's view hook
(`native_x_renderer_camera_vote`, off by default): King Kong Recompiled's method (its `CameraReprojectionVote`, MIT;
`src/camera_vote.{h,cpp}`).
- Each draw of the main 3D view that writes depth and is matched with its last-frame self (D48's key and closest
  constants; `ObjectMotion::Match` now also gives the matched constants when the draw did not move) looks for a
  perspective matrix in its vertex shader constants: the first four consecutive registers whose clip z and w rows are
  almost parallel (z = k w, 0.8 < k < 1.25, within 5 % of w), read as the rows of clip = M x position (each register a
  dp4: King Kong's games) or transposed (each register an input axis of position x M: POTCAWE's c0-c3).
- It offers last frame's M times the inverse of this frame's (double precision, normalized to r[15] = 1): this frame's
  clip space to the last frame's, the world cancelling out for whatever did not move on its own. Offers within 2e-3 of
  their scale are counted together (16 candidates at most; consecutive identical offers join without another
  inversion); the most voted one, its members' mean, is the camera's, and replaces the reprojection D117 makes from
  the hook's matrix (its transpose: the motion pass takes rows for a row vector).
- Where the hook's matrix is there too, Upscaler::Apply measures the difference: the largest distance, in output
  pixels, between where the two put points across the screen and the depth range (z 0.5 to 0.9999). The periodic log
  line says how many views voted, the offers and votes, and that difference.

**Why:** Gustavo (2026-11-03): the upscalers in the games without view hooks (GH Metallica first), compared in POTCAWE
with what the hook gives, "to see that it loses no quality". This is the camera half of the plan
(`GHMetalRecomp/local_docs/27-upscalers-plan.md`, step 3); the view's start and its upscale point still come from the
hooks.

**Results:** POTCAWE, Beckett's dock, 3440x1440, DLAA with the vote: about 990 offers per view, all for the winner
(every draw's first perspective matrix is the shared c0-c3, the view-projection the hook gives); its difference from the
hook's reprojection 0.000 px average and max over 600-frame windows, the camera still and turning (the right stick held
5 s). The image as with the hook: Laplacian variance barrel 547 / town 72 / wall 504 against 549 / 73 / 513 (D117's
run; run-to-run noise).

**Revisit if:** a game's first perspective matrix is not the camera's for most draws (a light's, a shadow's, a
previous-frame copy for motion blur): the vote then needs the register chosen by more than the first match; a game
with a reversed-depth projection (k near 0) is not found by the test.

## D119 — The main 3D view found from the draws, up to an upscale point the profile names (2026-11-03, Gustavo)

**Decision:** DLSS and FSR 3.1 for a game without view hooks (D47's BeginView / EndViewGeometry). `Profile::view_hooks`
says whether the game marks its views (POTCAWE: true); otherwise, with `Profile::upscale_resolve_caller`:
- **The view's start:** the first draw into a target of the output size that writes depth with a perspective matrix in
  its vertex constants (the camera vote's test, D118). It and the next draws of that size are the main view's: their
  color and depth targets kept for the upscaler, jittered, matched for D48 and offered to the vote (which is on).
- **Its end:** the first copy of the output-size scene color whose Resolve returns to `upscale_resolve_caller` (the
  command now keeps the call's return address): DLSS or FSR 3.1 run on the view before it, so the copy takes their
  image. No view again until Present (GH Metallica's note highway, drawn after that copy with its own camera, stays
  out: no jitter, no history for the notes).
- **The jitter only after a frame whose view reached that point** (King Kong Recompiled's rule): a 3D scene that never
  gets there (GH Metallica's loading screen) is not shaken.
- `native_x_renderer_views`: hooks, auto (to compare where there are hooks), or empty for the profile's choice. A game
  with neither hooks nor an upscale point gets SMAA (DLSS would never run). The upscaling modes' reduced targets are
  chosen before a view's first draw, which the draws tell only once drawn: those modes need hooks for now (native AA
  instead, logged).

**Why:** Gustavo (2026-11-03): the camera vote first in POTCAWE, comparing what the hooks give, then GH Metallica. The
upscale point cannot be found by a rule alone: POTCAWE copies its scene in the middle of the view (0x823FB79C, for the
water) before the post-processing's copy (0x823FA2A4, a function every copy goes through, told apart by size and
order); GH Metallica's scene is first copied after its in-scene effects, the copy SMAA uses (0x8251F04C). The profile
names it, as it names the scene resolve.

**Results:**
- POTCAWE, `native_x_renderer_views = auto` (its hooks not followed; their matrix kept only for the log): DLAA on every
  frame of the dock, the vote 0.000 px from the hooks' reprojection, D48 matching the same draws (1003, 154 moved);
  Laplacian variance barrel 549 / town 72 / wall 510 against the hooks' 549 / 73 / 513; turning the camera, clean.
- GH Metallica, a song at 3440x1440, DLAA: applied on 600 of 600 frames (the menus' 3D background too); about 300
  offers per view, 98 % for the winner; D48 finds 287 of 288 draws moved (each object has its own world-view-projection
  and the camera always moves), so it draws their motion. GPU 2.88 ms (SMAA) -> 3.96 ms a frame; the renderer's CPU
  5.2-6.0 -> 8.7-9.5 ms, the motion draws: a draw whose own reprojection is the camera's needs none (next).

**Revisit if:** a game's first output-size depth-writing perspective draw is not its scene (a 3D HUD drawn first);
a game copies its scene through the upscale point's caller more than once before its post-processing.

## D120 — Draws that moved with the camera only get no motion draw (2026-11-03, Gustavo)

**Decision:** with the camera vote on (D118), a main-view draw that D48 finds moved is left to the camera's motion,
with no motion draw, when:
- its constants changed only in its perspective matrix (the vote's) and in the registers the view shares: not in
  bones or other registers of its own (`ObjectMotion::ChangedOnlyIn`);
- and that matrix's reprojection (last clip from this clip, which `CameraVote::Offer` now returns) is the camera's
  within 0.1 pixel of the game's frame (`CameraVote::DistancePx`, the largest distance at 45 points across the
  screen and the depth range, the one the log already used to compare the vote with the view hooks').

The camera's reprojection is the vote's, which is only known at the view's end: during the frame the leader stands for
it once 8 draws agree and they are half the offers or more; the draws kept before that (the frame's first ones) carry
their reprojection and are dropped at DrawObjectMotion if it is the winner's.

The constants kept for D48 and the vote are copied from the register file instead of from the mapped constant buffer
just written: that buffer is write-combined memory, and reading it back was a sixth of the renderer thread's time
with DLAA in a GH Metallica song.

**Why:** Gustavo (2026-11-03), the cost of D119's DLAA in GH Metallica: every object there has its own
world-view-projection and the camera never stops, so D48 found nearly every draw moved (287 of 288) and drew each one
again for its motion: +3.5 ms of renderer CPU a frame, and 160 FPS lost. Those draws moved only as the camera did; the
depth already gives their motion.

**Results** (GH Metallica, a song at 3440x1440, 160 FPS, V-Sync; the frame interval and the renderer's CPU per 600
frames; the route samples the threads, which costs a little):
- Motion draws 287-306 -> 3-8 a frame (14-28 in a venue with more draws; up to 285 in a frame whose vote has no
  leader in time); 160-310 a frame left to the camera's motion.
- DLAA: frame interval 8.8-9.7 -> 6.50-6.77 ms, renderer CPU 8.2-8.8 -> 5.82-6.05 ms; SMAA on the same route
  6.25 ms, 4.83-4.88 ms. Without sampling, in a busier venue: DLAA 6.9-8.2 ms (renderer 6.3-7.5), SMAA 6.25-7.07 ms
  (renderer 4.3-6.0).
- DLAA's own cost left, from the sampled renderer thread: D48's matching 2.2 %, the upscaler's submit and NGX's
  evaluation 1.8 %, the vote's distances 0.9 %, its offers 0.7 % (about 0.4 ms a frame at 160 FPS).
- POTCAWE with its view hooks: the vote is off by default there, so nothing is skipped; only the constants' copy changes.

**Revisit if:** a game moves an object with its camera in a way the matrix alone does not tell (constants that only
look shared); draws that bend vertices by a value outside the registers (time in a vertex fetch), whose motion the
matrix does not show.

## D121 — The upscaling modes without view hooks: reduced targets from the frame's start (2026-11-03, Gustavo)

**Decision:** with a view found from the draws (D119) and an upscaling mode (DLSS or FSR 3.1 Quality to Ultra
Performance, D49), the targets of the output size are the reduced ones from the frame's start when the last frame's
view reached the upscale point (King Kong Recompiled's rule), until that point; then the render scale's, as after
EndViewGeometry. The view itself (its jitter, its targets for the upscaler) still starts at its first perspective
draw. Also:
- At the upscale point the upscaler runs before the copy's source is chosen, so the copy reads its image at the render
  scale (before, the reduced target, without the upscaler's image).
- A view drawn at the render scale (the first after a frame without one) is left as drawn, its vote discarded: the
  upscaler takes the reduced size.
- A frame that does not reach the point has its reduced targets brought back at Present (D49's case of a view
  without EndViewGeometry): one frame scaled up bilinearly, then none reduced.
- `RenderTargets::FindMsaaAlias` looks at the reduced targets too: GH Metallica resolves its 1280x720 scene through a
  640x360 4x MSAA surface (D95) inside the view, which then read the last frame's scene at the render scale.

**Why:** Gustavo (2026-11-03), after D120: the upscaling modes for GH Metallica, whose views are not hooked. The
reduced targets must be chosen before the view's clears, and the draws tell the view only once drawn.

**Results:** GH Metallica, a song at 3440x1440 and 160 FPS: DLSS Quality draws the view at 2293x960, FSR 3.1 Quality
too; the band, the stage and the crowd clean, the note highway and the HUD sharp (drawn after the point). GPU per
frame in the same venue: SMAA 2.5-3.3 ms, DLAA 3.95-4.23, DLSS Quality 3.67-3.92, FSR 3.1 Quality 3.22-3.56 (the game
is light; the upscaler's own cost at 3440x1440 is most of it). The renderer's CPU is the same as DLAA's (D120).
POTCAWE with DLSS Quality: the same with its hooks and with `native_x_renderer_views = auto` (Laplacian variance barrel
542 / 547, town 73 / 73, wall 370 / 369; D117's 551 / 75 / 368).

**Revisit if:** a game draws a 2D background into its output-size target before the scene (drawn at the reduced
scale now); a game alternates frames with and without a view (each view after one without is left unscaled).

## D122 — DLSS's CPU cost cut again: no submission before the upscaler, cheaper matching (2026-11-03, Gustavo)

**Decision:** five cuts to what DLSS / FSR 3.1 add to the renderer thread:
- **No submission before the upscaler.** `Upscaler::Apply` flushed the context before `InvalidateState` because
  DiligentCore's `InvalidateState` dropped the command buffer. DiligentCore patch 0010: `InvalidateState` keeps the
  command buffer, its pending barriers, its command count and the open queries' counts, and forgets only the cached
  bindings (pipelines, descriptor sets, vertex and index buffers, render pass); after a Flush it does what it did.
  The frame stays one submission.
- **The vote's comparison** (`Close`) took the largest value through an initializer list, which became a vectorized
  min/max per element: plain `std::max`.
- **The draw's camera test** (D120) is `CameraVote::WithinPx`: 15 points (the corners at +-0.75 and the centre, at z
  0.5, 0.99, 0.9999), squared distances, the first beyond 0.1 px ending it; `DistancePx` (45 points) stays for the
  log's comparison with the view hooks.
- **`RenderTargets::FindColorOverDepth`** (D113, asked by every draw with depth, with or without DLSS) walked every
  target: the k_8_8_8_8 single-sampled color targets at the depth's base and pitch are one run of the ordered map,
  found with `lower_bound`.
- **`ObjectMotion::Match`** compares a draw's constants as runs of registers the view does not share (one `memcmp`
  each instead of one per register), skips the distance when its key has one entry last frame (it is that object
  however far), skips the view's comparison of a register already found mixed, and finds the last frame's entries in
  a sorted (key, entry) index made at the frame's end instead of a hash map that allocated a node per draw.
  `ChangedOnlyIn` uses the same runs.

**Why:** Gustavo (2026-11-03): DLAA's renderer CPU in GH Metallica's busiest venue kept it under 160 FPS. Sampled
there, the DLAA-only functions were the flush and submission 1.7 % of the renderer thread, the vote's min/max 0.7 %,
the distances 1.1 %, the color-over-depth search 1.1 % (0.7 % with SMAA), the matching 1.9 %.

**Results** (GH Metallica, the busiest venue of the test route, 3440x1440, 160 FPS, V-Sync, sampled; the log's
renderer CPU per 600 frames from frame 21000, averaged): DLAA 5.69 -> 5.26-5.33 ms, frame interval 6.56 -> 6.40-6.44
ms; SMAA 4.52 ms, 6.27 ms. In the samples the flush, the min/max and the color-over-depth search are gone, the vote's
offers 1.4 -> 0.3-0.6 %; the matching stayed at 2-3 % (it depends on the scene's draws). DLAA's own CPU left is about
0.4 ms a frame: NGX's evaluation (inside NVIDIA's code, 1.8-2.8 %), the matching, the motion draws.
The GPU side, measured with timestamps around the upscaler's passes (a temporary probe): the camera's motion vectors
0.03 ms, the objects' 0.01 ms, the output's copy 0.035 ms; DLSS itself 1.21-1.25 ms for DLAA (preset K) and
1.54-1.58 ms for Performance (preset M, 1720x720 in) at 3440x1440, against SMAA's 0.16-0.18 ms. The game's whole 3D
view costs less than that, so no DLSS mode draws GH Metallica for less GPU time than SMAA.
On this PC the NVIDIA App's global DLSS override was on: NGX loaded its own DLSS (310.9.16, not the 310.5.3 the game
ships) and its presets (`DRS Overridden Preset`: K for DLAA, Quality and Balanced, M for Performance, L for Ultra
Performance), whatever the application asks: a render preset option (tried: DiligentCore's DLSS creation setting
NGX's `DLSS.Hint.Render.Preset.*`) changed nothing here, and was left out.

**Revisit if:** another library records into the command buffer and changes graphics state the context does not
rebind (vertex buffers are rebound, dynamic viewport and scissor are set by the next draw).

## D123 — Frame generation: AMD FSR 3.1's frame interpolation, without its swap chain (2026-11-03, Gustavo)

**Decision:** `native_x_renderer_frame_generation` (off by default): a frame between each two of the game's, presented
before the game's, through the FidelityFX API's frame generation (the `amd_fidelityfx_vk.dll` FSR 3.1 already loads,
SDK 1.1.4, its `ffx_framegeneration.h` vendored), `src/framegen.{h,cpp}`:
- **Without AMD's frame interpolation swap chain.** FidelityFX offers one that replaces the application's swap chain
  (its own present thread and pacing); DiligentCore owns ours. Its frame generation context also runs alone: with
  `FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY` it only interpolates, into a texture of ours, on our command
  buffer (the provider's source, `ffx_provider_framegeneration.cpp`, checked).
- **Its inputs are the temporal upscaler's** (D47-D49): after DLSS or FSR 3.1, the view's depth (the R32_FLOAT copy FSR
  takes, now made for DLSS too), its motion vectors, the jitter and the camera go through FidelityFX's prepare pass.
  Frame generation needs DLSS or FSR 3.1 on (logged otherwise).
- **At Present** the frame is composed into an image of its own (`ComposePicture`, the letterbox, the guest's gamma
  ramp, FSR 1 / NIS / CAS as before), the frame between the last one and it is generated, and both are copied into the
  swap chain's back buffer and presented, the generated one first, the SDK's dialogs drawn over each.
- **The HUD:** the scene before it, the profile's `scene_resolve_caller` (SMAA's point, D41), is copied when it is
  resolved and composed the same way; FidelityFX takes the HUD from where the frame differs from it and does not move
  it with the scene.
- **V-Sync is on while it is** (`Device::ForceVsync`): FIFO shows the two a refresh apart. Without it, MAILBOX
  replaced the generated frame with the game's; waiting half a game frame on the renderer's thread between them made
  frames come 60 ms apart now and then.
- Not with the guest's swaps (D86) for now. The game must run at half the display's rate.

**Why:** Gustavo (2026-11-03): DLSS cannot raise the frame rate where the renderer's CPU is the limit (D122); frame
generation does. AMD's first: it allows V-Sync on Vulkan (NVIDIA's frame generation does not, Streamline's DLSS-G
guide) and runs on any recent GPU. POTCAWE first (its HUD almost still), GH Metallica next (its note highway).

**Results** (POTCAWE, Beckett's dock, 3440x1440, DLAA, `potcawe_60fps`, a 160 Hz display):
- Every game frame gets one: 600 generated in 600; presents 8.33 ms apart (RTSS: 120 FPS), the longest 18 ms (as
  without frame generation); the renderer's thread 4.0 ms per present (two a game frame; 7.1 ms a game frame without).
- The generated frames, shown alone (a temporary probe): the dock, the water and Jack turning clean; the HUD smeared
  along the camera's turn without the HUD-less picture, clean with it.
- The HUD-less copy as a transfer (`CopyTexture`) made frames come 60 ms apart every few seconds (bisected with probes:
  the copy, not the composition nor FidelityFX); drawn with the blitter, as the renderer's other copies, it does not.
  Why is not known.
- At 120 FPS on a 160 Hz display FIFO cannot space the frames evenly; a 120 Hz mode (or a game at 80) can.

**Revisit if:** a game's HUD is not drawn after its scene resolve; the display's rate is not twice the game's; the
guest's swaps are used (D86).

## D124 — Frame generation: the motion of the 2D layer drawn after the view (2026-11-03, Gustavo)

**Decision:** `Profile::overlay_motion` (`src/overlay_motion.{h,cpp}`): in a game whose 2D layer after the main 3D view
is drawn with inline vertices whose first two floats are their position in pixels of the output canvas, frame
generation (D123) gets that layer's motion from its vertices:
- each such draw after the view's end (an inline draw, a quad or triangle list) is matched with the last frame's draw of
  the same kind (vertex and pixel shaders, vertex count, stride, primitive type) whose center is closest, within 64
  canvas pixels; its vertices' movement since then is drawn at Present into the view's motion vectors, over the scene's,
  with the near plane's depth into the depth copy (FidelityFX dilates the motion by the nearest depth). A draw without
  a match stands still; the HUD, standing still, keeps its place. The HUD-less picture is not used then.
- `Profile::overlay_motion_adjust`: a game callback, on the renderer's thread, with the frame's draws (vertex shader
  hash, positions, last positions, matched), for movement the vertices do not show.
- Frame generation's prepare pass moved to Present (the view's inputs kept from its end), after that motion is drawn.
- A view found from the draws (D119) has no view matrix: the camera's near and far planes and field of view for
  FidelityFX come from the world-view-projection of the view's first draw (`DrawPath::scene_start_matrix`;
  `CameraFromViewProjection`, now public: a world transform leaves them as they are). GH Metallica: near 0.1, far 400,
  44.5 degrees (the defaults were 0.1, 1000, 57).

GH Metallica's profile: `overlay_motion`; its adjustment (`src/native_x_renderer_ghmetallica.cpp`) moves the note
highway's board: its 1600-vertex grid and its texture coordinates stand still while the texture it shows (drawn each
frame into a 768x1024 target) scrolls, so the beat lines (matched, moving with that texture) give, at each height, where
the board's surface was a frame ago, and how far it spread from the highway's middle.

**Why:** Gustavo (2026-11-03): in GH Metallica the note highway must be interpolated as the scene is. A song frame's
trace: after the view, the bloom composite (a rectangle list in clip space) and 63-80 inline draws into the output: the
board's grid, the strings, the beat lines, the notes, the strike buttons and the HUD, all in pixels of the 1280x720
canvas (a 522-vertex strip placed by its shader, the sustain tails, is not: left out, it takes the board's motion
under it, which is its own). Logged over three frames (a temporary probe): beat lines and notes 0.6 to 9 pixels lower
each frame, in the same draw order; strike buttons, strings and HUD still; the board's positions and texture
coordinates the same.

**Results** (GH Metallica, a song at 3440x1440, DLAA, `ghmetallica_frame_rate = 80`, V-Sync on the 160 Hz display):
- 600 frames generated in 600; ~64 2D draws a frame, 99.9 % matched.
- The last real frame, the generated one and this one dumped at the same moment (a temporary probe): beat lines, notes,
  strike buttons, the board's art and the HUD where they belong in the generated frame. Without this, the board's art
  was a blend of the two frames and the beat lines doubled (taking the stage's motion), and with the scene resolve as
  the HUD-less picture (before the bloom composite) the whole stage was blurred and blocky.
- Where a still string crosses a moving beat line, the line's pixels under it keep the string's (no) motion: a gap of
  a few pixels in the generated frame.
- 159 FPS shown (6.29 ms average), the renderer's thread 3.68 ms per present (7.4 per game frame), GPU 3.13 ms per
  present (frame generation about 2.3 ms of it at 3440x1440), 54 % busy and 134 W; DLAA at 160 without it 157 FPS,
  5.36 ms a frame, 66 %, 156 W; at 80 without it 33 %, 85 W.

**Revisit if:** a game's 2D layer is not in canvas pixels or is drawn from vertex buffers; draws of one kind come
closer than they move in a frame; GH Metallica's vertex shaders change (the adjustment knows the board's and the
beat lines' by their hashes).

## D125 — A minimized window's frames are still ended (2026-11-04, Gustavo)

**Decision:** while the window has no area (`Device::UpdateSize` false: minimized, as Alt+Tab from exclusive fullscreen
leaves it), `ExecutePresent` ends the frame without showing it: `Device::FinishHiddenFrame` signals the frame's fence,
submits the work recorded, and calls the immediate context's `FinishFrame` and the device's `ReleaseStaleResources` (what
DiligentCore's `SwapChainVkImpl::Present` does for a minimized swap chain), then waits for the frame
`kMaxFramesInFlight` back as `Present` does.

**Why:** Gustavo (2026-11-04): GH Metallica closed three times when he pressed Alt+Tab in a song (exclusive fullscreen,
3840x2160, 120 FPS). Its logs: from the Alt+Tab on, a 16 MB host-visible page created every 30-80 ms, ~940 MB in two
seconds, then "Space in dynamic heap is exhausted!" and an access violation in memcpy (VCRUNTIME140, WER). The present
command returned before anything when `UpdateSize` failed, so the frames went on being drawn (the game keeps running)
but none was submitted or finished: DiligentCore releases a frame's dynamic memory and its uploads' staging only at the
end of a frame.

**Results:** the game minimized for 15 s on a hidden desktop (WM_SYSCOMMAND SC_MINIMIZE, then SC_RESTORE; the title
screen, which uploads far less than a song): host-visible pages up to 464 MB before, released only at the restore;
16 MB after (one page), the frames counted while minimized, the game drawing again at the restore. Not seen in a song
yet (Gustavo's test).

## D126 — A pass drawn frame after frame does not wait for its pipelines (2026-11-07, Gustavo)

**Decision:** an offscreen draw into a target the game has drawn into on more than 16 frames, each at most 4 frames after
the one before, does not wait as D101's do: it is skipped until its shaders and pipeline are ready, as the scene's draws
(D28). Every other offscreen draw still waits, up to 3 s. `native_x_renderer_skip_steady_passes` (on) turns it off. The log's
creation line counts these draws, and a wait of 50 ms or more logs its target and how many frames it has been drawn on.

**Why:**
- **One pipeline stopped the game.** The driver can take most of a second for a pipeline it has never seen, and D101's wait
  stops everything behind it: GH5 in a song, 784.6 ms for one draw, the audio late afterwards, on a player's first run of
  each song (Gustavo). D101's own "Revisit if".
- **A lower limit on D101's wait is wrong.** D101 exists because a skipped draw can leave garbage in a resolve for the whole
  session: a pass drawn once does not come back. A pass drawn every frame does: skipped, it is one or a few frames behind,
  and mends itself.
- **Frames in a row, counted on the target.** A target has no other sign of what is drawn into it. In doubt it waits: a
  pass too young to tell, or one drawn rarely, behaves as under D101. Frames, not time: such passes follow the game's frames.

**The cost:** what a skipped draw leaves out of its pass (a shadow, a glow) is missing until the pipeline is ready, under a
second. A pass drawn once into a target that another pass draws every frame would be skipped too; the targets are keyed by
EDRAM base, pitch and format, and no such case is known.

**Evidence:** the driver's own cache hides a stall on a second run; the translator bakes the render scale in, so a window
size not used before gives shaders new to the driver. GH5, Party Play at 160 FPS, no pipeline storage: off, 16 waits in the
song, worst frame 41 ms (`gh5_281`); on, 0 waits, 21-22 ms (`gh5_282`, `283`). Three whole songs by Gustavo that way
(`gh5_284`-`286`): no wait of 50 ms in a song, at most 20.4 ms, and no stutter felt. The stage's first frames still wait (up
to 563 ms, `gh5_283`: 320x180 and 400x400 targets drawn on 1 to 3 frames), and the band lobby's cards (220x405, about 60 ms):
kept, before the song.

GH Metallica's career first song with no stored pipelines, D101's own case, at 120 FPS: on, at two new window sizes and at
3440x1440 (`ghmetallica_658`, `660`, `662`), no garbage in the opening cinematic or the song's first 20 to 30 s; 41 draws
waited in each run, at most 58 ms (3.8 ms at 3440x1440, whose shaders the driver had), and 19 to 52 steady draws were
skipped, from the song's load on. **The images do not prove it alone:** with `native_x_renderer_wait_offscreen_pipelines`
off (`ghmetallica_659`, `661`) they are clean too, with the same draws skipped as `ghmetallica_293`, which had the stripes
(8 and 9 before the cinematic against its 8 and 8): an undefined target holds whatever its memory held. The safety is in
the rule: a steady target has been drawn into, so a skip leaves its last frame's pixels, not undefined ones. Test-Games of
the ten games, and each one's first screens cold on a new window size: no errors, no garbage, every draw matched
(`recomp-tools/runs/2026-11-07_d126_b`).

**Revisit if:** something is missing for good after a first run in a game: a pass drawn once into a steady target.

## D127 — The reduced copies of the screen at the game's resolution (2026-11-07, Gustavo)

**Decision:**
- **`Profile::unscaled_screen_fractions`:** a game's surfaces of its output size divided by a whole number of 2 or more on
  both axes, within a pixel (1280x720: 640x360, 427x240, 320x180, 160x90...), are a target kind of their own,
  `RenderTargets::Kind::kNative`, at scale 1, whatever the render scale. A resolve through such a surface goes into a
  resolved texture at scale 1 (`ResolvedTexture::native`, part of its key), whatever target the copy then reads.
- **A resolve from a larger scale into a native texture** (the 640x360 4x MSAA surface that reads the 1280x720 target, D95)
  averages every source texel under each destination texel: `Blitter::Source::kColorBox`, bilinear taps at most 2 texels
  apart across the footprint (5.375 x 4 host texels at 3440x1440). Every scaled color resolve uses it: where the footprint
  is 2 or less (an alias at one scale, a reduced view brought to the render scale, D49) it takes the one tap in the middle
  that `kColorScaled` took.
- **Native textures get no `textures_resolution_scaled` bit** (D38): at scale 1 there is nothing to revert in their texel
  offsets (`Textures::IsResolutionScaled`, formerly `IsResolved`).
- **`native_x_renderer_unscaled_screen_fractions`** (true) turns it off, for an A/B; it does nothing at a render scale of 1.
- GH Metallica's profile sets it. No other profile does yet.

**Why:**
- **A lattice in the bloom** (a player's GitHub issue: "the buffer for the shaders has to be at the original resolution";
  Gustavo agreed). GH Metallica's post-processing (`sub_824B80C0`, a song's trace dump, `ghmetallica_092` frame 18421):
  the scene 2x2-averaged into 640x360 through a 4x MSAA surface; a glow pass drawn into 320x180 with its own depth; a
  bright pass; a separable 16-tap blur whose offsets and weights are float constants (c64-c95) computed for 320x180 texels;
  the same downsample and blur for the depth of field; the composite at 1280x720 samples both. At 3440x1440 the 320x180
  targets were 860x360: the taps landed 2 to 2.7 host texels apart, a bilinear tap reads two, so rows and columns were
  skipped and each bright detail of the glow pass, drawn at host resolution, came out as a grid of copies instead of a
  halo.
- **The translator cannot fix it.** It reverts the render scale in a fetch instruction's own offsets (D38); these offsets
  are constants the game computed for the guest's size. More taps would mean a replacement of each game's shaders.
- **At scale 1 the passes are the console's**: the taps step one texel, the composite filters the result up as the
  console does from 320x180 to 1280x720. They cost less GPU too.
- **Fractions of the screen, not "small targets":** GH Metallica draws its HUD's text into a 512x128 target (the text batch
  0x82C29CE0), which would get blurrier at scale 1, and its characters' blob shadows into 256x256 and 128x128 (blurred by
  the same functions, not reduced copies of the screen): both stay at the render scale. A rule by name of the game's
  surfaces would need their addresses in the profile; the size of a screen fraction needs none.
- **A box filter for the 640x360 resolve:** at scale 1 it would otherwise read one bilinear tap of the 5.375 x 4 host texels
  under each texel, a quarter or less of them: small bright details (the stage's lights) would flicker in the bloom.

**Evidence** (`GHMetalRecomp/local_docs/36-bloom-lattice.md`, `evidence/17_bloom`):
- A hidden-desktop run to the intro (`ghmetallica_663`): the 320x180 color and depth targets and their three resolve
  textures created native, 320x180 on the host; no warning.
- Gustavo's songs at 3440x1440 and 160 FPS, on (`ghmetallica_664`, `666`) and off (`665`): on, the 640x360 alias and its
  resolve at scale 1 too, 6 native targets and 7 native textures; the logs clean (no scale mismatch, no pixel position
  read in a native draw); 5 resolves skipped per frame in both, the crowd atlas's mips (as before); frame interval
  6.26 ms in both.
  His crops of the stage's neon snake and lights: off, the glow doubled into offset copies; on, one smooth halo
  ("ya parece estar solucionado").

**Limits:**
- **Occlusion queries** count at the render scale or the reduced one (D49): a query over a native draw would report its
  samples divided by the render scale's area. GH Metallica issues none.
- **The pixel position** a shader reads is the translator's, which reverts the render scale (D37): wrong in a native draw.
  Warned once; none in GH Metallica's songs.
- **In ultrawide** the native copies hold the widened view at 16:9's pixel count: the bloom and the blurred background are
  1.34 times coarser across at 21:9 than on the console at 16:9. Not seen.

**Revisit if:** a game's post-processing works on targets that are not fractions of its output (a 512x512 bloom chain), or
another game shows the lattice: its profile sets the flag (the Guitar Hero games share this engine's post-processing).

## D128 — The render scale as a constant of the draw, not of the translation (2026-11-07, Gustavo)

**Decision:**
- The translated shaders read the scale they revert from the system constants (the SDK's recomp change 73,
  `SpirvShaderTranslator::SetDynamicResolutionScale`), not from constants written into each translation (change 30,
  D37): `texture_resolution_scale` (the resolution-scaled textures' scale, its reciprocal) and
  `pixel_position_scale_reciprocal`, members the translator declares only in that mode.
- `DrawPath::FillSystemConstants` fills them for each draw: the textures marked in `textures_resolution_scaled` at the
  render scale, as before; the pixel position of parameter generation at the scale of the draw's own target: the
  render scale, the reduced one (D49, D121), the shadow maps' (D92), or 1 for a native reduced copy of the screen
  (D127). The two warnings for a pixel position read in a reduced view or a native copy are gone.
- The reciprocals are computed on the CPU as the translator computed its constants (`1.0f / scale`), and at a scale
  of 1 the shaders multiply by 1 where they did nothing: a draw computes what it computed.
- `native_x_renderer_scale_in_constants` (true, read at startup) turns it off: the scale written into each
  translation, as before.

**Why:**
- **Every new window size compiled every pipeline again.** The scale was part of the SPIR-V, so a window size, an
  internal resolution or an FSR 1 / NIS setting not used before gave the driver shaders it had never seen (D126's
  evidence), and its pipeline cache kept a copy per scale: GH Metallica's `41560830.vkcache` held 69,252 KB for 473
  pipelines (King Kong Recompiled's, whose scale is a shader constant, 37.9 MB for 3,214). D42's records helped only
  with the translations.
- **A shipped pipeline list needs one translation per shader** (plan.md "Later", 2026-11-07), and a draw at another
  scale than the render scale needs its own (D127's limit).
- **A uniform read costs nothing measurable** next to the fetch it scales.

**Evidence** (a scratchpad program, not in any repository: every translation recorded in a game's pipeline storage
translated with the SDK's translator configured as NativeXRenderer configures it, against the SDK's last commit
without the change; `spirv-val` of the Vulkan SDK 1.4.363 with `--target-env vulkan1.2 --scalar-block-layout`):
- GH Metallica's storage (335 shaders, 364 translations): without the new mode the SPIR-V is byte for byte the old
  SDK's, at scale 1 and at 2.6875 x 2 (3440x1440). 175 of the 364 changed with the scale; in the new mode those 175
  read `texture_resolution_scale` and none reads `pixel_position_scale_reciprocal` (no parameter generation in this
  game). The same 4 translations fail validation in every mode, old SDK included, on a rule newer than the translator
  (VUID-StandaloneSpirv-None-10684: an ArrayStride on the function variable `xe_var_rectangle_per_vertex`); the new
  mode adds no error.
- The ten games' storages, the same way (3,825 translations): without the new mode not one differs from the old SDK's
  at either scale; the scale changed 2,063 of them (GRAW 468 of 625, Kameo 490 of 820, the Guitar Hero games 102 to
  175 each, POTCAWE 133 of 253), and in the new mode exactly those read `texture_resolution_scale`. The pixel position's
  code is in 174 (Kameo 171; GH5, Band Hero and World Tour 1 each), all valid. Validation fails only on the rule above,
  in the same translations in every mode (GH Metallica 4, Van Halen 2).
- Gustavo played most of the games with it (2026-11-08): no difference seen.

**Limits:**
- The textures' scale is still the render scale for every texture marked as resolution-scaled, as before: a texture
  resolved from a target at another scale is not marked differently.
- The first run after this change compiles every pipeline once (new SPIR-V); D42's records are unchanged and still
  used.

**Revisit if:** a game's draws read the system constants' size or layout in a way the two new members break (none
known: they are the struct's last members), or a driver shows a cost for the uniform reads.

## D129 — A pipeline list beside the game, compiled before Play (2026-11-08, Gustavo)

**Decision:**
- **The list.** `<TITLEID>.pipelines.list` beside the executable (`src/pipeline_list.h`, format "XNPL" version 1, made for
  one storage version and `PipelineState` size): D42's translation and pipeline records as they are, and each shader by
  the XXH3 of its microcode, without the microcode. A pixel shader is the program the game's files hold; a vertex shader
  is one of them with its vertex fetches patched by the D3D library for the declaration it draws with, so its record also
  has the hash of the program as the file holds it and, per patched vfetch, the new values of the fields a declaration
  sets (`kFetchFields`: const_index and sel, prefetch_count, dst_swiz, the format bits, format, exp_adjust,
  is_mini_fetch, stride, offset; the instructions from the control flow, the SDK's `ucode.h`). A vertex shader patched
  anywhere else is left out of the list.
- **The game's shaders.** `Profile::shader_files` names the game's files that hold its compiled shaders (XDK shader
  containers: magic 0x102A1100 pixel, 0x102A1101 vertex; dword 1 the header's size, where the microcode section starts;
  dword 2 the section's size), relative to the game data root; `Profile::title_id` names the files. A program is looked
  up by its length and hash among the tails of the sections (GH Metallica: the program ends its section, after 64 bytes
  of literal constants when the header's dword 5 is set). Rebuilt microcode is checked against the record's hash.
- **Two tool modes** (`src/tools.cpp`, run from the SDK's recomp change 74 `ReXApp::OnToolMode`, without a window or a
  guest): `--native_x_renderer_make_pipeline_list=<list>` with `--native_x_renderer_pipeline_list_inputs=<a>|<b>` makes a
  list from storages, read without being changed (`PipelineStorage::Read`); `--native_x_renderer_prepare_pipelines=<progress
  file>` resolves the list with the player's files, adds it to the player's storage (D42, which keeps what it had), and
  makes every stored translation and pipeline as the draw path's start does, on a device created as the game creates it
  but without a swap chain (`Device::Create(nullptr, ...)`), with every core (DiligentCore's compilation threads and two
  to four translators); then it saves DiligentCore's pipeline cache and writes a stamp, `<TITLEID>.prepared` beside the
  storage, naming the executable, the SDK's `rex*.dll` and the list (size and last write time) and the driver
  (`Device::DriverIdentity`: vendor, device, driver version, pipeline cache UUID). The progress file is one line,
  `<state> <done> <total> [note]`, replaced whole.
- **The launcher** (RecompLauncher 3.14.0, `game::kHasPipelineList`) runs the preparation at Play when the game draws with
  NativeXRenderer and the stamp is missing or names another executable, list or driver: "Compiling shaders" with its
  progress and a Skip button, then the game. Skipping stops the tool; the game compiles at its draws, as before.

**Why:**
- **A first run compiled at its draws.** D42 helps from the second run on; a player's first song, and a first visit
  anywhere, waited or skipped draws (D101, D126). The list carries what Gustavo's play found.
- **Nothing of the game ships.** The list names shaders by hash and vertex layouts in the ISA's terms; the microcode
  comes from the player's own copy (King Kong Recompiled's list has hashes too; Hell's Gate ships the microcode).
- **The launcher, not the game:** a progress bar the player can skip, before the game's own threads need the cores.
- **Every shader the game has is in one file** in the Guitar Hero games (`MaterialLibrary.bin.xen`): GH Metallica's engine
  makes all its shader objects from it at its start (sub_822E4460 -> sub_82454280 -> sub_824546C0 / sub_824547F8).

**Evidence:**
- GH Metallica's storages against its MaterialLibrary.bin.xen (3,845 containers): all 154 pixel shaders byte for byte; the
  181 vertex shaders are 156 of the library's with only their vfetch fields changed. Van Halen, GH5, Band Hero and Smash
  Hits the same (Aerosmith, GH3's engine: one vertex and one pixel shader from elsewhere).
- The list from Gustavo's two storages: 335 of 335 shaders, 364 translations, 473 pipelines, 93,589 bytes (the storage
  with microcode: 201,107).
- The preparation on an empty storage, RTX 4070 Ti, 24 threads: 364 translations and 473 pipelines in 1,213 ms (NVIDIA's
  own cache likely warm from earlier play), 348 ms the second time; pipeline cache 8.6 MB. The game started after it:
  the 473 stored pipelines created in 115 ms after the first draw, 1 draw skipped in 4,200 frames (the translations are
  made again at every start, 216 ms on two workers). From the launcher (Gustavo, a test install): "Compiling shaders"
  0.7 s, then the game; Play again went straight to the game; Skip on a held preparation started the game at once.

**Limits:**
- Only what the play behind the list found: a pipeline it never drew compiles at its draw, as before. A list is made for
  one storage version: it is refused after D42's records change.
- A pixel shader's translation depends on the vertex shader it is drawn with (its interpolators): the list prepares the
  pairs that were drawn.
- The translations are not stored: the game's start makes them again (D42's records).
- A game without its shaders in one file needs another way to find them (the D3D library's shader creation hooked).

**Revisit if:** a game's containers hold their programs elsewhere than at the end of the section (its lookups find
nothing: the tool logs "not found"), or players' lists are collected (King Kong's two-players rule).

## D130 — Dynamic rendering, without render pass objects (2026-11-08, Gustavo)

**Decision:** the device enables Vulkan's dynamic rendering (VK_KHR_dynamic_rendering, core in 1.3) where it has it
(`EngineVkCreateInfo::FeaturesVk.DynamicRendering` optional). DiligentCore then creates no render pass or framebuffer
objects: its pipelines name their targets' formats and sample count (VkPipelineRenderingCreateInfo), and its context
begins and ends rendering itself (vkCmdBeginRendering), clears included. `native_x_renderer_dynamic_rendering` (true,
read at startup) turns it off; the log says which the device draws with.

**Why:** the first step to pipelines linked from parts (Vulkan's graphics pipeline libraries, plan.md "Later"): the four
parts of a pipeline must have compatible render passes or none (VUID-VkGraphicsPipelineCreateInfo-pLibraries-06628),
and with render passes a vertex shader's part would depend on the targets it draws into. Nothing in NativeXRenderer
makes render passes of its own: the occlusion queries end a pass with a barrier (queries.cpp), which ends a dynamic
rendering scope the same way, and patch 0010's InvalidateState forgets either kind.

**Evidence:** GH Metallica, RTX 4070 Ti: Test-Games (`runs/2026-11-08_033622`) NativeXRenderer OK, observer 7/7, image
difference 7.21 (threshold 12), Xenos OK; the log without errors, the 473 stored pipelines created in 111 ms. The
pipeline preparation (D129) on dynamic rendering: 473 pipelines in 354 ms, none failed.

**Limits:** every pipeline is a new one for the driver once (its create info changed): the launcher's preparation
(D129) runs again after the update, as for any new executable. The other games not checked yet.

**Revisit if:** a driver draws differently without render passes (an attachment's load or store), or a library that
records into NativeXRenderer's command buffer (NGX, FidelityFX) expects a render pass.

## D131 — One resource signature for the game pipelines (2026-11-08, Gustavo)

**Decision:**
- The game pipelines share one explicit DiligentCore resource signature, "NativeXRenderer game pipelines"
  (`PipelineCache::Initialize`): per stage, the shared memory (`XeSharedMemory`, a buffer view) and the system, bool/loop
  and fetch constants (static, set once on the signature), the stage's float constants (`XeFloatConstants`, mutable: each
  pipeline keeps its own buffer, set in each of its shader resource bindings), then 32 textures and 16 samplers for a
  pixel shader, 8 and 8 for a vertex shader (mutable with binding sets, D111, else dynamic).
- The translated shaders' textures and samplers are named by their place (`spirv::NamePositionally`, after the SDK's
  translator, which puts a stage's T images at bindings 0..T-1 of its texture set and its samplers after them): image b
  becomes `xe_ps_t<b>` / `xe_vs_t<b>`, sampler T + j `xe_ps_s<j>`, each variable's own name replaced. A shader with more
  textures or samplers than the signature has keeps the translator's names, and a pipeline with such a shader its own
  layout, as before (logged once); so do the motion pipelines (D48).
- Shader resource bindings of the signature's pipelines come from the signature (`IPipelineResourceSignature::
  CreateShaderResourceBinding`: DiligentCore refuses the pipeline's).
- A commit transitions only when a texture needs it (`RESOURCE_STATE_TRANSITION_MODE_NONE` when every texture is
  readable, D82's test): the guest memory is made readable before the draw (`GuestMemory::PrepareForRead`) and the
  constant buffers are dynamic, so DiligentCore's walk over every resource of the binding, every slot of the signature,
  found nothing to do. This holds for pipelines with their own layout too.
- `native_x_renderer_resource_signature` (true, read at startup) turns the signature off.

**Why:** the second step to pipelines linked from parts (D130 the first): parts made without
VK_PIPELINE_LAYOUT_CREATE_INDEPENDENT_SETS_BIT need identically defined pipeline layouts (VUID-VkGraphicsPipelineCreateInfo-
pLibraries-06613), and a pipeline's implicit layout, made from both of its shaders, differed from pipeline to pipeline; a
shader's remapped SPIR-V depended on the shader it was paired with. With one signature a vertex or pixel shader's part is
the same whatever the other stage.

**Evidence:**
- The 3,825 stored translations of ten games (the D128 harness's SPIR-V): a pixel shader at most 24 textures and 12
  samplers (Kameo; the Guitar Hero games 14-20 and 6-10, GRAW 16 and 8, POTCAWE 22 and 8), no vertex shader texture, and
  no other resources than the five buffers.
- GH Metallica: the preparation tool (D129) makes its 473 pipelines with the signature, none with its own layout, none
  failed. Khronos validation, 45 s to the intro: no descriptor error; the same two errors with the signature off (the
  system constants' layout, VUID-VkShaderModuleCreateInfo-pCode-08737, and a queue family, both older). Synchronization
  validation: only swapchain hazards (acquire and present), none on the game's resources. Test-Games
  (`runs/2026-11-08_090837`): NativeXRenderer OK, observer 7/7, image difference 6.26; Xenos OK.
- The same song by Gustavo at 3440x1440 and 160 FPS, renderer CPU per frame over the song (about 485 draws and 350
  commits a frame): 2.23 ms before (D130), 2.38 ms with the signature and transitioning commits, 2.30 ms with commits
  transitioning only when a texture needs it. He saw no difference on screen.

**Limits:** 0.07 ms a frame more than before in that song (at the edge of two runs' noise). A shader with more textures
than the signature's slots keeps a layout of its own and will not have parts (D130's plan, plan.md "Later").

**Revisit if:** a game's shaders use more textures than the slots (the log names the first such pipeline), or use vertex
textures in numbers.

## D132 — Game pipelines linked from parts (Vulkan's graphics pipeline libraries) (2026-11-08, Gustavo)

**Decision:**
- **DiligentCore patch 0011** (`diligent_patches/`): a new `PSO_CREATE_FLAG_VK_LINK_FROM_LIBRARIES`. A pipeline created with
  it (asynchronously, with dynamic rendering, D130) is linked from four parts the device keeps
  (`RenderDeviceVkImpl::GetPipelineLibrary`, by kind and key, each part made once under its own lock): vertex input (the
  topology), pre-rasterization shaders (the vertex shader's final SPIR-V, polygon mode, depth clamp, viewport count),
  fragment shader (the pixel shader's SPIR-V) and fragment output (formats, samples, blending); the shader parts are
  keyed with the pipeline's resource signatures, the one of D131. Cull mode, front face, depth bias and the depth and
  stencil state are dynamic in the parts, so one part serves every such state; the context sets them when it binds a
  linked pipeline. The PSO is ready with the linked pipeline; its whole pipeline, made as before, is compiled behind every
  other task (priority -1) and replaces the linked one the next time the PSO is set (`PromoteWholePipeline`). A pipeline
  that cannot be linked is made whole. `IRenderDeviceVk::GetPipelineLibraryStats` counts parts made and reused,
  pipelines linked, replaced and made whole.
- **NativeXRenderer** enables VK_KHR_pipeline_library and VK_EXT_graphics_pipeline_library itself
  (`EngineVkCreateInfo::ppDeviceExtensionNames`, `pDeviceExtensionFeatures`), after asking the Vulkan loader whether the GPU
  has them with fast linking (`PipelineLibrarySupported`: DiligentCore fails a device with a missing extension).
  `native_x_renderer_pipeline_library`: `auto` (the default: an NVIDIA GPU; an AMD RX 9070 XT lost its device with it in
  King Kong Recompiled), `on`, `off`; read at startup, logged. The game pipelines with the resource signature get the flag
  (`PipelineCache`); the motion pipelines (D48) and NativeXRenderer's own are made as before.
- **The preparation tool (D129)** waits for the whole pipelines too (the thread pool's WaitForAllTasks) before it saves
  the cache, and starts the cache empty: DiligentCore's cache file only grew, and kept every earlier version's pipelines.
- The renderer's log reports the counts every 600 frames.

**Why:** a draw whose pipeline the driver has not compiled waits or is skipped (D28, D101, D126), 20-26 ms a pipeline on
average (King Kong's measure). With parts made once per shader, a new pipeline of known shaders is linked in
microseconds: a new state combination, a known shader with other targets. The list (D129) prepares the pipelines it
names; the parts cover what it does not name but whose shaders it does.

**Evidence (GH Metallica, RTX 4070 Ti, driver 105.56):**
- The preparation: 473 pipelines linked from 266 parts (reused 1,626 times), none made whole, 532 ms; every whole
  pipeline compiled after 707 ms; the cache 14.7 MB (23.3 MB before, kept from the versions before).
- Khronos validation, the tool and 45 s of the game: no error that was not there without it (the system constants'
  layout, 08737, and a queue family, 00384); no dynamic state error at the draws.
- Test-Games (`runs/2026-11-08_092908`): NativeXRenderer OK, observer 7/7, image difference 6.26; Xenos OK.
- Gustavo's song (the same as D131's, logs 695 and 701): renderer CPU 2.30 -> 2.35 ms a frame, the frame interval 6.26
  ms as before, one draw skipped at the start in both; 154 linked pipelines replaced by their whole pipeline during the
  song. He saw nothing different on screen.

**Limits:**
- Parts exist only for shaders drawn before (the list, the player's storage): a shader never drawn still compiles at its
  first draw, its part instead of a whole pipeline. Parts for every shader of the game's files would need a guess at each
  pixel shader's translation (its interpolators come from the vertex shader it is paired with: 21 modifications among
  GH Metallica's 154) and are impossible for vertex shaders (their fetches are patched per vertex declaration).
- Every new pipeline is compiled twice (linked, then whole), behind the game's work.
- NVIDIA only by default; untested elsewhere.

**Revisit if:** a driver draws a linked pipeline differently from its whole one (the linked one is used for one set at
least), or the parts' video memory matters (DiligentCore keeps them for the device's life).

## D133 — The pipeline list for the other games' shader files (2026-11-08, Gustavo)

**Decision:** the game shader files of D129 are read more widely (`GameShaders`, `src/pipeline_list.cpp`):
- **Any shader compiler version.** An XDK shader container's magic is 0x102A, the compiler's version byte, then 0 (pixel)
  or 1 (vertex): 0x11 in the Guitar Hero games (XDK 2.0.7978), 0x0E in GRAW (2.0.2417, `NewYetiShadersX360.sdf`).
- **Neversoft's CHNK files** are decompressed first (chunks with a 0x80-byte big-endian header: its size, the compressed
  size, the next chunk's offset, the uncompressed size and offset; raw deflate, stb_image's decoder): GH World Tour ships
  only `data/compressed/FXFILES/MaterialLibrary.bin.xen`. The last chunk's next offset may lead past the file's end.
- **dst_reg** joins the vfetch fields a list's vertex shaders carry: GRAW's D3D library sets the register an element is
  fetched into for the declaration too (GH5's in 40 instructions). It is the last field, so a list made before reads the
  same.

**Why:** moving the other games to D129 (Gustavo, 2026-11-08). Kameo and POTCAWE have no such file: Kameo's shaders are not
in its files as they are (compressed, or made at run time), POTCAWE's are spread over its level packages
(`FileList.000/.001`, partly compressed); a list there would need the D3D library's shader creation hooked.

**Evidence** (each game's stored pipelines against its files; GH Metallica's executable in its list tool mode on copies
of the files, no game run): GH Metallica 335 of 335 shaders, Van Halen 280 of 280, Smash Hits 182 of 182, GH5 278 of 278,
Band Hero 256 of 256, World Tour 400 of 400 from the compressed file, Aerosmith 157 of 159 (GH III's engine: one vertex and
one pixel shader from elsewhere), GRAW 570 of 588 (436 of 445 pixel, 134 of 143 vertex shaders; 18 not in the .sdf). Every
vertex shader found differs from its container's only in vfetch fields. GH Metallica's list made before reads the same
(335 rebuilt, its 473 pipelines prepared).

**Revisit if:** a game keeps its shaders in another container format or archive (Kameo, POTCAWE).

## D134 — Viewports within the device's maximum (2026-11-08, Gustavo)

**Decision:** a draw's viewport is computed (the SDK's `GetHostViewportInfo`) with its bound in guest pixels set to the
device's `maxViewportDimensions` divided by the draw target's render scale (`draw.cpp`), where it was 16384 guest pixels
whatever the scale. The SDK clamps the viewport to that bound and moves the rest into the NDC scale and offset of the
system constants, as its own Vulkan path does with the device's limit. `Device` reads the limit at creation
(`max_viewport_width` / `_height`, logged: "viewports up to WxH host pixels (D134)").

**Why:** a draw without clipping (`PA_CL_CLIP_CNTL.clip_disable`: the 2D layer, full-screen passes) gets a viewport of 8192
guest pixels; at 3440x1440 (scale 2.6875) that is 22016 host pixels, within NVIDIA's 32768 but past AMD's 16384
(`VUID-VkViewport-width-01771`, undefined behaviour on such a device). Found before the other games' move, with an AMD
device's capabilities simulated on an NVIDIA GPU (the Khronos profiles layer with gpuinfo.org's report of an RX 7800 XT,
intersected with the NVIDIA device's own limits) and the validation layer: in GH Metallica's title and songs at
3440x1440. Any game at a render scale above 2 (2560 wide and up) did it on AMD.

**Evidence:** GH Metallica at 3440x1440 under that profile: the error at the title before (ghmetallica_729), none after
(730). Without the profile (NVIDIA, 32768): the bound 12192 guest pixels, above the 8192 the SDK gives, so the viewports
are the same as before (731). At 1280x720 nothing changes either way.

**Revisit if:** a device reports a smaller `viewportBoundsRange` than its viewport size needs (Vulkan requires at least
twice the maximum dimension, so not expected).

## D135 — The command queue's waits spin only when the thread is close (2026-11-08, Gustavo)

**Decision:** `CommandQueue::WaitConsumed` spins (4096 pauses, about 0.1 ms) only when the renderer's thread is at most 8
commands from the target (`kSpinWithin`, `src/commands.cpp`); further behind it sleeps at once on the condition variable
the thread signals at the target, as it did after the spin. The producer's wait for a free slot (the queue full: one
command away) still spins.

**Why:** the command processor's gate (D71) waits for every command produced so far before each signal to the guest
(`WaitIdle`), and the thread usually has the rest of a frame's draws to run then: the spin almost always ended in the
sleep. In Kameo with internal 4K (Gustavo's spot, a WPR trace) `PassSignalGate` was 13 % of the command processor
thread's time, 12.6 % in this spin's atomic load. Found with the SDK's change 76 (`sync_only_lean`), the same
investigation: what the command processor thread does with NativeXRenderer, instead of a ring skimmer.

**Revisit if:** the gate's waits make the game's GPU waits late enough to show in the frame pacing (the wake-up from the
condition variable costs microseconds more than the spin).

## D136 — The pipeline list for shaders inside a game's archives, and vertex shaders linked to their pixel shaders (2026-11-09, Gustavo)

**Decision:**
- **`Profile::read_shader_archives`:** a game whose compiled shaders are inside archives NativeXRenderer cannot read gives
  its own reader, which the tool modes (D129) call with the game data root: it hands each decompressed buffer that holds
  XDK shader containers to the library, which scans it as it scans `shader_files`. POTCAWE's reader (its
  `src/level_packages.cpp`) walks `Data/FileList.bin`, the GEOM packages' shader records in `FileList.000/.001` and their
  Eurocom EDL blocks (method 2, ported by hand from the game's decoder `sub_8240DB30`).
- **`GameShaders` keeps a copy of each section, once** (by its hash and type), instead of whole files: a reader's
  buffers are dropped as soon as they are scanned, and a level's packages repeat the shaders the levels share (POTCAWE:
  42,647 containers, 1,812 different programs).
- **Vertex shaders patched in their exports.** A list's vertex shader may differ from its file also in ALU instructions
  that export (the export bit set in the file's copy or the patched one): `kAluFields` names every field of such an
  instruction (destinations, masks, swizzles, negations, predicate, source registers and selects, both opcodes), and a
  patch carries those that changed, as a vertex fetch's patch carries its fetch fields. Any other difference still
  leaves the shader out (`other_fields`). The list maker keeps the file's program the fewest fields away.
- **List version 2:** a patch's fields as 32 bits (the ALU table has 29), its slot's top bit for an ALU instruction's
  patch. Version 1 lists (the Guitar Hero games', GRAW's) read as before.

**Why:**
- **POTCAWE's first start** froze about 1.5 s at the Port Royal dock on a cold driver (20 offscreen draws waited, the
  longest 667 ms) and skipped 7,526 draws; with Gustavo's stored pipelines, none waited (POTCAWE's `local_docs/24`).
  D129's list was the way, but D133 left POTCAWE without one: its shaders are spread over its level packages,
  compressed.
- **Its D3D library links each vertex shader to its pixel shader** (XDK 2.0.5426; `xdk-d3d-reference.md`): 60 of the 116
  stored vertex shaders differ from the files in their exports, so D129 would have left them out with their pipelines.
- **The reader belongs to the game** (rule 1): the package format and the compression are Eurocom's; the library gets
  buffers. A recompiled decoder called from the tool mode was the other way (GHMetalRecomp's `local_docs/38`), but the
  tool mode runs without a guest.
- **Fields, not dwords:** the exports' patches are register numbers, masks, swizzles and the no-op's fixed values, in the
  ISA's terms like the vertex fetches' (D129: nothing of the game ships).

**Evidence** (POTCAWE's `local_docs/24` and `25`, RTX 4070 Ti, driver 105.56):
- The decoder against a mechanical C translation of `sub_8240DB30` (the 2026-11-08 scan's): the 750 EDL blocks of the
  shader records (29.9 MB) decode byte for byte the same, 72.3 MB in 0.3 s; with the one record stored as it is and the
  one type 15 entry, 752 buffers.
- The list from Gustavo's storage: 225 of 225 shaders (109 pixel, 116 vertex, 60 of them with linked exports; none left
  out), 253 translations, 327 pipelines, 78,707 bytes, in 1.1 s. What the patches change (a scratch analysis of the 60
  against a matching program of the files): 343 `vector_dest` values, 104 exports made no-ops, one position export's
  source registers 255 -> 10 with its swizzles.
- The preparation on an empty cache root and an empty NVIDIA cache: 225 of 225 shaders rebuilt from the game's files (0
  not found, 0 with another hash), 327 pipelines linked from 251 parts in 1.9 s, every whole pipeline at 3.5 s, the
  process 4.1 s. The game after it at the dock: 0 offscreen draws waited, 2 draws skipped while compiling, as warm (2 and
  0), against 20 waits (1,563 ms) and 7,526 skipped without the list.
- GRAW with this library (its build, then put back): its version 1 list prepared on an empty cache root exactly as
  before (570 of 570 shaders, 605 translations, 1,170 pipelines from 630 parts, as its build of 919371b). A list made
  again from its storage: 572 of 588 shaders (D133: 570), the 2 more vertex shaders with linked exports, 1,171 pipelines;
  prepared, 572 of 572 rebuilt. Its D3D library (XDK 2.0.2417) links some vertex shaders too.
- Test-Games (POTCAWE, both renderers, `runs/2026-11-09_162716`): observer 128/128, no new error or warning; the image
  marked for a look on both renderers alike, the camera turned toward the sea by a guitar controller plugged in (its
  axes on the right stick).

**Limits:**
- Only what the play behind the list reached; Gustavo's storage holds 327 pipelines. A level beyond it compiles its new
  pipelines at its draws, as before.
- The list maker accepts any change inside an exporting ALU instruction: a D3D library that rewrote more of them would
  carry more of the instruction's fields in the list.
- Kameo's patches (control flow, other ALU instructions) are not covered.

**Revisit if:** another game's vertex shaders differ from its files in control flow or non-exporting ALU instructions
(Kameo), or a reader's buffers are too large to hand over one at a time.

## D137 — The alpha of 2_10_10_10_FLOAT resolves at the host's precision, for a game that asks (2026-11-10, Gustavo)

**Decision:**
- **`Profile::float_7e3_full_alpha`:** a resolve of a `2_10_10_10_FLOAT` render target (RGBA16F on the host) still brings
  RGB to the 7e3 range and clamps alpha to 0-1 (D50), but no longer rounds alpha to the format's 2 bits. The blitter's
  `GuestRange` takes `scale.y` 1 (alpha at 2 bits, as before) or 2 (alpha clamped only); `BlitOptions::float_7e3_alpha_bits`.
- **`native_x_renderer_float_7e3_full_alpha`** (true, read at startup) turns it off for an A/B.
- POTCAWE's profile sets it. No other profile does: without it nothing changes.

**Why:**
- **POTCAWE's journal** (a player's report through Gustavo: "the first page's text looks odd, the next ones are fine").
  The open section's first page (the map section's objective, beside the map) had a hard, light, aliased halo around
  each letter, where the other pages have a soft dark drop shadow.
- **The first page is drawn into the HDR surface.** A trace dump of the journal (POTCAWE's run 619, frames 6158 and 6609):
  each frame the left page is composed in the scene's surface `0x40243E70` (`2_10_10_10_FLOAT`, then
  `2_10_10_10_FLOAT_AS_16_16_16_16` for its 22 draws: the parchment, the decorations, the underline, the text) and the
  right page in the HUD's `0x40268410` (`8_8_8_8`), the same draws; each is resolved, copied into a 1024x512 surface and
  resolved into its page texture, which the journal's view blends by its alpha over the book.
- **The text's shadow leaves alpha below 1, and 2 bits cannot hold it.** Rounded to 0, 1/3, 2/3 or 1, the shadow's
  smooth edge became steps, and where the alpha dropped the book's blank parchment showed through: light, hard rings.
  The 8-bit page keeps the same alpha smooth, so its shadow reads as a shadow.
- **The Xenos path shows the same** (its resolve packs the EDRAM format), at 1x as at 1.875x: it is the format, so most
  likely the console too. This goes beyond the console, for a game that asks.
- **Clamping stays:** D50's reason (an alpha above 1 from the journal's pages made its composite subtract the scene) is
  the clamp, not the rounding.

**Evidence** (POTCAWE's `local_docs/27-journal-text.md`):
- At 2400x1350, the journal opened at Beckett's dock: the first page's text with rounding (run 618), without (runs 622,
  624): the halos gone, the text as soft as the other pages'. The same halos on the Xenos path (run 620) and with
  NativeXRenderer at 1280x720 (run 621).
- Test-Games (POTCAWE, `runs/2026-11-10_012419`): both renderers OK, observer 1124/1124, image differences 1.65
  (NativeXRenderer) and 1.68 (Xenos, which this does not touch).

**Limits:**
- Every `2_10_10_10_FLOAT` resolve of the game keeps the precise alpha, not only the journal's: POTCAWE's scene copies
  too. The journal's backdrop (the view cleared to alpha 0.627) is blended at 0.627 where the console's 2 bits give
  2/3 (not measured: the paused scene behind the book shows a little more). The dock's image did not change beyond
  the route's noise.
- The Xenos path keeps the 2 bits.

**Revisit if:** a game reads a `2_10_10_10_FLOAT` copy's alpha as a mask that expects the format's 4 steps.

## D138 — Alpha to coverage's 2x2 dither on 1x targets, through the GPU's sample rate shading (2026-11-11, Gustavo)

**Decision:**
- **DiligentCore patch 0012** (`diligent_patches/`): the Vulkan device enables `sampleRateShading` where the GPU has it,
  as patch 0001 does `robustBufferAccess`.
- **The translator's `sample_rate_shading` feature** is set from the physical device (`SampleRateShadingEnabled`,
  `device.cpp`; `ShaderCache::Initialize`, `shaders.cpp`), where `Features(false)` left it off. The translated pixel
  shaders that may use alpha to coverage then write `gl_SampleMask`, and on a surface the game draws at 1x (D114's
  `auto`, or `dither`) alpha to coverage is the console's 2x2 dither, as on the Xenos path. A log line says whether it
  is on.
- Nothing else changes: `blend` (D69) and surfaces with the game's MSAA as before.

**Why:**
- **Kameo's grass** (Gustavo, 2026-11-10): with `auto` the tall grass of the Enchanted Kingdom had dark outlines; on the
  Xenos path it has none. The grass is drawn with alpha to coverage at 1x and does not blend. `blend` removed the
  outlines but made the grass see-through at another spot (the ground drawn before it shows where the alpha is below 1,
  and the depth written where it is at least 0.5 keeps the grass behind from covering it): GH Metallica's hair again.
- **D114's dither never ran.** The SDK's SPIR-V translator writes alpha to coverage through the sample mask, and writes
  the sample mask only with `sample_rate_shading` (SampleMask needs the SampleRateShading capability in some SPIR-V
  revisions); NativeXRenderer created it with `Features(false)`. So on 1x surfaces alpha to coverage was off since D69's
  `dither` (Kameo's grass shader had only the unused `alpha_to_mask` constant): every pixel that passed the game's own
  alpha test was drawn and wrote depth, the dark, nearly transparent texels at the blades' edges included. GH
  Metallica's hair looked solid with D114 because alpha to coverage was off there, not because of a dither.
- **The dither is what the console and the Xenos path do:** covered pixels opaque, the others discarded, so the grass
  drawn behind later fills them.

**Results:** Kameo (`local_docs/24-grass-edges.md`):
- at the first spot (2560x1440, run `kameo_421`) no dark outlines and the grass solid, as on the Xenos path;
- at the trolls' spot Gustavo saw the grass solid again;
- at 1:1 the blades' edges show the dither's fine stipple (the Xenos path at 3x is downscaled, which smooths it);
  Gustavo does not mind it.
Test-Games not run (Gustavo); the other games not checked yet: their 1x alpha to coverage dithers now (plan.md).

**Revisit if:**
- a GPU without sample rate shading: alpha to coverage stays off on 1x surfaces there (logged);
- a game whose dither shows too much at 1:1: `blend` for it, or a dither at the guest's pixels.

## D139 — Less CPU per draw on both threads: kept look-ups, programs by address, fewer clock reads (2026-11-11, Gustavo)

**Decision:** after the troll army's frame drop in Kameo (both threads near a full core at ~7,000 draws a frame at 120
FPS, the GPU at half), a round of per-draw costs found by line-level profiles (the source line of the innermost
library frame; Kameo's `local_docs/27-nxr-cpu.md`):
- **The renderer thread.**
  - The last draw's texture look-ups kept (`DrawPath::TextureMemo`): its binding set and, in the system constants, its
    textures' swizzles, signs and resolution scales, for a draw with the same pipeline, the same words in its used
    fetch constants, the same sampler bias and anisotropic override, while `Textures::Generation` (the kept look-ups'
    generation, D83) is unchanged. Two draws in three in Kameo; each looked up about eight views and eight samplers
    (30,000 a frame). The views' side effects are recorded per draw (`Textures::DrawRecord`: the stats counters,
    `NoteGuestRead`, the packed read) and replayed. A draw that looks its textures up again drops the memo before it
    writes the system constants, and keeps its own once its binding set is found.
  - The last four render targets found kept before the targets' map (`RenderTargets::Get`), forgotten when targets
    are freed.
  - The last draw's pipeline state and pipeline kept (the cache never frees a pipeline).
  - The renderer's own time (the log's renderer CPU) read with the processor's time stamp counter, converted with the
    steady clock's rate over the session; the pipeline wait's clock read only when a draw waits; the swap timeout
    (D86) checked one command in 16.
  - The SDK's recomp change 82: `SharedMemory::RequestRanges` returns at once when every page is valid, without the
    global lock (a draw's vertex and index requests).
- **The game's render thread (the capture).**
  - Programs recognized by the guest address they are loaded from (IM_LOAD), the microcode compared byte for byte with
    the program last loaded there, before hashing it (`StateTracker::LoadedAt`). The comparison is needed: a game may
    rewrite a program in place (Kameo patches its vertex programs' fetch strides).
  - A draw's packet writes to registers of the shadow runs skipped: the draw sends the shadow over them right after
    (D68), so the registers end as before (the shadow's values won before too); only the record is shorter.
  - `Send` compares whole 16-dword blocks as eight 64-bit words; the dirty fetch slots found by bits, consecutive ones
    sent together; `Info()` and the call table inline.
- Tried and dropped: an indexed draw's offset given as its first index with the buffer bound at 0 (no measurable
  gain); waking the renderer thread every N commands (the number of sleeps depends on the gaps in the game's work, not
  on a batch: only latency added).

**Why:** the renderer thread's time was spread over many small costs, none above 3 %, besides the driver's: the
textures' look-ups together ~16 %, the shared memory's lock and sort 5.7 %, `FillSystemConstants` 5.4 % (its texture
part), clock reads 3.4 %, the targets' map 2.5 %. On the game's thread the capture is about a third of the thread in
dense scenes; the microcode's hash was its largest single item.

**Results:** Kameo at the grass spot (2560x1440, 120 FPS, ~3,780 draws), A/B of alternating runs without a profiler:
the renderer's CPU per draw 1.32 -> 1.13 us (-14.5 %, 4.95 -> 4.29 ms a frame); at the trolls' area (~3,000 draws,
165 Hz) 1.58 -> 1.32 us (-17 %), the game's render thread 78.1 -> 75.2 % of a core for the same frame rate. The
microcode's hashing and comparing 4.4 -> 2.3 % of the game's render thread. Same images; the log's texture counts the
same; the observer at 100 % at the trolls' area (2,987 / 2,987 and 3,623 / 3,623 draws). Gustavo at 120 FPS
(3440x1440): 120 held where the troll army dropped to 105. At 160 FPS in ultrawide, the dense areas (6,000-6,500
draws) still drop to 130-150: the game's render thread is saturated (two thirds the game's code, its D3D library
about 15 %, a third the capture) and the renderer thread needs 6.0-6.5 ms of the 6.25. Test-Games not run (Gustavo).

**Revisit if:**
- a draw shows the last draw's textures (a look-up whose result changes without a fetch constant word, the
  generation, the bias or the anisotropic override changing);
- a game rewrites a program in place between two loads without changing its size and the comparison is too slow
  (keep a hash per address instead).

## D140 — The capture on the game's render thread: setters followed lean, draws published without a fence, the shadow compared once (2026-11-11, Gustavo)

**Decision:** three changes to what the capture costs the game's render thread per call, after D139 left Kameo's dense
areas at 130-150 FPS at 160 in ultrawide with that thread saturated (Kameo's `local_docs/27-nxr-cpu.md`):
- **Setters followed lean.** A call marked `kSetter` in `calls.inc` (the render target, depth, viewport, scissor,
  shader, declaration, stream, index, texture and float constant setters), with the renderer alone (no trace, no
  observer), only notes the device's write pointer when it starts (`StateTracker::EnterLean`). When it returns, a
  pointer that did not move means it wrote only the shadow: nothing else is done, no tracker entry, no renderer call.
  A pointer that moved, or a call inside it (a segment change in its reservation: `PromoteLean`), makes it a tracked
  call as before. Cvar `native_x_renderer_lean_setters` (on). Before, each of the ~24,500 setters a frame in Kameo's
  dense areas went through the tracker's call stack, the renderer's `OnEnter` and D72's empty-call test.
- **Draws published without a fence.** The capture's lock is gone from the D3D calls' path: the D3D device is used by
  one thread at a time, so their commands need none. The game's hooks' commands (BeginView, EndViewGeometry,
  SetGameAspectBox), which may come from another thread, wait in a list of their own under a lock and are published
  before the next D3D call's command (on the same thread, where they were among the game's calls). A draw's command
  is published with a plain store (`CommandQueue::Publish(false)`): a fence there waited for the line of the
  queue's position, which the renderer thread reads after every command, to come back from its core, with every
  store before it. The renderer thread, should it go to sleep just as a draw is published, is woken at the next
  command (`Next` checks after an unfenced publish) or by its wait's 5 ms limit; every other command (Present, clears,
  resolves, queries, tiling) is published with the fence as before, so the last command before the game's thread
  stops is never left waiting. The command processor's gate (`WaitIdle`) is unchanged: it reads the position after
  the game's kick, which the same thread stored later. The next command's slot is prefetched after a publish.
- **The shadow compared once.** A draw sends the shadow runs (D68) and the bool and loop constants from the shadow;
  they changed in about one draw in nine (the runs) and never (bool, loop) in Kameo. Their device memory is kept as
  the last draw saw it (`StateTracker::ShadowSpan`: runs closer than 64 bytes share one span) and compared first in
  64-byte blocks; the runs are sent only when it changed, or when a packet changed one of their registers since
  (`SendValue` marks them stale). The record is the same as before: a run whose memory and image are unchanged sent
  nothing.

**Why:** a probe of the capture (the time stamp counter around each part, Kameo's trolls' area, ~3,350 draws at 160
FPS in ultrawide) found the draws' part (about 0.45 us a draw) spread over a dozen pieces of 40-220 us a frame each,
and the setters, 17,000-23,000 calls a frame, at about 0.05 us each with the probe's own clock reads. The largest pieces
every game shares were the setters' path and the command's lock and publish (~300 us a frame, 89 ns a draw: two
locked instructions and a fenced store, each waiting for lines the renderer thread had read).

**Results:** Kameo, the save's trolls' area, 3440x1440 at 160 FPS (monitor 1), A/B of alternating runs without a
profiler, the game's render thread with the frame rate held: the lean setters 76.9 / 75.6 -> 73.5 / 72.6 / 72.8 % of a
core (~3,340 draws, about -60 ns a draw); the other two on top 75.0 / 73.5 / 76.2 -> 73.8 / 72.3 / 70.5 % (1.40 -> 1.37
us of the thread per draw, -2 %, close to the run-to-run noise). Together about -90 ns a draw, -0.5 ms a frame at the
~5,900 draws of Gustavo's dense spot. The renderer thread unchanged (1.17 us a draw). The probe per frame: the slot and
publish 299 -> 153 us, the shadow runs 157 -> 100 us. The observer at
100 % (2,988 / 2,988 and 3,594 / 3,594 with the lean setters; 3,333 / 3,333 with all three; the observer turns the lean
setters off, so it checks the other two). Same images. Gustavo at 160 FPS with the lean setters alone: 142-153 FPS in
the dense area (5,850 draws) where it was 131-150. Test-Games not run (Gustavo).

**Revisit if:**
- a setter's packets are missed (a call that writes packets without moving the write pointer it is read from);
- a game calls BeginView or the other hooks' functions from another thread and needs them ordered against the draws
  (they now go out with the next D3D call's command);
- the renderer thread sleeps through draws (frames late by up to 5 ms after a quiet stretch of the game's thread).

## D141 — The player's GPU: the SDK's gpu_adapter chooses DiligentCore's adapter (2026-11-11, Gustavo)

**Decision:** `Device::Create` reads the SDK's `gpu_adapter` (`"VVVV:DDDD"`, the GPU's PCI vendor and device IDs; the
SDK's change 86) by name with `rex::cvar::Query`, finds the adapter of those IDs among DiligentCore's
(`EnumerateAdapters`, the same list `SelectPhysicalDevice` indexes) and sets `EngineVkCreateInfo::AdapterId` to it.
`PipelineLibrarySupported` (D132) asks the same GPU instead of "the discrete one when there are several". Not found:
a warning and DiligentCore's own choice (discrete, then integrated), as before; empty, the default: as before.

**Why:** the launcher's GPU row (Gustavo, 2026-11-11: a PC with two GPUs, a laptop's integrated and dedicated ones)
writes one setting for every renderer. DiligentCore ignored the SDK's `vulkan_device` and `d3d12_adapter`, and the
indexes differ between APIs; the PCI IDs do not. Read by name, so a game whose SDK has no `gpu_adapter` builds and
runs as before (an unknown name reads as empty).

**Checked:** GH Metallica on one GPU (10DE:2782): the log names it; 1002:73DF warns and draws on it anyway, to the
title screen without errors. Not tried on a PC with two GPUs.

**Revisit if:** DiligentCore's adapter list stops being the instance's physical devices in order, or a PC has two
identical GPUs (the first of those IDs is taken).

## D142 — The game's signals wait for what came before each, not for everything queued since (2026-11-12, Gustavo)

**Decision:** the command processor's gate (D71) is told which submission each signal came in (the SDK's change 88,
`SetSignalGateTagged`). When the game submits to the ring buffer (writes the write pointer's register, on its render
thread), the tagger returns the commands published so far (`CommandQueue::SubmissionTag`; `kUnknownTag` from a thread
that has never published one); the command processor keeps the tag with the write pointer and, for every signal among
that submission's packets, the gate waits until that many commands have run (`WaitGate`: `min(tag, produced)`), not
until every command published by the time the command processor got there (`WaitIdle`). The read pointer's write-back
gets the tag of the last submission it covers. Occlusion queries still wait for everything (their answer comes from
their command), and so do the swaps with `native_x_renderer_present_with_swaps` (D86: the frame's Present must have
run). Cvar `native_x_renderer_precise_gate` (on, read at startup); the log's D71 line counts the signals that waited
for less and the commands they did not wait for.

**Why:** a GTX 1650 laptop's player (an i5-10300H) saw stutters at 60 FPS in GH Metallica's crowded venues (Tushino Air
Field) with neither the GPU nor any core busy, and 80 FPS without a cap. At Tushino on Gustavo's PC the command
processor waited 2.9-3.2 ms a frame at its signals (The Forum: 0.34), nearly all of the renderer's 3.1-3.3 ms, and the
game's render thread spent 62 % of its samples in the present's wait for a fence (sub_821D1418 -> sub_821C8870). The
command processor is always at the gate behind the renderer: when it passes one signal, the game has queued more, and
the next signal waited for that too. So the previous frame's fence, which the present waits for, waited for part of the
current frame's commands: the game and the renderer took turns instead of overlapping. On a slower CPU the turns add up
past 16.7 ms.

**Why it is safe:** the gate exists so that the game does not reuse memory the renderer still reads (D71). A fence in a
submission comes after the packets of that submission, and those were written before the submission, by calls whose
commands were published before it, with one exception: the call in progress when the library submits from inside it.
Its command is published when it returns, after the tag was taken. Its packets in the submission come before its draw
only where the library started a new segment midway (the draw is then in the next submission), and a resource a call
uses is stamped with a later fence by a later call (D71), so no signal of that submission protects it. Tags only grow
from one submission to the next, and where the command processor cannot tell (packets of an untagged submission, a
thread that never published a command) the gate waits for everything, as before; a later submission's tag is used
where one is missing, never an earlier one. The renderer never reads command buffer memory on its thread (the tracker
reads the packets inside the calls; inline draws are copied), so the read pointer's tag is not needed for it either.

**Results:** GH Metallica, the career's first song with the bot at 3440x1440, the frame rate uncapped to the SDK's
ceiling (240, V-Sync off), A/B alternating (`local_docs/48` in GH Metallica): the command processor's waits at its
signals 0.00 ms a frame with it (0-0.1 waits; 100-160 signals a frame waited for their submission, sparing about 300
commands each) against 1.9-2.6 ms in one run without it (0.03 in the other: the waits depend on where the command
processor falls in the frame). 240 FPS either way on this PC, the same images, the same warnings, no inline draw's
data restored. At 60 FPS: 1.8-2.4 ms of waits a frame, ~150 signals a frame sparing ~200 commands. Not yet measured: a
slower CPU (the player's laptop), Tushino at 240, Test-Games.

**Revisit if:** a game reads a resource back after a fence of the submission in which its last draw was still being
captured (the call in progress at the submission), or the gate's waits become short and frequent enough to cost the
command processor's thread (one condition-variable wake per signal instead of one per run).


## D143 — A filter's sample offsets in texels follow the texture's host size (2026-11-13, Gustavo)

**Decision:** `Profile::texel_offset_constants` lists float constants in which a game gives a filter's sample offsets in
texels of a texture it samples (a stage, the first constant, how many, the texture's fetch constant). At each draw whose
shader of that stage reads all of them and samples that fetch constant: when the texture bound there is a resolve result
larger on the host than its guest size (`Textures::Resolved`; the shadow scale, D92, or the render scale), and every
component is a whole number of its guest texels (at most 8, not all 0; of either axis), the uploaded constants are
divided by the host size over the guest size, the smaller of the two axes' (the register file is unchanged). The first
time, the log gives the first value in guest texels and the divisor; if the components are not texel offsets, a warning
gives them once and they are left as the game wrote them. Cvar `native_x_renderer_texel_offset_constants` (on, read at
startup) for an A/B. GH Warriors of Rock's profile lists the pixel shader's c10-c13 with fetch constant 5.

**Why:** GH WoR's characters' shadows are read by pixel shaders that take nine samples of the 400x400 shadow map
(fetch constant 5), each compared with the pixel's depth, at offsets from c10-c13 = +-0.0025, one texel of the map (seven
shaders in a song's dump: `5C47D288D8AA5C4E` and six more). With the launcher's shadow quality above Original the map
is drawn larger (1600x1600 at Ultra) and the game's offsets put the samples four host texels apart: stepped copies of
each edge, the lattice GH5 showed on skin. GH5 divides the offsets where its renderer builds them (its
`GH5ShadowFilterHook`, a game hook at the function that writes them); GH WoR's code has no such function (no 4/9/16
sample switch; the size and its texel, 400.0 and 0.0025, are constants of the image at 0x8200FEF0, and no function the
matcher found builds the offsets), so the library scales them at the draw, where the texture's host size is known (the
same place as D93's texture sizes).

**Results:** GH WoR, Quickplay+'s first song at 2560x1440 (render scale 2), the shadow scale 4: "the pixel shader's
c10-c13 hold sample offsets in texels of the texture at fetch constant 5 (-0.0025 = -1.00 texels of its 400x400): divided
by 4.0000, its host size 1600x1600"; the map found as GH5's (EDRAM base 1709); no error, the images normal. The lattice
itself not compared on screen (Quickplay+ picks a venue at random, the venues are dark): Gustavo's eye. Nothing changes
for a profile without the list.

**Revisit if:** a game's offsets are in texels of a non-square map scaled differently on each axis and the components
cannot be told apart (the smaller scale keeps the samples within a host texel on both axes, at the cost of a narrower
filter on the other), or GH5 / Band Hero move from their hooks to this list.

## D144 — A reduced copy of the screen is never a shadow map (2026-11-13, Gustavo)

**Decision:** in a game whose profile sets `unscaled_screen_fractions` (D127), a depth surface of the output size
divided by a whole number (640x360, 320x180... at 1280x720) is never marked as a shadow map (D92), whatever the render
scale. Before, D127's test applied only above the render scale 1 (where its targets stay native), so at the scale 1 such
a surface drawn with no color target was taken for a shadow map and drawn at the shadow scale.

**Why:** GH Warriors of Rock draws a 640x360 depth pass with no color target (at the boot already): in a 1280x720 window
(the render scale 1) with the shadow scale at 4, it was a "shadow map" at 2560x1440, its resolve too, though nothing
reads it as one; above the scale 1, D127 already kept it native. It was why GH WoR's launcher had no shadow quality
row.

**Results:** GH WoR at 1280x720 with the shadow scale 4, 40 s from the boot to the main menu: no "shadow map" line
(before: the 640x360 surface at EDRAM base 1488); at 2560x1440 the same as before (D127 keeps it native): the 400x400
map and a 110x207 depth surface at base 1488 (pitch 160) in a song, both at the shadow scale, as before this change.

**Revisit if:** a game draws a real shadow map whose size happens to be its output divided by a whole number.

## D145 — The command processor's gate never spins (2026-11-14, Gustavo)

**Decision:** `CommandQueue::WaitConsumed` takes `spin`: the producer's wait for room in the queue (`Next`) passes
`true` and keeps D135's spin (4096 pauses when at most `kSpinWithin` commands away, then the condition variable); the
command processor's gate (`WaitGate`, `WaitIdle`) passes `false` and sleeps at once. The wake protocol is the one every
wait already used after its spin (`wake_at_`, the renderer thread's notify, the 5 ms slice): nothing new is
synchronized, only the spin before it is gone.

**Why:** GH Metallica (GHMetalRecomp's `local_docs/53-upstream-rexglue-review.md`, `evidence/27_upstream_cp_ab`): in a
song at 160 FPS the command processor's thread took 18.6 % of a core in 9 of 11 runs. Temporary probes found it was
not its WAIT_REG_MEM poll (Synchronize's vblank wait, ~2 %) but this gate: in that regime the command processor runs
right behind the renderer thread and waits at about one signal in three, ~9,000 times a second, and 95 % of those
waits ended inside the spin after ~20 us: 12-18 % of a core spinning. (In the other regime, which 2 of 11 runs fell
in, the game's frame is drawn while the command processor waits for the vblank and the gate never waits: 2.7 %.)

**Results:** measured with the gate's spin budget rotating every 6 s inside the same songs (4096 / 256 / 0 pauses), the
segments' figures with PresentMon's presents cut by their QPC times:
- GH Metallica, 3440x1440 at 160 FPS, 24 segments: the command processor thread 18.7 -> 10.5 -> 7.2 % of a core; the
  time in the gate 279 -> 267 -> 263 ms a second (not longer); interval sd 0.037 -> 0.031 -> 0.024 ms, max 6.74 ->
  6.58 -> 6.45 ms, none over 8 ms; FPS 159.86 and GPU time the same. The wakes did not cost the renderer thread: over
  whole runs 37.8-38.2 % and ~405 switches a second against 37.6-38.7 % and ~440 with 4096 only; the process 1.60-1.62
  against 1.69-1.70 cores.
- GH Metallica on four efficiency cores only (process affinity 0xF0000: a 4-core, 4-thread Skylake-class CPU, the CPU
  the limit, FPS 154-160), 23 segments: the command processor 7.8 -> 4.6 -> 4.5 %, the process 2.58 -> 2.48 -> 2.49
  cores, FPS 158.3 / 158.9 / 158.4, interval p99 8.73 / 8.26 / 8.86 ms, max 17.7 / 13.6 / 14.2 ms: sleeping no worse
  than spinning; a 256-pause spin almost never ended the wait there (18 of 525).
- Kameo at Test-Games' spot (1280x720, its gate is WaitIdle, no D142): the gate waits 0.3-2 times a frame, so the
  command processor 5.3-5.6 -> 5.5 %, the rest the same. Test-Games: Xenos OK; NativeXRenderer observer 100 % (2,987,
  3,008, 1,211 draws), no log error, the image CHECK only because Kameo's 10-21 baselines are no longer reached with
  the current stores (the same before the change).

**Revisit if** (Gustavo: keep this in mind if a problem appears later):
- frames stutter or the game waits longer on its fences on a machine whose cores sleep deeply or are all busy (a laptop
  on battery, a CPU with few threads): each gate wait now costs a thread wake (tens of microseconds there) instead of a
  spin; the gate's ms a frame is in the renderer's 600-frame log line ("the command processor ... ms at its signals");
- a game's command processor runs right behind the renderer thread and passes many more signals a frame than GH
  Metallica's ~50.
To try the old behaviour: pass `true` from `WaitGate` and `WaitIdle`.

## D146 — Pixel shaders specialized to what each draw sets per texture and per state (2026-11-15, Gustavo)

**Decision:** a pixel shader translation's loads of the system constants that a draw decides per texture and per
state, the flags, `textures_resolution_scaled`, `texture_swizzled_signs` and `texture_swizzles`, are made constants in
a variant of the shader per set of values, and the draw binds its pipeline's variant once compiled:
- `spirv::FindUniformWords` lists the 32-bit words of `xe_uniform_system_constants` a module loads through access chains
  with constant indices within those ranges (`ShaderCache::SpecializedRanges`, from `SystemConstants`' offsets); the
  worker records them with each pixel translation (`HostShader::specializable`). `spirv::SpecializeUniformWords` turns
  each such load into an `OpCopyObject` / `OpBitcast` of a new constant, its result id kept; nothing else changes. No
  optimizer runs: the driver folds the constants and drops the paths not taken.
- `DrawPath::ChoosePipeline`, after `FillSystemConstants`: the words' values, masked to the textures the pixel shader
  samples (a draw leaves the other slots' signs, swizzles and scale bits as the last draw set them, which the shader
  never reads), hashed; the pipeline's `Variant` for that hash (`kMaxVariants` 16 per pipeline): its shader from a
  worker (`ShaderCache::GetSpecializedShader`, a third kind of job), then its pipeline (`PipelineCache::CreateVariant`:
  the pipeline's own `PipelineState` with that pixel shader, through the same `Describe`, compiled asynchronously).
  Until it is ready the draw binds the pipeline's own state object: no draw is skipped or waits.
- Only pipelines with the resource signature (D131), not the motion ones (D48): a variant shares its pipeline's
  `Pipeline` (binding sets, float constant buffers, D139's memo); the binding sets come from the signature, so they are
  valid with either state object. A switch between a pipeline and its variant commits the set again (`bound_pso_`)
  rather than trusting it to stay bound.
- Variants count as new pipelines for the pipeline cache's save (D42, D45); they are not recorded in the stored
  pipelines or the shipped list (D129): a variant met for the first time compiles behind its generic pipeline.
- `native_x_renderer_specialize` (true; read at startup, off with the signature off): false is the old behaviour.
  The renderer's 600-frame line: "specialized (D146): N of M draws, P pipelines from S shaders".

**Why:** Gustavo (GH Metallica's pyro raised his RTX 4070 Ti from 50 to 80 %; a weaker GPU would drop frames there).
GHMetalRecomp's `local_docs/54-fire-gpu-specialization.md`: per event, the most expensive draws (the full-size
composite, 0.27 ms every frame; the crowd's cut-outs, 7.4 times the screen in pixels; the fire's sprites, 64 ns per
1000 pixels) are translated shaders that read each texture component's sign mode from the system constants at run
time (2 bits per component: plain, signed, gamma) with 16-17 switches and ~30 branches, and sample every texture
twice (the unsigned and the signed view) to pick one; NativeXRenderer's own full-size pass took a quarter of the time
per pixel with twice the samples. The branches are uniform, yet the driver keeps both paths (spirv-opt alone: 0 %,
as performance.md found).

**Results** (GH Metallica, 3440x1440, SMAA, RTX 4070 Ti):
- In captures, the loads made constants by hand and replaced (RenderDoc, the event's median of 7, RT0 compared byte for
  byte): the composite 0.274 -> 0.146 ms, the crowd 0.454 -> 0.173, a fire sprite 0.0143 -> 0.0051: -47 to -64 %, the
  image identical; the fetch constants fixed too add little (texture sizes vary per texture, many more variants:
  187 pairs of shader and values against 96 in the fire frame).
- Whole frames, every translated pixel shader replaced with its most expensive draw's values: 3.41 -> 2.51 ms (the big
  fire), 2.81 -> 2.32 (dark arena), 2.91 -> 2.30 (light beams), -17 to -26 %; the 57-62 shaders whose draws share one
  set of values: -14 to -23 %, the frame's image identical. The loads made constants without an optimizer: the same
  (2.626 against 2.633 ms with spirv-opt -O): the driver folds them.
- This implementation's modules: 75 of 75 valid (spirv-val); replaced in the fire capture: 3.405 -> 2.608 ms, the
  image identical.
- In the game (main menu at 2560x1440, the same screen): GPU 1.14-1.17 -> 0.88-0.92 ms a frame, every draw on its
  variant once compiled (190 of 190), 43 pipelines from 31 shaders with the masks (66 from 57 without); 0 errors.
  Gustavo played the same pyro song twice, on and off (3440x1440, 160 FPS, no RenderDoc): nothing wrong to see; the
  song's 600-frame windows 2.30 against 2.63 ms a frame (-12.5 %, medians; peaks 3.00 against 3.16); around the fire
  2.10-2.47 against 2.51-2.89 ms (peaks 2.67-3.14 against 2.87-3.83), the GPU 41-53 % against 48-64 % busy. Less than
  the captures' frames because the windows average 3.75 s of song and a variant met for the first time draws generic
  until it compiles (the pyro's pipelines appeared at the fire: 149 -> 229 variants then).

**Revisit if:**
- a game's draws make many variants (the line's pipelines from shaders; the cap is 16 per pipeline), or its first
  minutes show the generic pipelines for long (the variants could go into the stored pipelines and the list);
- AMD or Intel drivers do not fold the constants as NVIDIA's does (measured on NVIDIA only);
- the translator's system constants change layout (the ranges come from `SystemConstants`' offsets; the masks assume
  one byte of signs and 12 bits of swizzle per texture, as `FillSystemConstants` writes them).
To compare: `--native_x_renderer_specialize=false`.

## D147 — Memory a texture or a resolve once held is watched as any other once it is no longer theirs (2026-11-15, Gustavo)

**Decision:** D97 kept a page always watched from the first time texture data or a resolve's destination lay there,
for good. Now each such page records why (`PageWrites::always_for`: texture, resolve):
- **Texture data:** `KeepUnwatched` counts a page no texture request has made valid for D97's written-again window
  (`texture_frame`) as any other page: rewritten request after request, it is left unwatched. A texture asking for it
  again finds it watched again and its watches told, as before (the unwatched page's path).
- **A resolve's destination:** always watched while a watched resolved texture covers it. `ResolvedTextures::
  ReleasePages` (an invalidated texture, a freed one, the tail of a smaller resolve there) hands the pages no other
  watched resolved texture covers to `GuestMemory::ResolveReleased`, which leaves them watched as any page.
Correct for the texture cache: a page is only judged when it is invalid, and it became invalid through a fault or an
invalidation that fired the watches on it; the next request of a texture there watches it again.

**Why:** GH Warriors of Rock's renderer thread at 160 FPS with the scene drawn every frame went over the frame in busy
songs (Gustavo's Quest song, How You Remind Me: 132-158 FPS). A stack profile: 40 % of the renderer thread in
`SharedMemory::RequestRanges`, 12 % on one line, `MakeValid` -> `VirtualProtect`; on the game's render thread 19 % in
exception dispatch, from `SetStreamSource`, which stamps the vertex buffer's fence (`+8`) when it unbinds it. A
temporary probe (the faults' pages in a ring, the re-protections by kind): ~240 faults and ~295 re-protections a
frame, all on ~145 always-watched pages (old resolve targets of the bloom chain, which the game allocates at a new
address per frame, and old texture memory) that the game now used for vertex buffers. D97's other pages: 0.6 calls a
frame. What GH's own Linux player's patch aimed at with an SDK watch count; this needs none.

**Results** (the same song, the same build with the probe, at 80 s, 3440x1440 160 FPS, the scene every frame):
- faults 239 -> 45 a frame, re-protections 295 -> 53 calls (337 -> 62 pages);
- the renderer thread 4.80 -> 4.25 ms a frame, 5.70 -> 4.76 us a draw (-16.5 %); the slowest 600-frame window 146 ->
  156 FPS, windows under 156 FPS 6 -> 0; the command processor's wait at its signals 0.27 -> 0.01 ms;
- guest texture loads 29.0 -> 21.7 a frame (each found its data changed: see below); 0 errors; Test-Games
  (GHWoRRecomp's `runs/2026-11-15_ghwor_d147`): both renderers OK, the observer 13/13.
Left: the 45 faults a frame on 48 always-watched pages that textures keep asking for, and ~22 texture loads a frame,
none skipped as unchanged: probably textures whose guest range takes in the vertex buffers' fences (to study). Under
Wine every fault and protection costs several times more.

**Revisit if** a texture reads stale data after its memory was rewritten (the watches' firing is the assumption), or
a resolved texture survives a CPU write (`ReleasePages` must only see watched, not invalidated, textures).

## D148 — A texture's mips hashed over the bytes its image is made of, not its packed tail's free space (2026-11-15, Gustavo)

**Decision:** a texture found outdated is loaded again only if its guest data's hash changed (D35's per-texture
hashes). For the mips, the hash now covers only what the image is made of (`MipsReadRanges`, worked out once per
texture): the levels above the packed mip tail whole, and in the tail each packed level's own blocks
(`GetPackedMipOffset`, `GetTiledOffset2D`, with the tail's pitch, per array slice), merged into runs and hashed with
XXH3's streaming state. The rest of the tail's 32x32-block tile is never copied into the texture (the load untiles the
whole tile into the scratch buffer, then copies each packed level's rectangle), so its bytes cannot change the image.
Handled: 2D and stacked textures, tiled, a power-of-two block size, a tail at level 1 or below; everything else (1D, 3D,
cube, linear, a base that is itself packed) hashes the whole range as before.

**Why:** after D147 GH Warriors of Rock still loaded ~22 textures a frame in a busy song, none skipped as unchanged.
A temporary probe (each reloaded texture's mips compared with a copy of the last load): every one of them was a
mips-only reload with 2-16 bytes changed in 1-10 runs at the end of the mips, inside the packed tail's tile and outside
every packed level (a 512x512 DXT1's image ends at 0xE340 of its 64 KB of mips, the changes were at 0xF43D-0xF48B; a
256x256's at 0x6340, the changes at 0x7429): objects the game keeps in that free space, whose fences SetStreamSource
stamps each frame. Each reload cost a load dispatch, copies and their barriers on the renderer thread.

**Results** (the same song, How You Remind Me at 3440x1440, 160 FPS, the scene every frame; builds without probes,
24 windows of 600 frames each):
- texture loads 22.4 -> 1.0 a frame in the song (one render-to-texture image whose data really changes), 22.6 -> 0 on
  the results screen;
- the renderer thread 4.92 -> 4.56 us a draw in the song (-7.3 %), 4.99 -> 4.59 on the results screen (-7.9 %); the
  slowest window 156.2 -> 159.2 FPS;
- Test-Games (GHWoRRecomp's `runs/2026-11-15_ghwor_d148`): both renderers OK, the observer 13/13, image differences as
  Xenos'.

**Revisit if** a texture keeps an old image after the game rewrites it (its levels' rectangles must be exactly what
the load copies: `LoadFromMemory`'s per-level boxes), or a format's blocks are not a power of two in bytes and tiled.

## D149 — Copies into the guest memory mirror without a barrier between them where none is needed (2026-11-15, Gustavo)

**Decision:** every copy into the mirror goes through `GuestMemory::CopyToMirror`. DiligentCore adds a barrier after
every write (`TransitionBufferState`: "always add barrier after writes"), so each `UpdateBuffer` into the mirror,
already a copy destination, waited for the copy before it. A copy now has no transition (`RESOURCE_STATE_TRANSITION_
MODE_NONE`) when the mirror is a copy destination already (`IBuffer::GetState`, so only copies since its last read)
and none of its pages was copied since then (`copied_batch_`, a batch beginning with each copy that has a barrier);
otherwise the barrier stays: read -> copy for the first copy after a read, write -> write for a page copied twice.

**Why:** GH Warriors of Rock at 240 FPS with the scene every frame recorded ~600-700 copies a frame, each with a
`vkCmdPipelineBarrier` (NVIDIA's driver under `FlushBarriers` in the renderer thread's profile).

**Results** (the same song at 240 FPS, 3440x1440, alternating the variant every 600 frames in one run and comparing
each window with its two neighbors, 39 pairs): ~95 % of the copies without a barrier; the renderer thread -2.6 % a
draw (median -3.5 %), +2.7 % FPS.

**Revisit if** a draw or a texture load reads the mirror without `PrepareForRead` before it (the state would then
still say copy destination).

## D150 — The guest memory pages a batch of draws needs checked on worker threads too (2026-11-15, Gustavo)

**Decision:** `UploadRanges` works in four steps. (1) Valid bits and watching (D97), as before, on the renderer
thread. (2) The list of pages to check (`checks_`): an unwatched page already checked in the window is skipped (D98),
the copy (D110) is committed for those to compare. (3) The checks, split in chunks of 8 pages between the renderer
thread and `CheckWorkers` when there are 48 or more: an unwatched page is compared with its copy and, if it changed,
copied there (the snapshot the mirror receives); a watched one is hashed. They read guest memory and write only their
own pages' copy. (4) The runs and the copies into the mirror, in order, on the renderer thread, as before.
`UploadUnwatched` no longer copies (step 3 did). Workers: `native_x_renderer_memory_check_threads`, -1 = the
processor's threads / 4 - 1, from 0 (under 8 threads) to 3; 0 none.

**Why:** at 240 FPS the renderer thread was the limit in GH Warriors of Rock's busy songs (4-5.4 ms a frame against
4.17), and a third of it was D98's uploads ahead: the compares (18 %) and the copies of the changed pages (13 %).
A temporary probe: ~2,400 compares a frame on ~1,300 distinct pages, ~1,050 of them a page checked earlier in the
same frame and unchanged (a later window's draws use it again: not skippable, ~5 % of those do change, the game
writing new draws' data there); of the ~860 changed, ~400 with 1-8 bytes changed (fence stamps) and ~435 rewritten.

**Results** (A/B in one run as D149's, 42 pairs): the renderer thread -15.8 % a draw (median -11.3 %), +6.2 % FPS;
0 errors. Kernel time on the threads was the same with and without the workers (it varies from run to run on this PC).

**Tried and not kept** (A/B, no difference): the uploads ahead's look at the queued draws applying only the
registers it reads (median +0.1 %); a staging ring the workers write the changed pages into, copied to the mirror
with `CopyBuffer` instead of `UpdateBuffer`'s own copy (median +0.6 %).

**Revisit if** a weak processor stutters (the workers are woken a few times a frame; 0 turns them off), or a page's
copy is read while a worker writes it (each check owns its page).

## D151 — A draw whose window requested its vertex ranges does not request them again (2026-11-15, Gustavo)

**Decision:** D98's window records, per queued command, whether `AddDrawRanges` added its ranges (its vertex shader
known then); such a draw skips its own vertex fetch requests (`DrawPath::SetRequestedAhead`, for that draw only). Its
index range is still requested (by the SDK's primitive processor).

**Why:** an unwatched page is never valid, so each of those requests went through the SDK's whole path (sorting,
the global lock, the page scan, `UploadRanges`) to find its pages checked in the window already. D98's premise covers
the skip: the game does not reuse a queued draw's data before the command processor's next signal.

**Results** (A/B as D149's, 42 pairs): the renderer thread -2.3 % a draw (median -4.1 %), FPS +0.4 %.

**Revisit if** a draw reads vertices its window did not see (a register override between the window and the draw).

## D152 — A draw whose window requested its index range does not request it again (2026-11-15, Gustavo)

**Decision:** D151's flag also skips the draw's index request: `PrimitiveProcessor::SkipNextIndexRequest()` (SDK change
116) before `Process`, which then does not request its guest index range (the flag taken at its entry, so that an
early return leaves nothing for the next draw). The window requested the same range or a larger one
(`num_indices << size`; `Process` caps the count by `VGT_DMA_SIZE`, never raises it).

**Why:** as D151's vertex requests, each index request went through the SDK's whole path (sorting, the global lock,
the page scan) to find its pages checked in the window already: `RequestRange` under `PrimitiveProcessor::Process`
~3 % of the renderer thread at 240 FPS after GH Warriors of Rock's fence stamps fix.

**Results** (alternating every 600 frames in one run, GH Warriors of Rock at 480 FPS with V-Sync off, 3440x1440, the
venue every frame, 60 pairs): the renderer thread -3.6 % a draw (median -2.4 %), +4.7 % FPS (314.7 -> 329.7 average,
the slowest window 226 -> 254); 0 errors.

**Tried and not kept:** waking D150's workers at the start of `UploadRanges` and having them wait for the job in a
50 us spin (median +0.9 %, mean +3.9 %).

## D153 — The DiligentCore calls through an ordered record queue (2026-11-15, Gustavo)

**Decision:** every DiligentCore context call of the renderer goes through `RecordQueue` (`record_queue.h`): an
operation (a closure with its arguments copied) run at once by default, exactly as a direct call. With
`native_x_renderer_record_delay = N` the operations wait and run, in order, every N commands on the same thread.
Converted: the draw path (targets, pipeline, shader resources, viewport, scissor, stencil, blend, indices, draws,
constants through `MappedBuffer`, the motion draws), `GuestMemory`'s copies and transition, `GuestTextures`' loads (one
operation per load: its dispatches and level copies), `Primitives`' converted indices, the clears, resolves, their
blits and the antialiasing. State that is DiligentCore's when the call is recorded is decided inside the operation
(D131's readable textures, D149's barrier). Data an operation needs later (constants, copies of guest memory) goes into
the queue's arena. **Synchronization points** (`Sync`: the queue run first, then the work at once, and what it queues
runs at once too): Present and the pending frames (D86), the upscaler (its result and its motion draws call back into
the draw path), occlusion query Begin/End (whether one is open is read by the draw path). `Device::context()` runs the
queue before returning the context, for what is not converted (tool modes, startup). Objects are released only at the
frame's end, after Present's synchronization: nothing queued can still use them.

**Why:** the first step to a second thread that records while the renderer's thread prepares the next draws (GH
Warriors of Rock's `local_docs/31`: at 480 FPS the renderer thread's work splits 60.5 % preparing, 39.6 % recording).
The delayed mode shows on one thread, deterministically, an operation that captured something by reference or used an
object after its release.

**Results:** no change by default (Test-Games, both renderers; the song at 480 FPS 315 against 309, within run-to-run
variation). Delayed by 16 and 64 commands: GH Warriors of Rock's song 0 errors, its image right; Test-Games OK
(observer 115/115 and 446/446). The other games not tried yet with the delay.

**Revisit if** a call bypasses the queue between queued ones (a context kept from before, not taken at each use), or
an object is released mid-frame (it must then be released behind the operations that use it).

## D154 — A record thread: the DiligentCore calls recorded while the renderer's thread prepares the next commands (2026-11-15, Gustavo)

**Decision:** `native_x_renderer_record_thread` (off by default for now): D153's queue hands its operations, in
batches (every 8 commands or 96 operations), to a thread of their own ("NativeXRenderer record"), which runs them in
order and gives the batches back for reuse (their arenas with them); at most 6 batches ahead of it, else the renderer's
thread waits for room. `Flush`, `Direct` and `Sync` hand over the batch and wait until the thread is idle; then the
calling thread uses the context: one thread at a time ever does. An operation that queues another on the record thread
runs it at once. The SRB variables the path without binding sets (D111 off) writes per draw are operations too, so that
a commit still queued sees its own draw's objects; `GuestMemory`'s spared barrier count (D149), counted inside the
copies' operations, is atomic. Per 600 frames the log gives the batches per frame and the waits.

**Why:** at 480 FPS the renderer thread was the limit (busy 91 % of every frame) and its work split 60.5 % preparing,
39.6 % recording (GH Warriors of Rock's `local_docs/31`, phase 1).

**Results** (GH Warriors of Rock, Gustavo's Quest song, 3440x1440, the venue every frame; the same build, the setting
off / on): at 480 FPS with V-Sync off 319 -> 370 FPS on average, the slowest 600-frame window 241 -> 277, the renderer
thread 2.86 -> 2.12 ms a frame, the GPU 73 % -> 88 % busy (it is close to being the limit); at 240 FPS 238.8 -> 239.6
on average, the slowest window 225.7 -> 233.6, all 48 windows at 230 or more. 0 errors; Test-Games OK with it on.
The renderer's thread waited for room ~6 times a frame at 480 (the record thread behind at moments) and for the thread
at its synchronization points about once a frame (Present: the queue drains once a frame).

**Revisit if** the default should change (Gustavo's play test, the other games, a processor with fewer cores: one more
busy thread); Present as an operation instead of a Sync; the batch size and the batches in flight; a stutter or a
glitch with it on (turn it off to compare).

## D155 — The record thread's batches larger, and Present an operation of it (2026-11-16, Gustavo)

**Decision:** two refinements of D154.
1. A batch every 32 commands or 384 operations (8 and 96 before): ~25 batches a frame instead of ~100.
2. With the record thread, the frame's Present is an operation when nothing needs the renderer's thread at it (no
   frame generation, not the guest's swaps of D86, no frame waiting, the window not resized or minimized; else D153's
   synchronization point as before): the renderer's thread does the frame's state, the reduced targets and the front
   buffer's look-up, then queues the composition, the overlay and the swap chain's Present, and goes on. The wait for
   the GPU kMaxFramesInFlight frames back stays on the renderer's thread (`Device::WaitForExpectedFrames`, counting the
   Presents it has prepared); the record thread presents without waiting (`Present(false)`). The renderer's thread
   counts frames with `Device::frames_expected()` (Presents prepared) for the texture cache's submissions and the
   binding sets' and pipelines' last use, so that the cache never frees a texture a queued operation still uses; the
   presented count is atomic. The GPU timer and FinishPresent's pacing fields are guarded by mutexes (the log copies
   them). `RecordQueue::SetDelay` no longer runs the queue unless the delay changes (it drained it at every frame's
   end).

**Why:** at 480 FPS the renderer's thread waited for room in the queue ~5 times a frame, and at every Present for the
record thread to drain it, then presented itself.

**Results** (GH Warriors of Rock's Quest song, alternating every 600 frames in one run): the batches: -2.3 % CPU a draw
on the renderer's thread, +1.6 % FPS at 480 with the venue every frame (the GPU ~94 % busy then), the waits for room
gone. Present an operation, with the GPU wait on the record thread first: -18.8 % CPU a draw on the renderer's thread
but -7.5 % FPS at a 1000 FPS cap (the record thread, waiting for the GPU, stopped recording); with the wait moved to
the renderer's thread: -16.1 % CPU a draw (median -15.1 %), FPS +0.0 % (the GPU ~91 % busy), the slowest window 420 ->
446. At 240 FPS with the venue every frame: 239.6 on average, the slowest window 233.6 -> 235.8; the renderer's thread
waits for the record thread at no synchronization point. Test-Games OK by default and with the thread.

**Tried and not kept:** the record thread waiting 50 us in a spin for the next batch before it sleeps, and the
renderer's thread likewise at a synchronization point (no difference, at the cost of a core spinning).

**Revisit if** a frame shows late or out of pace with the thread on (Present now comes after the frame's operations on
the record thread), or the overlay misbehaves (it is drawn on the record thread).

## D156 — DLSS's model: Transformer, NVIDIA's default, or CNN, through NGX's render preset hint (2026-11-10, Panchovix)

**Decision:**
- **DiligentCore patch 0013:** `SuperResolutionDesc::DLSSRenderPreset` (`Uint8`, 0 by default), which DLSS gives NGX as
  its render preset hint for every quality mode (`DLSS.Hint.Render.Preset.DLAA`, `.Quality`, `.Balanced`,
  `.Performance`, `.UltraPerformance`, `.UltraQuality`, through `NVSDK_NGX_Parameter_SetUI`) before each
  `CreateFeature`. All six, every time, 0 included: the parameter object is the provider's capability object, shared by
  every feature it creates, so a preset would otherwise outlive the feature it was given for.
- **`native_x_renderer_dlss_model`** (a string, read at startup; `dlaa` and the `dlss_*` modes, not `fsr_*`):
  - empty or `transformer`: preset 0, NVIDIA's own default for each mode. With DLSS 310 (310.5.3, the runtime the
    game shipped when this was decided, D46; NVIDIA's 310.9.16 since D157) those are Transformer models: K for DLAA,
    Quality and Balanced, M for Performance, L for Ultra Performance (D49, D122). It is what NGX picked without a hint,
    so nothing changes by default;
  - `cnn`: preset F (6), a CNN preset (deprecated in NVIDIA's headers). E (5), the CNN models' default for Quality,
    Balanced and Performance before DLSS 310, is not in every 310 runtime: 310.5.3 answers "App hint Preset E is not
    available, using title default Preset K", while 310.9.16 takes it (see Evidence; corrected 2026-11-12, this said
    that 310 had dropped E). F is the one asked for: 310.9.1 and 310.9.16 took it, and 310.5.3's header keeps it. E
    stays a test, by its letter (`e`);
  - one letter A to Z: that preset (A = 1, as `NVSDK_NGX_DLSS_Hint_Render_Preset`), for tests;
  - anything else: a warning, and the default.
  The DLSS line of the log names it: "DLAA: 3440x1440 to 3440x1440, color ..., depth ...; model Transformer (render
  preset 0: NVIDIA's default for the mode)", "...; model CNN (render preset F)", "...; render preset K".
- **DiligentCore patch 0014 and `native_x_renderer_dlss_log`** (false, read at startup): NGX's own log at its verbose
  level, in the game's log as "DiligentCore: NGX: ...". `SuperResolutionFactoryCreateInfo::DLSSVerboseLog` makes the
  minimum level of patch 0004's logging callback verbose and turns NGX's other sinks off, so no log file is written
  (0004's reason for leaving the level off). Without it nothing changes: the callback fires only when NVIDIA's registry
  settings turn NGX logging on, as before.
- **The launchers** (RecompLauncher 3.24.0, `game::kHasDlssModel`): a DLSS model row right after the upscaling quality
  row, shown when the upscaler is NVIDIA DLSS: Transformer (recommended) or CNN, written as
  `native_x_renderer_dlss_model = "transformer"` or `"cnn"`.

**Why:**
- **Transformer is 0, not K.** NVIDIA's per-mode defaults are what the modes were measured with (D49, D122): M and L
  are made for Performance's and Ultra Performance's ratios, and K forced on them would change those modes' image and
  cost. 0 also follows NVIDIA's own changes to the defaults (the header: "may or may not change after OTA").
- **CNN for the GPUs the Transformer models cost most on.** DLSS itself costs 1.2 ms (K, DLAA) and 1.55 ms (M,
  Performance) at 3440x1440 on an RTX 4070 Ti (D122). NVIDIA gives the Transformer models about four times the CNN
  models' compute, which shows most on the older RTX GPUs; a player there may prefer the lighter model.
- **D122 left the hint out because it changed nothing there,** and that was the NVIDIA App's global DLSS override: NGX
  loaded the driver's DLSS 310.9.16 and its own presets ("Using DRS Overridden Preset"), whatever the application
  asked. The override wins over any hint. Without it, the hint is what NGX reads, and the runtime has the strings for
  each case: "Using App hint Preset %s", "App hint Preset %s is not available, using title default Preset %s",
  "Using DRS Overridden Preset %s". `native_x_renderer_dlss_log` puts those lines in the game's log, so a run shows
  which preset NGX used and why, without NVIDIA's registry settings.

**Evidence:**
- The patches apply in order on the pinned DiligentCore, 0001 to 0014, with `git apply` as the configure applies them.
- The 310.5.3 headers (DiligentGraphics/DLSS-Headers `84e8ffc`): the six hint parameters, the preset values (K = 11 the
  default for DLAA, Quality and Balanced, L = 12 Ultra Performance, M = 13 Performance), and A to E listed as "removed,
  use preset J or K", F as deprecated.
- Runs in GH Warriors of Rock, in a song, on an RTX A2000 (driver 621.14, the NVIDIA App's override off), with
  `native_x_renderer_dlss_log` (Panchovix, 2026-11-10):
  - 310.5.3 (the runtime shipped then, DLSS-Headers'; 310.9.16 since D157), DLAA, the hint E: "(DLAA) App hint
    Preset E is not available, using title default Preset K", and the same for every mode (K, M for Perf, L for
    UltraPerf);
  - 310.9.1 (put beside the game by hand), DLSS Performance, the hint F: "(DLAA) Using App hint Preset F", and the same
    for Quality, Balanced, Perf, UltraPerf and UltraQuality;
  - 310.9.1, DLSS Quality, the hint 0: "App hint Preset Unspecified or Overridden, using title default Preset K" (M for
    Perf): the Transformer defaults.
  - 310.9.16 (since D157), DLAA, the hint E (`--native_x_renderer_dlss_model=e`, Panchovix, 2026-11-12, `ghwor_048`):
    "(DLAA) Using App hint Preset E", and the same for Quality, Balanced, Perf, UltraPerf and UltraQuality.
  F with 310.5.3 itself was not run; the header keeps it (deprecated), and the later 310.9.1 still takes it.
- The 310.9.1 and 310.9.16 headers (NVIDIA/DLSS, `include/nvsdk_ngx_defs.h`): A to D "removed, use preset J or K", E
  (5) and F (6) both "Deprecated". 310.5.3's had listed E as removed too: until 2026-11-12 this decision took that,
  and 310.5.3's run, for all of DLSS 310.

**Limits:**
- A hint only. The NVIDIA App's override, or a driver profile, wins over it, and NGX takes the mode's default for a
  preset its runtime does not have (the log says "is not available, using title default"). E and F are deprecated in
  the 310.9 headers: a later DLSS may drop them, as 310.5.3 had dropped E.
- Read at startup: a change takes a restart (the launcher writes it before Play).
- GH Warriors of Rock, the first game with the row, offers no DLSS in its launcher yet: its stage and its band are
  drawn in alternate frames, and in the runs above its upscaling modes found no camera motion (D118's vote: 0 of 216
  views in Quality) and left trails behind the band (see its docs/native-x-renderer-ghwor.md).

**Revisit if:** NVIDIA's DLSS drops F (then the row goes, or offers what the runtime keeps), E looks better than F
in a mode (E was the CNN default for Quality, Balanced and Performance), or NVIDIA's per-mode defaults change to a
model a mode should not get.

## D157 — The DLSS runtime NVIDIA's 310.9.16, from NVIDIA's own repository, pinned by its hash (2026-11-10, Panchovix)

**Decision:**
- **`nvngx_dlss.dll` is NVIDIA's DLSS 310.9.16,** downloaded when configuring from NVIDIA's DLSS SDK repository
  (`https://raw.githubusercontent.com/NVIDIA/DLSS/v310.9.16/lib/Windows_x86_64/rel/nvngx_dlss.dll`) into
  `${CMAKE_BINARY_DIR}/_deps/dlss-runtime-310.9.16/` (the version in the folder's name, so a new tag does not reuse a
  build's cached copy) and checked by its SHA-256 (`D00B5B0AB29C3CA101B70C3A5ECB3A01B7EF33766A3383A28A18623083E6123E`,
  58,956,912 bytes), as AMD's FidelityFX library is (D116): `file(DOWNLOAD ... STATUS)` into a `.part` file, then
  `file(SHA256)` on it, renamed only when the download succeeded and the hash matches, so an interrupted or altered
  download never takes the final name. Not `file(DOWNLOAD)`'s `EXPECTED_HASH`: with it a failed download or a wrong hash
  is a CMake error even with `STATUS` given, and the configure ends incomplete instead of falling back (below);
  FidelityFX's download (D116) had the same shape and takes the same check now. Only when DiligentCore builds DLSS
  (`DILIGENT_DLSS_SUPPORTED`); not committed.
- **`native_x_renderer_copy_runtime` copies it next to the game** in place of DLSS-Headers' 310.5.3. DLSS-Headers'
  `copy_dlss_dlls` runs only when the download failed or its hash differs (a CMake warning says so: "NVIDIA DLSS
  310.9.16 could not be downloaded, or is not the pinned file (..., SHA-256 ...): DLSS-Headers' runtime (310.5.3)
  instead"), so the two never copy to the same file in one build.
- **The NGX headers and the static NGX library stay DLSS-Headers'** (310.5.3, NGX API 0x15), which DiligentCore's
  SuperResolution module builds against: the runtime is a separate module NGX loads from the application's folder, and
  it states what it needs from the API ("Snippet requires at least : 0x13").
- **No license file is shipped beside it:** the NVIDIA RTX SDKs License of NVIDIA/DLSS v310.9.16 (`LICENSE.txt`, the
  license of DLSS-Headers' NVIDIA part too) asks for no notice file next to the binary. `THIRD_PARTY_NOTICES.md`,
  `docs/credits.md` and the README name the runtime's source and version.

**Why:**
- **The newest runtime NVIDIA publishes for applications, and the CNN model.** DLSS-Headers bundles 310.5.3, which has
  no preset E (310.9.16 takes it, D156) and on which the CNN choice of the DLSS model setting (D156, preset F) was never
  run; 310.9.1 and 310.9.16 were, and take F. 310.9.16 keeps NVIDIA's Transformer defaults, and it is the runtime the
  NVIDIA App's override loaded in D122's runs. The player who ran the tests prefers the newest runtime.
- **From NVIDIA's repository, pinned.** NVIDIA publishes the DLSS SDK, with this runtime, at github.com/NVIDIA/DLSS,
  one tag per release; the tag and the hash make the build reproducible and refuse anything else under that URL. The
  DLL is Authenticode-signed by NVIDIA Corporation, and NGX loads it through its secure loader.
- **Headers and library left alone.** Moving them to 310.9.16 would need another source for DiligentCore's DLSS-Headers
  dependency (its CMake fetches that repository) for no gain here: NGX's API 0x15 is above what the runtime asks for,
  and the render preset hint (D156) is a parameter by name, the same in both.

**Evidence:**
- The file: NVIDIA/DLSS tag `v310.9.16`, `lib/Windows_x86_64/rel/nvngx_dlss.dll`, 58,956,912 bytes, SHA-256 as above,
  file version 310.9.16.0, Authenticode valid, signer "CN=NVIDIA Corporation, O=NVIDIA Corporation, L=Santa Clara,
  S=California, C=US". DLSS-Headers' `bin/x64/rel/nvngx_dlss.dll`, for comparison: 54,779,504 bytes, SHA-256
  `8707E53B...`, 310.5.3.
- GH Warriors of Rock, in a song, on an RTX A2000 (driver 621.14, the NVIDIA App's override off), with
  `native_x_renderer_dlss_log` (Panchovix, 2026-11-10; the game's logs `ghwor_005` to `ghwor_013`). Every run: "NGX
  CORE API version : 0x15, Snippet requires at least : 0x13".
  - `ghwor_005`, 310.5.3 ("Version = 310.5.3"), DLAA, the hint E: "App hint Preset E is not available, using title
    default Preset K", L and M for Ultra Performance and Performance;
  - `ghwor_006`, 310.9.1 put beside the game by hand, DLSS Performance, the hint F: "Using App hint Preset F" for the
    six modes; `ghwor_007`, 310.9.1, DLSS Quality, the hint 0: "App hint Preset Unspecified or Overridden, using title
    default Preset K" (L, M);
  - `ghwor_009`, 310.9.16 beside the game by hand ("Version = 310.9.16"), DLSS Quality, the hint F: "Using App hint
    Preset F" for the six modes;
  - `ghwor_012`, `ghwor_013`, 310.5.3, DLSS Quality and Performance, the hint 0: the title defaults K, L, M, as
    `ghwor_007`'s with 310.9.1.

**Limits:**
- The first configure needs the network (raw.githubusercontent.com); without it the build warns and ships 310.5.3,
  which works, without preset E and with F not run. Checked with the build's CMake (3.31) on a scratch project of the
  same shape: an unreachable host ("7;Could not connect to server") and a file of another hash each gave the warning
  and "Configuring done"; the pinned hash, the rename. With `EXPECTED_HASH` both had ended in "Configuring incomplete,
  errors occurred!". The next configure tries again (no file under the final name).
- 310.9.16 with the hint 0 was not run in GH Warriors of Rock: its defaults are taken to be 310.9.1's (K, L, M), the
  same as 310.5.3's.
- The NVIDIA App's DLSS override, when on, still loads the driver's runtime instead of this one (D122).
- NGX headers 310.5.3 with runtime 310.9.16: a feature only the newer headers name (none used here) is out of reach.

**Revisit if:** NVIDIA tags a newer DLSS runtime (change the URL's tag and the hash together, and run the modes and the
CNN hint again), DLSS-Headers moves to the same runtime (then `copy_dlss_dlls` alone again), or a runtime asks for an
NGX API above 0x15.

## D158 — ResetTemporalHistory: the game resets DLSS's and FSR 3.1's history at its camera cuts (2026-11-10, Panchovix)

**Decision:**
- **`native_x_renderer::ResetTemporalHistory()`** (`native_x_renderer.h`, interface 0.8): the next application of
  DLSS or FSR 3.1 starts its history again, as after a frame without the view: the motion vectors are zero (the
  reprojection the identity, no object motion), DLSS gets `ResetHistory` (NGX's `InReset`), FSR 3.1 its dispatch's
  `reset`, and frame generation's inputs (D123) carry the reset. It is the path the upscaler already took when the view
  was missing the frame before (`Upscaler::Apply`); nothing new on the GPU.
- **Safe from any thread; useful only on the game's D3D thread, as the cut frame starts.** It sets an atomic flag
  (only with DLSS or FSR 3.1 on). The next command the game's D3D thread captures (D71) takes the flag
  (`Command::reset_history`) in `Capture::Start`, after the game's hook commands that wait since D140 are published, so
  it rides on the D3D call's own command. The renderer's thread, which runs the commands in order, holds it for the next
  `Apply` (`Upscaler::RequestHistoryReset`), which takes it for that application only. So the request travels with the
  game's frames: a flag read by the renderer's thread itself would hit whatever frame that thread was running, up to
  4096 commands (a frame or more) behind the game's D3D thread. The command that takes it decides which frame resets.
  Asked for while the game's D3D thread still draws the frame before the cut (F - 1), the reset is F - 1's: F - 1's own
  image, the last shot, becomes the history, and the cut frame F, with nothing asked for and the view there the frame
  before, reprojects it and ghosts exactly as with no reset. An early reset is useless, not cheap. It must be asked for
  on the D3D thread after F - 1's present (or at least its upscale) and before F's draws. A game whose cut is decided on
  a thread that runs ahead of its D3D thread carries the cut with its frame and asks as the D3D thread takes that frame:
  GH Warriors of Rock's scripts run a frame ahead of its render thread, and its `src/camera_cuts.cpp` marks the frame at
  the cut, carries the mark through the hand-off (`0x8255A0FC`) and asks at the render thread's take (`0x8255343C`),
  resetting the cut frame and the next. A late reset costs that frame's quality only (DLSS's first image), so when the
  frame the new shot first shows in is not known, reset that one and the next.
- **The per-600-frame line counts the resets:** "DLSS Quality applied 600 times in 600 frames, its history started
  again N times (M asked for by the game, D158); ...". N is every reset (a view missing the frame before included), M
  the game's.
- **For the games:** `docs/integrating-a-game.md`, the DLAA/DLSS checklist: call it for the frame where the game cuts
  to another shot, on its D3D thread as that frame starts.

**Why:**
- **Ghosting at the cuts.** DLSS and FSR 3.1 keep the last frames' image and fetch it where the motion vectors say a
  pixel came from. Across a cut the camera's reprojection (the view matrices, or D118's vote) joins two unrelated
  shots, and the last shot shows through the new one until the history has turned over. NativeXRenderer cannot tell a
  cut from a fast camera move: the game knows its cuts.
- **GH Metallica hid DLSS for it.** Its 0.3.0 left DLAA and the DLSS modes out of its launcher (`kHasDlaa = false`,
  2026-11-04, GHMetalRecomp `ade5f80`, `launcher/game.h`): "the stage ghosts at the camera's cuts (no reset there
  yet)"; frame generation too, for that and its note highway.
- **GH Warriors of Rock now runs DLSS on every frame** (its split render off with DLSS, its profile's upscale point at
  the scene's copy, D119): during a song no frame misses the view, so nothing resets the history at the cuts.

**Evidence:**
- `Upscaler::Apply`'s reset before this: `last_applied_frame_ + 1 != frame_`, or no reprojection at all. DiligentCore's
  Vulkan DLSS provider passes `ResetHistory` as `EvalParams.InReset` (`DLSSProviderVk.cpp`); FSR 3.1's dispatch takes
  `reset` (`fsr.cpp`).
- GH Warriors of Rock, `ghwor_012` (DLSS Quality, 3840x2160, RTX A2000, Panchovix, 2026-11-10): DLSS applied in 600 of
  600 frames in each line of the song; NGX's verbose log (D156) shows "NeedHistoryReset 1" four times, all between
  18:01:10 and 18:01:27 (the view starting, frames without it), and none over the rest of the song (DLSS applied up to
  18:02:18), through which the game's camera kept cutting.
- GH Warriors of Rock calling it at each camera cut (its `src/camera_cuts.cpp`; `ghwor_028`, DLSS Performance with
  its split on, D159): the history started again 10 to 12 times in each 600 frames of the song, every one asked for by
  the game, two a cut.

**Limits:**
- The game must know its cuts and call it. In GH Warriors of Rock the cut script (`0xA5BB57BB`; its `src/framerate.cpp`
  and `docs/fixes-from-gh5.md`, "Camera cuts") is the candidate; a game whose cuts are inside engine code needs that
  code found and hooked.
- A reset discards everything accumulated: the frame after it is DLSS's or FSR's first, with less antialiasing (and,
  in the upscaling modes, less detail) for a few frames. Called where there is no cut it costs that; called every frame
  there is no temporal antialiasing at all.
- The timing is the game's: NativeXRenderer cannot move a request to the right frame. A call from the thread that
  cuts, when that thread runs ahead of the D3D thread, lands on a frame before the cut and leaves the ghosting
  unchanged. A call on the D3D thread after the cut frame's upscale point resets the frame after it, which still shows
  one ghosted frame.

**Revisit if:** a game still ghosts at the cuts with M following them (the reset lands on the wrong frame, early or
late), or a heuristic (a jump
of the voted camera beyond any move the game makes) can find the cuts without the game's help.

## D159 — A view over two frames: DLSS and FSR 3.1 once a pair, for a game that splits its scene (2026-11-10, Panchovix)

**Decision:** two `Profile` fields (interface 0.9), both 0 by default, for a game whose views are found from the draws
(D119):
- **`upscale_resolve_outer_caller`:** the upscale point also needs this return address one level up (D65's outer
  caller, now captured for a Resolve when any of the three outer callers is set: `Command::outer_caller`). For a game
  that copies its scene through one function from several places: only the copy from there ends the view.
- **`view_pause_outer_caller`:** for a game that draws its main 3D view over two frames, the outer caller of the first
  frame's copy of its part of the scene (of the output's size, through `upscale_resolve_caller`). Set, with the views
  found from the draws, it turns on the pair cadence (`g_pair_views` in `renderer.cpp`):
  - **The pause.** At that copy, after it and its clears, the view pauses (`PauseView`): no upscaler and no vote taken,
    the reduced targets brought to the render scale as at a view's end (D49), and no view again in that frame, whose
    rest (the HUD over the last pair's image) is drawn at the render scale without jitter. The pause's copy is never
    the upscale point. At most two frames in a row pause (the game's frame counter set back gives two first frames in
    a row, one longer view); a third ends the pair at its Present as a frame whose view did not reach the upscale point,
    so that D48's frame and the vote, which grow until the application, stay bounded.
  - **The reduced targets are brought to the render scale in the order they were last written**, each with the depth
    resolve its words came from (`PromoteReduced`, D113's `words_from`): the render scale's targets keep the reduced
    ones' order of writes. GH Warriors of Rock's second frame restores its depth through a k_8_8_8_8 alias and then
    draws the band into the depth; its screen effects draw with that depth bound after the upscale point (the F9 trace
    of `ghwor_009`: 3 to 22 draws in each of its 18 second frames, the effects' passes, a triangle list into the scene
    and the composite's), where an alias promoted after the depth was taken for a newer write of it, and its scaled
    words for the depth.
  - **The next frame** (from the pause's Present to the next one, `g_pair_continues`) starts with the reduced targets
    when the paused ones were, with the same jitter and the same decision to jitter: Present after a pause neither moves
    the jitter on (`Upscaler::NextFrame`) nor takes that decision again. The view starts again at its first perspective
    draw of the output's size with a depth target bound, writing depth or only testing it (`DrawPath::SetSceneStart`'s
    `testing_depth`: GH Warriors of Rock draws lights and sprites before the band that only test it, which D119's
    depth-writing rule left unjittered), after what the game draws before it (its restore, which binds no depth). A
    second frame that draws no such draw (a shot without the band) takes the view up at its upscale point: the copy's
    source and the paused view's depth target, into which the depth its restore wrote into the alias (D113) is carried
    first, since no draw has carried it. The upscaler runs once, at the upscale point. The upscaler's frame advancing
    once a pair, its history goes from one pair's application to the next with no change in `Upscaler::Apply`
    (`last_applied_frame_ + 1 == frame_`); FSR 3.1 measures its frame time between dispatches (33 ms). A reset the game
    asks for (D158) is held, as before, to the next application: the pair's.
  - **The targets' scale is the frame start's only** (`TargetFor`, `ExecuteQuery`: no term for the view in progress):
    a pair is reduced or not as a whole. With the view's term, a frame that started at the render scale had its view's
    first draw in the render scale's target and the next ones in reduced targets nobody had cleared in that frame
    (D121's first view after a frame without one: the targets are chosen before `TakeSceneStarted` tells that the view
    started), and a pair's second frame would have drawn the band into reduced targets without the stage it had just
    restored at the render scale. Now such a pair stays at the render scale and is left as drawn (D121), and the next
    one is reduced.
  - **D48 and the vote go from pair to pair.** A paused frame keeps its draws for the matching
    (`DrawPath::EndFrame(view_continues)` skips `ObjectMotion::EndFrame`): the next frame's are added to them, and both
    become the last frame's together, so each kind of frame is matched with its own kind two frames back, and the
    registers the view shares are found over the pair. The camera vote was only ever begun again at the upscaler
    (`TakeCameraVote`): both frames' offers reach the pair's application. The paused frame's motion draws (D48) are
    dropped at its end: they use its converted indices, which `Primitives::EndFrame` resets.
  - **Copies from the reduced targets into textures of the output's size** go into a reduced variant of the resolved
    texture (`ResolvedTextures`' key gains `reduced`; at the reduced scale), 1:1: the second frame restores the scene
    from them at the scale it was drawn, and a depth copy's words (D64) are written (a scaled copy writes none, and the
    restore's depth comes through them, D113); into a reduced variant always, so that its first restore finds them,
    and so into any texture of the output's size for a pair (a texture at the render scale created again after it went
    unused while the pairs were reduced has not been fetched yet either, and its restore would take the depth from
    nothing). The render scale's copies of the same address later in the pair (the upscaled scene, the composite) are
    a texture of their own; fetches take the newest (`FindNewest`). The shaders revert the render scale for a reduced
    variant as for any resolved texture (D37): a blur's taps span what they span at the render scale, over fewer
    texels.
  - **A frame the game draws whole** (no pause: its split off) is one view, as without the field.
- **The log:** at startup "DLSS Quality: the main 3D view may span two frames (D159): the copy of the output's size
  returning to 0x8255ad1c from 0x8255a994 pauses it, without DLSS, ..."; every 600 frames "the view over two frames
  (D159): paused N times at the first frame's copy, DLSS Quality applied M times in the second frame of a pair (T of
  them taken up at its copy, the second frame having drawn nothing of the view) and K times within one frame (a frame
  the game drew whole)"; a reduced variant's creation "new resolve target: ... (reduced: from the reduced targets of a
  view over two frames, D159)"; every 600 frames too "the second frames' views (D159) started at a draw that wrote
  depth A times and at one that only tested it B times; C 3D draws into the scene before them, without jitter", and
  the first three of those draws (with a perspective matrix) once each, with their primitive, vertex count and depth
  state. With frame generation on, the first pause warns once that nothing is generated.

**Why:** GH Warriors of Rock draws its main 3D view over two frames (its split render, as GH5's, D113; its
`src/split_render.cpp`): the stage and the crowd in one frame, copied (`< 0x8255A994`) and shown nowhere (that frame
shows the last pair's composite under a new HUD); the band in the next, which restores them from the copies, draws the
band and copies the whole scene before its screen effects (`< 0x8264C1B8`). With D119's view ending at the first copy
of the output's size through the helper, DLSS ran on both copies in turn: its history alternated the stage alone and
the whole scene (the band ghosted), and D48 matched no draws, each frame drawing the other half of the scene. The game's
options then turned the split off for DLSS; the 3D, drawn whole in every frame, ran clean but looked less smooth to
Panchovix than with the split, the cause not found. He asked for DLSS with the split on, as long as it does not look
choppy.

**Evidence:**
- The F9 traces of a song with the split on (GH Warriors of Rock, `ghwor_009`, `dlss_quality`, 36 frames): the two
  kinds strictly alternate. The first: a clear, the stage and the crowd into the 1280x720 scene target, the depth copied
  (`0x8255AD64 < 0x826493C8`), the scene copied (`0x8255AD1C < 0x8255A994`), the last composite redrawn, the HUD,
  Present. The second: a clear, the restore (a draw into a k_8_8_8_8 alias of the depth's EDRAM and into the color,
  from those copies, D113), the band, the scene copied (`< 0x8264C1B8`), the screen effects, the composite copied
  (`< 0x82641558`) and captured (`0x82554870 < 0x8255A748`), the HUD, Present. The trace prints the outer callers as the
  renderer reads them (`OuterReturnAddress`): the first frame's copy is a call from `0x8255A990` that reaches the
  Resolve through the helper by a tail call.
- The camera: a probe of the render thread's main view in a song (`ghwor_017`, its view-projection as the game builds
  it, 900 frames): changed in 449 first frames (the same in 3), the same in all 447 second frames. One camera per pair:
  the stage and the band of one image are drawn with it, and one reprojection describes both.
- With the split off (`ghwor_012`, `ghwor_013`, DLSS Quality and Performance at 3840x2160): the whole scene's copy at
  `< 0x8264C1B8` once a frame, DLSS applied in 585 to 600 frames of each 600, D118's vote in all of those views but 2,
  214 to 346 draws matched per application: the same upscale point serves both cadences.
- The code before this: the upscale point took any copy of the output's size through its caller while the view was
  on; Present moved the jitter and the upscaler's frame on and swapped D48's frames every frame; `TargetFor` added the
  view's term to the frame start's choice (D121); a copy from a reduced target was scaled into a texture at the render
  scale, without words.
- GH Warriors of Rock's title screen and main menu (`ghwor_024` to `ghwor_026`, DLSS Quality, the RTX A2000): the
  first frame pauses 300 times in 600 and DLSS runs in none, as with the split off before (`ghwor_010`, `ghwor_012`,
  `ghwor_021`: applied 0 times in their first 1200 frames): their first frame draws no depth-writing perspective draw,
  so there is no view (the F9 trace of `ghwor_025`: its second frame draws only the restore between its clear and the
  copy at `< 0x8264C1B8`). That trace is what showed that a second frame need not draw anything of the view.
- In a song with the split on (`ghwor_027` (DLSS Quality) and `ghwor_028` (DLSS Performance), CNN (preset F), 3840x2160,
  the RTX A2000, Panchovix, 2026-11-10): once under way, in every 600 frames 300 pauses and 300 applications in the
  second frame of a pair, none taken up at the copy and none within one frame; the vote in 300 of 300 views (125 to 200
  votes for the winner); D48 matched 265 to 355 draws per application; the history started again 10 to 12 times in 600
  frames, all at the game's request (D158). Panchovix: the motion as smooth as with SMAA and the split, which the split
  off was not, no ghosting on the band, 60 FPS held in both modes. In one shot a building's lit windows far away
  flickered, with the split off too: the game's bloom, drawn after the upscale point without the jitter (D161). In those
  songs every second frame's view started at a draw.
- Later runs in the same song (Panchovix, 2026-11-10 and 2026-11-11, the RTX A2000): DLAA, FSR 3.1 Quality and DLSS
  Quality with the Transformer presets, 300 applications in the second frame of a pair in each 600 frames once under
  way; with the split off (`ghwor_split_render = false`), 587 to 600 applications within one frame; the take-up at the
  upscale point twice in one run (DLSS Quality, 278 applications in those 600 frames). The words written into a texture
  of the output's size at the render scale are not checked yet.

**Limits:**
- The 3D at the console's 30 Hz, as with the split and SMAA; DLSS's motion vectors and history span two frames.
- The first frame's own animation (GH Warriors of Rock's crowd) has the camera's motion only: its motion draws use that
  frame's converted indices. Keeping them would need their indices copied, or their motion drawn at the pause into a
  texture kept to the application.
- D48 knows a draw by its vertex and index addresses: GH Warriors of Rock's band is skinned by the CPU into vertex
  buffers that move every frame, so likely none of its draws match and the band has the camera's motion only (trails
  on moving limbs are possible), as with the split off.
- A pair needs its pause and its upscale point. GH Warriors of Rock's second copy is conditional: its `sub_8264BB88`
  skips it (`0x8264C1A8`) when `sub_8252F3E8(..., 4407)` finds none of the screen effects 0x1137 on (motion blur,
  bloom, god rays, tone mapping, the color correction, 0x100, 0x1000) once its `src/screen_fx.cpp` has taken out the
  ones the player turned off (`ghwor_fx_bloom`, `ghwor_fx_color`...). Its composite then copies the scene itself
  (`< 0x8264146C`, its first pass's copy, made only when the scene was not copied yet), which the profile's single
  outer caller does not name: DLSS does not run in such frames, at the render scale without antialiasing after one
  frame (with the split off too, where the first copy's rule took that one before). A pair without the copy leaves the
  next one at the render scale, without jitter, and the history starts again the pair after. A first frame without a
  view (GH Warriors of Rock's main menu) still pauses, and its pair has no view either. Two first frames in a row (the
  game's frame counter set back, after a load) make one longer view.
- The post-processing samples the first frame's depth copy at the reduced scale.
- The pause's PromoteReduced: two full-screen copies at the render scale per pair, kept so that the targets hold what
  the console's EDRAM holds after the copy.
- Frame generation (D123) takes each frame's view: with a pair only the second frame has one, so FidelityFX starts
  again at every pair (`FrameGeneration::Generate`: no inputs in the first frame, a reset dispatch, which shows
  nothing, in the second) and no frame is generated. A game turns its split off for it (GH Warriors of Rock's options
  do).
- Only for views found from the draws: a game with view hooks marks its views itself.
- The flicker seen on distant lit structures in GH Warriors of Rock (above) is not this decision's: it showed with the
  split off (no pairs), with DLAA and FSR 3.1 too, and never with SMAA. It came from the game's bloom, which draws the
  lit parts again after the upscale point testing the jittered depth without the jitter (D161).

**Revisit if:** the band or the crowd trail behind their motion (keep the first frame's motion draws, match the band by
something other than its vertex buffers' addresses); the game draws a part of its scene in the first frame after the
pause's copy (it would be at the render scale and out of the view); a game splits its view over more than two frames,
or starts the second frame's view before its restore (the restore would be jittered a second time); the log's M stays
well below N (a second outer caller for the upscale point, GH Warriors of Rock's `0x8264146C` with its effects off).

## D160 — The upscaler's image stamped as the full target's newest write (2026-11-10, Panchovix)

**Decision:** `PromoteReduced` stamps the full target of the color the upscaler wrote (`HostTarget::written`, D95), as
it stamps every other promoted target: DLSS's or FSR 3.1's image there is now that surface's newest write. Before, it
skipped that target, whose stamp stayed the last frame's while the reduced target held the view's draws, newer.

**Why:** what looks for a surface's newest write took the reduced target, the jittered image before the upscaler. GH
Warriors of Rock's depth of field (the F9 trace of `ghwor_027`, frames 3532 and 3534): after the upscale point
(`< 0x8264C1B8`, the copy of DLSS's image into `0xAACE87D8`) the glow pass draws at 320x180, then the scene is copied
through its 640x360 4x MSAA alias (`0x40008B60`, EDRAM base 0, `< 0x8263A234`) into `0xAACE8840`, which a separable
blur turns into the blurred background `0xAACE8910` that the composite mixes with the sharp image by depth. With
`RenderTargets::FindMsaaAlias` taking the newest of the render and reduced targets (D121), that copy read the 2560x1440
jittered scene and box-filtered it (D127; read from the code, not logged before the change): the whole blurred
background was the image before DLSS, never accumulated, and how much of a small bright detail it held changed with the
jitter; the bloom's bright pass samples a downsample of that copy too (`0xAACE89E0`). Found while looking for the
flicker of a building's lit windows (D161's), which this was not: Panchovix still saw it with this, and with DLAA, which
has no reduced targets.

**Evidence:**
- The trace's order: after the copy at `< 0x8264C1B8` nothing draws into or clears the scene's target `0x400007D0`
  before the alias's resolve; the resolve has no draw of its own (the alias is set and resolved).
- `UpscaleScene` writes into `output` (the full target) and stamped nothing; `PromoteReduced(upscaled)` skipped it;
  `FindMsaaAlias` keeps the target with the highest `written`.
- Run in a song (DLSS Quality, 3840x2160, 2026-11-11), with a log line since taken out: the copies through the 640x360
  alias after the upscale point read the render scale's target, 3840x2160 on the host.

**Limits:**
- The depth of field's circle of confusion still comes from the jittered depth (the depth copy, at the reduced scale
  with D159): its edges at depth silhouettes move with the jitter, by a fraction of a pixel of the reduced scale.
- Reads that find a surface's newest write other than through an MSAA alias (`ExecuteResolve`'s `aliased`,
  `FindColorOverDepth`) change the same way: after the upscale point they take the upscaled image, as D121 already says
  copies after it do.

**Revisit if:** a game resolves through an MSAA alias after its upscale point and wants the image before the upscaler
(none known).

## D161 — The view's jitter for the draws after the upscale point that test its depth (2026-11-11, Panchovix)

**Decision:** `Profile::jitter_after_view`: with DLSS, DLAA or FSR 3.1, once the frame's jittered view has reached its
upscale point, a draw into a target of the output's size with the view's depth surface bound, depth test on and a
perspective matrix in its vertex constants (`CameraVote::FindMatrix`, as D119's start) is shifted by the view's jitter,
brought from the scale of the view's targets to its own (`DrawPath::SetJitterAfterView`: at DLSS Quality, the reduced
scale's pixels times the render scale over the reduced one). Off unless the profile sets it; GH Warriors of Rock's
does. Interface 0.10. The log counts those draws every 600 frames, and names the first of each primitive type.

**Why:** GH Warriors of Rock's bloom (`0x82638xxx`, behind its effects flag test `0x8252F524`) runs after the upscale
point (`< 0x8264C1B8`): it clears the scene's target `0x400007D0` (`< 0x826387C4`) and draws the stage's lit parts
into it again, about twenty meshes (vs `0x61FCF0`, `0x5D119C`, `0x6B98B4`...) and the lights' sprites (vs `0x1FE70C`),
with the scene's depth `0x40008420` bound; it then copies that through its 640x360 alias into `0xAACE8840` (#4222),
and downsamples and blurs it into the bloom the composite samples (`0xAACE89E0`, #4274). The depth was drawn with the
jitter, those draws without it: a lit window drawn over its wall, at about the wall's depth, passed and failed the depth
test in turn as the jitter moved the wall by a fraction of a pixel, and its glow flickered. Panchovix saw a building's
lit windows far away flicker (Flyleaf's Again, the Metallic Lab venue) with DLSS Quality and Performance, the CNN and
Transformer presets, DLAA and FSR 3.1, with the split on (D159) or off, with the depth of field on or off, and never
with SMAA: what those have in common is the jitter.

**Evidence:**
- The F9 trace of `ghwor_027` (frame 3532, the band's frame of a pair): after the copy at `< 0x8264C1B8` (#2766), the
  clear (#3983) and 30 draws into `0x400007D0` with `0x40008420` bound (#3996 to #4216), the same pair the view's 125
  draws bind, then the alias's copy (#4222).
- A/B in that song and shot (DLSS Quality, CNN, 3840x2160, the RTX A2000, Panchovix, 2026-11-11): with
  `ghwor_fx_bloom = false`, no flicker, and the windows dimmer, their glow gone; with the bloom and this, no flicker,
  some windows lit and others not; without this, the flicker. Once under way the log counted 4000 to 7000 such draws in
  each 600 frames (300 applications), none in the menus.
- This code in the same shot (Panchovix, 2026-11-11): SMAA, DLAA and DLSS Quality showed the same windows lit, none
  flickering. The first draw of each primitive type given the jitter, with DLAA and with DLSS Quality: a triangle list
  (`0x4`, 6 vertices) and a quad list (`0xD`, 4 vertices, the lights' sprites), no depth write; never a rectangle list.
- Two other causes were ruled out first by the same kind of A/B: the depth of field's copy read the image before DLSS
  (D160: fixed, the flicker stayed), and 3D draws into the scene before the view started, which would have no jitter
  (counted in every frame of that song: none, so starting the view at any such draw changed nothing).

**Limits:**
- Those draws move by up to half a pixel of the view's targets from frame to frame (0.75 of a pixel of a 3840x2160
  output at DLSS Quality), which no upscaler accumulates: GH Warriors of Rock blurs them into its glow. A game that
  draws a sharp 3D layer after its upscale point testing the scene's depth would see it shake: leave the field off.
- With reduced targets the view's depth reaches the render scale through a point-sampled copy (`PromoteReduced`,
  `kDepthToDepth`): a surface drawn after the point at about the depth of one drawn in the view meets it with an error
  of up to half a pixel of the reduced scale times its depth slope, the same in every frame. In GH Warriors of Rock's
  shot DLSS Quality lit the same windows as SMAA; DLSS Performance, with a coarser depth, was not compared. DLAA has no
  such copy.
- Only draws of the output's size with depth test on and a perspective matrix: a 2D pass after the point should keep
  no jitter. GH Warriors of Rock's composite (rectangle lists, `< 0x826414DC` and `< 0x8264161C`) binds the same depth
  and gets none: the log's first draw of each primitive type never showed a rectangle list (`0x8`).
- A frame whose view was not jittered (D121's first view at the render scale, a pair's first frame) gives none.

**Revisit if:** a game draws a sharp 3D layer over its upscaled scene with the view's depth (the jitter only for the
draws from a caller the profile names); the glow differs from SMAA's (a depth for the draws after the point resampled
from the view's by its jitter, linearly, which is exact for planar surfaces).

## D162 — GPU time per pass, for measuring (2026-11-15, Panchovix)

**Decision:** `native_x_renderer_gpu_passes` (off by default, read at startup) writes a timestamp query whenever what
the renderer records changes and logs, every 600 frames, the GPU time of each kind of pass per frame: the draws by their
first target (host size, format, depth only, reduced, shadow, native fraction; rectangle lists, in the main 3D view,
after its upscale point; the 2D passes of the output's size by their pixel shader), the clears, each resolve by its
source's size, the antialiasing, the upscaler and its motion draws, the uploads ahead (D98) and the present. The device
gets timestamp queries and a pool of 4096 only with it on. The queries are read four frames later; the time between
two timestamps goes to the pass recorded between them.

**Why:** the log's "GPU x ms average" (one duration per frame) says how long a frame took on the GPU, not where, and
RenderDoc is not always at hand. GH Warriors of Rock at 3840x2160 with DLSS Performance (CNN) on an RTX A2000 was held
by the GPU (uncapped, the renderer blocked in Present every frame) and the question was which passes.

**Evidence:** GH Warriors of Rock, Flyleaf's Again with the debug menu's bot, 3840x2160, DLSS Performance CNN, uncapped,
120 s of the song (2026-11-15): 8.3 ms a frame measured against 8.3 ms of the frame timer. The 2D passes of the output's
size after the upscale point 2.0 ms, the upscaler 1.57 (once a pair, D159), the 3D view at 1920x1080 1.4, the present
0.48, the resolves of the output's size 0.35, the shadow map 0.3. The frame rate with it on was within the run-to-run
spread of the frame rate without it (109 and 111 FPS).

**Limits:** the timestamps are at the bottom of the pipe: work that overlaps the next pass goes to that one. Draws that
upload or load textures inside a draw count as that draw's.

**Since (2026-11-15): the kinds of frame.** Every 600 frames a "[frame kinds]" line too: for the frames the upscaler
was applied in (heavy) and the rest (light), the GPU time (the frame's first to last timestamp), its maximum, the
renderer CPU time, how far apart the present commands came, and how long after the frame's end on the GPU the next
frame's end came (mean and standard deviation). With a view over two frames (D159) at 3840x2160, DLSS Performance and
the 120 FPS cap on an RTX A2000 the heavy frame took 11.6 ms and the light 4.8, so the images completed 5.1 and 12.4
ms apart in turn while the frame rate read 114.5.

**With the record thread (D154, D155).** While `native_x_renderer_gpu_passes` is on the record thread is not started,
whatever `native_x_renderer_record_thread` says (`ExecuteFrameEnd`, the only place that starts it, logs it once): the
record queue then runs every operation where it is queued, and the timer's calls on the context are the direct calls
they always were. The GPU times are those of the same passes, but the renderer CPU time and the present intervals of
the "[frame kinds]" line are those of recording on the renderer's own thread, not of a game played with the record
thread. Off (the default), every call of the timer returns before it touches the context or its own state, and none of
its arguments takes the context first, so the record thread and Present's operation see nothing of it. Timing with
the record thread on would need the timer's state moved to the record side, as the frame timer's is since D155 (its
Begin and End in Present's operation, its results read under a mutex), which this decision does not do.

## D163 — The present in one pass (2026-11-15, Panchovix)

**Decision:** when the front buffer is of the window's size and nothing scales or sharpens it (`Scaling` inactive), the
present draws it through the guest's gamma ramp straight into the swap chain's image (`DisplayGamma::ApplyInto`),
instead of the ramp into an RGBA16F texture, a clear of the image and a copy into it (D36). The ramp's result is rounded
to a 16-bit float in the shader (`packHalf2x16`), as the texture held it, so the picture is the same.
`native_x_renderer_present_one_pass = false` presents as before.

**Why:** at 3840x2160 those were three full-screen steps per frame: 0.48 ms of the RTX A2000's 8.3 (D162).

**Evidence:** the same song and settings as D162's, one binary: the present 0.48 ms a frame with it off, 0.25 with it
on, every other pass within 0.03 ms; the frame rate 109.1 and 113.4 FPS uncapped (one run each).

**Limits:** a window of another size than the front buffer, FSR 1, NIS or CAS keep the three steps.

## D164 — DLSS's evaluation one frame late, for a game whose frames alternate (2026-11-15, Panchovix)

**Decision:** with `native_x_renderer_upscale_late` (off by default, read at startup; DLSS's modes that upscale only,
not DLAA nor frame generation: corrected 2026-11-16, this said DLSS only, see the end) the upscale point draws the
motion vectors as before, copies the last evaluated image into the output and
leaves this view's evaluation pending, its inputs held (the color and the depth's view) and its parameters kept by
value (jitter, the reset of a camera cut, reversed depth). The renderer runs it first thing in the next frame, after
the frame's first timestamp and before any of its commands, into the image the next upscale point copies. With no
evaluated image of the current resources yet (the start, DLSS created again for new sizes or formats) the upscale
point evaluates at once, so no frame shows an unwritten image. The same after a frame without the view (a load, a
menu, a new scene's first view: the history broken, as DLSS's own reset rule says): late only while the history runs
on, so the first pair of a new scene never shows the last image of the one before; a camera cut the game asks for
(D158) stays late, the last shot shown one view more. A pending evaluation still there at the next upscale point runs
before that view's motion vectors replace its own. The log says when it is on and, every 600 frames, how
many evaluations ran late and how many were made at once after a frame without the view.

**Why:** a game that draws its view over two frames (D159) puts the view's upscaler and what follows it in one frame
of the pair. GH Warriors of Rock at 3840x2160 with DLSS Performance (CNN) and its upscale point after the bloom and the
depth of field (`ghwor_upscale_after_effects`), capped at 120 FPS on an RTX A2000, IMMEDIATE: the band frame took 9.4
ms of GPU and the stage frame 4.8, so with the present commands 8.35 ms apart the images completed 5.1 and 11.6 ms
apart in turn (D162's frame kinds), steps a frame counter does not show, the note highway drawn in both.

**Evidence:** the same song and binary, capped: late off, band 9.37 ms and stage 4.77, completions 5.10 (sd 0.46) and
11.61 (sd 0.79) ms apart; late on, band 7.01 and stage 6.71, completions 8.00 (sd 0.62) and 8.71 (sd 0.68), 119.7 FPS
both, DLSS evaluated 300 times in 600 frames, one frame late each. Uncapped 130.5 and 130.4 FPS: the work is the same.

**Limits:** the upscaled image shows one view later (a pair, 16.7 ms at 120 FPS); what the frame draws after the upscale
point over it (the HUD, the note highway) is not delayed. Right only where nothing after the upscale point draws
against the view's depth or must match the 3D image. GH Warriors of Rock leaves it independent of its
`ghwor_upscale_after_effects`: with that setting the bloom and the depth of field come before the upscale point and are
delayed with the 3D image, without it they are drawn from the newer frame over the 3D image of the pair before, where
their glow could sit off the objects while the camera moves. Played on 2026-11-15 on the RTX A2000 at 3840x2160 with
DLSS Performance (CNN) and the 120 FPS cap, with and without it, that offset was not noticed. Its options log which of
the two applies. The inputs must not be written between the upscale point and the next
frame's start. With a view over two frames in a mode that upscales they are not (DLAA's are, see the end; corrected
2026-11-16): the held color and depth are the reduced targets
(`RenderTargets::Kind::kReduced`), which `TargetFor` hands out only while `g_auto_reduced` is set, and the upscale copy
clears it before it takes its own source, so every later draw, clear, the copy's own clears and D113's carried depth go
to the render scale's targets; `PromoteReduced` only reads the reduced ones; the present composes from the front
buffer's resolved texture; `ExecutePresent` sets `g_auto_reduced` again for the next frame only after the frame's last
draw; and the motion vectors (`motion_`) are drawn by `Apply` alone. A view within one frame (no pairs) uses reduced
targets while `g_scene_view` is set, which `UpscaleScene` clears first.

**With the record thread (D154, D155).** The evaluation stays in `FinishPresent`, after the frame timer's Begin and the
pass timer's first timestamp (D162: written only with the pass timer on, which keeps the record thread off) and before
the pacing. With the record thread it is part of Present's operation and runs on the record thread, after the frame's
last queued operation and before the next frame's first, the order it had on one thread. Without it, and where Present
is a synchronization point (the guest's swaps, a window resized or minimized), it is part of the synchronized Present
on the renderer's thread. What it shares with the upscale point (`pending_`, `has_result_`, the DLSS feature, the
motion vectors and the output) is otherwise touched only by `Apply` and `EnsureResources`, which run inside the
upscaler's synchronization point once the record thread is idle, so never by two threads at once. Its inputs are held
by reference count and its parameters by value, nothing of the renderer's thread by reference. NGX's evaluation leaves
DiligentCore's state invalidated: the draw path was told before Present's operation was queued (`TargetsChanged` in
`ExecutePresent`), so the next frame's first draw binds its targets, viewport, scissor and resources again, and every
draw sets its pipeline, blend factors and indices.

**Since (2026-11-16): not with DLAA.** DLAA has no reduced targets (`g_reduced` is set only when the upscaler upscales,
D49), so `UpscaleScene` gives `Apply` the scene's own target as both the color and the output. The late path held that
color for the evaluation and then copied the last evaluated image into the output, the same texture, before the
evaluation ran; the frame then went on drawing into it, and into the view's depth, after the upscale point. The
evaluation first thing in the next frame read the frame's last image instead of the view, and DLSS took its own output
back through the game's screen effects and the HUD, pair after pair. Panchovix saw the colors explode with DLAA and the
Transformer model. GH Warriors of Rock, Flyleaf's Again with the debug menu's bot, 3840x2160, the 120 FPS setting, the
RTX A2000 (2026-11-16): three seconds after Start Song the 3D image was flat red, yellow, magenta, white and black, and
from then on mostly a flat light grey under the HUD, the note highway's lane black, across camera cuts; the same with
the CNN model and with the record thread off. With `ghwor_upscale_after_effects` the effects were out of that loop and
the 3D image froze grey under smeared copies of the HUD. DLAA with the option off, DLSS Quality with it on and a
diagnostic build that held DLAA's color in a copy of the upscaler's own were clean. That build counted, from DLAA's
upscale point to the frame's end, a clear and about 225 draws into the held color in every view, and draws writing the
held depth in 3423 of 4200 views (none with `ghwor_upscale_after_effects`). The late evaluation is now set only for a
DLSS mode that upscales (`Upscaler::upscales()`, beside the frame generation rule in `renderer.cpp`): DLAA evaluates at
the upscale point as without the option, and the log says it is not applied. Keeping it for DLAA would take copies of
the color and the depth at the upscale point. In one run each, DLAA with the color's copy alone ran at 103.5 FPS, DLAA
without the option at 103.9 and the broken late evaluation at 107.9.

## D165 — Present's batch handed to the record thread with it (2026-11-16, Gustavo)

**Decision:** with the record thread (D154), `ExecutePresent`'s operation path (D155) hands the current batch over
right after it queues Present's operation (`RecordQueue::HandOver`: `Submit` without waiting for the batch to run,
the command count reset), before `Device::WaitForExpectedFrames`. Batches are otherwise still handed over every 32
commands or 384 operations (D155).

**Why:** Present's operation waited in its batch until 32 more commands, of the next frame or frames, were queued.
In GH Warriors of Rock at 160 FPS with V-Sync:
- its intro video draws 3 times a frame, and its record thread got a batch every 2 to 3 frames (0.4 a frame);
- the swap chain's Presents then came in twos and threes and none in between: RTSS read 160 FPS, but frame times of
  0.5 ms and the long ones after them, a comb in its graph;
- the menus (68 draws, 2.5 batches a frame) were uneven by a few ms;
- in songs (550-720 draws, 15-27 batches a frame) a Present was out within ~1/20 of a frame.

FIFO showed one image a vblank, so nothing looked wrong on screen. The cost was latency (up to two frames in light
scenes) and the renderer's longest Present intervals: 80-120 ms in the intro and the menus' windows, which is likely
D155's "long frames" with the thread on in light scenes. `WaitForExpectedFrames` also waited for the fence of a
Present that could still be in the unsubmitted batch.

**Results** (GH Warriors of Rock):
- At 160 FPS with V-Sync, Gustavo's run with RTSS: its graph flat in the intro, the menus and a song. The intro got
  2.1 batches a frame (0.4 before). The longest Present interval of a window went from 80-120 ms to 13-20 ms in the
  intro and the menus, and from ~10 to 7-8 ms in songs. 0 errors.
- The Quest song with the venue every frame, at 240 FPS with V-Sync off, alternating every 600 frames in one run (41
  pairs in the song):
  - FPS 239.8 against 239.7, the renderer's CPU a draw -0.4 % (median 0);
  - the batches +1 % a frame, the waits for room in the queue -21 %;
  - the longest Present interval 5.7 against 8.8 ms.

  D154 and D155's gains are intact.

**Revisit if** a game whose frames have very few commands shows the record thread's batch handovers in a profile (one
more a frame), or the Present is ever moved out of the operation path.

## D166 — The observer tells the draws of the library's prebuilt buffers by the buffers the calls ran (2026-11-16, Gustavo)

**Decision:** the packet scan records the physical range of every buffer an `INDIRECT_BUFFER` packet runs
(`PacketScan::indirect_ranges`). The observer keeps the ranges of the verified calls; a GPU draw packet inside one of
them is another buffer's (as one outside the ring's region already was), whatever its distance from the ring.

**Why:** the observer took a draw packet within 8 MB of the ring's segments for the ring's (`kRegionMargin`). Rock Band
2's D3D library (XDK 2.0.7645) keeps the buffer of SetShaderGPRAllocation's one-point draws (8 KB, allocated by
`sub_826C0700` when the device is created) about 5 MB from its ring. Its draws read as the ring's draws past the
verified window, and the first one closed the window: 7 packets verified, the rest of the frame counted "after".

**Results:** Rock Band 2, the menu 188 of 188 draw calls fully matching, a song 473 of 473 (33 draws of the tiled pass
executed twice), 0 state mismatches; again after D167-D171, a song 198 of 198 over two frames. The other games' ring
and buffers are unchanged by it: a draw inside a buffer a call ran was already outside the region in each of them.

## D167 — EndTiling with a destination: one copy of the tiled area (2026-11-16, Gustavo)

**Decision:** EndTiling with a destination texture is captured as a resolve: the surface bound as render target 0 when
the call starts (read before the call can change it), the destination's fetch constant, the call's flags and clear
color, the copy registers and the caller. It runs as one Resolve of the whole tiled area into the destination, while the
targets still have the tiles' size (`Tiled()`), then the tiling ends. This replaces D60's "not supported" warning.

**Why:** Rock Band 2 lets EndTiling resolve its final composite into the front buffer: 2 tiles of 640x720 side by side,
and inside the call the library resolves each one (SetPredication `0x3`, Resolve of rectangle 0-640 with the clears
`0x300`; SetPredication `0xC`, Resolve of 640-1280 with the caller's flags) to a destination point at its corner.
NativeXRenderer draws the pass once into targets of both tiles (D60), so one copy of the whole area is the same image;
the clears between the tiles only prepare the next tile's EDRAM. Without it the screen stayed black.

**Results:** the title, menus and songs shown (first only the left tile: D168).

## D168 — In a tiled pass the scissor is clamped to the host target, not to the surface's pitch (2026-11-16, Gustavo)

**Decision:** a draw in a tiled pass takes its scissor without the SDK's clamp to the surface pitch
(`draw_util::GetScissor(..., clamp_to_surface_pitch = false)`) and clamps its right edge to the host target's width (in
guest pixels) instead.

**Why:** the SDK clamps the horizontal scissor to `RB_SURFACE_INFO`'s pitch. In a tiled pass the surface is one tile's,
the host target every tile's (D60). POTCAWE and GRAW tile in horizontal strips as wide as the image, so the pitch was
the image's width. Rock Band 2's tiles are side by side (640x720 each in a 1280x720 image): the pitch is 640, and the
clamp kept every draw in the left half.

**Results:** Rock Band 2's whole image, at 1x and at 2x (2560x1440).

## D169 — A surface smaller than a tile is not the tiled pass's (2026-11-16, Gustavo)

**Decision:** BeginTiling's capture also records the largest tile's size. `Tiled()` gives the tiled area's size only
to a surface at least that large; a smaller one keeps its own size, its draws and resolves at it. BeginTiling's capture
starts from a cleared width and height (a reused queue slot kept the last command's: `Command::Reset` does not clear
them).

**Why:** Rock Band 2 renders textures in the middle of its tiled pass: between BeginTiling and EndTiling it binds
render targets of 256x256 and 256x512 (the song list's rows and its side panel), draws into them under SetPredication
`0x3` (the first tile's bins, so the GPU runs them once) and resolves them, then binds the tile surface again. D60 gave
every surface bound in the bracket the tiled area's size: those became 1280x720 targets (in the log: "1280x720 ...
pitch 320"), each a host target of its own. A surface that cannot hold a tile cannot be the pass's.

**Results:** the textures drawn at their size (the log's targets 256x256, 256x512, 184x512). The song list still lacked
its panels: D170.

## D170 — BeginTiling's own clear clears every tile (2026-11-16, Gustavo)

**Decision:** BeginTiling is captured when it starts, not when it returns, so that the ClearF the library calls inside
it comes after it, into the tiled pass's targets. That clear (marked at its capture, `g_in_begin_tiling`) clears the
targets whole, not its rectangle.

**Why:** Rock Band 2's BeginTiling (`sub_826C6DE0`, flags 0) calls ClearF itself (`0x826C70C8`) with the first tile's
rectangle (0, 0, 640, 720), the depth and stencil included. On the console it clears the tile's EDRAM, and each later
tile starts cleared by the clears of the tile resolve before it (D167). Captured after BeginTiling returned, the clear
ran before the tiling began: into a 640x720 target that no draw used, while the 1280x720 depth target of the pass kept
an older frame's depth. The song list's panels, drawn with a depth test, were rejected (a RenderDoc capture: the clear
at event 458 on the 640x720 depth target, the draws at 631-1148 testing the 1280x720 one).

**Results:** the song list matches the Xenos path's (the album art, the song's panel, the rows, the highlight), and the
song's score meter shows; the observer still matches every draw (D166).

**Revisit if:** a game's BeginTiling clears with a rectangle smaller than its tile.

## D171 — A resolved texture the game locks is copied back into guest memory (2026-11-16, Gustavo)

**Decision:** a new entry point, TextureLock: the library's common texture lock, which LockRect and the surfaces' and
cubes' locks go through. The capture of a Resolve notes its destination's GPU address on the game's thread. When the
game locks the base level of a texture at a noted address (on the thread that draws, the queue's producer), the
address is taken off the list, a read-back command is queued and the game's thread waits until the renderer has run
it, before the lock returns. The renderer copies the newest resolve at that address (`FindNewest`) into a staging
texture, waits for the GPU, and writes it into guest memory in the guest's layout: tiled or linear, the fetch constant's
pitch, endianness and component order (the host texture holds what the fetch reads, so the memory is that, swapped back
by `GpuSwap`). The write goes through the view the watches do not protect (`TranslatePhysical`), and the texture's
guest hash is taken again (D74): the resolved texture stays valid. A texture at another scale is sampled at the centers
of its guest pixels. RGBA8 only (k_8_8_8_8 and its variants); another format is logged once and not read back.
`native_x_renderer_read_back_locks` (on) turns it off.

**Why:** Rock Band 2 builds its characters' faces and its instruments' finishes on the GPU (1024x512, 512x512, 256x256
and 128x128 render targets) and locks the resolved textures with `D3DLOCK_READONLY` (`0x10`, from `sub_82610690`) to
read them on the CPU. NativeXRenderer keeps resolves on the host (D70), so the CPU read what the memory held before:
faces and guitars a mosaic of colored noise, as on the Xenos path without `readback_resolve` (RB2Recomp's
`docs/character-faces.md`). Reading every resolve back would wait for the GPU several times a frame; the lock says which
ones the CPU reads, and when.

**Results:** the faces and instruments clean in songs (RB2Recomp `local_docs/07-native-x-renderer.md`). 12 read-backs
at a song's load: 0.25 ms (128x128) to 2.4 ms (1024x512) at 1x, up to 4.2 ms at 2x; none during play. The video's
planes and the loaded DXT textures, locked every frame or at loads, are never resolve destinations: no wait for them.

**Limits:** a CPU that reads a resolve without locking it (a pointer kept from an earlier lock) still reads the old
memory; a lock on another thread is not served (none in Rock Band 2). Resolves into levels above 0 are skipped (`ExecuteResolve`), so a
lock of such a level reads nothing back either.

## D172 — A frame not shown when the display's queue is a frame too deep (2026-11-17, Gustavo)

**Decision:** with the record thread (D154) and V-Sync (FIFO), Present's operation checks, before it asks for the back
buffer, whether the frame presented before is still unfinished on the GPU (`frames_completed() < frames_presented()`).
After 16 such Presents in a row, with the GPU's own time (`FrameTimer`, weighted to the newest frames) under 80 % of the
interval between presents (also weighted), the frame is ended without being shown: `Device::Present(wait, show =
false)` signals the frame fence and does what the swap chain's Present does besides presenting (submit, `FinishFrame`,
`ReleaseStaleResources`), and no image is acquired for it. `native_x_renderer_display_queue_drain` (on) turns it off;
the record thread's 600-frame log line counts the frames not shown.

**Why:** a state with one frame more than needed between the game and the display. The game makes a frame at each
vertical blank (the SDK follows the display's) and FIFO shows one. After one long frame on the way (a stall of the
record thread, a load), the frames queued behind it reach the display two deep instead of one; as frames are made and
shown at the same rate, nothing takes the extra one away. Each frame's composition then waits on the GPU for the swap
chain image the next refresh frees (the acquire returns at once on NVIDIA, the wait is the image's semaphore), the
renderer's thread waits for the GPU in `WaitForExpectedFrames`, the picture is a frame later and the presents'
intervals alternate. Seen in GH Warriors of Rock:
- Gustavo at 160 FPS (3440x1440, SMAA, the venue every frame): RTSS's frame time a sawtooth for a whole song. In the
  log, "frames presented N, completed N-2" (otherwise N-1), five DiligentCore fences in flight (otherwise three), the
  renderer waiting for the GPU 1.3-3.2 ms a frame (otherwise 0) while the GPU worked 2.3-2.9 ms a frame, the longest
  frame interval of a window 13-14 ms (otherwise 7-8). It began at a load and ended by itself 3 minutes later. Earlier
  logs at 160 with the record thread on had it too, in whole songs.
- A player on an RTX 4060 Laptop at 2560x1440 and 120 Hz ("permanent stutters after 2 songs"): the same state about 9
  minutes in, mid-song, never left until he quit; the GPU wait 4-7 ms of the 8.3 ms frame, the longest interval of a
  window 17-29 ms, the average interval 8.40 ms instead of 8.34 (about one refresh missed a second).

Seen from the record thread, at a Present: in the normal state the frame before is finished; in this one it is not
(a temporary probe: "presented 5400 completed 5399" in every window of it, "presented N completed N" otherwise, the CPU
acquire never waiting). A forced 25 ms stall of the record thread put a menu into the state; a song's load took it out.

**Tried:** the renderer's thread waiting for the frame before (`expected - 1`) instead of two back: the counters looked
normal, but the menus still waited 2.7-3.8 ms a frame for the GPU with 12-13 ms intervals: the extra frame moved, it
did not go. Taking it out needs a frame not shown (or the game skipping a vertical blank).

**Results** (GH Warriors of Rock at 160 FPS, V-Sync, 3440x1440, the Quest song; a 25 ms stall of the record thread
every 1200 frames, temporary):
- Without it (`ghwor_299`): a stall in the menu put it into the state for 4 windows (the GPU wait 1.96 ms a frame,
  13-14 ms intervals) until the song's load.
- With it (`ghwor_302`): no window in the state; 2-3 frames not shown after each stall in the menu, none in the song,
  where the stalls never put it there.
- Without stalls (`ghwor_303`, 70 windows through the song): 0 frames not shown, 0 errors. Test-Games: OK, the observer
  761/761.

**Limits:** a GPU that cannot keep up at the display's rate looks the same from the record thread and is left alone
(the GPU at 80 % of the interval or more); a GPU between that and the display's rate keeps the extra frame. Without the
record thread nothing changes: the state was not seen there with the GPU waiting (one A/B, `ghwor_256`). VK_KHR_present_wait
would see the display's queue itself (NVIDIA offers it); not needed so far.

## D173 — A shadow map's two host copies cleared together (2026-11-17, Gustavo)

**Decision:** a depth / stencil clear of a surface marked as a shadow map (D92) also clears its other host target, the
render scale's or the shadow scale's, when one was created (`RenderTargets::Find`, which does not create one). The log
says it once: "shadow map: the WxH depth surface at EDRAM base N is also drawn into with a color target; its two host
copies cleared together (D173)".

**Why:** with a shadow scale above the render scale, a depth surface has two host targets when the game draws into it
both ways: depth-only draws get the shadow map's (D92) and draws with a color target the render scale's (`TargetFor`
with `Binding::kWithColor`). The clear went to the shadow map's only (its binding is `kUnknown` unless depth-only, and
`IsShadow` then picks the shadow kind), so the render scale's copy was never cleared. On the console both are the same
EDRAM, which the clear leaves uniform.

GH Warriors of Rock (a player's report: the shadows gone with the shadow quality at 4x). Its 400x400 depth surface at
EDRAM base 1709 holds the characters' shadow map (depth-only, 1600x1600 at the scale 4), and then, with a 400x400
color target, the band's silhouettes seen from above, black on white, which the floor's shadows read. That second pass
draws with depth test LessEqual and depth write, into the never-cleared render-scale copy: it kept the nearest depth of
every frame, and fewer and fewer silhouettes passed. RenderDoc captures of the Quest song at 3440x1440 (the render scale
2.6875 x 2): at Original the silhouette target (1075x800) held the band's silhouettes and its depth (the same target as
the shadow map's) was cleared each frame; at the scale 4 the silhouette targets were white (min = max = 1.0) and the
1075x800 depth copy held depths of 0.57-0.86 over almost all of it at the frame's end. The shadow map itself (1600x1600,
its resolve read by 60 draws) was right in both.

**Results:** the same capture with D173: the silhouette target holds the band's silhouettes again (~55,000 dark texels
of 860,000), its depth copy at 1.0 after the pass's clear but for the silhouettes; Test-Games OK, the observer 799/799.

**Limits:** draws into either copy are not copied to the other: a depth-only draw that a later draw with color depth-tests
against (or the reverse) would still see the other copy. Neither is the case in the GH engine's passes, each of which
starts with its clear. GH 5's map is the same surface (EDRAM base 1709): the same fix applies there.

## D174 — The main 3D view scaled up on its own by FSR 1, NIS or bilinear (2026-11-17, Gustavo)

**Decision:** `native_x_renderer_scene_scale` (0 by default, off) draws the main 3D view at that fraction of the render
resolution on each axis (0.125 to 1), as the upscaling modes do (D49, D119, D121, D159: the output-size targets reduced,
from the frame's start with the views found from the draws, a view over two frames as a pair), and at the upscale point
the spatial filter of `native_x_renderer_scaling` enlarges its color into the render scale's target instead of DLSS:
AMD FSR 1 (EASU, then RCAS), NVIDIA Image Scaling (NVScaler), or bilinear (AMD CAS with a sharpness), each in passes of
at most 2x per axis (D115's `Scaling`, a second instance). `native_x_renderer_sharpness` sharpens the view then, and
presenting only stretches. The view's other reduced targets are brought back as with DLSS (`PromoteReduced`: depth
nearest, color filtered). The fraction may take the view below the game's own resolution: the render scale itself
stays at least 1 (D37), so the HUD, the menus' text, the game's effects and the copies D127 keeps at scale 1 are
unchanged.
- **No jitter, motion vectors or vote.** The view is found from the draws as D119 does, which needs their vertex
  constants: the draw path keeps them as it does for the camera vote (`SetCameraVote`), which offers nothing without
  jitter. DLSS's or FSR 3.1's own setup is not made.
- **The antialiasing before the filter.** Where the upscale point is the copy the profile antialiases
  (`upscale_resolve_caller == scene_resolve_caller`, GH Warriors of Rock), SMAA or FXAA runs on the reduced image before
  the filter (a second `Antialiasing`, at the reduced size), and not again at that copy: AMD asks for an antialiased
  input to FSR 1, and the reduced image costs less. Elsewhere (view hooks, another copy) the scene's antialiasing stays
  where it was, after the filter.
- **Samplers.** The view's draws keep D49's mip bias, log2 of the reduced scale over the render scale: what AMD
  recommends for FSR 1 (-0.38 at Ultra Quality to -1 at Performance) and NVIDIA for NIS.
- Ignored with DLSS or FSR 3.1 (they draw the view smaller themselves), and where the game marks no views and its
  profile names no upscale point (logged).
- `Scaling::Initialize` names what it scales in the log ("to the window", "the 3D view (D174)").

**Why:** Gustavo (2026-11-16, GHWoRRecomp's `local_docs/39-scene-below-720.md`; 2026-11-17: "podemos hacer lo de que
se puedan escoger resoluciones menores a 720p ... 540p, 480p, 360p. También creo que ayuda a Nvidia NIS"): players
with weaker graphics cards. FSR 1 and NIS lowered the whole image's internal resolution, at least the game's 720 lines
(D37's clamp, the launcher's heights), and enlarged it with the HUD; only DLSS and FSR 3.1 drew the 3D scene below
that. Lowering the render scale below 1 instead would take the HUD, the menus' text and the note highway down with it
(360 lines for everything) and every scaled target and resolved texture below their guest size, for little more
saving: the scene is most of the GPU's work, the HUD and the effects little.

**Results** (GH Warriors of Rock, Gustavo's ultrawide 3440x1440, RTX 4070 Ti, 160 FPS with V-Sync, a Quickplay+ song;
GHWoRRecomp's `local_docs/43-scene-below-720.md`):
- FSR 1 at 0.5 drew the view at 1720x720 ("1 EASU pass, RCAS"). It ran 300 times in 600 frames with the game's split
  (D159: the view taken up in each pair's second frame, 300 of 300) and 600 in 600 with the venue every frame and with
  the upscale point after the screen effects.
- NIS at 0.333 drew it at 1147x480 ("2 NVScaler passes").
- 0 errors, frames steady at 160.
- The note highway and the HUD were as sharp as without it, and the scene softer as expected.
- GPU time per frame (D162's passes, the venue every frame): SMAA 2.29 ms, of it the 3D view 0.78 ms and two SMAA
  passes at 3440x1440 0.32 ms. FSR 1 at 0.5 took 2.05 ms: the view 0.36 ms, the upscale 0.27 ms (SMAA on the reduced
  image, EASU, RCAS), SMAA on the other scene copy 0.15 ms. Without the passes' timers, the frame averages over the
  song: SMAA 2.0-2.6 ms, NIS at 0.333 1.9-2.3 ms.
- The renderer thread's CPU was 0.05-0.1 ms a frame higher (the draws' vertex constants kept).
- RecompLauncher 3.27.0 writes the fraction from FSR 1's and NIS's Quality (`game::kSceneSpatialScaling`).

**Limits:**
- The saving is what the 3D view costs, less the filter at the output's size. On a fast GPU at a high resolution,
  where the frame is mostly resolves, screen effects and composites at the output's size, that is a tenth of the
  frame; not yet measured on a slow GPU.
- At the reduced scale the scene's depth is brought back nearest. A draw after the upscale point that tests against
  it (GH Warriors of Rock's bloom draws the stage's lit parts again) sees blockier depth edges, as with the DLSS modes.
- Where the antialiasing stays after the filter (another copy, view hooks), the filter enlarges aliased edges first.

**Revisit if:** the 3D view has to go below a quarter of the render resolution per axis, or a game composes the HUD
into the scene before the upscale point.

## D175 — The whole image below the game's resolution, every smaller target at least at its own size (2026-11-17, Gustavo)

**Decision:** `native_x_renderer_resolution_scale` may be below 1, down to 0.25 (`kLowestScale`). Only a forced scale
does this; the one from the output stays at least 1 (D37). Below 1 (`g_below_guest`):
- **The output's targets** (the game's output size: the scene, the HUD's composite, the front buffer) and their
  resolves are at the render scale. The presentation enlarges the front buffer with `native_x_renderer_scaling` (FSR 1
  or NIS in passes of at most 2x, D115; bilinear and CAS otherwise).
- **Every other target is at scale 1, its guest size:** D127's kind (`Kind::kNative`), with the textures resolved
  through it. This covers the screen effects' copies, reflections, luminance and the surfaces of passes drawn at a
  size of their own.
- **The shadow maps** are at least at the shadow scale 1 (D92: `native_x_renderer_shadow_scale` taken as at least 1).
- D173's second copy of a shadow map drawn with a color target is the native kind's then.
- `native_x_renderer_scene_scale` (D174) is ignored: the whole image is lower already (logged).

**Why:** Gustavo (2026-11-17, after D174): "también me gustaría que se pudiese elegir esas resoluciones bajas en
Settings, la parte de resolución interna. También no sé si podamos dejar una opción para que baje la resolución solo
a la escena 3D o todo completo". D37's minimum of 1 kept the game's smallest targets at their guest size "for almost
no saving below it". The output's targets are where the saving is, and the smaller ones keep that minimum.

**Results** (GH Warriors of Rock, 3440x1440, RTX 4070 Ti, 160 FPS, a Quickplay+ song; GHWoRRecomp's
`local_docs/43-scene-below-720.md`):
- At 0.5 the render scale is 0.672 x 0.5 (filling the ultrawide): 860x360, "2 EASU passes, RCAS" into 3440x1440.
- The shadow maps were at their scale 4 as asked: 1600x1600 for the 400x400 map, D173's two copies cleared together.
- 0 errors, frames steady at 160.
- GPU 1.0-1.1 ms a frame against 2.0-2.6 ms at the full resolution and 2.05 ms with D174's scene at half. The screen
  effects and the composites at the output's size, which D174 leaves alone, shrink here too.
- Everything is softer, the note highway and the HUD's text included: the price of the whole image.

**Limits:**
- An occlusion query whose draws go to a target other than the output's reports its samples at the render scale.
  D49's per-query scale knows only the reduced one. Not seen in GH Warriors of Rock.
- Not tried in a game with tiled passes (D60) or view hooks.

**Revisit if:** a game's HUD is drawn into a target smaller than its output: it stays at its own size and only the
composite drops.

## D176 — A game's textures replaced by images from a folder, logged and dumped by their hash (2026-11-17, Gustavo)

**Decision:** `native_x_renderer_texture_replacements` names a folder, relative to the game's executable. Its images
are drawn instead of the guest textures they name (`src/texture_replacements.cpp`):
- **Naming:** a file is named by the XXH3 of a texture's base level (`GuestTextures`' `base_hash`, the tiled,
  big-endian guest bytes). The name is 16 hexadecimal digits, then anything that does not start with another one,
  `.png`, `.jpg` or `.jpeg`. Subfolders are searched too; for two images of one hash, the first by path is used and the
  other logged.
- **Decoding:** stb_image (PNG and JPEG, a second static implementation beside `pipeline_list.cpp`'s) decodes them on a
  worker thread at the start, with mips made on the CPU (2x2 averages to 1x1). `GuestTextures::BeginFrame` makes the
  ready ones RGBA8 `TEX_2D_ARRAY` textures (immutable, all levels).
- **Drawing:** `GuestTextures::GetView` returns a replacement's view while the bound texture's `base_hash` is the
  image's. Conditions:
  - a flat texture (2D, one slice), not a signed reading;
  - a host format whose components are the guest's (`XE_GPU_TEXTURE_SWIZZLE_RGBA`: DXT1/3/5, 8_8_8_8, ...), so the
    draw's swizzle and sign constants (D146's variants) stay right for an RGBA image.
- **Lifetime:** `Textures`' look-ups are new each frame, so an image decoded after the texture was first drawn is used
  from the next frame. A texture the game rewrites with other content hashes differently and is drawn as it is.
- `native_x_renderer_texture_log` logs each texture once, the first time it loads: its hash, format, size and levels.
- `native_x_renderer_texture_dump` writes each 2D DXT1, DXT3, DXT5 or 8_8_8_8 texture's base level once, as a DDS file
  named by its hash (`texture_dump/` next to the executable). The base level is untiled on the CPU
  (`texture_util::GetTiledOffset2D` over the layout's row pitch) and byte-swapped by its endianness. The DXT blocks are
  kept as they are; 8_8_8_8 is written as bytes R, G, B, A, the components before the fetch's swizzle.

**Why:** Gustavo (2026-11-17, GH Warriors of Rock's mods; GHWoRRecomp's `local_docs/47-mods-plan.md`, `51`): custom
images for the note highway, "una carpeta de archivos nombrados por hash que también sirva para otras texturas". The
scripts cannot load images, and the game's `.pak.xen` texture dictionaries would need their format rewritten. The
hash is already computed for D148's skipped loads. A probe made `GetView` return no view for the highway's hash, and
the white placeholder was drawn with the highway's own UVs, scroll, fade and tint (GHWoRRecomp's `local_docs/47`, run
B).

**Results** (GH Warriors of Rock, a Quest song, 1280x720):
- **The highway:** its texture, `38E266C86DB5FC0C` (k_DXT4_5 512x1024, 2 levels, the same in every run), was replaced
  by two 512x1024 PNGs, one without alpha and one with it. Each decoded in 4 ms (11 levels), "drawn with" logged at
  the song's start, 0 errors.
- **The log** listed 1282 textures in a run to the song.
- **The dump** wrote 481 files (32 MB) in a run to the song's start. The highway's DDS read back as the console's
  highway, a dark pattern. Its alpha is an edge mask (0 inside, up to 244 at the sides), not the opacity: an image
  without alpha (255) drew as expected in a song; Star Power's look with it is to be seen.

**Limits:**
- Not on the Xenos path.
- Textures of other formats (k_8, DXN, DXT5A, 5_6_5, ...), signed readings, cubes and 3D textures are drawn as the
  game's.
- An image's alpha replaces the original's whatever it meant (a mask, as the highway's): the image should carry it.
- Decoding is at the start: a pack of many large images takes its memory twice (the pixels until made textures, then
  the textures), and its time before the first replacement.
- The dump's 8_8_8_8 files are the components before the fetch's swizzle: a texture read with another swizzle shows
  its channels swapped.

**Revisit if:** packs get large (decode lazily at a texture's first use, then bump the look-ups), or a replaced texture
in another format is wanted (an RGBA image converted to its components, or a swizzle override as `FindSwizzle`'s).

## D177 — A texture replaced by an image the game chooses while it runs, darkened if asked (2026-11-17, Gustavo)

**Decision:** two calls of the library's interface (`native_x_renderer.h`), from any thread:
- `ReplaceTexture(hash, image, brightness)`: the texture of that base hash (D176's) drawn as that image from now on;
  an empty path gives the texture back.
- `PreloadTextureImage(image, brightness)`: the image decoded ahead, for a `ReplaceTexture` to come.

How it works (`src/texture_replacements.cpp`, `Choices`):
- One worker thread decodes the images asked for, as D176 does (stb_image, now PNG, JPEG, BMP and TGA; mips on the
  CPU). The decoded images are cached: those requested, and the two newest others (the preloads).
- **Brightness:** the pixels are multiplied by it at decoding (1 = as it is). `kAutoBrightness` (-1) measures the
  image's average luminance (Rec. 709): above `kAutoLuminance` (0.20) it is brought down to it, never below
  `kAutoLeast` (0.35).
- `TextureReplacements::BeginFrame` reads the requests when their version changed. A decoded one becomes a texture in
  `chosen_`; one still decoding keeps the texture drawn before.
- `Find` looks in `chosen_` first: a game's choice wins over the folder's images (D176).
- A texture replaced or given back is kept 8 frames (`retired_`), as frames in flight may still read it.
- D176's folder no longer needs to exist for these calls (`replacements_` is always made).

**Why:** Gustavo (2026-11-17, GH Warriors of Rock's mods; GHWoRRecomp's `local_docs/51`, `52`):
- the note highway's picture chosen in the launcher's gallery, or a random one at each song;
- bright pictures darkened so that the notes stand out, for every picture or each one ("una opción global ... y una
  opción por cada una de las imagenes").

The game knows a song's start (its `GeneratePosTable`) and which picture comes next, so it asks for the change and
preloads the next one while a song plays.

**Results** (GH Warriors of Rock, Quest songs, 1280x720; GHWoRRecomp's `local_docs/evidence/47_mods/run_U1_random`):
- A random one of two 512x1024 PNGs at each song: the first at the boot, then one at each of four song starts, each
  drawn ("now ...") within 13 ms of the game's choice; both decoded at the boot (12-13 ms each, the second as the
  preload), 0 errors.
- Automatic darkening was asked for: both pictures are dark (average luminance under 0.20), so both stayed at
  brightness 1.00, as intended. A bright picture's darkening in the game is still to be seen (the launcher's preview
  draws it with the same formula).

**Limits:**
- The image is darkened toward black only; no other color.
- D176's limits apply: flat RGBA-component textures only, not on the Xenos path.

**Revisit if:** several textures change at once each song (decode more than one at a time), or a picture should be
blended rather than replaced.

## D178 — Ambient occlusion of NativeXRenderer's own on the main 3D view, XeGTAO (2026-11-18, Gustavo)

**Decision:** `native_x_renderer_ao` (off by default; `low`, `medium`, `high`, `ultra`) runs XeGTAO (Intel, MIT,
`thirdparty/xegtao/LICENSE`) on the main 3D view at its end (the upscale point of D119, or `EndViewGeometry` with view
hooks), before DLSS / FSR 3.1 / D174's filter and before the game's post-processing reads the scene. `src/ao.cpp`:
- **Four passes, one operation of the record queue** (no `Sync`; its working textures held by the operation, so a new
  size does not free them while queued):
  1. the view's depth made view-space depth with four smaller levels (R32F, compute);
  2. the occlusion with normals made from that depth, XeGTAO's slices and steps by quality (1x2, 2x2, 3x3, 9x3);
  3. XeGTAO's edge-aware denoise: one pass with a temporal upscaler (its noise changes each frame and is accumulated),
     two without;
  4. the view's color multiplied by the result (a draw with a multiplying blend).
- **The multiplier** is the occlusion to the power `native_x_renderer_ao_strength / 2.2`: the color is gamma-encoded as
  the game wrote it, the occlusion a fraction of linear light. It fades out above `native_x_renderer_ao_bright`
  (luminance 0.85: lamps, screens, fire) and is 1 at the far plane (the background).
- **The camera** from a world-view-projection of the view's draws (the camera vote's `FindMatrix`, D118, D124): the
  depth's linearization from how its z row follows its w row, the fields of view from its x and y rows against w's
  (a world's uniform scale, rotation and position leave them unchanged); the depth range from that draw's viewport.
  The first draw of the view (of the output's size, testing or writing depth) whose matrix passes the checks gives it
  (`DrawPath::view_camera`): the planes at least 1e-4 and 1 and four times apart, the vertical field of view 5-170
  degrees, the aspect 0.25-8. A view with none takes the last view's (a shot rarely changes the planes or the field of
  view); before any, none.
- **The radius** in the game's world units: the profile's `ao_radius`, or `native_x_renderer_ao_radius`.
  `native_x_renderer_ao_debug` draws the multiplier in place of the view, to tune it.
- The view is found from the draws when nothing else finds it (as D174), so it also runs with SMAA, FXAA or none;
  with D159's split render it runs in the second frame of each pair, whose copy is shown again in the first.
- A D162 pass kind, "ambient occlusion".

**Why:** Gustavo (2026-11-18, local_docs/40 §7's list): ambient occlusion on any game whose views NativeXRenderer
finds. XeGTAO is open, close to ground truth and cheap at Medium and High. Ported to GLSL compute (glslang at
startup, D16) with 32-bit depths and in-place normals; the term and the edges share one RGBA8 storage image (R8 is not
a storage format every device has).

**Results** (GH Warriors of Rock, the Quest song, 1280x720, RTX 4070 Ti; GHWoRRecomp's `local_docs/57`,
`local_docs/evidence/57_ao`):
- The camera: near 0.1, far 400, 72.0 x 44.5 degrees in the song (meters); a menu's 3D view 0.1 / 500 at 37 x 21
  degrees. A menu matrix with planes under 0.05 apart at 90 x 90 degrees was the reason for the checks.
- Taken from the view's first draw only, Gustavo's songs at 3440x1440 had 65 % of their views without a camera (his
  `ghwor_385.log`: 77,102 applications, 155,597 views without one; whole windows of a song at 0 of 600), and he saw no
  difference. From the first draw that has one, with the last view's otherwise: the Quest menu's views 259-457 -> 516-600
  a window, the song 600 of 600.
- Radius 0.5 (XeGTAO's default) shades folds, corners and ledges without greying the walls; 20 greyed everything.
- High: 0.23-0.27 ms a frame (D162), the frame's GPU 1.23-1.28 -> 1.50-1.52 ms.
- Every frame: applied 600 times in 600 frames; the split render: 300 in 600, with D159's 300 pauses; DLSS Performance
  at 2560x1080: applied on the reduced image before DLSS. 0 failed draws, 0 errors, with the record thread.

**Limits:** after the lighting, so a lit surface darkens with the unlit (the bright guard spares the brightest only); a
view whose first draw is not of the scene's camera may give another camera's planes; MSAA views are skipped.

**Revisit if:** a game's views have a camera hook (use its projection), half-resolution occlusion is needed for weak
GPUs, or bent normals / specular occlusion are wanted.

## D179 — The main 3D view's mip bias (2026-11-18, Gustavo)

**Decision:** two cvars add a mip level bias to the samplers of draws into targets of the output's size while the main
3D view is drawn (`DrawPath::SetViewLodBias`), on top of D49's reduced targets' own:
- `native_x_renderer_texture_lod_bias` (0 by default): the view's textures sharper (negative) in any mode;
- `native_x_renderer_upscaler_lod_bias` (0 by default): with DLSS, DLAA or FSR 3.1 only, the vendors' extra mip
  (AMD's FSR 2 advice, also Arm's ASR: log2(render / display) - 1; the log2 part is D49's already).
The view is found from the draws when nothing else finds it, as for the ambient occlusion.

**Why:** Gustavo (2026-11-18): "LOD bias negativo para texturas". The translator samples with Lod or Grad operands
(never implicit LOD), so the mips already follow the host's resolution at a render scale above 1; what was left is a
choice of sharpness, and the temporal upscalers' extra mip to try.

**Results:** the log line "the main 3D view's textures with a mip bias of -1.00 (..., with the upscaler's), added to
the reduced targets' own (D49)" with DLSS Performance; 0 failed draws. The look is Gustavo's to judge.

**Limits:** samplers are cached with the bias, so each value makes its own; a texture with one level is unchanged.

## D180 — D97's frame counts scaled up to 1000 FPS (2026-11-18, Gustavo)

**Decision:** D109's scale of D97's frame counts (`kWrittenAgainWithin` 16, `kWatchAgainAfter` 120, 60 FPS's) follows
the frame rate up to 1000 FPS (1 to 16.7 times) instead of stopping at 240's (4 times).

**Why:** GH Warriors of Rock offers 300, 360, 480 and 1000 Hz with V-Sync off (Gustavo, 2026-11-18, experimental; the
SDK's `video_mode_refresh_rate` up to 1000). Stopped at 4, the counts would mean 64 ms and 480 ms at 1000 FPS instead of
267 ms and 2 s, and pages rewritten every few frames would be watched again and fault.

**Results:** the Quest song with the venue every frame, V-Sync off, 1280x720: at 480 and at 1000 Hz the frame interval
2.35-2.7 ms (about 400 FPS, the renderer's thread the limit at 94 % of a core, as at 480 before), 0 errors.

**Limits:** D55's 600 frames (pipelines letting go of their textures), D111's binding sets and the stats lines still
count frames: at 1000 FPS 0.6 s.

## D181 — The log measures the PC it runs on (2026-11-19, Gustavo)

**Decision:** what a measurement on another PC needs is written into every log, so that a player's log is a
measurement (the plan of GH Warriors of Rock's `local_docs/68`, its Phase 0, step 0.3):
- **The machine, at device creation** (`src/machine.cpp`, `LogMachine` in `device.cpp`): the processor's brand string,
  its cores and logical processors (by efficiency class on a processor with two kinds of core), the logical processors
  the process may run on and the memory; the GPU's driver (Vulkan 1.2's driver name and version string), its memory
  heaps (device-local, host-visible), and the limits and formats that decisions assume: the largest storage buffer
  (one 512 MB binding of the guest memory), the sampled images a stage, the dynamic uniform buffers a set, sparse
  residency of buffers (the SDK's own shared memory), R16G16 / R16G16B16A16 SNORM as render targets (blended or not).
- **Every 600 frames, a "measured" line**: the frame interval's 99th percentile (the window's intervals kept one by
  one), how many of the window's frames were in the game's main activity, the process's cores and the renderer's and
  record thread's share of a core (their cycle counts, read once per line: `QueryProcessCycleTime`,
  `QueryThreadCycleTime`, converted with D139's ticks), the logical processors the process may run on now (a hold set
  after the start shows), how often the renderer's thread and the record thread went to sleep, the CPU's invalidations
  of mirrored pages (a global watch: the game's write faults on watched pages and the kernel's own writes) and the
  protections that followed them (D97's `MakeValid`), and the highest page ever uploaded into the mirror.
- **Every 3,000 frames, a "summary so far"** for the game's main activity and for all frames: frames, the average, 1 %
  and 0.1 % lows (the 99th and 99.9th percentiles of the frame interval, from every frame in 0.1 ms bins up to 100 ms),
  the longest interval, and per frame the renderer's work, the record thread, the GPU, the process's cores, frames not
  shown (D172), draws skipped while their pipeline compiled, texture loads and the device memory's peak.
- **`SetMainActivity(bool)`**, a new call of the game's interface (version 0.11): the game says once a frame whether
  its main activity is on (GH Warriors of Rock: a song's players update), so that the summary counts the play apart
  from the menus and the loads. A 600-frame window counts as the main activity's when most of its frames were.

**Why:** Gustavo (2026-11-19) wants the game on PCs that are not high-end; no measurement existed on a CPU of 4-6
cores or on a GPU of GTX 1050 class, and every player's log so far said nothing about the machine, the lows, or where
the CPU went. Also D97's faults and re-protections had been counted only by temporary probes (`29`).

**Results:** an A/B inside one run (GH Warriors of Rock's Quest song, the venue every frame, V-Sync off, ~400 FPS),
every counter of this decision on in even 600-frame windows and off in odd ones: the renderer's CPU per draw 2.066 /
2.058 us (medians), 67 neighbouring pairs -0.04 % (median), +0.18 % +- 0.72 % (mean, standard error): no cost.
Test-Games (GH Warriors of Rock) OK on both renderers, the observer 972/972. Details: its `local_docs/69-perf-phase-0.md`.

**Limits:** no line at the game's exit: the SDK ends the process with `std::_Exit` when the window closes (its
`OnClosing`), before any listener of the library could write one, so the last "summary so far" stands for the
session. DiligentCore's dynamic heap's peak is not read (it keeps it privately; a DiligentCore patch would be needed);
the mirror's highest page is. D162's pass timer still keeps the record thread off: its marks and its read-back are
split between the renderer's and the record thread's state, larger than this step.

**Since (2026-11-21, the review of Phase 1's first hand-in, GH Warriors of Rock's `local_docs/72`):** the "machine" line
and every "measured" line say how many of the process's logical processors Windows has parked at that moment
(`machine::Parked`, `GetSystemCpuSetInformation`'s flag, one sample a line). On parked processors Windows runs a
thread woken by another on its waker's processor instead of an idle one: in a two-thread test held to four parked
efficiency cores of an i7-13700K 84-88 % of the wakes, against 2.6-3.4 % on the same cores unparked. A measurement held
to a few processors is one only with none of them parked, and a player's log says whether parking plays a part on
that PC.


## D182 — V-Sync in a composed window: the window's own present mode (2026-11-22, Gustavo)

**Decision:** with V-Sync (`native_x_renderer_present_mode = "vsync"`) in a window that does not cover its display,
the swap chain presents with `native_x_renderer_window_present_mode` ("vsync" = FIFO as before, "mailbox" or
"immediate"), and the display queue drain (D172) does not act there (it acts on FIFO only).
- Borderless and full screen keep FIFO and D172, as today.
- The window is looked at again every 30 presents (its client area against its monitor's rectangle), so a resize, or
  borderless turned on or off while the game runs, is followed.
- A line in the log says when the window's mode is in effect.
- The library's default is "vsync": today's behavior in every game. A game sets its own.

**Why:** GH Warriors of Rock's `local_docs/74` (2.1, steps 1 and 2), measured with PresentMon:
- A window that does not cover its display is always composed by Windows ("Composed: Flip" for every present of
  eleven ten-minute runs). Borderless is on a hardware plane ("Hardware Composed: Independent Flip").
- In the composed window, FIFO has a second stable phase: one image held a refresh longer, frames presented -
  completed 2, the record thread waiting 2-3 ms a frame for an image, and refreshes without a new frame.
  - Without D172 it comes in the first minute and stays: a 1 % low of 56 FPS, 156.6 frames a second at 160.
  - With D172 it goes and comes: a 1 % low of 62-86, 50-105 frames skipped a minute while it lasts.
  - The record thread off has it too.
- The compositor already shows one whole picture a refresh, so the FIFO queue in front of it only holds frames back.
- D106 / D107 chose FIFO for V-Sync because MAILBOX queued three frames on a display plane (16-19 ms to the display
  against 5.8). That was measured borderless; a composed window was never measured.

**Results** (GH Warriors of Rock's `local_docs/74`, 2.1b; 160 FPS with V-Sync on a 160 Hz display, the mode changed
while a song played, about 38 s each, PresentMon as the measure):
- **In a 1280x720 window,** four rounds, all on a display plane ("Hardware Composed: Independent Flip"; with Wallpaper
  Engine closed the window was not composed, and a small topmost window over it did not make it so on this GPU):

  | Mode | Shown frames' 1 % low | Present to display |
  |---|---|---|
  | FIFO, D172 on | 154.4-158.6 FPS | 2.5-6.2 ms (by its phase) |
  | FIFO, D172 off | 151.6-158.5 FPS | 2.4-6.2 ms |
  | MAILBOX | 158.3-158.7 FPS | 2.6-3.1 ms |
  | IMMEDIATE | 139.8-140.7 FPS (uneven) | 0.9-1.0 ms |

  Every present was displayed in every mode, and the game ran at 159.8-159.9 FPS.
- **Borderless, one round:** FIFO 158.5 FPS and 3.9-4.1 ms; MAILBOX 158.4 FPS but 10.4 ms to the display (a queued
  frame, as D107 found); IMMEDIATE 140.3 FPS and 1.1 ms. So borderless keeps FIFO.
- **The composed window** (the state this is for) was not reproduced on the day, so MAILBOX's effect there is the
  reading, not a measurement.
- **Nor across two monitors** (2026-11-23, the closing of `local_docs/74`'s 2.6): a 1280x720 window laid half on each
  of two displays (160 Hz and 165 Hz; the vertical blank followed the 160 Hz one) stayed on a display plane ("Hardware Composed: Independent Flip", "Composed:
  Flip" only for the instant of each swap chain's recreation). FIFO and MAILBOX, changed every 30 s while a song
  played, both showed every frame (shown frames' 1 % low 158.3-158.7 FPS); present to display was 8-21 ms in both,
  stretch by stretch, with no mode lower.
- **After a change while the game runs:** the same in a window on one monitor, starting in MAILBOX: FIFO's stretches
  18.5-21.5 ms to the display (three images queued, every frame shown), MAILBOX's 27 ms right after the first change
  and 2.2-2.4 ms after the next two. A window started in MAILBOX (the game's Release build): 2.2 ms, every frame shown.

**Since** (2026-11-24): the "Why" above reads "always composed by Windows"; the closing (`local_docs/74` 2.6) found a
window on a display plane whenever nothing animated the desktop behind it (the composed runs of 2.1 had Wallpaper
Engine open). The cvar's help, the comment in `ApplyPresentMode` and the log line now say so (the log line no longer
names the compositor). Gustavo played a song in a 1920x1200 window at 144 FPS on MAILBOX: no frame of two vertical
blanks in 18,263, nothing seen (`local_docs/74`, his song in a window).

## D183 — One texture for several hashes that show the same chosen image (2026-11-24, Gustavo)

**Decision:** in `TextureReplacements::BeginFrame`, a D177 choice whose image and brightness another hash already
shows takes that hash's texture and view instead of making its own (`Replacement::texture` is a reference-counted
pointer: a hash given back or changed retires only its reference, the others keep drawing it).

**Why:** Gustavo (2026-11-24, GH Aerosmith's mods: "haz las imágenes del highway"). Guitar Hero III's engine has one
highway texture per guitarist (14 in GH Aerosmith, each a 512x1024 DXT1 of its own hash), and which one a song draws
depends on the character the player chose. The game asks for its picture on all 14; one RGBA8 texture each (with
mips) would hold the same picture 14 times, more than 500 MB for a 2048x4096 one. The decoding was already shared
(the cache is keyed by image and brightness).

**Limits:** a texture is shared only between hashes asked for in the same version of the choices or after; the first
one made keeps its debug name (that hash's).

**Revisit if:** a game wants the same image with another sampling or format per texture.

## D184 — The ambient occlusion at half resolution (2026-11-25, Gustavo)

**Decision:** `native_x_renderer_ao_resolution` (read at startup; `AmbientOcclusion::Settings::half`): "full" (the
default, as D178) or "half". At half, the working textures are half the view's width and height (rounded up):
- the depth pass takes for each working pixel the closest view-space depth of its 2x2 (a real surface: the normals the
  occlusion pass makes from the depths stay smooth on slopes, which a checkerboard of the closest and farthest would
  break, and thin objects stay in), then XeGTAO's four smaller levels as before;
- the occlusion and both denoise passes run unchanged at that size; the last denoise's luminance fade reads the mean of
  the 2x2's colors;
- the composite enlarges the multiplier onto the view: the four nearest working pixels, bilinear, each times
  exp(-40 x the relative difference of its depth from the view pixel's); where they weigh less than 0.02 together (a
  silhouette whose 2x2s took the other surface), the closest in depth of the 4x4 around; 1 on the far plane, tested at
  the view's own depth. The multiplying blend as before.

**Why:** Gustavo (2026-11-25): GH Warriors of Rock uncapped at 3440x1440 with the venue every frame dropped to 160 FPS
with the GPU at 100 %. The pass timer (D162) on his options: the AO at Ultra 1.36 ms of a 3.87 ms frame, more than the
venue's own draws; in Serpent's Stronghold 1.24 of 4.12, its main pass 0.91-0.93 ms (RenderDoc). The occlusion is low
in frequency and the game's geometry is the console's 720 lines: computing it at the output's 5 megapixels spends most
of it on detail the scene does not have. D178's plan entry had left "half resolution for weak GPUs".

**Results** (GH Warriors of Rock, Release, the bench song, 3440x1440, the venue every frame, SMAA, shadows 4x):
- Ultra 1.36 -> 0.41 ms a frame, the GPU's frame 3.87 -> 2.85 ms, 250 -> 298 FPS uncapped (the 1 % low 192 -> 200);
  0 errors. High and Medium at full resolution were 0.71 and 0.55.
- The occlusion alone (`native_x_renderer_ao_debug`, the rocker creator, 3440x1440): no blocks or halos at the
  character's silhouette, the contact shadows at the feet and the guitar as at full resolution, a little less grain.

**Limits:** detail finer than two pixels of the view (a thin cable seen whole) gets the occlusion of its 2x2's closest
surface; at a silhouette a pixel of the far surface whose neighbors all took the near one takes the closest in depth of
16. With a temporal upscaler the working size is half of the reduced view's.

**Revisit if:** a game shows halos or flicker at silhouettes in motion, or a game's scene has detail at the output's
resolution (a game rendered at its own high resolution).

## D185 — Copies in the middle of the scene left without antialiasing (2026-11-25, Gustavo)

**Decision:** `Profile::scene_resolve_skip_outer_callers` (up to four outer return addresses, as
`scene_resolve_outer_caller`'s): a copy of the output's size through `scene_resolve_caller` from one of them is never
antialiased and does not count as the frame's first for `scene_resolve_once` (D94). The outer return address is read
for resolves when the list is set. The log's antialiasing line counts the copies left as they are, by reason.
GH Warriors of Rock's profile sets `scene_resolve_once` and lists its three mid-scene copies (stage 12's and two
materials').

**Why:** Gustavo (2026-11-25), the GPU at 3440x1440 uncapped (D184's study). SMAA ran 2 to 2.6 times a frame with the
venue every frame (0.32-0.39 ms): RenderDoc captures of Serpent's Stronghold and of the bench song with the bloom on
showed, per frame, a mid-scene copy read only by a 128x128 downsample; the finished scene's copy (< 0x8264C1B8),
antialiased in place; and the composite's copy (< 0x82641558) of an image the composite had drawn whole, without
blending, from that antialiased copy (the bloom's redraw of lit parts into the scene goes only to its 640x360 source,
and the composite overwrites it). D94 alone would have antialiased the mid-scene copy as the frame's first and left the
scene's.

**Results** (GH Warriors of Rock, Release, the bench song, 3440x1440, AO Ultra at half resolution): with the venue every
frame 2.0 -> 1.0 applications a frame, SMAA 0.335 -> 0.175 ms, the GPU's frame 2.85 -> 2.62 ms, 298 -> 321 FPS uncapped;
with the split render 1.5 -> 1.0 (the stage frame's copy and the band frame's scene copy). 0 errors. The rocker creator's
edges smooth with it (against off).

**Limits:** a game's copy that the scene's displayed image comes from must not be listed; with `scene_resolve_once` the
first unlisted copy of a frame is taken, so a frame whose last copy adds edges after its first would lose them.

**Revisit if:** a mid-scene copy is ever shown (a mirror or a screen of the venue drawn from it, with visible jaggies).

## D186 — The data a packet points at, read as the GPU reads it (2026-11-25, Gustavo)

**Decision:** the packet scanner (`state.cpp`) reads the memory a packet points at in the guest's 0xA0000000 view of
physical memory (`LOAD_ALU_CONSTANT`'s literal constants, `IM_LOAD`'s microcode, and the microcode a program is taken
from later) through the SDK's own view of physical memory (`TranslatePhysical`), not through the guest's virtual view
(`PacketData`). The ring and the indirect buffers are still read through the guest's view.
`native_x_renderer_packet_data_physical = false` reads them as before (to compare).

**Why:** Gustavo (2026-11-25, Guitar Hero II: "Vamos con la opción 1", its NativeXRenderer from POTCAWE's map). With
NativeXRenderer the game closed with an access violation when a song loaded (`ScanPackets`, the `LOAD_ALU_CONSTANT`
loop). A temporary probe: the packet's data (a shader's literal constants at 0x1E62E000, its `IM_LOAD` just before it)
was committed memory without access (`PAGE_NOACCESS`) in the guest's view: the game had freed the shader while the
frame's packets still used it (the SDK's heap leaves a released page committed and without access). The guest's views
carry the guest's page protections; on the console the GPU reads physical memory as it is, and the SDK's command
processor reads it through the physical view, so the Xenos path never faulted. The data read is the same bytes in
every other case.

**Measured** (2026-11-25, Test-Games on NativeXRenderer in 12 games, with and without in the same builds through the
switch, each game at its own frame rate): no cost beyond the runs' own spread. Where both runs drew the same scene,
renderer CPU per frame and GPU per frame with / without: GH Aerosmith 0.83 / 0.79 ms and 1.45 / 1.46 ms (158 / 160
FPS, 0.99 cores both), GRAW 2.01 / 2.03 and 1.62 / 1.63 (120 FPS, 1.37 cores both), POTCAWE 2.65 / 2.53 and 2.35 / 2.13
(60 FPS), GH III 1.63 / 1.66 and 3.91 / 3.52 (60 FPS), Rock Band 2 1.19 / 1.18 and 0.24 / 0.24; the GPU's use (nvidia-smi)
within 2 points. Guitar Hero II without it: the access violation at the song's load.

**Limits:** a packet that points at memory the game has already reused (not only freed) gives the new bytes, as on the
console. Packets themselves (the ring, the library's prebuilt buffers) are the library's memory, never freed under it.

**Revisit if:** a game frees its command buffers' memory under the library, or a packet points outside 0xA0000000-
0xBFFFFFFF.

## D187 — The ambient occlusion's denoise passes chosen (2026-11-27, Gustavo)

**Decision:** `native_x_renderer_ao_denoise` (read at startup; `AmbientOcclusion::Settings::denoise_passes`): the
edge-aware denoise's passes, the last included, 1-4; 0 (the default) as before: one with a temporal upscaler, two
without. The passes before the last run XeGTAO's intermediate denoise (its blur amount / 5) and alternate between the
`blur` texture and a second one, `blur2`, made only for three or more; each reads the edges from the occlusion's term
and the occlusion from the pass before. The log's ambient occlusion line names them.

**Why:** Gustavo (2026-11-27), Rock Band 2 at 3440x1440, the occlusion alone (`native_x_renderer_ao_debug`): grain on the
characters' skin and smooth surfaces at High and at Ultra, full resolution too. Without a temporal upscaler (Rock Band
2 has neither DLSS nor FSR 3.1) the noise is the same in every frame (the Hilbert R2 index 0) and only the spatial
denoise removes it: XeGTAO's own "high" denoise is three passes.

Two more, read at startup too: `native_x_renderer_ao_denoise_blur` (XeGTAO's denoise blur beta, the weight of the
pixel itself against its eight neighbors', 1.2 by default, a fifth of it before the last pass: lower blurs more) and
`native_x_renderer_ao_noise_moves` (false: the noise's index changes every frame without a temporal upscaler too, as
with one; at Rock Band 2's 160 FPS the eye may average the grain away, or see it shimmer).

**Cost, on paper:** a pass is one compute dispatch at the working size (at full resolution 3440x1440, 5 megapixels:
two pixels a thread, six texture gathers each), far less than the occlusion pass itself; roughly 0.05-0.15 ms each on a
recent GPU at that size, a quarter of it at half resolution. Plus a 4-byte working texture (20 MB at 3440x1440 full)
for three or more.

**Limits:** each pass is a 3x3 bilateral step: four passes reach about four pixels, smoothing the grain and softening
the occlusion's finest detail a little; the edges keep silhouettes apart. Temporal accumulation without an upscaler
(the noise varied by frame and blended with a reprojected history) is not done: it would need motion vectors or depth
reprojection to avoid ghosting on moving characters.

**Revisit if:** grain remains at four passes (then a wider kernel or temporal accumulation), or a game with a temporal
upscaler wants more than one pass.

## D188 — The ambient occlusion spares the light of translucent draws (2026-11-27, Gustavo)

**Decision:** `native_x_renderer_ao_spare_translucent` (read at startup, true; `AmbientOcclusion::Settings::
spare_translucent`). The occlusion is still computed at the view's end (D178), from its whole depth, but it darkens only
each surface's own share of the light:
- A translucent draw (`DrawIsTranslucent`: depth tested, none written, RT0 written and blended) into the view's targets,
  the view's first or the first after a depth-writing draw, records `CopySurfaces` before it: a compute pass at the
  occlusion's working size writes, for each working pixel, the mean color of its 2x2 and the sum of its four raw depths
  where the depth changed since the last copy (everywhere at the first). So each surface keeps its color from before
  any translucent draw over it: the crowd's from before its light beams, the band's (drawn later) from before the haze
  in front of it. At most 32 copies a view.
- The last denoise pass (FINAL_APPLY): where the depth is still the copy's, `multiplier = 1 - share x (1 -
  multiplier)`, `share` = the copy's luminance over the pixel's now (clamped 0-1): additive light over a surface is not
  darkened; a darker translucent layer leaves the multiplier as it was. Elsewhere (a solid draw after the last copy)
  the multiplier as before. The bright guard and the composite unchanged.
- The log's ambient occlusion line counts the copies.

**Why:** Gustavo (2026-11-27), GH Van Halen with Rock Band 2's settings (D187): "cuando hay mucha iluminación se ve como
quemada la imagen". With the occlusion alone in view, a temporary F8 switch (on / the left half only / the multiplier
alone / off) and his screenshots: the stage's light beams and haze write no depth, so the occlusion of what is behind
them (the crowd, the monitors, the band) darkened the light itself: the crowd's silhouettes printed on a yellow beam.
Neither the strength nor the bright guard (0.5; a guard on the brightest channel was tried) helped.

Two tries first, in his song: the occlusion applied before the view's first translucent draw spared the crowd, but in
that game 15-30 solid draws a frame come after it (the band, the mic stands): they lost their occlusion and contact
shadows. One copy at the first translucent draw, the occlusion at the end: the crowd right, the band still darkened under
the haze in front of it. Copying again after each run of solid draws gave each surface its own copy.

**Results** (GH Van Halen, a song at 3440x1440 / 160 FPS, Ultra at half resolution, RTX 4070 Ti): 2-3 copies a view
(`ghvanhalen_121.log`), none in the menus; 159-160 FPS as before; Gustavo: "Creo que ya por fin se ve bien!" (the crowd
under the beams and the band under the haze as without the occlusion there, contact shadows kept).

**Limits:** a translucent draw that tests no depth (a full-screen haze quad) is not seen and stays darkened; a pixel whose
2x2 had a solid draw after the copy takes the occlusion whole (silhouettes, at half resolution); a translucent layer
between two solid ones over the same pixel is darkened with the nearer one; each copy breaks the render pass. With
D159's split render the first frame's copies are not carried into the second.

**Revisit if:** a game draws its solid scene with blending and no depth write (it would be spared too), or the copies
cost more than measured in a game with many runs of translucent draws.

## D189 — The pipeline list's shader scan looks at every byte (2026-11-28, Gustavo)

**Decision:** `GameShaders::Scan` (`src/pipeline_list.cpp`) looks for an XDK shader container at every byte of a buffer
the game's files give it, not only at dword offsets, and asks the container's header size to be a multiple of 4
instead of its microcode section to sit on a dword of the buffer. The section is copied out (`memcpy` into a
`std::vector<uint32_t>`), so its alignment in the buffer never mattered.

**Why:** Harmonix packs its shader file (`./xbox_shaders` in the ARK) as groups of entries, each an 8-byte key (Rock
Band 2: 4 bytes) then each container after its int32 size, so the containers fall on any byte. The dword scan found
7,296 of The Beatles: Rock Band's 11,382 containers (2,374 of its 4,358 programs; most of the post-processing's pixel
shaders missing from its pipeline list) and 4,142 of Rock Band 2's 4,478 (1,290 of 1,458 programs: likely its list's
"shaders not in the game's files"). A simulation of both scans over the two files: the byte scan finds exactly the
files' containers (11,382 and 4,478, the counts of a parse of the format), no false container. The Beatles' first
profile handed its file over at its four byte offsets instead: a game-side workaround for a library assumption.

**Cost:** four times the magic checks per buffer (15 MB: well under 0.1 s at the tool mode's start). A false container
needs 23 bits of magic, plausible sizes and a section inside the buffer; one would only add a candidate no draw uses.

**Revisit if:** a game's archives hold large uncompressed data where a false container shows up in the counts.

## D190 — A lost device says why: VK_EXT_device_fault (2026-11-28, Gustavo)

**Decision:** where the GPU has `VK_EXT_device_fault` with its `deviceFault` feature (asked through the loader before
the device is made, as D132's extensions: `DeviceFaultSupported`), the device is created with it, chained after the
pipeline library's features when both are on. When the renderer sees DiligentCore's queue fall behind while frames
complete (its existing check: the device is probably lost), `Device::ReportDeviceFault` logs what the driver says:
its description, each address record (a read, write or execution through an invalid pointer, or the instruction
pointer, with its precision) and each vendor record (its description, code and data). The startup log says whether
the reports are on.

**Why:** The Beatles: Rock Band lost its Vulkan device once at a song's load (3440x1440, render scale 2.69 x 2.0,
160 FPS, ultrawide): the picture froze while the game went on. DiligentCore reports no Vulkan error in release builds
and the library only saw the queue stop; ten runs with the same options did not reproduce it. A player's next log will
tell a page fault (a resource freed while in use) from a hang and where.

**Cost:** none while the device lives (the extension only records); the check is the existing one every 600 frames.

**Revisit if:** a driver fails a device created with the extension (then ask for it only on request).

## D191 — No ambient occlusion on a view whose depth only blended draws wrote (2026-12-04, Gustavo)

**Decision:** the ambient occlusion (D178) is applied only to a view in which at least one solid draw wrote the view's
depth: a draw into the view's depth target, writing depth, whose first color target is not blended (the guest's
`RB_BLENDCONTROL` other than One, Zero, Add; a draw writing no color, a depth pass, counts as solid; D69's host blend
for alpha to coverage does not count, the guest's state decides). `DrawBlendsRt0` (draw.cpp; `DrawIsTranslucent` uses
it). The flag starts false at each view (D119's start from the draws, `BeginView` with hooks); a view over two frames
(D159) carries its first frame's into the second, also when the view is taken up at the copy. A view without a solid
draw is counted in the log's ambient occlusion line ("N without a solid surface: D191") and left as drawn.

**Why:** Gustavo (2026-12-04), The Beatles: Rock Band's main menu with the occlusion at any quality: a dark box behind
the drummer's silhouette, gone with it off. A RenderDoc capture (TBRBRecomp `local_docs/08-ao-menu-cards.md`): the menu
is a 3D view of flat cards (the band's silhouettes, the hills, the clouds), every depth-writing draw blended
(SrcAlpha, InvSrcAlpha) and writing depth over its whole rectangle, transparent parts included. The drummer's card lies
at 55.35 units, the cards beside it at 49.65: within the radius (18), the occlusion saw a recessed panel and darkened it
(multiplier 0.57-0.88), most at its edges. On the console that depth is never seen. Cards are no surfaces to occlude
one another; a game's solid scene always has some draw without a blend.

**Results** (The Beatles: Rock Band, 1600x900, Low at half resolution): the main menu and the title 552-600 of 600
views without a solid surface, the menu as with the occlusion off; Hello Goodbye's venue applied 600 of 600, 0 without
one.

**Limits:** a view that mixes cards and solid geometry still takes the cards' depth (the cards then occlude what is
behind them within the radius); a game drawing its whole solid scene with a blend (alpha 1) would lose the occlusion.

**Revisit if:** a game's 3D scene loses its occlusion (the log's count where a scene is drawn), or cards in a scene
with solid geometry show the same boxes (then their depth kept out of the occlusion per draw).

## D192 — Occlusion queries answered per use through Query GetData, for a game that reuses query objects (2026-12-04, Gustavo)

**Decision:** for a profile with `queries_answered_per_use` (`native_x_renderer_queries_per_use`, on by default, only
for such a profile), each `Issue(END)` of an occlusion query is a use, numbered on the game's thread (`CaptureQuery`);
the number goes with the command to the host query (`OcclusionQueries::End(..., use)`), and the count that arrives is
kept by use (the last 4,096). A hook on Query GetData (`Call::kQueryGetData`: its arguments at the call, its answer at
the return) answers for the query's last use:
- a use of a frame already presented (the game's frame count, `OnFrameEnd`): its own count (S_OK, the count written to
  `data` in 32 or 64 bits) once it has arrived. Until then the game's thread asks the renderer's thread (its poller,
  D86, woken) to collect for it; that thread waits for the frames presented so far to finish on the GPU
  (`Device::WaitForFrame`). After `native_x_renderer_query_wait_ms` (4 ms) the answer is S_FALSE, "not ready", which
  is what the console's GPU answers while the query is unfinished. A use that got no host query (over the frame's
  budget, D62, or dropped) is "not ready" too. Without a renderer thread the game's thread collects itself.
- a use of the frame not presented yet: the command processor's answer is left (D32).
The log says it at the start and every 600 frames ("Query GetData per use (D192): ... at once, ... after waiting, ...
not ready, ... left ...; waits, ms in all, the longest").

**Why:** Gustavo (2026-12-04), The Beatles: Rock Band with NativeXRenderer only: in the Ed Sullivan Theater the
balcony's lights had a glow that came and went from frame to frame. The engine's flares (Milo's RndFlare, TBRBRecomp
`src/native_x_renderer_tbrb.cpp`): after the 3D scene, each frame reads last frame's results (Query GetData), then
draws each flare's point and rectangle inside new queries. The query ids come from a ring of 256, each with two query
objects for the frame's parity: 512 objects, a new one for each test. D32 answers an end event with the latest count
that arrived for its sample count address. The host is one or two frames behind, and the ring has moved on, so that
count was another flare's (or another frame's): each flare took another's visibility, and the glows blinked. D67's
"revisit if" foresaw this: answers must come from the same use.

**Results** (The Beatles: Rock Band, I Want To Hold Your Hand with autoplay, 1600x900):
- 60 FPS (`tbrb_058`): 0 "not ready" and 0 left in every 600-frame window; with flares on screen 66-600 waits a
  window, the longest 1.11 ms (0.1-0.3 ms on average); frame interval 16.67 ms. The balcony's glows are even and stay
  the same from shot to shot.
- 160 FPS (`tbrb_059`): 0 "not ready", 0 left; the longest wait 1.16 ms (387 in a window, 0.79 ms each); frame
  interval 6.26 ms on average, 7.86 ms at most, as in the windows without flares. No frame lost.
- The Xenos path (D3D12) at the same moment of the song (autoplay repeats it: the same score, 21,427): the balcony's
  bulbs are smaller with less glow; the spotlights' large glows show on both. That path measures each query by
  waiting for the GPU on the command processor's thread at the end event (`EndGuestOcclusionQuery`), and runs at 57-58
  FPS there. Which look the console has was not compared (no footage of the hardware); not changed.
- Gustavo at 3440x1440, 160 FPS, ultrawide: several songs, the glows steady.

**Limits:** the wait is on the game's thread (up to about 1 ms in a frame with flares); a game that reads a query in
the frame that issued it keeps D32's answer; the counts are the guest's pixels (the host's divided by the render
scale) where the game draws to 2x MSAA targets: if the console's counter counts samples there, these counts are half
of its counts.

**Revisit if:** the log counts "not ready" answers (the GPU more than 4 ms behind: the game keeps a flare's last
result); another game reads its queries a frame later from objects it reuses (its profile turns this on); footage of
the console shows the glows' size.

## D193 — With D192, each occlusion query's end submits the frame's commands so far (2026-12-04, Gustavo)

**Decision:** with D192's answers per use, the end of each query use (`ExecuteQuery`, `flags & 1`, a use number)
ends the query and then flushes the immediate context (`IDeviceContext::Flush`): the frame's commands up to there go
to the GPU, which measures the query while the game goes on with the frame. DiligentCore's Flush leaves the next
command buffer without bindings, so the draw path is told (`DrawPath::TargetsChanged`, as D171's mid-frame readback
does) and the next draw binds its targets, viewport and resources again. `CollectQueryUse` no longer waits for the
presented frames to finish (`Device::WaitForFrame`) when the use was submitted: it collects until the use's count comes
or the wait's limit (`native_x_renderer_query_wait_ms`) passes. `native_x_renderer_query_submit` (true) turns it off:
the frame's commands then go at its Present, as before. The log says it at the start ("each query's end submits the
commands so far (D193)") and counts the submissions in D192's stats line ("... submissions at query ends (D193)").

**Why:** D192 was released to testers (The Beatles: Rock Band 0.0.1). A tester on a Radeon RX 570 (1920x1080, render
scale 1.5, 60 FPS) still saw the flares blink. The tester's log: in the windows with flares 56 of 192 answers "not
ready" (29 %), 70 of 828 (8 %), 322 of 2,710 (12 %), waits up to 5.00 ms; the frame interval 16.67 ms and the renderer
not waiting for the GPU at all. The GPU had time for the frame; the queries were late. The renderer submits a frame's
commands at its Present, so the GPU starts measuring frame N-1's queries only when N-1 is presented, and finishes them
after the frame's other work; the game asks for them part way through frame N, after its own 3D scene. On the RTX
4070 Ti that is about 1 ms; on a slower GPU it passes D192's 4 ms, and "not ready" keeps a flare's previous result,
which blinks.

**Results** (The Beatles: Rock Band, the RTX 4070 Ti made as slow as a smaller GPU: render scale 4, 5120x2880, ambient
occlusion ultra at full resolution, 60 FPS; the GPU 8.5-8.8 ms a frame):
- D193 off (`tbrb_070`): 389 of 724, 939 of 1,120, 506 of 822 and 321 of 990 answers "not ready" in the windows with
  flares, the game's thread waiting up to 7.14 ms at a time (1.6-4.2 s a window).
- D193 on, the same route (`tbrb_071`): 1 "not ready" of 688 in the first window with flares, then 0 in every window
  (one wait of 0.09 ms in all).
- D193 on, I Want To Hold Your Hand (`tbrb_072`): 0 "not ready" and 0 waits in every window; up to 7,814 submissions
  in a window (13 a frame); frame interval 16.67 ms, at most 17.6-18.2 ms; the renderer's work 1.28-1.64 ms a frame
  (1.30-1.62 ms without D193). The balcony's glows even from shot to shot.
- 160 FPS without the added load, windowed (`tbrb_073`): 3-26 submissions a frame where the flares are. That run had
  frames of 18-22 ms throughout, also in the menus and in the song's windows without queries (Gustavo: the window's own
  stutters, not this change); in the windows with flares 1-23 % "not ready". Not compared with D193 off in the same
  conditions; D192 alone at 160 FPS without those stutters (`tbrb_059`) had 0.

**Limits:** one submission per query end (TBRB's venues: up to 26 a frame), each a queue submit with its fence; the
draws after a submission bind their state again. A GPU that cannot finish a frame in the frame's time is still behind
by more than the wait's limit: "not ready" then, as before.

**Revisit if:** the renderer's work grows with the submissions (then one submission per run of queries, at the first
draw after them); a tester's log still counts "not ready" with a frame interval at the target.

## D194 — A query's count is not rounded to 0 at the game's resolution (2026-12-04, Gustavo)

**Decision:** an occlusion query's host count is divided by the render scale's area (D32, D37) and rounded; a count
that was not 0 on the host is now at least 1 (`OcclusionQueries::Collect`). A query that saw something still says
so to the game, whatever the scale. No cvar: it changes only counts that rounded to 0.

**Why:** with D193 the tester's Radeon RX 570 answered every flare query in time (0 "not ready" in every window of
release 0.0.2), and the glows still blinked. The tester plays at 1920x1080, render scale 1.5. The Beatles: Rock
Band's flare tests a one-pixel point at the light (its "visible" flag is count != 0) and a rectangle (how much
glow). On the host the point is 1.5 x 1.5 pixels; whether that square covers one or two pixel centers on each axis
depends on where it falls, so it covers 1, 2 or 4 host pixels. One pixel is 1 / 2.25 = 0.44, rounded to 0: "hidden",
for a light in plain view, flipping as the camera moves. The same at any scale from about 1.42 (1 / s^2 < 0.5) to 2;
1.25 (1600x900) gives 0.64, rounded to 1, and 2.0 or more covers at least four pixels. 1920x1080 is in that range.

**Results** (I Want To Hold Your Hand, autoplay, 60 FPS, RTX 4070 Ti; a temporary probe, not kept: per frame the
answers in order, a point test's "toggle" when it goes between 0 and not 0 from one frame to the next):
- Scale 1.25 (1600x900, `tbrb_075`): 0-65 toggles a 300-frame window (160 in seven windows), 16 % of the point
  tests 0.
- Scale 1.5 (1920x1080, `tbrb_076`), before: 79-1,132 toggles a window (2,410 in seven), 39 % 0; in one frame,
  lights with their whole rectangle in view (16,040 and 16,384 of it) had their point at 0.
- Scale 1.5 with D194 (`tbrb_077`): 0-73 toggles a window (150 in six), 15 % 0, as at 1.25.

**Limits:** at a high scale a sliver of a test seen on the host (one of many host pixels) is now "seen" where the
console's one sample may not have been; the count is then 1, the smallest the game can get.

**Revisit if:** a game reads small counts as an amount (not just 0 or not 0) and the 1 shows; a test still flips at
a scale this does not cover.

## D195 — A Xenos graphics driver of its own on SDK 0.13 (2026-12-07, Gustavo)

**Decision:** with the ReXGlue SDK 0.13 NativeXRenderer is a Xenos graphics driver of its own, `gpu.driver = native`,
served by a module of the game's executable (`src/driver.cpp`), as the SDK's null driver is: a subclass of the
SDK's `XenosGraphicsDriverBase` and of its `CommandProcessor`. No fallback to the Xenos path: if the renderer cannot
start, the title's launch fails with a message, and the launcher offers the Xenos path (Gustavo's choice). D56's
fallback at run time is gone.

**Why:** SDK 0.13 removed the old SDK's hooks into its GPU plugin (`rex/system/interfaces/graphics.h`, the recomp
branch's changes 26-29, 31, 33 and 88), made its command processor, shared memory, primitive processor, texture cache
and shader translator private sources of a static `rexgpu-xenos-base`, and gives guest physical memory and its write
watch only to a graphics driver (`AttachTitle`). A library beside the SDK's driver could no longer build its guest
memory, primitives or textures. A driver of its own is the SDK's own extension model: no public interface of the
SDK changes. The game's side (its profile and hooks) is unchanged.

**How:**
- The command processor runs the guest's packets for synchronization only (no host draws, copies or swaps; its
  shaders cheap, as the null driver's) and answers what the renderer asked of the old `IGraphicsSystem`
  (`src/gpu_hooks.h`, `GpuHooks`): the draws it executes (`IssueDraw`, for the observer), the occlusion queries
  (`ExecutePacketType3_EVENT_WRITE_ZPD`, D32/D192), the signal gate and its submission tags (the SDK's
  `OnGuestSignal` and `TagSubmission`, its feat/sdk-0.13 change for 31 and 88: D71, D142), the swaps it executes
  (`IssueSwap`, D86) and the display gamma ramp (`OnGammaRamp*ValueWritten`, D36).
- The driver keeps the window's handle (`SetSurface`; no SDK presenter), and at `AttachTitle` takes the guest's
  memory (`internal::Guest()`: the memory, its write watch, its 512 MB through `GetWritablePhysicalSpan`, the driver's
  `gpu.xenos` settings) and starts the trace, the observer and the renderer, which presents through its own swap chain.
- The SDK's ImGui overlays (the quit prompt, dialogs, achievements) reach the driver's `RenderOverlays` on the SDK's
  present thread; `Overlay::Record` turns them into its drawer's calls through the SDK's `ImGuiOverlay` and the renderer
  draws the latest record over its next frame (D75's record, fed another way).
- The settings: the 77 cvars are `native_x_renderer.*` settings of one owner (`src/settings.h`), their old flat names
  aliases; `native_x_renderer.enabled` (the old `native_x_renderer`) makes the game choose `gpu.driver = native`. The
  SDK's settings the renderer read are the driver's (`gpu.xenos.occlusion_query_enable`, `gpu.anisotropic_override`,
  `gpu.adapter`). The trace's and the observer's keys (F9, F10) come from the window's key events.
- The SDK's sources: `rexgpu-xenos-base` linked (`REX_GPU_XENOS_STATIC`), the SPIR-V translator compiled here
  (`native_x_renderer_sdk`); `src/sdk.h` names SDK 0.13's types as the sources expected (`rg::`, the registers' old
  constants). The SDK branch adds what the renderer needs inside its private code: `RequestRanges` without the lock
  (change 84), `SkipNextIndexRequest` (116), the translator's dynamic resolution scale (73), the texture cache's resolve
  hook (140).
- The tool modes (D129: preparing the pipelines, the pipeline list) run from the game's app: with one asked for, its
  `GetRequirements` asks for no window, sound, controller or GPU, and its `OnInit` runs it.

**Results** (The Beatles: Rock Band, RTX 4070 Ti, 1280x720 window, 160 FPS): the title, the attract mode and a song
(autoplay, Sgt. Pepper's venue) drawn by NativeXRenderer at 153-159 FPS; the quit prompt drawn over its frame; no
error in the log.

**Revisit if:** the SDK exposes a public way to extend a Xenos driver; a game needs the Xenos path when the renderer
cannot start (the fallback would be a second driver chosen by the app).

## D196 — The title's end lets go of the guest's memory: closing the game no longer hangs (2026-12-07, Gustavo)

**Decision:** the native driver's `DetachTitle` stops the renderer's thread and destroys its draw path before the
command processor stops (`internal::Stop`, `renderer::DetachTitle`), then forgets the guest's memory and its watch.
The device and its swap chain stay until the process ends, as before.

**Why:** with D195 every normal close hung: the window's close, Alt+F4 or the quit prompt's A, at the title or in a
song (Gustavo's run: "not responding", closed by Windows after 15 s; reproduced, the main thread's stack in
`TitleContext::Detach`). SDK 0.13's unload waits until every write listener a driver took from the title's context
is released, and the draw path held three: the guest memory's mirror (the SDK's `SharedMemory`), the primitive
processor (the SDK's `PrimitiveProcessor`) and the resolved textures' watch (D70). They lived until the process's
static destructors. The old SDK did not wait for them. My D195 tests always killed the process.

**How:** the renderer's thread stops after the command it runs (`CommandQueue::Stop`, the one at exit before); the
command processor's gate waits return once it has stopped, and its poller no longer reads the command processor's
swap counts (`g_graphics` cleared). The hooks report nothing more (`g_hooks_active` off). The Beatles: Rock Band
(windowed, NativeXRenderer): the window closed in a song exits in 0.5 s, at the title in 2.6 s, the quit prompt's A
in 0.3 s, each with exit code 0, no crash.

**Revisit if:** a title is launched again in the same process (the app's "Restart" after a title exit): `AttachTitle`
would start a second renderer on the same window.

## D197 — NVIDIA's present method for the game's executable, written by the renderer (2026-12-07, Gustavo)

**Decision:** `native_x_renderer.nvidia_present_method` ("native", "dxgi", "auto"; empty, the library's default, leaves
the driver alone) is written into NVIDIA's driver profile of the running executable ("Vulkan/OpenGL present method",
NVAPI DRS setting 0x20D690F8) before the Vulkan instance is made (`src/nvidia_profile.cpp`, from `Device::Create`): the
profile that holds the executable, or a new one named after it ("<exe> (NativeXRenderer)"); written and saved only when
the value differs, so a second start only reads it. A game sets its own (The Beatles: Rock Band: "native").

**Why:** with the driver's "Auto", NVIDIA presents a Vulkan swap chain through a DXGI swap chain while the window may go
to the display without the compositor, and natively once it loses that (Alt+Tab, a window over it), for the rest of the
run (RTSS's shared memory read every 200 ms: D3D12 at the start, Vulkan after the first Alt+Tab, still Vulkan 12 s
after coming back, in a 1280x720 window and borderless at 3440x1440; no swap chain recreated). Overlays name the API of
the present they hooked, so players saw D3D12 and then Vulkan for the same renderer (Gustavo: "Puede prestarse a
confusiones ... si al hacer alt tab no regresa a DXGI entonces que caso tiene?"). The frame pacing was the same both
ways: borderless at 3440x1440 with FIFO, the title, in front: DXGI 99th percentile 7.11-7.21 ms and 1 % low 138.7-141.0
FPS, native 7.10-7.24 ms and 137.0-140.8 FPS. Present-to-display latency not measured (no PresentMon on that PC).

**How:** NVAPI through `nvapi_QueryInterface` and the function IDs of NVIDIA's public NVAPI SDK (`nvapi_interface.h`),
the DRS structures at version 1 (`NVDRS_SETTING_V1`, `NVDRS_PROFILE_V1`, `NVDRS_APPLICATION_V1`). Saving needs no
administrator. Without NVIDIA's driver (no `nvapi64.dll`, or its initialization failing) nothing happens. Checked: the
profile deleted, a start in borderless: "set to prefer native (was not set)", RTSS's Vulkan from the first frame of
that same run and after two Alt+Tabs; the next start only reads it.

**Revisit if:** a measurement shows DXGI's layered present doing better for a game (latency, VRR); a player wants the
driver's own choice (the game's setting empty leaves the last value written: "auto" writes the driver's).

## D198 — Versions, tags and two lines: `main` and `0.11.x` (2026-12-08, Gustavo)

**Decision:** NativeXRenderer is released as tagged versions `vMAJOR.MINOR.PATCH`, with a `CHANGELOG.md`.
- `MAJOR.MINOR` is the interface a game uses: the headers in `include/native_x_renderer/` and the `native_x_renderer.*`
  settings. It continues the number `kVersionMinor` has carried since Phase 0, which went up when that interface
  changed: 0.11 at D181.
- `PATCH` is a release a game takes without changing its side.
- The number lives in `include/native_x_renderer/version.h`. The CMake reads it (`NATIVE_X_RENDERER_VERSION`, for the
  game's CMake), and `Describe()`, the game's startup log line, names it with the commit (`git describe` when the build
  is configured).
- Two lines:
  - `main` is the ReXGlue SDK 0.13's line, **0.12** (D195 changed the game's side, and the number had not gone up).
    `main` moved from D188 to D197.
  - `0.11.x` is the line of the SDK's `recomp` branch: **0.11.0** is `ghmetal` at D194.
- New work goes to `main`. A fix is cherry-picked to `0.11.x` as a `PATCH` release while a game on that line needs it.
- Pull requests target `main`, no longer `ghmetal`.

**Why:** other projects started to build with NativeXRenderer (Battlefield 1943 Reborn, a copy of the library inside
its repository with its own changes; SSARecomp-Android, a checkout through a fork). Problems came with that:
- `main`, the branch a new user clones, was D188, while the work went to `ghmetal` and `feat/sdk-0.13`.
- `Describe()`'s text was written by hand, and said 0.10 on `ghmetal` with `kVersionMinor` 11.
- A copy that numbers its own decisions after this log's (Battlefield's D189 to D262 are its own) makes "Dn" an
  ambiguous reference.

A version and a commit in the log say which NativeXRenderer a report is about. The games pin commits, not a branch
(none of their `.gitmodules` names one), so moving the branches changes no game.

**How:** `version.h` (the numbers, `NATIVE_X_RENDERER_VERSION_STRING`); `kVersionPatch` and `kVersionString` beside
`kVersionMajor`/`kVersionMinor`; the CMake parses `version.h` and passes the revision to `src/native_x_renderer.cpp`
only, so a new commit rebuilds one file. `ghmetal` and the feature branches already in `main` stay on the remote until
Gustavo removes them.

**Revisit if:** the games move to SDK 0.13 and nothing needs `0.11.x`; the interface is declared stable (1.0).

## D199 — The public interface written down; CONTRIBUTING and GitHub templates (2026-12-08, Gustavo)

**Decision:** `docs/public-interface.md` says what a game, a launcher or another project may depend on. D198's
"interface" is exactly that, so `MINOR` goes up when it changes:
- **The headers:**
  - everything in `namespace native_x_renderer`;
  - `NATIVE_X_RENDERER_HOOK`;
  - the call names (not the `Call` enum's values);
  - the version macros.
- **The profile's structures.** New fields come with a default that keeps the old behavior, and are set by name.
- **The settings,** in five groups:
  - public: the player options (24), the game choices (23), the tool modes (3);
  - internal switches (14): the old path's switch may go in a release that removes the old path, noted in the
    changelog;
  - diagnostics (14): they may change in any release.

The interface is source compatibility only: there is no binary interface, and the library is built with the game.

`CONTRIBUTING.md` explains how to report a problem and send a change:
- the startup line, the game, the GPU and driver, whether the Xenos path shows the same problem, the log;
- the rules a change keeps;
- `D-next` entries, a line under `## Unreleased` in `CHANGELOG.md`, what to test;
- what a project with its own copy should do;
- the release steps.

GitHub forms for bug reports, integration help and feature requests, and a pull request template. Blank issues are off,
and the Discord server and the integration guide are offered instead.

**Why:** D198 promised `MINOR` for "the native_x_renderer.* settings", 78 of them. Holding all of them would forbid
removing a switch kept only to compare an old path, and would cover the trace's and the observer's knobs. A project
outside could not tell which settings it may ship in its configuration. Reports from other projects (Phase 8) need the
startup line, the line and the Xenos comparison to be actionable.

**How:** the five groups list every setting of `src/settings.h`, each once; a check script compared them while writing.
A new setting is listed in the same pull request. Two stale comments that named `Initialize()` (gone in 0.12) were
corrected in `native_x_renderer.h` and `hooks.h`. The README's Contributing section is a summary that points to
`CONTRIBUTING.md`.

**Revisit if:** a game ships an internal switch or a diagnostic in its configuration for a reason (move it to a public
group); the interface is declared stable (1.0).

## D200 — The observer on SDK 0.13: each executed draw's packet address (2026-12-08, Gustavo)

**Decision:** the driver's `IssueDraw` gives the observer the guest physical address of the draw's type-3 packet
(`GpuDrawInfo::packet_address`), from the SDK fork's new `CommandProcessor::packet_address()` (its change 143).

**Why:** the observer matches each draw the command processor executes with the D3D call that wrote it, by the packet's
address within the ring (`OnGpuDraw`: the window of addresses each call wrote, the indirect buffers apart). On the old
SDK the draw observer of the recomp branch (its change 26) passed that address. D195's driver filled the rest of
`GpuDrawInfo` but not the address: it stayed 0, below the ring, and every draw was taken for another buffer's and not
counted. The observer then said "GPU draw packets of the verified frames 0 ... 0 of 0 draw calls fully match" while the
game drew, and recomp-tools' Test-Games counted that as a match (The Beatles: Rock Band's first screen, 4 draws: "OK
0/0"). The other games are about to move to SDK 0.13, and the observer is how each one's draws are checked.

**How:** the SDK keeps the address of the buffer whose packets run (the primary ring, or an indirect buffer, restored
after it) and computes each type-3 header's from the reader's offset. Checked in The Beatles: Rock Band: 4 of 4 at the
first screen, 34 of 34 at the title (100 %, as on the old branch, 2026-11-28). Test-Games now fails a run whose observer
compared no draw while the game made draw calls.

**Revisit if:** the SDK exposes the executed packet's address another way.

## D-next — The ambient occlusion's copies also before blended draws that test no depth (2026-12-02, Gustavo)

**Decision:** `native_x_renderer_ao_spare_untested` (read at startup, false; `AmbientOcclusion::Settings::
spare_untested`). With D188 on, a blended draw into the view's color that writes no depth and tests none (its test off,
or always passing, which the SDK's `GetNormalizedDepthControl` takes as off), with the view's depth target or none bound,
is a run of translucent draws as D188's: the view's surfaces are copied before it when a depth-writing draw came since
the last copy (`DrawIsTranslucent(regs, true)`). The final pass is D188's. With the setting off such draws are only
counted: the log's ambient occlusion line says how many copies were taken before one, and how many came after a
depth-writing draw with no copy before them.

**Why:** Gustavo (2026-12-02), GH Warriors of Rock with GH Van Halen's venues at 3440x1440: the characters' contact
shadows and creases printed on the stage's coloured light over them (an orange and a yellow wash over the whole screen
in close-ups), as in GH Van Halen before D188, which the same library fixed there. D188's own limit: "a translucent
draw that tests no depth is not seen and stays darkened". GH Warriors of Rock draws its light effects after the band
(the band's frame of its split render, D159), and its session `ghwor_955` took 1.1 copies a view in its songs (97 of
129 windows exactly one) where the same venues at 1280x720 took 3-10 (`ghwor_943`-`958`): the band's surfaces had no
copy, so they kept the whole occlusion under the light drawn over them. GH Warriors of Rock's `local_docs/103`.

**Results:** to be measured (GH Warriors of Rock's `local_docs/103`, the test): the copies' count with the setting off
and on in the same venue, the band under the light in a close-up, the frame time.

**Limits:** D188's. A darkening draw that tests no depth (a fade, a multiply) is copied before and spared nothing (its
share is 1). A blended draw that tests no depth and is not light (a 2D panel inside the view) is taken as light over the
surfaces it covers. Each copy breaks the render pass.

**Revisit if:** a game draws opaque-looking passes with blending and no depth test inside its view (they would be
spared as light), or the copies cost more than measured.

## D-next-3 — Resolves into 3D textures (2026-12-03, Gustavo)

**Decision:** a resolve whose destination texture is 3D (`ExecuteResolve`, the fetch constant's dimension 2) writes one
depth slice of a host 3D texture: the size from the 3D encoding (11 bits of width, 11 of height, 10 of depth), the
slice the call's `DestSliceOrFace`, at scale 1 (`ResolvedTextures::GetOrCreate(..., volume)`,
`ResolvedTexture::volume`, `VolumeView`, `SliceView`'s depth slice, `FindNewestVolume`). A fetch of a 3D texture
(`Textures::FindView`, the 3D slot) takes the newest such texture at its address, its swizzle from the host format as
the other resolves'. DiligentCore patch 0015: a render target view of a 3D texture's depth slice is a 2D array view
whose layers are the image's slices; DiligentCore took layer 0 for a 3D texture, so every slice's view wrote slice 0.
1D destinations are still skipped.

**Why:** Gustavo (2026-12-03), GH Warriors of Rock with GH Metallica's venues: no light beams where GH Metallica shows
them, which the Xenos path drew. GH Warriors of Rock's housings with `smoke` (bit 0x04 of the snapshot's record) are
drawn with a shader that multiplies by a 32x32x16 light volume; the engine's LightVolume stage (`sub_825F0CE0`) draws
each slice into a 32x32 surface and resolves it into the volume, slice by slice (`r9` the loop's index). The resolves
were skipped ("resolve to a texture of dimension 2: not supported yet", 26 skipped a frame in Meadowlands), the volume
stayed the guest's zeros and the cones drew nothing (a RenderDoc capture: the cones' draws changed no pixel). WoR's own
venues have such housings too (147 `volume2dsoftedge` with `smokeeffect true` in nine zones). GH Warriors of Rock's
`local_docs/104` "The beams, the fog and the darkness".

**Results:** Meadowlands (`ghwor_1074`, `ghwor_frame14043`): the 16 resolves a frame done (10 skipped a frame, were 26),
the volume's 16 slices filled, the floor spots' and the rig's beams drawn as on the Xenos path; 0 errors.

**Limits:** the volume is a texture of its own, not the guest's memory: a CPU read of it reads zeros (none seen). A
resolve into a 3D texture through a reduced or shadow source follows the copy's usual scaling.

**Revisit if:** a game reads a 3D resolve on the CPU, or resolves into a 3D texture's other mips.

## D-next-4 — The record thread drained and stopped when the title ends (2026-12-09, Gustavo)

**Decision:** `renderer::DetachTitle`, once the command queue's thread has stopped (`g_queue.Stop()`: nothing is queued
after it), stops the record thread (`RecordQueue::SetThreaded(false)`: what was queued runs, then the thread is joined)
and runs any delayed operations (`SetDelay(0)`), before the draw is let go (`g_draw.reset()`). An operation pushed after
it runs where it is pushed. With the record thread off it changes nothing.

**Why:** Gustavo (2026-12-09), GH Warriors of Rock (the record thread on by default) closed with Alt+F4 inside a song:
the launcher reported exit code 0xC0000005. The dump: the process's static destructors ran on the main thread, and
`g_device`'s (`~Device` -> `~RecordQueue` -> `SetThreaded(false)`) waited for the record thread, which was still running
a queued resolve's `Blitter::Copy` through a texture view already gone: `g_targets`, `g_resolved` and `g_blit` are
declared after `g_device`, so they are destroyed before it. Nothing stopped the record thread before the exit; the
renderer's and the command processor's threads had already ended (D196's DetachTitle). A close at a menu, with nothing
queued, exited cleanly. The process kill the tools use (`Game.ps1 stop`) never runs the destructors, so the runs never
showed it.

**Results:** GH Warriors of Rock, closed as Alt+F4 does (`CloseMainWindow`) 4.2 s into Ring Of Fire: 0xC0000005 after
4.2 s before; three closes in a song after it (5, 20 and 40 s in): exit code 0 in 0.5 s each.

**Revisit if:** something pushes record operations after the title ends (it then records on its own thread, at once).

## D-next-5 — The window given to the base class for the display's vertical blank (2026-12-13, Gustavo)

**Symptom:** a player's stutters, at regular intervals, on a fixed refresh 120 Hz display with V-Sync (a test build on
SDK 0.13; none with the builds before). The log said `vblank_follows_display: the timer at 120 Hz, the display 0 Hz`.

**Cause:** on SDK 0.13 the vsync worker (`XenosGraphicsDriverBase`) asks `window_handle_` for its monitor, which only
the base class's `SetSurface` sets. `NativeDriver` overrides it (the base would create the SDK's presenter) and kept the
window to itself, so the game's vertical blank stayed on the timer, a hair off the display's rate: the frames drift
across the display's blank, and D172 leaves a few unshown at each pass.

**Decision:** `NativeDriver::SetSurface` sets `window_handle_`.

**Results:** GH Warriors of Rock on a 160 Hz display: `following the display's vertical blank`; two boots of 45 s with
6.26 ms frames, nothing waited for the GPU and no frame unshown after the loading. One earlier boot, the first after
the build, waited for the GPU in every window (57 frames unshown); not seen again, its cause not known. The player's
display not tried yet.

## D-next-6 — The pipeline a graphics driver crashes on, in the log (2026-12-21, Gustavo)

**Symptom:** a player's Radeon R9 290 (driver 22.6.1, its last; Vulkan 1.2.170): "Compiling shaders" ended before its
end, and the game died as it started, 0xC0000005 in `amdvlk64.dll`. Four crash reports, two of the preparation (D129)
and two of the game: the same address, the same 19 frames of the driver under our call and the same values in the
registers. So not a race between DiligentCore's compile threads: the driver fails on what one pipeline, or a kind of
them, holds. Nothing said which.

**Decision:**
- DiligentCore patch 0016 (`IRenderDeviceVk::SetCreateGraphicsPipelineCallback`): the application makes the device's
  call of `vkCreateGraphicsPipelines`, given its arguments and the pipeline's name, on whatever thread compiles it.
- `src/pipeline_crash.cpp` makes that call inside a structured exception handler (Windows) whose filter logs the
  pipeline, how many were compiled before it and how many others were being compiled, and its fixed state, and lets the
  exception go on: the crash report follows as before. Elsewhere it only makes the call.
- A pipeline's name has its shaders' names (their hashes and modifications) and its targets' formats, so the pipeline
  can be made again from the game's files on another machine.

**Alternatives:** the crash reporter's own callback (one, the SDK's kernel holds it in the game); a file written before
each call, which also outlives a process the driver ends by itself: for when the pipelines found are left out.

**Not decided here:** leaving out such a pipeline, or changing what it holds, once it is known.

**Results:** GH Warriors of Rock on the RTX 4070 Ti, a null read put inside the call for a test (taken out after): the log
names the pipeline, its two shaders and its state, then the same crash report as before, the process ending with
0xC0000005; with pipelines linked from parts (D132) and whole, as on the player's GPU. Without it, the preparation's 2,029
pipelines, 0 failed, either way. The player's next log named it: an alpha-tested caster
of a shadow map, the first pipeline of the list whose pixel shader kills.

## D-next-7 — Pixel shaders that discard compiled without the driver's optimization on AMD's old driver (2026-12-21, Gustavo)

**Symptom:** D-next-6's: AMD's 22.6.1 (Vulkan 1.2.170, the last for its GCN 1 to 3 GPUs) crashes inside
`vkCreateGraphicsPipelines` on a Radeon R9 290, on an alpha-tested shadow caster.

**Cause:** the driver's optimizer. Reproduced without the GPU: AMD's driver has a null device mode for offline compilation
(`AMDVLK_NULL_GPU`), and Radeon GPU Analyzer 2.4.2 ships that driver's version (9.2.10.179). Given GH Warriors of Rock's
2,040 pipelines for `HAWAII:gfx702`, 163 crash with the player's fault and register values, whatever they write and
with whatever vertex shader: 21 pixel shaders, all of which discard pixels (five more that do compile). With
`VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT` all 2,040 compile.

**Decision:**
- `native_x_renderer_unoptimized_kills` (`auto`, read at startup): the game pipelines whose pixel shader discards
  (`Shader::DoesKillPixels`) are made without optimization, and have no specialized variants (D146: only the optimization makes one
  faster). `auto`: AMD's own driver (`VK_DRIVER_ID_AMD_PROPRIETARY`) older than Vulkan 1.3. `on` and `off` for tests.
- DiligentCore patch 0017: `PSO_CREATE_FLAG_VK_DISABLE_OPTIMIZATION`.

**Alternatives:** the discard translated without `OpAny` (tried by the player: the same crash); other write masks or
blending (crash too); a list of the 21 shaders (another game's, or a new one, would not be in it); leaving those pipelines out
(the shadows of hair and fences lost).

**Results:** a song's 2,309 pipelines (the list's 2,040, 253 specialized, 16 of the library's own), captured on the RTX 4070 Ti
with the setting `on` and given to AMD's compiler for `HAWAII:gfx702` with their targets' formats: the player's crash 0 times,
163 without the decision. The three SMAA passes crash there either way, at another address; the player's log shows two of them
made on his GPU, so it is taken for the offline mode's. 168 pipelines without optimization; the song drawn as before, 0
errors. On the RTX 4070 Ti `auto` is off. The player's Radeon R9 290: the game plays with
NativeXRenderer, by the player's word (2026-12-21); no log nor frame rate from it.

## D-next-8 — GPL 3.0 with additional terms instead of MIT (2026-12-22, Gustavo)

**Context:** the MIT license lets the renderer go into closed projects, with only its notice.

**Decision:** NativeXRenderer is GPL 3.0 only, with two section 7 terms (`ADDITIONAL-TERMS.md`): permission to combine
it with a game's recompiled code and data and with NVIDIA DLSS and NGX, Steamworks, GameInput, DirectML and AMD's signed
FidelityFX libraries; and an attribution that derived works keep. The goal is that whoever shares it does so in an open
source project. The vendored third-party code keeps its licenses; versions published before stay MIT
(`licenses/MIT-before-gpl.txt`).

**Alternatives:** MPL 2.0 (closed games could use it, publishing only their changes to its files); Apache 2.0 with a
`NOTICE` (credit only).

## D-next-9 — A game's own copy of a texture takes the folder's image of its original (2026-12-23, Gustavo)

**Context:** D176 knows a texture by its bytes. GH Warriors of Rock gives each player's highway a copy of the highway's texture
with one byte changed, so that each has a hash of its own to replace (D177). An image in the folder named by the
original's hash, which players know, was then never drawn in a song.

**Decision:** `SetTextureCopy(copy, original)`, from any thread: the texture of hash `copy` is the game's copy of `original`.
`TextureReplacements::Find` looks for the copy's hash first in the game's choices (D177), then in the folder's images, and only then for
the original's in the folder's. The game's choice for the original is not taken: a game that chooses by copy has said what each shows. A
copy of a copy is not followed.

**Alternatives:** the game looking for the image in the folder and choosing it for each copy (the folder's rules written twice, the
image decoded and kept twice); the hash of the first bytes only (every texture's name changed); the copies equal to the original
(one picture for all the players).

**Results:** GH Warriors of Rock, an image named `38E266C86DB5FC0C`, with no picture chosen in the game's gallery: before,
not drawn in a song; now on the player's highway ("texture 566584F765B5852A: drawn with ..." in the log). Tried with one player.

## D-next-10 — Packs of images for the game's textures: read at their first use, within a memory budget (2026-12-23, Gustavo)

**Context:** D176's folder was made for a few images. It decoded all of them at the start, kept them for good, took only
PNG and JPEG (later BMP and TGA), and only for textures whose host format is RGBA: normal maps (DXN) and one or two
channel textures (k_8, k_8_8) stayed the game's. It also handed the image to a shader that still applies the
guest's swizzle, so a texture the game keeps as B, G, R, A (8_8_8_8, 1_5_5_5) showed the image's red as blue. GH Warriors
of Rock's texture tool (GHWoR: UE - Texture Studio) makes packs of up to every texture of the game: 9,334 different ones.

**Decision:**
- **Several folders** (`SetTexturePacks`, before the renderer starts): the game's packs in order, a later one's image over an
  earlier one's, then D176's own folder over all of them, and D177's choices over everything. Within one folder, the first
  by path, as before. The log says how many images each has and how many a later folder covers.
- **DDS files** as they are, with their mips: BC1 to BC5, BC7 and 8-bit RGBA or BGRA (`src/texture_images.cpp`); of any
  size, a multiple of 4 or not, as the console's own. Their sRGB formats are read as the plain ones: the
  game's textures carry no such mark. An RGBA one of a single level, and every PNG, JPEG, BMP or TGA, gets its mips made.
- **Read when first drawn:** `Find` asks for an image the first time the game draws its texture, and the game's own is drawn
  until the worker has read it and made its texture (a frame or two). Up to 64 images are read at the start, as D176 did.
- **A memory budget,** `texture_memory_mb`: 0 takes a quarter of the GPU's memory, from 256 MB to 4 GB (an eighth, at most 1 GB, on
  a GPU that shares the PC's). An image over it waits; every 30 frames, the images not drawn for 300 frames are given up for
  the waiting ones, the longest unused first. With every image in use, the ones left over stay the game's, and the log says it once.
- **An image is what the screen shows.** The shader's swizzle stays the guest texture's (D146's variants), and the image's
  view is made with the opposite order of channels: `Find` takes the fetch's host swizzle. That lets every flat format in, and gives an
  alpha-only k_8 the image's alpha. BC4 and BC5 files are the exception: they hold the texture's own channels
  (a normal map's X and Y). A gray texture (k_8, k_8_8) takes the image's red as its gray.
- **The image's mips are used** where the game samples the texture's base level only (`kBaseMap`): its sampler stops at level
  0.25, and an image four times larger would shimmer. Only for a texture an image replaces.
- **`texture_reload`** (off): the worker looks at the folders twice a second and applies what changed once two looks
  agree, so that a file is not read half written. For making images with the game open.
- `texture_dump` writes 8_8_8_8 files with the colors as drawn, and at the texture's first draw instead of its load: a dumped
  file, changed and put back, shows as it was dumped.

**Alternatives:** changing the shader's swizzle constant for a replaced texture (the view is per texture already, the
constant per draw, and a kept draw would need both); a DDS of the guest's own layout (the player's tools do not write
it); BC1 to BC3 encoding of PNGs when loading (slow, and worse than what a tool does offline).

**Results** (GH Warriors of Rock, 1280x720, RTX 4070 Ti):
- **A pack with every texture of the game** (9,310 DDS files, 1.1 GB): found in 30 ms, up to 487 read in a run to a song, 40 MB in
  use. On the song list, the frame with the pack and the one without it differ as two frames of the same do (0.17 and 0.13
  of 255 on average).
- **Colors:** the fret bars (8_8_8_8) replaced by a red PNG are red; they were blue.
- **Budget:** the same pack held to 12 MB: 276 images read, 111 given up, 156 waiting in a song, which looks as the console's.
- **Damaged files:** 291,514 images cut or with bytes changed, read under the address and undefined behavior sanitizers: no error.
- **Order and reload:** with three packs, the image of the last one is drawn; taking its file away shows the one below in about a
  second, and taking them all away the game's own.

**Limits:**
- Not for signed readings, cubes and 3D textures, nor on the Xenos path.
- An image's memory is counted from the file's header; the packs' folders are read once unless `texture_reload` is on.
- A device without BC formats draws the game's own for the compressed files, with a warning.

## D-next-11 — The picture's first row and column, which a full-screen background does not reach (2026-12-23, Gustavo)

**Context:** GH Warriors of Rock's issue #41: with the render scale above 1, the 3D scene showed behind a black menu in the picture's first
row and first column, and nowhere else. Direct3D 9 has its pixel centers at whole coordinates and the host half a pixel after
them, so everything is drawn half a guest pixel to the right and down (`PA_SU_VTX_CNTL`; the SDK's `GetHostViewport`). That half
pixel is 0.75 of a host pixel at a scale of 1.5: a rectangle from the guest's pixel 0 passes the center of the host's first pixel, which
keeps what was there. At a scale of 1 the edge is on the center, and the pixel is drawn. The same happens on the Xenos path, whose resolves
fill the gap (the SDK's `gpu.xenos.resolve_resolution_scale_fill_half_pixel_offset`).

**Decision:** `Profile::fill_screen_edge` (false): Present shows the first drawn column and row in place of the ones before them.
- `RenderScale::UndrawnColumns` and `UndrawnRows` count them: the host's pixel centers before half the scale. None at 1, one up to
  3, two up to 5.
- `Blitter::Options::undrawn_columns` and `undrawn_rows`: the last blit, or the gamma ramp's before it, reads no texel before them. No pass
  and no draw more, and nothing at a scale of 1.
- `native_x_renderer.fill_screen_edge` (true) turns it off, for an A/B.

**Alternatives:** filling at each resolve, as the SDK does (a pass for every resolve of a scaled target, for a gap only the
last picture shows); moving the draws half a pixel (every texture copied one to one would be read between two texels); wider
full-screen rectangles in the game's hooks (each game's own list of them).

**Results** (GH Warriors of Rock, the black Difficulty menu after a failed song; lit pixels in row 0 and column 0):

| Output | Scale | Before | With it |
|---|---|---|---|
| 1920x1080 | 1.5 | 1684 and 927 | 0 and 0 |
| 3840x2160 | 3 | 2924 and 1471 | 0 and 0 |
| 3440x1440 | 2.69 x 2 | 1735 and 0 | 1 and 0 |

At 3440x1440 the menu starts inside the picture, where the game's own black bars end: the pixel left in row 0 is that seam's, a line
down the whole picture, which is the game's to cover (its `src/widescreen.cpp` does since the same day; 0 and 0 with it). Not looked at: the other games, which keep their edge until their profile asks.

**Revisit if:** a game shows a line at the edge of a picture inside the frame (a split screen, a mirror).

## D-next-12 — The SDK's cheaper pixel shaders (2026-12-30, Gustavo)

**Context:** Guitar Hero II on an Intel UHD 630 is held back by its pixel shaders (GH2Recomp's `local_docs/13`): the check after
each product for the Xenos rule 0 * infinity = 0, no fused multiply-add, and explicit gradients for every 2D sample.

**Decision:** the SDK's `gpu.xenos.fast_pixel_shaders` (on; its RECOMP.md, next-23) is passed to every translator `ShaderCache` makes. No
setting of the library's own.

**Results** (the first song at 720p for a 1080p output, 16x anisotropy, no antialiasing): the GPU 22.7 ms a frame without it, 18.8 with it.

**Revisit if:** a game shows black or missing pixels that go away with the setting off: an infinity from an interpolator, a constant or
a float texture, which the SDK does not follow. Tried only in Guitar Hero II, on that GPU.

## D-next-13 — A resolve gives its image instead of copying it (2026-12-30, Gustavo)

**Context:** on an Intel UHD 630, Guitar Hero II's resolves of 1280x720 took 1.9 ms of a frame of 17.7 (four copies and the two
clears of the tiled pass's ends), in passes that change nothing: the source and the texture have one format and one size.

**Decision:** `exchange_resolves` (on).

- **Images.** A resolve of a whole color target into a flat texture of the same host format and size swaps the two host images
  (`ResolvedTexture::ExchangeImage`). The target's content is then in the texture's image (`HostTarget::content`), and it
  is copied back only if something reads the target or draws over a part of it (`MakeCurrent`). A target that needed that
  copies for the next 120 frames before it tries again. The tiles of a tiled pass after the first find their image given.
- **A draw over all of the target needs no copy back.** `DrawPath::Overwrites` proves it: one rectangle over the whole target
  without blending, discards, depth or stencil test, its vertex shader run on the CPU for its vertices (the SDK's
  `DrawExtentEstimator`, with the side it shows when the game culls faces: the SDK's next-24). At render scale 1 only.
- **Red and blue.** The copies of every Guitar Hero II resolve swap them. The exchanged image keeps the target's order, and the
  texture's views swap them for the shaders; a later drawn copy into it, and a read-back, take that into account.
- **Clears.** A resolve's clears wait until the target is used again. The tiles' clears, side by side, become one, and the next
  frame's clear of everything makes them unnecessary.
- **`Profile::resolve_2_10_10_10_as_8_8_8_8`**: a 2_10_10_10 surface is RGBA8 on the host and its texture RGB10A2, so the
  scene's copy could not be exchanged. With it the texture is RGBA8 too: the same colors, an alpha of 8 bits and not 2.

Off with DLSS, FSR 3.1, the spatial upscale of the view, the ambient occlusion, reduced targets, the view over two frames and
frame generation, which read the main view's targets at other times. Depth resolves still copy (D24S8 into R32F).

**Results** (Guitar Hero II's first song, 1280x720 window): 10 resolves a frame give their image and none comes back; none of the 4
clears a frame is done; the resolves of 1280x720 1.9 -> 0.3 ms, the depth's copy, and the smaller ones of the post-processing gone.
Compared in the same frame, a texture exchanged and one copied are the same in every component (81 exchanges, 47 of them of
images with something in them).

**Revisit if:** a game shows an old image, a flash or swapped colors that go away with the setting off. Tried only in Guitar Hero II.

## D-next-14 — The game's blurs with half the reads (2026-12-30, Gustavo)

**Context:** the same frame's seven blur and reduction passes took 1.8 ms: 15 reads a pixel for the glow, 7 for the depth of field, 4 for
each halving, at the prices of a translated shader.

**Decision:** `fast_filters` (on), for the pixel shaders a profile names in `Profile::filter_shaders`: a sum of reads of one texture
at interpolator 0 plus an offset, each times a weight. When such a draw covers its whole target (D-next-13's test),
`DrawPath::FilterPass` reads the offsets and weights from the shader's constants, and `TextureFilter` draws the pass itself.

- `MergeFilterTaps` adds up what every texel weighs in all the reads, then puts one bilinear read between each two neighbors. That
  holds along an axis where every pixel falls at the same place within a texel (a whole number of texels a pixel). Along
  another one, such as 720 lines into 320, the reads stay where they are, and a nearest one is found in the shader.
- The draw is left to the game's shader if anything is not as this needs it: another format or sign, wrapping, an exponent,
  weights that differ by component or are negative, coordinates that are not 0 to 1 across the target, a render scale.

**Results:** 56 reads a pixel in all become 28, and those passes 1.8 -> 0.7 ms. Compared in the same frame with the game's
shader: the halvings and the scene's reduction the same in every component; the blurs the same in 99.2 to 99.6 % of them and 1
of 255 away in the rest. The song's glow was black, so its input was filled with the scene for the comparison.

**Revisit if:** another game's blurs are worth naming. Both changes together: the GPU 17.7 -> 15.5 ms a frame.

## D-next-15 — What a draw decides, once a draw and not at every pixel (2026-12-30, Gustavo)

**Context:** with the copies and the blurs gone, the 3D scene is what an Intel UHD 630 spends most on in Guitar Hero II: 400 draws, 9.5 ms.
It is not overdraw (the scene shades about 2.7 screens a frame). The driver's own figures for the shaders
(`VK_KHR_pipeline_executable_properties`) show each pixel computing again what is the same in the whole draw: a texture's
size, LOD bias and exponent out of its fetch constant, the scale of integer formats, the targets' exponent bias.

**Decision:** the SDK's fast pixel shaders (D-next-12, the same setting) read those from the system constants. The renderer's part:

- `FillSystemConstants` calls `SetTextureFetchValues` for each texture that a draw samples. A renderer that translates with
  `SetFastPixelShaders` and leaves them unset gets black or wrong textures.
- D146 also fixes `color_exp_bias` and `texture_results_scaled` in the variants. In most draws they are 1 and 0, and the
  driver then drops all that depends on them. The second one is masked to the textures that the shader samples, as
  `textures_resolution_scaled` is, so no variant is made for a texture that it does not read.

**Results** (Guitar Hero II's first song, 1280x720 window, no antialiasing): the GPU 14.2 -> 10.7 ms a frame, 56 -> 59 frames a second, V-Sync's
60 being the most. The driver's cycles for its shaders: the venue's 1942 -> 1203, the final composite 1455 -> 602.

**Checked:** 93 shaders of a song, before and after, with the same random inputs, 24 tests each, 146 million values: on a GTX 1050 the
same bits in all of them. On the UHD 630 99.9 % are, and two specialized shaders differ by more than 1 of 255. One is
Intel's driver compiling the shader *from before* differently from its own generic version, which the new one matches. The
other samples a 1D table whose levels hold noise in the test: there even the two versions from before differ, and with one
level nothing does.

**Learned:** a comparison on one GPU is not enough. The first shorter rounding of rsq and log turned NVIDIA's NaN (0x7FFFFFFF) into -0,
which no Intel run showed; a shader made to give NaN did, on the GTX 1050.

**Revisit if:** a texture is black, too blurred or at the wrong brightness, and is not with `gpu.xenos.fast_pixel_shaders` off. Tried only in
Guitar Hero II.

## D-next-16 — The final passes without what never changes (2026-12-30, Gustavo)

**Context:** with the display at 1920x1080 and the game's own 1280x720, the picture takes two more passes: the guest's gamma ramp
and the stretch into the window. On an Intel UHD 630 the driver counts 488 and 371 cycles a pixel for them, most of it options
looked at in every pixel (the swizzle in a loop, the kind of ramp, the 7e3 range) that are the same for a whole game.

**Decision:**

- `Blitter::Copy` takes a shader of one texture read (`kColorStretch`, 59 cycles) for a scaled copy whose options are all at
  their defaults.
- The gamma shader is compiled for its swizzle, ramp and rounding (`GammaShader`, 265 cycles).
- The picture after the ramp is RGB10A2 and not RGBA16F where the ramp is the 256-entry table: its entries have 10 bits.
- The window is cleared to black only where the picture leaves bars.

**Checked:** the same frames of Guitar Hero II through the passes from before and through these, 1280x720 into 1920x1080, on an
Intel UHD 630 and on a GTX 1050: 98.5 to 99.8 % of the values are the same and the rest are 1 of 255 away. The piecewise linear ramp,
which keeps RGBA16F, was not compared: no game at hand uses it.

No setting: the picture is the same but for that rounding.

## D-next-17 — The frame goes to the GPU before the wait for the window's image (2026-12-30, Gustavo)

**Context:** a frame's commands went to the GPU once the frame had an image of the window to be composed into. Where the display lets an
image go late, the GPU stood still while a whole frame waited in the renderer's hands.

**Decision:** `AcquireBackBuffer` submits what the frame has so far, then asks for the image, when the recent waits for one
are over 0.5 ms. Where images are free there is one submission a frame, as before. `native_x_renderer.submit_before_wait` turns
it off. The frame's GPU time is measured in two parts, so the wait between them is not counted, and the log's pacing line gives
the wait ("for an image of the window").

**Results** (Guitar Hero II at 1080p on an Intel UHD 630): 54.7 -> 57.9 frames a second while Windows presented with extra copies
(D-next-18). Without them it adds little: 60.0 with it, 59.8 without, one run.

## D-next-18 — An integrated GPU presents as itself (2026-12-30, Gustavo)

**Context:** at 1080p an Intel UHD 630 held Guitar Hero II at 57 to 58 frames a second with the GPU at 12.4 ms a frame, and 1 frame in 100
took two refreshes. Part of the GPU's time was in `csrss.exe`, which a minimal Vulkan program did not show. Trying their differences
one by one left the executable's exports: the SDK adds `NvOptimusEnablement` and `AmdPowerXpressRequestHighPerformance` to every
game, which ask for the discrete GPU of a laptop that has two. Either is enough for Windows to present what the integrated GPU drew
as if it came from the other one, with more copies of every frame.

**Decision:** when the device's GPU is integrated, `Device::Create` sets both values to 0 before it makes the swap chain, which is when
they are read (after it is too late). With a discrete GPU nothing changes.

Presented that way, a window that covers its display exactly has another problem: Windows tries again and again to show it
without composing it, and each try held the next image for 60 to 140 ms. A window one row taller, or shorter, does not. So
`KeepWindowTaller` makes a borderless window one row taller than its display. The row is below the display and stays black, and
`ComposePicture` places the picture without it. A display placed right below the first would show that black row.

`native_x_renderer.integrated_present` turns both off.

**Results** (the first song, 1920x1080, internal 1280x720, no antialiasing, two runs each way, alternated):

| | Frames a second | GPU, ms a frame | 99th percentile | Longest in the song |
|---|---|---|---|---|
| off | 58.2, 57.6 | 12.4, 12.4 | 29.1, 33.2 ms | 35, 42 ms |
| on | 60.0, 60.0 | 11.3, 10.9 | 17.9, 18.0 ms | 19, 18 ms |

**RivaTuner Statistics Server:** its overlay opens every GPU about once a second inside the present. The game no longer keeps the
discrete GPU awake, so that call can wait for it to wake up: stalls of 50 to 270 ms every few seconds. Found with the stacks of
every thread during a stall, and gone with RivaTuner's Vulkan layer off (`DISABLE_RTSS_LAYER=1`). So while RivaTuner runs, which its
shared memory tells, nothing of this is done and the log says so.

It is followed while the game runs (2026-12-30): `FollowRivaTuner` looks every 30 presents, and when RivaTuner was opened or closed
the exports are set again and the swap chain is made again. Before, it was decided at the start only, so closing RivaTuner in the
middle of a session left the game at 51 frames a second until the next start. Tried with a stand-in for its shared memory during a song: changed
in 0.2 s when it appeared and 0.4 s when it was marked closed, the second time with one frame of about 90 ms.

**Revisit if:** a game with the SDK's own Vulkan driver is played on an integrated GPU: this is only in this renderer. Tried on one
laptop (UHD 630 and GTX 1050, Windows 11), whose "Activate Windows" mark is over the game and may be why its full screen is never
shown without being composed.

## D-next-19 — The display's queue a frame too deep, seen in the wait for the window's image (2026-12-30, Gustavo)

**Context:** "it reaches 60 but it does not feel stable". Guitar Hero II on an Intel UHD 630 at 1080p held 60.0 frames a second with
no frame over 18 ms, and even so the song's clock moved in uneven steps from one picture to the next: 14 to 19 ms instead of 16.7. That was D172's state, the
display's queue a frame deeper than it needs. It began while a song loaded, in 3 of 8 runs without this fix, and lasted from 4 s to the end
of the run. D172 did nothing because it needs the record thread (D154), which is off by default.

**Decision:** `DisplayQueueDrain` acts without the record thread too. There the sign is another one: with Intel's driver the state
shows as a wait on the CPU for the window's image (`AcquireBackBuffer`), 10 to 12 ms a frame instead of 1.2. After 16 presents in a
row that waited more than a quarter of the interval, with the frames before already finished by the GPU, one frame is not shown. A GPU
that cannot keep up has frames unfinished, and is left alone.

A game faster than its display waits like that as well, and dropping frames does not help it. So after two frames not shown
without an end to the wait, it is left alone for 1800 presents, and twice as long each time after that.

`native_x_renderer.display_queue_drain = false` turns it off, as D172.

**Results** (the state forced with one extra image presented every 300 frames, a temporary probe; the first song):

| | The state lasts | Spread of the song's step in it | Longest frame |
|---|---|---|---|
| off | 605 frames, about 10 s, two extra images | 0.4 to 2.7 ms | 54 ms, as it ended |
| on | 17 frames each of 3 times | gone within a third of a second | 33 ms, the probe's own extra image |

Without the probe: no frame dropped on the UHD 630 in a window, nor on a GTX 1050 at 1080p.

**Revisit if:** the frames not shown in the log's summary (every 3000 frames) grow in a game that runs well.

## D-next-20 — Whole-screen work an integrated GPU does not need to do (2026-12-31, Gustavo)

**Context:** "I think the Intel can still be optimized to run at 60 FPS at 1080p". Guitar Hero: Warriors of Rock on an Intel UHD 630 at
1080p was at 35 frames a second with D-next-12 to D-next-19. On that GPU a pass over the whole screen is bound by the RAM's bandwidth, 0.4 to
0.9 ms for a plain copy, and the game's frame had some fifteen of them.

**Decision:** the same picture with fewer of them. Each part is general, and the game's profile only names shaders and callers.

- **SMAA in place, at the edges alone** (`native_x_renderer.fast_antialiasing`). It copied the image, then blended the whole screen
  from the copy. Now the edge pass writes a stencil too, and the weights, the blending and the write back touch only the pixels marked in
  it. The last pass erases what the others wrote, so nothing is cleared. The edge pass reads three texels where it read more. FXAA
  reads one image and writes another, with no copy.
- **Exchanged resolves (D-next-13) at any scale**, an image that had to be copied back noted per destination, and a resolve's clear
  kept waiting for ClearColor and ClearDepthStencil too.
- **A picture put back is given back** (`native_x_renderer.fast_restores`, `Profile::restore_shaders`). The game's split render copies the
  stage, and the next frame begins by drawing that copy back, with its depth. The image goes back to the target instead, and a
  depth that nothing has changed since stays where it is.
- **The gamma ramp as a curve** (`native_x_renderer.fast_gamma`): the 256-entry table read per channel becomes a polynomial of six
  terms, used only where no entry is more than 0.8 of 255 away. Some levels are the next one of 255. Black and white are exact.
- **D-next-18's extra row**: only that row is painted black, not the whole image first.
- **Vertex shaders specialized too** (D146): the flags, and the byte order of the indices and of each vertex buffer.
- **1024 bytes of zeros after the guest memory's mirror**, so that a vertex past the end of its buffer reads them (SDK change next-29).

**Results** (UHD 630, 1080p, the same song and venue, one run each; the first two with V-Sync at 60, the others with no limit;
next-27 to next-29 are the SDK's changes):

| | FPS | GPU, ms a frame |
|---|---|---|
| 2.5.0 | 24.1 | 35.5 |
| D-next-12 to D-next-19 | 35.1 | 27.0 |
| with this entry | 50.0 | 17.9 |
| and next-27 | 54.0 | 16.1 |
| and next-28, with the vertex shaders specialized | 57.3 | 15.2 |
| and next-29 | 59.5 | 14.3 |

With V-Sync at 60 the song then averages 58.8, and its heaviest second 52. At 720p it holds 60 (9.6 ms, from 14.8).
On a GTX 1050 at 1080p the GPU's time goes from 4.96 to 2.79 ms.

**Tried and left out:**

- Uploads to the mirror gathered into one copy a frame: 0.3 ms worse.
- The scene in strips or tiles, so that a pass finds the last one's pixels in the cache: slower.
- Solid draws with moving vertices (the characters) before those whose vertices stay (the stage): the operations were
  held back in the record queue and released behind the others. 120 of a frame's draws moved, the picture was right, and the time was the same
  (-0.03 ms, give or take 0.11). What is painted twice is the stage over itself.
- A depth pass first: the stage has 250,000 vertices a frame, and they cost more than the pixels it would hide.

**Revisit if:** a game's picture put back shows something else (the log counts what was given back and what was left), or a
driver keeps stencil and color passes from sharing a render pass.

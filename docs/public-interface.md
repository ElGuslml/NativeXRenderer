# The public interface

What a game, a launcher or another project may depend on, and what the version promises about it (D199). The rules
of the version itself are in [`CHANGELOG.md`](../CHANGELOG.md) and D198.

- **The public interface** is the headers below, the profile's fields and the settings listed here as public.
- **`MINOR` goes up when the public interface changes:** something is added, removed, renamed, or means something
  else. The release's `CHANGELOG.md` entry says what a game changes.
- **`PATCH` releases** keep the public interface as it is. They may change a setting's default; the entry says which.
- **Everything else is internal:**
  - the sources in `src/`;
  - the `native_x_renderer::detail` namespace;
  - the internal switches and the diagnostics below;
  - the log's wording (except the startup line's version);
  - the files NativeXRenderer writes (the pipeline storage, the trace's dumps).

  Any release may change them.
- **Source compatibility only.** There is no binary interface: the library is built from source with the game, at the
  same version as its headers.

## Headers

| Header | Public | Notes |
|---|---|---|
| [`native_x_renderer.h`](../include/native_x_renderer/native_x_renderer.h) | Everything in `namespace native_x_renderer` | Each function's comment says when and from which thread to call it |
| [`hooks.h`](../include/native_x_renderer/hooks.h) | `NATIVE_X_RENDERER_HOOK(address, call)` | `detail::` is what the macro expands to, not for the game |
| [`calls.inc`](../include/native_x_renderer/calls.inc) | The call names a hook may report (`DrawIndexedVertices`, `Resolve`, ...) | Refer to calls by name: the `Call` enum's numeric values are not stable |
| [`version.h`](../include/native_x_renderer/version.h) | The `NATIVE_X_RENDERER_VERSION_*` macros | Also `kVersionMajor`, `kVersionMinor`, `kVersionPatch`, `kVersionString` |

The functions, grouped by use:

| Use | Functions |
|---|---|
| Setup (in the app) | `RegisterSettings`, `SetProfile`, `RegisterModules`, `Requested`, `Describe` |
| Tool modes | `ToolModeRequested`, `RunToolMode` |
| State | `Renders`, `AspectFactor` |
| From the game's hooks | `SetGameAspectBox`, `BeginView`, `EndViewGeometry`, `ResetTemporalHistory`, `SetMainActivity` |
| Textures | `ReplaceTexture`, `PreloadTextureImage`, `SetTextureCopy`, `SetTexturePacks` with `TexturePack` (and `kAutoBrightness`, `kAutoLuminance`, `kAutoLeast`) |

## The profile

`Profile`, `DeviceLayout`, `ObjectLayout`, `BitField`, `OverlayDraw` and the profile's nested structures are public.
A new release may add fields, each with a default that keeps the old behavior. Set the fields by name (designated
initializers or assignments), never by position.

## Settings

Every setting is `native_x_renderer.<name>`. Each name from before SDK 0.13 (`native_x_renderer_<name>`) is read as an
alias of its new name. Each setting's full description is in [`src/settings.h`](../src/settings.h).

**Player options: public.** A launcher may show them:

`enabled`, `antialiasing`, `dlss_model`, `resolution_scale`, `scene_scale`, `scaling`, `sharpness`, `ao`,
`ao_strength`, `ao_resolution`, `ao_denoise`, `ao_denoise_blur`, `ao_noise_moves`, `frame_generation`, `present_mode`,
`window_present_mode`, `nvidia_present_method`, `fill_screen`, `aspect`, `texture_lod_bias`, `upscaler_lod_bias`,
`shadow_scale`, `texture_replacements`, `texture_memory_mb`, `texture_reload`, `pipeline_storage`.

**Game choices: public.** A game sets them in its own configuration to fit its engine:

`ao_radius`, `ao_bright`, `ao_spare_translucent`, `ao_spare_untested`, `ao_at_copy`, `views`, `camera_vote`, `object_motion`, `alpha_to_coverage`,
`read_back_locks`, `queries_per_use`, `query_wait_ms`, `query_submit`, `unscaled_screen_fractions`,
`float_7e3_full_alpha`, `texel_offset_constants`, `wait_offscreen_pipelines`, `skip_steady_passes`,
`present_with_swaps`, `upscale_late`, `thread`, `precise_gate`, `record_thread`, `display_queue_drain`,
`resolved_memory_mb`, `fill_screen_edge`.

**Tool modes: public.** A launcher runs them instead of the game:

`prepare_pipelines`, `make_pipeline_list`, `pipeline_list_inputs`.

**Internal switches.** They exist to compare an implementation with the one before it, or with none. A release that
removes the old path may remove its switch; that is noted in `CHANGELOG.md`. Set them for a test, not in a game's
shipped configuration:

`dynamic_rendering`, `pipeline_library`, `unoptimized_kills`, `binding_cache`, `resource_signature`, `specialize`, `scale_in_constants`,
`lean_setters`, `unwatch_rewritten`, `map_guest_memory`, `compare_unwatched`, `memory_check_threads`,
`packet_data_physical`, `upload_ahead`, `present_one_pass`, `exchange_resolves`, `fast_filters`, `submit_before_wait`,
`integrated_present`.

**Diagnostics.** For bring-up and measurement; any release may change them:

`trace`, `trace_interval`, `trace_dump_frames`, `trace_dump_at`, `verify`, `verify_frames`, `verify_at`, `draw_log`,
`dlss_log`, `texture_log`, `texture_dump`, `ao_debug`, `gpu_passes`, `record_delay`.

A new setting is listed here in the same pull request that adds it.

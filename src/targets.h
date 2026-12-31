// NativeXRenderer - host render targets and the textures that hold resolve results (internal).
//
// There is no EDRAM. A guest surface (render target or depth) becomes a host texture of its own size at
// the render scale (scale.h), keyed by what the surface object says: EDRAM base, pitch, MSAA, format and
// size; in a tiled pass the renderer gives it the size of all the tiles (D60). Host targets have one
// sample: the game's MSAA is not brought over (D31, D60). A resolve copies a host render target into a host
// texture registered for the destination guest texture (address, format, size), also at the render scale,
// which later draws sample and Present shows; guest memory is not written. The resolve of a multisampled surface
// whose EDRAM was last written through a single-sampled one reads that one's target, its pixels averaged as the
// samples are (D95).
//
// With an upscaler (D49), the main 3D view's targets of the game's output size have a second host texture
// at a lower scale, the reduced scale: the view draws into those, and the upscaler brings the result to the
// render scale for what follows. Resolved textures stay at the render scale, but for a game whose view spans two
// frames (Profile::view_pause_outer_caller, D159): there a copy from a reduced target of the output size into a texture
// of that size goes into a reduced variant of the texture, 1:1 (the next frame restores the scene from it), beside the
// one at the render scale the same address gets later; a fetch reads the newest.
//
// Shadow maps (D92) can have a scale of their own, the shadow scale: a depth surface drawn or cleared with no
// color surface bound, which is not of the game's output size, is marked a shadow map, and its host target, and the
// textures resolved from it, are at the shadow scale.
//
// With Profile::unscaled_screen_fractions (D127), the reduced copies of the screen the game's post-processing works
// on (surfaces of the output size divided by a whole number, 640x360 and 320x180 for 1280x720) are native: their
// host targets, and the textures resolved through them, stay at the guest's size (scale 1).
//
// Both kinds are freed after a while unused (D52): each new area brings surfaces and resolve destinations
// of its own (the journal's pages are at a new address in each level), and nothing else would free them.
//
// A resolved texture stands for guest memory that the resolve did not write. When the CPU writes that memory,
// the resolved texture is invalidated, and fetches read the guest's data there again (D70). Allocating or
// releasing the memory does not change its data, on the console or in the SDK: a resolved texture outlives
// that (D74). The memory's invalidation callbacks report both, the CPU's writes with a range around the
// written page and the others with their exact range; for those, the guest's data is compared with what it
// was at the resolve.

#pragma once

#include <rex/guest.h>
#include <rex/utility.h>

#include <native_x_renderer/native_x_renderer.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "Texture.h"
#include "TextureView.h"
#include "scale.h"

namespace native_x_renderer {

class GuestMemory;

// A guest surface as its D3D surface object describes it (XGSetSurfaceHeader).
struct GuestSurface {
  uint32_t object = 0;
  uint32_t surface_info = 0;  // RB_SURFACE_INFO: pitch, MSAA
  uint32_t info = 0;          // RB_COLOR_INFO or RB_DEPTH_INFO: EDRAM base, format
  uint32_t width = 0, height = 0;
  bool depth = false;

  uint32_t pitch() const { return surface_info & 0x3FFF; }
  uint32_t msaa() const { return (surface_info >> 16) & 3; }  // 0: 1x, 1: 2x, 2: 4x
  uint32_t samples() const { return 1u << msaa(); }
  uint32_t edram_base() const { return info & 0xFFF; }
  uint32_t format() const { return (info >> 16) & 0xF; }
  explicit operator bool() const { return object != 0; }
};

// Reads a surface object where the profile's object layout says (POTCAWE, XDK 5426: +24 RB_SURFACE_INFO, +28
// RB_COLOR_INFO / RB_DEPTH_INFO, +36 the size; GRAW, 2417: +48, +52, +24).
GuestSurface ReadSurface(const uint8_t* base, uint32_t object, bool depth, const ObjectLayout& layout);

// D-next-13: a color image and its views, as a render target and a resolved texture exchange it: as a render target,
// sampled as a 2D texture and as a 2D array of one slice, and the two with red and blue swapped.
struct ColorImage {
  Diligent::RefCntAutoPtr<Diligent::ITexture> texture;
  Diligent::RefCntAutoPtr<Diligent::ITextureView> target, flat, array, swapped_flat, swapped_array;
  // The sampled views not made yet. False if one could not be.
  bool MakeViews(bool swapped);
};

struct HostTarget {
  Diligent::RefCntAutoPtr<Diligent::ITexture> texture;
  Diligent::ITextureView* view = nullptr;  // render target or depth-stencil view
  Diligent::ITextureView* srv = nullptr;
  // Depth targets: the stencil, as an integer texture (D64).
  Diligent::RefCntAutoPtr<Diligent::ITextureView> stencil_srv;
  uint32_t width = 0, height = 0, samples = 1;  // on the host
  uint32_t guest_width = 0, guest_height = 0;
  Diligent::TEXTURE_FORMAT format = Diligent::TEX_FORMAT_UNKNOWN;
  bool depth = false;
  bool depth_float24 = false;  // a depth target of the guest's D24FS8 format, whatever its host format (D103)
  bool reduced = false;  // at the reduced scale (D49)
  bool shadow = false;   // a shadow map, at the shadow scale (D92)
  bool native = false;   // a reduced copy of the screen, at scale 1 (D127)
  RenderScale scale;     // host pixels per guest pixel of this target
  uint64_t last_used = 0;  // the frame it was last drawn to, cleared or resolved from (D52)
  uint64_t written = 0;    // when it was last drawn to or cleared, in the renderer's order of writes (D95)
  // The last frame the game drew into it, and how many frames it has done so with few frames between them (D126).
  uint32_t drawn_frame = 0;
  uint32_t drawn_frames = 0;
  // Color targets: the last draw into it read a depth resolve's words (D64): that texture's address and resolve
  // counter, else 0 (D113).
  uint32_t words_from = 0;
  uint64_t words_from_resolve = 0;
  // Depth targets: the resolve (ResolvedTexture::last_resolve) that took the depth it holds, all of it, while nothing has
  // been drawn into it since; a clear that waits does not count until it is done. 0: none (D-next-20).
  uint64_t depth_taken_by = 0;

  // D-next-13: a resolve gave this target's image to its destination instead of copying it, and left the target that
  // texture's older image. What the target holds is then in the image of this view, until a draw or a clear replaces it
  // whole or it is copied back (renderer.cpp's MakeCurrent).
  Diligent::RefCntAutoPtr<Diligent::ITextureView> content;
  uint32_t content_address = 0;  // the guest address of the texture that image was given to
  bool content_antialiased = false;  // antialiased there since (D-next-20): the resolves that find it given do not again
  // The textures (by guest address) an image given to had to be copied back from: until that frame the target's resolves
  // into them copy.
  std::map<uint32_t, uint32_t> copies_until;
  // What to read the target's content from, when no clear waits.
  Diligent::ITextureView* ContentView() const { return content ? content.RawPtr() : srv; }
  // D-next-13: a resolve's clear (D80) that waits: over the whole target or a part of it, in guest pixels, on top of
  // what the target holds.
  struct PendingClear {
    bool on = false;
    int32_t x = 0, y = 0;
    uint32_t width = 0, height = 0;
    std::array<float, 4> color{};  // of a color target
    float z = 0.0f;                // of a depth target, its stencil too
    uint8_t stencil = 0;
  } pending_clear;
  // Whether the image holds what the target does.
  bool current() const { return !content && !pending_clear.on; }

 private:
  friend struct ResolvedTexture;
  ColorImage image_;  // `texture`, `view` and `srv` once exchanged (ResolvedTexture::ExchangeImage)
};

// The memory of a texture: its mips, slices and samples, compressed blocks included.
uint64_t TextureBytes(const Diligent::TextureDesc& desc);

// What a pass freeing unused textures freed (D52).
struct Freed {
  uint32_t count = 0;
  uint64_t bytes = 0;
};

class RenderTargets {
 public:
  // The scale a host target is at: the render scale, the reduced one (D49), the shadow maps' (D92) or 1, the guest's
  // (D127).
  enum class Kind : uint8_t { kRender, kReduced, kShadow, kNative };

  void Initialize(Diligent::IRenderDevice* device, const RenderScale& scale);
  // The scale of the reduced targets (D49).
  void SetReducedScale(const RenderScale& scale) { reduced_scale_ = scale; }
  // The scale of the shadow maps (D92).
  void SetShadowScale(const RenderScale& scale) { shadow_scale_ = scale; }
  // The host target of a guest surface, created on first use, at the scale of its kind. nullptr for an unknown
  // format.
  HostTarget* Get(const GuestSurface& surface, Kind kind = Kind::kRender);
  // The host target of a guest surface at the scale of its kind if one was created, without creating it (D173).
  HostTarget* Find(const GuestSurface& surface, Kind kind);
  // For a multisampled color or depth surface: the single-sampled target of its kind at the render scale or the
  // reduced one whose EDRAM holds the same samples, the most recently written if several (D95, D112, D121). A 4x MSAA pixel is 2x2
  // samples, a 2x one 1x2 (one above the other), stored as that many pixels of a 1x surface with the pitch and the
  // height multiplied by them; `samples_x`, `samples_y` get those factors. nullptr if there is none.
  HostTarget* FindMsaaAlias(const GuestSurface& surface, uint32_t& samples_x, uint32_t& samples_y);
  // For a single-sampled depth surface: the k_8_8_8_8 color target of `kind` at its EDRAM base, with its pitch and one
  // sample, written after `written` (the depth target's last write), the most recently written if several. A draw
  // into it wrote 32-bit words where the depth surface's are: the depth those words hold (D113). nullptr if none.
  HostTarget* FindColorOverDepth(const GuestSurface& depth, Kind kind, uint64_t written);
  // The other way: the single-sampled depth target of `kind` at a single-sampled color surface's EDRAM base, with its
  // pitch, the most recently written if several (D-next-20). nullptr if none.
  HostTarget* FindDepthUnderColor(const GuestSurface& color, Kind kind);
  // The target whose content is in `image`, a resolved texture's (D-next-13). nullptr if none.
  HostTarget* HolderOf(const Diligent::ITexture* image);
  // A depth surface found to be a shadow map (D92), and whether one is: the uses that do not show it (a resolve
  // from it) then find its target too.
  void MarkShadow(const GuestSurface& surface) { shadow_surfaces_.insert(SurfaceKey(surface)); }
  bool IsShadow(const GuestSurface& surface) const {
    return !shadow_surfaces_.empty() && shadow_surfaces_.count(SurfaceKey(surface)) != 0;
  }
  size_t count() const { return targets_.size(); }
  uint64_t bytes() const;  // of the host textures, for the log
  // After a frame: every 600 frames, the targets not used for `unused_frames` are freed. Pointers to them
  // become invalid.
  Freed EndFrame(uint64_t unused_frames);

 private:
  // A surface as targets are keyed: depth, EDRAM base, pitch, MSAA, storage format, size.
  using SurfaceTuple = std::tuple<bool, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t>;
  using Key = std::tuple<SurfaceTuple, Kind>;
  static SurfaceTuple SurfaceKey(const GuestSurface& surface);
  Diligent::IRenderDevice* device_ = nullptr;
  bool depth_unorm24_ = true;  // the device has D24_UNORM_S8_UINT depth targets (D103)
  RenderScale scale_, reduced_scale_, shadow_scale_;
  std::map<Key, HostTarget> targets_;
  // The targets found last (D139): a draw's surfaces are mostly those of the draws before it, and the map's look-up,
  // seven numbers and a kind compared at every step, was 2.5 % of the renderer thread. Forgotten when targets are
  // freed.
  struct Recent {
    Key key{};
    HostTarget* target = nullptr;
  };
  std::array<Recent, 4> recent_{};
  uint32_t recent_next_ = 0;
  std::set<SurfaceTuple> shadow_surfaces_;
  uint64_t frame_ = 0;
};

// A host texture holding what resolves wrote to a guest texture: a 2D array, one slice per slice of a
// stacked guest texture, or a cube, one slice per face (resolves write one slice or face each, D51), or a 3D texture,
// one depth slice per resolve (D-next-3: GH Warriors of Rock's light volume, the smoke cones' 32x32x16).
struct ResolvedTexture {
  Diligent::RefCntAutoPtr<Diligent::ITexture> texture;
  Diligent::ITextureView* srv = nullptr;  // slice 0 as a 2D texture (presenting); none for a cube
  uint32_t width = 0, height = 0, slices = 1;  // on the host
  uint32_t guest_width = 0, guest_height = 0;
  uint32_t guest_format = 0;
  // Host pixels per guest pixel: the render scale, the shadow scale (D92), 1 (D127) or the reduced scale (D159). The
  // shaders revert the render scale for any but a native one (D37): for a reduced variant the taps of a game's blur
  // then span what they span at the render scale, over fewer texels.
  RenderScale scale;
  bool shadow = false;  // resolved from shadow maps, at the shadow scale (D92)
  bool native = false;  // resolved through a reduced copy of the screen, at scale 1 (D127)
  bool reduced = false;  // resolved from the reduced targets of a view over two frames, at the reduced scale (D159)
  Diligent::TEXTURE_FORMAT format = Diligent::TEX_FORMAT_UNKNOWN;
  bool cube = false;
  bool volume = false;  // a 3D texture, `slices` its depth (D-next-3)
  uint32_t address = 0;       // the guest texture's GPU address
  uint32_t guest_bytes = 0;   // what it covers in guest memory from there, as of its last resolve
  // The guest memory it covers was allocated again or written by the CPU since its last resolve (D70).
  bool invalidated = false;
  // That memory is marked written by the GPU and watched in the mirror, as of its last resolve (D70). It stays so
  // until a watch reports it, which invalidates the texture.
  bool watched = false;
  uint64_t last_resolve = 0;  // resolve counter, to find the newest at an address
  uint64_t last_used = 0;     // the frame it was last resolved to, sampled or presented (D52)
  uint64_t last_resolve_frame = 0;  // the frame of its last resolve, for the log
  // The guest's data in the memory it covers, as of the resolve that started watching it (D74).
  uint64_t guest_hash = 0;

  // Every slice as a 2D array, as the translated shaders sample 2D and stacked textures (not a cube or a 3D texture).
  Diligent::ITextureView* ArrayView() const { return cube || volume ? nullptr : array_view_; }
  // The six faces as a cube, for a cube texture.
  Diligent::ITextureView* CubeView() const { return cube ? array_view_ : nullptr; }
  // The 3D texture, for a volume (D-next-3).
  Diligent::ITextureView* VolumeView() const { return volume ? array_view_ : nullptr; }
  // A render target view of one slice. Created on first use.
  Diligent::ITextureView* SliceView(uint32_t slice);

  // A depth resolve into a k_24_8 or k_24_8_FLOAT texture writes depth and stencil as 32-bit words, which a
  // fetch may read as k_8_8_8_8 to get the stencil (GRAW's objective outline). The host texture holds the
  // depth; once a fetch reads it as k_8_8_8_8 (`read_packed`), the depth resolves into it also write the
  // words, as RGBA8, here (D64).
  bool read_packed = false;
  bool packed_written = false;  // by the newest resolve into this texture
  bool packed_read = false;     // a fetch read them since the library last put this depth back (D-next-20)
  // The frame the library last put this picture or depth back in, counted from 1 (Profile::restore_shaders, D-next-20); 0:
  // never.
  uint32_t restored_frame = 0;
  // The library put its picture back since its last resolve: by a copy, or by giving the image to the target, and then this
  // texture holds something else until the next resolve. The image is given only after kUnreadRestores times in a row in
  // which nothing read the texture in between (a menu may show one picture for many frames).
  static constexpr uint32_t kUnreadRestores = 120;
  bool put_back = false;
  bool image_given_back = false;
  uint32_t unread_restores = 0;
  // A fetch reads the picture: whether its image was given away before.
  bool NoteRead() {
    if (put_back) unread_restores = 0;
    return std::exchange(image_given_back, false);
  }
  Diligent::ITextureView* PackedArrayView() const { return packed_array_view_; }
  // A render target view of one slice of the packed texture, which is created on first use.
  Diligent::ITextureView* PackedSliceView(Diligent::IRenderDevice* device, uint32_t slice);

  // D-next-13: takes the image of a color target of the same format and size and gives it this texture's (a 2D texture
  // of one slice), as a copy that swaps red and blue or not. False, with nothing changed, if a view could not be created.
  bool ExchangeImage(HostTarget& target, bool swap_red_blue);
  // The image, about to be written whole, to hold red and blue the other way round than the texture, or not, its views
  // set for that (D-next-20): a copy that swaps them then does not, and the image can go back to a target as it is. False,
  // with nothing changed, if it is not a 2D texture of one slice or a view could not be created.
  bool SetRedBlueSwapped(bool swapped);
  // The image has red and blue the other way round than the texture, whose views (`srv`, ArrayView) swap them: a copy
  // into it (SliceView) swaps them once more.
  bool red_blue_swapped = false;
  // The image as it is, for the target it came from (HostTarget::content).
  Diligent::ITextureView* ImageView() const { return image_.flat ? image_.flat.RawPtr() : srv; }

 private:
  friend class ResolvedTextures;
  Diligent::ITextureView* array_view_ = nullptr;
  ColorImage image_;  // `texture` and its views once exchanged (D-next-13)
  Diligent::RefCntAutoPtr<Diligent::ITextureView> slice_0_;
  std::vector<Diligent::RefCntAutoPtr<Diligent::ITextureView>> slice_views_;
  Diligent::RefCntAutoPtr<Diligent::ITexture> packed_;
  Diligent::ITextureView* packed_array_view_ = nullptr;
  std::vector<Diligent::RefCntAutoPtr<Diligent::ITextureView>> packed_slice_views_;
};

class ResolvedTextures {
 public:
  void Initialize(Diligent::IRenderDevice* device, const RenderScale& scale) {
    device_ = device;
    scale_ = scale;
    shadow_scale_ = scale;
    reduced_scale_ = scale;
  }
  // The scale of the textures resolved from shadow maps (D92).
  void SetShadowScale(const RenderScale& scale) { shadow_scale_ = scale; }
  // The scale of the reduced variants (D159): the reduced targets' (D49).
  void SetReducedScale(const RenderScale& scale) { reduced_scale_ = scale; }
  // The 2_10_10_10 textures as RGBA8 (Profile::resolve_2_10_10_10_as_8_8_8_8, D-next-13).
  void SetEightBit2101010(bool on) { eight_bit_2101010_ = on; }
  // Watches the guest memory the resolved textures cover, through the invalidation callbacks of the memory
  // `memory` mirrors (D70, D74); nullptr stops. The callbacks report on guest threads; the ranges are applied on
  // the renderer's thread, by the next call below.
  void Watch(GuestMemory* memory);
  // `address` is the GPU (physical) base address, as fetch constants hold it; the size is the guest
  // texture's, `slices` 6 for a cube. Created on first use, at the render scale, with `shadow` at the shadow
  // scale (resolved from shadow maps, D92), with `native` at scale 1 (resolved through a reduced copy of the screen,
  // D127), with `reduced` at the reduced scale (resolved from a reduced target of a view over two frames, D159);
  // nullptr for an unknown format.
  // With `volume` a 3D texture of `slices` depth (D-next-3).
  ResolvedTexture* GetOrCreate(uint32_t address, uint32_t guest_format, uint32_t width, uint32_t height,
                               uint32_t slices, bool cube = false, bool shadow = false, bool native = false,
                               bool reduced = false, bool volume = false);
  ResolvedTexture* Find(uint32_t address, uint32_t guest_format, uint32_t width, uint32_t height,
                        uint32_t slices, bool cube = false, bool shadow = false, bool native = false,
                        bool reduced = false, bool volume = false);
  // The texture most recently resolved to `address`, whatever its format and size; with `cube`, only
  // among the cube textures, or only among the others. nullptr if that one was invalidated (D70): the guest
  // memory holds newer data.
  ResolvedTexture* FindNewest(uint32_t address);
  ResolvedTexture* FindNewest(uint32_t address, bool cube);
  // The 3D texture most recently resolved to `address` (D-next-3), as FindNewest.
  ResolvedTexture* FindNewestVolume(uint32_t address);
  // After a resolve into `texture`, which covers `guest_bytes` of guest memory: the newest at its address,
  // valid again, and that memory watched (D70).
  void Touch(ResolvedTexture* texture, uint32_t guest_bytes);
  // Sampled or presented this frame (D52).
  void MarkUsed(ResolvedTexture* texture) { texture->last_used = frame_; }
  // Invalidates the textures the guest memory ranges queued by the watch overlap: always for a CPU write, else if the
  // guest's data there changed since the resolve (D74). The calls above apply them first; cheap when none is queued.
  void ApplyInvalidations();
  // Changes whenever what FindNewest returns may have changed (D83): a texture created, resolved to, invalidated or
  // freed.
  uint64_t generation() const { return generation_; }
  void Changed() { ++generation_; }  // a texture's image or views replaced (D-next-20)
  // A fetch found no valid resolved texture at `address`: if a resolve wrote there and its texture was invalidated
  // (D70) or freed (D52) since, the draw reads the guest's memory, which no resolve wrote. Counted, and the first
  // such addresses logged: the diagnosis of a texture the game resolved once and still samples.
  void NoteGuestRead(uint32_t address);
  uint32_t TakeGoneReads() {
    uint32_t reads = gone_reads_;
    gone_reads_ = 0;
    return reads;
  }
  size_t count() const { return textures_.size(); }
  // Textures invalidated since the last call, for the log.
  uint32_t TakeInvalidated() {
    uint32_t invalidated = invalidated_;
    invalidated_ = 0;
    return invalidated;
  }
  // Textures kept since the last call: their memory was allocated, released or reprotected, its data unchanged
  // (D74).
  uint32_t TakeKept() {
    uint32_t kept = kept_;
    kept_ = 0;
    return kept;
  }
  uint64_t bytes() const;  // of the host textures, for the log
  // D171: the guest memory at a GPU address through the view the watches do not protect (nullptr before Watch), for
  // writing a resolve back into it; then ReadBackDone records what that memory now holds, so that an allocation or a
  // protection change that leaves it so keeps the texture (D74).
  uint8_t* GuestData(uint32_t address) const;
  void ReadBackDone(ResolvedTexture& texture) { texture.guest_hash = HashGuest(texture); }
  // After a frame: every 600 frames, the textures not used for `unused_frames` are freed if invalidated, or while
  // all the resolved textures take more than `keep_bytes`, the least recently used first (D96). Pointers to them
  // become invalid.
  Freed EndFrame(uint64_t unused_frames, uint64_t keep_bytes);

 private:
  // Address, format, width, height, slices, cube, shadow, native, reduced, volume.
  using Key = std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, bool, bool, bool, bool, bool>;
  // The memory's invalidation callback: queues the range. `exact_range`: not a CPU write (an allocation, a
  // release, a protection change, a file read).
  static std::pair<uint32_t, uint32_t> OnMemoryInvalidated(void* context, uint32_t start, uint32_t length,
                                                           bool exact_range);
  uint64_t HashGuest(const ResolvedTexture& texture) const;

  Diligent::IRenderDevice* device_ = nullptr;
  RenderScale scale_, shadow_scale_, reduced_scale_;
  bool eight_bit_2101010_ = false;
  std::map<Key, ResolvedTexture> textures_;
  uint64_t counter_ = 0;
  uint64_t generation_ = 1;
  uint64_t frame_ = 0;
  GuestMemory* memory_ = nullptr;
  // The guest memory's write listener (the SDK's write watch, D195), and its registration.
  struct Listener final : rex::IPhysicalWriteListener {
    ResolvedTextures* self = nullptr;
    rex::PhysicalRange OnPhysicalWrite(rex::PhysicalRange range, bool exact) override {
      auto kept = OnMemoryInvalidated(self, range.address, range.length, exact);
      return {kept.first, kept.second};
    }
  };
  Listener listener_;
  rex::ScopeGuard watch_;
  std::mutex pending_mutex_;
  struct Range {
    uint32_t first, last;
    bool cpu_write;
  };
  std::vector<Range> pending_;  // guarded by pending_mutex_
  std::vector<Range> applying_;
  std::atomic<bool> has_pending_{false};
  uint32_t invalidated_ = 0, logged_invalidations_ = 0, kept_ = 0, logged_kept_ = 0;
  // The addresses resolves wrote whose textures are gone (invalidated or freed), until a resolve writes there again.
  struct Gone {
    uint32_t width, height, format;
    uint64_t last_resolve_frame, gone_frame;
    bool freed;
    bool logged;
  };
  std::map<uint32_t, Gone> gone_;
  uint32_t gone_reads_ = 0, logged_gone_reads_ = 0;
  void NoteGone(const ResolvedTexture& texture, bool freed);
  // D147: the guest memory's pages from `address` that no other watched resolved texture covers are no longer
  // always watched for a resolve (GuestMemory::ResolveReleased).
  void ReleasePages(uint32_t address, uint32_t guest_bytes);
};

// Whether a fetch of this guest format can read what a resolve wrote: not a block-compressed one, as a resolve never
// writes blocks of 4x4 texels; such a fetch reads the guest's data even at a resolve destination's address (D70).
bool ResolvableFormat(uint32_t texture_format);

// Host formats for guest formats (as the SDK's Vulkan backend chooses them). D24S8 depth is D24_UNORM_S8_UINT where the
// device has it as a depth target it can sample (`unorm24`), D32_FLOAT_S8X24_UINT otherwise, as D24FS8 always is (D103).
Diligent::TEXTURE_FORMAT HostColorFormat(uint32_t color_render_target_format);
Diligent::TEXTURE_FORMAT HostDepthFormat(uint32_t depth_render_target_format, bool unorm24);
// Whether the device has D24_UNORM_S8_UINT as a depth target it can sample (AMD's drivers do not, D103).
bool DepthUnorm24Supported(Diligent::IRenderDevice* device);
Diligent::TEXTURE_FORMAT HostTextureFormat(uint32_t texture_format);

}  // namespace native_x_renderer

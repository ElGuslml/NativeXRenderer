// NativeXRenderer - see targets.h.

#include "targets.h"
#include "sdk.h"

#include "guest_memory.h"
#include "internal.h"

#include <rex/xenos/texture.h>
#include <rex/xenos/format.h>
#include <rex/xenos/fetch.h>
#include <rex/xenos/state.h>
#include <rex/xenos/packet.h>
#include <rex/logging/log_category.h>

#include "GraphicsAccessories.hpp"

#include <xxhash.h>

#include <algorithm>
#include <set>
#include <string>

namespace native_x_renderer {

using namespace Diligent;

GuestSurface ReadSurface(const uint8_t* base, uint32_t object, bool depth, const ObjectLayout& layout) {
  GuestSurface s;
  if (!object) return s;
  s.object = object;
  s.depth = depth;
  s.surface_info = internal::Load32(base, object + layout.surface_info);
  s.info = internal::Load32(base, object + layout.surface_color_depth_info);
  uint32_t size = internal::Load32(base, object + layout.surface_size);
  s.width = layout.surface_width_minus_one.Get(size) + 1;
  s.height = layout.surface_height_minus_one.Get(size) + 1;
  return s;
}

TEXTURE_FORMAT HostColorFormat(uint32_t format) {
  switch (xenos::ColorRenderTargetFormat(format)) {
    case xenos::ColorRenderTargetFormat::k_8_8_8_8:
    case xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA:
    case xenos::ColorRenderTargetFormat::k_2_10_10_10:
    case xenos::ColorRenderTargetFormat::k_2_10_10_10_AS_10_10_10_10:
      return TEX_FORMAT_RGBA8_UNORM;
    case xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT:
    case xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16:
    case xenos::ColorRenderTargetFormat::k_16_16_16_16_FLOAT:
      return TEX_FORMAT_RGBA16_FLOAT;
    case xenos::ColorRenderTargetFormat::k_16_16:
      return TEX_FORMAT_RG16_SNORM;
    case xenos::ColorRenderTargetFormat::k_16_16_16_16:
      return TEX_FORMAT_RGBA16_SNORM;
    case xenos::ColorRenderTargetFormat::k_16_16_FLOAT:
      return TEX_FORMAT_RG16_FLOAT;
    case xenos::ColorRenderTargetFormat::k_32_FLOAT:
      return TEX_FORMAT_R32_FLOAT;
    case xenos::ColorRenderTargetFormat::k_32_32_FLOAT:
      return TEX_FORMAT_RG32_FLOAT;
    default:
      return TEX_FORMAT_UNKNOWN;
  }
}

TEXTURE_FORMAT HostDepthFormat(uint32_t format, bool unorm24) {
  return xenos::DepthRenderTargetFormat(format) == xenos::DepthRenderTargetFormat::kD24FS8 || !unorm24
             ? TEX_FORMAT_D32_FLOAT_S8X24_UINT
             : TEX_FORMAT_D24_UNORM_S8_UINT;
}

bool DepthUnorm24Supported(IRenderDevice* device) {
  constexpr BIND_FLAGS kNeeded = BIND_DEPTH_STENCIL | BIND_SHADER_RESOURCE;
  return (device->GetTextureFormatInfoExt(TEX_FORMAT_D24_UNORM_S8_UINT).BindFlags & kNeeded) == kNeeded;
}

void RenderTargets::Initialize(IRenderDevice* device, const RenderScale& scale) {
  device_ = device;
  scale_ = scale;
  reduced_scale_ = scale;
  shadow_scale_ = scale;
  depth_unorm24_ = DepthUnorm24Supported(device);
  if (!depth_unorm24_) {
    REXLOG_INFO("[native_x_renderer] the device has no D24_UNORM_S8_UINT depth targets: the guest's D24S8 depth is "
                "D32_FLOAT_S8X24_UINT (D103)");
  }
}

TEXTURE_FORMAT HostTextureFormat(uint32_t format) {
  switch (xenos::TextureFormat(format)) {
    case xenos::TextureFormat::k_8:
      return TEX_FORMAT_R8_UNORM;
    case xenos::TextureFormat::k_8_8:
      return TEX_FORMAT_RG8_UNORM;
    case xenos::TextureFormat::k_8_8_8_8:
    case xenos::TextureFormat::k_8_8_8_8_AS_16_16_16_16:
    case xenos::TextureFormat::k_5_6_5:
    case xenos::TextureFormat::k_1_5_5_5:
    case xenos::TextureFormat::k_4_4_4_4:
      return TEX_FORMAT_RGBA8_UNORM;
    case xenos::TextureFormat::k_2_10_10_10:
    case xenos::TextureFormat::k_2_10_10_10_AS_16_16_16_16:
      return TEX_FORMAT_RGB10A2_UNORM;
    case xenos::TextureFormat::k_10_11_11:
    case xenos::TextureFormat::k_11_11_10:
      return TEX_FORMAT_R11G11B10_FLOAT;
    case xenos::TextureFormat::k_16:
      return TEX_FORMAT_R16_UNORM;
    case xenos::TextureFormat::k_16_16:
      return TEX_FORMAT_RG16_UNORM;
    case xenos::TextureFormat::k_16_16_16_16:
      return TEX_FORMAT_RGBA16_UNORM;
    case xenos::TextureFormat::k_16_FLOAT:
    case xenos::TextureFormat::k_16_EXPAND:
      return TEX_FORMAT_R16_FLOAT;
    case xenos::TextureFormat::k_16_16_FLOAT:
    case xenos::TextureFormat::k_16_16_EXPAND:
      return TEX_FORMAT_RG16_FLOAT;
    case xenos::TextureFormat::k_16_16_16_16_FLOAT:
    case xenos::TextureFormat::k_16_16_16_16_EXPAND:
      return TEX_FORMAT_RGBA16_FLOAT;
    case xenos::TextureFormat::k_32_FLOAT:
    case xenos::TextureFormat::k_24_8:
    case xenos::TextureFormat::k_24_8_FLOAT:
      return TEX_FORMAT_R32_FLOAT;
    case xenos::TextureFormat::k_32_32_FLOAT:
      return TEX_FORMAT_RG32_FLOAT;
    case xenos::TextureFormat::k_32_32_32_32_FLOAT:
      return TEX_FORMAT_RGBA32_FLOAT;
    default:
      return TEX_FORMAT_UNKNOWN;
  }
}

// Keyed by the EDRAM storage format, as the SDK does: the color formats "_AS_" only change what resolves convert
// the data to, and the XDK rewrites a surface's format between its draws and its resolve (xdk-d3d-reference.md).
RenderTargets::SurfaceTuple RenderTargets::SurfaceKey(const GuestSurface& s) {
  uint32_t guest_format =
      s.depth ? s.format() : uint32_t(xenos::GetStorageColorFormat(xenos::ColorRenderTargetFormat(s.format())));
  return {s.depth, s.edram_base(), s.pitch(), s.msaa(), guest_format, s.width, s.height};
}

HostTarget* RenderTargets::FindMsaaAlias(const GuestSurface& s, uint32_t& samples_x, uint32_t& samples_y) {
  if (!s || !s.msaa()) return nullptr;
  samples_x = s.msaa() >= 2 ? 2 : 1;
  samples_y = 2;
  SurfaceTuple key = SurfaceKey(s);
  HostTarget* found = nullptr;
  for (auto& [target_key, target] : targets_) {
    const SurfaceTuple& t = std::get<0>(target_key);
    // A reduced target too (D121): the surface last drawn in an upscaled view is there.
    if (std::get<1>(target_key) == Kind::kShadow || !target.texture || std::get<0>(t) != s.depth) continue;
    if (std::get<1>(t) != std::get<1>(key) || std::get<3>(t) != 0 || std::get<4>(t) != std::get<4>(key)) continue;
    if (std::get<2>(t) != s.pitch() * samples_x) continue;
    if (!found || target.written > found->written) found = &target;
  }
  if (found) found->last_used = frame_;
  return found;
}

HostTarget* RenderTargets::FindColorOverDepth(const GuestSurface& s, Kind kind, uint64_t written) {
  if (!s || !s.depth || s.msaa()) return nullptr;
  constexpr uint32_t k8888 = uint32_t(xenos::ColorRenderTargetFormat::k_8_8_8_8);
  // The targets are ordered by their key: the single-sampled k_8_8_8_8 color ones at this base and pitch are one run
  // (any size first: none is 0x0). Every draw with depth asks (D122: walking them all was 1 % of the renderer).
  HostTarget* found = nullptr;
  Key from{SurfaceTuple{false, s.edram_base(), s.pitch(), 0, k8888, 0, 0}, Kind::kRender};
  for (auto it = targets_.lower_bound(from); it != targets_.end(); ++it) {
    const SurfaceTuple& t = std::get<0>(it->first);
    if (std::get<0>(t) || std::get<1>(t) != s.edram_base() || std::get<2>(t) != s.pitch() || std::get<3>(t) != 0 ||
        std::get<4>(t) != k8888) {
      break;
    }
    HostTarget& target = it->second;
    if (std::get<1>(it->first) != kind || !target.texture || target.written <= written) continue;
    if (!found || target.written > found->written) found = &target;
  }
  return found;
}

HostTarget* RenderTargets::FindDepthUnderColor(const GuestSurface& s, Kind kind) {
  if (!s || s.depth || s.msaa()) return nullptr;
  HostTarget* found = nullptr;
  Key from{SurfaceTuple{true, s.edram_base(), s.pitch(), 0, 0, 0, 0}, Kind::kRender};
  for (auto it = targets_.lower_bound(from); it != targets_.end(); ++it) {
    const SurfaceTuple& t = std::get<0>(it->first);
    if (std::get<1>(t) != s.edram_base() || std::get<2>(t) != s.pitch() || std::get<3>(t) != 0) break;
    HostTarget& target = it->second;
    if (std::get<1>(it->first) != kind || !target.texture) continue;
    if (!found || target.written > found->written) found = &target;
  }
  return found;
}

HostTarget* RenderTargets::Find(const GuestSurface& s, Kind kind) {
  if (!s) return nullptr;
  auto it = targets_.find(Key{SurfaceKey(s), kind});
  return it != targets_.end() && it->second.texture ? &it->second : nullptr;
}

HostTarget* RenderTargets::Get(const GuestSurface& s, Kind kind) {
  if (!s) return nullptr;
  Key key{SurfaceKey(s), kind};
  for (const Recent& recent : recent_) {
    if (recent.target && recent.key == key) {
      recent.target->last_used = frame_;
      return recent.target;
    }
  }
  auto remember = [&](HostTarget* found) {
    recent_[recent_next_] = {key, found};
    recent_next_ = (recent_next_ + 1) % uint32_t(recent_.size());
    return found;
  };
  uint32_t guest_format = std::get<4>(std::get<0>(key));
  bool reduced = kind == Kind::kReduced, shadow = kind == Kind::kShadow, native = kind == Kind::kNative;
  auto it = targets_.find(key);
  if (it != targets_.end()) {
    it->second.last_used = frame_;
    return it->second.texture ? remember(&it->second) : nullptr;
  }
  HostTarget& target = targets_[key];
  target.last_used = frame_;

  TEXTURE_FORMAT format = s.depth ? HostDepthFormat(guest_format, depth_unorm24_) : HostColorFormat(guest_format);
  if (format == TEX_FORMAT_UNKNOWN) {
    REXLOG_WARN("[native_x_renderer] render target format {} not supported", guest_format);
    return nullptr;
  }
  TextureDesc desc;
  std::string name = std::string(s.depth ? "NativeXRenderer depth " : "NativeXRenderer color ") + std::to_string(s.width) +
                     "x" + std::to_string(s.height) + " base " + std::to_string(s.edram_base()) +
                     (reduced ? " reduced" : shadow ? " shadow" : native ? " native" : "");
  static const RenderScale kNativeScale;
  const RenderScale& scale = reduced ? reduced_scale_ : shadow ? shadow_scale_ : native ? kNativeScale : scale_;
  desc.Name = name.c_str();
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = scale.HostWidth(s.width);
  desc.Height = scale.HostHeight(s.height);
  desc.Format = format;
  // Without the game's MSAA (D31, D60): one sample per pixel, whatever the surface has. On the console MSAA
  // is what splits a scene into EDRAM tiles; NativeXRenderer antialiases with its own techniques.
  desc.SampleCount = 1;
  desc.BindFlags = BIND_SHADER_RESOURCE | (s.depth ? BIND_DEPTH_STENCIL : BIND_RENDER_TARGET);
  device_->CreateTexture(desc, nullptr, &target.texture);
  if (!target.texture) {
    REXLOG_ERROR("[native_x_renderer] could not create the render target {}", name);
    return nullptr;
  }
  target.view = target.texture->GetDefaultView(s.depth ? TEXTURE_VIEW_DEPTH_STENCIL : TEXTURE_VIEW_RENDER_TARGET);
  target.srv = target.texture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  if (s.depth) {
    TextureViewDesc stencil;
    stencil.ViewType = TEXTURE_VIEW_SHADER_RESOURCE;
    stencil.Format = format == TEX_FORMAT_D32_FLOAT_S8X24_UINT ? TEX_FORMAT_X32_TYPELESS_G8X24_UINT
                                                               : TEX_FORMAT_X24_TYPELESS_G8_UINT;
    target.texture->CreateView(stencil, &target.stencil_srv);
  }
  target.width = desc.Width;
  target.height = desc.Height;
  target.guest_width = s.width;
  target.guest_height = s.height;
  target.samples = desc.SampleCount;
  target.format = format;
  target.depth = s.depth;
  target.depth_float24 =
      s.depth && xenos::DepthRenderTargetFormat(guest_format) == xenos::DepthRenderTargetFormat::kD24FS8;
  target.reduced = reduced;
  target.shadow = shadow;
  target.native = native;
  target.scale = scale;
  REXLOG_INFO("[native_x_renderer] new render target: {} (pitch {}, {}x MSAA in the guest, guest format {}; {}x{} on the "
              "host)",
              name, s.pitch(), s.samples(), guest_format, desc.Width, desc.Height);
  return &target;
}

ITextureView* ResolvedTexture::SliceView(uint32_t slice) {
  if (!texture || slice >= slices) return nullptr;
  if (slice_views_.empty()) slice_views_.resize(slices);
  RefCntAutoPtr<ITextureView>& view = slice_views_[slice];
  if (!view) {
    TextureViewDesc desc;
    desc.ViewType = TEXTURE_VIEW_RENDER_TARGET;
    if (volume) {
      // One depth slice of a 3D texture (D-next-3).
      desc.TextureDim = RESOURCE_DIM_TEX_3D;
      desc.FirstDepthSlice = slice;
      desc.NumDepthSlices = 1;
    } else {
      desc.TextureDim = RESOURCE_DIM_TEX_2D_ARRAY;
      desc.FirstArraySlice = slice;
      desc.NumArraySlices = 1;
    }
    texture->CreateView(desc, &view);
  }
  return view;
}

bool ColorImage::MakeViews(bool swapped) {
  auto make = [this](RefCntAutoPtr<ITextureView>& view, RESOURCE_DIMENSION dimension, bool swap) {
    if (view) return true;
    TextureViewDesc desc;
    desc.ViewType = TEXTURE_VIEW_SHADER_RESOURCE;
    desc.TextureDim = dimension;
    desc.FirstArraySlice = 0;
    desc.NumArraySlices = 1;
    if (swap) {
      desc.Swizzle = {TEXTURE_COMPONENT_SWIZZLE_B, TEXTURE_COMPONENT_SWIZZLE_G, TEXTURE_COMPONENT_SWIZZLE_R,
                      TEXTURE_COMPONENT_SWIZZLE_A};
    }
    texture->CreateView(desc, &view);
    return view != nullptr;
  };
  return make(flat, RESOURCE_DIM_TEX_2D, false) && make(array, RESOURCE_DIM_TEX_2D_ARRAY, false) &&
         (!swapped || (make(swapped_flat, RESOURCE_DIM_TEX_2D, true) &&
                       make(swapped_array, RESOURCE_DIM_TEX_2D_ARRAY, true)));
}

bool ResolvedTexture::ExchangeImage(HostTarget& target, bool swap_red_blue) {
  if (cube || volume || slices != 1 || !target.texture || !SliceView(0)) return false;
  if (!image_.texture) {
    image_.texture = texture;
    image_.target = slice_views_[0];
  }
  if (!target.image_.texture) {
    target.image_.texture = target.texture;
    target.image_.target = target.view;
  }
  if (!image_.MakeViews(false) || !target.image_.MakeViews(swap_red_blue)) return false;
  std::swap(image_, target.image_);
  texture = image_.texture;
  slice_views_[0] = image_.target;
  slice_0_ = swap_red_blue ? image_.swapped_flat : image_.flat;
  srv = slice_0_;
  array_view_ = swap_red_blue ? image_.swapped_array : image_.array;
  red_blue_swapped = swap_red_blue;
  target.texture = target.image_.texture;
  target.view = target.image_.target;
  target.srv = target.image_.flat;
  return true;
}

bool ResolvedTexture::SetRedBlueSwapped(bool swapped) {
  if (red_blue_swapped == swapped) return true;
  if (cube || volume || slices != 1 || !SliceView(0)) return false;
  if (!image_.texture) {
    image_.texture = texture;
    image_.target = slice_views_[0];
  }
  if (!image_.MakeViews(swapped)) return false;
  slice_0_ = swapped ? image_.swapped_flat : image_.flat;
  srv = slice_0_;
  array_view_ = swapped ? image_.swapped_array : image_.array;
  red_blue_swapped = swapped;
  return true;
}

HostTarget* RenderTargets::HolderOf(const ITexture* image) {
  for (auto& [key, target] : targets_) {
    if (target.content && target.content->GetTexture() == image) return &target;
  }
  return nullptr;
}

ITextureView* ResolvedTexture::PackedSliceView(IRenderDevice* device, uint32_t slice) {
  if (!texture || cube || volume || slice >= slices) return nullptr;
  if (!packed_) {
    TextureDesc desc;
    std::string name = std::string("NativeXRenderer resolve packed ") + std::to_string(guest_width) + "x" +
                       std::to_string(guest_height) + "x" + std::to_string(slices);
    desc.Name = name.c_str();
    desc.Type = RESOURCE_DIM_TEX_2D_ARRAY;
    desc.Width = width;
    desc.Height = height;
    desc.ArraySize = slices;
    desc.Format = TEX_FORMAT_RGBA8_UNORM;
    desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    device->CreateTexture(desc, nullptr, &packed_);
    if (!packed_) return nullptr;
    packed_array_view_ = packed_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    packed_slice_views_.resize(slices);
  }
  RefCntAutoPtr<ITextureView>& view = packed_slice_views_[slice];
  if (!view) {
    TextureViewDesc desc;
    desc.ViewType = TEXTURE_VIEW_RENDER_TARGET;
    desc.TextureDim = RESOURCE_DIM_TEX_2D_ARRAY;
    desc.FirstArraySlice = slice;
    desc.NumArraySlices = 1;
    packed_->CreateView(desc, &view);
  }
  return view;
}

void ResolvedTextures::Watch(GuestMemory* memory) {
  watch_ = {};
  memory_ = memory;
  listener_.self = this;
  if (memory_ && internal::Guest().watch) watch_ = internal::Guest().watch->AddWriteListener(listener_);
}

std::pair<uint32_t, uint32_t> ResolvedTextures::OnMemoryInvalidated(void* context, uint32_t start, uint32_t length,
                                                                    bool exact_range) {
  // A guest thread, in the global critical region, for a page some listener watches: a CPU write to it (not
  // exact: the page written), or an allocation, a release, a protection change, a file read (exact). The pages a
  // resolve covers are watched (ResolveWritten).
  auto* self = static_cast<ResolvedTextures*>(context);
  if (length) {
    uint32_t first = start, last = start + (length - 1);
    bool cpu_write = !exact_range;
    std::lock_guard lock(self->pending_mutex_);
    auto& pending = self->pending_;
    if (!pending.empty() && pending.back().cpu_write == cpu_write && first <= pending.back().last + 1 &&
        last + 1 >= pending.back().first) {
      pending.back() = {std::min(first, pending.back().first), std::max(last, pending.back().last), cpu_write};
    } else {
      pending.push_back({first, last, cpu_write});
    }
    self->has_pending_.store(true, std::memory_order_release);
  }
  // Whatever the others unwatch.
  return {0, UINT32_MAX};
}

uint8_t* ResolvedTextures::GuestData(uint32_t address) const {
  return memory_ ? internal::PhysicalPointer(address) : nullptr;
}

uint64_t ResolvedTextures::HashGuest(const ResolvedTexture& texture) const {
  const uint8_t* data = memory_ ? internal::PhysicalPointer(texture.address) : nullptr;
  return data && texture.guest_bytes ? XXH3_64bits(data, texture.guest_bytes) : 0;
}

void ResolvedTextures::ApplyInvalidations() {
  if (!has_pending_.load(std::memory_order_acquire)) return;
  {
    std::lock_guard lock(pending_mutex_);
    applying_.swap(pending_);
    has_pending_.store(false, std::memory_order_relaxed);
  }
  for (auto& [key, texture] : textures_) {
    if (!texture.texture || texture.invalidated || !texture.guest_bytes) continue;
    uint32_t first = texture.address, last = texture.address + (texture.guest_bytes - 1);
    bool cpu_write = false, other = false;
    uint32_t range_first = 0, range_last = 0;
    for (const Range& range : applying_) {
      if (range.first > last || range.last < first) continue;
      (range.cpu_write ? cpu_write : other) = true;
      range_first = range.first;
      range_last = range.last;
      if (cpu_write) break;
    }
    if (!cpu_write && !other) continue;
    if (!cpu_write && HashGuest(texture) == texture.guest_hash) {
      // Allocated, released or reprotected, with its data unchanged: as on the console, the memory still holds
      // the resolve. Watched again, so that the CPU's next write is reported (D74).
      ++kept_;
      if (logged_kept_ < 32) {
        ++logged_kept_;
        REXLOG_INFO("[native_x_renderer] resolve target {:#x} {}x{}x{} guest format {} kept: guest memory "
                    "{:#x}-{:#x} allocated, released or reprotected with its data unchanged, {} frames after its "
                    "last resolve{}",
                    texture.address, texture.guest_width, texture.guest_height, texture.slices, texture.guest_format,
                    range_first, range_last, frame_ - texture.last_resolve_frame,
                    logged_kept_ == 32 ? " (not logged again)" : "");
      }
      memory_->ResolveWritten(texture.address, texture.guest_bytes);
      texture.watched = true;
      continue;
    }
    texture.invalidated = true;
    texture.watched = false;
    ReleasePages(texture.address, texture.guest_bytes);  // D147: its memory is the game's again
    ++generation_;
    ++invalidated_;
    NoteGone(texture, false);
    if (logged_invalidations_ < 32) {
      ++logged_invalidations_;
      REXLOG_INFO("[native_x_renderer] resolve target {:#x} {}x{}x{} guest format {} invalidated: guest memory "
                  "{:#x}-{:#x} {}, {} frames after its last resolve{}",
                  texture.address, texture.guest_width, texture.guest_height, texture.slices, texture.guest_format,
                  range_first, range_last,
                  cpu_write ? "written by the CPU" : "allocated, released or read into with new data",
                  frame_ - texture.last_resolve_frame, logged_invalidations_ == 32 ? " (not logged again)" : "");
    }
  }
  applying_.clear();
}

void ResolvedTextures::Touch(ResolvedTexture* texture, uint32_t guest_bytes) {
  ApplyInvalidations();  // what happened before this resolve
  texture->last_resolve = ++counter_;
  texture->put_back = texture->image_given_back = false;
  ++generation_;
  texture->last_used = frame_;
  texture->last_resolve_frame = frame_;
  texture->invalidated = false;
  gone_.erase(texture->address);
  // Marking the pages again each resolve walks them in three heaps; nothing unwatches them without the watch
  // reporting it, which clears `watched`.
  if (texture->watched && texture->guest_bytes == guest_bytes) return;
  const uint32_t old_bytes = texture->watched ? texture->guest_bytes : 0;
  texture->guest_bytes = guest_bytes;
  texture->watched = memory_ && guest_bytes;
  if (texture->watched) {
    memory_->ResolveWritten(texture->address, guest_bytes);
    texture->guest_hash = HashGuest(*texture);
  }
  // A smaller resolve there now: the rest is no longer this texture's (D147).
  if (old_bytes > guest_bytes) ReleasePages(texture->address + guest_bytes, old_bytes - guest_bytes);
}

void ResolvedTextures::ReleasePages(uint32_t address, uint32_t guest_bytes) {
  if (!memory_ || !guest_bytes) return;
  // Page by page (4 KB, guest memory's): one another watched resolved texture still covers stays always watched.
  const uint64_t last_page = (uint64_t(address) + guest_bytes - 1) >> 12;
  for (uint64_t page = address >> 12; page <= last_page; ++page) {
    bool covered = false;
    for (const auto& [key, other] : textures_) {
      if (!other.watched || other.invalidated || !other.guest_bytes) continue;
      if (page >= (other.address >> 12) && page <= ((uint64_t(other.address) + other.guest_bytes - 1) >> 12)) {
        covered = true;
        break;
      }
    }
    if (!covered) memory_->ResolveReleased(uint32_t(page << 12), 1u << 12);
  }
}

bool ResolvableFormat(uint32_t texture_format) {
  // DXT, DXN, CTX1 and the like: blocks of 4x4 texels. The formats that read a 32-bit word as several narrower
  // texels (k_32_AS_8, ...) are blocks of one row and may read a resolve.
  const rex::xenos::FormatInfo* info = rex::xenos::FormatInfo::Get(texture_format);
  return info && info->block_height == 1;
}

ResolvedTexture* ResolvedTextures::GetOrCreate(uint32_t address, uint32_t guest_format, uint32_t width,
                                               uint32_t height, uint32_t slices, bool cube, bool shadow, bool native,
                                               bool reduced, bool volume) {
  ApplyInvalidations();
  if (cube) slices = 6;
  Key key{address, guest_format, width, height, slices, cube, shadow, native, reduced, volume};
  auto it = textures_.find(key);
  if (it != textures_.end()) return it->second.texture ? &it->second : nullptr;
  ResolvedTexture& texture = textures_[key];
  ++generation_;
  texture.last_used = frame_;
  TEXTURE_FORMAT format = HostTextureFormat(guest_format);
  if (format == TEX_FORMAT_RGB10A2_UNORM && eight_bit_2101010_) format = TEX_FORMAT_RGBA8_UNORM;  // D-next-13
  if (format == TEX_FORMAT_UNKNOWN) {
    REXLOG_WARN("[native_x_renderer] resolve to texture format {} not supported", guest_format);
    return nullptr;
  }
  TextureDesc desc;
  std::string name = std::string(cube     ? "NativeXRenderer resolve cube "
                                 : volume ? "NativeXRenderer resolve 3D "
                                          : "NativeXRenderer resolve ") +
                     std::to_string(width) + "x" + std::to_string(height) + "x" + std::to_string(slices) + " at " +
                     std::to_string(address) + (shadow ? " shadow" : native ? " native" : reduced ? " reduced" : "");
  static const RenderScale kNativeScale;
  const RenderScale& scale = shadow ? shadow_scale_ : native ? kNativeScale : reduced ? reduced_scale_ : scale_;
  desc.Name = name.c_str();
  // A cube is a 2D array of six faces that can also be viewed as a cube (its default view); a volume a 3D texture,
  // each resolve one depth slice (D-next-3).
  desc.Type = cube ? RESOURCE_DIM_TEX_CUBE : volume ? RESOURCE_DIM_TEX_3D : RESOURCE_DIM_TEX_2D_ARRAY;
  desc.Width = scale.HostWidth(width);
  desc.Height = scale.HostHeight(height);
  if (volume) {
    desc.Depth = slices;
  } else {
    desc.ArraySize = slices;
  }
  desc.Format = format;
  desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
  device_->CreateTexture(desc, nullptr, &texture.texture);
  if (!texture.texture) return nullptr;
  texture.array_view_ = texture.texture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  if (!cube && !volume) {
    TextureViewDesc slice_0;
    slice_0.ViewType = TEXTURE_VIEW_SHADER_RESOURCE;
    slice_0.TextureDim = RESOURCE_DIM_TEX_2D;
    slice_0.FirstArraySlice = 0;
    slice_0.NumArraySlices = 1;
    texture.texture->CreateView(slice_0, &texture.slice_0_);
    texture.srv = texture.slice_0_;
  }
  texture.width = desc.Width;
  texture.height = desc.Height;
  texture.guest_width = width;
  texture.guest_height = height;
  texture.slices = slices;
  texture.guest_format = guest_format;
  texture.format = format;
  texture.cube = cube;
  texture.volume = volume;
  texture.address = address;
  texture.scale = scale;
  texture.shadow = shadow;
  texture.native = native;
  texture.reduced = reduced;
  REXLOG_INFO("[native_x_renderer] new resolve target: {:#x} {}x{}x{}{}{} guest format {} ({}x{} on the host)",
              address, width, height, slices, cube ? " cube" : volume ? " 3D (D-next-3)" : "",
              shadow    ? " (shadow map)"
              : native  ? " (native: a reduced copy of the screen, D127)"
              : reduced ? " (reduced: from the reduced targets of a view over two frames, D159)"
                        : "",
              guest_format, desc.Width, desc.Height);
  return &texture;
}

ResolvedTexture* ResolvedTextures::Find(uint32_t address, uint32_t guest_format, uint32_t width, uint32_t height,
                                        uint32_t slices, bool cube, bool shadow, bool native, bool reduced,
                                        bool volume) {
  ApplyInvalidations();
  auto it = textures_.find(
      Key{address, guest_format, width, height, cube ? 6 : slices, cube, shadow, native, reduced, volume});
  return it != textures_.end() && it->second.texture ? &it->second : nullptr;
}

ResolvedTexture* ResolvedTextures::FindNewest(uint32_t address) {
  ApplyInvalidations();
  ResolvedTexture* newest = nullptr;
  for (auto it = textures_.lower_bound(Key{address, 0, 0, 0, 0, false, false, false, false, false});
       it != textures_.end() && std::get<0>(it->first) == address; ++it) {
    if (it->second.texture && (!newest || it->second.last_resolve > newest->last_resolve)) newest = &it->second;
  }
  return newest && !newest->invalidated ? newest : nullptr;
}

ResolvedTexture* ResolvedTextures::FindNewest(uint32_t address, bool cube) {
  ApplyInvalidations();
  ResolvedTexture* newest = nullptr;
  for (auto it = textures_.lower_bound(Key{address, 0, 0, 0, 0, false, false, false, false, false});
       it != textures_.end() && std::get<0>(it->first) == address; ++it) {
    if (it->second.texture && it->second.cube == cube && !it->second.volume &&
        (!newest || it->second.last_resolve > newest->last_resolve)) {
      newest = &it->second;
    }
  }
  return newest && !newest->invalidated ? newest : nullptr;
}

ResolvedTexture* ResolvedTextures::FindNewestVolume(uint32_t address) {
  ApplyInvalidations();
  ResolvedTexture* newest = nullptr;
  for (auto it = textures_.lower_bound(Key{address, 0, 0, 0, 0, false, false, false, false, false});
       it != textures_.end() && std::get<0>(it->first) == address; ++it) {
    if (it->second.texture && it->second.volume && (!newest || it->second.last_resolve > newest->last_resolve)) {
      newest = &it->second;
    }
  }
  return newest && !newest->invalidated ? newest : nullptr;
}

uint64_t TextureBytes(const TextureDesc& desc) {
  uint64_t bytes = 0;
  for (uint32_t mip = 0; mip < desc.MipLevels; ++mip) bytes += GetMipLevelProperties(desc, mip).MipSize;
  return bytes * desc.GetArraySize() * std::max(desc.SampleCount, 1u);
}

namespace {

// Every 600 frames, the entries not used for `unused_frames` are freed (D52). DiligentCore keeps their
// memory until the GPU is done with them. Entries without a texture (an unsupported format) stay, so that
// their warning is not logged again.
template <typename Map>
Freed FreeUnused(Map& map, uint64_t& frame, uint64_t unused_frames) {
  Freed freed;
  if (++frame % 600 != 0) return freed;
  for (auto it = map.begin(); it != map.end();) {
    if (it->second.texture && it->second.last_used + unused_frames < frame) {
      ++freed.count;
      freed.bytes += TextureBytes(it->second.texture->GetDesc());
      it = map.erase(it);
    } else {
      ++it;
    }
  }
  return freed;
}

template <typename Map>
uint64_t Bytes(const Map& map) {
  uint64_t bytes = 0;
  for (const auto& [key, entry] : map) {
    if (entry.texture) bytes += TextureBytes(entry.texture->GetDesc());
  }
  return bytes;
}

}  // namespace

uint64_t RenderTargets::bytes() const { return Bytes(targets_); }

uint64_t ResolvedTextures::bytes() const {
  uint64_t bytes = Bytes(textures_);
  for (const auto& [key, entry] : textures_) {
    if (entry.packed_) bytes += TextureBytes(entry.packed_->GetDesc());
  }
  return bytes;
}

Freed RenderTargets::EndFrame(uint64_t unused_frames) {
  Freed freed = FreeUnused(targets_, frame_, unused_frames);
  if (freed.count) recent_ = {};
  return freed;
}

Freed ResolvedTextures::EndFrame(uint64_t unused_frames, uint64_t keep_bytes) {
  Freed freed;
  if (++frame_ % 600 != 0) return freed;
  // The textures not used for `unused_frames` (D52). An invalidated one is freed: its memory holds newer data, so no
  // fetch finds it again. One that still holds its resolve is what the console's memory would still hold, and the
  // game may sample it any time later (GH Metallica's post-processing mask, resolved once and sampled only in its
  // pause menu and a few moments of a song): those are kept while all the resolved textures take at most
  // `keep_bytes`, and above it the least recently used are freed first (D96).
  auto entry_bytes = [](const ResolvedTexture& texture) {
    uint64_t bytes = TextureBytes(texture.texture->GetDesc());
    if (texture.packed_) bytes += TextureBytes(texture.packed_->GetDesc());
    return bytes;
  };
  uint64_t total = 0;
  std::vector<decltype(textures_)::iterator> unused;
  for (auto it = textures_.begin(); it != textures_.end(); ++it) {
    if (!it->second.texture) continue;  // an unsupported format: kept, so that its warning is not logged again
    total += entry_bytes(it->second);
    if (it->second.last_used + unused_frames < frame_) unused.push_back(it);
  }
  std::sort(unused.begin(), unused.end(), [](const auto& a, const auto& b) {
    if (a->second.invalidated != b->second.invalidated) return a->second.invalidated;
    return a->second.last_used < b->second.last_used;
  });
  for (auto it : unused) {
    ResolvedTexture& texture = it->second;
    if (!texture.invalidated && total <= keep_bytes) break;
    if (texture.last_resolve_frame) NoteGone(texture, true);  // for the diagnosis of later reads there
    ++freed.count;
    freed.bytes += TextureBytes(texture.texture->GetDesc());
    total -= entry_bytes(texture);
    // D147: a watched texture's memory is the game's again once it is gone (an invalidated one's already was).
    const bool release = texture.watched && !texture.invalidated;
    const uint32_t address = texture.address, guest_bytes = texture.guest_bytes;
    textures_.erase(it);
    if (release) ReleasePages(address, guest_bytes);
  }
  if (freed.count) ++generation_;
  return freed;
}

void ResolvedTextures::NoteGone(const ResolvedTexture& texture, bool freed) {
  Gone& gone = gone_[texture.address];
  gone = {texture.guest_width, texture.guest_height, texture.guest_format, texture.last_resolve_frame, frame_, freed,
          false};
}

void ResolvedTextures::NoteGuestRead(uint32_t address) {
  auto it = gone_.find(address);
  if (it == gone_.end()) return;
  ++gone_reads_;
  Gone& gone = it->second;
  if (gone.logged || logged_gone_reads_ >= 32) return;
  gone.logged = true;
  ++logged_gone_reads_;
  REXLOG_INFO("[native_x_renderer] a draw reads guest memory at {:#x}, where a resolve wrote a {}x{} texture of guest "
              "format {}: {} {} frames ago, {} frames after its last resolve; it reads what guest memory holds there "
              "instead{}",
              address, gone.width, gone.height, gone.format, gone.freed ? "freed unused" : "invalidated",
              frame_ - gone.gone_frame, gone.gone_frame - gone.last_resolve_frame,
              logged_gone_reads_ == 32 ? " (not logged again)" : "");
}

}  // namespace native_x_renderer

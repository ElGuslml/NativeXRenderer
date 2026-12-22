// NativeXRenderer - the native Xenos graphics driver (gpu.driver = native, D195).
//
// SDK 0.13 removed the old SDK's hooks into the GPU plugin (its IGraphicsSystem's draw observer, host rendering
// switch, occlusion query resolver, signal gate, swap counts and gamma ramp: changes 26-29, 31, 33 and 88 of its recomp
// branch), and gives guest physical memory and its write watch only to a graphics driver. NativeXRenderer is
// therefore a Xenos graphics driver of its own, as the SDK's null driver is, served by a module that the game
// registers (RegisterModules) and selected by gpu.driver = native:
//   - its command processor runs the guest's packets for synchronization only (no host draws, copies or swaps) and
//     answers the renderer's GpuHooks from the SDK's internal command processor: the draws it executes (the observer),
//     EVENT_WRITE_ZPD (the occlusion queries the renderer measured), OnGuestSignal and TagSubmission (the signal gate),
//     the swaps it executes, the gamma ramp's registers;
//   - the driver takes the guest's memory at AttachTitle, and there starts the trace, the observer and the renderer,
//     which presents to the window through its own swap chain (no SDK presenter);
//   - the SDK's ImGui overlays (dialogs, the quit prompt, achievements) come to RenderOverlays on the SDK's present
//     thread and are drawn over the renderer's next frame.
// There is no fallback to the Xenos path: when the renderer cannot start, AttachTitle fails and the game does not
// launch; the launcher offers the Xenos path.

#include <native_x_renderer/native_x_renderer.h>

#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <string>

#include <rex/driver.h>
#include <rex/driver_module.h>
#include <rex/driver_registration.h>
#include <rex/gpu/graphics_driver.h>
#include <rex/gpu/graphics_system.h>
#include <rex/logging/log_category.h>
#include <rex/memory/endian.h>
#include <rex/module.h>
#include <rex/path_settings.h>
#include <rex/ui/ui_event.h>
#include <rex/ui/ui_system.h>

#ifndef XXH_INLINE_ALL
#define XXH_INLINE_ALL
#endif
#include <xxhash.h>

#include "gpu/xenos/command_processor.h"
#include "gpu/xenos/pipeline/shader/shader.h"
#include "gpu/xenos/xenos_graphics_driver_base.h"
#include "gpu_hooks.h"
#include "internal.h"
#include "renderer.h"
#include "settings.h"

namespace native_x_renderer {

namespace {

using rex::u32;
using rex::u64;
namespace gpu = rex::gpu;
namespace xenos = rex::xenos;

const Profile* g_profile = nullptr;

// The command processor: the guest's packets run for synchronization only, and the renderer's hooks answered.
class NativeCommandProcessor final : public gpu::CommandProcessor, public GpuHooks {
 public:
  NativeCommandProcessor(gpu::XenosGraphicsDriverBase* driver, const rex::TitleInfo& info,
                         rex::IPhysicalMemory& memory, rex::IPhysicalWriteWatch& watch,
                         rex::IGuestInterrupts& interrupts)
      : CommandProcessor(driver, info, memory, watch, interrupts) {}

  // gpu::CommandProcessor.
  void IssueSwap(u32, u32, u32) override {
    const uint64_t executed = swaps_executed_.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (GpuSwapObserver observer = swap_observer_.load(std::memory_order_acquire)) {
      observer(swap_observer_user_, executed);
    }
  }
  // The SDK's shader storage is the Xenos path's: the native driver translates its own shaders (D60).
  void InitializeShaderStorage(const std::filesystem::path&, u32, bool) override {}

  // GpuHooks.
  bool SetDrawObserver(GpuDrawObserver observer, void* user) override {
    draw_observer_.store(nullptr, std::memory_order_release);
    draw_observer_user_ = user;
    draw_observer_.store(observer, std::memory_order_release);
    return true;
  }
  bool SetOcclusionQueryResolver(OcclusionQueryResolver resolver, void* user) override {
    query_resolver_.store(nullptr, std::memory_order_release);
    query_resolver_user_ = user;
    query_resolver_.store(resolver, std::memory_order_release);
    return true;
  }
  bool SetSignalGate(GpuSignalGate gate, void* user) override {
    gate_user_ = user;
    gate_tagged_.store(nullptr, std::memory_order_release);
    SetSubmissionTags(false);
    gate_.store(gate, std::memory_order_release);
    return true;
  }
  bool SetSignalGateTagged(GpuSubmissionTagger tagger, GpuSignalGateTagged gate, void* user) override {
    if (!tagger && !gate && !user) return true;  // the question whether it can
    gate_user_ = user;
    tagger_.store(gate ? tagger : nullptr, std::memory_order_release);
    gate_tagged_.store(gate, std::memory_order_release);
    SetSubmissionTags(gate != nullptr);
    return true;
  }
  void NoteSwapIssued() override { swaps_issued_.fetch_add(1, std::memory_order_acq_rel); }
  bool GetSwapCounts(uint64_t& issued, uint64_t& executed) override {
    issued = swaps_issued_.load(std::memory_order_acquire);
    executed = swaps_executed_.load(std::memory_order_acquire);
    return true;
  }
  bool SetSwapObserver(GpuSwapObserver observer, void* user) override {
    swap_observer_.store(nullptr, std::memory_order_release);
    swap_observer_user_ = user;
    swap_observer_.store(observer, std::memory_order_release);
    return true;
  }
  bool GetGammaRamp(GammaRamp& ramp) override {
    std::lock_guard lock(gamma_mutex_);
    std::memcpy(ramp.table, gamma_table_.data(), sizeof(ramp.table));
    std::memcpy(ramp.pwl, gamma_pwl_.data(), sizeof(ramp.pwl));
    ramp.version = gamma_version_;
    return true;
  }

 protected:
  bool SetupContext() override { return true; }
  void ShutdownContext() override { shaders_.clear(); }

  // A cheap shader per microcode (as the SDK's null command processor): the renderer translates the guest's shaders
  // from the D3D calls it hooks; the observer reads the analyzed constant maps where the SDK analyzed them.
  gpu::Shader* LoadShader(xenos::ShaderType shader_type, u32, const u32* host_address, u32 dword_count) override {
    const u64 hash = XXH3_64bits(host_address, dword_count * sizeof(u32));
    auto [it, inserted] = shaders_.try_emplace(hash);
    if (inserted) {
      it->second = std::make_unique<gpu::Shader>(shader_type, hash, host_address, dword_count);
    }
    return it->second.get();
  }

  bool IssueDraw(xenos::PrimitiveType, u32, IndexBuffer*, bool) override {
    if (GpuDrawObserver observer = draw_observer_.load(std::memory_order_acquire)) [[unlikely]] {
      GpuDrawInfo info{};
      // Where the game wrote the draw (D200): the observer matches each executed draw with its D3D call by it.
      info.packet_address = packet_address();
      info.registers = register_file_->values;
      info.register_count = u32(xenos::RegisterFile::kRegisterCount);
      info.bin_mask = ~uint64_t(0);
      info.bin_select = ~uint64_t(0);
      info.issued = true;
      if (const gpu::Shader* vs = GetActiveVertexShader()) {
        info.vertex_shader_hash = vs->GetUcodeDataHash();
        if (vs->IsUcodeAnalyzed()) {
          info.vertex_shader_constants = &vs->GetConstantRegisterMap();
          info.vertex_shader_memexport = vs->GetMemExportEMWritten();
        }
      }
      if (const gpu::Shader* ps = GetActivePixelShader()) {
        info.pixel_shader_hash = ps->GetUcodeDataHash();
        if (ps->IsUcodeAnalyzed()) {
          info.pixel_shader_constants = &ps->GetConstantRegisterMap();
          info.pixel_shader_memexport = ps->GetMemExportEMWritten();
        }
      }
      observer(draw_observer_user_, info);
    }
    return true;
  }
  bool IssueCopy() override { return true; }

  // The signal gate (D71, D142).
  void OnGuestSignal(GuestSignal kind, u64 tag) override {
    if (GpuSignalGateTagged gate = gate_tagged_.load(std::memory_order_acquire)) {
      gate(gate_user_, tag, ToGpuSignalKind(kind));
    } else if (GpuSignalGate plain = gate_.load(std::memory_order_acquire)) {
      plain(gate_user_);
    }
  }
  u64 TagSubmission() override {
    GpuSubmissionTagger tagger = tagger_.load(std::memory_order_acquire);
    return tagger ? tagger(gate_user_) : kGpuSignalTagUnknown;
  }

  // The shader constants written in one copy: here nothing follows them, they are only kept for a register read back.
  void WriteRegistersFromMem(u32 start, u32* base, u32 count) override {
    constexpr u32 kFloats = std::to_underlying(xenos::Register::SHADER_CONSTANT_000_X);
    constexpr u32 kFloatsEnd = std::to_underlying(xenos::Register::SHADER_CONSTANT_511_W);
    constexpr u32 kFetches = std::to_underlying(xenos::Register::SHADER_CONSTANT_FETCH_00_0);
    constexpr u32 kFetchesEnd = std::to_underlying(xenos::Register::SHADER_CONSTANT_FETCH_31_5);
    const u32 last = start + count - 1;
    if (count && ((start >= kFloats && last <= kFloatsEnd) || (start >= kFetches && last <= kFetchesEnd))) {
      rex::memory::copy_and_swap_32_unaligned(register_file_->values + start, base, count);
      return;
    }
    CommandProcessor::WriteRegistersFromMem(start, base, count);
  }

  // The occlusion queries the renderer measured (D32), in place of the fake sample count.
  bool ExecutePacketType3_EVENT_WRITE_ZPD(rex::memory::RingBuffer* reader, u32 packet, u32 count) override {
    OcclusionQueryResolver resolver = query_resolver_.load(std::memory_order_acquire);
    if (!resolver) return CommandProcessor::ExecutePacketType3_EVENT_WRITE_ZPD(reader, packet, count);
    const u32 initiator = reader->ReadAndSwap<u32>();
    WriteRegister(std::to_underlying(xenos::Register::VGT_EVENT_INITIATOR), initiator & 0x3F);
    const u32 address = register_file_->values[std::to_underlying(xenos::Register::RB_SAMPLE_COUNT_ADDR)];
    auto* counts = reinterpret_cast<xenos::DepthSampleCounts*>(internal::PhysicalPointer(address & 0x1FFFFFFF));
    // D3D writes 0xFFFFFEED (big-endian) to these on D3DISSUE_END to mark a finished query.
    const u32 finished = std::byteswap(u32(0xFFFFFEED));
    uint64_t samples = 0;
    const bool end = counts->ZPass_A == finished || counts->ZPass_B == finished || counts->ZFail_A == finished ||
                     counts->ZFail_B == finished;
    if (end && resolver(query_resolver_user_, address, &samples)) {
      WriteSampleCounts(*counts, samples > UINT32_MAX ? UINT32_MAX : u32(samples));
    } else if (end) {
      WriteSampleCounts(*counts, u32(GetXenosSettings().query_occlusion_fake_sample_count.Get()));
    } else {
      WriteSampleCounts(*counts, 0);
    }
    return true;
  }

  // The gamma ramp (D36): a copy kept under a lock, its version counting the guest's writes.
  void OnGammaRamp256EntryTableValueWritten() override { CopyGammaRamp(); }
  void OnGammaRampPWLValueWritten() override { CopyGammaRamp(); }

 private:
  static GpuSignalKind ToGpuSignalKind(GuestSignal kind) {
    switch (kind) {
      case GuestSignal::kMemoryWrite:
        return GpuSignalKind::kMemoryWrite;
      case GuestSignal::kScratch:
        return GpuSignalKind::kScratch;
      case GuestSignal::kInterrupt:
        return GpuSignalKind::kInterrupt;
      case GuestSignal::kSwap:
        return GpuSignalKind::kSwap;
      case GuestSignal::kOcclusionQuery:
        return GpuSignalKind::kOcclusionQuery;
      case GuestSignal::kReadPointer:
        return GpuSignalKind::kReadPointer;
    }
    return GpuSignalKind::kMemoryWrite;
  }

  void CopyGammaRamp() {
    std::lock_guard lock(gamma_mutex_);
    std::memcpy(gamma_table_.data(), GetGammaRamp256EntryTable(), sizeof(uint32_t) * gamma_table_.size());
    std::memcpy(gamma_pwl_.data(), GetGammaRampPWLRGB(), sizeof(uint32_t) * 3 * gamma_pwl_.size());
    ++gamma_version_;
  }

  std::unordered_map<u64, std::unique_ptr<gpu::Shader>> shaders_;
  std::atomic<GpuDrawObserver> draw_observer_{nullptr};
  void* draw_observer_user_ = nullptr;
  std::atomic<OcclusionQueryResolver> query_resolver_{nullptr};
  void* query_resolver_user_ = nullptr;
  std::atomic<GpuSignalGate> gate_{nullptr};
  std::atomic<GpuSignalGateTagged> gate_tagged_{nullptr};
  std::atomic<GpuSubmissionTagger> tagger_{nullptr};
  void* gate_user_ = nullptr;
  std::atomic<uint64_t> swaps_issued_{0};
  std::atomic<uint64_t> swaps_executed_{0};
  std::atomic<GpuSwapObserver> swap_observer_{nullptr};
  void* swap_observer_user_ = nullptr;
  std::mutex gamma_mutex_;
  std::array<uint32_t, 256> gamma_table_{};
  std::array<std::array<uint32_t, 3>, 128> gamma_pwl_{};
  uint64_t gamma_version_ = 0;
};

// The driver: the window's handle, the guest's memory, and the renderer started at AttachTitle.
class NativeDriver final : public gpu::XenosGraphicsDriverBase, public rex::ui::IUIEventListener {
 public:
  std::string_view GetName() const override { return "native"; }

  rex::Result<void> SetSurface(const rex::NativeWindow& window) override {
    // Windows: the HWND. macOS: the window's CAMetalLayer, which the SDK creates on SDL's Metal view (device.cpp makes
    // the Vulkan surface on that view).
    window_ = window.type == rex::NativeWindow::Type::kWin32   ? window.window
              : window.type == rex::NativeWindow::Type::kCocoa ? window.layer
                                                               : nullptr;
    if (!window_) {
      return rex::Err(rex::ErrorCategory::kPlatform,
                      "NativeXRenderer draws into a Windows window or a macOS window with a Metal layer only");
    }
    // The base class's vsync worker asks this window for its monitor (gpu.vblank_follows_display); its own
    // SetSurface is not called, as it would create the SDK's presenter.
    window_handle_ = window_;
    return rex::Ok();
  }

  rex::Result<void> AttachTitle(const rex::TitleInfo& info, rex::IPhysicalMemory& memory,
                                rex::IPhysicalWriteWatch& watch, rex::IGuestInterrupts& interrupts) override {
    // The guest's memory for the renderer, the trace and the observer, before anything reads it.
    internal::GuestContext& guest = internal::Guest();
    guest.memory = &memory;
    guest.watch = &watch;
    guest.settings = this;
    guest.title_id = info.title_id;
    auto span = memory.GetWritablePhysicalSpan({0, 0x20000000u});
    if (!span) {
      return rex::Err(rex::ErrorCategory::kRuntime,
                      std::format("NativeXRenderer cannot read the guest's physical memory, {}",
                                  span.error().message));
    }
    guest.physical = reinterpret_cast<uint8_t*>(span->data());
    static NativeDriver* current = nullptr;
    current = this;
    guest.anisotropic_override = [] { return current ? int32_t(current->GetAnisotropicOverride()) : int32_t(3); };

    REX_TRY_VOID(XenosGraphicsDriverBase::AttachTitle(info, memory, watch, interrupts));
    auto* hooks = dynamic_cast<NativeCommandProcessor*>(GetCommandProcessor());
    if (!g_profile) {
      return rex::Err(rex::ErrorCategory::kConfig, "NativeXRenderer has no game profile (SetProfile)");
    }
    const std::filesystem::path cache_root = REX_PATHS().cache_root.Get();
    if (!internal::Start(*g_profile, hooks, window_, cache_root)) {
      return rex::Err(rex::ErrorCategory::kRuntime,
                      "NativeXRenderer could not start (the log says why); choose the Xenos renderer instead");
    }
    if (auto* ui = REX_INTERFACE(rex::ui::IUISystem)) listener_ = ui->AddEventListener(*this);
    return rex::Ok();
  }

  void DetachTitle() override {
    listener_ = {};
    // D196: the renderer lets go of the guest's memory before the command processor stops and before the SDK's unload
    // waits for the title context's write listeners; then nothing reads the guest's memory or its watch.
    internal::Stop();
    XenosGraphicsDriverBase::DetachTitle();
    internal::GuestContext& guest = internal::Guest();
    guest.memory = nullptr;
    guest.watch = nullptr;
  }

  // The renderer presents through its own swap chain: the SDK's presents only carry its overlays.
  void ResizeSurface(u32, u32) override {}
  bool BeginPresent() override { return true; }
  void RenderOverlays(ImDrawData& draw_data) override { renderer::RecordOverlays(draw_data); }
  void EndPresent() override {}

  // rex::ui::IUIEventListener: the trace's and the observer's keys.
  void OnUIEvent(const rex::ui::UIEvent&) override {}
  void OnInputEvent(rex::InputEvent& event) override {
    if (internal::OnHotkey(event)) event.handled = true;
  }

 protected:
  void CreateProvider(bool) override {}

 private:
  std::unique_ptr<gpu::CommandProcessor> CreateCommandProcessor() override {
    return std::make_unique<NativeCommandProcessor>(this, title_info_, *physical_memory_, *write_watch_,
                                                    *guest_interrupts_);
  }

  void* window_ = nullptr;
  rex::ScopeGuard listener_;
};

// The graphics settings for the driver base, when the app creates the driver: this module, part of the executable,
// connects before the SDK's graphics module, so it cannot require it.
std::unique_ptr<rex::IDriver> CreateDriver() {
  if (auto* graphics = REX_INTERFACE(gpu::IGraphicsSystem)) {
    gpu::XenosGraphicsDriverBase::SetGraphicsSettings(&graphics->GetSettings());
  }
  return std::make_unique<NativeDriver>();
}
constexpr std::array<rex::DriverRegistration, 1> kDrivers = {
    rex::DriverRegistration{rex::DriverType::kGraphics, "native", rex::GraphicsFamily::kXenos, &CreateDriver}};

// The module that serves the driver, registered by the game (RegisterModules).
class Module final : public rex::IModule, public rex::IDriverModule {
 public:
  REX_MODULE_SERVES(::rex::IDriverModule)

  std::string_view GetName() const override { return "native_x_renderer"; }
  rex::Result<void> Connect(rex::IInterfaceFactory&) override { return rex::Ok(); }
  void Disconnect() override { gpu::XenosGraphicsDriverBase::SetGraphicsSettings(nullptr); }
  rex::Result<void> Init() override { return rex::Ok(); }
  void Shutdown() override {}
  rex::IInterface* QueryInterface(std::string_view name, u32 version) override {
    return rex::FindModuleInterface<rex::IDriverModule>(*this, name, version);
  }
  std::span<const rex::DriverRegistration> GetDrivers() const override { return kDrivers; }
};

}  // namespace

void SetProfile(const Profile& profile) { g_profile = &profile; }

void RegisterModules(std::vector<rex::IModule*>& modules) {
  static Module module;
  modules.push_back(&module);
}

bool Requested() { return GetSettings().enabled.Get(); }

rex::Result<void> RegisterSettings(rex::ISettingsRegistry& registry) {
  REX_TRY_VOID(registry.Register(GetSettings()));
  for (const auto& alias : kSettingAliases) registry.AddAlias(alias.flat, alias.scoped);
  return rex::Ok();
}

}  // namespace native_x_renderer

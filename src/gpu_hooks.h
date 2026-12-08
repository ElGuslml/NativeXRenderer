// NativeXRenderer - what the renderer asks of the command processor (internal, D195).
//
// With the old SDK these were IGraphicsSystem's methods of its recomp branch (changes 26-29, 31, 33, 88). With SDK
// 0.13 NativeXRenderer is a Xenos graphics driver of its own (driver.cpp, gpu.driver = native), and its command
// processor answers them from the SDK's internal command processor: the draws it executes, the occlusion queries,
// the signals the guest sees, the swaps and the display gamma ramp. Host rendering is always off there: the command
// processor runs the guest's packets for synchronization only.

#pragma once

#include <cstdint>

namespace native_x_renderer {

// A draw packet the command processor executed, for the observer, which compares the guest's GPU state with the
// renderer's view of it. The pointers are valid only during the callback.
struct GpuDrawInfo {
  uint32_t packet_address;    // physical address of the draw packet's type-3 header (0 where not known)
  uint32_t opcode;            // PM4_DRAW_INDX or PM4_DRAW_INDX_2 (0 where not known)
  const uint32_t* registers;  // the register file after the packet (VGT_DRAW_INITIATOR included)
  uint32_t register_count;
  uint64_t bin_mask;  // predicated tiling: the packet ran because bin_mask & bin_select != 0
  uint64_t bin_select;
  bool issued;  // false if the draw was dropped (viz query kill)
  // The bound shaders (hash 0 if none). The constant maps are rex::gpu::Shader::ConstantRegisterMap, null until
  // the shader is analyzed.
  uint64_t vertex_shader_hash;
  uint64_t pixel_shader_hash;
  const void* vertex_shader_constants;
  const void* pixel_shader_constants;
  uint8_t vertex_shader_memexport;  // eM# written by memexport (0 = none)
  uint8_t pixel_shader_memexport;
};
using GpuDrawObserver = void (*)(void* user, const GpuDrawInfo& info);

// Answers a guest occlusion query that ended: sample_count_address is the physical address of the query's sample
// counts. Returns true with the number of samples that passed, at the guest's resolution, or false for the fake
// sample count.
using OcclusionQueryResolver = bool (*)(void* user, uint32_t sample_count_address, uint64_t* samples);

// Passed by the command processor before it signals the guest.
using GpuSignalGate = void (*)(void* user);
// The kinds of signal the command processor gates.
enum class GpuSignalKind : uint8_t {
  kMemoryWrite,     // EVENT_WRITE_SHD (fences), EVENT_WRITE_EXT, MEM_WRITE, COND_WRITE, REG_TO_MEM
  kScratch,         // a scratch register's write-back
  kReadPointer,     // the ring buffer's read pointer write-back
  kInterrupt,       // INTERRUPT
  kSwap,            // XE_SWAP
  kOcclusionQuery,  // EVENT_WRITE_ZPD
};
// The tag a gate is given when the command processor cannot tell which submission a signal came in.
constexpr uint64_t kGpuSignalTagUnknown = UINT64_MAX;
// Called when the guest submits to the ring buffer, on the thread that submits: the tag the gate is given for the
// signals among the packets of that submission.
using GpuSubmissionTagger = uint64_t (*)(void* user);
// The gate with the tag of the submission the signal came in, or kGpuSignalTagUnknown, and the signal's kind.
using GpuSignalGateTagged = void (*)(void* user, uint64_t tag, GpuSignalKind kind);
// Called by the command processor after it executed one of the guest's swaps, with the number executed so far.
using GpuSwapObserver = void (*)(void* user, uint64_t swaps_executed);

// The guest's display gamma ramp, as the GPU's display controller holds it (the DC_LUT registers) and the command
// processor tracks it.
struct GammaRamp {
  // The 256-entry table (DC_LUT_30_COLOR): 10 bits per channel, blue in bits 0:9, green in 10:19, red in 20:29.
  // Used for 8-bit front buffers.
  uint32_t table[256];
  // The piecewise linear ramp (DC_LUT_PWL_DATA), 128 entries of red, green and blue: base in bits 0:15, delta in
  // bits 16:31. Used for 10-bit front buffers.
  uint32_t pwl[128][3];
  // Changes whenever the guest writes either of them.
  uint64_t version;
};

// The command processor's side, which the native driver implements. Each method returns false when it cannot.
class GpuHooks {
 public:
  virtual ~GpuHooks() = default;

  // Called on the GPU thread for every draw packet the command processor executes; nullptr turns it off.
  virtual bool SetDrawObserver(GpuDrawObserver observer, void* user) = 0;
  // Host rendering is always off with the native driver: accepted for false only.
  virtual bool SetHostRendering(bool enabled) { return !enabled; }
  // Called on the GPU thread when a guest occlusion query ends, in place of the fake sample count.
  virtual bool SetOcclusionQueryResolver(OcclusionQueryResolver resolver, void* user) = 0;
  // Called on the GPU thread before the command processor does anything the guest can see as the GPU's progress.
  virtual bool SetSignalGate(GpuSignalGate gate, void* user) = 0;
  // SetSignalGate, told which submission each signal came in (the tagger called at each submission). A null gate
  // turns it off; (nullptr, nullptr, nullptr) answers whether it can.
  virtual bool SetSignalGateTagged(GpuSubmissionTagger tagger, GpuSignalGateTagged gate, void* user) = 0;
  // The swaps issued (VdSwap calls the renderer saw) and executed so far. Safe from any thread.
  virtual void NoteSwapIssued() = 0;
  virtual bool GetSwapCounts(uint64_t& issued, uint64_t& executed) = 0;
  // Called on the GPU thread after every swap the command processor executes. nullptr turns it off.
  virtual bool SetSwapObserver(GpuSwapObserver observer, void* user) = 0;
  // The guest's current display gamma ramp. Safe from any thread.
  virtual bool GetGammaRamp(GammaRamp& ramp) = 0;
};

}  // namespace native_x_renderer

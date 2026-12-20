// NativeXRenderer - the record stage's queue (see record_queue.h).

#include "record_queue.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#include "platform.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace native_x_renderer {

thread_local bool RecordQueue::on_record_thread_ = false;

RecordQueue::RecordQueue(Diligent::IDeviceContext* context)
    : context_(context), current_(std::make_unique<Batch>()) {}

RecordQueue::~RecordQueue() {
  SetThreaded(false);
  Flush();
}

void RecordQueue::Batch::RunAll(Diligent::IDeviceContext* context, RecordQueue* queue) {
  // Operations queued while running (none expected) run in the same pass.
  for (size_t i = 0; i < ops.size(); ++i) ops[i].run(ops[i].op, context, queue);
  ops.clear();
  for (Chunk& c : chunks) c.used = 0;
  chunk = 0;
}

void* RecordQueue::Allocate(size_t bytes, size_t alignment) {
  Batch& batch = *current_;
  while (true) {
    if (batch.chunk < batch.chunks.size()) {
      Chunk& chunk = batch.chunks[batch.chunk];
      size_t start = (chunk.used + alignment - 1) & ~(alignment - 1);
      if (start + bytes <= chunk.size) {
        chunk.used = start + bytes;
        return chunk.data.get() + start;
      }
      ++batch.chunk;
      continue;
    }
    Chunk chunk;
    chunk.size = std::max(kChunkSize, bytes + alignment);
    chunk.data = std::make_unique<uint8_t[]>(chunk.size);
    batch.chunks.push_back(std::move(chunk));
  }
}

void* RecordQueue::Alloc(size_t bytes, size_t alignment) {
  if (immediate()) {
    if (immediate_.size() < bytes + alignment) immediate_.resize(bytes + alignment);
    uintptr_t base = reinterpret_cast<uintptr_t>(immediate_.data());
    return reinterpret_cast<void*>((base + alignment - 1) & ~(uintptr_t(alignment) - 1));
  }
  return Allocate(bytes, alignment);
}

const void* RecordQueue::Copy(const void* data, size_t bytes) {
  void* to = Alloc(bytes);
  std::memcpy(to, data, bytes);
  return to;
}

void RecordQueue::SetDelay(uint32_t commands) {
  if (commands == delay_) return;
  Flush();
  delay_ = commands;
}

void RecordQueue::SetThreaded(bool on) {
  if (on == threaded()) return;
  Flush();
  if (on) {
    stop_ = false;
    thread_ = std::thread([this] { ThreadMain(); });
  } else {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stop_ = true;
    }
    work_.notify_all();
    thread_.join();
  }
}

void RecordQueue::RunCurrent() {
  if (flushing_) return;  // an operation that takes the context directly runs inside the flush already
  flushing_ = true;
  current_->RunAll(context_, this);
  flushing_ = false;
}

void RecordQueue::Submit() {
  if (current_->ops.empty()) return;
  std::unique_ptr<Batch> next;
  {
    std::unique_lock<std::mutex> lock(mutex_);
    // At most kMaxInFlight batches ahead of the record thread.
    if (submitted_.size() >= kMaxInFlight) {
      ++stats_.full_waits;
      done_.wait(lock, [&] { return submitted_.size() < kMaxInFlight; });
    }
    stats_.operations += current_->ops.size();
    ++stats_.batches;
    submitted_.push_back(std::move(current_));
    if (!free_.empty()) {
      next = std::move(free_.back());
      free_.pop_back();
    }
  }
  work_.notify_one();
  current_ = next ? std::move(next) : std::make_unique<Batch>();
}

void RecordQueue::WaitIdle() {
  std::unique_lock<std::mutex> lock(mutex_);
  if (submitted_.empty() && !running_) return;
  ++stats_.waits;
  const auto start = std::chrono::steady_clock::now();
  done_.wait(lock, [&] { return submitted_.empty() && !running_; });
  stats_.wait_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void RecordQueue::FlushOps() {
  if (on_record_thread_) return;
  if (threaded()) {
    Submit();
    WaitIdle();
    return;
  }
  RunCurrent();
}

void RecordQueue::Flush() {
  if (on_record_thread_) return;
  FlushOps();
  ApplyClears(context_);
}

void RecordQueue::ApplyClear(Diligent::IDeviceContext* context, const TargetClear& clear) {
  using namespace Diligent;
  ITextureView* view = clear.view.RawPtr();
  if (clear.color) {
    context->SetRenderTargets(1, &view, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->ClearRenderTarget(view, clear.rgba.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  } else {
    context->SetRenderTargets(0, nullptr, view, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->ClearDepthStencil(view, clear.flags, clear.depth, clear.stencil, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  }
}

void RecordQueue::ApplyClears(Diligent::IDeviceContext* context) {
  if (clears_.empty()) return;
  for (const TargetClear& clear : clears_) ApplyClear(context, clear);
  clears_alone_.fetch_add(clears_.size(), std::memory_order_relaxed);
  clears_.clear();
}

void RecordQueue::ClearTarget(Diligent::IDeviceContext* context, TargetClear clear) {
  if (!clears_in_pass_) {
    ApplyClear(context, clear);
    clears_alone_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // A target cleared again before a draw: one clear, the later values (a depth-stencil target's parts merged).
  for (TargetClear& waiting : clears_) {
    if (waiting.view != clear.view || waiting.color != clear.color) continue;
    if (clear.color) {
      waiting.rgba = clear.rgba;
    } else {
      if (clear.flags & Diligent::CLEAR_DEPTH_FLAG) waiting.depth = clear.depth;
      if (clear.flags & Diligent::CLEAR_STENCIL_FLAG) waiting.stencil = clear.stencil;
      waiting.flags |= clear.flags;
    }
    return;
  }
  clears_.push_back(std::move(clear));
}

void RecordQueue::BindTargets(Diligent::IDeviceContext* context, uint32_t count, Diligent::ITextureView* const* colors,
                              Diligent::ITextureView* depth) {
  using namespace Diligent;
  // The waiting clears of targets this draw does not bind: done first, each in a pass of its own as before.
  size_t joined = 0;
  for (size_t i = 0; i < clears_.size(); ++i) {
    TargetClear& clear = clears_[i];
    ITextureView* view = clear.view.RawPtr();
    const bool bound = clear.color ? std::find(colors, colors + count, view) != colors + count : view == depth;
    if (!bound) {
      ApplyClear(context, clear);
      clears_alone_.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    if (joined != i) clears_[joined] = std::move(clear);
    ++joined;
  }
  clears_.resize(joined);
  context->SetRenderTargets(count, const_cast<ITextureView**>(colors), depth, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  // These targets' clears before the pass begins: DiligentCore makes them its load action.
  for (const TargetClear& clear : clears_) {
    if (clear.color) {
      context->ClearRenderTarget(clear.view, clear.rgba.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    } else {
      context->ClearDepthStencil(clear.view, clear.flags, clear.depth, clear.stencil,
                                 RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    }
  }
  clears_joined_.fetch_add(clears_.size(), std::memory_order_relaxed);
  clears_.clear();
}

void RecordQueue::HandOver() {
  if (on_record_thread_ || !threaded()) return;
  commands_ = 0;
  Submit();
}

void RecordQueue::EndCommand() {
  if (threaded()) {
    if (++commands_ >= kSubmitCommands || current_->ops.size() >= kSubmitOperations) {
      commands_ = 0;
      Submit();
    }
    return;
  }
  if (delay_ && ++commands_ >= delay_) {
    commands_ = 0;
    FlushOps();
  }
}

void RecordQueue::ThreadMain() {
  platform::NameThisThread("NativeXRenderer record");
  on_record_thread_ = true;
  while (true) {
    std::unique_ptr<Batch> batch;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      if (submitted_.empty() && !stop_) ++stats_.sleeps;  // D181
      work_.wait(lock, [&] { return stop_ || !submitted_.empty(); });
      if (submitted_.empty()) return;  // stop_, nothing left
      batch = std::move(submitted_.front());
      submitted_.pop_front();
      running_ = true;
    }
    batch->RunAll(context_, this);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      free_.push_back(std::move(batch));
      running_ = false;
    }
    done_.notify_all();
  }
}

uint64_t RecordQueue::ThreadCycles() {
#ifdef _WIN32
  ULONG64 cycles = 0;
  if (thread_.joinable() && QueryThreadCycleTime(static_cast<HANDLE>(thread_.native_handle()), &cycles)) {
    return uint64_t(cycles);
  }
#endif
  return 0;
}

RecordQueue::Stats RecordQueue::TakeStats() {
  std::lock_guard<std::mutex> lock(mutex_);
  Stats stats = stats_;
  stats_ = {};
  return stats;
}

}  // namespace native_x_renderer

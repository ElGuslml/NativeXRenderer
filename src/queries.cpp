// NativeXRenderer - see queries.h.

#include "queries.h"

#include <rex/logging/log_category.h>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace native_x_renderer {

using namespace Diligent;

namespace {
// Pending queries beyond this are dropped (the oldest first): results that late are of no use. A query
// holds its pool slot until it begins again, so the queries alive (at most this many, and the active one)
// and the slots taken in a frame must fit in the pool (D62).
constexpr size_t kMaxPending = 1024;
constexpr uint32_t kMaxBegunPerFrame = 2048;
static_assert(kMaxPending + 1 + kMaxBegunPerFrame <= OcclusionQueries::kPoolSize);
}  // namespace

bool OcclusionQueries::Initialize(IRenderDevice* device) {
  device_ = device;
  if (device->GetDeviceInfo().Features.OcclusionQueries != DEVICE_FEATURE_STATE_ENABLED) {
    REXLOG_WARN("[native_x_renderer] the device has no occlusion queries: the guest's get the fake sample count");
    return false;
  }
  BufferDesc desc;
  desc.Name = "NativeXRenderer render pass breaker";
  desc.Size = 16;
  desc.Usage = USAGE_DEFAULT;
  desc.BindFlags = BIND_UNIFORM_BUFFER;
  device->CreateBuffer(desc, nullptr, &breaker_);
  return breaker_ != nullptr;
}

void OcclusionQueries::EndRenderPass(IDeviceContext* context) {
  // A state change on the buffer, so DiligentCore records a barrier, which ends the render pass.
  RESOURCE_STATE next =
      breaker_state_ == RESOURCE_STATE_COPY_SOURCE ? RESOURCE_STATE_COPY_DEST : RESOURCE_STATE_COPY_SOURCE;
  StateTransitionDesc barrier{breaker_, breaker_state_, next, STATE_TRANSITION_FLAG_UPDATE_STATE};
  context->TransitionResourceStates(1, &barrier);
  breaker_state_ = next;
}

RefCntAutoPtr<IQuery> OcclusionQueries::NewQuery() {
  if (!free_.empty()) {
    RefCntAutoPtr<IQuery> query = std::move(free_.back());
    free_.pop_back();
    return query;
  }
  QueryDesc desc;
  desc.Name = "NativeXRenderer occlusion query";
  desc.Type = QUERY_TYPE_OCCLUSION;
  RefCntAutoPtr<IQuery> query;
  device_->CreateQuery(desc, &query);
  return query;
}

void OcclusionQueries::Begin(IDeviceContext* context) {
  if (active_) {
    // A begin without an end: that query is abandoned.
    EndRenderPass(context);
    context->EndQuery(active_);
    free_.push_back(std::move(active_));
  }
  if (begun_this_frame_ >= kMaxBegunPerFrame) {
    // No slot left for this frame: the guest's query is answered with its address's latest count.
    std::lock_guard<std::mutex> lock(mutex_);
    ++stats_.over_budget;
    return;
  }
  active_ = NewQuery();
  if (!active_) return;
  EndRenderPass(context);
  context->BeginQuery(active_);
  ++begun_this_frame_;
  active_sample_scale_ = sample_scale_;
  std::lock_guard<std::mutex> lock(mutex_);
  ++stats_.begun;
}

void OcclusionQueries::End(IDeviceContext* context, uint32_t sample_count_address, uint64_t use) {
  if (!active_) {
    // No host query for this use (over the frame's budget): its count will never come (D192).
    if (use) {
      std::lock_guard<std::mutex> lock(mutex_);
      KeepUse(use, kNoCount);
    }
    return;
  }
  EndRenderPass(context);
  context->EndQuery(active_);
  pending_.push_back({std::move(active_), sample_count_address, active_sample_scale_, use});
  active_.Release();
  if (pending_.size() > kMaxPending) {
    const uint64_t dropped = pending_.front().use;
    free_.push_back(std::move(pending_.front().query));
    pending_.pop_front();
    if (dropped) {
      std::lock_guard<std::mutex> lock(mutex_);
      KeepUse(dropped, kNoCount);
    }
  }
  std::lock_guard<std::mutex> lock(mutex_);
  ++stats_.ended;
}

void OcclusionQueries::KeepUse(uint64_t use, uint64_t samples) {
  by_use_[use] = samples;
  newest_use_ = std::max(newest_use_, use);
  // The game reads a use a frame or two after it: thousands of uses back are long past.
  constexpr uint64_t kKeep = 4096;
  if (by_use_.size() > 2 * kKeep) {
    for (auto it = by_use_.begin(); it != by_use_.end();) {
      it = it->first + kKeep < newest_use_ ? by_use_.erase(it) : std::next(it);
    }
  }
}

void OcclusionQueries::Collect() {
  // Results arrive in order; stop at the first that has not.
  bool kept_use = false;
  while (!pending_.empty()) {
    Pending& front = pending_.front();
    QueryDataOcclusion data;
    if (!front.query->GetData(&data, sizeof(data), true)) break;
    uint64_t samples = front.sample_scale != 1.0
                           ? uint64_t(std::llround(double(data.NumSamples) / front.sample_scale))
                           : data.NumSamples;
    // D194: a query that saw something on the host saw something at the game's resolution too. A one-pixel test at a
    // render scale such as 1.5 covers a single host pixel at some positions (1 / 2.25 rounds to 0): "hidden".
    if (!samples && data.NumSamples) samples = 1;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      latest_[front.address] = samples;
      if (front.use) {
        KeepUse(front.use, samples);
        kept_use = true;
      }
      ++stats_.arrived;
      uint64_t& max = stats_.max_samples[front.address];
      max = std::max(max, samples);
    }
    free_.push_back(std::move(front.query));
    pending_.pop_front();
  }
  if (kept_use) arrived_cv_.notify_all();
}

void OcclusionQueries::Poll() {
  // The frame was submitted: DiligentCore has the slots its queries gave up back.
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stats_.most_in_a_frame = std::max(stats_.most_in_a_frame, begun_this_frame_);
  }
  begun_this_frame_ = 0;
  Collect();
}

OcclusionQueries::UseResult OcclusionQueries::Find(uint64_t use, uint64_t* samples) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = by_use_.find(use);
  if (it == by_use_.end()) return UseResult::kPending;
  if (it->second == kNoCount) return UseResult::kNone;
  *samples = it->second;
  return UseResult::kArrived;
}

OcclusionQueries::UseResult OcclusionQueries::WaitFor(uint64_t use, std::chrono::steady_clock::time_point deadline,
                                                      uint64_t* samples, void (*wake)()) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    wanted_use_ = use;
    wanted_deadline_ = deadline;
  }
  if (wake) wake();
  std::unique_lock<std::mutex> lock(mutex_);
  arrived_cv_.wait_until(lock, deadline, [this, use] { return by_use_.count(use) != 0; });
  wanted_use_ = 0;
  auto it = by_use_.find(use);
  if (it == by_use_.end()) return UseResult::kPending;
  if (it->second == kNoCount) return UseResult::kNone;
  *samples = it->second;
  return UseResult::kArrived;
}

bool OcclusionQueries::Wanted(uint64_t* use, std::chrono::steady_clock::time_point* deadline) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!wanted_use_) return false;
  *use = wanted_use_;
  *deadline = wanted_deadline_;
  return true;
}

void OcclusionQueries::CountAnswer(uint32_t Stats::*which, double waited_ms) {
  std::lock_guard<std::mutex> lock(mutex_);
  ++(stats_.*which);
  if (waited_ms >= 0) {
    ++stats_.waits;
    stats_.wait_ms += waited_ms;
    stats_.max_wait_ms = std::max(stats_.max_wait_ms, waited_ms);
  }
}

bool OcclusionQueries::Resolve(void* user, uint32_t sample_count_address, uint64_t* samples) {
  auto* self = static_cast<OcclusionQueries*>(user);
  std::lock_guard<std::mutex> lock(self->mutex_);
  auto it = self->latest_.find(sample_count_address);
  if (it == self->latest_.end()) {
    ++self->stats_.unanswered;
    *samples = 0;  // nothing measured yet for this query: not visible
    return true;
  }
  ++self->stats_.answered;
  *samples = it->second;
  return true;
}

OcclusionQueries::Stats OcclusionQueries::TakeStats() {
  std::lock_guard<std::mutex> lock(mutex_);
  Stats stats = stats_;
  stats_ = {};
  return stats;
}

}  // namespace native_x_renderer

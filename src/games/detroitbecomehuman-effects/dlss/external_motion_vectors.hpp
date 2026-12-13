/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>

#include "external_motion_vectors_abi.h"

namespace renodx::games::detroitbecomehuman::external_motion_vectors {

class Tracker {
 public:
  [[nodiscard]] bool CaptureRequested() const noexcept {
    return consumer_active_.load(std::memory_order_acquire)
           && native_mode_.load(std::memory_order_acquire);
  }

  [[nodiscard]] bool SetConsumerActive(bool active) {
    const bool previous =
        consumer_active_.exchange(active, std::memory_order_acq_rel);
    if (previous == active) return false;
    std::scoped_lock lock(mutex_);
    AdvanceGenerationLocked();
    return true;
  }

  [[nodiscard]] bool SetNativeMode(bool native_mode) {
    const bool previous =
        native_mode_.exchange(native_mode, std::memory_order_acq_rel);
    if (previous == native_mode) return false;
    std::scoped_lock lock(mutex_);
    AdvanceGenerationLocked();
    return true;
  }

  [[nodiscard]] bool Record(
      std::uint64_t command_buffer,
      std::uint64_t recording_generation,
      const RenodxMotionVectorFrameV1& input) {
    if (!CaptureRequested() || command_buffer == 0u
        || recording_generation == 0u || input.native_device == 0u
        || input.resource == 0u || input.resource_view == 0u
        || input.graphics_api != RENODX_MV_GRAPHICS_API_VULKAN
        || input.width == 0u || input.height == 0u
        || input.mip_level != 0u || input.array_layer != 0u
        || (input.flags & RENODX_MV_MANDATORY_FLAGS)
               != RENODX_MV_MANDATORY_FLAGS
        || !std::isfinite(input.scale_x) || !std::isfinite(input.scale_y)
        || input.scale_x == 0.f || input.scale_y == 0.f) {
      return false;
    }

    std::scoped_lock lock(mutex_);
    if (!CaptureRequested()) return false;
    auto frame = input;
    frame.struct_size = sizeof(frame);
    frame.abi_version = RENODX_MV_PROVIDER_ABI_VERSION;
    frame.provider_generation = generation_;
    frame.frame_serial = NextNonZero(next_frame_serial_);
    frame.command_buffer = command_buffer;
    frame.recording_generation = recording_generation;
    frame.submission_serial = 0u;
    frame.present_serial = 0u;
    frame.reserved0 = 0u;
    frame.reserved[0] = 0u;
    frame.reserved[1] = 0u;
    recorded_[command_buffer] = {.frame = frame};
    return true;
  }

  [[nodiscard]] bool Execute(
      std::uint64_t command_buffer,
      std::uint64_t recording_generation,
      std::uint64_t native_queue,
      std::uint64_t native_device) {
    if (!CaptureRequested() || command_buffer == 0u || native_queue == 0u
        || native_device == 0u) {
      return false;
    }
    std::scoped_lock lock(mutex_);
    if (!CaptureRequested()) return false;
    const auto found = recorded_.find(command_buffer);
    if (found == recorded_.end()
        || (recording_generation != 0u
            && found->second.frame.recording_generation != recording_generation)
        || found->second.frame.native_device != native_device) {
      return false;
    }
    auto candidate = found->second;
    recorded_.erase(found);
    candidate.native_queue = native_queue;
    candidate.frame.submission_serial =
        NextNonZero(next_submission_serial_);
    if (pending_submission_count_ == 0u) pending_ = candidate;
    ++pending_submission_count_;
    return true;
  }

  [[nodiscard]] RenodxMotionVectorResult Present(
      std::uint64_t native_queue,
      std::uint64_t native_device) {
    std::scoped_lock lock(mutex_);
    latched_.reset();
    last_present_result_ = RENODX_MV_RESULT_NO_FRAME;
    const auto clear_pending = [this]() {
      pending_.reset();
      pending_submission_count_ = 0u;
    };
    if (!CaptureRequested()) {
      clear_pending();
      return last_present_result_ = RENODX_MV_RESULT_INACTIVE;
    }
    if (pending_submission_count_ == 0u || !pending_.has_value()) {
      clear_pending();
      return last_present_result_;
    }
    if (pending_submission_count_ != 1u) {
      clear_pending();
      return last_present_result_ = RENODX_MV_RESULT_AMBIGUOUS_FRAME;
    }
    if (native_device == 0u
        || pending_->frame.native_device != native_device) {
      clear_pending();
      return last_present_result_ = RENODX_MV_RESULT_DEVICE_MISMATCH;
    }
    if (native_queue == 0u || pending_->native_queue != native_queue) {
      clear_pending();
      return last_present_result_ = RENODX_MV_RESULT_CONTRACT_MISMATCH;
    }
    pending_->frame.present_serial = NextNonZero(next_present_serial_);
    latched_ = pending_->frame;
    clear_pending();
    return last_present_result_ = RENODX_MV_RESULT_SUCCESS;
  }

  [[nodiscard]] RenodxMotionVectorResult Acquire(
      std::uint64_t expected_native_device,
      std::uint64_t last_frame_serial,
      RenodxMotionVectorFrameV1* output) const {
    if (output == nullptr || output->struct_size < sizeof(*output)
        || output->abi_version != RENODX_MV_PROVIDER_ABI_VERSION) {
      return RENODX_MV_RESULT_ABI_MISMATCH;
    }
    std::scoped_lock lock(mutex_);
    if (!CaptureRequested()) return RENODX_MV_RESULT_INACTIVE;
    if (!latched_.has_value()) return last_present_result_;
    if (latched_->native_device != expected_native_device) {
      return RENODX_MV_RESULT_DEVICE_MISMATCH;
    }
    if (latched_->frame_serial <= last_frame_serial) {
      return RENODX_MV_RESULT_STALE_FRAME;
    }
    *output = *latched_;
    return RENODX_MV_RESULT_SUCCESS;
  }

  void ResetCommandList(std::uint64_t command_buffer) {
    if (command_buffer == 0u) return;
    std::scoped_lock lock(mutex_);
    recorded_.erase(command_buffer);
  }

  void InvalidateResource(
      std::uint64_t resource,
      std::uint64_t resource_view = 0u) {
    if (resource == 0u && resource_view == 0u) return;
    std::scoped_lock lock(mutex_);
    const auto matches = [resource, resource_view](const Candidate& candidate) {
      return (resource != 0u && candidate.frame.resource == resource)
             || (resource_view != 0u
                 && candidate.frame.resource_view == resource_view);
    };
    bool found = pending_.has_value() && matches(*pending_);
    found |= latched_.has_value()
             && ((resource != 0u && latched_->resource == resource)
                 || (resource_view != 0u
                     && latched_->resource_view == resource_view));
    for (auto it = recorded_.begin(); it != recorded_.end();) {
      if (matches(it->second)) {
        found = true;
        it = recorded_.erase(it);
      } else {
        ++it;
      }
    }
    if (found) AdvanceGenerationLocked();
  }

  void InvalidateAll() {
    std::scoped_lock lock(mutex_);
    AdvanceGenerationLocked();
  }

  [[nodiscard]] std::uint64_t Generation() const {
    std::scoped_lock lock(mutex_);
    return generation_;
  }

 private:
  struct Candidate {
    RenodxMotionVectorFrameV1 frame = {};
    std::uint64_t native_queue = 0u;
  };

  static std::uint64_t NextNonZero(std::uint64_t& value) noexcept {
    ++value;
    if (value == 0u) ++value;
    return value;
  }

  void AdvanceGenerationLocked() {
    NextNonZero(generation_);
    recorded_.clear();
    pending_.reset();
    latched_.reset();
    pending_submission_count_ = 0u;
    last_present_result_ = RENODX_MV_RESULT_NO_FRAME;
  }

  mutable std::mutex mutex_;
  std::atomic_bool consumer_active_ = false;
  std::atomic_bool native_mode_ = true;
  std::uint64_t generation_ = 1u;
  std::uint64_t next_frame_serial_ = 0u;
  std::uint64_t next_submission_serial_ = 0u;
  std::uint64_t next_present_serial_ = 0u;
  std::unordered_map<std::uint64_t, Candidate> recorded_;
  std::optional<Candidate> pending_;
  std::optional<RenodxMotionVectorFrameV1> latched_;
  std::uint32_t pending_submission_count_ = 0u;
  RenodxMotionVectorResult last_present_result_ = RENODX_MV_RESULT_NO_FRAME;
};

}  // namespace renodx::games::detroitbecomehuman::external_motion_vectors

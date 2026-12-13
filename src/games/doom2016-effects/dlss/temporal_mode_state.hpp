#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <unordered_map>

#include "dlss_policy.hpp"

namespace renodx::games::doom2016::effects::dlss {

class TemporalModeState {
 public:
  struct Authorization {
    std::uint64_t mode_generation = 0u;
    std::uint64_t recording_generation = 0u;
    bool successful_output = false;
  };

  static constexpr std::size_t kAuthorizationCapacity = 8u;

  [[nodiscard]] Mode GetMode() const {
    return mode_.load(std::memory_order_acquire);
  }

  [[nodiscard]] std::uint64_t GetGeneration() const {
    return generation_.load(std::memory_order_acquire);
  }

  std::uint64_t ConfigurePreset(Preset preset) {
    const auto previous = preset_.exchange(preset, std::memory_order_acq_rel);
    if (previous == preset) return GetGeneration();
    return Configure(GetMode(), true);
  }

  [[nodiscard]] Preset GetPreset() const {
    return preset_.load(std::memory_order_acquire);
  }

  std::uint64_t Configure(Mode mode, bool force_generation = false) {
    const auto previous = mode_.exchange(mode, std::memory_order_acq_rel);
    if (previous == mode && !force_generation) return GetGeneration();
    const auto generation = generation_.fetch_add(
                                1u,
                                std::memory_order_acq_rel)
                            + 1u;
    const std::scoped_lock lock(mutex_);
    authorizations_.clear();
    return generation;
  }

  void SetSharpening(float value) {
    sharpening_.store(ParseSharpening(value), std::memory_order_release);
  }

  [[nodiscard]] float GetSharpening() const {
    return sharpening_.load(std::memory_order_acquire);
  }

  [[nodiscard]] bool Authorize(
      std::uint64_t command_buffer,
      std::uint64_t recording_generation,
      std::uint64_t expected_mode_generation,
      bool successful_output) {
    if (command_buffer == 0u || recording_generation == 0u
        || expected_mode_generation == 0u || !successful_output) {
      return false;
    }
    const std::scoped_lock lock(mutex_);
    if (mode_.load(std::memory_order_acquire) != Mode::kDlaa
        || generation_.load(std::memory_order_acquire)
               != expected_mode_generation) {
      return false;
    }
    if (!authorizations_.contains(command_buffer)
        && authorizations_.size() >= kAuthorizationCapacity) {
      return false;
    }
    authorizations_[command_buffer] = Authorization{
        .mode_generation = expected_mode_generation,
        .recording_generation = recording_generation,
        .successful_output = true,
    };
    return true;
  }

  [[nodiscard]] bool IsAuthorized(
      std::uint64_t command_buffer,
      std::uint64_t recording_generation) const {
    if (GetMode() != Mode::kDlaa) return false;
    const std::scoped_lock lock(mutex_);
    const auto pair = authorizations_.find(command_buffer);
    if (pair == authorizations_.end()) return false;
    return pair->second.successful_output
           && pair->second.mode_generation == GetGeneration()
           && pair->second.recording_generation == recording_generation;
  }

  void RevokeAll() {
    const std::scoped_lock lock(mutex_);
    authorizations_.clear();
  }

 private:
  std::atomic<Mode> mode_ = Mode::kNative;
  std::atomic<Preset> preset_ = Preset::kK;
  std::atomic<std::uint64_t> generation_ = 1u;
  std::atomic<float> sharpening_ = 0.f;
  mutable std::mutex mutex_;
  std::unordered_map<std::uint64_t, Authorization> authorizations_;
};

}  // namespace renodx::games::doom2016::effects::dlss

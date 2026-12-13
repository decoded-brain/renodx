/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>

#include "temporal_mode_state.hpp"
#include "../temporal/temporal_abi.h"
#include "../temporal/vulkan_runtime_abi.hpp"

namespace renodx::games::doom2016::effects::dlss::dlaa_runtime {

enum class FrameStatus : std::uint32_t {
  kNative = 0u,
  kContractIncomplete,
  kJitterUnavailable,
  kAdapterUnavailable,
  kPrepareFallback,
  kFeatureCreationFrame,
  kNgxFallback,
  kStaleMode,
  kCommitFallback,
  kDlaaActive,
};

struct FrameResult {
  FrameStatus status = FrameStatus::kNative;
  std::uint32_t adapter_detail = 0u;
  std::uint32_t ngx_stage = 0u;
  std::int32_t ngx_result = 0;
  std::int32_t vk_result = 0;
  std::uint64_t feature_generation = 0u;
  bool output_committed = false;
};

struct RenderPassBoundary {
  std::uint64_t command_buffer = 0u;
  std::uint64_t observation_serial = 0u;
  std::uint64_t recording_generation = 0u;
  bool later_subpass = false;
};

[[nodiscard]] FrameResult ProcessFrame(
    const temporal::RuntimeDeviceInfo& device,
    const RenderPassBoundary& boundary,
    const Doom2016EffectsTemporalFrameSnapshot& snapshot,
    TemporalModeState* mode_state);

void Shutdown(VkDevice device) noexcept;

[[nodiscard]] FrameStatus GetLastStatus() noexcept;
[[nodiscard]] const char* GetLastStatusText() noexcept;

}  // namespace renodx::games::doom2016::effects::dlss::dlaa_runtime

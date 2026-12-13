/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>

#include "../../../utils/dlss/ngx_vulkan.hpp"
#include "dlss_policy.hpp"
#include "../temporal/vulkan_runtime_abi.hpp"

namespace renodx::games::doom2016::effects::dlss::ngx_runtime {

enum class Status : std::uint32_t {
  kUnavailable = 0u,
  kInitializing,
  kInitialized,
  kFeatureCreated,
  kReady,
  kFailed,
};

struct EvaluationRequest {
  std::uint64_t recording_key = 0u;
  VkCommandBuffer command_buffer = VK_NULL_HANDLE;
  const renodx::utils::dlss::vulkan::ImageResource* color = nullptr;
  const renodx::utils::dlss::vulkan::ImageResource* depth = nullptr;
  const renodx::utils::dlss::vulkan::ImageResource* motion_vectors = nullptr;
  const renodx::utils::dlss::vulkan::ImageResource* output = nullptr;
  float jitter_x = 0.f;
  float jitter_y = 0.f;
  float motion_vector_scale_x = 1.f;
  float motion_vector_scale_y = 1.f;
  float pre_exposure = 1.f;
  std::uint32_t render_width = 0u;
  std::uint32_t render_height = 0u;
  bool one_time_submit = false;
  bool reset = false;
};

struct EvaluationResult {
  std::uint32_t operation_stage = 0u;
  std::int32_t ngx_result = 0;
  std::int32_t vk_result = 0;
  std::uint64_t feature_generation = 0u;
  std::uint64_t recording_epoch = 0u;
  bool feature_creation_frame = false;
  bool output_valid = false;

  [[nodiscard]] bool Succeeded() const noexcept {
    return !feature_creation_frame && output_valid
           && NVSDK_NGX_SUCCEED(ngx_result) && vk_result == VK_SUCCESS;
  }
};

[[nodiscard]] bool EnsureConfigured(
    const temporal::RuntimeDeviceInfo& device,
    std::uint32_t width,
    std::uint32_t height,
    Preset preset);

[[nodiscard]] EvaluationResult Evaluate(
    const EvaluationRequest& request);

void Shutdown(VkDevice device) noexcept;

[[nodiscard]] Status GetStatus() noexcept;
[[nodiscard]] const char* GetStatusText() noexcept;

}  // namespace renodx::games::doom2016::effects::dlss::ngx_runtime

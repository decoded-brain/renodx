/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace renodx::games::doom2016::effects::dlss::adapter_shaders {

inline constexpr std::array<std::uint32_t, 3u> kWorkgroupSize = {
    8u, 8u, 1u};

struct PrepareBindings {
  static constexpr std::uint32_t kHighFrequencyConstants = 0u;
  static constexpr std::uint32_t kLowFrequencyConstants = 1u;
  static constexpr std::uint32_t kDepth = 2u;
  static constexpr std::uint32_t kObjectMotion = 3u;
  static constexpr std::uint32_t kCurrentColor = 4u;
  static constexpr std::uint32_t kOutputColor = 5u;
  static constexpr std::uint32_t kOutputMotion = 6u;
};

[[nodiscard]] std::span<const std::uint32_t>
GetPrepareColorMotionSpirv() noexcept;

}  // namespace renodx::games::doom2016::effects::dlss::adapter_shaders

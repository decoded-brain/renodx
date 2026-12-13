/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <span>

namespace renodx::games::doom2016::effects::dlss::graphics_commit_shaders {

inline constexpr std::uint32_t kCommitPushConstantSize = 16u;

struct Bindings {
  static constexpr std::uint32_t kNgxOutputColor = 0u;
  static constexpr std::uint32_t kPreparedColorReference = 1u;
};

struct PrepareBindings {
  static constexpr std::uint32_t kHighFrequencyConstants = 0u;
  static constexpr std::uint32_t kLowFrequencyConstants = 1u;
  static constexpr std::uint32_t kDepth = 2u;
  static constexpr std::uint32_t kObjectMotion = 3u;
  static constexpr std::uint32_t kCurrentColor = 4u;
  static constexpr std::uint32_t kNativeTemporalColor = 5u;
};

[[nodiscard]] std::span<const std::uint32_t> GetVertexSpirv() noexcept;
[[nodiscard]] std::span<const std::uint32_t> GetFragmentSpirv() noexcept;
[[nodiscard]] std::span<const std::uint32_t> GetPrepareFragmentSpirv() noexcept;

}  // namespace renodx::games::doom2016::effects::dlss::graphics_commit_shaders

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace renodx::games::doom2016::effects::temporal {

struct alignas(16) Float4 {
  float x = 0.f;
  float y = 0.f;
  float z = 0.f;
  float w = 0.f;
};

struct alignas(16) HighFrequencyConstants {
  Float4 texsize;
  Float4 previous_view_projection_w;
  Float4 previous_view_projection_x;
  Float4 previous_view_projection_y;
  Float4 render_position_to_view_texture;
  Float4 downsample_type;
  Float4 filter_weights_0;
  Float4 filter_weights_1;
  Float4 filter_weights_3;
  Float4 filter_weights_4;
  Float4 filter_weights_2;
  Float4 filter_weights_5;
  Float4 previous_texture_size;
  Float4 motion_blur_parameters;
};

struct alignas(16) LowFrequencyConstants {
  Float4 projection_matrix_z;
  Float4 frustum_vector_top_left;
  Float4 frustum_vector_top_right;
  Float4 resolution_scale;
  Float4 frustum_vector_bottom_left;
  Float4 frustum_vector_bottom_right;
  Float4 global_view_origin;
};

struct alignas(16) AdapterConstants {
  HighFrequencyConstants high;
  LowFrequencyConstants low;
};

enum class MotionVectorDomain : std::uint32_t {
  kCurrentMinusPreviousUv = 0u,
};

enum class DynamicSemanticStatus : std::uint32_t {
  kUnverified = 0u,
  kDerived = 1u,
  kVerified = 2u,
};

struct DynamicSemantics {
  DynamicSemanticStatus jitter = DynamicSemanticStatus::kUnverified;
  DynamicSemanticStatus reset = DynamicSemanticStatus::kUnverified;
  DynamicSemanticStatus exposure = DynamicSemanticStatus::kUnverified;
  DynamicSemanticStatus motion_scale = DynamicSemanticStatus::kUnverified;
};

inline constexpr MotionVectorDomain kNativeMotionVectorDomain =
    MotionVectorDomain::kCurrentMinusPreviousUv;
inline constexpr DynamicSemantics kCapturedDynamicSemantics = {
    .jitter = DynamicSemanticStatus::kVerified,
    .reset = DynamicSemanticStatus::kUnverified,
    .exposure = DynamicSemanticStatus::kVerified,
    .motion_scale = DynamicSemanticStatus::kVerified,
};

struct TemporalFilterCenter {
  float x = 0.f;
  float y = 0.f;
  bool valid = false;
};

struct MotionVectorScale {
  float x = 0.f;
  float y = 0.f;
};

[[nodiscard]] inline MotionVectorScale GetNgxMotionVectorScale(
    std::uint32_t width,
    std::uint32_t height) {
  // DOOM stores current - previous UV and subtracts it to fetch history.
  // DLSS expects the offset that is added to the current pixel to reach its
  // previous-frame position, so both axes must be negated while converting
  // normalized UV values to render-pixel space.
  return {
      .x = -static_cast<float>(width),
      .y = -static_cast<float>(height),
  };
}

[[nodiscard]] inline TemporalFilterCenter DecodeTemporalFilterCenter(
    const HighFrequencyConstants& constants) {
  const float left = constants.filter_weights_3.x
                     + constants.filter_weights_3.w
                     + constants.filter_weights_4.z;
  const float center_x = constants.filter_weights_3.y
                         + constants.filter_weights_4.x
                         + constants.filter_weights_4.w;
  const float right = constants.filter_weights_3.z
                      + constants.filter_weights_4.y
                      + constants.filter_weights_5.x;
  const float top = constants.filter_weights_3.x
                    + constants.filter_weights_3.y
                    + constants.filter_weights_3.z;
  const float center_y = constants.filter_weights_3.w
                         + constants.filter_weights_4.x
                         + constants.filter_weights_4.y;
  const float bottom = constants.filter_weights_4.z
                       + constants.filter_weights_4.w
                       + constants.filter_weights_5.x;
  if (!(left > 0.f && center_x > 0.f && right > 0.f && top > 0.f
        && center_y > 0.f && bottom > 0.f)) {
    return {};
  }
  const float coefficient_x = -0.5f * std::log(left * right / (center_x * center_x));
  const float coefficient_y = -0.5f * std::log(top * bottom / (center_y * center_y));
  constexpr float kCapturedGaussianCoefficient = 8.f / 9.f;
  constexpr float kCoefficientTolerance = 1e-4f;
  if (!std::isfinite(coefficient_x) || !std::isfinite(coefficient_y)
      || std::abs(coefficient_x - kCapturedGaussianCoefficient)
             > kCoefficientTolerance
      || std::abs(coefficient_y - kCapturedGaussianCoefficient)
             > kCoefficientTolerance) {
    return {};
  }
  const float x = std::log(right / left) / (4.f * coefficient_x);
  const float y = std::log(bottom / top) / (4.f * coefficient_y);
  if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 0.5f
      || std::abs(y) > 0.5f) {
    return {};
  }
  return {.x = x, .y = y, .valid = true};
}

[[nodiscard]] inline TemporalFilterCenter DecodeNgxJitterOffset(
    const HighFrequencyConstants& constants) {
  auto center = DecodeTemporalFilterCenter(constants);
  if (!center.valid) return center;
  // DOOM's Gaussian weights reconstruct the jittered current image at the
  // stable output pixel. Their center is therefore the inverse of the
  // projection jitter expected by NGX.
  center.x = -center.x;
  center.y = -center.y;
  return center;
}

[[nodiscard]] inline bool RequiresNgxHistoryReset(
    bool prior_commit_valid,
    std::uint64_t prior_native_output,
    std::uint64_t current_native_history) {
  return !prior_commit_valid || prior_native_output == 0u
         || current_native_history == 0u
         || current_native_history != prior_native_output;
}

static_assert(sizeof(Float4) == 16u);
static_assert(sizeof(HighFrequencyConstants) == 224u);
static_assert(sizeof(LowFrequencyConstants) == 112u);
static_assert(sizeof(AdapterConstants) == 336u);
static_assert(offsetof(HighFrequencyConstants, texsize) == 0u);
static_assert(
    offsetof(HighFrequencyConstants, previous_view_projection_w) == 16u);
static_assert(
    offsetof(HighFrequencyConstants, render_position_to_view_texture) == 64u);
static_assert(
    offsetof(HighFrequencyConstants, previous_texture_size) == 192u);
static_assert(
    offsetof(HighFrequencyConstants, motion_blur_parameters) == 208u);
static_assert(offsetof(LowFrequencyConstants, projection_matrix_z) == 0u);
static_assert(offsetof(LowFrequencyConstants, resolution_scale) == 48u);
static_assert(offsetof(LowFrequencyConstants, global_view_origin) == 96u);
static_assert(offsetof(AdapterConstants, low) == 224u);

}  // namespace renodx::games::doom2016::effects::temporal

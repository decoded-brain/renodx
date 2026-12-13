#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "../supported_build.hpp"

namespace renodx::games::doom2016::effects::dlss {

enum class Mode : std::uint32_t {
  kNative = 0u,
  kDlaa = 1u,
};

enum class Preset : std::uint32_t {
  kK = 0u,
  kL = 1u,
  kM = 2u,
};

struct RuntimeVersion {
  std::uint16_t major = 0u;
  std::uint16_t minor = 0u;
  std::uint16_t patch = 0u;
  std::uint16_t build = 0u;
  bool valid = false;
};

enum class Eligibility : std::uint32_t {
  kEligible = 0u,
  kNativeSelected,
  kWrongTemporalShader,
  kZeroExtent,
  kNonNativeExtent,
  kVerificationIncomplete,
  kNgxUnavailable,
  kFeatureUnavailable,
};

enum VerificationBit : std::uint32_t {
  kVerifiedCurrentColor = 1u << 0u,
  kVerifiedDepth = 1u << 1u,
  kVerifiedMotionVectors = 1u << 2u,
  kVerifiedMotionVectorDomain = 1u << 3u,
  kVerifiedJitter = 1u << 4u,
  kVerifiedExposure = 1u << 5u,
  kVerifiedReset = 1u << 6u,
  kVerifiedAuxiliaryOutputs = 1u << 7u,
  kVerifiedOutputRouting = 1u << 8u,
  kVerifiedCommandLifecycle = 1u << 9u,
  kVerifiedVulkanState = 1u << 10u,
};

inline constexpr std::uint32_t kRequiredVerificationBits =
    kVerifiedCurrentColor
    | kVerifiedDepth
    | kVerifiedMotionVectors
    | kVerifiedMotionVectorDomain
    | kVerifiedJitter
    | kVerifiedExposure
    | kVerifiedReset
    | kVerifiedAuxiliaryOutputs
    | kVerifiedOutputRouting
    | kVerifiedCommandLifecycle
    | kVerifiedVulkanState;

struct FrameEligibility {
  Mode mode = Mode::kNative;
  std::uint32_t shader_crc = 0u;
  std::uint32_t render_width = 0u;
  std::uint32_t render_height = 0u;
  std::uint32_t output_width = 0u;
  std::uint32_t output_height = 0u;
  std::uint32_t verification_bits = 0u;
  bool ngx_available = false;
  bool feature_available = false;
};

[[nodiscard]] inline Mode ParsePersistedMode(float value) {
  if (!std::isfinite(value) || std::floor(value) != value) {
    return Mode::kNative;
  }
  return value == static_cast<float>(Mode::kDlaa)
             ? Mode::kDlaa
             : Mode::kNative;
}

[[nodiscard]] inline Preset ParsePersistedPreset(float value) {
  if (!std::isfinite(value) || std::floor(value) != value
      || value < static_cast<float>(Preset::kK)
      || value > static_cast<float>(Preset::kM)) {
    return Preset::kK;
  }
  switch (static_cast<std::uint32_t>(value)) {
    case static_cast<std::uint32_t>(Preset::kL): return Preset::kL;
    case static_cast<std::uint32_t>(Preset::kM): return Preset::kM;
    default: return Preset::kK;
  }
}

[[nodiscard]] inline constexpr std::uint32_t NgxPresetValue(Preset preset) {
  switch (preset) {
    case Preset::kL: return 12u;
    case Preset::kM: return 13u;
    default: return 11u;
  }
}

[[nodiscard]] inline constexpr const char* PresetName(Preset preset) {
  switch (preset) {
    case Preset::kL: return "L";
    case Preset::kM: return "M";
    default: return "K";
  }
}

[[nodiscard]] inline constexpr bool RuntimeAtLeast(
    const RuntimeVersion& version,
    std::uint16_t major,
    std::uint16_t minor) {
  return version.valid
         && (version.major > major
             || (version.major == major && version.minor >= minor));
}

[[nodiscard]] inline constexpr bool SupportsPreset(
    Preset preset,
    const RuntimeVersion& version) {
  return preset == Preset::kK || RuntimeAtLeast(version, 310u, 5u);
}

[[nodiscard]] inline float ParseSharpening(float value) {
  if (!std::isfinite(value)) return 0.f;
  return std::clamp(value, 0.f, 100.f) * 0.01f;
}

[[nodiscard]] inline Eligibility CheckEligibility(
    const FrameEligibility& inputs) {
  if (inputs.mode != Mode::kDlaa) return Eligibility::kNativeSelected;
  if (inputs.shader_crc
      != supported_build::kTemporalPixelShaderCrc) {
    return Eligibility::kWrongTemporalShader;
  }
  if (inputs.render_width == 0u || inputs.render_height == 0u
      || inputs.output_width == 0u || inputs.output_height == 0u) {
    return Eligibility::kZeroExtent;
  }
  if (inputs.render_width != inputs.output_width
      || inputs.render_height != inputs.output_height) {
    return Eligibility::kNonNativeExtent;
  }
  if ((inputs.verification_bits & kRequiredVerificationBits)
      != kRequiredVerificationBits) {
    return Eligibility::kVerificationIncomplete;
  }
  if (!inputs.ngx_available) return Eligibility::kNgxUnavailable;
  if (!inputs.feature_available) return Eligibility::kFeatureUnavailable;
  return Eligibility::kEligible;
}

[[nodiscard]] inline const char* EligibilityName(Eligibility eligibility) {
  switch (eligibility) {
    case Eligibility::kEligible: return "DLAA Active";
    case Eligibility::kNativeSelected: return "Native";
    case Eligibility::kWrongTemporalShader: return "Waiting for Temporal Pass";
    case Eligibility::kZeroExtent:
    case Eligibility::kNonNativeExtent:
    case Eligibility::kVerificationIncomplete:
      return "Temporal Contract Unverified";
    case Eligibility::kNgxUnavailable: return "NGX Unavailable";
    case Eligibility::kFeatureUnavailable: return "NGX Fallback";
  }
  return "NGX Fallback";
}

}  // namespace renodx::games::doom2016::effects::dlss

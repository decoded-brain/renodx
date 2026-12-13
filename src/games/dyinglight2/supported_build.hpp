#pragma once

#include <cstdint>
#include <string_view>

namespace renodx::games::dyinglight2::supported_build {

inline constexpr std::string_view kTestedGameVersion =
    "1.29.2 / 1.0.202608161953";
inline constexpr std::uint64_t kSteamBuildId = 24'811'796ull;
inline constexpr std::string_view kExecutableValidationWarning =
    "WARNING: Dying Light 2 executable identity validation is disabled; "
    "this addon targets Steam build 24811796 and may not work on other builds.";

inline constexpr std::uint32_t kToneMapShaderCrc = 0xDDFB51E2u;
inline constexpr std::uint32_t kRationalExposureShaderCrc = 0x2378686Bu;
inline constexpr std::uint32_t kFilmicExposureShaderCrc = 0x3E36DA5Bu;
inline constexpr std::uint32_t kLensFlareShaderCrc = 0x43BA757Du;
inline constexpr std::uint32_t kFinalBlitShaderCrc = 0xAD085E81u;

}  // namespace renodx::games::dyinglight2::supported_build

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace renodx::games::doom2016::effects::supported_build {

inline constexpr std::string_view kExecutableName = "DOOMx64vk.exe";
inline constexpr std::string_view kExecutableSha256 =
    "3D8B4393649F80BDAE85C19AE2C985C45EC9AC54F74AB04A18816E30EAD63C21";
inline constexpr std::array<std::uint8_t, 32u> kExecutableSha256Bytes = {
    0x3D,
    0x8B,
    0x43,
    0x93,
    0x64,
    0x9F,
    0x80,
    0xBD,
    0xAE,
    0x85,
    0xC1,
    0x9A,
    0xE2,
    0xC9,
    0x85,
    0xC4,
    0x5E,
    0xC9,
    0xAC,
    0x54,
    0xF7,
    0x4A,
    0xB0,
    0x4A,
    0x18,
    0x81,
    0x6E,
    0x30,
    0xEA,
    0xD6,
    0x3C,
    0x21,
};
inline constexpr std::uint64_t kExecutableSize = 101529088ull;
inline constexpr std::uint64_t kSteamAppId = 379720ull;
inline constexpr std::uint64_t kSteamBuildId = 13954591ull;

inline constexpr std::uint32_t kTemporalPixelShaderCrc = 0x09C364F3u;
inline constexpr std::size_t kTemporalPixelShaderByteSize = 33792u;
inline constexpr std::uint32_t kFullscreenVertexShaderCrc = 0x121000CCu;
inline constexpr std::size_t kFullscreenVertexShaderByteSize = 816u;

inline constexpr std::uint32_t kTemporalSet = 0u;
inline constexpr std::uint32_t kHighFrequencyUboBinding = 0u;
inline constexpr std::uint32_t kLowFrequencyUboBinding = 1u;
inline constexpr std::uint32_t kDepthBinding = 2u;
inline constexpr std::uint32_t kObjectMotionBinding = 3u;
inline constexpr std::uint32_t kCurrentColorBinding = 4u;
inline constexpr std::uint32_t kTransparencyColorBinding = 5u;
inline constexpr std::uint32_t kHistoryColorBinding = 6u;
inline constexpr std::size_t kHighFrequencyUboSize = 224u;
inline constexpr std::size_t kLowFrequencyUboSize = 112u;

inline constexpr bool kRawVulkanObserverEnabled = true;
inline constexpr bool kNgxBootstrapEnabled = true;
inline constexpr bool kNgxDlaaEnabled = true;
inline constexpr std::array<std::string_view, 1u>
    kNgxInstanceExtensions = {
        "VK_KHR_get_physical_device_properties2",
};
inline constexpr std::array<std::string_view, 4u>
    kNgxDeviceExtensions = {
        "VK_NVX_binary_import",
        "VK_NVX_image_view_handle",
        "VK_KHR_buffer_device_address",
        "VK_KHR_push_descriptor",
};

[[nodiscard]] inline constexpr bool MatchesExecutableIdentity(
    std::uint64_t size,
    const std::array<std::uint8_t, 32u>& digest) {
  return size == kExecutableSize && digest == kExecutableSha256Bytes;
}

}  // namespace renodx::games::doom2016::effects::supported_build

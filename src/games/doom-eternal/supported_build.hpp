#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace renodx::games::doom_eternal::supported_build {

// Runtime identity is deliberately name-only. Shader bytecode, layout and
// native-HDR contracts decide whether each replacement can be used safely.
inline constexpr std::wstring_view kTargetExecutableName =
    L"DOOMEternalx64vk.exe";

// These identify the build inspected during development. They are retained as
// provenance and offline-test evidence, not as a runtime executable allowlist.
inline constexpr std::string_view kInspectedExecutableSha256 =
    "69DC13E88D1C19133EAD7950DC64EBCBD4A5A3F6BD6F9C336EBFFE56DF6A1C11";
inline constexpr std::uint64_t kInspectedExecutableSize = 77207984ull;
inline constexpr std::uint32_t kSteamAppId = 782330u;

// Exact shader byte sizes come from the inspected executable's original
// SPIR-V modules. Runtime verification requires a captured dispatch/draw, not
// merely module discovery or replacement-pipeline creation.
struct CandidateShaderContract {
  std::uint32_t crc32;
  std::string_view role;
  std::size_t original_byte_size;
  bool runtime_verified;
};

inline constexpr std::uint32_t kIntroOutputShaderCrc = 0xE67752B1u;
inline constexpr std::uint32_t kNativeLutBuilderShaderCrc = 0x7EAD74D2u;
inline constexpr std::uint32_t kSceneColorGradeShaderCrc = 0x0EBF1051u;
inline constexpr std::uint32_t kFinalSceneUiPqShaderCrc = 0x36EAB036u;

inline constexpr std::array<CandidateShaderContract, 4u> kCandidateShaders = {{
    {kIntroOutputShaderCrc, "intro/boot output", 8040u, false},
    {kNativeLutBuilderShaderCrc, "native LUT builder", 34420u, true},
    {kSceneColorGradeShaderCrc, "scene color grade", 87200u, true},
    {kFinalSceneUiPqShaderCrc, "final scene/UI/PQ", 50784u, true},
}};

namespace shader_abi_scaffold {

// The runtime-verified 64-byte payload is represented as sixteen four-byte
// slots. C++ layout assertions and per-stage SPIR-V reflection fixtures pin the
// scalar offsets and the 16-byte native-prefix transport used by each
// injection-consuming target.
enum class Slot : std::size_t {
  kPeakNits = 0u,
  kGameNits,
  kUiNits,
  kToneMapType,
  kExposure,
  kHighlights,
  kShadows,
  kContrast,
  kSaturation,
  kHighlightSaturation,
  kPsychoCone,
  kPsychoExposureMatch,
  kPsychoVanillaSlope,
  kNativeHdrActive,
  kScenePathActive,
  kSceneBt2020,
};

inline constexpr std::size_t kSlotSize = sizeof(std::uint32_t);
inline constexpr std::size_t kSlotCount = 16u;
inline constexpr std::size_t kByteSize = kSlotSize * kSlotCount;
inline constexpr std::size_t kAlignment = 16u;
inline constexpr bool kRuntimeVerified = true;

[[nodiscard]] constexpr std::size_t OffsetOf(Slot slot) {
  return static_cast<std::size_t>(slot) * kSlotSize;
}

}  // namespace shader_abi_scaffold

}  // namespace renodx::games::doom_eternal::supported_build

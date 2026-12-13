#ifndef SRC_GAMES_DETROITBECOMEHUMAN_ULTRAWIDE_HPP_
#define SRC_GAMES_DETROITBECOMEHUMAN_ULTRAWIDE_HPP_

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <Windows.h>

namespace renodx::games::detroitbecomehuman::ultrawide {

inline constexpr std::uint32_t kSupportedExeTimestamp = 0x64DD1BF3u;
inline constexpr std::uint32_t kSupportedExeImageSize = 0x038C1000u;

inline constexpr float kVanillaAspect = 16.f / 9.f;
inline constexpr float kNativeUiHalfExtent = 0.5f;
inline constexpr float kDefaultTargetAspect = 3440.f / 1440.f;

struct ActiveValues {
  float aspect_ratio;
};

constexpr ActiveValues CalculateActiveValues(
    std::uint32_t width,
    std::uint32_t height,
    bool enabled) {
  float detected_aspect = kVanillaAspect;
  if (width != 0u && height != 0u) {
    detected_aspect = static_cast<float>(width) / static_cast<float>(height);
  }

  const float active_aspect = enabled && detected_aspect > kVanillaAspect
                                  ? detected_aspect
                                  : kVanillaAspect;
  return {
      .aspect_ratio = active_aspect,
  };
}

struct PatternByte {
  std::uint8_t value;
  bool wildcard = false;
};

template <std::size_t PatternSize, std::size_t InstructionSize>
struct PatchSpec {
  std::array<PatternByte, PatternSize> pattern;
  std::size_t instruction_offset;
  std::array<std::uint8_t, InstructionSize> instruction;
  std::size_t displacement_offset;
  std::size_t expected_pattern_file_offset;
  std::uintptr_t expected_instruction_rva;
  std::uintptr_t expected_original_target_rva;
};

template <std::size_t PatternSize, std::size_t InstructionSize>
consteval bool IsPatchSpecValid(const PatchSpec<PatternSize, InstructionSize>& spec) {
  if (spec.instruction_offset + InstructionSize > PatternSize
      || spec.displacement_offset + sizeof(std::int32_t) != InstructionSize) {
    return false;
  }
  for (std::size_t index = 0; index < InstructionSize; ++index) {
    const auto& pattern_byte = spec.pattern[spec.instruction_offset + index];
    if (pattern_byte.wildcard || pattern_byte.value != spec.instruction[index]) return false;
  }
  return true;
}

inline constexpr PatchSpec<21u, 8u> kAspectGetterPatch = {
    .pattern = {{{0xF3},
                 {0x0F},
                 {0x10},
                 {0x05},
                 {0x3D},
                 {0x0C},
                 {0xD4},
                 {0x01},
                 {0xC3},
                 {0xF3},
                 {0x0F},
                 {0x10},
                 {0x05},
                 {0x80},
                 {0x0C},
                 {0xD4},
                 {0x01},
                 {0xC3},
                 {0xCC},
                 {0xCC},
                 {0xCC}}},
    .instruction_offset = 9u,
    .instruction = {0xF3, 0x0F, 0x10, 0x05, 0x80, 0x0C, 0xD4, 0x01},
    .displacement_offset = 4u,
    .expected_pattern_file_offset = 0x15BB03u,
    .expected_instruction_rva = 0x15C50Cu,
    .expected_original_target_rva = 0x1E9D194u,
};

inline constexpr PatchSpec<33u, 9u> kUiHalfExtentPatch = {
    .pattern = {{{0x48},
                 {0x8B},
                 {0x03},
                 {0x48},
                 {0x8B},
                 {0xCB},
                 {0xFF},
                 {0x50},
                 {0x10},
                 {0x48},
                 {0x8B},
                 {0x03},
                 {0x48},
                 {0x8B},
                 {0xCB},
                 {0xF3},
                 {0x44},
                 {0x0F},
                 {0x10},
                 {0x35},
                 {0x3F},
                 {0xB0},
                 {0x2D},
                 {0x01},
                 {0x44},
                 {0x0F},
                 {0x28},
                 {0xC0},
                 {0xF3},
                 {0x45},
                 {0x0F},
                 {0x59},
                 {0xC6}}},
    .instruction_offset = 15u,
    .instruction = {0xF3, 0x44, 0x0F, 0x10, 0x35, 0x3F, 0xB0, 0x2D, 0x01},
    .displacement_offset = 5u,
    .expected_pattern_file_offset = 0xBC14F5u,
    .expected_instruction_rva = 0xBC1F04u,
    .expected_original_target_rva = 0x1E9CF4Cu,
};

static_assert(IsPatchSpecValid(kAspectGetterPatch));
static_assert(IsPatchSpecValid(kUiHalfExtentPatch));

// Native Movie::SetProjectionMatrix3D publishes the complete UI projection.
// The two game call sites pass widget+0x110 and widget+0x1B0 as matrix/movie.
inline constexpr std::uintptr_t kUiWidgetVtableRva = 0x1E8ECC8u;
inline constexpr std::uintptr_t kUiProjectionVtableSlotRva = 0x1A07070u;
inline constexpr std::uintptr_t kUiProjectionSetterRva = 0x10B0CD0u;
inline constexpr std::uintptr_t kUiScaleModeSetterRva = 0x10A7F00u;
inline constexpr std::uintptr_t kUiScaleModeGetterRva = 0x10B28E0u;
inline constexpr std::uintptr_t kUiScaleModeVtableSlotRva = 0x1A06EE8u;
inline constexpr std::array<std::uint8_t, 32u> kUiScaleModeSetterBytes = {
    0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x60, 0x48, 0x8B,
    0xD9, 0x8B, 0xFA, 0x48, 0x8B, 0x89, 0x38, 0x02, 0, 0, 0x48, 0x85, 0xC9,
    0x74, 0x23, 0x8B, 0xC2, 0xC6, 0x44, 0x24};
inline constexpr std::array<std::uint8_t, 7u> kUiScaleModeGetterBytes = {0x8B, 0x81, 0xF0, 0, 0, 0, 0xC3};
inline constexpr std::array<std::uintptr_t, 2u> kUiProjectionCallerRvas = {0xBC2366u, 0xBC2540u};
inline constexpr std::array<std::uint8_t, 23u> kUiProjectionCallerBytes = {
    0x48, 0x8B, 0x8B, 0xB0, 0x01, 0, 0, 0x48, 0x8D, 0x93, 0x10, 0x01, 0, 0,
    0x48, 0x8B, 0x01, 0xFF, 0x90, 0xF8, 0x01, 0, 0};
inline constexpr std::array<std::uint8_t, 53u> kUiProjectionSetterBytes = {
    0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x49, 0x18, 0x48, 0x8B, 0xDA,
    0x33, 0xD2, 0x48, 0x8B, 0x01, 0xFF, 0x90, 0x80, 0, 0, 0, 0x48, 0x85, 0xC0,
    0x74, 0x12, 0x4C, 0x8B, 0, 0x48, 0x8B, 0xD3, 0x48, 0x8B, 0xC8, 0x48, 0x83,
    0xC4, 0x20, 0x5B, 0x49, 0xFF, 0x60, 0x38, 0x48, 0x83, 0xC4, 0x20, 0x5B, 0xC3};
static_assert(kUiProjectionVtableSlotRva % sizeof(std::uintptr_t) == 0u);

enum class RuntimePatchId : std::uint8_t { kAspectGetter, kUiProjectionSetter };
inline constexpr std::array kRuntimePatchPlan = {
    RuntimePatchId::kAspectGetter, RuntimePatchId::kUiProjectionSetter};
inline constexpr std::size_t kAspectPatchIndex = 0u;
inline constexpr std::size_t kUiPatchIndex = 1u;

using UiProjection = std::array<float, 16u>;
enum class UiCanvasLayout { kNative, kCentered, kRight, kAnalysisHud, kReticle };

constexpr UiCanvasLayout GetUiCanvasLayout(std::string_view movie_name) {
  if (movie_name == "MP_ANALYSE_RETICLE.gfx") return UiCanvasLayout::kReticle;
  if (movie_name == "MP_ANALYZEHUD_2D.gfx") return UiCanvasLayout::kAnalysisHud;
  if (movie_name == "GLOBAL_TUTORIAL_01.gfx") return UiCanvasLayout::kRight;
  if (movie_name.starts_with("MENU_")
      || movie_name == "GLOBAL_SUBTITLES_01.gfx"
      || movie_name == "GLOBAL_LOADING_BARPMU.gfx") return UiCanvasLayout::kCentered;
  return UiCanvasLayout::kNative;
}

// Full-canvas menus use width-based native projection even when their visible
// frame rectangle is empty. Fit them by height; move only the tutorial canvas
// to the right edge. World-space markers retain their original projection.
inline bool CorrectUiCanvasProjection(
    UiProjection* projection, UiCanvasLayout layout) {
  if (layout == UiCanvasLayout::kNative) return false;
  for (const auto value : *projection) {
    if (!std::isfinite(value)) return false;
  }
  if ((*projection)[0] <= 0.f || (*projection)[5] >= 0.f) return false;
  const float aspect = -(*projection)[5] / (*projection)[0];
  if (!std::isfinite(aspect) || aspect <= kVanillaAspect) return false;
  const float scale = kVanillaAspect / aspect;
  // The reticle uses normalized coordinates over ShowAll's expanded stage,
  // unlike authored menu coordinates. Cancel its horizontal stage margin so
  // every normalized input point maps back to the same point on the display.
  for (std::size_t column = 0; column < 4u; ++column) {
    (*projection)[column] = (*projection)[column] * scale
                            + (layout == UiCanvasLayout::kRight
                                   ? (1.f - scale) * (*projection)[12u + column]
                                   : layout == UiCanvasLayout::kReticle
                                         ? (scale - 1.f) * (*projection)[12u + column] : 0.f);
    (*projection)[4u + column] *= scale;
  }
  return true;
}

struct PatchOperationResult {
  bool bytes_written = false;
  bool final_protection_restored = false;

  [[nodiscard]] constexpr bool Succeeded() const {
    return bytes_written && final_protection_restored;
  }
};

// Keep callback addresses as pointers through the atomic operation. Converting
// a function address through bit_cast<array<uint8_t, 8>> miscompiles to
// 0x8000000000000000 with the supported Clang toolchain, even without LTO.
inline PatchOperationResult AtomicWritePointer(
    void* volatile* destination, void* expected, void* replacement,
    DWORD* original_protection) {
  if (destination == nullptr || expected == nullptr || replacement == nullptr || original_protection == nullptr
      || reinterpret_cast<std::uintptr_t>(destination) % alignof(void*) != 0u) return {};
  DWORD old_protection = 0;
  if (!VirtualProtect(const_cast<void**>(destination), sizeof(void*), PAGE_READWRITE, &old_protection)) return {};
  if (*original_protection == 0u) *original_protection = old_protection;

  PatchOperationResult result;
  void* observed = InterlockedCompareExchangePointer(destination, nullptr, nullptr);
  if (observed == replacement) {
    result.bytes_written = true;
  } else if (observed == expected) {
    result.bytes_written = InterlockedCompareExchangePointer(destination, replacement, expected) == expected;
  }
  result.final_protection_restored = VirtualProtect(
      const_cast<void**>(destination), sizeof(void*), *original_protection, &old_protection) != FALSE;
  return result;
}

template <typename Apply, typename Restore, std::size_t PatchCount>
bool ApplyPatchTransaction(
    Apply&& apply,
    Restore&& restore,
    std::array<bool, PatchCount>& active_patches) {
  active_patches = {};
  for (std::size_t index = 0; index < active_patches.size(); ++index) {
    const auto result = apply(index);
    active_patches[index] = result.bytes_written;
    if (result.Succeeded()) continue;

    for (std::size_t rollback = index + 1u; rollback-- > 0u;) {
      if (!active_patches[rollback]) continue;
      if (restore(rollback).Succeeded()) active_patches[rollback] = false;
    }
    return false;
  }
  return true;
}

template <typename Restore, std::size_t PatchCount>
bool RestorePatchTransaction(
    Restore&& restore,
    std::array<bool, PatchCount>& active_patches) {
  bool restored = true;
  for (std::size_t index = active_patches.size(); index-- > 0u;) {
    if (!active_patches[index]) continue;
    if (restore(index).Succeeded()) {
      active_patches[index] = false;
    } else {
      restored = false;
    }
  }
  return restored;
}

inline std::vector<std::size_t> FindPatternMatches(
    std::span<const std::uint8_t> data,
    std::span<const PatternByte> pattern) {
  std::vector<std::size_t> matches;
  if (pattern.empty() || data.size() < pattern.size()) return matches;

  for (std::size_t offset = 0; offset <= data.size() - pattern.size(); ++offset) {
    bool matched = true;
    for (std::size_t index = 0; index < pattern.size(); ++index) {
      if (!pattern[index].wildcard && data[offset + index] != pattern[index].value) {
        matched = false;
        break;
      }
    }
    if (matched) matches.push_back(offset);
  }
  return matches;
}

inline std::optional<std::int32_t> CalculateRipDisplacement(
    std::uintptr_t next_instruction,
    std::uintptr_t target) {
  if (target >= next_instruction) {
    const auto distance = target - next_instruction;
    if (distance > static_cast<std::uintptr_t>(std::numeric_limits<std::int32_t>::max())) {
      return std::nullopt;
    }
    return static_cast<std::int32_t>(distance);
  }

  const auto distance = next_instruction - target;
  constexpr auto kMaxNegativeDistance =
      static_cast<std::uintptr_t>(std::numeric_limits<std::int32_t>::max()) + 1u;
  if (distance > kMaxNegativeDistance) return std::nullopt;
  return static_cast<std::int32_t>(-static_cast<std::int64_t>(distance));
}

}  // namespace renodx::games::detroitbecomehuman::ultrawide

#endif  // SRC_GAMES_DETROITBECOMEHUMAN_ULTRAWIDE_HPP_

#ifndef SRC_GAMES_DYINGLIGHT2_OUTPUT_STATE_HPP_
#define SRC_GAMES_DYINGLIGHT2_OUTPUT_STATE_HPP_

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>

namespace renodx::games::dyinglight2 {

struct OutputStateDecision {
  float next_shader_preset;
  bool unsettled;
};

struct MapperSwitchDecision {
  int target_mapper;
  bool install_variant;
  bool publish_injection;
};

inline MapperSwitchDecision ResolveMapperSwitch(
    int requested_mapper,
    int installed_mapper,
    int injected_mapper,
    bool device_changed) {
  const int target_mapper = std::clamp(requested_mapper, 0, 6);
  const bool install_variant = device_changed || installed_mapper != target_mapper;
  const int installed_after_present = install_variant
                                          ? target_mapper
                                          : installed_mapper;
  return {
      .target_mapper = target_mapper,
      .install_variant = install_variant,
      .publish_injection = injected_mapper != installed_after_present,
  };
}

inline OutputStateDecision ResolveOutputState(
    float desired_preset,
    float rendered_preset,
    float signaled_preset,
    bool signaled_preset_known,
    bool rendered_color_space_ready,
    bool desired_color_space_supported) {
  if (!signaled_preset_known) {
    return {
        .next_shader_preset = rendered_preset,
        .unsettled = true,
    };
  }
  const bool rendered_signal_matches = signaled_preset == rendered_preset;
  const float next_shader_preset =
      rendered_color_space_ready && rendered_signal_matches
              && desired_color_space_supported
          ? desired_preset
          : signaled_preset;
  return {
      .next_shader_preset = next_shader_preset,
      .unsettled = !rendered_color_space_ready
                   || !rendered_signal_matches
                   || rendered_preset != desired_preset
                   || next_shader_preset != desired_preset,
  };
}

inline bool IsValidFinalInjection(
    float peak_nits,
    float game_nits,
    float ui_nits,
    float output_preset) {
  return std::isfinite(peak_nits) && peak_nits >= 48.f && peak_nits <= 4000.f
         && std::isfinite(game_nits) && game_nits >= 48.f
         && game_nits <= 500.f && std::isfinite(ui_nits) && ui_nits >= 48.f
         && ui_nits <= 500.f && (output_preset == 0.f || output_preset == 1.f);
}

inline bool OwnsCarrierPair(
    std::uint64_t current_generation,
    std::uintptr_t current_swapchain,
    std::uintptr_t generation_swapchain,
    std::uint64_t pre_tone_generation,
    std::uint64_t graded_generation) {
  return current_generation != 0u && current_swapchain != 0u
         && generation_swapchain == current_swapchain
         && pre_tone_generation == current_generation
         && graded_generation == current_generation;
}

inline bool IsRetiredCarrierCleanupSuperseded(
    std::uint64_t cleanup_generation,
    std::uint64_t current_generation,
    std::uint64_t cleanup_resource,
    std::uint64_t current_carrier_generation,
    std::uint64_t current_carrier_resource,
    bool current_carrier_verified) {
  return cleanup_generation != 0u && current_generation != 0u
         && cleanup_generation != current_generation
         && current_carrier_verified
         && current_carrier_generation == current_generation
         && cleanup_resource != 0u
         && cleanup_resource == current_carrier_resource;
}

inline bool CanPublishFinalLatch(
    std::uint64_t current_generation,
    std::uint64_t eligible_generation,
    std::uintptr_t current_swapchain,
    std::uintptr_t eligible_swapchain,
    std::uint64_t current_graded_resource,
    std::uint64_t eligible_graded_resource,
    bool requires_graded_resource) {
  return current_generation != 0u
         && eligible_generation == current_generation
         && current_swapchain != 0u
         && eligible_swapchain == current_swapchain
         && (requires_graded_resource
                 ? current_graded_resource != 0u
                       && eligible_graded_resource == current_graded_resource
                 : eligible_graded_resource == 0u);
}

inline bool IsSameBackBufferSet(
    std::span<const std::uint64_t> expected,
    std::span<const std::uint64_t> candidate) {
  if (expected.size() != candidate.size() || expected.empty()) return false;
  return std::all_of(
      expected.begin(),
      expected.end(),
      [&](std::uint64_t handle) {
        return handle != 0u
               && std::find(candidate.begin(), candidate.end(), handle)
                      != candidate.end();
      });
}

inline float ResolveRenderedOutputPreset(
    bool encoded_game_frame,
    bool valid_output_latch,
    std::uint32_t rendered_preset) {
  return encoded_game_frame || valid_output_latch
             ? static_cast<float>(rendered_preset)
             : 0.f;
}

}  // namespace renodx::games::dyinglight2

#endif  // SRC_GAMES_DYINGLIGHT2_OUTPUT_STATE_HPP_

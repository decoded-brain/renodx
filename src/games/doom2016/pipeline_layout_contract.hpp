/*
 * Copyright (C) 2026
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <span>

#include <include/reshade_api_pipeline.hpp>

namespace renodx::games::doom2016::pipeline_layout_contract {

enum class Role : std::uint8_t {
  kOutput,
  kPostProcess,
};

// ReShade intentionally preserves the numeric VkDescriptorType value for
// Vulkan dynamic buffer descriptors, which are not part of descriptor_type.
inline constexpr auto kVulkanUniformBufferDynamic =
    static_cast<reshade::api::descriptor_type>(8u);
static_assert(
    static_cast<std::uint32_t>(kVulkanUniformBufferDynamic) == 8u);

inline bool MatchesRange(
    const reshade::api::descriptor_range& range,
    std::uint32_t binding,
    reshade::api::descriptor_type type,
    reshade::api::shader_stage visibility) noexcept {
  return range.binding == binding
         && range.dx_register_index == 0u
         && range.dx_register_space == 0u
         && range.count == 1u
         && range.array_size == 1u
         && range.type == type
         && range.visibility == visibility;
}

inline bool MatchesDescriptorTable(
    const reshade::api::pipeline_layout_param& param,
    Role role) noexcept {
  if (param.type
          != reshade::api::pipeline_layout_param_type::descriptor_table
      || param.descriptor_table.ranges == nullptr) {
    return false;
  }

  const std::uint32_t expected_count =
      role == Role::kOutput ? 4u : 19u;
  if (param.descriptor_table.count != expected_count) return false;

  for (std::uint32_t index = 0u; index < expected_count; ++index) {
    auto type = reshade::api::descriptor_type::sampler_with_resource_view;
    auto visibility = reshade::api::shader_stage::pixel;
    if (role == Role::kOutput) {
      if (index < 2u) type = kVulkanUniformBufferDynamic;
    } else if (index == 0u) {
      type = kVulkanUniformBufferDynamic;
      visibility = reshade::api::shader_stage::vertex;
    } else if (index == 1u) {
      visibility = reshade::api::shader_stage::vertex;
    } else if (index < 4u) {
      type = kVulkanUniformBufferDynamic;
    }

    if (!MatchesRange(
            param.descriptor_table.ranges[index],
            index,
            type,
            visibility)) {
      return false;
    }
  }
  return true;
}

inline bool MatchesCapturedOriginalLayout(
    std::span<const reshade::api::pipeline_layout_param> params) noexcept {
  return params.size() == 1u
         && (MatchesDescriptorTable(params[0], Role::kOutput)
             || MatchesDescriptorTable(params[0], Role::kPostProcess));
}

inline bool MatchesInjectedLayout(
    std::span<const reshade::api::pipeline_layout_param> params,
    Role role) noexcept {
  if (params.size() != 2u
      || !MatchesDescriptorTable(params[0], role)
      || params[1].type
             != reshade::api::pipeline_layout_param_type::push_constants) {
    return false;
  }

  const auto& injection = params[1].push_constants;
  return injection.binding == 0u
         && injection.dx_register_index == 0u
         && injection.dx_register_space == 0u
         && injection.count == 16u
         && injection.visibility == reshade::api::shader_stage::pixel;
}

}  // namespace renodx::games::doom2016::pipeline_layout_contract

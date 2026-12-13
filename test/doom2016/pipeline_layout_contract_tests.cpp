#include <array>
#include <cstdint>
#include <iostream>
#include <span>

#include "pipeline_layout_contract.hpp"

namespace contract =
    renodx::games::doom2016::pipeline_layout_contract;

using reshade::api::descriptor_range;
using reshade::api::descriptor_type;
using reshade::api::pipeline_layout_param;
using reshade::api::shader_stage;

descriptor_range MakeRange(
    std::uint32_t binding,
    descriptor_type type,
    shader_stage visibility) {
  return {
      .binding = binding,
      .dx_register_index = 0u,
      .dx_register_space = 0u,
      .count = 1u,
      .visibility = visibility,
      .array_size = 1u,
      .type = type,
  };
}

std::array<descriptor_range, 4u> MakeOutputRanges() {
  return {
      MakeRange(0u, contract::kVulkanUniformBufferDynamic, shader_stage::pixel),
      MakeRange(1u, contract::kVulkanUniformBufferDynamic, shader_stage::pixel),
      MakeRange(2u, descriptor_type::sampler_with_resource_view, shader_stage::pixel),
      MakeRange(3u, descriptor_type::sampler_with_resource_view, shader_stage::pixel),
  };
}

std::array<descriptor_range, 19u> MakePostProcessRanges() {
  std::array<descriptor_range, 19u> ranges = {};
  ranges[0] = MakeRange(
      0u,
      contract::kVulkanUniformBufferDynamic,
      shader_stage::vertex);
  ranges[1] = MakeRange(
      1u,
      descriptor_type::sampler_with_resource_view,
      shader_stage::vertex);
  ranges[2] = MakeRange(
      2u,
      contract::kVulkanUniformBufferDynamic,
      shader_stage::pixel);
  ranges[3] = MakeRange(
      3u,
      contract::kVulkanUniformBufferDynamic,
      shader_stage::pixel);
  for (std::uint32_t index = 4u; index < ranges.size(); ++index) {
    ranges[index] = MakeRange(
        index,
        descriptor_type::sampler_with_resource_view,
        shader_stage::pixel);
  }
  return ranges;
}

template <std::size_t Size>
bool MatchesOriginal(
    const std::array<descriptor_range, Size>& ranges,
    std::uint32_t count = static_cast<std::uint32_t>(Size)) {
  const pipeline_layout_param param(count, ranges.data());
  return contract::MatchesCapturedOriginalLayout({&param, 1u});
}

template <std::size_t Size>
bool MatchesInjected(
    const std::array<descriptor_range, Size>& ranges,
    contract::Role role,
    reshade::api::constant_range injection = {
        .binding = 0u,
        .dx_register_index = 0u,
        .dx_register_space = 0u,
        .count = 16u,
        .visibility = shader_stage::pixel,
    }) {
  const std::array params = {
      pipeline_layout_param(
          static_cast<std::uint32_t>(Size),
          ranges.data()),
      pipeline_layout_param(injection),
  };
  return contract::MatchesInjectedLayout(params, role);
}

bool Check(bool condition, const char* message) {
  if (condition) return true;
  std::cerr << "FAIL: " << message << '\n';
  return false;
}

int main() {
  const auto output = MakeOutputRanges();
  const auto post = MakePostProcessRanges();
  if (!Check(MatchesOriginal(output), "captured output layout")) return 1;
  if (!Check(MatchesOriginal(post), "captured post-process layout")) return 1;
  if (!Check(!MatchesOriginal(output, 3u), "output range count")) return 1;
  if (!Check(!MatchesOriginal(post, 18u), "post-process range count")) return 1;

  auto changed_output = output;
  changed_output[0].binding = 1u;
  if (!Check(!MatchesOriginal(changed_output), "binding")) return 1;
  changed_output = output;
  changed_output[0].dx_register_index = 1u;
  if (!Check(!MatchesOriginal(changed_output), "register index")) return 1;
  changed_output = output;
  changed_output[0].dx_register_space = 1u;
  if (!Check(!MatchesOriginal(changed_output), "register space")) return 1;
  changed_output = output;
  changed_output[0].count = 2u;
  if (!Check(!MatchesOriginal(changed_output), "descriptor count")) return 1;
  changed_output = output;
  changed_output[0].array_size = 2u;
  if (!Check(!MatchesOriginal(changed_output), "array size")) return 1;
  changed_output = output;
  changed_output[0].type = descriptor_type::constant_buffer;
  if (!Check(!MatchesOriginal(changed_output), "dynamic UBO type")) return 1;
  changed_output = output;
  changed_output[2].type = descriptor_type::texture_shader_resource_view;
  if (!Check(!MatchesOriginal(changed_output), "combined sampler type")) return 1;
  changed_output = output;
  changed_output[0].visibility = shader_stage::vertex;
  if (!Check(!MatchesOriginal(changed_output), "output stage")) return 1;

  auto changed_post = post;
  changed_post[0].visibility = shader_stage::pixel;
  if (!Check(!MatchesOriginal(changed_post), "post vertex UBO stage")) return 1;
  changed_post = post;
  changed_post[1].type = contract::kVulkanUniformBufferDynamic;
  if (!Check(!MatchesOriginal(changed_post), "post vertex sampler type")) return 1;
  changed_post = post;
  changed_post[2].type = descriptor_type::sampler_with_resource_view;
  if (!Check(!MatchesOriginal(changed_post), "post pixel UBO type")) return 1;
  changed_post = post;
  changed_post[4].visibility = shader_stage::vertex;
  if (!Check(!MatchesOriginal(changed_post), "post pixel sampler stage")) return 1;

  if (!Check(
          MatchesInjected(output, contract::Role::kOutput),
          "injected output layout")) {
    return 1;
  }
  if (!Check(
          MatchesInjected(post, contract::Role::kPostProcess),
          "injected post-process layout")) {
    return 1;
  }
  if (!Check(
          !MatchesInjected(output, contract::Role::kPostProcess),
          "role mismatch")) {
    return 1;
  }

  reshade::api::constant_range injection = {
      .binding = 0u,
      .dx_register_index = 0u,
      .dx_register_space = 0u,
      .count = 16u,
      .visibility = shader_stage::pixel,
  };
  injection.binding = 1u;
  if (!Check(
          !MatchesInjected(output, contract::Role::kOutput, injection),
          "push binding")) {
    return 1;
  }
  injection.binding = 0u;
  injection.dx_register_index = 1u;
  if (!Check(
          !MatchesInjected(output, contract::Role::kOutput, injection),
          "push register")) {
    return 1;
  }
  injection.dx_register_index = 0u;
  injection.count = 15u;
  if (!Check(
          !MatchesInjected(output, contract::Role::kOutput, injection),
          "push count")) {
    return 1;
  }
  injection.count = 16u;
  injection.visibility = shader_stage::all_graphics;
  if (!Check(
          !MatchesInjected(output, contract::Role::kOutput, injection),
          "push visibility")) {
    return 1;
  }

  std::cout << "DOOM 2016 pipeline layout contract: PASS\n";
  return 0;
}

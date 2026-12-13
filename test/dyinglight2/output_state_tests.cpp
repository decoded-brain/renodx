#include <array>
#include <iostream>
#include <limits>

#include "../../src/games/dyinglight2/output_state.hpp"

namespace {

struct Case {
  const char* name;
  float desired;
  float rendered;
  float signaled;
  bool signaled_known;
  bool rendered_color_space_ready;
  bool desired_color_space_supported;
  float expected_next;
  bool expected_unsettled;
};

}  // namespace

int main() {
  constexpr std::array<Case, 11u> cases = {{
      {"steady SDR", 0.f, 0.f, 0.f, true, true, true, 0.f, false},
      {"arm HDR", 1.f, 0.f, 0.f, true, true, true, 1.f, true},
      {"steady HDR", 1.f, 1.f, 1.f, true, true, true, 1.f, false},
      {"HDR signaling failure", 1.f, 1.f, 0.f, true, false, true, 0.f, true},
      {"HDR unsupported", 1.f, 0.f, 0.f, true, true, false, 0.f, true},
      {"arm SDR", 0.f, 1.f, 1.f, true, true, true, 0.f, true},
      {"SDR signaling failure", 0.f, 0.f, 1.f, true, false, true, 1.f, true},
      {"unknown after HDR frame", 0.f, 1.f, 0.f, false, false, true, 1.f, true},
      {"unknown after SDR frame", 1.f, 0.f, 1.f, false, false, true, 0.f, true},
      {"contradictory HDR readback", 1.f, 1.f, 0.f, true, true, true, 0.f, true},
      {"contradictory SDR readback", 0.f, 0.f, 1.f, true, true, true, 1.f, true},
  }};

  bool passed = true;
  for (const auto& test : cases) {
    const auto result = renodx::games::dyinglight2::ResolveOutputState(
        test.desired,
        test.rendered,
        test.signaled,
        test.signaled_known,
        test.rendered_color_space_ready,
        test.desired_color_space_supported);
    if (result.next_shader_preset != test.expected_next
        || result.unsettled != test.expected_unsettled) {
      std::cerr << test.name << ": expected next=" << test.expected_next
                << ", unsettled=" << test.expected_unsettled
                << "; got next=" << result.next_shader_preset
                << ", unsettled=" << result.unsettled << '\n';
      passed = false;
    }
  }
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float infinity = std::numeric_limits<float>::infinity();
  if (!renodx::games::dyinglight2::IsValidFinalInjection(
          1000.f, 203.f, 203.f, 1.f)
      || !renodx::games::dyinglight2::IsValidFinalInjection(
          48.f, 48.f, 48.f, 0.f)
      || !renodx::games::dyinglight2::IsValidFinalInjection(
          4000.f, 500.f, 500.f, 1.f)
      || renodx::games::dyinglight2::IsValidFinalInjection(
          47.f, 203.f, 203.f, 1.f)
      || renodx::games::dyinglight2::IsValidFinalInjection(
          1000.f, 47.f, 203.f, 1.f)
      || renodx::games::dyinglight2::IsValidFinalInjection(
          1000.f, 203.f, 501.f, 1.f)
      || renodx::games::dyinglight2::IsValidFinalInjection(
          1000.f, 203.f, 203.f, 2.f)
      || renodx::games::dyinglight2::IsValidFinalInjection(
          nan, 203.f, 203.f, 1.f)
      || renodx::games::dyinglight2::IsValidFinalInjection(
          1000.f, infinity, 203.f, 1.f)) {
    std::cerr << "final injection validation mismatch\n";
    passed = false;
  }

  using renodx::games::dyinglight2::CanPublishFinalLatch;
  using renodx::games::dyinglight2::IsRetiredCarrierCleanupSuperseded;
  using renodx::games::dyinglight2::OwnsCarrierPair;
  if (!OwnsCarrierPair(7u, 0x100u, 0x100u, 7u, 7u)
      || OwnsCarrierPair(8u, 0x100u, 0x100u, 7u, 8u)
      || OwnsCarrierPair(8u, 0x100u, 0x200u, 8u, 8u)
      || !CanPublishFinalLatch(
          9u, 9u, 0x100u, 0x100u, 0x300u, 0x300u, true)
      || !CanPublishFinalLatch(
          9u, 9u, 0x100u, 0x100u, 0u, 0u, false)
      || CanPublishFinalLatch(
          10u, 9u, 0x100u, 0x100u, 0x300u, 0x300u, true)
      || CanPublishFinalLatch(
          9u, 9u, 0x100u, 0x200u, 0x300u, 0x300u, true)
      || CanPublishFinalLatch(
          9u, 9u, 0x100u, 0x100u, 0x301u, 0x300u, true)
      || CanPublishFinalLatch(
          9u, 9u, 0x100u, 0x100u, 0u, 0x300u, false)
      || !IsRetiredCarrierCleanupSuperseded(
          16u, 18u, 0x400u, 18u, 0x400u, true)
      || IsRetiredCarrierCleanupSuperseded(
          18u, 18u, 0x400u, 18u, 0x400u, true)
      || IsRetiredCarrierCleanupSuperseded(
          16u, 18u, 0x400u, 18u, 0x401u, true)
      || IsRetiredCarrierCleanupSuperseded(
          16u, 18u, 0x400u, 17u, 0x400u, true)
      || IsRetiredCarrierCleanupSuperseded(
          16u, 18u, 0x400u, 18u, 0x400u, false)) {
    std::cerr << "generation ownership mismatch\n";
    passed = false;
  }
  constexpr std::array<std::uint64_t, 4u> back_buffers = {
      0x10u, 0x20u, 0x30u, 0x40u};
  constexpr std::array<std::uint64_t, 4u> rotated_back_buffers = {
      0x30u, 0x40u, 0x10u, 0x20u};
  constexpr std::array<std::uint64_t, 4u> recreated_back_buffers = {
      0x10u, 0x20u, 0x30u, 0x50u};
  constexpr std::array<std::uint64_t, 3u> missing_back_buffer = {
      0x10u, 0x20u, 0x30u};
  if (!renodx::games::dyinglight2::IsSameBackBufferSet(
          back_buffers, rotated_back_buffers)
      || renodx::games::dyinglight2::IsSameBackBufferSet(
          back_buffers, recreated_back_buffers)
      || renodx::games::dyinglight2::IsSameBackBufferSet(
          back_buffers, missing_back_buffer)) {
    std::cerr << "flip-model backbuffer-set ownership mismatch\n";
    passed = false;
  }
  if (renodx::games::dyinglight2::ResolveRenderedOutputPreset(
          true, false, 1u)
          != 1.f
      || renodx::games::dyinglight2::ResolveRenderedOutputPreset(
             false, true, 1u)
             != 1.f
      || renodx::games::dyinglight2::ResolveRenderedOutputPreset(
             false, false, 1u)
             != 0.f) {
    std::cerr << "current-frame encoded evidence was not preserved\n";
    passed = false;
  }
  constexpr std::array<int, 8u> mapper_cycle = {0, 1, 2, 3, 4, 5, 6, 0};
  int installed_mapper = -1;
  int injected_mapper = 6;
  for (int cycle = 0; cycle < 100; ++cycle) {
    for (const int requested_mapper : mapper_cycle) {
      const auto first_present =
          renodx::games::dyinglight2::ResolveMapperSwitch(
              requested_mapper,
              installed_mapper,
              injected_mapper,
              false);
      if (first_present.install_variant) {
        installed_mapper = first_present.target_mapper;
      }
      if (first_present.publish_injection) {
        injected_mapper = first_present.target_mapper;
      }
      if (installed_mapper != requested_mapper
          || injected_mapper != requested_mapper) {
        std::cerr << "mapper transition split PSO and injection at cycle "
                  << cycle << ", mapper " << requested_mapper << '\n';
        passed = false;
      }
      const auto second_present =
          renodx::games::dyinglight2::ResolveMapperSwitch(
              requested_mapper,
              installed_mapper,
              injected_mapper,
              false);
      if (second_present.install_variant
          || second_present.publish_injection) {
        std::cerr << "mapper transition did not converge by second Present\n";
        passed = false;
      }
    }
  }
  if (!passed) return 1;
  std::cout << "Dying Light 2 output-state failure injection: PASS\n";
  return 0;
}

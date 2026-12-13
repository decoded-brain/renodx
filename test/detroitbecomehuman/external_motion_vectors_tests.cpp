/*
 * SPDX-License-Identifier: MIT
 */

#include <cstdint>
#include <iostream>

#include "src/games/detroitbecomehuman-effects/dlss/external_motion_vectors.hpp"

namespace external_motion_vectors =
    renodx::games::detroitbecomehuman::external_motion_vectors;

namespace {

bool Expect(bool condition, const char* message) {
  if (condition) return true;
  std::cerr << message << '\n';
  return false;
}

RenodxMotionVectorFrameV1 MakeFrame(
    std::uint64_t resource = 0x1000u,
    std::uint64_t view = 0x2000u) {
  return {
      .struct_size = sizeof(RenodxMotionVectorFrameV1),
      .abi_version = RENODX_MV_PROVIDER_ABI_VERSION,
      .native_device = 0x3000u,
      .resource = resource,
      .resource_view = view,
      .flags = RENODX_MV_MANDATORY_FLAGS,
      .graphics_api = RENODX_MV_GRAPHICS_API_VULKAN,
      .format = 83u,
      .layout = 5u,
      .width = 3440u,
      .height = 1440u,
      .scale_x = -3440.f,
      .scale_y = -1440.f,
  };
}

RenodxMotionVectorFrameV1 MakeOutput() {
  return {
      .struct_size = sizeof(RenodxMotionVectorFrameV1),
      .abi_version = RENODX_MV_PROVIDER_ABI_VERSION,
  };
}

}  // namespace

int main() {
  bool passed = true;
  external_motion_vectors::Tracker tracker;
  auto frame = MakeFrame();

  passed &= Expect(
      !tracker.CaptureRequested(),
      "capture must be off before a consumer connects");
  passed &= Expect(
      !tracker.Record(0x10u, 1u, frame),
      "inactive tracker accepted a recording");

  passed &= Expect(
      tracker.SetConsumerActive(true),
      "consumer activation did not change state");
  passed &= Expect(
      tracker.CaptureRequested(),
      "native capture was not requested after activation");
  const auto active_generation = tracker.Generation();
  passed &= Expect(
      tracker.Record(0x10u, 7u, frame),
      "valid native motion-vector frame was rejected");
  passed &= Expect(
      tracker.Execute(0x10u, 7u, 0x4000u, 0x3000u),
      "matching command-list execution was rejected");
  passed &= Expect(
      tracker.Present(0x4000u, 0x3000u) == RENODX_MV_RESULT_SUCCESS,
      "matching present did not latch the frame");

  auto output = MakeOutput();
  passed &= Expect(
      tracker.Acquire(0x3000u, 0u, &output) == RENODX_MV_RESULT_SUCCESS,
      "fresh presented frame was not acquired");
  passed &= Expect(
      output.provider_generation == active_generation
          && output.frame_serial != 0u && output.recording_generation == 7u
          && output.submission_serial != 0u && output.present_serial != 0u,
      "published frame identity is incomplete");
  passed &= Expect(
      output.command_buffer == 0x10u && output.resource == 0x1000u
          && output.resource_view == 0x2000u,
      "published Vulkan identities changed");
  passed &= Expect(
      output.scale_x == -3440.f && output.scale_y == -1440.f,
      "published Detroit motion-vector scale changed");
  auto stale_output = MakeOutput();
  passed &= Expect(
      tracker.Acquire(0x3000u, output.frame_serial, &stale_output)
          == RENODX_MV_RESULT_STALE_FRAME,
      "a frame was reused after its serial was consumed");

  auto wrong_abi = MakeOutput();
  wrong_abi.abi_version = 99u;
  passed &= Expect(
      tracker.Acquire(0x3000u, 0u, &wrong_abi)
          == RENODX_MV_RESULT_ABI_MISMATCH,
      "ABI mismatch was accepted");

  passed &= Expect(
      tracker.Record(0x20u, 8u, frame)
          && tracker.Execute(0x20u, 8u, 0x4000u, 0x3000u),
      "queue-mismatch setup failed");
  passed &= Expect(
      tracker.Present(0x5000u, 0x3000u)
          == RENODX_MV_RESULT_CONTRACT_MISMATCH,
      "cross-queue frame was accepted without a proven dependency");

  passed &= Expect(
      tracker.Record(0x30u, 9u, frame)
          && tracker.Record(0x40u, 10u, frame)
          && tracker.Execute(0x30u, 9u, 0x4000u, 0x3000u)
          && tracker.Execute(0x40u, 10u, 0x4000u, 0x3000u),
      "ambiguous-frame setup failed");
  passed &= Expect(
      tracker.Present(0x4000u, 0x3000u)
          == RENODX_MV_RESULT_AMBIGUOUS_FRAME,
      "multiple temporal submissions were guessed into one present");

  passed &= Expect(
      tracker.Record(0x50u, 11u, frame),
      "reset setup recording failed");
  tracker.ResetCommandList(0x50u);
  passed &= Expect(
      !tracker.Execute(0x50u, 11u, 0x4000u, 0x3000u),
      "reset command-list recording survived");

  passed &= Expect(
      tracker.Record(0x55u, 12u, frame)
          && tracker.Execute(0x55u, 0u, 0x4000u, 0x3000u)
          && tracker.Present(0x4000u, 0x3000u)
                 == RENODX_MV_RESULT_SUCCESS,
      "submit-thread execution could not use the generation latched at record time");

  passed &= Expect(
      tracker.Record(0x60u, 13u, frame),
      "resource invalidation setup failed");
  const auto before_resource_invalidation = tracker.Generation();
  tracker.InvalidateResource(frame.resource, frame.resource_view);
  passed &= Expect(
      tracker.Generation() != before_resource_invalidation,
      "resource invalidation did not advance provider generation");
  passed &= Expect(
      !tracker.Execute(0x60u, 13u, 0x4000u, 0x3000u),
      "destroyed resource survived in the recording table");

  passed &= Expect(
      tracker.SetNativeMode(false),
      "leaving Native TAA did not change provider mode");
  passed &= Expect(
      !tracker.CaptureRequested() && !tracker.Record(0x70u, 14u, frame),
      "DLAA mode accepted an external Native-TAA frame");
  passed &= Expect(
      tracker.SetNativeMode(true) && tracker.CaptureRequested(),
      "returning to Native TAA did not re-arm the provider");
  passed &= Expect(
      tracker.SetConsumerActive(false) && !tracker.CaptureRequested(),
      "consumer disconnect did not restore the Native fast path");

  return passed ? 0 : 1;
}

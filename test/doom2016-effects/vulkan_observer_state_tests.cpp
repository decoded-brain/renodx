#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>

#include "temporal/vulkan_observer.hpp"

namespace observer =
    renodx::games::doom2016::effects::temporal::vulkan_observer;

namespace {

int failures = 0;

VKAPI_ATTR VkResult VKAPI_CALL FakeBeginCommandBuffer(
    VkCommandBuffer,
    const VkCommandBufferBeginInfo*) {
  return VK_SUCCESS;
}

void Expect(bool condition, const char* message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++failures;
}

struct FakeDispatchable {
  void* dispatch = nullptr;
};

int destroy_begin_count = 0;
int downstream_destroy_count = 0;

void FakeDestroyBegin(VkDevice device, void*) {
  ++destroy_begin_count;
  auto* state = observer::FindDeviceFast(device);
  Expect(state != nullptr,
         "device state must remain registered during begin-destroy cleanup");
  Expect(state != nullptr
             && state->destroying.load(std::memory_order_acquire),
         "begin-destroy cleanup must observe the terminal state");
  Expect(observer::ClaimDeviceRuntimeShutdown(device),
         "the first cleanup path must claim runtime shutdown");
  Expect(!observer::ClaimDeviceRuntimeShutdown(device),
         "a duplicate cleanup path must be idempotently rejected");
}

VKAPI_ATTR void VKAPI_CALL FakeDestroyDevice(
    VkDevice device,
    const VkAllocationCallbacks*) {
  ++downstream_destroy_count;
  auto* state = observer::FindDeviceFast(device);
  Expect(state != nullptr,
         "device state must remain registered inside downstream destroy");
  Expect(state != nullptr
             && state->destroying.load(std::memory_order_acquire),
         "downstream destroy must observe the terminal state");
  observer::MarkDownstreamDeviceDestroyObserved(device);
  Expect(state != nullptr
             && state->downstream_destroy_observed.load(
                 std::memory_order_acquire),
         "the ReShade destroy callback must mark but not erase state");
  Expect(!observer::ClaimDeviceRuntimeShutdown(device),
         "the downstream callback must not repeat runtime cleanup");
}

void TestDeviceDestroyLifetime() {
  FakeDispatchable dispatchable = {
      .dispatch = reinterpret_cast<void*>(0xD00D0001u),
  };
  const auto device = reinterpret_cast<VkDevice>(&dispatchable);
  auto state = std::make_shared<observer::DeviceState>();
  state->device = device;
  state->next_destroy_device = &FakeDestroyDevice;
  {
    const std::scoped_lock lock(observer::state_mutex);
    observer::devices[observer::DispatchKey(device)] = state;
    observer::device_registry_generation.fetch_add(
        1u, std::memory_order_release);
  }

  destroy_begin_count = 0;
  downstream_destroy_count = 0;
  observer::SetDeviceDestroyBeginCallback(&FakeDestroyBegin, nullptr);
  observer::HookDestroyDevice(device, nullptr);
  Expect(destroy_begin_count == 1,
         "begin-destroy cleanup must execute exactly once");
  Expect(downstream_destroy_count == 1,
         "downstream vkDestroyDevice must execute exactly once");
  Expect(observer::FindDeviceFast(device) == nullptr,
         "device state must be removed only after downstream destroy returns");

  observer::HookDestroyDevice(device, nullptr);
  Expect(destroy_begin_count == 1 && downstream_destroy_count == 1,
         "a repeated terminal destroy must not repeat cleanup or forwarding");
  observer::SetDeviceDestroyBeginCallback(nullptr, nullptr);
}

void TestRecordingGeneration() {
  observer::DeviceState device;
  observer::ThreadCommandState local;
  const auto first = observer::BeginRecording(
      &device,
      0x100u,
      VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
      &local);
  Expect(first == 1u, "first successful Begin must publish generation one");
  Expect(observer::PublishRecording(&device, &local),
         "current recording must publish");
  device.submission_temporal_probes[0x100u] = {
      .observation_serial = 1u,
      .recording_generation = first,
  };
  device.temporal_render_pass_boundaries[0x100u] = {
      .command_buffer = 0x100u,
      .observation_serial = 1u,
      .recording_generation = first,
  };
  auto stale = local;
  const auto second = observer::BeginRecording(&device, 0x100u, 0u, &local);
  Expect(second == 2u, "second Begin must advance the same command buffer");
  Expect(!device.submission_temporal_probes.contains(0x100u),
         "a new recording must discard the prior submission probe");
  Expect(!device.temporal_render_pass_boundaries.contains(0x100u),
         "a new recording must discard the prior render-pass boundary");
  Expect(!observer::PublishRecording(&device, &stale),
         "stale TLS generation must fail closed");
  Expect(observer::PublishRecording(&device, &local),
         "new generation must publish");
  observer::InvalidateRecording(0x100u, &local);
  Expect(!observer::PublishRecording(&device, &local),
         "failed/invalidated Begin must not publish");
}

void TestCommandBindings() {
  observer::DeviceState device;
  observer::ThreadCommandState local;
  const auto pipeline = observer::FromOpaque<VkPipeline>(0x200u);
  observer::RecordGraphicsPipeline(0x100u, pipeline, &local);
  Expect(local.pipeline == VK_NULL_HANDLE,
         "pipeline bind before Begin must be ignored");
  (void)observer::BeginRecording(&device, 0x100u, 0u, &local);
  observer::RecordGraphicsPipeline(0x100u, pipeline, &local);
  Expect(local.pipeline == pipeline,
         "graphics pipeline after Begin must be captured");

  const auto layout = observer::FromOpaque<VkPipelineLayout>(0x300u);
  const std::array sets = {observer::FromOpaque<VkDescriptorSet>(0x400u)};
  const std::array<std::uint32_t, 2u> offsets = {256u, 768u};
  Expect(observer::RecordTemporalDescriptorBind(
             0x100u,
             layout,
             0u,
             static_cast<std::uint32_t>(sets.size()),
             sets.data(),
             static_cast<std::uint32_t>(offsets.size()),
             offsets.data(),
             &local),
         "exact set-zero/two-offset bind must be captured");
  Expect(local.descriptor_bound_after_begin
             && local.dynamic_offsets == offsets,
         "captured descriptor state must retain both offsets");
  Expect(!observer::RecordTemporalDescriptorBind(
             0x100u,
             layout,
             0u,
             0u,
             nullptr,
             0u,
             nullptr,
             &local),
         "malformed set-zero bind must fail");
  Expect(!local.descriptor_bound_after_begin
             && local.descriptor_set == VK_NULL_HANDLE,
         "malformed set-zero bind must clear prior authorization state");
}

void TestCrossThreadCommandStateHandoff() {
  observer::DeviceState device;
  observer::ThreadCommandState recording_thread;
  (void)observer::BeginRecording(
      &device,
      0x100u,
      VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
      &recording_thread);
  const auto pipeline = observer::FromOpaque<VkPipeline>(0x200u);
  Expect(observer::UpdateCommandState(
             &device, 0x100u, [&](observer::ThreadCommandState& state) {
               observer::RecordGraphicsPipeline(0x100u, pipeline, &state);
             }),
         "the recording worker must update the shared command state");

  observer::ThreadCommandState descriptor_thread;
  Expect(observer::LoadCommandState(&device, 0x100u, &descriptor_thread),
         "a different recording thread must recover the published state");
  Expect(descriptor_thread.pipeline == pipeline,
         "cross-thread recovery must retain the current pipeline");

  const auto layout = observer::FromOpaque<VkPipelineLayout>(0x300u);
  const std::array sets = {observer::FromOpaque<VkDescriptorSet>(0x400u)};
  const std::array<std::uint32_t, 2u> offsets = {256u, 768u};
  Expect(observer::UpdateCommandState(
             &device, 0x100u, [&](observer::ThreadCommandState& state) {
               Expect(observer::RecordTemporalDescriptorBind(
                          0x100u,
                          layout,
                          0u,
                          static_cast<std::uint32_t>(sets.size()),
                          sets.data(),
                          static_cast<std::uint32_t>(offsets.size()),
                          offsets.data(),
                          &state),
                      "the recovered recording must accept a descriptor bind");
             }),
         "the descriptor worker must update the shared command state");

  observer::ThreadCommandState draw_thread;
  Expect(observer::LoadCommandState(&device, 0x100u, &draw_thread),
         "the draw thread must recover descriptor state from another thread");
  Expect(draw_thread.descriptor_bound_after_begin
             && draw_thread.dynamic_offsets == offsets,
         "cross-thread recovery must retain the exact temporal descriptors");

  observer::ThreadCommandState next_recording;
  (void)observer::BeginRecording(&device, 0x100u, 0u, &next_recording);
  Expect(observer::LoadCommandState(&device, 0x100u, &draw_thread),
         "a new recording must remain recoverable");
  Expect(!draw_thread.descriptor_bound_after_begin
             && draw_thread.pipeline == VK_NULL_HANDLE,
         "a new recording generation must not inherit stale bindings");
}

void TestDescriptorSnapshots() {
  observer::DeviceState device;
  const auto set = observer::FromOpaque<VkDescriptorSet>(0x500u);
  const auto first_generation = observer::AdvanceDescriptorGeneration(&device);
  for (std::uint32_t binding = 0u; binding < 2u; ++binding) {
    VkDescriptorBufferInfo info = {
        .buffer = observer::FromOpaque<VkBuffer>(0x600u + binding),
        .offset = 64u * binding,
        .range = binding == 0u ? 224u : 112u,
    };
    const auto descriptor = observer::MakeRawDescriptor(
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
        &info,
        nullptr);
    observer::StoreRawDescriptor(
        &device, set, binding, 0u, descriptor, first_generation);
    info.buffer = VK_NULL_HANDLE;
  }
  for (std::uint32_t binding = 2u; binding < 7u; ++binding) {
    VkDescriptorImageInfo info = {
        .sampler = observer::FromOpaque<VkSampler>(0x700u + binding),
        .imageView = observer::FromOpaque<VkImageView>(0x800u + binding),
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    observer::StoreRawDescriptor(
        &device,
        set,
        binding,
        0u,
        observer::MakeRawDescriptor(
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            nullptr,
            &info),
        first_generation);
  }
  observer::RawDescriptorSetSnapshot snapshot;
  Expect(observer::CaptureRawDescriptorSetSnapshot(
             &device,
             observer::ToOpaque(set),
             &snapshot),
         "b0-b6 exact descriptors must form a complete snapshot");
  Expect(snapshot.bindings[0u].buffer.buffer
             == observer::FromOpaque<VkBuffer>(0x600u),
         "descriptor payload must be deep-copied");
  Expect(snapshot.update_generation == first_generation
             && snapshot.bindings[0u].update_generation
                    == first_generation,
         "snapshot and descriptors must share one batch generation");

  const auto second_generation = observer::AdvanceDescriptorGeneration(&device);
  observer::StoreRawDescriptor(
      &device,
      set,
      3u,
      0u,
      observer::MakeRawDescriptor(
          VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
          nullptr,
          nullptr),
      second_generation);
  Expect(!observer::CaptureRawDescriptorSetSnapshot(
             &device,
             observer::ToOpaque(set),
             &snapshot),
         "wrong or invalid target descriptor must fail closed");
}

void TestMappedRange() {
  std::array<std::uint8_t, 128u> source = {};
  for (std::size_t index = 0u; index < source.size(); ++index) {
    source[index] = static_cast<std::uint8_t>(index);
  }
  const observer::BufferMemoryBinding binding = {
      .memory = observer::FromOpaque<VkDeviceMemory>(0x900u),
      .offset = 100u,
  };
  observer::MappedMemory mapped = {
      .pointer = source.data(),
      .offset = 80u,
      .size = source.size(),
  };
  std::array<std::uint8_t, 16u> output = {};
  Expect(observer::CopyMappedRange(
             binding,
             mapped,
             20u,
             output.size(),
             output.data()),
         "mapped range inside bounds must copy");
  Expect(output.front() == source[40u]
             && output.back() == source[55u],
         "mapped range must use binding plus effective offset");
  mapped.size = 55u;
  Expect(!observer::CopyMappedRange(
             binding,
             mapped,
             20u,
             output.size(),
             output.data()),
         "one-byte mapped-range overflow must fail");
  const observer::BufferMemoryBinding overflow_binding = {
      .memory = binding.memory,
      .offset = 1u,
  };
  Expect(!observer::CopyMappedRange(
             overflow_binding,
             mapped,
             std::numeric_limits<std::uint64_t>::max(),
             output.size(),
             output.data()),
         "offset addition overflow must fail");
  mapped.pointer = nullptr;
  Expect(!observer::CopyMappedRange(
             binding,
             mapped,
             0u,
             output.size(),
             output.data()),
         "unmapped memory must fail closed");
}

void TestTrackedDownstreamGate() {
  observer::DeviceState device;
  Expect(!observer::HasTrackedDeviceDownstream(
             &device, "vkBeginCommandBuffer"),
         "wrapper must stay hidden without a guaranteed downstream call");
  device.next_begin_command_buffer = &FakeBeginCommandBuffer;
  Expect(observer::HasTrackedDeviceDownstream(
             &device, "vkBeginCommandBuffer"),
         "wrapper may be exposed after its downstream function is captured");
  Expect(!observer::HasTrackedDeviceDownstream(&device, "vkCmdDrawIndexed"),
         "untracked functions must remain downstream-owned");
}

}  // namespace

int main() {
  TestDeviceDestroyLifetime();
  TestRecordingGeneration();
  TestCommandBindings();
  TestCrossThreadCommandStateHandoff();
  TestDescriptorSnapshots();
  TestMappedRange();
  TestTrackedDownstreamGate();
  if (failures != 0) return 1;
  std::cout << "DOOM 2016 Effects Vulkan observer state: PASS\n";
  return 0;
}

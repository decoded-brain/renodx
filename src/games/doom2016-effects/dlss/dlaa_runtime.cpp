/*
 * SPDX-License-Identifier: MIT
 */

#include "dlaa_runtime.hpp"

#include <atomic>
#include <chrono>
#include <cstring>
#include <format>
#include <memory>
#include <mutex>
#include <type_traits>

#include <include/reshade.hpp>

#include "adapter_runtime.hpp"
#include "graphics_commit_shaders.hpp"
#include "ngx_runtime.hpp"
#include "../temporal/temporal_contract.hpp"

namespace renodx::games::doom2016::effects::dlss::dlaa_runtime {
namespace {

inline constexpr std::uint32_t kCompleteSnapshotVerification =
    DOOM2016_EFFECTS_VERIFY_SHADER_PAIR
    | DOOM2016_EFFECTS_VERIFY_RECORDING
    | DOOM2016_EFFECTS_VERIFY_PIPELINE
    | DOOM2016_EFFECTS_VERIFY_DESCRIPTOR_SET
    | DOOM2016_EFFECTS_CAPTURE_HIGH_UBO
    | DOOM2016_EFFECTS_CAPTURE_LOW_UBO
    | DOOM2016_EFFECTS_CAPTURE_IMAGES
    | DOOM2016_EFFECTS_CAPTURE_OUTPUT_METADATA;

struct RuntimeState {
  VkDevice device = VK_NULL_HANDLE;
  AdapterRuntime adapter;
  std::uint64_t last_committed_mode_generation = 0u;
  std::uint64_t last_committed_native_output = 0u;
  std::chrono::steady_clock::time_point last_frame_time = {};
  bool continuity_valid = false;
  bool adapter_initialized = false;
  bool adapter_initialization_attempted = false;
};

std::mutex runtime_mutex;
std::unique_ptr<RuntimeState> runtime;
std::atomic<FrameStatus> last_status = FrameStatus::kNative;
std::atomic<std::uint32_t> trace_count = 0u;
std::atomic_bool continuity_invalidated = true;

template <typename Handle>
Handle FromOpaque(std::uint64_t handle) noexcept {
  if constexpr (std::is_pointer_v<Handle>) {
    return reinterpret_cast<Handle>(static_cast<std::uintptr_t>(handle));
  } else {
    return static_cast<Handle>(handle);
  }
}

void PublishStatus(FrameStatus status) noexcept {
  last_status.store(status, std::memory_order_release);
}

VkImageUsageFlags ToVulkanUsage(std::uint32_t reshade_usage) noexcept {
  VkImageUsageFlags usage = 0u;
  if ((reshade_usage & 0xC0u) != 0u) usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
  if ((reshade_usage & 0x4u) != 0u) {
    usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  }
  if ((reshade_usage & 0x8u) != 0u) usage |= VK_IMAGE_USAGE_STORAGE_BIT;
  if ((reshade_usage & 0x30u) != 0u) {
    usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
  }
  if ((reshade_usage & 0x400u) != 0u) usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if ((reshade_usage & 0x800u) != 0u) usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  return usage;
}

AdapterImage MakeInputImage(
    const Doom2016EffectsTemporalImageDescriptor& image,
    VkImageAspectFlags aspect) noexcept {
  return {
      .image = FromOpaque<VkImage>(image.resource),
      .view = FromOpaque<VkImageView>(image.image_view),
      .format = static_cast<VkFormat>(image.format),
      .usage = ToVulkanUsage(image.usage),
      .layout = static_cast<VkImageLayout>(image.image_layout),
      .subresource = {
          .aspectMask = aspect,
          .baseMipLevel = 0u,
          .levelCount = 1u,
          .baseArrayLayer = 0u,
          .layerCount = 1u,
      },
      .width = image.width,
      .height = image.height,
  };
}

AdapterImage MakeNativeOutput(
    const Doom2016EffectsTemporalOutput& output) noexcept {
  return {
      .image = FromOpaque<VkImage>(output.resource),
      .view = FromOpaque<VkImageView>(output.image_view),
      .format = static_cast<VkFormat>(output.format),
      .usage = ToVulkanUsage(output.usage),
      // The captured first consumer samples RT0. The native temporal render
      // pass has already executed its final layout transition at this callback.
      .layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
      .subresource = {
          .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
          .baseMipLevel = 0u,
          .levelCount = 1u,
          .baseArrayLayer = 0u,
          .layerCount = 1u,
      },
      .width = output.width,
      .height = output.height,
  };
}

AdapterImage MakeAdapterImage(
    const renodx::utils::dlss::vulkan::ImageResource& image) noexcept {
  return {
      .image = image.state.image,
      .view = image.state.image_view,
      .format = image.state.format,
      .usage = image.state.usage,
      .layout = image.state.layout,
      .subresource = image.state.range,
      .width = image.width,
      .height = image.height,
  };
}

AdapterUniformBuffer MakeUniformBuffer(
    const Doom2016EffectsTemporalBufferDescriptor& buffer) noexcept {
  return {
      .buffer = FromOpaque<VkBuffer>(buffer.buffer),
      .captured_descriptor_type =
          static_cast<VkDescriptorType>(buffer.descriptor_type),
      .resource_size = buffer.resource_size,
      .descriptor_offset = buffer.descriptor_offset,
      .descriptor_range = buffer.descriptor_range,
      .dynamic_offset = buffer.dynamic_offset,
      .effective_offset = buffer.effective_offset,
  };
}

bool EnsureAdapter(
    RuntimeState* state,
    const temporal::RuntimeDeviceInfo& device,
    AdapterResult* result) {
  if (state == nullptr || result == nullptr) return false;
  if (state->adapter_initialized) {
    *result = {AdapterStatus::kSuccess, AdapterDetail::kNone, VK_SUCCESS};
    return true;
  }
  if (state->adapter_initialization_attempted) return false;
  state->adapter_initialization_attempted = true;
  *result = state->adapter.Initialize({
      .instance = device.instance,
      .physical_device = device.physical_device,
      .device = device.device,
      .get_instance_proc_addr = device.get_instance_proc_addr,
      .get_device_proc_addr = device.get_device_proc_addr,
      .vertex_spirv = graphics_commit_shaders::GetVertexSpirv(),
      .fragment_spirv = graphics_commit_shaders::GetFragmentSpirv(),
      .prepare_fragment_spirv =
          graphics_commit_shaders::GetPrepareFragmentSpirv(),
      .maximum_command_buffers = 8u,
  });
  state->adapter_initialized = result->Succeeded();
  return state->adapter_initialized;
}

void TraceFrame(
    const RenderPassBoundary& boundary,
    const temporal::TemporalFilterCenter& jitter,
    const AdapterResult& prepare,
    const ngx_runtime::EvaluationResult& evaluate,
    const AdapterResult& commit,
    FrameStatus status) {
  const auto index = trace_count.fetch_add(1u, std::memory_order_acq_rel);
  if (index >= 16u) return;
  reshade::log::message(
      status == FrameStatus::kDlaaActive ? reshade::log::level::info
                                        : reshade::log::level::warning,
      std::format(
          "DOOM 2016 Effects DLAA frame sample={} observation={} recording={} command_buffer=0x{:016X} jitter=[{:.6f},{:.6f}] prepare=[{},{}] ngx=[stage={},result={},vk={},generation={},valid={}] commit=[{},{}] terminal={}",
          index,
          boundary.observation_serial,
          boundary.recording_generation,
          boundary.command_buffer,
          jitter.x,
          jitter.y,
          static_cast<std::uint32_t>(prepare.status),
          static_cast<std::uint32_t>(prepare.detail),
          evaluate.operation_stage,
          evaluate.ngx_result,
          evaluate.vk_result,
          evaluate.feature_generation,
          evaluate.output_valid,
          static_cast<std::uint32_t>(commit.status),
          static_cast<std::uint32_t>(commit.detail),
          static_cast<std::uint32_t>(status))
          .c_str());
}

}  // namespace

FrameResult ProcessFrame(
    const temporal::RuntimeDeviceInfo& device,
    const RenderPassBoundary& boundary,
    const Doom2016EffectsTemporalFrameSnapshot& snapshot,
    TemporalModeState* mode_state) {
  FrameResult frame_result = {};
  if (mode_state == nullptr || mode_state->GetMode() != Mode::kDlaa) {
    continuity_invalidated.store(true, std::memory_order_release);
    PublishStatus(FrameStatus::kNative);
    return frame_result;
  }
  const auto mode_generation = mode_state->GetGeneration();
  if (device.device == VK_NULL_HANDLE || boundary.later_subpass
      || boundary.command_buffer != snapshot.observation.command_buffer
      || boundary.observation_serial
             != snapshot.observation.observation_serial
      || boundary.recording_generation
             != snapshot.observation.recording_generation
      || (snapshot.verification_flags & kCompleteSnapshotVerification)
             != kCompleteSnapshotVerification
      || snapshot.detail_code != DOOM2016_EFFECTS_DETAIL_NONE
      || snapshot.outputs[0u].width == 0u
      || snapshot.outputs[0u].height == 0u
      || snapshot.images[2u].width != snapshot.outputs[0u].width
      || snapshot.images[2u].height != snapshot.outputs[0u].height) {
    continuity_invalidated.store(true, std::memory_order_release);
    frame_result.status = FrameStatus::kContractIncomplete;
    PublishStatus(frame_result.status);
    return frame_result;
  }

  temporal::HighFrequencyConstants high_frequency = {};
  std::memcpy(
      &high_frequency,
      snapshot.high_frequency_ubo,
      sizeof(high_frequency));
  const auto jitter = temporal::DecodeNgxJitterOffset(high_frequency);
  if (!jitter.valid) {
    continuity_invalidated.store(true, std::memory_order_release);
    frame_result.status = FrameStatus::kJitterUnavailable;
    PublishStatus(frame_result.status);
    return frame_result;
  }

  const auto width = snapshot.outputs[0u].width;
  const auto height = snapshot.outputs[0u].height;
  const auto preset = mode_state->GetPreset();

  const std::scoped_lock lock(runtime_mutex);
  if (runtime == nullptr) {
    runtime = std::make_unique<RuntimeState>();
    runtime->device = device.device;
  }
  if (runtime->device != device.device) {
    continuity_invalidated.store(true, std::memory_order_release);
    frame_result.status = FrameStatus::kAdapterUnavailable;
    PublishStatus(frame_result.status);
    return frame_result;
  }
  if (!ngx_runtime::EnsureConfigured(device, width, height, preset)) {
    continuity_invalidated.store(true, std::memory_order_release);
    frame_result.status = FrameStatus::kNgxFallback;
    PublishStatus(frame_result.status);
    return frame_result;
  }
  AdapterResult adapter_initialize = {};
  if (!EnsureAdapter(runtime.get(), device, &adapter_initialize)) {
    continuity_invalidated.store(true, std::memory_order_release);
    frame_result.status = FrameStatus::kAdapterUnavailable;
    frame_result.adapter_detail =
        static_cast<std::uint32_t>(adapter_initialize.detail);
    frame_result.vk_result = adapter_initialize.vk_result;
    PublishStatus(frame_result.status);
    return frame_result;
  }

  AdapterPreparedFrame prepared = {};
  const auto prepare = runtime->adapter.Prepare(
      {
          .command_buffer = FromOpaque<VkCommandBuffer>(
              boundary.command_buffer),
          .recording_generation = boundary.recording_generation,
          .mode_generation = mode_generation,
          .authorization_generation = mode_generation,
          .high_frequency_constants = MakeUniformBuffer(snapshot.ubos[0u]),
          .low_frequency_constants = MakeUniformBuffer(snapshot.ubos[1u]),
          .depth = MakeInputImage(
              snapshot.images[0u], VK_IMAGE_ASPECT_DEPTH_BIT),
          .object_motion = MakeInputImage(
              snapshot.images[1u], VK_IMAGE_ASPECT_COLOR_BIT),
          .current_color = MakeInputImage(
              snapshot.images[2u], VK_IMAGE_ASPECT_COLOR_BIT),
          .native_temporal_color = MakeNativeOutput(snapshot.outputs[0u]),
          .width = width,
          .height = height,
          .post_render_pass_boundary = true,
          .native_temporal_final_subpass = true,
          .downstream_rebinds_graphics_state = true,
      },
      &prepared);
  if (!prepare.Succeeded()) {
    continuity_invalidated.store(true, std::memory_order_release);
    frame_result.status = FrameStatus::kPrepareFallback;
    frame_result.adapter_detail = static_cast<std::uint32_t>(prepare.detail);
    frame_result.vk_result = prepare.vk_result;
    PublishStatus(frame_result.status);
    return frame_result;
  }

  const auto motion_vector_scale = temporal::GetNgxMotionVectorScale(
      width, height);
  const auto now = std::chrono::steady_clock::now();
  constexpr auto kContinuityGap = std::chrono::milliseconds(100);
  const bool recording_gap =
      runtime->last_frame_time != std::chrono::steady_clock::time_point{}
      && now - runtime->last_frame_time > kContinuityGap;
  runtime->last_frame_time = now;
  const bool reset =
      continuity_invalidated.load(std::memory_order_acquire)
      || recording_gap
      || runtime->last_committed_mode_generation != mode_generation
      || temporal::RequiresNgxHistoryReset(
          runtime->continuity_valid,
          runtime->last_committed_native_output,
          snapshot.images[4u].resource);
  const auto evaluate = ngx_runtime::Evaluate({
      .recording_key = boundary.command_buffer,
      .command_buffer = prepared.command_buffer,
      .color = &prepared.color,
      .depth = &prepared.depth,
      .motion_vectors = &prepared.motion_vectors,
      .output = &prepared.output,
      .jitter_x = jitter.x,
      .jitter_y = jitter.y,
      .motion_vector_scale_x = motion_vector_scale.x,
      .motion_vector_scale_y = motion_vector_scale.y,
      .pre_exposure = 1.f,
      .render_width = width,
      .render_height = height,
      .one_time_submit =
          (snapshot.observation.begin_flags
           & VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT)
          != 0u,
      .reset = reset,
  });

  auto make_commit = [&](bool succeeded) {
    return AdapterCommitInfo{
        .command_buffer = prepared.command_buffer,
        .recording_generation = boundary.recording_generation,
        .prepared_token = prepared.token,
        .mode_generation = mode_generation,
        .authorization_generation = mode_generation,
        .ngx_output = MakeAdapterImage(prepared.output),
        .prepared_color = MakeAdapterImage(prepared.color),
        .native_color_rt0 = MakeNativeOutput(snapshot.outputs[0u]),
        .sharpening = mode_state->GetSharpening(),
        .ngx_succeeded = succeeded,
        .output_valid = succeeded,
        .post_render_pass_boundary = true,
        .native_temporal_final_subpass = true,
        .downstream_rebinds_graphics_state = true,
    };
  };

  if (evaluate.feature_creation_frame) {
    continuity_invalidated.store(true, std::memory_order_release);
    const auto abort = runtime->adapter.CommitAfterNgx(make_commit(false));
    (void)abort;
    frame_result.status = FrameStatus::kFeatureCreationFrame;
    frame_result.feature_generation = evaluate.feature_generation;
    PublishStatus(frame_result.status);
    TraceFrame(boundary, jitter, prepare, evaluate, abort, frame_result.status);
    return frame_result;
  }
  if (!evaluate.Succeeded()) {
    continuity_invalidated.store(true, std::memory_order_release);
    const auto abort = runtime->adapter.CommitAfterNgx(make_commit(false));
    frame_result.status = FrameStatus::kNgxFallback;
    frame_result.ngx_stage = evaluate.operation_stage;
    frame_result.ngx_result = evaluate.ngx_result;
    frame_result.vk_result = evaluate.vk_result;
    frame_result.feature_generation = evaluate.feature_generation;
    PublishStatus(frame_result.status);
    TraceFrame(boundary, jitter, prepare, evaluate, abort, frame_result.status);
    return frame_result;
  }
  if (mode_state->GetMode() != Mode::kDlaa
      || mode_state->GetGeneration() != mode_generation
      || !mode_state->Authorize(
          boundary.command_buffer,
          boundary.recording_generation,
          mode_generation,
          true)) {
    continuity_invalidated.store(true, std::memory_order_release);
    const auto abort = runtime->adapter.CommitAfterNgx(make_commit(false));
    frame_result.status = FrameStatus::kStaleMode;
    PublishStatus(frame_result.status);
    TraceFrame(boundary, jitter, prepare, evaluate, abort, frame_result.status);
    return frame_result;
  }

  const auto commit = runtime->adapter.CommitAfterNgx(make_commit(true));
  if (!commit.Succeeded()) {
    continuity_invalidated.store(true, std::memory_order_release);
    mode_state->RevokeAll();
    frame_result.status = FrameStatus::kCommitFallback;
    frame_result.adapter_detail = static_cast<std::uint32_t>(commit.detail);
    frame_result.vk_result = commit.vk_result;
    PublishStatus(frame_result.status);
    TraceFrame(boundary, jitter, prepare, evaluate, commit, frame_result.status);
    return frame_result;
  }

  runtime->last_committed_mode_generation = mode_generation;
  runtime->last_committed_native_output = snapshot.outputs[0u].resource;
  runtime->continuity_valid = true;
  continuity_invalidated.store(false, std::memory_order_release);
  frame_result.status = FrameStatus::kDlaaActive;
  frame_result.ngx_stage = evaluate.operation_stage;
  frame_result.ngx_result = evaluate.ngx_result;
  frame_result.vk_result = evaluate.vk_result;
  frame_result.feature_generation = evaluate.feature_generation;
  frame_result.output_committed = true;
  PublishStatus(frame_result.status);
  TraceFrame(boundary, jitter, prepare, evaluate, commit, frame_result.status);
  return frame_result;
}

void Shutdown(VkDevice device) noexcept {
  const std::scoped_lock lock(runtime_mutex);
  if (runtime == nullptr || runtime->device != device) return;
  runtime->adapter.Shutdown();
  runtime.reset();
  continuity_invalidated.store(true, std::memory_order_release);
  PublishStatus(FrameStatus::kNative);
}

FrameStatus GetLastStatus() noexcept {
  return last_status.load(std::memory_order_acquire);
}

const char* GetLastStatusText() noexcept {
  switch (GetLastStatus()) {
    case FrameStatus::kNative:
      return "Native";
    case FrameStatus::kContractIncomplete:
      return "Temporal Contract Unverified";
    case FrameStatus::kJitterUnavailable:
      return "Waiting for Temporal Pass";
    case FrameStatus::kAdapterUnavailable:
      return "Descriptor Contract Incomplete";
    case FrameStatus::kPrepareFallback:
    case FrameStatus::kNgxFallback:
    case FrameStatus::kCommitFallback:
      return "NGX Fallback";
    case FrameStatus::kFeatureCreationFrame:
      return "NGX Feature Created";
    case FrameStatus::kStaleMode:
      return "Native";
    case FrameStatus::kDlaaActive:
      return "DLAA Active";
  }
  return "NGX Fallback";
}

}  // namespace renodx::games::doom2016::effects::dlss::dlaa_runtime

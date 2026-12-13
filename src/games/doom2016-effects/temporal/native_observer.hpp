#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>

#include "../../../utils/command_action.hpp"
#include "../../../utils/shader.hpp"
#include "../dlss/dlaa_runtime.hpp"
#include "../dlss/ngx_runtime.hpp"
#include "../dlss/temporal_mode_state.hpp"
#include "../supported_build.hpp"
#include "temporal_abi.h"
#include "vulkan_observer.hpp"

namespace renodx::games::doom2016::effects::temporal::native_observer {

namespace command_action = renodx::utils::command_action;
namespace shader = renodx::utils::shader;
namespace ngx_runtime =
    renodx::games::doom2016::effects::dlss::ngx_runtime;
namespace dlss = renodx::games::doom2016::effects::dlss;
namespace dlaa_runtime =
    renodx::games::doom2016::effects::dlss::dlaa_runtime;

inline std::atomic<std::uint64_t> observation_serial = 0u;
inline std::atomic_bool temporal_observed = false;
inline std::mutex observation_mutex;
inline Doom2016EffectsTemporalObservation latest_observation = {};
inline Doom2016EffectsTemporalObservationCallback observation_callback = nullptr;
inline void* observation_callback_data = nullptr;
inline Doom2016EffectsTemporalFrameSnapshot latest_frame_snapshot = {};
inline Doom2016EffectsTemporalFrameCallback frame_callback = nullptr;
inline void* frame_callback_data = nullptr;

struct RawTemporalContract {
  vulkan_observer::CommandRecordingMetadata recording = {};
  vulkan_observer::RawDescriptorSetSnapshot descriptors = {};
  std::array<std::uint8_t, supported_build::kHighFrequencyUboSize>
      high_frequency_ubo = {};
  std::array<std::uint8_t, supported_build::kLowFrequencyUboSize>
      low_frequency_ubo = {};
  bool high_frequency_ubo_valid = false;
  bool low_frequency_ubo_valid = false;
};

struct PendingTemporalFrame {
  Doom2016EffectsTemporalFrameSnapshot snapshot = {};
  RawTemporalContract raw_contract = {};
};

inline constexpr std::size_t kPendingTemporalFrameCapacity = 8u;
inline std::unordered_map<std::uint64_t, PendingTemporalFrame>
    pending_temporal_frames;

inline RawTemporalContract latest_raw_contract = {};
inline std::atomic<std::uint32_t> diagnostic_payload_count = 0u;
inline std::atomic<std::uint32_t> submitted_payload_count = 0u;
inline std::atomic_bool ngx_configuration_attempted = false;
inline std::atomic<std::uint32_t> render_pass_end_count = 0u;
inline dlss::TemporalModeState temporal_mode_state;
inline std::mutex normalized_descriptor_mutex;
inline std::unordered_map<
    std::uint64_t,
    vulkan_observer::RawDescriptorSetSnapshot>
    normalized_descriptor_snapshots;
inline std::uint64_t normalized_descriptor_generation = 0u;
inline std::atomic<std::uint32_t> normalized_descriptor_trace_count = 0u;

inline void SetMode(float value) {
  (void)temporal_mode_state.Configure(dlss::ParsePersistedMode(value));
}

[[nodiscard]] inline dlss::Mode GetMode() {
  return temporal_mode_state.GetMode();
}

[[nodiscard]] inline std::uint64_t GetModeGeneration() {
  return temporal_mode_state.GetGeneration();
}

inline void SetPreset(float value) {
  (void)temporal_mode_state.ConfigurePreset(
      dlss::ParsePersistedPreset(value));
}

[[nodiscard]] inline dlss::Preset GetPreset() {
  return temporal_mode_state.GetPreset();
}

inline void SetSharpening(float value) {
  temporal_mode_state.SetSharpening(value);
}

inline void OnNormalizedPushDescriptors(
    reshade::api::command_list* command_list,
    reshade::api::shader_stage stages,
    reshade::api::pipeline_layout,
    std::uint32_t,
    const reshade::api::descriptor_table_update& update) {
  if (command_list == nullptr || command_list->get_device() == nullptr
      || command_list->get_device()->get_api()
             != reshade::api::device_api::vulkan
      || (static_cast<std::uint32_t>(stages)
          & static_cast<std::uint32_t>(reshade::api::shader_stage::pixel))
             == 0u
      || update.count == 0u || update.descriptors == nullptr
      || update.array_offset != 0u) {
    return;
  }
  const auto command_buffer = command_list->get_native();
  const std::scoped_lock lock(normalized_descriptor_mutex);
  auto& snapshot = normalized_descriptor_snapshots[command_buffer];
  ++normalized_descriptor_generation;
  if (normalized_descriptor_generation == 0u) {
    ++normalized_descriptor_generation;
  }
  for (std::uint32_t index = 0u; index < update.count; ++index) {
    const auto binding = update.binding + index;
    if (binding >= snapshot.bindings.size()) continue;
    auto& descriptor = snapshot.bindings[binding];
    descriptor = {};
    if (update.type == reshade::api::descriptor_type::constant_buffer) {
      const auto& range = static_cast<const reshade::api::buffer_range*>(
          update.descriptors)[index];
      descriptor.type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
      descriptor.buffer = {
          .buffer = vulkan_observer::FromOpaque<VkBuffer>(
              range.buffer.handle),
          .offset = range.offset,
          .range = range.size,
      };
      descriptor.valid = range.buffer.handle != 0u;
    } else if (
        update.type
        == reshade::api::descriptor_type::sampler_with_resource_view) {
      const auto& combined =
          static_cast<const reshade::api::sampler_with_resource_view*>(
              update.descriptors)[index];
      descriptor.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      descriptor.image = {
          .sampler = vulkan_observer::FromOpaque<VkSampler>(
              combined.sampler.handle),
          .imageView = vulkan_observer::FromOpaque<VkImageView>(
              combined.view.handle),
          .imageLayout = binding == supported_build::kDepthBinding
                             ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                             : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
      };
      descriptor.valid = combined.view.handle != 0u;
    } else if (
        update.type
        == reshade::api::descriptor_type::texture_shader_resource_view) {
      const auto view = static_cast<const reshade::api::resource_view*>(
          update.descriptors)[index];
      descriptor.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      descriptor.image = {
          .sampler = VK_NULL_HANDLE,
          .imageView = vulkan_observer::FromOpaque<VkImageView>(view.handle),
          .imageLayout = binding == supported_build::kDepthBinding
                             ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                             : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
      };
      descriptor.valid = view.handle != 0u;
    } else {
      continue;
    }
    descriptor.update_generation = normalized_descriptor_generation;
  }
  snapshot.update_generation = normalized_descriptor_generation;
  snapshot.complete = true;
  for (std::uint32_t binding = 0u;
       binding < snapshot.bindings.size();
       ++binding) {
    const auto& descriptor = snapshot.bindings[binding];
    snapshot.complete &= descriptor.valid;
    if (binding < 2u) {
      snapshot.complete &= descriptor.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    } else {
      snapshot.complete &= descriptor.type
                           == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
  }
  if (snapshot.complete) {
    const auto index = normalized_descriptor_trace_count.fetch_add(
        1u, std::memory_order_acq_rel);
    if (index < 8u) {
      reshade::log::message(
          reshade::log::level::info,
          std::format(
              "DOOM 2016 Effects normalized descriptor snapshot sample={} command_buffer=0x{:016X} generation={} binding={} count={} type={}",
              index,
              command_buffer,
              normalized_descriptor_generation,
              update.binding,
              update.count,
              static_cast<std::uint32_t>(update.type))
              .c_str());
    }
  }
}

inline void OnResetNormalizedDescriptors(
    reshade::api::command_list* command_list) {
  if (command_list == nullptr) return;
  const std::scoped_lock lock(normalized_descriptor_mutex);
  normalized_descriptor_snapshots.erase(command_list->get_native());
}

[[nodiscard]] inline bool GetNormalizedDescriptorSnapshot(
    std::uint64_t command_buffer,
    vulkan_observer::RawDescriptorSetSnapshot* snapshot) {
  if (command_buffer == 0u || snapshot == nullptr) return false;
  const std::scoped_lock lock(normalized_descriptor_mutex);
  const auto found = normalized_descriptor_snapshots.find(command_buffer);
  if (found == normalized_descriptor_snapshots.end()
      || !found->second.complete) {
    return false;
  }
  *snapshot = found->second;
  return true;
}

[[nodiscard]] inline bool TakePendingTemporalFrame(
    const vulkan_observer::TemporalRenderPassBoundary& boundary,
    PendingTemporalFrame* frame) {
  if (frame == nullptr || boundary.command_buffer == 0u
      || boundary.observation_serial == 0u
      || boundary.recording_generation == 0u) {
    return false;
  }
  const std::scoped_lock lock(observation_mutex);
  const auto found = pending_temporal_frames.find(boundary.command_buffer);
  if (found == pending_temporal_frames.end()
      || found->second.snapshot.observation.observation_serial
             != boundary.observation_serial
      || found->second.snapshot.observation.recording_generation
             != boundary.recording_generation) {
    return false;
  }
  *frame = std::move(found->second);
  pending_temporal_frames.erase(found);
  return true;
}

[[nodiscard]] inline std::uint64_t HashBytes(
    const std::uint8_t* bytes,
    std::size_t size) {
  std::uint64_t hash = UINT64_C(14695981039346656037);
  for (std::size_t index = 0u; index < size; ++index) {
    hash ^= bytes[index];
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

template <std::size_t Size>
[[nodiscard]] inline std::string FormatFloatPayload(
    const std::array<std::uint8_t, Size>& bytes) {
  static_assert(Size % sizeof(float) == 0u);
  std::string result = "[";
  for (std::size_t index = 0u; index < Size / sizeof(float); ++index) {
    float value = 0.f;
    std::memcpy(
        &value,
        bytes.data() + index * sizeof(float),
        sizeof(value));
    if (index != 0u) result += ',';
    result += std::format("{:.9g}", value);
  }
  result += ']';
  return result;
}

[[nodiscard]] inline bool AddWithoutOverflow(
    std::uint64_t left,
    std::uint64_t right,
    std::uint64_t* result) {
  if (result == nullptr
      || right > std::numeric_limits<std::uint64_t>::max() - left) {
    return false;
  }
  *result = left + right;
  return true;
}

inline void OnSubmittedTemporalPayload(
    const vulkan_observer::SubmittedTemporalPayload& payload,
    void*) {
  const auto sample = submitted_payload_count.fetch_add(
      1u, std::memory_order_acq_rel);
  if (sample >= 16u) return;
  reshade::log::message(
      reshade::log::level::info,
      std::format(
          "DOOM 2016 Effects submitted temporal payload sample={} observation={} recording={} command_buffer=0x{:016X} offsets=[{},{}] hf={} lf={}",
          sample,
          payload.observation_serial,
          payload.recording_generation,
          payload.command_buffer,
          payload.dynamic_offsets[0u],
          payload.dynamic_offsets[1u],
          FormatFloatPayload(payload.high_frequency),
          FormatFloatPayload(payload.low_frequency))
          .c_str());
}

inline void OnExecuteCommandList(
    reshade::api::command_queue*,
    reshade::api::command_list* command_list) {
  if (command_list == nullptr) return;
  vulkan_observer::SubmittedTemporalPayload payload = {};
  if (vulkan_observer::CaptureSubmittedTemporalPayload(
          vulkan_observer::FromOpaque<VkCommandBuffer>(
              command_list->get_native()),
          &payload)) {
    OnSubmittedTemporalPayload(payload, nullptr);
  }
}

inline void OnTemporalRenderPassEnded(
    const vulkan_observer::TemporalRenderPassBoundary& boundary,
    void*) {
  PendingTemporalFrame pending = {};
  const bool exact_frame_available =
      TakePendingTemporalFrame(boundary, &pending);
  if constexpr (supported_build::kNgxDlaaEnabled) {
    if (exact_frame_available && !boundary.later_subpass
        && temporal_mode_state.GetMode() == dlss::Mode::kDlaa) {
      RuntimeDeviceInfo device = {};
      if (vulkan_observer::GetRuntimeDeviceInfo(
              vulkan_observer::FromOpaque<VkCommandBuffer>(
                  boundary.command_buffer),
              &device)) {
        (void)dlaa_runtime::ProcessFrame(
            device,
            {
                .command_buffer = boundary.command_buffer,
                .observation_serial = boundary.observation_serial,
                .recording_generation = boundary.recording_generation,
                .later_subpass = boundary.later_subpass,
            },
            pending.snapshot,
            &temporal_mode_state);
      }
    }
  }
  const auto index = render_pass_end_count.fetch_add(
      1u, std::memory_order_acq_rel);
  if (index >= 8u) return;
  reshade::log::message(
      boundary.later_subpass ? reshade::log::level::warning
                             : reshade::log::level::info,
      std::format(
          "DOOM 2016 Effects temporal render-pass end sample={} command_buffer=0x{:016X} observation={} recording={} downstream_end_recorded=true later_subpass={} exact_frame={}",
          index,
          boundary.command_buffer,
          boundary.observation_serial,
          boundary.recording_generation,
          boundary.later_subpass,
          exact_frame_available)
          .c_str());
}

inline void SetObservationCallback(
    Doom2016EffectsTemporalObservationCallback callback,
    void* user_data) {
  const std::scoped_lock lock(observation_mutex);
  observation_callback = callback;
  observation_callback_data = user_data;
}

inline void SetFrameCallback(
    Doom2016EffectsTemporalFrameCallback callback,
    void* user_data) {
  const std::scoped_lock lock(observation_mutex);
  frame_callback = callback;
  frame_callback_data = user_data;
}

[[nodiscard]] inline bool HasObservedTemporalPass() {
  return temporal_observed.load(std::memory_order_acquire);
}

[[nodiscard]] inline Doom2016EffectsTemporalObservation
GetLatestObservation() {
  const std::scoped_lock lock(observation_mutex);
  return latest_observation;
}

[[nodiscard]] inline RawTemporalContract GetLatestRawContract() {
  const std::scoped_lock lock(observation_mutex);
  return latest_raw_contract;
}

[[nodiscard]] inline Doom2016EffectsTemporalFrameSnapshot
GetLatestFrameSnapshot() {
  const std::scoped_lock lock(observation_mutex);
  return latest_frame_snapshot;
}

[[nodiscard]] inline std::uint32_t ToVulkanFormat(
    reshade::api::format format) {
  switch (format) {
    case reshade::api::format::d24_unorm_s8_uint:
      return VK_FORMAT_D24_UNORM_S8_UINT;
    case reshade::api::format::r16g16_float:
      return VK_FORMAT_R16G16_SFLOAT;
    case reshade::api::format::r11g11b10_float:
      return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    default:
      return VK_FORMAT_UNDEFINED;
  }
}

[[nodiscard]] inline Doom2016EffectsTemporalFrameSnapshot BuildFrameSnapshot(
    reshade::api::device* device,
    const Doom2016EffectsTemporalObservation& observation,
    const RawTemporalContract& raw_contract,
    bool recording_available,
    std::span<const reshade::api::resource_view> render_targets) {
  Doom2016EffectsTemporalFrameSnapshot snapshot = {
      .struct_size = sizeof(Doom2016EffectsTemporalFrameSnapshot),
      .abi_version = DOOM2016_EFFECTS_TEMPORAL_ABI_VERSION,
      .observation = observation,
      .verification_flags = DOOM2016_EFFECTS_VERIFY_SHADER_PAIR,
      .detail_code = DOOM2016_EFFECTS_DETAIL_NONE,
      .descriptor_generation =
          raw_contract.descriptors.update_generation,
  };
  if (recording_available) {
    snapshot.verification_flags |=
        DOOM2016_EFFECTS_VERIFY_RECORDING
        | DOOM2016_EFFECTS_VERIFY_PIPELINE;
  } else {
    snapshot.detail_code = DOOM2016_EFFECTS_DETAIL_RECORDING_INCOMPLETE;
  }
  if (raw_contract.descriptors.complete) {
    snapshot.verification_flags |= DOOM2016_EFFECTS_VERIFY_DESCRIPTOR_SET;
  } else if (snapshot.detail_code == DOOM2016_EFFECTS_DETAIL_NONE) {
    snapshot.detail_code = DOOM2016_EFFECTS_DETAIL_DESCRIPTORS_INCOMPLETE;
  }

  for (std::uint32_t binding = 0u;
       binding < DOOM2016_EFFECTS_TEMPORAL_UBO_COUNT;
       ++binding) {
    const auto& source = raw_contract.descriptors.bindings[binding];
    auto& destination = snapshot.ubos[binding];
    std::uint64_t effective_offset = 0u;
    const bool effective_offset_valid = AddWithoutOverflow(
        source.buffer.offset,
        observation.dynamic_offsets[binding],
        &effective_offset);
    const auto resource = reshade::api::resource{
        vulkan_observer::ToOpaque(source.buffer.buffer)};
    const auto resource_desc = device != nullptr && resource.handle != 0u
                                   ? device->get_resource_desc(resource)
                                   : reshade::api::resource_desc{};
    destination = {
        .binding = binding,
        .descriptor_type = static_cast<std::uint32_t>(source.type),
        .buffer = resource.handle,
        .resource_size = resource_desc.type
                                 == reshade::api::resource_type::buffer
                             ? resource_desc.buffer.size
                             : 0u,
        .descriptor_offset = source.buffer.offset,
        .descriptor_range = source.buffer.range,
        .dynamic_offset = observation.dynamic_offsets[binding],
        .reserved = 0u,
        .effective_offset = effective_offset_valid ? effective_offset : 0u,
        .update_serial = source.update_generation,
    };
  }

  bool image_metadata_complete = raw_contract.descriptors.complete;
  for (std::uint32_t index = 0u;
       index < DOOM2016_EFFECTS_TEMPORAL_IMAGE_COUNT;
       ++index) {
    const auto binding = index + supported_build::kDepthBinding;
    const auto& source = raw_contract.descriptors.bindings[binding];
    const auto view = reshade::api::resource_view{
        vulkan_observer::ToOpaque(source.image.imageView)};
    const auto resource = device != nullptr && view.handle != 0u
                              ? device->get_resource_from_view(view)
                              : reshade::api::resource{};
    const auto resource_desc = device != nullptr && resource.handle != 0u
                                   ? device->get_resource_desc(resource)
                                   : reshade::api::resource_desc{};
    const auto format = ToVulkanFormat(resource_desc.texture.format);
    snapshot.images[index] = {
        .binding = binding,
        .descriptor_type = static_cast<std::uint32_t>(source.type),
        .sampler = vulkan_observer::ToOpaque(source.image.sampler),
        .image_view = view.handle,
        .resource = resource.handle,
        .format = format,
        .width = resource_desc.texture.width,
        .height = resource_desc.texture.height,
        .image_layout = static_cast<std::uint32_t>(
            source.image.imageLayout),
        .usage = static_cast<std::uint32_t>(resource_desc.usage),
        .reserved = 0u,
        .update_serial = source.update_generation,
    };
    image_metadata_complete &=
        source.type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
        && view.handle != 0u && resource.handle != 0u
        && format != VK_FORMAT_UNDEFINED
        && resource_desc.texture.width != 0u
        && resource_desc.texture.height != 0u;
  }

  if (raw_contract.high_frequency_ubo_valid) {
    snapshot.verification_flags |= DOOM2016_EFFECTS_CAPTURE_HIGH_UBO;
    snapshot.high_frequency_bytes_written =
        static_cast<std::uint32_t>(
            raw_contract.high_frequency_ubo.size());
    std::copy(
        raw_contract.high_frequency_ubo.begin(),
        raw_contract.high_frequency_ubo.end(),
        snapshot.high_frequency_ubo);
  }
  if (raw_contract.low_frequency_ubo_valid) {
    snapshot.verification_flags |= DOOM2016_EFFECTS_CAPTURE_LOW_UBO;
    snapshot.low_frequency_bytes_written =
        static_cast<std::uint32_t>(
            raw_contract.low_frequency_ubo.size());
    std::copy(
        raw_contract.low_frequency_ubo.begin(),
        raw_contract.low_frequency_ubo.end(),
        snapshot.low_frequency_ubo);
  }
  if (image_metadata_complete) {
    snapshot.verification_flags |= DOOM2016_EFFECTS_CAPTURE_IMAGES;
  }
  bool output_metadata_complete = render_targets.size() == 2u;
  for (std::size_t index = 0u;
       index < 2u;
       ++index) {
    const auto view = index < render_targets.size()
                          ? render_targets[index]
                          : reshade::api::resource_view{};
    const auto resource = device != nullptr && view.handle != 0u
                              ? device->get_resource_from_view(view)
                              : reshade::api::resource{};
    const auto resource_desc = device != nullptr && resource.handle != 0u
                                   ? device->get_resource_desc(resource)
                                   : reshade::api::resource_desc{};
    const auto format = ToVulkanFormat(resource_desc.texture.format);
    snapshot.outputs[index] = {
        .location = static_cast<std::uint32_t>(index),
        .reserved = 0u,
        .image_view = view.handle,
        .resource = resource.handle,
        .format = format,
        .width = resource_desc.texture.width,
        .height = resource_desc.texture.height,
        .image_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .usage = static_cast<std::uint32_t>(resource_desc.usage),
        .reserved2 = 0u,
        .observation_serial = observation.observation_serial,
    };
    const auto expected_format = index == 0u
                                     ? VK_FORMAT_B10G11R11_UFLOAT_PACK32
                                     : VK_FORMAT_R16G16_SFLOAT;
    output_metadata_complete &= view.handle != 0u && resource.handle != 0u
                                && format == expected_format
                                && resource_desc.texture.width != 0u
                                && resource_desc.texture.height != 0u;
  }
  if (output_metadata_complete) {
    snapshot.verification_flags |=
        DOOM2016_EFFECTS_CAPTURE_OUTPUT_METADATA;
  }
  if ((!raw_contract.high_frequency_ubo_valid
       || !raw_contract.low_frequency_ubo_valid)
      && snapshot.detail_code == DOOM2016_EFFECTS_DETAIL_NONE) {
    snapshot.detail_code = DOOM2016_EFFECTS_DETAIL_UBO_PAYLOAD_INCOMPLETE;
  } else if (!image_metadata_complete
             && snapshot.detail_code == DOOM2016_EFFECTS_DETAIL_NONE) {
    snapshot.detail_code =
        DOOM2016_EFFECTS_DETAIL_IMAGE_METADATA_INCOMPLETE;
  } else if (!output_metadata_complete
             && snapshot.detail_code == DOOM2016_EFFECTS_DETAIL_NONE) {
    snapshot.detail_code =
        DOOM2016_EFFECTS_DETAIL_OUTPUT_METADATA_INCOMPLETE;
  }
  return snapshot;
}

template <typename Arguments>
[[nodiscard]] command_action::CallbackResult<
    command_action::CommandContext<Arguments>>
Observe(
    command_action::CommandContext<Arguments>& context,
    std::uint32_t command_type,
    std::uint32_t element_count,
    std::uint32_t instance_count,
    std::uint32_t first_element,
    std::int32_t base_vertex,
    std::uint32_t first_instance) {
  if (context.cmd_list == nullptr
      || !context.matched_shader_stage.has_value()
      || *context.matched_shader_stage != shader::PIXEL_INDEX) {
    return {};
  }

  auto* shader_state = command_action::GetShaderState(&context);
  if (shader_state == nullptr) return {};
  const auto pixel_crc = shader::GetCurrentPixelShaderHash(shader_state);
  const auto vertex_crc = shader::GetCurrentVertexShaderHash(shader_state);
  if (pixel_crc != supported_build::kTemporalPixelShaderCrc
      || vertex_crc != supported_build::kFullscreenVertexShaderCrc) {
    return {};
  }

  auto* pixel_state = shader::GetCurrentPixelState(shader_state);
  shader::PopulateStageState(pixel_state);
  const auto pipeline_layout = pixel_state->pipeline_details != nullptr
                                   ? pixel_state->pipeline_details->layout.handle
                                   : 0u;
  vulkan_observer::CommandRecordingMetadata recording = {};
  vulkan_observer::RawDescriptorSetSnapshot descriptors = {};
  bool recording_available = false;
  bool raw_descriptors_available = false;
  RawTemporalContract raw_contract = {};
  if constexpr (supported_build::kRawVulkanObserverEnabled) {
    recording_available = vulkan_observer::GetCommandRecordingMetadata(
        context.cmd_list->get_native(),
        pixel_state->pipeline.handle,
        pipeline_layout,
        &recording);
    raw_descriptors_available =
        recording_available
        && vulkan_observer::GetRawDescriptorSetSnapshot(
            context.cmd_list->get_native(),
            recording.descriptor_set,
            &descriptors);
    if (!raw_descriptors_available
        && GetNormalizedDescriptorSnapshot(
            context.cmd_list->get_native(), &descriptors)
        && vulkan_observer::GetCommandRecordingIdentity(
            context.cmd_list->get_native(), &recording)) {
      recording.pipeline = pixel_state->pipeline.handle;
      recording.pipeline_layout = pipeline_layout;
      recording.descriptor_set = 0u;
      recording.dynamic_offset_count = 0u;
      recording.dynamic_offsets = {};
      recording_available = true;
      raw_descriptors_available = true;
    }
    raw_contract.recording = recording;
    raw_contract.descriptors = descriptors;
  }
  if constexpr (supported_build::kRawVulkanObserverEnabled) {
    if (raw_descriptors_available) {
      const auto& high = descriptors.bindings[supported_build::kHighFrequencyUboBinding];
      const auto& low = descriptors.bindings[supported_build::kLowFrequencyUboBinding];
      std::uint64_t high_effective = 0u;
      std::uint64_t low_effective = 0u;
      const bool high_offset_valid = AddWithoutOverflow(
          high.buffer.offset,
          recording.dynamic_offsets[0u],
          &high_effective);
      const bool low_offset_valid = AddWithoutOverflow(
          low.buffer.offset,
          recording.dynamic_offsets[1u],
          &low_effective);
      const auto device = context.cmd_list->get_device()->get_native();
      const auto high_desc = context.cmd_list->get_device()->get_resource_desc(
          reshade::api::resource{
              vulkan_observer::ToOpaque(high.buffer.buffer)});
      const auto low_desc = context.cmd_list->get_device()->get_resource_desc(
          reshade::api::resource{
              vulkan_observer::ToOpaque(low.buffer.buffer)});
      raw_contract.high_frequency_ubo_valid =
          (high.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
           || high.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC)
          && high_offset_valid
          && (high.buffer.range == VK_WHOLE_SIZE
              || high.buffer.range >= raw_contract.high_frequency_ubo.size())
          && high_desc.type == reshade::api::resource_type::buffer
          && high_effective <= high_desc.buffer.size
          && raw_contract.high_frequency_ubo.size()
                 <= high_desc.buffer.size - high_effective
          && vulkan_observer::ReadMappedBuffer(
              device,
              vulkan_observer::ToOpaque(high.buffer.buffer),
              high_effective,
              raw_contract.high_frequency_ubo.size(),
              raw_contract.high_frequency_ubo.data());
      raw_contract.low_frequency_ubo_valid =
          (low.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
           || low.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC)
          && low_offset_valid
          && (low.buffer.range == VK_WHOLE_SIZE
              || low.buffer.range >= raw_contract.low_frequency_ubo.size())
          && low_desc.type == reshade::api::resource_type::buffer
          && low_effective <= low_desc.buffer.size
          && raw_contract.low_frequency_ubo.size()
                 <= low_desc.buffer.size - low_effective
          && vulkan_observer::ReadMappedBuffer(
              device,
              vulkan_observer::ToOpaque(low.buffer.buffer),
              low_effective,
              raw_contract.low_frequency_ubo.size(),
              raw_contract.low_frequency_ubo.data());
    }
  }
  Doom2016EffectsTemporalObservation observation = {
      .struct_size = sizeof(Doom2016EffectsTemporalObservation),
      .abi_version = DOOM2016_EFFECTS_TEMPORAL_ABI_VERSION,
      .observation_serial = observation_serial.fetch_add(
                                1u,
                                std::memory_order_acq_rel)
                            + 1u,
      .command_list = reinterpret_cast<std::uintptr_t>(context.cmd_list),
      .command_buffer = context.cmd_list->get_native(),
      .pipeline = pixel_state->pipeline.handle,
      .pipeline_layout = pipeline_layout,
      .command_type = command_type,
      .pixel_shader_crc = pixel_crc,
      .vertex_shader_crc = vertex_crc,
      .flags = DOOM2016_EFFECTS_TEMPORAL_PIXEL_MATCHED
               | DOOM2016_EFFECTS_TEMPORAL_VERTEX_MATCHED,
      .element_count = element_count,
      .instance_count = instance_count,
      .first_element = first_element,
      .base_vertex = base_vertex,
      .first_instance = first_instance,
      .reserved = 0u,
      .descriptor_set = recording.descriptor_set,
      .recording_generation = recording.recording_generation,
      .begin_flags = recording.begin_flags,
      .dynamic_offset_count = recording.dynamic_offset_count,
      .dynamic_offsets = {
          recording.dynamic_offsets[0u],
          recording.dynamic_offsets[1u],
      },
      .reserved2 = {},
  };
  if (raw_descriptors_available) {
    (void)vulkan_observer::RegisterSubmissionTemporalProbe(
        observation.command_buffer,
        observation.observation_serial,
        recording,
        descriptors);
    (void)vulkan_observer::MarkTemporalRenderPassPending(
        observation.command_buffer,
        observation.observation_serial,
        observation.recording_generation);
  }
  auto* swapchain_state = command_action::GetSwapchainState(&context);
  const auto frame_snapshot = BuildFrameSnapshot(
      context.cmd_list->get_device(),
      observation,
      raw_contract,
      recording_available,
      swapchain_state != nullptr
          ? std::span<const reshade::api::resource_view>(
                swapchain_state->current_render_targets)
          : std::span<const reshade::api::resource_view>());
  if (raw_descriptors_available
      && (frame_snapshot.verification_flags
          & DOOM2016_EFFECTS_CAPTURE_OUTPUT_METADATA)
             != 0u) {
    const std::scoped_lock lock(observation_mutex);
    if (pending_temporal_frames.contains(observation.command_buffer)
        || pending_temporal_frames.size() < kPendingTemporalFrameCapacity) {
      pending_temporal_frames[observation.command_buffer] = {
          .snapshot = frame_snapshot,
          .raw_contract = raw_contract,
      };
    }
  }
  if constexpr (supported_build::kNgxBootstrapEnabled) {
    if ((frame_snapshot.verification_flags
         & DOOM2016_EFFECTS_CAPTURE_OUTPUT_METADATA)
            != 0u
        && raw_descriptors_available
        && !ngx_configuration_attempted.exchange(
            true, std::memory_order_acq_rel)) {
      RuntimeDeviceInfo runtime_device = {};
      if (vulkan_observer::GetRuntimeDeviceInfo(
              reinterpret_cast<VkDevice>(
                  context.cmd_list->get_device()->get_native()),
              &runtime_device)) {
        (void)ngx_runtime::EnsureConfigured(
            runtime_device,
            frame_snapshot.outputs[0u].width,
            frame_snapshot.outputs[0u].height,
            temporal_mode_state.GetPreset());
      }
    }
  }

  Doom2016EffectsTemporalObservationCallback callback = nullptr;
  void* callback_data = nullptr;
  Doom2016EffectsTemporalFrameCallback current_frame_callback = nullptr;
  void* current_frame_callback_data = nullptr;
  {
    const std::scoped_lock lock(observation_mutex);
    latest_observation = observation;
    latest_raw_contract = raw_contract;
    latest_frame_snapshot = frame_snapshot;
    callback = observation_callback;
    callback_data = observation_callback_data;
    current_frame_callback = frame_callback;
    current_frame_callback_data = frame_callback_data;
  }
  temporal_observed.store(true, std::memory_order_release);
  if (observation.observation_serial == 1u) {
    reshade::log::message(
        reshade::log::level::info,
        std::format(
            "DOOM 2016 Effects: observed exact native temporal draw; command_buffer=0x{:016X}, pipeline=0x{:016X}, layout=0x{:016X}, set0=0x{:016X}, recording={}, dynamic_offsets=[{},{}], indexed={}, count={}, recording_complete={}, descriptors_complete={}, UBO_payloads=[{},{}], UBO_hashes=[0x{:016X},0x{:016X}], verification=0x{:08X}, detail={}.",
            observation.command_buffer,
            observation.pipeline,
            observation.pipeline_layout,
            observation.descriptor_set,
            observation.recording_generation,
            observation.dynamic_offsets[0u],
            observation.dynamic_offsets[1u],
            observation.command_type
                == DOOM2016_EFFECTS_TEMPORAL_DRAW_INDEXED,
            observation.element_count,
            recording_available,
            raw_descriptors_available,
            raw_contract.high_frequency_ubo_valid,
            raw_contract.low_frequency_ubo_valid,
            raw_contract.high_frequency_ubo_valid
                ? HashBytes(
                      raw_contract.high_frequency_ubo.data(),
                      raw_contract.high_frequency_ubo.size())
                : 0u,
            raw_contract.low_frequency_ubo_valid
                ? HashBytes(
                      raw_contract.low_frequency_ubo.data(),
                      raw_contract.low_frequency_ubo.size())
                : 0u,
            frame_snapshot.verification_flags,
            frame_snapshot.detail_code)
            .c_str());
  }
  if (raw_contract.high_frequency_ubo_valid
      && raw_contract.low_frequency_ubo_valid) {
    const auto diagnostic_index = diagnostic_payload_count.fetch_add(
        1u, std::memory_order_acq_rel);
    if (diagnostic_index < 16u) {
      reshade::log::message(
          reshade::log::level::info,
          std::format(
              "DOOM 2016 Effects recording-time temporal payload sample={} observation={} recording={} offsets=[{},{}] hf={} lf={}",
              diagnostic_index,
              observation.observation_serial,
              observation.recording_generation,
              observation.dynamic_offsets[0u],
              observation.dynamic_offsets[1u],
              FormatFloatPayload(raw_contract.high_frequency_ubo),
              FormatFloatPayload(raw_contract.low_frequency_ubo))
              .c_str());
      if (diagnostic_index == 0u) {
        const auto& depth = frame_snapshot.images[0u];
        const auto& motion = frame_snapshot.images[1u];
        const auto& current = frame_snapshot.images[2u];
        const auto& transparency = frame_snapshot.images[3u];
        const auto& history = frame_snapshot.images[4u];
        const auto& color_output = frame_snapshot.outputs[0u];
        const auto& auxiliary_output = frame_snapshot.outputs[1u];
        reshade::log::message(
            reshade::log::level::info,
            std::format(
                "DOOM 2016 Effects temporal resources: depth=[image=0x{:016X},view=0x{:016X},format={},layout={},usage=0x{:X},{}x{}] motion=[image=0x{:016X},view=0x{:016X},format={},layout={},usage=0x{:X},{}x{}] current=[image=0x{:016X},view=0x{:016X},format={},layout={},usage=0x{:X},{}x{}] transparency=[image=0x{:016X},view=0x{:016X},format={},layout={},usage=0x{:X},{}x{}] history=[image=0x{:016X},view=0x{:016X},format={},layout={},usage=0x{:X},{}x{}] outputs=[color:0x{:016X}/0x{:016X},format={},usage=0x{:X};aux:0x{:016X}/0x{:016X},format={},usage=0x{:X}]",
                depth.resource,
                depth.image_view,
                depth.format,
                depth.image_layout,
                depth.usage,
                depth.width,
                depth.height,
                motion.resource,
                motion.image_view,
                motion.format,
                motion.image_layout,
                motion.usage,
                motion.width,
                motion.height,
                current.resource,
                current.image_view,
                current.format,
                current.image_layout,
                current.usage,
                current.width,
                current.height,
                transparency.resource,
                transparency.image_view,
                transparency.format,
                transparency.image_layout,
                transparency.usage,
                transparency.width,
                transparency.height,
                history.resource,
                history.image_view,
                history.format,
                history.image_layout,
                history.usage,
                history.width,
                history.height,
                color_output.resource,
                color_output.image_view,
                color_output.format,
                color_output.usage,
                auxiliary_output.resource,
                auxiliary_output.image_view,
                auxiliary_output.format,
                auxiliary_output.usage)
                .c_str());
      }
    }
  }
  if (callback != nullptr) callback(&observation, callback_data);
  if (current_frame_callback != nullptr) {
    current_frame_callback(
        &frame_snapshot,
        current_frame_callback_data);
  }
  return {};
}

struct ObserveTemporalDraw {
  [[nodiscard]] command_action::CallbackResult<
      command_action::CommandContext<command_action::DrawArguments>>
  operator()(
      command_action::CommandContext<command_action::DrawArguments>& context)
      const {
    return Observe(
        context,
        DOOM2016_EFFECTS_TEMPORAL_DRAW,
        context.arguments.vertex_count,
        context.arguments.instance_count,
        context.arguments.first_vertex,
        0,
        context.arguments.first_instance);
  }

  [[nodiscard]] command_action::CallbackResult<
      command_action::CommandContext<command_action::DrawIndexedArguments>>
  operator()(
      command_action::CommandContext<
          command_action::DrawIndexedArguments>& context) const {
    return Observe(
        context,
        DOOM2016_EFFECTS_TEMPORAL_DRAW_INDEXED,
        context.arguments.index_count,
        context.arguments.instance_count,
        context.arguments.first_index,
        context.arguments.vertex_offset,
        context.arguments.first_instance);
  }
};

inline void Use(DWORD reason) {
  if (reason != DLL_PROCESS_ATTACH) return;
  reshade::register_event<reshade::addon_event::execute_command_list>(
      OnExecuteCommandList);
  reshade::register_event<reshade::addon_event::push_descriptors>(
      OnNormalizedPushDescriptors);
  reshade::register_event<reshade::addon_event::reset_command_list>(
      OnResetNormalizedDescriptors);
  vulkan_observer::SetTemporalRenderPassEndCallback(
      &OnTemporalRenderPassEnded, nullptr);
  shader::Use(DLL_PROCESS_ATTACH);
  renodx::utils::swapchain::Use(DLL_PROCESS_ATTACH);
  command_action::Register(
      ObserveTemporalDraw{},
      {
          .shader_hash = supported_build::kTemporalPixelShaderCrc,
          .command_types = command_action::COMMAND_TYPE_DIRECT_DRAW,
      });
  command_action::Use(DLL_PROCESS_ATTACH);
}

}  // namespace renodx::games::doom2016::effects::temporal::native_observer

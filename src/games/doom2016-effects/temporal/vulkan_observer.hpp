#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif

// clang-format off
#include <Windows.h>
#include <detours.h>
#include <vulkan/vulkan.h>
// clang-format on

#include <include/reshade.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../supported_build.hpp"
#include "vulkan_runtime_abi.hpp"

namespace renodx::games::doom2016::effects::temporal::vulkan_observer {

template <typename Handle>
[[nodiscard]] std::uint64_t ToOpaque(Handle handle) {
  if constexpr (std::is_pointer_v<Handle>) {
    return static_cast<std::uint64_t>(
        reinterpret_cast<std::uintptr_t>(handle));
  } else {
    return static_cast<std::uint64_t>(handle);
  }
}

template <typename Handle>
[[nodiscard]] Handle FromOpaque(std::uint64_t handle) {
  if constexpr (std::is_pointer_v<Handle>) {
    return reinterpret_cast<Handle>(static_cast<std::uintptr_t>(handle));
  } else {
    return static_cast<Handle>(handle);
  }
}

template <typename Dispatchable>
[[nodiscard]] std::uintptr_t DispatchKey(Dispatchable handle) {
  if (handle == VK_NULL_HANDLE) return 0u;
  return reinterpret_cast<std::uintptr_t>(
      *reinterpret_cast<void* const*>(handle));
}

[[nodiscard]] inline bool RestoreVulkanLayerDispatchPointer(
    void* parent_dispatchable,
    void* child_dispatchable) noexcept {
  if (parent_dispatchable == nullptr || child_dispatchable == nullptr) {
    return false;
  }
  void* const layer_dispatch =
      *reinterpret_cast<void* const*>(parent_dispatchable);
  if (layer_dispatch == nullptr) return false;
  *reinterpret_cast<void**>(child_dispatchable) = layer_dispatch;
  return true;
}

struct InstanceState {
  VkInstance instance = VK_NULL_HANDLE;
  bool ngx_extensions_enabled = false;
};

struct BufferMemoryBinding {
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize offset = 0u;
};

struct MappedMemory {
  const void* pointer = nullptr;
  VkDeviceSize offset = 0u;
  VkDeviceSize size = 0u;
};

struct RawDescriptor {
  VkDescriptorType type = VK_DESCRIPTOR_TYPE_MAX_ENUM;
  VkDescriptorBufferInfo buffer = {};
  VkDescriptorImageInfo image = {};
  std::uint64_t update_generation = 0u;
  bool valid = false;
};

struct RawDescriptorSetSnapshot {
  std::array<RawDescriptor, 7u> bindings = {};
  std::uint64_t update_generation = 0u;
  bool complete = false;
};

struct SubmissionTemporalProbe {
  std::uint64_t observation_serial = 0u;
  std::uint64_t recording_generation = 0u;
  RawDescriptor high_frequency = {};
  RawDescriptor low_frequency = {};
  std::array<std::uint32_t, 2u> dynamic_offsets = {};
};

struct SubmittedTemporalPayload {
  std::uint64_t observation_serial = 0u;
  std::uint64_t recording_generation = 0u;
  std::uint64_t command_buffer = 0u;
  std::array<std::uint32_t, 2u> dynamic_offsets = {};
  std::array<
      std::uint8_t,
      supported_build::kHighFrequencyUboSize>
      high_frequency = {};
  std::array<
      std::uint8_t,
      supported_build::kLowFrequencyUboSize>
      low_frequency = {};
};

struct TemporalRenderPassBoundary {
  std::uint64_t command_buffer = 0u;
  std::uint64_t observation_serial = 0u;
  std::uint64_t recording_generation = 0u;
  bool later_subpass = false;
};

using TemporalRenderPassEndCallback = void (*)(
    const TemporalRenderPassBoundary& boundary,
    void* user_data);

using DeviceDestroyBeginCallback = void (*)(
    VkDevice device,
    void* user_data);

struct DescriptorUpdateTemplateState {
  std::vector<VkDescriptorUpdateTemplateEntry> entries;
};

struct ThreadCommandState {
  std::uint64_t command_buffer = 0u;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
  VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
  std::array<std::uint32_t, 2u> dynamic_offsets = {};
  std::uint32_t dynamic_offset_count = 0u;
  VkCommandBufferUsageFlags begin_flags = 0u;
  std::uint64_t recording_generation = 0u;
  bool recording_active = false;
  bool descriptor_bound_after_begin = false;
  bool push_descriptors_bound_after_begin = false;
};

struct DeviceState {
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  bool ngx_extensions_enabled = false;
  std::atomic_bool destroying = false;
  std::atomic_bool runtime_shutdown_claimed = false;
  std::atomic_bool downstream_destroy_observed = false;
  PFN_vkGetDeviceProcAddr next_get_device_proc_addr = nullptr;
  PFN_vkDestroyDevice next_destroy_device = nullptr;
  PFN_vkGetDeviceQueue next_get_device_queue = nullptr;
  PFN_vkGetDeviceQueue2 next_get_device_queue2 = nullptr;
  PFN_vkBeginCommandBuffer next_begin_command_buffer = nullptr;
  PFN_vkCmdNextSubpass next_cmd_next_subpass = nullptr;
  PFN_vkCmdEndRenderPass next_cmd_end_render_pass = nullptr;
  PFN_vkCmdNextSubpass2 next_cmd_next_subpass2 = nullptr;
  PFN_vkCmdEndRenderPass2 next_cmd_end_render_pass2 = nullptr;
  PFN_vkCmdBindPipeline next_cmd_bind_pipeline = nullptr;
  PFN_vkCmdBindDescriptorSets next_cmd_bind_descriptor_sets = nullptr;
  PFN_vkCmdPushDescriptorSetKHR next_cmd_push_descriptor_set = nullptr;
  PFN_vkUpdateDescriptorSets next_update_descriptor_sets = nullptr;
  PFN_vkAllocateDescriptorSets next_allocate_descriptor_sets = nullptr;
  PFN_vkFreeDescriptorSets next_free_descriptor_sets = nullptr;
  PFN_vkResetDescriptorPool next_reset_descriptor_pool = nullptr;
  PFN_vkDestroyDescriptorPool next_destroy_descriptor_pool = nullptr;
  PFN_vkCreateDescriptorUpdateTemplate
      next_create_descriptor_update_template = nullptr;
  PFN_vkDestroyDescriptorUpdateTemplate
      next_destroy_descriptor_update_template = nullptr;
  PFN_vkUpdateDescriptorSetWithTemplate
      next_update_descriptor_set_with_template = nullptr;
  PFN_vkBindBufferMemory next_bind_buffer_memory = nullptr;
  PFN_vkBindBufferMemory2 next_bind_buffer_memory2 = nullptr;
  PFN_vkMapMemory next_map_memory = nullptr;
  PFN_vkUnmapMemory next_unmap_memory = nullptr;
  PFN_vkDestroyBuffer next_destroy_buffer = nullptr;
  PFN_vkFreeMemory next_free_memory = nullptr;

  std::shared_mutex mapped_buffer_mutex;
  std::unordered_map<std::uint64_t, BufferMemoryBinding> buffer_bindings;
  std::unordered_map<std::uint64_t, MappedMemory> mapped_memories;

  std::shared_mutex descriptor_mutex;
  std::unordered_map<
      std::uint64_t,
      std::unordered_map<std::uint64_t, RawDescriptor>>
      descriptor_sets;
  std::unordered_map<std::uint64_t, VkDescriptorPool>
      descriptor_set_pools;
  std::unordered_map<std::uint64_t, DescriptorUpdateTemplateState>
      descriptor_update_templates;
  std::unordered_map<std::uint64_t, RawDescriptorSetSnapshot>
      command_buffer_push_descriptors;
  std::uint64_t descriptor_update_generation = 0u;

  std::mutex recording_mutex;
  std::unordered_map<std::uint64_t, std::uint64_t>
      command_buffer_recording_generations;
  std::unordered_map<std::uint64_t, SubmissionTemporalProbe>
      submission_temporal_probes;
  std::unordered_map<std::uint64_t, TemporalRenderPassBoundary>
      temporal_render_pass_boundaries;
  std::unordered_map<std::uint64_t, ThreadCommandState>
      command_buffer_states;
  std::uint64_t next_recording_generation = 1u;

  std::mutex queue_mutex;
  std::unordered_map<std::uint64_t, std::uint32_t> queue_families;
  VkQueue primary_queue = VK_NULL_HANDLE;
  std::uint32_t default_queue_family = VK_QUEUE_FAMILY_IGNORED;
};

class ThreadCommandStates final {
 public:
  ThreadCommandState& operator[](std::uint64_t command_buffer) {
    if (cached_command_buffer_ == command_buffer && cached_state_ != nullptr) {
      return *cached_state_;
    }
    auto [entry, inserted] = states_.try_emplace(command_buffer);
    (void)inserted;
    cached_command_buffer_ = command_buffer;
    cached_state_ = &entry->second;
    return *cached_state_;
  }

  [[nodiscard]] ThreadCommandState* Find(std::uint64_t command_buffer) {
    if (cached_command_buffer_ == command_buffer && cached_state_ != nullptr) {
      return cached_state_;
    }
    const auto found = states_.find(command_buffer);
    if (found == states_.end()) return nullptr;
    cached_command_buffer_ = command_buffer;
    cached_state_ = &found->second;
    return cached_state_;
  }

 private:
  std::unordered_map<std::uint64_t, ThreadCommandState> states_;
  std::uint64_t cached_command_buffer_ = 0u;
  ThreadCommandState* cached_state_ = nullptr;
};

struct CommandRecordingMetadata {
  std::uint64_t command_buffer = 0u;
  std::uint64_t pipeline = 0u;
  std::uint64_t pipeline_layout = 0u;
  std::uint64_t descriptor_set = 0u;
  std::uint64_t recording_generation = 0u;
  std::uint32_t begin_flags = 0u;
  std::uint32_t dynamic_offset_count = 0u;
  std::array<std::uint32_t, 2u> dynamic_offsets = {};
};

[[nodiscard]] inline constexpr std::uint64_t DescriptorKey(
    std::uint32_t binding,
    std::uint32_t array_element) {
  return static_cast<std::uint64_t>(binding) << 32u | array_element;
}

template <std::size_t Count>
[[nodiscard]] inline std::vector<const char*> MergeExtensions(
    std::uint32_t existing_count,
    const char* const* existing,
    const std::array<std::string_view, Count>& required,
    bool* complete) {
  std::vector<const char*> merged;
  merged.reserve(existing_count + required.size());
  for (std::uint32_t index = 0u; index < existing_count; ++index) {
    if (existing != nullptr && existing[index] != nullptr) {
      merged.push_back(existing[index]);
    }
  }
  for (const auto extension : required) {
    const bool present = std::any_of(
        merged.begin(), merged.end(), [&](const char* candidate) {
          return candidate != nullptr
                 && extension == std::string_view(candidate);
        });
    if (!present) merged.push_back(extension.data());
  }
  if (complete != nullptr) {
    *complete = std::all_of(
        required.begin(), required.end(), [&](std::string_view extension) {
          return std::any_of(
              merged.begin(), merged.end(), [&](const char* candidate) {
                return candidate != nullptr
                       && extension == std::string_view(candidate);
              });
        });
  }
  return merged;
}

inline PFN_vkCreateInstance reshade_create_instance = nullptr;
inline PFN_vkCreateDevice reshade_create_device = nullptr;
inline PFN_vkGetInstanceProcAddr reshade_get_instance_proc_addr = nullptr;
inline PFN_vkGetDeviceProcAddr reshade_get_device_proc_addr = nullptr;
inline std::mutex state_mutex;
inline std::unordered_map<std::uintptr_t, std::shared_ptr<InstanceState>>
    instances;
inline std::unordered_map<std::uintptr_t, std::shared_ptr<DeviceState>> devices;
inline std::atomic<std::uint64_t> device_registry_generation = 1u;
inline std::atomic_bool hooks_attached = false;
inline std::atomic_bool direct_descriptor_hooks_attached = false;
inline PFN_vkCmdBindDescriptorSets direct_cmd_bind_descriptor_sets = nullptr;
inline PFN_vkUpdateDescriptorSets direct_update_descriptor_sets = nullptr;
inline std::mutex render_pass_callback_mutex;
inline TemporalRenderPassEndCallback render_pass_end_callback = nullptr;
inline void* render_pass_end_callback_data = nullptr;
inline std::mutex device_destroy_callback_mutex;
inline DeviceDestroyBeginCallback device_destroy_begin_callback = nullptr;
inline void* device_destroy_begin_callback_data = nullptr;

inline void SetTemporalRenderPassEndCallback(
    TemporalRenderPassEndCallback callback,
    void* user_data) {
  const std::scoped_lock lock(render_pass_callback_mutex);
  render_pass_end_callback = callback;
  render_pass_end_callback_data = user_data;
}

inline void SetDeviceDestroyBeginCallback(
    DeviceDestroyBeginCallback callback,
    void* user_data) {
  const std::scoped_lock lock(device_destroy_callback_mutex);
  device_destroy_begin_callback = callback;
  device_destroy_begin_callback_data = user_data;
}
[[nodiscard]] inline ThreadCommandStates& GetThreadCommandStates() {
  thread_local ThreadCommandStates states;
  return states;
}

[[nodiscard]] inline std::shared_ptr<InstanceState> FindInstance(
    VkPhysicalDevice physical_device) {
  const std::scoped_lock lock(state_mutex);
  const auto found = instances.find(DispatchKey(physical_device));
  return found == instances.end() ? nullptr : found->second;
}

[[nodiscard]] inline std::shared_ptr<InstanceState> EnsureInstance(
    VkInstance instance) {
  if (instance == VK_NULL_HANDLE) return nullptr;
  const auto key = DispatchKey(instance);
  const std::scoped_lock lock(state_mutex);
  if (const auto found = instances.find(key); found != instances.end()) {
    return found->second;
  }
  auto state = std::make_shared<InstanceState>();
  state->instance = instance;
  instances[key] = state;
  return state;
}

template <typename Dispatchable>
[[nodiscard]] const std::shared_ptr<DeviceState>& FindDeviceCached(
    Dispatchable handle) {
  struct ThreadCache {
    std::uintptr_t dispatch_key = 0u;
    std::uint64_t generation = 0u;
    std::shared_ptr<DeviceState> state;
  };
  thread_local ThreadCache cache;

  const auto dispatch_key = DispatchKey(handle);
  const auto generation =
      device_registry_generation.load(std::memory_order_acquire);
  if (cache.dispatch_key == dispatch_key
      && cache.generation == generation) {
    return cache.state;
  }
  const std::scoped_lock lock(state_mutex);
  const auto found = devices.find(dispatch_key);
  cache.dispatch_key = dispatch_key;
  cache.generation =
      device_registry_generation.load(std::memory_order_relaxed);
  cache.state = found == devices.end() ? nullptr : found->second;
  return cache.state;
}

template <typename Dispatchable>
[[nodiscard]] DeviceState* FindDeviceFast(Dispatchable handle) {
  return FindDeviceCached(handle).get();
}

[[nodiscard]] inline bool ClaimDeviceRuntimeShutdown(VkDevice device) {
  auto state = FindDeviceCached(device);
  return state != nullptr
         && !state->runtime_shutdown_claimed.exchange(
             true, std::memory_order_acq_rel);
}

inline void MarkDownstreamDeviceDestroyObserved(VkDevice device) {
  auto state = FindDeviceCached(device);
  if (state != nullptr) {
    state->downstream_destroy_observed.store(
        true, std::memory_order_release);
  }
}

[[nodiscard]] inline bool RemoveDeviceState(
    std::uintptr_t dispatch_key,
    const DeviceState* expected_state) {
  if (dispatch_key == 0u) return false;
  const std::scoped_lock lock(state_mutex);
  const auto found = devices.find(dispatch_key);
  if (found == devices.end()
      || (expected_state != nullptr
          && found->second.get() != expected_state)) {
    return false;
  }
  devices.erase(found);
  device_registry_generation.fetch_add(1u, std::memory_order_release);
  return true;
}

inline void NotifyDeviceDestroyBegin(VkDevice device) {
  DeviceDestroyBeginCallback callback = nullptr;
  void* user_data = nullptr;
  {
    const std::scoped_lock lock(device_destroy_callback_mutex);
    callback = device_destroy_begin_callback;
    user_data = device_destroy_begin_callback_data;
  }
  if (callback != nullptr) callback(device, user_data);
}

[[nodiscard]] inline bool GetRuntimeDeviceInfo(
    VkDevice device,
    VkQueue queue,
    RuntimeDeviceInfo* info) {
  if (device == VK_NULL_HANDLE || queue == VK_NULL_HANDLE || info == nullptr) {
    return false;
  }
  *info = {};
  auto* state = FindDeviceFast(device);
  if (state == nullptr || state->instance == VK_NULL_HANDLE
      || state->physical_device == VK_NULL_HANDLE
      || state->destroying.load(std::memory_order_acquire)) {
    return false;
  }
  std::uint32_t queue_family = VK_QUEUE_FAMILY_IGNORED;
  {
    const std::scoped_lock lock(state->queue_mutex);
    const auto found = state->queue_families.find(ToOpaque(queue));
    queue_family = found != state->queue_families.end()
                       ? found->second
                       : state->default_queue_family;
  }
  if (queue_family == VK_QUEUE_FAMILY_IGNORED) return false;
  *info = {
      .instance = state->instance,
      .physical_device = state->physical_device,
      .device = state->device,
      .queue = queue,
      .queue_family = queue_family,
      .get_instance_proc_addr = reshade_get_instance_proc_addr,
      .get_device_proc_addr = reshade_get_device_proc_addr,
      .ngx_extensions_enabled = state->ngx_extensions_enabled,
  };
  return true;
}

[[nodiscard]] inline bool GetRuntimeDeviceInfo(
    VkDevice device,
    RuntimeDeviceInfo* info) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr) return false;
  VkQueue queue = VK_NULL_HANDLE;
  {
    const std::scoped_lock lock(state->queue_mutex);
    queue = state->primary_queue;
  }
  return GetRuntimeDeviceInfo(device, queue, info);
}

[[nodiscard]] inline bool GetRuntimeDeviceInfo(
    VkCommandBuffer command_buffer,
    RuntimeDeviceInfo* info) {
  auto* state = FindDeviceFast(command_buffer);
  if (state == nullptr) return false;
  return GetRuntimeDeviceInfo(state->device, info);
}

[[nodiscard]] inline bool PublishRecording(
    DeviceState* state,
    ThreadCommandState* local) {
  if (state == nullptr || local == nullptr || !local->recording_active
      || local->command_buffer == 0u) {
    return false;
  }
  const auto published = state->command_buffer_recording_generations.find(
      local->command_buffer);
  if (local->recording_generation == 0u
      || published == state->command_buffer_recording_generations.end()
      || published->second != local->recording_generation) {
    return false;
  }
  return true;
}

[[nodiscard]] inline std::uint64_t BeginRecording(
    DeviceState* state,
    std::uint64_t command_buffer,
    VkCommandBufferUsageFlags begin_flags,
    ThreadCommandState* local) {
  if (state == nullptr || command_buffer == 0u || local == nullptr) return 0u;
  std::uint64_t generation = 0u;
  {
    const std::scoped_lock lock(state->recording_mutex);
    generation = state->next_recording_generation++;
    if (generation == 0u) generation = state->next_recording_generation++;
    state->command_buffer_recording_generations[command_buffer] = generation;
    state->submission_temporal_probes.erase(command_buffer);
    state->temporal_render_pass_boundaries.erase(command_buffer);
  }
  {
    const std::unique_lock lock(state->descriptor_mutex);
    state->command_buffer_push_descriptors.erase(command_buffer);
  }
  *local = {
      .command_buffer = command_buffer,
      .begin_flags = begin_flags,
      .recording_generation = generation,
      .recording_active = true,
  };
  {
    const std::scoped_lock lock(state->recording_mutex);
    state->command_buffer_states[command_buffer] = *local;
  }
  return generation;
}

inline void PublishCommandState(
    DeviceState* state,
    const ThreadCommandState& local) {
  if (state == nullptr || local.command_buffer == 0u
      || !local.recording_active || local.recording_generation == 0u) {
    return;
  }
  const std::scoped_lock lock(state->recording_mutex);
  const auto generation = state->command_buffer_recording_generations.find(
      local.command_buffer);
  if (generation == state->command_buffer_recording_generations.end()
      || generation->second != local.recording_generation) {
    return;
  }
  state->command_buffer_states[local.command_buffer] = local;
}

[[nodiscard]] inline bool LoadCommandState(
    DeviceState* state,
    std::uint64_t command_buffer,
    ThreadCommandState* local) {
  if (state == nullptr || command_buffer == 0u || local == nullptr) {
    return false;
  }
  const std::scoped_lock lock(state->recording_mutex);
  const auto found = state->command_buffer_states.find(command_buffer);
  const auto generation = state->command_buffer_recording_generations.find(
      command_buffer);
  if (found == state->command_buffer_states.end()
      || generation == state->command_buffer_recording_generations.end()
      || !found->second.recording_active
      || found->second.command_buffer != command_buffer
      || found->second.recording_generation == 0u
      || generation->second != found->second.recording_generation) {
    return false;
  }
  *local = found->second;
  return true;
}

template <typename Callback>
[[nodiscard]] inline bool UpdateCommandState(
    DeviceState* state,
    std::uint64_t command_buffer,
    Callback&& callback) {
  if (state == nullptr || command_buffer == 0u) return false;
  const std::scoped_lock lock(state->recording_mutex);
  const auto found = state->command_buffer_states.find(command_buffer);
  const auto generation = state->command_buffer_recording_generations.find(
      command_buffer);
  if (found == state->command_buffer_states.end()
      || generation == state->command_buffer_recording_generations.end()
      || !found->second.recording_active
      || found->second.command_buffer != command_buffer
      || found->second.recording_generation == 0u
      || generation->second != found->second.recording_generation) {
    return false;
  }
  std::forward<Callback>(callback)(found->second);
  return true;
}

inline void InvalidateRecording(
    std::uint64_t command_buffer,
    ThreadCommandState* local) {
  if (local == nullptr) return;
  *local = {.command_buffer = command_buffer};
}

inline void RecordGraphicsPipeline(
    std::uint64_t command_buffer,
    VkPipeline pipeline,
    ThreadCommandState* local) {
  if (local == nullptr || !local->recording_active
      || local->command_buffer != command_buffer) {
    return;
  }
  local->pipeline = pipeline;
}

[[nodiscard]] inline bool RecordTemporalDescriptorBind(
    std::uint64_t command_buffer,
    VkPipelineLayout layout,
    std::uint32_t first_set,
    std::uint32_t descriptor_set_count,
    const VkDescriptorSet* descriptor_sets,
    std::uint32_t dynamic_offset_count,
    const std::uint32_t* dynamic_offsets,
    ThreadCommandState* local) {
  if (local == nullptr || first_set != 0u) return false;
  if (!local->recording_active
      || local->command_buffer != command_buffer) {
    return false;
  }
  local->pipeline_layout = VK_NULL_HANDLE;
  local->descriptor_set = VK_NULL_HANDLE;
  local->dynamic_offsets = {};
  local->dynamic_offset_count = 0u;
  local->descriptor_bound_after_begin = false;
  local->push_descriptors_bound_after_begin = false;
  if (descriptor_set_count < 1u || descriptor_sets == nullptr
      || dynamic_offset_count < local->dynamic_offsets.size()
      || dynamic_offsets == nullptr) {
    return false;
  }
  local->pipeline_layout = layout;
  local->descriptor_set = descriptor_sets[0u];
  local->dynamic_offset_count = static_cast<std::uint32_t>(
      local->dynamic_offsets.size());
  std::copy_n(
      dynamic_offsets,
      local->dynamic_offsets.size(),
      local->dynamic_offsets.begin());
  local->descriptor_bound_after_begin = true;
  return true;
}

[[nodiscard]] inline bool CopyMappedRange(
    const BufferMemoryBinding& binding,
    const MappedMemory& mapped,
    std::uint64_t effective_offset,
    std::size_t size,
    void* destination) {
  if (binding.memory == VK_NULL_HANDLE || mapped.pointer == nullptr
      || destination == nullptr || size == 0u
      || effective_offset
             > std::numeric_limits<VkDeviceSize>::max() - binding.offset) {
    return false;
  }
  const auto absolute_offset = binding.offset + effective_offset;
  if (absolute_offset < mapped.offset) return false;
  const auto relative_offset = absolute_offset - mapped.offset;
  const auto mapped_size = mapped.size == VK_WHOLE_SIZE
                               ? std::numeric_limits<VkDeviceSize>::max()
                               : mapped.size;
  if (relative_offset > mapped_size
      || size > mapped_size - relative_offset
      || relative_offset > std::numeric_limits<std::size_t>::max()) {
    return false;
  }
  std::memcpy(
      destination,
      static_cast<const std::uint8_t*>(mapped.pointer)
          + static_cast<std::size_t>(relative_offset),
      size);
  return true;
}

[[nodiscard]] inline bool GetCommandRecordingMetadata(
    std::uint64_t command_buffer,
    std::uint64_t expected_pipeline,
    std::uint64_t expected_pipeline_layout,
    CommandRecordingMetadata* metadata) {
  if (metadata == nullptr) return false;
  *metadata = {};
  static std::atomic<std::uint32_t> recording_failure_traces = 0u;
  const auto trace_failure = [&](const char* reason,
                                 const ThreadCommandState* captured) {
    const auto index = recording_failure_traces.fetch_add(
        1u, std::memory_order_acq_rel);
    if (index >= 24u) return;
    reshade::log::message(
        reshade::log::level::warning,
        std::format(
            "DOOM 2016 Effects recording gate miss sample={} reason={} command_buffer=0x{:016X} expected_pipeline=0x{:016X} expected_layout=0x{:016X} active={} descriptor_bound={} push_bound={} pipeline=0x{:016X} layout=0x{:016X} set=0x{:016X} offsets={} generation={}",
            index,
            reason,
            command_buffer,
            expected_pipeline,
            expected_pipeline_layout,
            captured != nullptr && captured->recording_active,
            captured != nullptr && captured->descriptor_bound_after_begin,
            captured != nullptr
                && captured->push_descriptors_bound_after_begin,
            captured != nullptr ? ToOpaque(captured->pipeline) : 0u,
            captured != nullptr ? ToOpaque(captured->pipeline_layout) : 0u,
            captured != nullptr ? ToOpaque(captured->descriptor_set) : 0u,
            captured != nullptr ? captured->dynamic_offset_count : 0u,
            captured != nullptr ? captured->recording_generation : 0u)
            .c_str());
  };
  const auto native = FromOpaque<VkCommandBuffer>(command_buffer);
  auto* state = FindDeviceFast(native);
  if (state == nullptr) {
    trace_failure("device", nullptr);
    return false;
  }
  ThreadCommandState captured = {};
  {
    const std::scoped_lock lock(state->recording_mutex);
    const auto found = state->command_buffer_states.find(command_buffer);
    const auto generation = state->command_buffer_recording_generations.find(
        command_buffer);
    if (found == state->command_buffer_states.end()
        || generation == state->command_buffer_recording_generations.end()
        || generation->second != found->second.recording_generation) {
      trace_failure(
          found == state->command_buffer_states.end() ? "state" : "generation",
          found == state->command_buffer_states.end() ? nullptr : &found->second);
      return false;
    }
    captured = found->second;
  }
  if (captured.pipeline == VK_NULL_HANDLE && expected_pipeline != 0u) {
    captured.pipeline = FromOpaque<VkPipeline>(expected_pipeline);
  }
  if (captured.pipeline_layout == VK_NULL_HANDLE
      && expected_pipeline_layout != 0u) {
    captured.pipeline_layout = FromOpaque<VkPipelineLayout>(
        expected_pipeline_layout);
  }
  const bool allocated_descriptors_ready =
      captured.descriptor_bound_after_begin
      && captured.descriptor_set != VK_NULL_HANDLE
      && captured.dynamic_offset_count == captured.dynamic_offsets.size();
  const bool push_descriptors_ready =
      captured.push_descriptors_bound_after_begin
      && captured.descriptor_set == VK_NULL_HANDLE
      && captured.dynamic_offset_count == 0u;
  if (!captured.recording_active
      || captured.command_buffer != command_buffer
      || captured.pipeline == VK_NULL_HANDLE
      || captured.pipeline_layout == VK_NULL_HANDLE
      || (!allocated_descriptors_ready && !push_descriptors_ready)
      || (expected_pipeline != 0u
          && ToOpaque(captured.pipeline) != expected_pipeline)
      || (expected_pipeline_layout != 0u
          && ToOpaque(captured.pipeline_layout) != expected_pipeline_layout)) {
    trace_failure("contract", &captured);
    return false;
  }
  *metadata = {
      .command_buffer = command_buffer,
      .pipeline = ToOpaque(captured.pipeline),
      .pipeline_layout = ToOpaque(captured.pipeline_layout),
      .descriptor_set = ToOpaque(captured.descriptor_set),
      .recording_generation = captured.recording_generation,
      .begin_flags = captured.begin_flags,
      .dynamic_offset_count = captured.dynamic_offset_count,
      .dynamic_offsets = captured.dynamic_offsets,
  };
  return true;
}

[[nodiscard]] inline bool GetCommandRecordingIdentity(
    std::uint64_t command_buffer,
    CommandRecordingMetadata* metadata) {
  if (command_buffer == 0u || metadata == nullptr) return false;
  *metadata = {};
  auto* state = FindDeviceFast(FromOpaque<VkCommandBuffer>(command_buffer));
  if (state == nullptr) return false;
  const std::scoped_lock lock(state->recording_mutex);
  const auto found = state->command_buffer_states.find(command_buffer);
  const auto generation = state->command_buffer_recording_generations.find(
      command_buffer);
  if (found == state->command_buffer_states.end()
      || generation == state->command_buffer_recording_generations.end()
      || !found->second.recording_active
      || generation->second != found->second.recording_generation) {
    return false;
  }
  metadata->command_buffer = command_buffer;
  metadata->recording_generation = found->second.recording_generation;
  metadata->begin_flags = found->second.begin_flags;
  return true;
}

[[nodiscard]] inline bool CaptureRawDescriptorSetSnapshot(
    DeviceState* state,
    std::uint64_t descriptor_set,
    RawDescriptorSetSnapshot* snapshot) {
  if (state == nullptr || descriptor_set == 0u || snapshot == nullptr) {
    return false;
  }
  *snapshot = {};
  const std::shared_lock lock(state->descriptor_mutex);
  const auto set = state->descriptor_sets.find(descriptor_set);
  if (set == state->descriptor_sets.end()) return false;
  bool complete = true;
  for (std::uint32_t binding = 0u;
       binding < snapshot->bindings.size();
       ++binding) {
    const auto descriptor = set->second.find(DescriptorKey(binding, 0u));
    if (descriptor == set->second.end() || !descriptor->second.valid) {
      complete = false;
      continue;
    }
    snapshot->bindings[binding] = descriptor->second;
    if (binding < 2u) {
      complete &= descriptor->second.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                  || descriptor->second.type
                         == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    } else {
      complete &= descriptor->second.type
                  == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
  }
  snapshot->update_generation = state->descriptor_update_generation;
  snapshot->complete = complete;
  return complete;
}

[[nodiscard]] inline bool GetRawDescriptorSetSnapshot(
    std::uint64_t command_buffer,
    std::uint64_t descriptor_set,
    RawDescriptorSetSnapshot* snapshot) {
  if (command_buffer == 0u) return false;
  auto* state = FindDeviceFast(FromOpaque<VkCommandBuffer>(command_buffer));
  if (state == nullptr || snapshot == nullptr) return false;
  if (descriptor_set != 0u) {
    return CaptureRawDescriptorSetSnapshot(state, descriptor_set, snapshot);
  }
  const std::shared_lock lock(state->descriptor_mutex);
  const auto found = state->command_buffer_push_descriptors.find(
      command_buffer);
  if (found == state->command_buffer_push_descriptors.end()) return false;
  *snapshot = found->second;
  return snapshot->complete;
}

[[nodiscard]] inline bool RegisterSubmissionTemporalProbe(
    std::uint64_t command_buffer,
    std::uint64_t observation_serial,
    const CommandRecordingMetadata& recording,
    const RawDescriptorSetSnapshot& descriptors) {
  if (command_buffer == 0u || observation_serial == 0u
      || recording.command_buffer != command_buffer
      || recording.recording_generation == 0u
      || (recording.dynamic_offset_count != 0u
          && recording.dynamic_offset_count != 2u)
      || !descriptors.complete) {
    return false;
  }
  auto* state = FindDeviceFast(FromOpaque<VkCommandBuffer>(command_buffer));
  if (state == nullptr) return false;
  const std::scoped_lock lock(state->recording_mutex);
  const auto current = state->command_buffer_recording_generations.find(
      command_buffer);
  if (current == state->command_buffer_recording_generations.end()
      || current->second != recording.recording_generation) {
    return false;
  }
  state->submission_temporal_probes[command_buffer] = {
      .observation_serial = observation_serial,
      .recording_generation = recording.recording_generation,
      .high_frequency = descriptors.bindings[0u],
      .low_frequency = descriptors.bindings[1u],
      .dynamic_offsets = recording.dynamic_offsets,
  };
  return true;
}

[[nodiscard]] inline bool MarkTemporalRenderPassPending(
    std::uint64_t command_buffer,
    std::uint64_t observation_serial,
    std::uint64_t recording_generation) {
  if (command_buffer == 0u || observation_serial == 0u
      || recording_generation == 0u) {
    return false;
  }
  auto* state = FindDeviceFast(FromOpaque<VkCommandBuffer>(command_buffer));
  if (state == nullptr) return false;
  const std::scoped_lock lock(state->recording_mutex);
  const auto current = state->command_buffer_recording_generations.find(
      command_buffer);
  if (current == state->command_buffer_recording_generations.end()
      || current->second != recording_generation) {
    return false;
  }
  state->temporal_render_pass_boundaries[command_buffer] = {
      .command_buffer = command_buffer,
      .observation_serial = observation_serial,
      .recording_generation = recording_generation,
      .later_subpass = false,
  };
  return true;
}

[[nodiscard]] inline bool ReadMappedBuffer(
    std::uint64_t device_handle,
    std::uint64_t buffer_handle,
    std::uint64_t effective_offset,
    std::size_t size,
    void* destination) {
  if (device_handle == 0u || buffer_handle == 0u || size == 0u
      || destination == nullptr) {
    return false;
  }
  auto* state = FindDeviceFast(FromOpaque<VkDevice>(device_handle));
  if (state == nullptr) return false;
  const std::shared_lock lock(state->mapped_buffer_mutex);
  const auto binding = state->buffer_bindings.find(buffer_handle);
  if (binding == state->buffer_bindings.end()
      || binding->second.memory == VK_NULL_HANDLE) {
    return false;
  }
  const auto mapped = state->mapped_memories.find(
      ToOpaque(binding->second.memory));
  if (mapped == state->mapped_memories.end()
      || mapped->second.pointer == nullptr) {
    return false;
  }
  return CopyMappedRange(
      binding->second,
      mapped->second,
      effective_offset,
      size,
      destination);
}

[[nodiscard]] inline bool CaptureSubmittedTemporalPayload(
    DeviceState* state,
    VkCommandBuffer command_buffer,
    SubmittedTemporalPayload* payload) {
  if (state == nullptr || command_buffer == VK_NULL_HANDLE
      || payload == nullptr) {
    return false;
  }
  SubmissionTemporalProbe probe = {};
  {
    const std::scoped_lock lock(state->recording_mutex);
    const auto key = ToOpaque(command_buffer);
    const auto found = state->submission_temporal_probes.find(key);
    const auto generation =
        state->command_buffer_recording_generations.find(key);
    if (found == state->submission_temporal_probes.end()
        || generation == state->command_buffer_recording_generations.end()
        || generation->second != found->second.recording_generation) {
      return false;
    }
    probe = found->second;
  }
  const auto effective_offset = [](
                                    const RawDescriptor& descriptor,
                                    std::uint32_t dynamic_offset,
                                    std::uint64_t* offset) {
    if (offset == nullptr || !descriptor.valid
        || descriptor.buffer.buffer == VK_NULL_HANDLE
        || (descriptor.type != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
            && descriptor.type
                   != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC)
        || (descriptor.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
            && dynamic_offset != 0u)
        || dynamic_offset
               > std::numeric_limits<std::uint64_t>::max()
                     - descriptor.buffer.offset) {
      return false;
    }
    *offset = descriptor.buffer.offset + dynamic_offset;
    return true;
  };
  std::uint64_t high_offset = 0u;
  std::uint64_t low_offset = 0u;
  if (!effective_offset(
          probe.high_frequency, probe.dynamic_offsets[0u], &high_offset)
      || !effective_offset(
          probe.low_frequency, probe.dynamic_offsets[1u], &low_offset)
      || (probe.high_frequency.buffer.range != VK_WHOLE_SIZE
          && probe.high_frequency.buffer.range
                 < supported_build::kHighFrequencyUboSize)
      || (probe.low_frequency.buffer.range != VK_WHOLE_SIZE
          && probe.low_frequency.buffer.range
                 < supported_build::kLowFrequencyUboSize)) {
    return false;
  }
  SubmittedTemporalPayload captured = {
      .observation_serial = probe.observation_serial,
      .recording_generation = probe.recording_generation,
      .command_buffer = ToOpaque(command_buffer),
      .dynamic_offsets = probe.dynamic_offsets,
  };
  if (!ReadMappedBuffer(
          ToOpaque(state->device),
          ToOpaque(probe.high_frequency.buffer.buffer),
          high_offset,
          captured.high_frequency.size(),
          captured.high_frequency.data())
      || !ReadMappedBuffer(
          ToOpaque(state->device),
          ToOpaque(probe.low_frequency.buffer.buffer),
          low_offset,
          captured.low_frequency.size(),
          captured.low_frequency.data())) {
    return false;
  }
  *payload = captured;
  return true;
}

[[nodiscard]] inline bool CaptureSubmittedTemporalPayload(
    VkCommandBuffer command_buffer,
    SubmittedTemporalPayload* payload) {
  return CaptureSubmittedTemporalPayload(
      FindDeviceFast(command_buffer), command_buffer, payload);
}

VKAPI_ATTR void VKAPI_CALL LayerGetDeviceQueue(
    VkDevice device,
    std::uint32_t queue_family_index,
    std::uint32_t queue_index,
    VkQueue* queue) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr || state->next_get_device_queue == nullptr) return;
  state->next_get_device_queue(
      device, queue_family_index, queue_index, queue);
  if (queue != nullptr && *queue != VK_NULL_HANDLE) {
    const std::scoped_lock lock(state->queue_mutex);
    state->queue_families[ToOpaque(*queue)] = queue_family_index;
    if (state->primary_queue == VK_NULL_HANDLE) state->primary_queue = *queue;
  }
}

VKAPI_ATTR void VKAPI_CALL LayerGetDeviceQueue2(
    VkDevice device,
    const VkDeviceQueueInfo2* queue_info,
    VkQueue* queue) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr || state->next_get_device_queue2 == nullptr) return;
  state->next_get_device_queue2(device, queue_info, queue);
  if (queue_info != nullptr && queue != nullptr && *queue != VK_NULL_HANDLE) {
    const std::scoped_lock lock(state->queue_mutex);
    state->queue_families[ToOpaque(*queue)] = queue_info->queueFamilyIndex;
    if (state->primary_queue == VK_NULL_HANDLE) state->primary_queue = *queue;
  }
}

inline void MarkTemporalLaterSubpass(
    DeviceState* state,
    VkCommandBuffer command_buffer) {
  if (state == nullptr || command_buffer == VK_NULL_HANDLE) return;
  const std::scoped_lock lock(state->recording_mutex);
  const auto found = state->temporal_render_pass_boundaries.find(
      ToOpaque(command_buffer));
  if (found != state->temporal_render_pass_boundaries.end()) {
    found->second.later_subpass = true;
  }
}

inline void NotifyTemporalRenderPassEnded(
    DeviceState* state,
    VkCommandBuffer command_buffer) {
  if (state == nullptr || command_buffer == VK_NULL_HANDLE) return;
  TemporalRenderPassBoundary boundary = {};
  {
    const std::scoped_lock lock(state->recording_mutex);
    const auto found = state->temporal_render_pass_boundaries.find(
        ToOpaque(command_buffer));
    if (found == state->temporal_render_pass_boundaries.end()) return;
    boundary = found->second;
    state->temporal_render_pass_boundaries.erase(found);
  }
  TemporalRenderPassEndCallback callback = nullptr;
  void* callback_data = nullptr;
  {
    const std::scoped_lock lock(render_pass_callback_mutex);
    callback = render_pass_end_callback;
    callback_data = render_pass_end_callback_data;
  }
  if (callback != nullptr) callback(boundary, callback_data);
}

VKAPI_ATTR void VKAPI_CALL LayerCmdNextSubpass(
    VkCommandBuffer command_buffer,
    VkSubpassContents contents) {
  auto* state = FindDeviceFast(command_buffer);
  if (state == nullptr || state->next_cmd_next_subpass == nullptr) return;
  state->next_cmd_next_subpass(command_buffer, contents);
  MarkTemporalLaterSubpass(state, command_buffer);
}

VKAPI_ATTR void VKAPI_CALL LayerCmdEndRenderPass(
    VkCommandBuffer command_buffer) {
  auto* state = FindDeviceFast(command_buffer);
  if (state == nullptr || state->next_cmd_end_render_pass == nullptr) return;
  state->next_cmd_end_render_pass(command_buffer);
  NotifyTemporalRenderPassEnded(state, command_buffer);
}

VKAPI_ATTR void VKAPI_CALL LayerCmdNextSubpass2(
    VkCommandBuffer command_buffer,
    const VkSubpassBeginInfo* begin_info,
    const VkSubpassEndInfo* end_info) {
  auto* state = FindDeviceFast(command_buffer);
  if (state == nullptr || state->next_cmd_next_subpass2 == nullptr) return;
  state->next_cmd_next_subpass2(command_buffer, begin_info, end_info);
  MarkTemporalLaterSubpass(state, command_buffer);
}

VKAPI_ATTR void VKAPI_CALL LayerCmdEndRenderPass2(
    VkCommandBuffer command_buffer,
    const VkSubpassEndInfo* end_info) {
  auto* state = FindDeviceFast(command_buffer);
  if (state == nullptr || state->next_cmd_end_render_pass2 == nullptr) return;
  state->next_cmd_end_render_pass2(command_buffer, end_info);
  NotifyTemporalRenderPassEnded(state, command_buffer);
}

VKAPI_ATTR VkResult VKAPI_CALL LayerBeginCommandBuffer(
    VkCommandBuffer command_buffer,
    const VkCommandBufferBeginInfo* begin_info) {
  auto* state = FindDeviceFast(command_buffer);
  if (state == nullptr || state->next_begin_command_buffer == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const auto result =
      state->next_begin_command_buffer(command_buffer, begin_info);
  auto& local = GetThreadCommandStates()[ToOpaque(command_buffer)];
  if (result == VK_SUCCESS) {
    (void)BeginRecording(
        state,
        ToOpaque(command_buffer),
        begin_info != nullptr ? begin_info->flags : 0u,
        &local);
  } else {
    InvalidateRecording(ToOpaque(command_buffer), &local);
    const std::scoped_lock lock(state->recording_mutex);
    state->command_buffer_states.erase(ToOpaque(command_buffer));
  }
  return result;
}

VKAPI_ATTR void VKAPI_CALL LayerCmdBindDescriptorSets(
    VkCommandBuffer command_buffer,
    VkPipelineBindPoint pipeline_bind_point,
    VkPipelineLayout layout,
    std::uint32_t first_set,
    std::uint32_t descriptor_set_count,
    const VkDescriptorSet* descriptor_sets,
    std::uint32_t dynamic_offset_count,
    const std::uint32_t* dynamic_offsets) {
  auto* state = FindDeviceFast(command_buffer);
  auto trampoline = direct_descriptor_hooks_attached.load(
                        std::memory_order_acquire)
                        ? direct_cmd_bind_descriptor_sets
                        : (state != nullptr
                               ? state->next_cmd_bind_descriptor_sets
                               : nullptr);
  if (state == nullptr || trampoline == nullptr) {
    return;
  }
  trampoline(
      command_buffer,
      pipeline_bind_point,
      layout,
      first_set,
      descriptor_set_count,
      descriptor_sets,
      dynamic_offset_count,
      dynamic_offsets);
  if (pipeline_bind_point != VK_PIPELINE_BIND_POINT_GRAPHICS) {
    return;
  }
  (void)UpdateCommandState(
      state,
      ToOpaque(command_buffer),
      [&](ThreadCommandState& recording) {
        (void)RecordTemporalDescriptorBind(
            ToOpaque(command_buffer),
            layout,
            first_set,
            descriptor_set_count,
            descriptor_sets,
            dynamic_offset_count,
            dynamic_offsets,
            &recording);
      });
}

VKAPI_ATTR void VKAPI_CALL LayerCmdBindPipeline(
    VkCommandBuffer command_buffer,
    VkPipelineBindPoint pipeline_bind_point,
    VkPipeline pipeline) {
  auto* state = FindDeviceFast(command_buffer);
  if (state == nullptr || state->next_cmd_bind_pipeline == nullptr) return;
  state->next_cmd_bind_pipeline(command_buffer, pipeline_bind_point, pipeline);
  if (pipeline_bind_point != VK_PIPELINE_BIND_POINT_GRAPHICS) return;
  (void)UpdateCommandState(
      state,
      ToOpaque(command_buffer),
      [&](ThreadCommandState& recording) {
        RecordGraphicsPipeline(
            ToOpaque(command_buffer), pipeline, &recording);
      });
}

[[nodiscard]] inline RawDescriptor MakeRawDescriptor(
    VkDescriptorType type,
    const VkDescriptorBufferInfo* buffer,
    const VkDescriptorImageInfo* image) {
  RawDescriptor descriptor = {.type = type};
  switch (type) {
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
      if (buffer != nullptr) {
        descriptor.buffer = *buffer;
        descriptor.valid = descriptor.buffer.buffer != VK_NULL_HANDLE;
      }
      break;
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
    case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
      if (image != nullptr) {
        descriptor.image = *image;
        descriptor.valid = descriptor.image.imageView != VK_NULL_HANDLE;
      }
      break;
    default:
      break;
  }
  return descriptor;
}

inline void StoreRawDescriptor(
    DeviceState* state,
    VkDescriptorSet descriptor_set,
    std::uint32_t binding,
    std::uint32_t array_element,
    RawDescriptor descriptor,
    std::uint64_t update_generation) {
  if (state == nullptr || descriptor_set == VK_NULL_HANDLE
      || binding >= 7u || array_element != 0u
      || update_generation == 0u) {
    return;
  }
  descriptor.update_generation = update_generation;
  state->descriptor_sets[ToOpaque(descriptor_set)][DescriptorKey(
      binding,
      array_element)] = descriptor;
}

[[nodiscard]] inline std::uint64_t AdvanceDescriptorGeneration(
    DeviceState* state) {
  if (state == nullptr) return 0u;
  ++state->descriptor_update_generation;
  if (state->descriptor_update_generation == 0u) {
    ++state->descriptor_update_generation;
  }
  return state->descriptor_update_generation;
}

VKAPI_ATTR void VKAPI_CALL LayerCmdPushDescriptorSetKHR(
    VkCommandBuffer command_buffer,
    VkPipelineBindPoint pipeline_bind_point,
    VkPipelineLayout layout,
    std::uint32_t set,
    std::uint32_t descriptor_write_count,
    const VkWriteDescriptorSet* descriptor_writes) {
  auto* state = FindDeviceFast(command_buffer);
  if (state == nullptr || state->next_cmd_push_descriptor_set == nullptr) {
    return;
  }
  state->next_cmd_push_descriptor_set(
      command_buffer,
      pipeline_bind_point,
      layout,
      set,
      descriptor_write_count,
      descriptor_writes);
  if (pipeline_bind_point != VK_PIPELINE_BIND_POINT_GRAPHICS || set != 0u
      || descriptor_write_count == 0u || descriptor_writes == nullptr) {
    return;
  }

  bool complete = false;
  {
    const std::unique_lock lock(state->descriptor_mutex);
    auto& snapshot = state->command_buffer_push_descriptors[
        ToOpaque(command_buffer)];
    const auto generation = AdvanceDescriptorGeneration(state);
    for (std::uint32_t write_index = 0u;
         write_index < descriptor_write_count;
         ++write_index) {
      const auto& write = descriptor_writes[write_index];
      for (std::uint32_t descriptor_index = 0u;
           descriptor_index < write.descriptorCount;
           ++descriptor_index) {
        const auto binding = write.dstBinding + descriptor_index;
        if (binding >= snapshot.bindings.size()
            || write.dstArrayElement != 0u) {
          continue;
        }
        const VkDescriptorBufferInfo* buffer =
            write.pBufferInfo != nullptr
                ? &write.pBufferInfo[descriptor_index]
                : nullptr;
        const VkDescriptorImageInfo* image =
            write.pImageInfo != nullptr
                ? &write.pImageInfo[descriptor_index]
                : nullptr;
        auto descriptor = MakeRawDescriptor(
            write.descriptorType, buffer, image);
        descriptor.update_generation = generation;
        snapshot.bindings[binding] = descriptor;
      }
    }
    snapshot.update_generation = generation;
    complete = true;
    for (std::uint32_t binding = 0u;
         binding < snapshot.bindings.size();
         ++binding) {
      const auto& descriptor = snapshot.bindings[binding];
      complete &= descriptor.valid;
      if (binding < 2u) {
        complete &= descriptor.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                    || descriptor.type
                           == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
      } else {
        complete &= descriptor.type
                    == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      }
    }
    snapshot.complete = complete;
  }
  (void)UpdateCommandState(
      state,
      ToOpaque(command_buffer),
      [&](ThreadCommandState& recording) {
        recording.pipeline_layout = layout;
        recording.descriptor_set = VK_NULL_HANDLE;
        recording.dynamic_offsets = {};
        recording.dynamic_offset_count = 0u;
        recording.descriptor_bound_after_begin = false;
        recording.push_descriptors_bound_after_begin = complete;
      });
}

VKAPI_ATTR void VKAPI_CALL LayerUpdateDescriptorSets(
    VkDevice device,
    std::uint32_t descriptor_write_count,
    const VkWriteDescriptorSet* descriptor_writes,
    std::uint32_t descriptor_copy_count,
    const VkCopyDescriptorSet* descriptor_copies) {
  auto* state = FindDeviceFast(device);
  auto trampoline = direct_descriptor_hooks_attached.load(
                        std::memory_order_acquire)
                        ? direct_update_descriptor_sets
                        : (state != nullptr
                               ? state->next_update_descriptor_sets
                               : nullptr);
  if (state == nullptr || trampoline == nullptr) {
    return;
  }
  trampoline(
      device,
      descriptor_write_count,
      descriptor_writes,
      descriptor_copy_count,
      descriptor_copies);
  const std::unique_lock lock(state->descriptor_mutex);
  const auto update_generation = AdvanceDescriptorGeneration(state);
  for (std::uint32_t write_index = 0u;
       write_index < descriptor_write_count;
       ++write_index) {
    const auto& write = descriptor_writes[write_index];
    if (write.dstSet == VK_NULL_HANDLE || write.descriptorCount == 0u) {
      continue;
    }
    for (std::uint32_t index = 0u; index < write.descriptorCount; ++index) {
      const auto buffer = write.pBufferInfo != nullptr
                              ? &write.pBufferInfo[index]
                              : nullptr;
      const auto image = write.pImageInfo != nullptr
                             ? &write.pImageInfo[index]
                             : nullptr;
      StoreRawDescriptor(
          state,
          write.dstSet,
          write.dstBinding,
          write.dstArrayElement + index,
          MakeRawDescriptor(write.descriptorType, buffer, image),
          update_generation);
    }
  }
  for (std::uint32_t copy_index = 0u;
       copy_index < descriptor_copy_count;
       ++copy_index) {
    const auto& copy = descriptor_copies[copy_index];
    for (std::uint32_t index = 0u; index < copy.descriptorCount; ++index) {
      RawDescriptor descriptor = {};
      const auto source_set = state->descriptor_sets.find(
          ToOpaque(copy.srcSet));
      if (source_set != state->descriptor_sets.end()) {
        const auto source = source_set->second.find(DescriptorKey(
            copy.srcBinding,
            copy.srcArrayElement + index));
        if (source != source_set->second.end()) descriptor = source->second;
      }
      StoreRawDescriptor(
          state,
          copy.dstSet,
          copy.dstBinding,
          copy.dstArrayElement + index,
          descriptor,
          update_generation);
    }
  }
}

VKAPI_ATTR VkResult VKAPI_CALL LayerAllocateDescriptorSets(
    VkDevice device,
    const VkDescriptorSetAllocateInfo* allocate_info,
    VkDescriptorSet* descriptor_sets) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr || state->next_allocate_descriptor_sets == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const auto result = state->next_allocate_descriptor_sets(
      device,
      allocate_info,
      descriptor_sets);
  if (result == VK_SUCCESS && allocate_info != nullptr
      && descriptor_sets != nullptr) {
    const std::unique_lock lock(state->descriptor_mutex);
    for (std::uint32_t index = 0u;
         index < allocate_info->descriptorSetCount;
         ++index) {
      const auto key = ToOpaque(descriptor_sets[index]);
      state->descriptor_sets.erase(key);
      state->descriptor_set_pools[key] = allocate_info->descriptorPool;
    }
    (void)AdvanceDescriptorGeneration(state);
  }
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL LayerFreeDescriptorSets(
    VkDevice device,
    VkDescriptorPool descriptor_pool,
    std::uint32_t descriptor_set_count,
    const VkDescriptorSet* descriptor_sets) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr || state->next_free_descriptor_sets == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const auto result = state->next_free_descriptor_sets(
      device,
      descriptor_pool,
      descriptor_set_count,
      descriptor_sets);
  if (result == VK_SUCCESS && descriptor_sets != nullptr) {
    const std::unique_lock lock(state->descriptor_mutex);
    for (std::uint32_t index = 0u;
         index < descriptor_set_count;
         ++index) {
      const auto key = ToOpaque(descriptor_sets[index]);
      state->descriptor_sets.erase(key);
      state->descriptor_set_pools.erase(key);
    }
    (void)AdvanceDescriptorGeneration(state);
  }
  return result;
}

inline void EraseDescriptorPoolState(
    DeviceState* state,
    VkDescriptorPool descriptor_pool) {
  if (state == nullptr || descriptor_pool == VK_NULL_HANDLE) return;
  for (auto entry = state->descriptor_set_pools.begin();
       entry != state->descriptor_set_pools.end();) {
    if (entry->second != descriptor_pool) {
      ++entry;
      continue;
    }
    state->descriptor_sets.erase(entry->first);
    entry = state->descriptor_set_pools.erase(entry);
  }
  (void)AdvanceDescriptorGeneration(state);
}

VKAPI_ATTR VkResult VKAPI_CALL LayerResetDescriptorPool(
    VkDevice device,
    VkDescriptorPool descriptor_pool,
    VkDescriptorPoolResetFlags flags) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr || state->next_reset_descriptor_pool == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const auto result =
      state->next_reset_descriptor_pool(device, descriptor_pool, flags);
  if (result == VK_SUCCESS) {
    const std::unique_lock lock(state->descriptor_mutex);
    EraseDescriptorPoolState(state, descriptor_pool);
  }
  return result;
}

VKAPI_ATTR void VKAPI_CALL LayerDestroyDescriptorPool(
    VkDevice device,
    VkDescriptorPool descriptor_pool,
    const VkAllocationCallbacks* allocator) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr) return;
  if (state->next_destroy_descriptor_pool != nullptr) {
    state->next_destroy_descriptor_pool(device, descriptor_pool, allocator);
  }
  const std::unique_lock lock(state->descriptor_mutex);
  EraseDescriptorPoolState(state, descriptor_pool);
}

VKAPI_ATTR VkResult VKAPI_CALL LayerCreateDescriptorUpdateTemplate(
    VkDevice device,
    const VkDescriptorUpdateTemplateCreateInfo* create_info,
    const VkAllocationCallbacks* allocator,
    VkDescriptorUpdateTemplate* descriptor_update_template) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr
      || state->next_create_descriptor_update_template == nullptr) {
    return VK_ERROR_EXTENSION_NOT_PRESENT;
  }
  const auto result = state->next_create_descriptor_update_template(
      device,
      create_info,
      allocator,
      descriptor_update_template);
  if (result == VK_SUCCESS && create_info != nullptr
      && descriptor_update_template != nullptr
      && create_info->templateType
             == VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET) {
    DescriptorUpdateTemplateState template_state;
    if (create_info->descriptorUpdateEntryCount != 0u) {
      template_state.entries.assign(
          create_info->pDescriptorUpdateEntries,
          create_info->pDescriptorUpdateEntries
              + create_info->descriptorUpdateEntryCount);
    }
    const std::unique_lock lock(state->descriptor_mutex);
    state->descriptor_update_templates[ToOpaque(*descriptor_update_template)] = std::move(template_state);
  }
  return result;
}

VKAPI_ATTR void VKAPI_CALL LayerDestroyDescriptorUpdateTemplate(
    VkDevice device,
    VkDescriptorUpdateTemplate descriptor_update_template,
    const VkAllocationCallbacks* allocator) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr) return;
  {
    const std::unique_lock lock(state->descriptor_mutex);
    state->descriptor_update_templates.erase(
        ToOpaque(descriptor_update_template));
  }
  if (state->next_destroy_descriptor_update_template != nullptr) {
    state->next_destroy_descriptor_update_template(
        device,
        descriptor_update_template,
        allocator);
  }
}

VKAPI_ATTR void VKAPI_CALL LayerUpdateDescriptorSetWithTemplate(
    VkDevice device,
    VkDescriptorSet descriptor_set,
    VkDescriptorUpdateTemplate descriptor_update_template,
    const void* data) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr
      || state->next_update_descriptor_set_with_template == nullptr) {
    return;
  }
  state->next_update_descriptor_set_with_template(
      device,
      descriptor_set,
      descriptor_update_template,
      data);
  if (data == nullptr || descriptor_set == VK_NULL_HANDLE) return;
  const std::unique_lock lock(state->descriptor_mutex);
  const auto template_state = state->descriptor_update_templates.find(
      ToOpaque(descriptor_update_template));
  if (template_state == state->descriptor_update_templates.end()) return;
  const auto update_generation = AdvanceDescriptorGeneration(state);
  const auto* bytes = static_cast<const std::uint8_t*>(data);
  for (const auto& entry : template_state->second.entries) {
    for (std::uint32_t index = 0u; index < entry.descriptorCount; ++index) {
      const auto* item = bytes + entry.offset + entry.stride * index;
      const VkDescriptorBufferInfo* buffer = nullptr;
      const VkDescriptorImageInfo* image = nullptr;
      switch (entry.descriptorType) {
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
          buffer = reinterpret_cast<const VkDescriptorBufferInfo*>(item);
          break;
        case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
        case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
          image = reinterpret_cast<const VkDescriptorImageInfo*>(item);
          break;
        default:
          break;
      }
      StoreRawDescriptor(
          state,
          descriptor_set,
          entry.dstBinding,
          entry.dstArrayElement + index,
          MakeRawDescriptor(entry.descriptorType, buffer, image),
          update_generation);
    }
  }
}

VKAPI_ATTR VkResult VKAPI_CALL LayerBindBufferMemory(
    VkDevice device,
    VkBuffer buffer,
    VkDeviceMemory memory,
    VkDeviceSize memory_offset) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr || state->next_bind_buffer_memory == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const auto result = state->next_bind_buffer_memory(
      device, buffer, memory, memory_offset);
  if (result == VK_SUCCESS) {
    const std::unique_lock lock(state->mapped_buffer_mutex);
    state->buffer_bindings[ToOpaque(buffer)] = {
        .memory = memory,
        .offset = memory_offset,
    };
  }
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL LayerBindBufferMemory2(
    VkDevice device,
    std::uint32_t bind_info_count,
    const VkBindBufferMemoryInfo* bind_infos) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr || state->next_bind_buffer_memory2 == nullptr) {
    return VK_ERROR_EXTENSION_NOT_PRESENT;
  }
  const auto result = state->next_bind_buffer_memory2(
      device, bind_info_count, bind_infos);
  if (result == VK_SUCCESS && bind_infos != nullptr) {
    const std::unique_lock lock(state->mapped_buffer_mutex);
    for (std::uint32_t index = 0u; index < bind_info_count; ++index) {
      state->buffer_bindings[ToOpaque(bind_infos[index].buffer)] = {
          .memory = bind_infos[index].memory,
          .offset = bind_infos[index].memoryOffset,
      };
    }
  }
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL LayerMapMemory(
    VkDevice device,
    VkDeviceMemory memory,
    VkDeviceSize offset,
    VkDeviceSize size,
    VkMemoryMapFlags flags,
    void** data) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr || state->next_map_memory == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const auto result =
      state->next_map_memory(device, memory, offset, size, flags, data);
  if (result == VK_SUCCESS && data != nullptr && *data != nullptr) {
    const std::unique_lock lock(state->mapped_buffer_mutex);
    state->mapped_memories[ToOpaque(memory)] = {
        .pointer = *data,
        .offset = offset,
        .size = size,
    };
  }
  return result;
}

VKAPI_ATTR void VKAPI_CALL LayerUnmapMemory(
    VkDevice device,
    VkDeviceMemory memory) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr) return;
  {
    const std::unique_lock lock(state->mapped_buffer_mutex);
    state->mapped_memories.erase(ToOpaque(memory));
  }
  if (state->next_unmap_memory != nullptr) {
    state->next_unmap_memory(device, memory);
  }
}

VKAPI_ATTR void VKAPI_CALL LayerDestroyBuffer(
    VkDevice device,
    VkBuffer buffer,
    const VkAllocationCallbacks* allocator) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr) return;
  if (state->next_destroy_buffer != nullptr) {
    state->next_destroy_buffer(device, buffer, allocator);
  }
  const std::unique_lock lock(state->mapped_buffer_mutex);
  state->buffer_bindings.erase(ToOpaque(buffer));
}

VKAPI_ATTR void VKAPI_CALL LayerFreeMemory(
    VkDevice device,
    VkDeviceMemory memory,
    const VkAllocationCallbacks* allocator) {
  auto* state = FindDeviceFast(device);
  if (state == nullptr) return;
  {
    const std::unique_lock lock(state->mapped_buffer_mutex);
    state->mapped_memories.erase(ToOpaque(memory));
  }
  if (state->next_free_memory != nullptr) {
    state->next_free_memory(device, memory, allocator);
  }
}

[[nodiscard]] inline PFN_vkVoidFunction FindTrackedDeviceFunction(
    const char* name) {
  if (std::strcmp(name, "vkBeginCommandBuffer") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerBeginCommandBuffer);
  }
  if (std::strcmp(name, "vkGetDeviceQueue") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerGetDeviceQueue);
  }
  if (std::strcmp(name, "vkGetDeviceQueue2") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerGetDeviceQueue2);
  }
  if (std::strcmp(name, "vkCmdNextSubpass") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerCmdNextSubpass);
  }
  if (std::strcmp(name, "vkCmdEndRenderPass") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerCmdEndRenderPass);
  }
  if (std::strcmp(name, "vkCmdNextSubpass2") == 0
      || std::strcmp(name, "vkCmdNextSubpass2KHR") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerCmdNextSubpass2);
  }
  if (std::strcmp(name, "vkCmdEndRenderPass2") == 0
      || std::strcmp(name, "vkCmdEndRenderPass2KHR") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerCmdEndRenderPass2);
  }
  if (std::strcmp(name, "vkCmdBindDescriptorSets") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerCmdBindDescriptorSets);
  }
  if (std::strcmp(name, "vkCmdPushDescriptorSetKHR") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerCmdPushDescriptorSetKHR);
  }
  if (std::strcmp(name, "vkCmdBindPipeline") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerCmdBindPipeline);
  }
  if (std::strcmp(name, "vkUpdateDescriptorSets") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerUpdateDescriptorSets);
  }
  if (std::strcmp(name, "vkAllocateDescriptorSets") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerAllocateDescriptorSets);
  }
  if (std::strcmp(name, "vkFreeDescriptorSets") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerFreeDescriptorSets);
  }
  if (std::strcmp(name, "vkResetDescriptorPool") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerResetDescriptorPool);
  }
  if (std::strcmp(name, "vkDestroyDescriptorPool") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerDestroyDescriptorPool);
  }
  if (std::strcmp(name, "vkCreateDescriptorUpdateTemplate") == 0
      || std::strcmp(name, "vkCreateDescriptorUpdateTemplateKHR") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(
        &LayerCreateDescriptorUpdateTemplate);
  }
  if (std::strcmp(name, "vkDestroyDescriptorUpdateTemplate") == 0
      || std::strcmp(name, "vkDestroyDescriptorUpdateTemplateKHR") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(
        &LayerDestroyDescriptorUpdateTemplate);
  }
  if (std::strcmp(name, "vkUpdateDescriptorSetWithTemplate") == 0
      || std::strcmp(name, "vkUpdateDescriptorSetWithTemplateKHR") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(
        &LayerUpdateDescriptorSetWithTemplate);
  }
  if (std::strcmp(name, "vkBindBufferMemory") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerBindBufferMemory);
  }
  if (std::strcmp(name, "vkBindBufferMemory2") == 0
      || std::strcmp(name, "vkBindBufferMemory2KHR") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerBindBufferMemory2);
  }
  if (std::strcmp(name, "vkMapMemory") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerMapMemory);
  }
  if (std::strcmp(name, "vkUnmapMemory") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerUnmapMemory);
  }
  if (std::strcmp(name, "vkDestroyBuffer") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerDestroyBuffer);
  }
  if (std::strcmp(name, "vkFreeMemory") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&LayerFreeMemory);
  }
  return nullptr;
}

[[nodiscard]] inline bool HasTrackedDeviceDownstream(
    const DeviceState* state,
    const char* name) {
  if (state == nullptr || name == nullptr) return false;
  if (std::strcmp(name, "vkBeginCommandBuffer") == 0) {
    return state->next_begin_command_buffer != nullptr;
  }
  if (std::strcmp(name, "vkGetDeviceQueue") == 0) {
    return state->next_get_device_queue != nullptr;
  }
  if (std::strcmp(name, "vkGetDeviceQueue2") == 0) {
    return state->next_get_device_queue2 != nullptr;
  }
  if (std::strcmp(name, "vkCmdNextSubpass") == 0) {
    return state->next_cmd_next_subpass != nullptr;
  }
  if (std::strcmp(name, "vkCmdEndRenderPass") == 0) {
    return state->next_cmd_end_render_pass != nullptr;
  }
  if (std::strcmp(name, "vkCmdNextSubpass2") == 0
      || std::strcmp(name, "vkCmdNextSubpass2KHR") == 0) {
    return state->next_cmd_next_subpass2 != nullptr;
  }
  if (std::strcmp(name, "vkCmdEndRenderPass2") == 0
      || std::strcmp(name, "vkCmdEndRenderPass2KHR") == 0) {
    return state->next_cmd_end_render_pass2 != nullptr;
  }
  if (std::strcmp(name, "vkCmdBindDescriptorSets") == 0) {
    return state->next_cmd_bind_descriptor_sets != nullptr;
  }
  if (std::strcmp(name, "vkCmdPushDescriptorSetKHR") == 0) {
    return state->next_cmd_push_descriptor_set != nullptr;
  }
  if (std::strcmp(name, "vkCmdBindPipeline") == 0) {
    return state->next_cmd_bind_pipeline != nullptr;
  }
  if (std::strcmp(name, "vkUpdateDescriptorSets") == 0) {
    return state->next_update_descriptor_sets != nullptr;
  }
  if (std::strcmp(name, "vkAllocateDescriptorSets") == 0) {
    return state->next_allocate_descriptor_sets != nullptr;
  }
  if (std::strcmp(name, "vkFreeDescriptorSets") == 0) {
    return state->next_free_descriptor_sets != nullptr;
  }
  if (std::strcmp(name, "vkResetDescriptorPool") == 0) {
    return state->next_reset_descriptor_pool != nullptr;
  }
  if (std::strcmp(name, "vkDestroyDescriptorPool") == 0) {
    return state->next_destroy_descriptor_pool != nullptr;
  }
  if (std::strcmp(name, "vkCreateDescriptorUpdateTemplate") == 0
      || std::strcmp(name, "vkCreateDescriptorUpdateTemplateKHR") == 0) {
    return state->next_create_descriptor_update_template != nullptr;
  }
  if (std::strcmp(name, "vkDestroyDescriptorUpdateTemplate") == 0
      || std::strcmp(name, "vkDestroyDescriptorUpdateTemplateKHR") == 0) {
    return state->next_destroy_descriptor_update_template != nullptr;
  }
  if (std::strcmp(name, "vkUpdateDescriptorSetWithTemplate") == 0
      || std::strcmp(name, "vkUpdateDescriptorSetWithTemplateKHR") == 0) {
    return state->next_update_descriptor_set_with_template != nullptr;
  }
  if (std::strcmp(name, "vkBindBufferMemory") == 0) {
    return state->next_bind_buffer_memory != nullptr;
  }
  if (std::strcmp(name, "vkBindBufferMemory2") == 0
      || std::strcmp(name, "vkBindBufferMemory2KHR") == 0) {
    return state->next_bind_buffer_memory2 != nullptr;
  }
  if (std::strcmp(name, "vkMapMemory") == 0) {
    return state->next_map_memory != nullptr;
  }
  if (std::strcmp(name, "vkUnmapMemory") == 0) {
    return state->next_unmap_memory != nullptr;
  }
  if (std::strcmp(name, "vkDestroyBuffer") == 0) {
    return state->next_destroy_buffer != nullptr;
  }
  if (std::strcmp(name, "vkFreeMemory") == 0) {
    return state->next_free_memory != nullptr;
  }
  return false;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HookGetDeviceProcAddr(
    VkDevice device,
    const char* name);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HookGetInstanceProcAddr(
    VkInstance instance,
    const char* name);

[[nodiscard]] inline bool AttachDirectDescriptorHooks(
    DeviceState* state) {
  if (direct_descriptor_hooks_attached.load(std::memory_order_acquire)) {
    return true;
  }
  if (state == nullptr || state->next_cmd_bind_descriptor_sets == nullptr
      || state->next_update_descriptor_sets == nullptr) {
    return false;
  }
  direct_cmd_bind_descriptor_sets = state->next_cmd_bind_descriptor_sets;
  direct_update_descriptor_sets = state->next_update_descriptor_sets;
  if (DetourTransactionBegin() != NO_ERROR
      || DetourUpdateThread(GetCurrentThread()) != NO_ERROR
      || DetourAttach(
             reinterpret_cast<PVOID*>(&direct_cmd_bind_descriptor_sets),
             reinterpret_cast<PVOID>(&LayerCmdBindDescriptorSets))
             != NO_ERROR
      || DetourAttach(
             reinterpret_cast<PVOID*>(&direct_update_descriptor_sets),
             reinterpret_cast<PVOID>(&LayerUpdateDescriptorSets))
             != NO_ERROR
      || DetourTransactionCommit() != NO_ERROR) {
    (void)DetourTransactionAbort();
    direct_cmd_bind_descriptor_sets = nullptr;
    direct_update_descriptor_sets = nullptr;
    return false;
  }
  direct_descriptor_hooks_attached.store(true, std::memory_order_release);
  reshade::log::message(
      reshade::log::level::info,
      "DOOM 2016 Effects: direct ReShade Vulkan descriptor hooks attached.");
  return true;
}

[[nodiscard]] inline std::shared_ptr<DeviceState> InstallDeviceState(
    VkDevice device) {
  if (device == VK_NULL_HANDLE || reshade_get_device_proc_addr == nullptr) {
    return nullptr;
  }
  if (const auto existing = FindDeviceCached(device); existing != nullptr) {
    return existing;
  }
  auto state = std::make_shared<DeviceState>();
  state->device = device;
  state->next_get_device_proc_addr = reshade_get_device_proc_addr;
  const auto get = [&](const char* name) {
    return reshade_get_device_proc_addr(device, name);
  };
  state->next_destroy_device =
      reinterpret_cast<PFN_vkDestroyDevice>(get("vkDestroyDevice"));
  state->next_get_device_queue =
      reinterpret_cast<PFN_vkGetDeviceQueue>(get("vkGetDeviceQueue"));
  state->next_get_device_queue2 =
      reinterpret_cast<PFN_vkGetDeviceQueue2>(get("vkGetDeviceQueue2"));
  state->next_cmd_next_subpass =
      reinterpret_cast<PFN_vkCmdNextSubpass>(get("vkCmdNextSubpass"));
  state->next_cmd_end_render_pass =
      reinterpret_cast<PFN_vkCmdEndRenderPass>(get("vkCmdEndRenderPass"));
  state->next_cmd_next_subpass2 =
      reinterpret_cast<PFN_vkCmdNextSubpass2>(get("vkCmdNextSubpass2"));
  if (state->next_cmd_next_subpass2 == nullptr) {
    state->next_cmd_next_subpass2 =
        reinterpret_cast<PFN_vkCmdNextSubpass2>(
            get("vkCmdNextSubpass2KHR"));
  }
  state->next_cmd_end_render_pass2 =
      reinterpret_cast<PFN_vkCmdEndRenderPass2>(
          get("vkCmdEndRenderPass2"));
  if (state->next_cmd_end_render_pass2 == nullptr) {
    state->next_cmd_end_render_pass2 =
        reinterpret_cast<PFN_vkCmdEndRenderPass2>(
            get("vkCmdEndRenderPass2KHR"));
  }
  state->next_begin_command_buffer =
      reinterpret_cast<PFN_vkBeginCommandBuffer>(get("vkBeginCommandBuffer"));
  state->next_cmd_bind_pipeline =
      reinterpret_cast<PFN_vkCmdBindPipeline>(get("vkCmdBindPipeline"));
  state->next_cmd_bind_descriptor_sets =
      reinterpret_cast<PFN_vkCmdBindDescriptorSets>(
          get("vkCmdBindDescriptorSets"));
  state->next_cmd_push_descriptor_set =
      reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(
          get("vkCmdPushDescriptorSetKHR"));
  state->next_update_descriptor_sets =
      reinterpret_cast<PFN_vkUpdateDescriptorSets>(
          get("vkUpdateDescriptorSets"));
  state->next_allocate_descriptor_sets =
      reinterpret_cast<PFN_vkAllocateDescriptorSets>(
          get("vkAllocateDescriptorSets"));
  state->next_free_descriptor_sets =
      reinterpret_cast<PFN_vkFreeDescriptorSets>(
          get("vkFreeDescriptorSets"));
  state->next_reset_descriptor_pool =
      reinterpret_cast<PFN_vkResetDescriptorPool>(
          get("vkResetDescriptorPool"));
  state->next_destroy_descriptor_pool =
      reinterpret_cast<PFN_vkDestroyDescriptorPool>(
          get("vkDestroyDescriptorPool"));
  state->next_create_descriptor_update_template =
      reinterpret_cast<PFN_vkCreateDescriptorUpdateTemplate>(
          get("vkCreateDescriptorUpdateTemplate"));
  if (state->next_create_descriptor_update_template == nullptr) {
    state->next_create_descriptor_update_template =
        reinterpret_cast<PFN_vkCreateDescriptorUpdateTemplate>(
            get("vkCreateDescriptorUpdateTemplateKHR"));
  }
  state->next_destroy_descriptor_update_template =
      reinterpret_cast<PFN_vkDestroyDescriptorUpdateTemplate>(
          get("vkDestroyDescriptorUpdateTemplate"));
  if (state->next_destroy_descriptor_update_template == nullptr) {
    state->next_destroy_descriptor_update_template =
        reinterpret_cast<PFN_vkDestroyDescriptorUpdateTemplate>(
            get("vkDestroyDescriptorUpdateTemplateKHR"));
  }
  state->next_update_descriptor_set_with_template =
      reinterpret_cast<PFN_vkUpdateDescriptorSetWithTemplate>(
          get("vkUpdateDescriptorSetWithTemplate"));
  if (state->next_update_descriptor_set_with_template == nullptr) {
    state->next_update_descriptor_set_with_template =
        reinterpret_cast<PFN_vkUpdateDescriptorSetWithTemplate>(
            get("vkUpdateDescriptorSetWithTemplateKHR"));
  }
  state->next_bind_buffer_memory =
      reinterpret_cast<PFN_vkBindBufferMemory>(get("vkBindBufferMemory"));
  state->next_bind_buffer_memory2 =
      reinterpret_cast<PFN_vkBindBufferMemory2>(get("vkBindBufferMemory2"));
  if (state->next_bind_buffer_memory2 == nullptr) {
    state->next_bind_buffer_memory2 =
        reinterpret_cast<PFN_vkBindBufferMemory2>(
            get("vkBindBufferMemory2KHR"));
  }
  state->next_map_memory =
      reinterpret_cast<PFN_vkMapMemory>(get("vkMapMemory"));
  state->next_unmap_memory =
      reinterpret_cast<PFN_vkUnmapMemory>(get("vkUnmapMemory"));
  state->next_destroy_buffer =
      reinterpret_cast<PFN_vkDestroyBuffer>(get("vkDestroyBuffer"));
  state->next_free_memory =
      reinterpret_cast<PFN_vkFreeMemory>(get("vkFreeMemory"));

  {
    const std::scoped_lock lock(state_mutex);
    const auto [entry, inserted] =
        devices.emplace(DispatchKey(device), state);
    if (!inserted) return entry->second;
    device_registry_generation.fetch_add(1u, std::memory_order_release);
  }
  if (!AttachDirectDescriptorHooks(state.get())) {
    reshade::log::message(
        reshade::log::level::warning,
        "DOOM 2016 Effects: direct ReShade descriptor hooks unavailable; Native fallback remains active for unmatched recordings.");
  }
  reshade::log::message(
      reshade::log::level::info,
      "DOOM 2016 Effects: raw Vulkan observer device state installed.");
  return state;
}

VKAPI_ATTR VkResult VKAPI_CALL HookCreateInstance(
    const VkInstanceCreateInfo* create_info,
    const VkAllocationCallbacks* allocator,
    VkInstance* instance) {
  if (reshade_create_instance == nullptr || create_info == nullptr
      || instance == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  VkInstanceCreateInfo patched = *create_info;
  std::vector<const char*> extensions;
  bool ngx_extensions_enabled = false;
  if constexpr (supported_build::kNgxBootstrapEnabled) {
    extensions = MergeExtensions(
        create_info->enabledExtensionCount,
        create_info->ppEnabledExtensionNames,
        supported_build::kNgxInstanceExtensions,
        &ngx_extensions_enabled);
    patched.enabledExtensionCount =
        static_cast<std::uint32_t>(extensions.size());
    patched.ppEnabledExtensionNames = extensions.data();
  }
  const auto result =
      reshade_create_instance(&patched, allocator, instance);
  if (result != VK_SUCCESS) return result;
  if (auto state = EnsureInstance(*instance); state != nullptr) {
    state->ngx_extensions_enabled = ngx_extensions_enabled;
  }
  reshade::log::message(
      ngx_extensions_enabled ? reshade::log::level::info
                             : reshade::log::level::warning,
      ngx_extensions_enabled
          ? "DOOM 2016 Effects: NGX instance extensions appended before vkCreateInstance."
          : "DOOM 2016 Effects: NGX instance extension bootstrap unavailable; Native fallback remains active.");
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL HookCreateDevice(
    VkPhysicalDevice physical_device,
    const VkDeviceCreateInfo* create_info,
    const VkAllocationCallbacks* allocator,
    VkDevice* device) {
  if (reshade_create_device == nullptr || create_info == nullptr
      || device == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const auto instance_state = FindInstance(physical_device);
  VkDeviceCreateInfo patched = *create_info;
  std::vector<const char*> extensions;
  bool ngx_extensions_enabled = false;
  if constexpr (supported_build::kNgxBootstrapEnabled) {
    if (instance_state != nullptr
        && instance_state->ngx_extensions_enabled) {
      extensions = MergeExtensions(
          create_info->enabledExtensionCount,
          create_info->ppEnabledExtensionNames,
          supported_build::kNgxDeviceExtensions,
          &ngx_extensions_enabled);
      patched.enabledExtensionCount =
          static_cast<std::uint32_t>(extensions.size());
      patched.ppEnabledExtensionNames = extensions.data();
    }
  }
  const auto result =
      reshade_create_device(physical_device, &patched, allocator, device);
  if (result != VK_SUCCESS) return result;
  if (auto state = InstallDeviceState(*device); state != nullptr) {
    state->instance = instance_state != nullptr
                          ? instance_state->instance
                          : VK_NULL_HANDLE;
    state->physical_device = physical_device;
    state->ngx_extensions_enabled = ngx_extensions_enabled;
    if (create_info->queueCreateInfoCount != 0u
        && create_info->pQueueCreateInfos != nullptr) {
      state->default_queue_family =
          create_info->pQueueCreateInfos[0u].queueFamilyIndex;
    }
  }
  reshade::log::message(
      ngx_extensions_enabled ? reshade::log::level::info
                             : reshade::log::level::warning,
      ngx_extensions_enabled
          ? "DOOM 2016 Effects: NGX device extensions appended before vkCreateDevice."
          : "DOOM 2016 Effects: NGX device extension bootstrap unavailable; Native fallback remains active.");
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL HookDestroyDevice(
    VkDevice device,
    const VkAllocationCallbacks* allocator) {
  auto state = FindDeviceCached(device);
  const auto dispatch_key =
      state != nullptr ? DispatchKey(device) : 0u;
  PFN_vkDestroyDevice downstream =
      state != nullptr ? state->next_destroy_device : nullptr;
  if (downstream == nullptr && reshade_get_device_proc_addr != nullptr) {
    downstream = reinterpret_cast<PFN_vkDestroyDevice>(
        reshade_get_device_proc_addr(device, "vkDestroyDevice"));
  }
  if (downstream == nullptr
      || downstream
             == reinterpret_cast<PFN_vkDestroyDevice>(&HookDestroyDevice)) {
    return;
  }
  if (state != nullptr
      && state->destroying.exchange(true, std::memory_order_acq_rel)) {
    return;
  }

  // Device destruction is a terminal Vulkan boundary: the application must
  // already have completed every submission that references the device. Run
  // addon-owned cleanup while the device and observer state are still valid,
  // then keep that state discoverable for every downstream ReShade destroy
  // callback. No redundant queue/device-wide wait belongs here.
  if (state != nullptr) NotifyDeviceDestroyBegin(device);
  downstream(device, allocator);
  if (state != nullptr) {
    (void)RemoveDeviceState(dispatch_key, state.get());
  }
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HookGetDeviceProcAddr(
    VkDevice device,
    const char* name) {
  if (name == nullptr) return nullptr;
  if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&HookGetDeviceProcAddr);
  }
  if (reshade_get_device_proc_addr == nullptr) return nullptr;
  const auto downstream = reshade_get_device_proc_addr(device, name);
  if (device == VK_NULL_HANDLE || downstream == nullptr) return downstream;
  const auto* state = FindDeviceFast(device);
  if (state == nullptr) return downstream;
  if (std::strcmp(name, "vkDestroyDevice") == 0) {
    return state->next_destroy_device != nullptr
               ? reinterpret_cast<PFN_vkVoidFunction>(&HookDestroyDevice)
               : downstream;
  }
  if (const auto tracked = FindTrackedDeviceFunction(name);
      tracked != nullptr && HasTrackedDeviceDownstream(state, name)) {
    return tracked;
  }
  return downstream;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HookGetInstanceProcAddr(
    VkInstance instance,
    const char* name) {
  if (name == nullptr) return nullptr;
  if (std::strcmp(name, "vkGetInstanceProcAddr") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&HookGetInstanceProcAddr);
  }
  if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&HookGetDeviceProcAddr);
  }
  if (reshade_get_instance_proc_addr == nullptr) return nullptr;
  const auto downstream = reshade_get_instance_proc_addr(instance, name);
  if (std::strcmp(name, "vkCreateInstance") == 0
      && downstream != nullptr) {
    reshade_create_instance =
        reinterpret_cast<PFN_vkCreateInstance>(downstream);
    return reinterpret_cast<PFN_vkVoidFunction>(&HookCreateInstance);
  }
  if (std::strcmp(name, "vkCreateDevice") == 0
      && downstream != nullptr) {
    reshade_create_device =
        reinterpret_cast<PFN_vkCreateDevice>(downstream);
    (void)EnsureInstance(instance);
    return reinterpret_cast<PFN_vkVoidFunction>(&HookCreateDevice);
  }
  if (std::strcmp(name, "vkDestroyDevice") == 0
      && downstream != nullptr) {
    return reinterpret_cast<PFN_vkVoidFunction>(&HookDestroyDevice);
  }
  return downstream;
}

[[nodiscard]] inline bool AttachHooks() {
  if (hooks_attached.load(std::memory_order_acquire)) return true;
  const auto reshade = GetModuleHandleW(L"ReShade64.dll");
  if (reshade == nullptr) return false;
  reshade_get_instance_proc_addr =
      reinterpret_cast<PFN_vkGetInstanceProcAddr>(
          GetProcAddress(reshade, "vkGetInstanceProcAddr"));
  reshade_get_device_proc_addr =
      reinterpret_cast<PFN_vkGetDeviceProcAddr>(
          GetProcAddress(reshade, "vkGetDeviceProcAddr"));
  if (reshade_get_instance_proc_addr == nullptr
      || reshade_get_device_proc_addr == nullptr) {
    return false;
  }
  if (DetourTransactionBegin() != NO_ERROR
      || DetourUpdateThread(GetCurrentThread()) != NO_ERROR
      || DetourAttach(
             reinterpret_cast<PVOID*>(&reshade_get_instance_proc_addr),
             reinterpret_cast<PVOID>(&HookGetInstanceProcAddr))
             != NO_ERROR
      || DetourAttach(
             reinterpret_cast<PVOID*>(&reshade_get_device_proc_addr),
             reinterpret_cast<PVOID>(&HookGetDeviceProcAddr))
             != NO_ERROR
      || DetourTransactionCommit() != NO_ERROR) {
    (void)DetourTransactionAbort();
    return false;
  }
  hooks_attached.store(true, std::memory_order_release);
  reshade::log::message(
      reshade::log::level::info,
      "DOOM 2016 Effects: raw Vulkan recording/dynamic-UBO observer hooks attached.");
  return true;
}

inline void OnInitDevice(reshade::api::device* device) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::vulkan) {
    return;
  }
  (void)InstallDeviceState(reinterpret_cast<VkDevice>(device->get_native()));
}

inline void OnInitCommandQueue(reshade::api::command_queue* queue) {
  if (queue == nullptr || queue->get_device() == nullptr
      || queue->get_device()->get_api()
             != reshade::api::device_api::vulkan) {
    return;
  }
  auto* state = FindDeviceFast(
      reinterpret_cast<VkDevice>(queue->get_device()->get_native()));
  const auto native = reinterpret_cast<VkQueue>(queue->get_native());
  if (state == nullptr || native == VK_NULL_HANDLE) return;
  const std::scoped_lock lock(state->queue_mutex);
  state->queue_families[ToOpaque(native)] = state->default_queue_family;
  if (state->primary_queue == VK_NULL_HANDLE) state->primary_queue = native;
}

inline void OnDestroyDevice(reshade::api::device* device) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::vulkan) {
    return;
  }
  const auto native = reinterpret_cast<VkDevice>(device->get_native());
  MarkDownstreamDeviceDestroyObserved(native);
}

inline void Use(DWORD reason) {
  if (reason != DLL_PROCESS_ATTACH) return;
  reshade::register_event<reshade::addon_event::init_device>(OnInitDevice);
  reshade::register_event<reshade::addon_event::init_command_queue>(
      OnInitCommandQueue);
  reshade::register_event<reshade::addon_event::destroy_device>(
      OnDestroyDevice);
}

}  // namespace renodx::games::doom2016::effects::temporal::vulkan_observer

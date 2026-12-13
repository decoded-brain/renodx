/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "../../../utils/dlss/ngx_vulkan.hpp"

namespace renodx::games::doom2016::effects::dlss {

enum class AdapterStatus : std::uint32_t {
  kSuccess = 0u,
  kFallback,
  kError,
};

enum class AdapterDetail : std::uint32_t {
  kNone = 0u,
  kInvalidArgument,
  kAlreadyInitialized,
  kNotInitialized,
  kMissingProcedure,
  kUnsupportedFormat,
  kUnsupportedLayout,
  kMissingUsage,
  kInvalidSubresource,
  kUnexpectedResource,
  kScratchCapacityExceeded,
  kUnsafeCommandBufferReuse,
  kStaleAuthorization,
  kDuplicateCommit,
  kStalePreparedFrame,
  kNgxEvaluationFailed,
  kVulkanFailure,
};

struct AdapterResult {
  AdapterStatus status = AdapterStatus::kFallback;
  AdapterDetail detail = AdapterDetail::kNone;
  VkResult vk_result = VK_SUCCESS;

  [[nodiscard]] constexpr bool Succeeded() const noexcept {
    return status == AdapterStatus::kSuccess;
  }
};

struct AdapterRuntimeCreateInfo {
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  PFN_vkGetInstanceProcAddr get_instance_proc_addr = nullptr;
  PFN_vkGetDeviceProcAddr get_device_proc_addr = nullptr;
  std::span<const std::uint32_t> vertex_spirv = {};
  std::span<const std::uint32_t> fragment_spirv = {};
  std::span<const std::uint32_t> prepare_fragment_spirv = {};
  std::uint32_t maximum_command_buffers = 8u;
};

struct AdapterImage {
  VkImage image = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkImageUsageFlags usage = 0u;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  VkImageSubresourceRange subresource = {};
  std::uint32_t width = 0u;
  std::uint32_t height = 0u;
};

struct AdapterUniformBuffer {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDescriptorType captured_descriptor_type = VK_DESCRIPTOR_TYPE_MAX_ENUM;
  VkDeviceSize resource_size = 0u;
  VkDeviceSize descriptor_offset = 0u;
  VkDeviceSize descriptor_range = 0u;
  std::uint32_t dynamic_offset = 0u;
  VkDeviceSize effective_offset = 0u;
};

struct AdapterPrepareInfo {
  VkCommandBuffer command_buffer = VK_NULL_HANDLE;
  std::uint64_t recording_generation = 0u;
  std::uint64_t mode_generation = 0u;
  std::uint64_t authorization_generation = 0u;
  AdapterUniformBuffer high_frequency_constants = {};
  AdapterUniformBuffer low_frequency_constants = {};
  AdapterImage depth = {};
  AdapterImage object_motion = {};
  AdapterImage current_color = {};
  AdapterImage native_temporal_color = {};
  std::uint32_t width = 0u;
  std::uint32_t height = 0u;
  bool post_render_pass_boundary = false;
  bool native_temporal_final_subpass = false;
  bool downstream_rebinds_graphics_state = false;
};

struct AdapterPreparedFrame {
  std::uint64_t token = 0u;
  VkCommandBuffer command_buffer = VK_NULL_HANDLE;
  std::uint64_t recording_generation = 0u;
  renodx::utils::dlss::vulkan::ImageResource color = {};
  renodx::utils::dlss::vulkan::ImageResource depth = {};
  renodx::utils::dlss::vulkan::ImageResource motion_vectors = {};
  renodx::utils::dlss::vulkan::ImageResource output = {};
};

/*
 * Commit is legal only after the native temporal render pass has ended. The
 * native pass remains untouched and therefore continues to produce every
 * auxiliary/history attachment. This API deliberately exposes only the NGX
 * RGBA16F image, its private prepared-color reference, and native temporal
 * color RT0; RT1 cannot be bound or written.
 *
 * All potentially failing Vulkan object creation happens before the first
 * command is recorded. Once CommitAfterNgx emits a barrier, the rest of the
 * path is deterministic: one private, single-color-attachment render pass
 * overwrites RT0 and restores the two images to their proven downstream
 * layouts.
 */
struct AdapterCommitInfo {
  VkCommandBuffer command_buffer = VK_NULL_HANDLE;
  std::uint64_t recording_generation = 0u;
  std::uint64_t prepared_token = 0u;
  std::uint64_t mode_generation = 0u;
  std::uint64_t authorization_generation = 0u;
  AdapterImage ngx_output = {};
  AdapterImage prepared_color = {};
  AdapterImage native_color_rt0 = {};
  float sharpening = 0.f;
  bool ngx_succeeded = false;
  bool output_valid = false;
  bool post_render_pass_boundary = false;
  bool native_temporal_final_subpass = false;
  bool downstream_rebinds_graphics_state = false;
};

class AdapterRuntime final {
 public:
  AdapterRuntime();
  ~AdapterRuntime();

  AdapterRuntime(const AdapterRuntime&) = delete;
  AdapterRuntime& operator=(const AdapterRuntime&) = delete;
  AdapterRuntime(AdapterRuntime&&) = delete;
  AdapterRuntime& operator=(AdapterRuntime&&) = delete;

  [[nodiscard]] AdapterResult Initialize(
      const AdapterRuntimeCreateInfo& create_info);

  [[nodiscard]] AdapterResult Prepare(
      const AdapterPrepareInfo& prepare_info,
      AdapterPreparedFrame* prepared_frame);

  [[nodiscard]] AdapterResult CommitAfterNgx(
      const AdapterCommitInfo& commit_info);

  /* Call only after the command buffer is no longer pending. */
  [[nodiscard]] AdapterResult RetireCommandBuffer(
      VkCommandBuffer command_buffer);

  /*
   * The caller must ensure the device has no pending work that references this
   * runtime. No device/queue-wide wait is issued by the adapter.
   */
  void Shutdown() noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace renodx::games::doom2016::effects::dlss

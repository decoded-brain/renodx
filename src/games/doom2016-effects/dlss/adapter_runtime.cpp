/*
 * SPDX-License-Identifier: MIT
 */

#include "adapter_runtime.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace renodx::games::doom2016::effects::dlss {
namespace {

constexpr VkFormat kNgxOutputFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kPreparedMotionFormat = VK_FORMAT_R16G16_SFLOAT;
constexpr VkFormat kNativeDepthFormat = VK_FORMAT_D24_UNORM_S8_UINT;
constexpr VkFormat kNativeMotionFormat = VK_FORMAT_R16G16_SFLOAT;
constexpr VkFormat kNativeColorFormat = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
constexpr VkImageLayout kNgxEvaluateLayout = VK_IMAGE_LAYOUT_GENERAL;
constexpr VkImageLayout kNativeConsumerLayout =
    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr std::uint32_t kHighFrequencyConstantsSize = 224u;
constexpr std::uint32_t kLowFrequencyConstantsSize = 112u;
constexpr std::uint32_t kMaximumCommandBuffersHardLimit = 8u;

constexpr AdapterResult Success() noexcept {
  return {AdapterStatus::kSuccess, AdapterDetail::kNone, VK_SUCCESS};
}

constexpr AdapterResult Fallback(AdapterDetail detail) noexcept {
  return {AdapterStatus::kFallback, detail, VK_SUCCESS};
}

constexpr AdapterResult VulkanError(VkResult result) noexcept {
  return {AdapterStatus::kError, AdapterDetail::kVulkanFailure, result};
}

bool IsSingleColorSubresource(const VkImageSubresourceRange& range) noexcept {
  return range.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT
         && range.levelCount == 1u && range.layerCount == 1u;
}

bool IsSingleDepthSubresource(const VkImageSubresourceRange& range) noexcept {
  return range.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT
         && range.levelCount == 1u && range.layerCount == 1u;
}

bool IsSampledLayout(VkImageLayout layout) noexcept {
  return layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
         || layout == VK_IMAGE_LAYOUT_GENERAL;
}

bool IsDepthSampledLayout(VkImageLayout layout) noexcept {
  return layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
         || IsSampledLayout(layout);
}

VkImageSubresourceRange ColorSubresourceRange() noexcept {
  return {
      .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
      .baseMipLevel = 0u,
      .levelCount = 1u,
      .baseArrayLayer = 0u,
      .layerCount = 1u,
  };
}

bool IsSpirv(std::span<const std::uint32_t> shader) noexcept {
  return !shader.empty() && shader.front() == UINT32_C(0x07230203)
         && shader.size_bytes() <= UINT32_MAX;
}

template <typename Procedure>
bool LoadProcedure(
    VkDevice device,
    PFN_vkGetDeviceProcAddr get_device_proc_addr,
    Procedure* procedure,
    const char* name) noexcept {
  *procedure = reinterpret_cast<Procedure>(
      get_device_proc_addr(device, name));
  return *procedure != nullptr;
}

template <typename Procedure>
bool LoadInstanceProcedure(
    VkInstance instance,
    PFN_vkGetInstanceProcAddr get_instance_proc_addr,
    Procedure* procedure,
    const char* name) noexcept {
  *procedure = reinterpret_cast<Procedure>(
      get_instance_proc_addr(instance, name));
  return *procedure != nullptr;
}

}  // namespace

struct AdapterRuntime::Impl {
  struct Procedures {
    PFN_vkGetPhysicalDeviceFormatProperties
        get_physical_device_format_properties = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties
        get_physical_device_memory_properties = nullptr;
    PFN_vkGetPhysicalDeviceProperties get_physical_device_properties = nullptr;
    PFN_vkCreateShaderModule create_shader_module = nullptr;
    PFN_vkDestroyShaderModule destroy_shader_module = nullptr;
    PFN_vkCreateSampler create_sampler = nullptr;
    PFN_vkDestroySampler destroy_sampler = nullptr;
    PFN_vkCreateDescriptorSetLayout create_descriptor_set_layout = nullptr;
    PFN_vkDestroyDescriptorSetLayout destroy_descriptor_set_layout = nullptr;
    PFN_vkCreatePipelineLayout create_pipeline_layout = nullptr;
    PFN_vkDestroyPipelineLayout destroy_pipeline_layout = nullptr;
    PFN_vkCreateRenderPass create_render_pass = nullptr;
    PFN_vkDestroyRenderPass destroy_render_pass = nullptr;
    PFN_vkCreateGraphicsPipelines create_graphics_pipelines = nullptr;
    PFN_vkDestroyPipeline destroy_pipeline = nullptr;
    PFN_vkCreateDescriptorPool create_descriptor_pool = nullptr;
    PFN_vkDestroyDescriptorPool destroy_descriptor_pool = nullptr;
    PFN_vkAllocateDescriptorSets allocate_descriptor_sets = nullptr;
    PFN_vkFreeDescriptorSets free_descriptor_sets = nullptr;
    PFN_vkUpdateDescriptorSets update_descriptor_sets = nullptr;
    PFN_vkCreateFramebuffer create_framebuffer = nullptr;
    PFN_vkDestroyFramebuffer destroy_framebuffer = nullptr;
    PFN_vkCreateImage create_image = nullptr;
    PFN_vkDestroyImage destroy_image = nullptr;
    PFN_vkGetImageMemoryRequirements get_image_memory_requirements = nullptr;
    PFN_vkAllocateMemory allocate_memory = nullptr;
    PFN_vkFreeMemory free_memory = nullptr;
    PFN_vkBindImageMemory bind_image_memory = nullptr;
    PFN_vkCreateImageView create_image_view = nullptr;
    PFN_vkDestroyImageView destroy_image_view = nullptr;
    PFN_vkCmdPipelineBarrier cmd_pipeline_barrier = nullptr;
    PFN_vkCmdBeginRenderPass cmd_begin_render_pass = nullptr;
    PFN_vkCmdEndRenderPass cmd_end_render_pass = nullptr;
    PFN_vkCmdBindPipeline cmd_bind_pipeline = nullptr;
    PFN_vkCmdBindDescriptorSets cmd_bind_descriptor_sets = nullptr;
    PFN_vkCmdPushConstants cmd_push_constants = nullptr;
    PFN_vkCmdSetViewport cmd_set_viewport = nullptr;
    PFN_vkCmdSetScissor cmd_set_scissor = nullptr;
    PFN_vkCmdDraw cmd_draw = nullptr;
  } procedures = {};

  struct ImageAllocation {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent = {};
    VkImageUsageFlags usage = 0u;
    renodx::utils::dlss::vulkan::TrackedImageState state = {};
  };

  struct PrepareBundle {
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    ImageAllocation color;
    ImageAllocation motion;
    ImageAllocation output;
    std::uint64_t recording_generation = 0u;
    std::uint64_t prepared_generation = 0u;
    std::uint64_t token = 0u;
    bool active = false;
    bool tainted = false;
  };

  struct Bundle {
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkImageView ngx_output_view = VK_NULL_HANDLE;
    VkImageView prepared_color_view = VK_NULL_HANDLE;
    VkImageView native_color_view = VK_NULL_HANDLE;
    std::uint64_t recording_generation = 0u;
    std::uint64_t committed_generation = 0u;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
  };

  struct alignas(16) CommitConstants {
    float sharpening = 0.f;
    std::array<float, 3u> padding = {};
  };
  static_assert(sizeof(CommitConstants) == 16u);

  VkDevice device = VK_NULL_HANDLE;
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  VkPhysicalDeviceMemoryProperties memory_properties = {};
  VkPhysicalDeviceProperties physical_device_properties = {};
  VkSampler sampler = VK_NULL_HANDLE;
  VkDescriptorSetLayout descriptor_set_layout = VK_NULL_HANDLE;
  VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
  VkRenderPass render_pass = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
  VkDescriptorSetLayout prepare_descriptor_set_layout = VK_NULL_HANDLE;
  VkPipelineLayout prepare_pipeline_layout = VK_NULL_HANDLE;
  VkRenderPass prepare_render_pass = VK_NULL_HANDLE;
  VkPipeline prepare_pipeline = VK_NULL_HANDLE;
  VkDescriptorPool prepare_descriptor_pool = VK_NULL_HANDLE;
  std::uint32_t maximum_command_buffers = 0u;
  std::uint64_t next_token = 1u;
  bool initialized = false;
  std::mutex mutex;
  std::unordered_map<VkCommandBuffer, Bundle> bundles;
  std::unordered_map<VkCommandBuffer, PrepareBundle> prepare_bundles;

  bool LoadProcedures(
      PFN_vkGetInstanceProcAddr get_instance_proc_addr,
      PFN_vkGetDeviceProcAddr get_device_proc_addr) noexcept {
    return LoadInstanceProcedure(
               instance,
               get_instance_proc_addr,
               &procedures.get_physical_device_format_properties,
               "vkGetPhysicalDeviceFormatProperties")
           && LoadInstanceProcedure(
               instance,
               get_instance_proc_addr,
               &procedures.get_physical_device_memory_properties,
               "vkGetPhysicalDeviceMemoryProperties")
           && LoadInstanceProcedure(
               instance,
               get_instance_proc_addr,
               &procedures.get_physical_device_properties,
               "vkGetPhysicalDeviceProperties")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.create_shader_module,
               "vkCreateShaderModule")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.destroy_shader_module,
               "vkDestroyShaderModule")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.create_sampler,
               "vkCreateSampler")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.destroy_sampler,
               "vkDestroySampler")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.create_descriptor_set_layout,
               "vkCreateDescriptorSetLayout")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.destroy_descriptor_set_layout,
               "vkDestroyDescriptorSetLayout")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.create_pipeline_layout,
               "vkCreatePipelineLayout")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.destroy_pipeline_layout,
               "vkDestroyPipelineLayout")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.create_render_pass,
               "vkCreateRenderPass")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.destroy_render_pass,
               "vkDestroyRenderPass")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.create_graphics_pipelines,
               "vkCreateGraphicsPipelines")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.destroy_pipeline,
               "vkDestroyPipeline")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.create_descriptor_pool,
               "vkCreateDescriptorPool")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.destroy_descriptor_pool,
               "vkDestroyDescriptorPool")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.allocate_descriptor_sets,
               "vkAllocateDescriptorSets")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.free_descriptor_sets,
               "vkFreeDescriptorSets")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.update_descriptor_sets,
               "vkUpdateDescriptorSets")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.create_framebuffer,
               "vkCreateFramebuffer")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.destroy_framebuffer,
               "vkDestroyFramebuffer")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.create_image,
               "vkCreateImage")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.destroy_image,
               "vkDestroyImage")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.get_image_memory_requirements,
               "vkGetImageMemoryRequirements")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.allocate_memory,
               "vkAllocateMemory")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.free_memory,
               "vkFreeMemory")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.bind_image_memory,
               "vkBindImageMemory")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.create_image_view,
               "vkCreateImageView")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.destroy_image_view,
               "vkDestroyImageView")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.cmd_pipeline_barrier,
               "vkCmdPipelineBarrier")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.cmd_begin_render_pass,
               "vkCmdBeginRenderPass")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.cmd_end_render_pass,
               "vkCmdEndRenderPass")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.cmd_bind_pipeline,
               "vkCmdBindPipeline")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.cmd_bind_descriptor_sets,
               "vkCmdBindDescriptorSets")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.cmd_push_constants,
               "vkCmdPushConstants")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.cmd_set_viewport,
               "vkCmdSetViewport")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.cmd_set_scissor,
               "vkCmdSetScissor")
           && LoadProcedure(
               device,
               get_device_proc_addr,
               &procedures.cmd_draw,
               "vkCmdDraw");
  }

  bool SupportsOptimalFormat(
      VkFormat format,
      VkFormatFeatureFlags required) const noexcept {
    VkFormatProperties properties = {};
    procedures.get_physical_device_format_properties(
        physical_device, format, &properties);
    return (properties.optimalTilingFeatures & required) == required;
  }

  bool ValidateFormatSupport() const noexcept {
    return SupportsOptimalFormat(
               kNgxOutputFormat,
               VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT
                   | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT
                   | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)
           && SupportsOptimalFormat(
               kPreparedMotionFormat,
               VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT
                   | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)
           && SupportsOptimalFormat(
               kNativeColorFormat,
               VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT
                   | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)
           && SupportsOptimalFormat(
               kNativeDepthFormat,
               VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)
           && SupportsOptimalFormat(
               kNativeMotionFormat,
               VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);
  }

  std::uint32_t FindMemoryType(
      std::uint32_t memory_type_bits,
      VkMemoryPropertyFlags required_flags) const noexcept {
    for (std::uint32_t index = 0u;
         index < memory_properties.memoryTypeCount;
         ++index) {
      const bool allowed =
          (memory_type_bits & (UINT32_C(1) << index)) != 0u;
      const auto flags = memory_properties.memoryTypes[index].propertyFlags;
      if (allowed && (flags & required_flags) == required_flags) return index;
    }
    return std::numeric_limits<std::uint32_t>::max();
  }

  void DestroyImage(ImageAllocation* allocation) const noexcept {
    if (allocation == nullptr) return;
    if (allocation->view != VK_NULL_HANDLE) {
      procedures.destroy_image_view(device, allocation->view, nullptr);
    }
    if (allocation->image != VK_NULL_HANDLE) {
      procedures.destroy_image(device, allocation->image, nullptr);
    }
    if (allocation->memory != VK_NULL_HANDLE) {
      procedures.free_memory(device, allocation->memory, nullptr);
    }
    *allocation = {};
  }

  AdapterResult CreateImage(
      VkFormat format,
      VkImageUsageFlags usage,
      std::uint32_t width,
      std::uint32_t height,
      ImageAllocation* allocation) const {
    if (allocation == nullptr || width == 0u || height == 0u) {
      return Fallback(AdapterDetail::kInvalidArgument);
    }
    ImageAllocation created = {
        .format = format,
        .extent = {width, height},
        .usage = usage,
    };
    VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = {width, height, 1u},
        .mipLevels = 1u,
        .arrayLayers = 1u,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    auto result = procedures.create_image(
        device, &image_info, nullptr, &created.image);
    if (result != VK_SUCCESS) return VulkanError(result);

    VkMemoryRequirements requirements = {};
    procedures.get_image_memory_requirements(
        device, created.image, &requirements);
    const auto memory_type = FindMemoryType(
        requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memory_type == std::numeric_limits<std::uint32_t>::max()) {
      DestroyImage(&created);
      return Fallback(AdapterDetail::kUnsupportedFormat);
    }
    VkMemoryAllocateInfo memory_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = requirements.size,
        .memoryTypeIndex = memory_type,
    };
    result = procedures.allocate_memory(
        device, &memory_info, nullptr, &created.memory);
    if (result != VK_SUCCESS) {
      DestroyImage(&created);
      return VulkanError(result);
    }
    result = procedures.bind_image_memory(
        device, created.image, created.memory, 0u);
    if (result != VK_SUCCESS) {
      DestroyImage(&created);
      return VulkanError(result);
    }
    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = created.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format,
        .components = {
            VK_COMPONENT_SWIZZLE_IDENTITY,
            VK_COMPONENT_SWIZZLE_IDENTITY,
            VK_COMPONENT_SWIZZLE_IDENTITY,
            VK_COMPONENT_SWIZZLE_IDENTITY,
        },
        .subresourceRange = ColorSubresourceRange(),
    };
    result = procedures.create_image_view(
        device, &view_info, nullptr, &created.view);
    if (result != VK_SUCCESS) {
      DestroyImage(&created);
      return VulkanError(result);
    }
    created.state = {
        .image = created.image,
        .image_view = created.view,
        .range = ColorSubresourceRange(),
        .format = format,
        .usage = usage,
        .layout = VK_IMAGE_LAYOUT_UNDEFINED,
        .stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        .access = 0u,
        .queue_family = VK_QUEUE_FAMILY_IGNORED,
        .contents_valid = false,
    };
    *allocation = created;
    return Success();
  }

  static renodx::utils::dlss::vulkan::ImageResource MakeCoreImageResource(
      const ImageAllocation& allocation,
      bool read_write) noexcept {
    return {
        .ngx = NVSDK_NGX_Create_ImageView_Resource_VK(
            allocation.view,
            allocation.image,
            allocation.state.range,
            allocation.format,
            allocation.extent.width,
            allocation.extent.height,
            read_write),
        .state = allocation.state,
        .width = allocation.extent.width,
        .height = allocation.extent.height,
    };
  }

  static renodx::utils::dlss::vulkan::ImageResource MakeCoreImageResource(
      const AdapterImage& image,
      bool read_write) noexcept {
    return {
        .ngx = NVSDK_NGX_Create_ImageView_Resource_VK(
            image.view,
            image.image,
            image.subresource,
            image.format,
            image.width,
            image.height,
            read_write),
        .state = {
            .image = image.image,
            .image_view = image.view,
            .range = image.subresource,
            .format = image.format,
            .usage = image.usage,
            .layout = image.layout,
            .stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            .access = VK_ACCESS_SHADER_READ_BIT,
            .queue_family = VK_QUEUE_FAMILY_IGNORED,
            .contents_valid = true,
        },
        .width = image.width,
        .height = image.height,
    };
  }

  AdapterResult CreateSharedObjects(
      std::span<const std::uint32_t> vertex_spirv,
      std::span<const std::uint32_t> fragment_spirv) {
    VkSamplerCreateInfo sampler_info = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .mipLodBias = 0.f,
        .anisotropyEnable = VK_FALSE,
        .maxAnisotropy = 1.f,
        .compareEnable = VK_FALSE,
        .compareOp = VK_COMPARE_OP_ALWAYS,
        .minLod = 0.f,
        .maxLod = 0.f,
        .borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
        .unnormalizedCoordinates = VK_FALSE,
    };
    auto result = procedures.create_sampler(
        device, &sampler_info, nullptr, &sampler);
    if (result != VK_SUCCESS) return VulkanError(result);

    const std::array<VkDescriptorSetLayoutBinding, 2u> bindings = {{
        {
            .binding = 0u,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1u,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 1u,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1u,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
    }};
    VkDescriptorSetLayoutCreateInfo descriptor_layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = static_cast<std::uint32_t>(bindings.size()),
        .pBindings = bindings.data(),
    };
    result = procedures.create_descriptor_set_layout(
        device,
        &descriptor_layout_info,
        nullptr,
        &descriptor_set_layout);
    if (result != VK_SUCCESS) return VulkanError(result);

    VkPushConstantRange push_constant_range = {
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        .offset = 0u,
        .size = sizeof(CommitConstants),
    };
    VkPipelineLayoutCreateInfo pipeline_layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1u,
        .pSetLayouts = &descriptor_set_layout,
        .pushConstantRangeCount = 1u,
        .pPushConstantRanges = &push_constant_range,
    };
    result = procedures.create_pipeline_layout(
        device, &pipeline_layout_info, nullptr, &pipeline_layout);
    if (result != VK_SUCCESS) return VulkanError(result);

    VkAttachmentDescription attachment = {
        .format = kNativeColorFormat,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .finalLayout = kNativeConsumerLayout,
    };
    VkAttachmentReference color_attachment = {
        .attachment = 0u,
        .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1u,
        .pColorAttachments = &color_attachment,
    };
    std::array<VkSubpassDependency, 2u> dependencies = {{
        {
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0u,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
        },
        {
            .srcSubpass = 0u,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
        },
    }};
    VkRenderPassCreateInfo render_pass_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1u,
        .pAttachments = &attachment,
        .subpassCount = 1u,
        .pSubpasses = &subpass,
        .dependencyCount = static_cast<std::uint32_t>(dependencies.size()),
        .pDependencies = dependencies.data(),
    };
    result = procedures.create_render_pass(
        device, &render_pass_info, nullptr, &render_pass);
    if (result != VK_SUCCESS) return VulkanError(result);

    VkDescriptorPoolSize pool_size = {
        .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = maximum_command_buffers * 2u,
    };
    VkDescriptorPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
        .maxSets = maximum_command_buffers,
        .poolSizeCount = 1u,
        .pPoolSizes = &pool_size,
    };
    result = procedures.create_descriptor_pool(
        device, &pool_info, nullptr, &descriptor_pool);
    if (result != VK_SUCCESS) return VulkanError(result);

    VkShaderModule vertex_module = VK_NULL_HANDLE;
    VkShaderModule fragment_module = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo module_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vertex_spirv.size_bytes(),
        .pCode = vertex_spirv.data(),
    };
    result = procedures.create_shader_module(
        device, &module_info, nullptr, &vertex_module);
    if (result != VK_SUCCESS) return VulkanError(result);
    module_info.codeSize = fragment_spirv.size_bytes();
    module_info.pCode = fragment_spirv.data();
    result = procedures.create_shader_module(
        device, &module_info, nullptr, &fragment_module);
    if (result != VK_SUCCESS) {
      procedures.destroy_shader_module(device, vertex_module, nullptr);
      return VulkanError(result);
    }

    std::array<VkPipelineShaderStageCreateInfo, 2u> shader_stages = {{
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vertex_module,
            .pName = "main",
        },
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = fragment_module,
            .pName = "main",
        },
    }};
    VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        .primitiveRestartEnable = VK_FALSE,
    };
    VkPipelineViewportStateCreateInfo viewport_state = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1u,
        .scissorCount = 1u,
    };
    VkPipelineRasterizationStateCreateInfo rasterization = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .depthClampEnable = VK_FALSE,
        .rasterizerDiscardEnable = VK_FALSE,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .depthBiasEnable = VK_FALSE,
        .lineWidth = 1.f,
    };
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
        .sampleShadingEnable = VK_FALSE,
    };
    VkPipelineColorBlendAttachmentState blend_attachment = {
        .blendEnable = VK_FALSE,
        .colorWriteMask =
            VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT
            | VK_COLOR_COMPONENT_B_BIT,
    };
    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .logicOpEnable = VK_FALSE,
        .attachmentCount = 1u,
        .pAttachments = &blend_attachment,
    };
    std::array<VkDynamicState, 2u> dynamic_states = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
    };
    VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = static_cast<std::uint32_t>(
            dynamic_states.size()),
        .pDynamicStates = dynamic_states.data(),
    };
    VkGraphicsPipelineCreateInfo pipeline_info = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = static_cast<std::uint32_t>(shader_stages.size()),
        .pStages = shader_stages.data(),
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport_state,
        .pRasterizationState = &rasterization,
        .pMultisampleState = &multisample,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = pipeline_layout,
        .renderPass = render_pass,
        .subpass = 0u,
        .basePipelineHandle = VK_NULL_HANDLE,
        .basePipelineIndex = -1,
    };
    result = procedures.create_graphics_pipelines(
        device,
        VK_NULL_HANDLE,
        1u,
        &pipeline_info,
        nullptr,
        &pipeline);
    procedures.destroy_shader_module(device, fragment_module, nullptr);
    procedures.destroy_shader_module(device, vertex_module, nullptr);
    return result == VK_SUCCESS ? Success() : VulkanError(result);
  }

  AdapterResult CreatePrepareSharedObjects(
      std::span<const std::uint32_t> vertex_spirv,
      std::span<const std::uint32_t> fragment_spirv) {
    const std::array<VkDescriptorSetLayoutBinding, 6u> bindings = {{
        {
            .binding = 0u,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .descriptorCount = 1u,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 1u,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .descriptorCount = 1u,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 2u,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1u,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 3u,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1u,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 4u,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1u,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 5u,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1u,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
    }};
    VkDescriptorSetLayoutCreateInfo descriptor_layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = static_cast<std::uint32_t>(bindings.size()),
        .pBindings = bindings.data(),
    };
    auto result = procedures.create_descriptor_set_layout(
        device,
        &descriptor_layout_info,
        nullptr,
        &prepare_descriptor_set_layout);
    if (result != VK_SUCCESS) return VulkanError(result);

    VkPipelineLayoutCreateInfo pipeline_layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1u,
        .pSetLayouts = &prepare_descriptor_set_layout,
    };
    result = procedures.create_pipeline_layout(
        device,
        &pipeline_layout_info,
        nullptr,
        &prepare_pipeline_layout);
    if (result != VK_SUCCESS) return VulkanError(result);

    const std::array<VkAttachmentDescription, 2u> attachments = {{
        {
            .format = kNgxOutputFormat,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .finalLayout = kNativeConsumerLayout,
        },
        {
            .format = kPreparedMotionFormat,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .finalLayout = kNativeConsumerLayout,
        },
    }};
    const std::array<VkAttachmentReference, 2u> color_attachments = {{
        {0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        {1u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
    }};
    VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = static_cast<std::uint32_t>(
            color_attachments.size()),
        .pColorAttachments = color_attachments.data(),
    };
    std::array<VkSubpassDependency, 2u> dependencies = {{
        {
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0u,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
        },
        {
            .srcSubpass = 0u,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT
                            | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
        },
    }};
    VkRenderPassCreateInfo render_pass_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = static_cast<std::uint32_t>(attachments.size()),
        .pAttachments = attachments.data(),
        .subpassCount = 1u,
        .pSubpasses = &subpass,
        .dependencyCount = static_cast<std::uint32_t>(dependencies.size()),
        .pDependencies = dependencies.data(),
    };
    result = procedures.create_render_pass(
        device, &render_pass_info, nullptr, &prepare_render_pass);
    if (result != VK_SUCCESS) return VulkanError(result);

    const std::array<VkDescriptorPoolSize, 2u> pool_sizes = {{
        {
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            maximum_command_buffers * 2u,
        },
        {
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            maximum_command_buffers * 4u,
        },
    }};
    VkDescriptorPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
        .maxSets = maximum_command_buffers,
        .poolSizeCount = static_cast<std::uint32_t>(pool_sizes.size()),
        .pPoolSizes = pool_sizes.data(),
    };
    result = procedures.create_descriptor_pool(
        device, &pool_info, nullptr, &prepare_descriptor_pool);
    if (result != VK_SUCCESS) return VulkanError(result);

    VkShaderModule vertex_module = VK_NULL_HANDLE;
    VkShaderModule fragment_module = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo module_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vertex_spirv.size_bytes(),
        .pCode = vertex_spirv.data(),
    };
    result = procedures.create_shader_module(
        device, &module_info, nullptr, &vertex_module);
    if (result != VK_SUCCESS) return VulkanError(result);
    module_info.codeSize = fragment_spirv.size_bytes();
    module_info.pCode = fragment_spirv.data();
    result = procedures.create_shader_module(
        device, &module_info, nullptr, &fragment_module);
    if (result != VK_SUCCESS) {
      procedures.destroy_shader_module(device, vertex_module, nullptr);
      return VulkanError(result);
    }

    const std::array<VkPipelineShaderStageCreateInfo, 2u> shader_stages = {{
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vertex_module,
            .pName = "main",
        },
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = fragment_module,
            .pName = "main",
        },
    }};
    VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo viewport_state = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1u,
        .scissorCount = 1u,
    };
    VkPipelineRasterizationStateCreateInfo rasterization = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.f,
    };
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    const std::array<VkPipelineColorBlendAttachmentState, 2u>
        blend_attachments = {{
            {
                .blendEnable = VK_FALSE,
                .colorWriteMask =
                    VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT
                    | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
            },
            {
                .blendEnable = VK_FALSE,
                .colorWriteMask =
                    VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT,
            },
        }};
    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = static_cast<std::uint32_t>(
            blend_attachments.size()),
        .pAttachments = blend_attachments.data(),
    };
    const std::array<VkDynamicState, 2u> dynamic_states = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
    };
    VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = static_cast<std::uint32_t>(
            dynamic_states.size()),
        .pDynamicStates = dynamic_states.data(),
    };
    VkGraphicsPipelineCreateInfo pipeline_info = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = static_cast<std::uint32_t>(shader_stages.size()),
        .pStages = shader_stages.data(),
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport_state,
        .pRasterizationState = &rasterization,
        .pMultisampleState = &multisample,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = prepare_pipeline_layout,
        .renderPass = prepare_render_pass,
        .subpass = 0u,
        .basePipelineHandle = VK_NULL_HANDLE,
        .basePipelineIndex = -1,
    };
    result = procedures.create_graphics_pipelines(
        device,
        VK_NULL_HANDLE,
        1u,
        &pipeline_info,
        nullptr,
        &prepare_pipeline);
    procedures.destroy_shader_module(device, fragment_module, nullptr);
    procedures.destroy_shader_module(device, vertex_module, nullptr);
    return result == VK_SUCCESS ? Success() : VulkanError(result);
  }

  bool ValidateUniformBuffer(
      const AdapterUniformBuffer& buffer,
      VkDeviceSize required_size) const noexcept {
    if (buffer.buffer == VK_NULL_HANDLE
        || (buffer.captured_descriptor_type != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
            && buffer.captured_descriptor_type
                   != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC)
        || (buffer.captured_descriptor_type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
            && buffer.dynamic_offset != 0u)
        || buffer.resource_size < required_size
        || buffer.effective_offset < buffer.descriptor_offset
        || buffer.effective_offset
               != buffer.descriptor_offset + buffer.dynamic_offset
        || buffer.effective_offset > buffer.resource_size
        || required_size > buffer.resource_size - buffer.effective_offset
        || (buffer.descriptor_range != VK_WHOLE_SIZE
            && buffer.descriptor_range < required_size)) {
      return false;
    }
    const auto alignment =
        physical_device_properties.limits.minUniformBufferOffsetAlignment;
    return alignment == 0u || buffer.effective_offset % alignment == 0u;
  }

  AdapterResult ValidatePrepareInfo(
      const AdapterPrepareInfo& info) const noexcept {
    if (info.command_buffer == VK_NULL_HANDLE
        || info.recording_generation == 0u || info.mode_generation == 0u
        || info.authorization_generation == 0u || info.width == 0u
        || info.height == 0u) {
      return Fallback(AdapterDetail::kInvalidArgument);
    }
    if (info.mode_generation != info.authorization_generation) {
      return Fallback(AdapterDetail::kStaleAuthorization);
    }
    if (!info.post_render_pass_boundary
        || !info.native_temporal_final_subpass
        || !info.downstream_rebinds_graphics_state) {
      return Fallback(AdapterDetail::kUnsafeCommandBufferReuse);
    }
    if (!ValidateUniformBuffer(
            info.high_frequency_constants, kHighFrequencyConstantsSize)
        || !ValidateUniformBuffer(
            info.low_frequency_constants, kLowFrequencyConstantsSize)) {
      return Fallback(AdapterDetail::kUnexpectedResource);
    }
    if (info.depth.image == VK_NULL_HANDLE
        || info.depth.view == VK_NULL_HANDLE
        || info.object_motion.image == VK_NULL_HANDLE
        || info.object_motion.view == VK_NULL_HANDLE
        || info.current_color.image == VK_NULL_HANDLE
        || info.current_color.view == VK_NULL_HANDLE
        || info.native_temporal_color.image == VK_NULL_HANDLE
        || info.native_temporal_color.view == VK_NULL_HANDLE) {
      return Fallback(AdapterDetail::kInvalidArgument);
    }
    if (info.depth.format != kNativeDepthFormat
        || info.object_motion.format != kNativeMotionFormat
        || info.current_color.format != kNativeColorFormat
        || info.native_temporal_color.format != kNativeColorFormat) {
      return Fallback(AdapterDetail::kUnsupportedFormat);
    }
    if (!IsDepthSampledLayout(info.depth.layout)
        || !IsSampledLayout(info.object_motion.layout)
        || !IsSampledLayout(info.current_color.layout)
        || !IsSampledLayout(info.native_temporal_color.layout)) {
      return Fallback(AdapterDetail::kUnsupportedLayout);
    }
    if ((info.depth.usage & VK_IMAGE_USAGE_SAMPLED_BIT) == 0u
        || (info.object_motion.usage & VK_IMAGE_USAGE_SAMPLED_BIT) == 0u
        || (info.current_color.usage & VK_IMAGE_USAGE_SAMPLED_BIT) == 0u
        || (info.native_temporal_color.usage & VK_IMAGE_USAGE_SAMPLED_BIT)
               == 0u) {
      return Fallback(AdapterDetail::kMissingUsage);
    }
    if (!IsSingleDepthSubresource(info.depth.subresource)
        || !IsSingleColorSubresource(info.object_motion.subresource)
        || !IsSingleColorSubresource(info.current_color.subresource)
        || !IsSingleColorSubresource(
            info.native_temporal_color.subresource)) {
      return Fallback(AdapterDetail::kInvalidSubresource);
    }
    if (info.native_temporal_color.image == info.current_color.image
        || info.native_temporal_color.view == info.current_color.view) {
      return Fallback(AdapterDetail::kUnexpectedResource);
    }
    if (info.depth.width < info.width || info.depth.height < info.height
        || info.object_motion.width < info.width
        || info.object_motion.height < info.height
        || info.current_color.width < info.width
        || info.current_color.height < info.height
        || info.native_temporal_color.width != info.width
        || info.native_temporal_color.height != info.height) {
      return Fallback(AdapterDetail::kUnexpectedResource);
    }
    return Success();
  }

  void DestroyPrepareBundle(PrepareBundle* bundle) const noexcept {
    if (bundle == nullptr) return;
    if (bundle->framebuffer != VK_NULL_HANDLE) {
      procedures.destroy_framebuffer(device, bundle->framebuffer, nullptr);
    }
    if (bundle->descriptor_set != VK_NULL_HANDLE
        && prepare_descriptor_pool != VK_NULL_HANDLE) {
      (void)procedures.free_descriptor_sets(
          device,
          prepare_descriptor_pool,
          1u,
          &bundle->descriptor_set);
    }
    DestroyImage(&bundle->output);
    DestroyImage(&bundle->motion);
    DestroyImage(&bundle->color);
    *bundle = {};
  }

  AdapterResult CreatePrepareBundle(
      const AdapterPrepareInfo& info,
      PrepareBundle* bundle) const {
    if (bundle == nullptr) return Fallback(AdapterDetail::kInvalidArgument);
    PrepareBundle created = {
        .command_buffer = info.command_buffer,
        .recording_generation = info.recording_generation,
    };
    auto result = CreateImage(
        kNgxOutputFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        info.width,
        info.height,
        &created.color);
    if (!result.Succeeded()) return result;
    result = CreateImage(
        kPreparedMotionFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        info.width,
        info.height,
        &created.motion);
    if (!result.Succeeded()) {
      DestroyPrepareBundle(&created);
      return result;
    }
    result = CreateImage(
        kNgxOutputFormat,
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
            | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        info.width,
        info.height,
        &created.output);
    if (!result.Succeeded()) {
      DestroyPrepareBundle(&created);
      return result;
    }

    VkDescriptorSetAllocateInfo allocate_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = prepare_descriptor_pool,
        .descriptorSetCount = 1u,
        .pSetLayouts = &prepare_descriptor_set_layout,
    };
    auto vk_result = procedures.allocate_descriptor_sets(
        device, &allocate_info, &created.descriptor_set);
    if (vk_result != VK_SUCCESS) {
      DestroyPrepareBundle(&created);
      return VulkanError(vk_result);
    }
    const std::array<VkImageView, 2u> attachments = {
        created.color.view,
        created.motion.view,
    };
    VkFramebufferCreateInfo framebuffer_info = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = prepare_render_pass,
        .attachmentCount = static_cast<std::uint32_t>(attachments.size()),
        .pAttachments = attachments.data(),
        .width = info.width,
        .height = info.height,
        .layers = 1u,
    };
    vk_result = procedures.create_framebuffer(
        device, &framebuffer_info, nullptr, &created.framebuffer);
    if (vk_result != VK_SUCCESS) {
      DestroyPrepareBundle(&created);
      return VulkanError(vk_result);
    }
    *bundle = created;
    return Success();
  }

  void UpdatePrepareDescriptors(
      const PrepareBundle& bundle,
      const AdapterPrepareInfo& info) const noexcept {
    const std::array<VkDescriptorBufferInfo, 2u> buffers = {{
        {
            info.high_frequency_constants.buffer,
            info.high_frequency_constants.effective_offset,
            kHighFrequencyConstantsSize,
        },
        {
            info.low_frequency_constants.buffer,
            info.low_frequency_constants.effective_offset,
            kLowFrequencyConstantsSize,
        },
    }};
    const std::array<VkDescriptorImageInfo, 4u> images = {{
        {sampler, info.depth.view, info.depth.layout},
        {sampler, info.object_motion.view, info.object_motion.layout},
        {sampler, info.current_color.view, info.current_color.layout},
        {
            sampler,
            info.native_temporal_color.view,
            info.native_temporal_color.layout,
        },
    }};
    std::array<VkWriteDescriptorSet, 6u> writes = {};
    for (std::uint32_t index = 0u; index < 2u; ++index) {
      writes[index] = {
          .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
          .dstSet = bundle.descriptor_set,
          .dstBinding = index,
          .descriptorCount = 1u,
          .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
          .pBufferInfo = &buffers[index],
      };
    }
    for (std::uint32_t index = 0u; index < images.size(); ++index) {
      writes[index + 2u] = {
          .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
          .dstSet = bundle.descriptor_set,
          .dstBinding = index + 2u,
          .descriptorCount = 1u,
          .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
          .pImageInfo = &images[index],
      };
    }
    procedures.update_descriptor_sets(
        device,
        static_cast<std::uint32_t>(writes.size()),
        writes.data(),
        0u,
        nullptr);
  }

  void RecordPrepare(
      PrepareBundle* bundle,
      const AdapterPrepareInfo& info) const noexcept {
    VkImageMemoryBarrier native_temporal_read = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = info.native_temporal_color.layout,
        .newLayout = info.native_temporal_color.layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = info.native_temporal_color.image,
        .subresourceRange = info.native_temporal_color.subresource,
    };
    procedures.cmd_pipeline_barrier(
        info.command_buffer,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_DEPENDENCY_BY_REGION_BIT,
        0u,
        nullptr,
        0u,
        nullptr,
        1u,
        &native_temporal_read);

    std::array<VkImageMemoryBarrier, 2u> attachment_barriers = {};
    const std::array<ImageAllocation*, 2u> attachments = {
        &bundle->color,
        &bundle->motion,
    };
    VkPipelineStageFlags attachment_source_stages = 0u;
    for (std::uint32_t index = 0u; index < attachments.size(); ++index) {
      auto& state = attachments[index]->state;
      const bool discard = bundle->tainted || !state.contents_valid
                           || state.layout == VK_IMAGE_LAYOUT_UNDEFINED;
      attachment_source_stages |=
          discard ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : state.stage;
      attachment_barriers[index] = {
          .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
          .srcAccessMask = discard ? 0u : state.access,
          .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
          .oldLayout = discard ? VK_IMAGE_LAYOUT_UNDEFINED : state.layout,
          .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
          .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
          .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
          .image = state.image,
          .subresourceRange = state.range,
      };
    }
    procedures.cmd_pipeline_barrier(
        info.command_buffer,
        attachment_source_stages,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_DEPENDENCY_BY_REGION_BIT,
        0u,
        nullptr,
        0u,
        nullptr,
        static_cast<std::uint32_t>(attachment_barriers.size()),
        attachment_barriers.data());

    VkRenderPassBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = prepare_render_pass,
        .framebuffer = bundle->framebuffer,
        .renderArea = {
            .offset = {0, 0},
            .extent = {info.width, info.height},
        },
    };
    procedures.cmd_begin_render_pass(
        info.command_buffer, &begin_info, VK_SUBPASS_CONTENTS_INLINE);
    procedures.cmd_bind_pipeline(
        info.command_buffer,
        VK_PIPELINE_BIND_POINT_GRAPHICS,
        prepare_pipeline);
    procedures.cmd_bind_descriptor_sets(
        info.command_buffer,
        VK_PIPELINE_BIND_POINT_GRAPHICS,
        prepare_pipeline_layout,
        0u,
        1u,
        &bundle->descriptor_set,
        0u,
        nullptr);
    VkViewport viewport = {
        .x = 0.f,
        .y = 0.f,
        .width = static_cast<float>(info.width),
        .height = static_cast<float>(info.height),
        .minDepth = 0.f,
        .maxDepth = 1.f,
    };
    VkRect2D scissor = {
        .offset = {0, 0},
        .extent = {info.width, info.height},
    };
    procedures.cmd_set_viewport(info.command_buffer, 0u, 1u, &viewport);
    procedures.cmd_set_scissor(info.command_buffer, 0u, 1u, &scissor);
    procedures.cmd_draw(info.command_buffer, 3u, 1u, 0u, 0u);
    procedures.cmd_end_render_pass(info.command_buffer);

    for (auto* allocation : attachments) {
      allocation->state.layout = kNativeConsumerLayout;
      allocation->state.stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
      allocation->state.access = VK_ACCESS_SHADER_READ_BIT;
      allocation->state.contents_valid = true;
    }
    bundle->color.state.stage |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;

    auto& output = bundle->output.state;
    const bool discard_output = bundle->tainted || !output.contents_valid
                                || output.layout == VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageMemoryBarrier output_barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = discard_output ? 0u : output.access,
        .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .oldLayout = discard_output ? VK_IMAGE_LAYOUT_UNDEFINED : output.layout,
        .newLayout = kNgxEvaluateLayout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = output.image,
        .subresourceRange = output.range,
    };
    procedures.cmd_pipeline_barrier(
        info.command_buffer,
        discard_output ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : output.stage,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0u,
        0u,
        nullptr,
        0u,
        nullptr,
        1u,
        &output_barrier);
    output.layout = kNgxEvaluateLayout;
    output.stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    output.access = VK_ACCESS_SHADER_WRITE_BIT;
    output.contents_valid = false;
    bundle->tainted = false;
  }

  AdapterResult ValidateCommitInfo(
      const AdapterCommitInfo& info) const noexcept {
    if (info.command_buffer == VK_NULL_HANDLE
        || info.recording_generation == 0u
        || info.mode_generation == 0u
        || info.authorization_generation == 0u
        || !std::isfinite(info.sharpening)
        || info.sharpening < 0.f || info.sharpening > 1.f) {
      return Fallback(AdapterDetail::kInvalidArgument);
    }
    if (!info.ngx_succeeded || !info.output_valid) {
      return Fallback(AdapterDetail::kUnexpectedResource);
    }
    if (info.mode_generation != info.authorization_generation) {
      return Fallback(AdapterDetail::kStaleAuthorization);
    }
    if (!info.post_render_pass_boundary
        || !info.native_temporal_final_subpass
        || !info.downstream_rebinds_graphics_state) {
      return Fallback(AdapterDetail::kUnsafeCommandBufferReuse);
    }
    const auto& source = info.ngx_output;
    const auto& prepared = info.prepared_color;
    const auto& target = info.native_color_rt0;
    if (source.image == VK_NULL_HANDLE || source.view == VK_NULL_HANDLE
        || prepared.image == VK_NULL_HANDLE
        || prepared.view == VK_NULL_HANDLE
        || target.image == VK_NULL_HANDLE || target.view == VK_NULL_HANDLE
        || source.width == 0u || source.height == 0u
        || prepared.width == 0u || prepared.height == 0u
        || target.width == 0u || target.height == 0u) {
      return Fallback(AdapterDetail::kInvalidArgument);
    }
    if (source.image == prepared.image || source.view == prepared.view
        || source.image == target.image || source.view == target.view
        || prepared.image == target.image || prepared.view == target.view
        || source.width != target.width || source.height != target.height
        || prepared.width != target.width
        || prepared.height != target.height) {
      return Fallback(AdapterDetail::kUnexpectedResource);
    }
    if (source.format != kNgxOutputFormat
        || prepared.format != kNgxOutputFormat
        || target.format != kNativeColorFormat) {
      return Fallback(AdapterDetail::kUnsupportedFormat);
    }
    if (source.layout != kNgxEvaluateLayout
        || prepared.layout != kNativeConsumerLayout
        || target.layout != kNativeConsumerLayout) {
      return Fallback(AdapterDetail::kUnsupportedLayout);
    }
    if ((source.usage & VK_IMAGE_USAGE_SAMPLED_BIT) == 0u
        || (prepared.usage & VK_IMAGE_USAGE_SAMPLED_BIT) == 0u
        || (target.usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) == 0u
        || (target.usage & VK_IMAGE_USAGE_SAMPLED_BIT) == 0u) {
      return Fallback(AdapterDetail::kMissingUsage);
    }
    if (!IsSingleColorSubresource(source.subresource)
        || !IsSingleColorSubresource(prepared.subresource)
        || !IsSingleColorSubresource(target.subresource)) {
      return Fallback(AdapterDetail::kInvalidSubresource);
    }
    return Success();
  }

  AdapterResult CreateBundle(
      const AdapterCommitInfo& info,
      Bundle* bundle) {
    VkDescriptorSetAllocateInfo allocate_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1u,
        .pSetLayouts = &descriptor_set_layout,
    };
    auto result = procedures.allocate_descriptor_sets(
        device, &allocate_info, &bundle->descriptor_set);
    if (result != VK_SUCCESS) return VulkanError(result);

    VkImageView attachment = info.native_color_rt0.view;
    VkFramebufferCreateInfo framebuffer_info = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = render_pass,
        .attachmentCount = 1u,
        .pAttachments = &attachment,
        .width = info.native_color_rt0.width,
        .height = info.native_color_rt0.height,
        .layers = 1u,
    };
    result = procedures.create_framebuffer(
        device, &framebuffer_info, nullptr, &bundle->framebuffer);
    if (result != VK_SUCCESS) {
      (void)procedures.free_descriptor_sets(
          device, descriptor_pool, 1u, &bundle->descriptor_set);
      bundle->descriptor_set = VK_NULL_HANDLE;
      return VulkanError(result);
    }
    bundle->command_buffer = info.command_buffer;
    bundle->ngx_output_view = info.ngx_output.view;
    bundle->prepared_color_view = info.prepared_color.view;
    bundle->native_color_view = info.native_color_rt0.view;
    bundle->recording_generation = info.recording_generation;
    bundle->width = info.native_color_rt0.width;
    bundle->height = info.native_color_rt0.height;
    UpdateDescriptor(*bundle);
    return Success();
  }

  void UpdateDescriptor(const Bundle& bundle) noexcept {
    const std::array<VkDescriptorImageInfo, 2u> images = {{
        {sampler, bundle.ngx_output_view, kNativeConsumerLayout},
        {sampler, bundle.prepared_color_view, kNativeConsumerLayout},
    }};
    std::array<VkWriteDescriptorSet, 2u> writes = {};
    for (std::uint32_t index = 0u; index < writes.size(); ++index) {
      writes[index] = {
          .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
          .dstSet = bundle.descriptor_set,
          .dstBinding = index,
          .dstArrayElement = 0u,
          .descriptorCount = 1u,
          .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
          .pImageInfo = &images[index],
      };
    }
    procedures.update_descriptor_sets(
        device,
        static_cast<std::uint32_t>(writes.size()),
        writes.data(),
        0u,
        nullptr);
  }

  AdapterResult RefreshBundle(
      const AdapterCommitInfo& info,
      Bundle* bundle) {
    if (info.recording_generation < bundle->recording_generation) {
      return Fallback(AdapterDetail::kUnsafeCommandBufferReuse);
    }
    if (info.recording_generation == bundle->committed_generation) {
      return Fallback(AdapterDetail::kDuplicateCommit);
    }
    if (info.recording_generation == bundle->recording_generation
        && (bundle->ngx_output_view != info.ngx_output.view
            || bundle->prepared_color_view != info.prepared_color.view
            || bundle->native_color_view != info.native_color_rt0.view
            || bundle->width != info.native_color_rt0.width
            || bundle->height != info.native_color_rt0.height)) {
      return Fallback(AdapterDetail::kUnsafeCommandBufferReuse);
    }
    if (info.recording_generation == bundle->recording_generation) {
      return Success();
    }

    VkFramebuffer replacement = bundle->framebuffer;
    const bool target_changed =
        bundle->native_color_view != info.native_color_rt0.view
        || bundle->width != info.native_color_rt0.width
        || bundle->height != info.native_color_rt0.height;
    if (target_changed) {
      VkImageView attachment = info.native_color_rt0.view;
      VkFramebufferCreateInfo framebuffer_info = {
          .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
          .renderPass = render_pass,
          .attachmentCount = 1u,
          .pAttachments = &attachment,
          .width = info.native_color_rt0.width,
          .height = info.native_color_rt0.height,
          .layers = 1u,
      };
      const auto result = procedures.create_framebuffer(
          device, &framebuffer_info, nullptr, &replacement);
      if (result != VK_SUCCESS) return VulkanError(result);
    }

    if (target_changed) {
      procedures.destroy_framebuffer(device, bundle->framebuffer, nullptr);
      bundle->framebuffer = replacement;
    }
    const bool source_changed =
        bundle->ngx_output_view != info.ngx_output.view
        || bundle->prepared_color_view != info.prepared_color.view;
    bundle->ngx_output_view = info.ngx_output.view;
    bundle->prepared_color_view = info.prepared_color.view;
    bundle->native_color_view = info.native_color_rt0.view;
    bundle->recording_generation = info.recording_generation;
    bundle->width = info.native_color_rt0.width;
    bundle->height = info.native_color_rt0.height;
    if (source_changed) UpdateDescriptor(*bundle);
    return Success();
  }

  void RecordCommit(
      const AdapterCommitInfo& info,
      const Bundle& bundle) const noexcept {
    std::array<VkImageMemoryBarrier, 2u> pre_barriers = {{
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = kNgxEvaluateLayout,
            .newLayout = kNativeConsumerLayout,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = info.ngx_output.image,
            .subresourceRange = info.ngx_output.subresource,
        },
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .oldLayout = kNativeConsumerLayout,
            .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = info.native_color_rt0.image,
            .subresourceRange = info.native_color_rt0.subresource,
        },
    }};
    procedures.cmd_pipeline_barrier(
        info.command_buffer,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT
            | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
            | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_DEPENDENCY_BY_REGION_BIT,
        0u,
        nullptr,
        0u,
        nullptr,
        static_cast<std::uint32_t>(pre_barriers.size()),
        pre_barriers.data());

    VkRenderPassBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = render_pass,
        .framebuffer = bundle.framebuffer,
        .renderArea = {
            .offset = {0, 0},
            .extent = {bundle.width, bundle.height},
        },
        .clearValueCount = 0u,
        .pClearValues = nullptr,
    };
    procedures.cmd_begin_render_pass(
        info.command_buffer, &begin_info, VK_SUBPASS_CONTENTS_INLINE);
    procedures.cmd_bind_pipeline(
        info.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    procedures.cmd_bind_descriptor_sets(
        info.command_buffer,
        VK_PIPELINE_BIND_POINT_GRAPHICS,
        pipeline_layout,
        0u,
        1u,
        &bundle.descriptor_set,
        0u,
        nullptr);
    const CommitConstants commit_constants = {
        .sharpening = info.sharpening,
    };
    procedures.cmd_push_constants(
        info.command_buffer,
        pipeline_layout,
        VK_SHADER_STAGE_FRAGMENT_BIT,
        0u,
        sizeof(commit_constants),
        &commit_constants);
    VkViewport viewport = {
        .x = 0.f,
        .y = 0.f,
        .width = static_cast<float>(bundle.width),
        .height = static_cast<float>(bundle.height),
        .minDepth = 0.f,
        .maxDepth = 1.f,
    };
    VkRect2D scissor = {
        .offset = {0, 0},
        .extent = {bundle.width, bundle.height},
    };
    procedures.cmd_set_viewport(info.command_buffer, 0u, 1u, &viewport);
    procedures.cmd_set_scissor(info.command_buffer, 0u, 1u, &scissor);
    procedures.cmd_draw(info.command_buffer, 3u, 1u, 0u, 0u);
    procedures.cmd_end_render_pass(info.command_buffer);

    VkImageMemoryBarrier restore_ngx = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
        .oldLayout = kNativeConsumerLayout,
        .newLayout = kNgxEvaluateLayout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = info.ngx_output.image,
        .subresourceRange = info.ngx_output.subresource,
    };
    procedures.cmd_pipeline_barrier(
        info.command_buffer,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_DEPENDENCY_BY_REGION_BIT,
        0u,
        nullptr,
        0u,
        nullptr,
        1u,
        &restore_ngx);
  }

  void DestroySharedObjects() noexcept {
    for (auto& [command_buffer, bundle] : prepare_bundles) {
      (void)command_buffer;
      DestroyPrepareBundle(&bundle);
    }
    prepare_bundles.clear();
    for (auto& [command_buffer, bundle] : bundles) {
      (void)command_buffer;
      if (bundle.framebuffer != VK_NULL_HANDLE) {
        procedures.destroy_framebuffer(device, bundle.framebuffer, nullptr);
      }
    }
    bundles.clear();
    if (prepare_descriptor_pool != VK_NULL_HANDLE) {
      procedures.destroy_descriptor_pool(
          device, prepare_descriptor_pool, nullptr);
      prepare_descriptor_pool = VK_NULL_HANDLE;
    }
    if (prepare_pipeline != VK_NULL_HANDLE) {
      procedures.destroy_pipeline(device, prepare_pipeline, nullptr);
      prepare_pipeline = VK_NULL_HANDLE;
    }
    if (prepare_render_pass != VK_NULL_HANDLE) {
      procedures.destroy_render_pass(device, prepare_render_pass, nullptr);
      prepare_render_pass = VK_NULL_HANDLE;
    }
    if (prepare_pipeline_layout != VK_NULL_HANDLE) {
      procedures.destroy_pipeline_layout(
          device, prepare_pipeline_layout, nullptr);
      prepare_pipeline_layout = VK_NULL_HANDLE;
    }
    if (prepare_descriptor_set_layout != VK_NULL_HANDLE) {
      procedures.destroy_descriptor_set_layout(
          device, prepare_descriptor_set_layout, nullptr);
      prepare_descriptor_set_layout = VK_NULL_HANDLE;
    }
    if (descriptor_pool != VK_NULL_HANDLE) {
      procedures.destroy_descriptor_pool(device, descriptor_pool, nullptr);
      descriptor_pool = VK_NULL_HANDLE;
    }
    if (pipeline != VK_NULL_HANDLE) {
      procedures.destroy_pipeline(device, pipeline, nullptr);
      pipeline = VK_NULL_HANDLE;
    }
    if (render_pass != VK_NULL_HANDLE) {
      procedures.destroy_render_pass(device, render_pass, nullptr);
      render_pass = VK_NULL_HANDLE;
    }
    if (pipeline_layout != VK_NULL_HANDLE) {
      procedures.destroy_pipeline_layout(device, pipeline_layout, nullptr);
      pipeline_layout = VK_NULL_HANDLE;
    }
    if (descriptor_set_layout != VK_NULL_HANDLE) {
      procedures.destroy_descriptor_set_layout(
          device, descriptor_set_layout, nullptr);
      descriptor_set_layout = VK_NULL_HANDLE;
    }
    if (sampler != VK_NULL_HANDLE) {
      procedures.destroy_sampler(device, sampler, nullptr);
      sampler = VK_NULL_HANDLE;
    }
  }
};

AdapterRuntime::AdapterRuntime() : impl_(std::make_unique<Impl>()) {}

AdapterRuntime::~AdapterRuntime() {
  Shutdown();
}

AdapterResult AdapterRuntime::Initialize(
    const AdapterRuntimeCreateInfo& create_info) {
  const std::scoped_lock lock(impl_->mutex);
  if (impl_->initialized) {
    return Fallback(AdapterDetail::kAlreadyInitialized);
  }
  if (create_info.instance == VK_NULL_HANDLE
      || create_info.physical_device == VK_NULL_HANDLE
      || create_info.device == VK_NULL_HANDLE
      || create_info.get_instance_proc_addr == nullptr
      || create_info.get_device_proc_addr == nullptr
      || create_info.maximum_command_buffers == 0u
      || create_info.maximum_command_buffers
             > kMaximumCommandBuffersHardLimit
      || !IsSpirv(create_info.vertex_spirv)
      || !IsSpirv(create_info.fragment_spirv)
      || !IsSpirv(create_info.prepare_fragment_spirv)) {
    return Fallback(AdapterDetail::kInvalidArgument);
  }
  impl_->instance = create_info.instance;
  impl_->physical_device = create_info.physical_device;
  impl_->device = create_info.device;
  impl_->maximum_command_buffers = create_info.maximum_command_buffers;
  if (!impl_->LoadProcedures(
          create_info.get_instance_proc_addr,
          create_info.get_device_proc_addr)) {
    impl_->instance = VK_NULL_HANDLE;
    impl_->physical_device = VK_NULL_HANDLE;
    impl_->device = VK_NULL_HANDLE;
    return Fallback(AdapterDetail::kMissingProcedure);
  }
  impl_->procedures.get_physical_device_memory_properties(
      impl_->physical_device, &impl_->memory_properties);
  impl_->procedures.get_physical_device_properties(
      impl_->physical_device, &impl_->physical_device_properties);
  if (impl_->memory_properties.memoryTypeCount == 0u
      || !impl_->ValidateFormatSupport()) {
    impl_->instance = VK_NULL_HANDLE;
    impl_->physical_device = VK_NULL_HANDLE;
    impl_->device = VK_NULL_HANDLE;
    return Fallback(AdapterDetail::kUnsupportedFormat);
  }
  auto result = impl_->CreateSharedObjects(
      create_info.vertex_spirv, create_info.fragment_spirv);
  if (result.Succeeded()) {
    result = impl_->CreatePrepareSharedObjects(
        create_info.vertex_spirv, create_info.prepare_fragment_spirv);
  }
  if (!result.Succeeded()) {
    impl_->DestroySharedObjects();
    impl_->instance = VK_NULL_HANDLE;
    impl_->physical_device = VK_NULL_HANDLE;
    impl_->device = VK_NULL_HANDLE;
    return result;
  }
  impl_->initialized = true;
  return Success();
}

AdapterResult AdapterRuntime::Prepare(
    const AdapterPrepareInfo& prepare_info,
    AdapterPreparedFrame* prepared_frame) {
  if (prepared_frame == nullptr) {
    return Fallback(AdapterDetail::kInvalidArgument);
  }
  *prepared_frame = {};
  const std::scoped_lock lock(impl_->mutex);
  if (!impl_->initialized) {
    return Fallback(AdapterDetail::kNotInitialized);
  }
  const auto validation = impl_->ValidatePrepareInfo(prepare_info);
  if (!validation.Succeeded()) return validation;

  auto found = impl_->prepare_bundles.find(prepare_info.command_buffer);
  if (found == impl_->prepare_bundles.end()) {
    if (impl_->prepare_bundles.size()
        >= impl_->maximum_command_buffers) {
      return Fallback(AdapterDetail::kScratchCapacityExceeded);
    }
    Impl::PrepareBundle bundle = {};
    const auto created = impl_->CreatePrepareBundle(prepare_info, &bundle);
    if (!created.Succeeded()) return created;
    found = impl_->prepare_bundles.emplace(
        prepare_info.command_buffer, std::move(bundle)).first;
  } else {
    auto& bundle = found->second;
    if (prepare_info.recording_generation < bundle.recording_generation) {
      return Fallback(AdapterDetail::kUnsafeCommandBufferReuse);
    }
    if (prepare_info.recording_generation == bundle.prepared_generation) {
      return Fallback(AdapterDetail::kDuplicateCommit);
    }
    if (prepare_info.recording_generation == bundle.recording_generation) {
      return Fallback(AdapterDetail::kUnsafeCommandBufferReuse);
    }
    const bool dimensions_changed =
        bundle.color.extent.width != prepare_info.width
        || bundle.color.extent.height != prepare_info.height;
    if (dimensions_changed) {
      impl_->DestroyPrepareBundle(&bundle);
      const auto created = impl_->CreatePrepareBundle(prepare_info, &bundle);
      if (!created.Succeeded()) {
        impl_->prepare_bundles.erase(found);
        return created;
      }
    } else {
      bundle.recording_generation = prepare_info.recording_generation;
      bundle.active = false;
      bundle.tainted = true;
    }
  }

  auto& bundle = found->second;
  impl_->UpdatePrepareDescriptors(bundle, prepare_info);
  impl_->RecordPrepare(&bundle, prepare_info);
  bundle.active = true;
  bundle.prepared_generation = prepare_info.recording_generation;
  bundle.token = impl_->next_token++;
  if (impl_->next_token == 0u) impl_->next_token = 1u;

  *prepared_frame = {
      .token = bundle.token,
      .command_buffer = prepare_info.command_buffer,
      .recording_generation = prepare_info.recording_generation,
      .color = Impl::MakeCoreImageResource(bundle.color, false),
      .depth = Impl::MakeCoreImageResource(prepare_info.depth, false),
      .motion_vectors = Impl::MakeCoreImageResource(bundle.motion, false),
      .output = Impl::MakeCoreImageResource(bundle.output, true),
  };
  return Success();
}

AdapterResult AdapterRuntime::CommitAfterNgx(
    const AdapterCommitInfo& commit_info) {
  const std::scoped_lock lock(impl_->mutex);
  if (!impl_->initialized) {
    return Fallback(AdapterDetail::kNotInitialized);
  }
  const auto prepared = impl_->prepare_bundles.find(
      commit_info.command_buffer);
  if (prepared == impl_->prepare_bundles.end()
      || commit_info.prepared_token == 0u
      || prepared->second.token != commit_info.prepared_token
      || !prepared->second.active
      || prepared->second.recording_generation
             != commit_info.recording_generation) {
    return Fallback(AdapterDetail::kStalePreparedFrame);
  }
  auto& prepared_bundle = prepared->second;
  if (!commit_info.ngx_succeeded || !commit_info.output_valid) {
    prepared_bundle.active = false;
    prepared_bundle.tainted = true;
    return Fallback(AdapterDetail::kNgxEvaluationFailed);
  }
  const auto& expected_output = prepared_bundle.output;
  const auto& expected_prepared_color = prepared_bundle.color;
  if (commit_info.ngx_output.image != expected_output.image
      || commit_info.ngx_output.view != expected_output.view
      || commit_info.ngx_output.format != expected_output.format
      || commit_info.ngx_output.width != expected_output.extent.width
      || commit_info.ngx_output.height != expected_output.extent.height
      || commit_info.ngx_output.subresource.aspectMask
             != expected_output.state.range.aspectMask
      || commit_info.ngx_output.subresource.baseMipLevel
             != expected_output.state.range.baseMipLevel
      || commit_info.ngx_output.subresource.baseArrayLayer
             != expected_output.state.range.baseArrayLayer) {
    prepared_bundle.active = false;
    prepared_bundle.tainted = true;
    return Fallback(AdapterDetail::kStalePreparedFrame);
  }
  if (commit_info.prepared_color.image != expected_prepared_color.image
      || commit_info.prepared_color.view != expected_prepared_color.view
      || commit_info.prepared_color.format != expected_prepared_color.format
      || commit_info.prepared_color.width
             != expected_prepared_color.extent.width
      || commit_info.prepared_color.height
             != expected_prepared_color.extent.height
      || commit_info.prepared_color.subresource.aspectMask
             != expected_prepared_color.state.range.aspectMask
      || commit_info.prepared_color.subresource.baseMipLevel
             != expected_prepared_color.state.range.baseMipLevel
      || commit_info.prepared_color.subresource.baseArrayLayer
             != expected_prepared_color.state.range.baseArrayLayer) {
    prepared_bundle.active = false;
    prepared_bundle.tainted = true;
    return Fallback(AdapterDetail::kStalePreparedFrame);
  }
  const auto validation = impl_->ValidateCommitInfo(commit_info);
  if (!validation.Succeeded()) {
    prepared_bundle.active = false;
    prepared_bundle.tainted = true;
    return validation;
  }

  auto found = impl_->bundles.find(commit_info.command_buffer);
  if (found == impl_->bundles.end()) {
    if (impl_->bundles.size() >= impl_->maximum_command_buffers) {
      return Fallback(AdapterDetail::kScratchCapacityExceeded);
    }
    Impl::Bundle bundle = {};
    const auto created = impl_->CreateBundle(commit_info, &bundle);
    if (!created.Succeeded()) return created;
    found = impl_->bundles.emplace(
        commit_info.command_buffer, std::move(bundle)).first;
  } else {
    const auto refreshed = impl_->RefreshBundle(commit_info, &found->second);
    if (!refreshed.Succeeded()) return refreshed;
  }

  impl_->RecordCommit(commit_info, found->second);
  found->second.committed_generation = commit_info.recording_generation;
  prepared_bundle.color.state.stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
  prepared_bundle.color.state.access = VK_ACCESS_SHADER_READ_BIT;
  prepared_bundle.output.state.layout = kNgxEvaluateLayout;
  prepared_bundle.output.state.stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  prepared_bundle.output.state.access =
      VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  prepared_bundle.output.state.contents_valid = true;
  prepared_bundle.active = false;
  return Success();
}

AdapterResult AdapterRuntime::RetireCommandBuffer(
    VkCommandBuffer command_buffer) {
  if (command_buffer == VK_NULL_HANDLE) {
    return Fallback(AdapterDetail::kInvalidArgument);
  }
  const std::scoped_lock lock(impl_->mutex);
  if (!impl_->initialized) {
    return Fallback(AdapterDetail::kNotInitialized);
  }
  VkResult result = VK_SUCCESS;
  const auto prepared = impl_->prepare_bundles.find(command_buffer);
  if (prepared != impl_->prepare_bundles.end()) {
    impl_->DestroyPrepareBundle(&prepared->second);
    impl_->prepare_bundles.erase(prepared);
  }
  const auto found = impl_->bundles.find(command_buffer);
  if (found == impl_->bundles.end()) {
    return result == VK_SUCCESS ? Success() : VulkanError(result);
  }
  if (found->second.framebuffer != VK_NULL_HANDLE) {
    impl_->procedures.destroy_framebuffer(
        impl_->device, found->second.framebuffer, nullptr);
  }
  result = impl_->procedures.free_descriptor_sets(
      impl_->device,
      impl_->descriptor_pool,
      1u,
      &found->second.descriptor_set);
  impl_->bundles.erase(found);
  return result == VK_SUCCESS ? Success() : VulkanError(result);
}

void AdapterRuntime::Shutdown() noexcept {
  if (impl_ == nullptr) return;
  const std::scoped_lock lock(impl_->mutex);
  if (impl_->device == VK_NULL_HANDLE) return;
  impl_->DestroySharedObjects();
  impl_->initialized = false;
  impl_->maximum_command_buffers = 0u;
  impl_->next_token = 1u;
  impl_->memory_properties = {};
  impl_->physical_device_properties = {};
  impl_->physical_device = VK_NULL_HANDLE;
  impl_->instance = VK_NULL_HANDLE;
  impl_->device = VK_NULL_HANDLE;
}

}  // namespace renodx::games::doom2016::effects::dlss

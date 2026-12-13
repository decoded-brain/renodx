/*
 * SPDX-License-Identifier: MIT
 */

#include "ngx_runtime.hpp"

#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_vk.h>
#include <include/reshade.hpp>

#include "../../../utils/dlss/ngx_vulkan.hpp"
#include "../supported_build.hpp"

namespace renodx::games::doom2016::effects::dlss::ngx_runtime {
namespace {

namespace core = renodx::utils::dlss::vulkan;

inline constexpr char kProjectId[] =
    "f13320e5-f8b1-40b7-8383-bc24d8a77bed";
inline constexpr char kEngineVersion[] = "Build13954591";
static_assert(
    NgxPresetValue(Preset::kK)
    == static_cast<std::uint32_t>(NVSDK_NGX_DLSS_Hint_Render_Preset_K));
static_assert(
    NgxPresetValue(Preset::kL)
    == static_cast<std::uint32_t>(NVSDK_NGX_DLSS_Hint_Render_Preset_L));
static_assert(
    NgxPresetValue(Preset::kM)
    == static_cast<std::uint32_t>(NVSDK_NGX_DLSS_Hint_Render_Preset_M));

struct RuntimeContext {
  temporal::RuntimeDeviceInfo device = {};
  PFN_vkCreateCommandPool create_command_pool = nullptr;
  PFN_vkDestroyCommandPool destroy_command_pool = nullptr;
  PFN_vkAllocateCommandBuffers allocate_command_buffers = nullptr;
  PFN_vkFreeCommandBuffers free_command_buffers = nullptr;
  PFN_vkBeginCommandBuffer begin_command_buffer = nullptr;
  PFN_vkEndCommandBuffer end_command_buffer = nullptr;
  PFN_vkCreateFence create_fence = nullptr;
  PFN_vkDestroyFence destroy_fence = nullptr;
  PFN_vkWaitForFences wait_for_fences = nullptr;
  PFN_vkQueueSubmit queue_submit = nullptr;
  std::unique_ptr<core::NgxContext> ngx;
  std::uint32_t width = 0u;
  std::uint32_t height = 0u;
  Preset preset = Preset::kK;
  std::optional<Preset> failed_preset;
};

std::mutex runtime_mutex;
std::unique_ptr<RuntimeContext> runtime;
std::atomic<Status> status = Status::kUnavailable;

bool RestoreVulkanLayerDispatchPointer(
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

std::wstring GetApplicationDataPath() {
  std::wstring value(32768u, L'\0');
  const DWORD length = GetEnvironmentVariableW(
      L"LOCALAPPDATA", value.data(), static_cast<DWORD>(value.size()));
  if (length == 0u || length >= value.size()) return {};
  value.resize(length);
  std::filesystem::path path(value);
  path /= L"RenoDX";
  path /= L"DOOM2016";
  path /= L"NGX";
  std::error_code error;
  std::filesystem::create_directories(path, error);
  return error ? std::wstring{} : path.wstring();
}

NVSDK_NGX_Result InitializeProject(
    void*,
    const char* project_id,
    NVSDK_NGX_EngineType engine_type,
    const char* engine_version,
    const wchar_t* application_data_path,
    VkInstance instance,
    VkPhysicalDevice physical_device,
    VkDevice device,
    PFN_vkGetInstanceProcAddr get_instance_proc_addr,
    PFN_vkGetDeviceProcAddr get_device_proc_addr,
    const NVSDK_NGX_FeatureCommonInfo* feature_info,
    NVSDK_NGX_Version sdk_version) {
  return NVSDK_NGX_VULKAN_Init_with_ProjectID(
      project_id,
      engine_type,
      engine_version,
      application_data_path,
      instance,
      physical_device,
      device,
      get_instance_proc_addr,
      get_device_proc_addr,
      feature_info,
      sdk_version);
}

NVSDK_NGX_Result GetCapabilityParameters(
    void*, NVSDK_NGX_Parameter** parameters) {
  return NVSDK_NGX_VULKAN_GetCapabilityParameters(parameters);
}

NVSDK_NGX_Result GetParameterI(
    void*, NVSDK_NGX_Parameter* parameters, const char* name, int* value) {
  return NVSDK_NGX_Parameter_GetI(parameters, name, value);
}

NVSDK_NGX_Result QueryMode(
    void*,
    NVSDK_NGX_Parameter* parameters,
    const core::ModeQuery* query,
    core::ModeSettings* settings) {
  return NGX_DLSS_GET_OPTIMAL_SETTINGS(
      parameters,
      query->output_width,
      query->output_height,
      query->mode,
      &settings->optimal_width,
      &settings->optimal_height,
      &settings->maximum_width,
      &settings->maximum_height,
      &settings->minimum_width,
      &settings->minimum_height,
      &settings->sharpness);
}

NVSDK_NGX_Result AllocateParameters(
    void*, NVSDK_NGX_Parameter** parameters) {
  return NVSDK_NGX_VULKAN_AllocateParameters(parameters);
}

NVSDK_NGX_Result DestroyParameters(
    void*, NVSDK_NGX_Parameter* parameters) {
  return NVSDK_NGX_VULKAN_DestroyParameters(parameters);
}

NVSDK_NGX_Result CreateFeature(
    void*,
    VkDevice device,
    VkCommandBuffer command_buffer,
    NVSDK_NGX_Handle** feature,
    NVSDK_NGX_Parameter* parameters,
    const core::FeatureConfig* config) {
  const auto preset = config != nullptr
                          ? config->presets.back()
                          : NVSDK_NGX_DLSS_Hint_Render_Preset_K;
  NVSDK_NGX_Parameter_SetUI(
      parameters,
      NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA,
      static_cast<unsigned int>(preset));
  NVSDK_NGX_DLSS_Create_Params create = {};
  create.Feature.InWidth = config->render_width;
  create.Feature.InHeight = config->render_height;
  create.Feature.InTargetWidth = config->output_width;
  create.Feature.InTargetHeight = config->output_height;
  create.Feature.InPerfQualityValue = config->mode;
  create.InFeatureCreateFlags = static_cast<int>(config->create_flags);
  return NGX_VULKAN_CREATE_DLSS_EXT1(
      device,
      command_buffer,
      1u,
      1u,
      feature,
      parameters,
      &create);
}

NVSDK_NGX_Result EvaluateFeature(
    void*,
    VkCommandBuffer command_buffer,
    NVSDK_NGX_Handle* feature,
    NVSDK_NGX_Parameter* parameters,
    const core::EvaluateInfo* info) {
  auto* color = const_cast<NVSDK_NGX_Resource_VK*>(&info->color->ngx);
  auto* depth = const_cast<NVSDK_NGX_Resource_VK*>(&info->depth->ngx);
  auto* motion =
      const_cast<NVSDK_NGX_Resource_VK*>(&info->motion_vectors->ngx);
  auto* output = const_cast<NVSDK_NGX_Resource_VK*>(&info->output->ngx);
  NVSDK_NGX_VK_DLSS_Eval_Params evaluate = {};
  evaluate.Feature.pInColor = color;
  evaluate.Feature.pInOutput = output;
  evaluate.pInDepth = depth;
  evaluate.pInMotionVectors = motion;
  evaluate.pInExposureTexture = nullptr;
  evaluate.InJitterOffsetX = info->jitter_x;
  evaluate.InJitterOffsetY = info->jitter_y;
  evaluate.InRenderSubrectDimensions = {
      info->render_width, info->render_height};
  evaluate.InReset = info->reset;
  evaluate.InMVScaleX = info->motion_vector_scale_x;
  evaluate.InMVScaleY = info->motion_vector_scale_y;
  evaluate.InPreExposure = info->pre_exposure;
  evaluate.InExposureScale = info->exposure_scale;
  return NGX_VULKAN_EVALUATE_DLSS_EXT(
      command_buffer, feature, parameters, &evaluate);
}

NVSDK_NGX_Result ReleaseFeature(void*, NVSDK_NGX_Handle* feature) {
  return NVSDK_NGX_VULKAN_ReleaseFeature(feature);
}

NVSDK_NGX_Result ShutdownNgx(void*, VkDevice device) {
  return NVSDK_NGX_VULKAN_Shutdown1(device);
}

VkResult CreateCommandPool(
    void* context,
    VkDevice device,
    const VkCommandPoolCreateInfo* info,
    const VkAllocationCallbacks* allocator,
    VkCommandPool* pool) {
  return static_cast<RuntimeContext*>(context)->create_command_pool(
      device, info, allocator, pool);
}

void DestroyCommandPool(
    void* context,
    VkDevice device,
    VkCommandPool pool,
    const VkAllocationCallbacks* allocator) {
  static_cast<RuntimeContext*>(context)->destroy_command_pool(
      device, pool, allocator);
}

VkResult AllocateCommandBuffers(
    void* context,
    VkDevice device,
    const VkCommandBufferAllocateInfo* info,
    VkCommandBuffer* buffers) {
  auto* state = static_cast<RuntimeContext*>(context);
  const auto result = state->allocate_command_buffers(device, info, buffers);
  if (result != VK_SUCCESS || info == nullptr || buffers == nullptr) {
    return result;
  }
  for (std::uint32_t index = 0u; index < info->commandBufferCount; ++index) {
    if (buffers[index] == VK_NULL_HANDLE
        || !RestoreVulkanLayerDispatchPointer(device, buffers[index])) {
      return VK_ERROR_INITIALIZATION_FAILED;
    }
  }
  return result;
}

void FreeCommandBuffers(
    void* context,
    VkDevice device,
    VkCommandPool pool,
    std::uint32_t count,
    const VkCommandBuffer* buffers) {
  static_cast<RuntimeContext*>(context)->free_command_buffers(
      device, pool, count, buffers);
}

VkResult BeginCommandBuffer(
    void* context,
    VkCommandBuffer buffer,
    const VkCommandBufferBeginInfo* info) {
  return static_cast<RuntimeContext*>(context)->begin_command_buffer(
      buffer, info);
}

VkResult EndCommandBuffer(void* context, VkCommandBuffer buffer) {
  return static_cast<RuntimeContext*>(context)->end_command_buffer(buffer);
}

VkResult CreateFence(
    void* context,
    VkDevice device,
    const VkFenceCreateInfo* info,
    const VkAllocationCallbacks* allocator,
    VkFence* fence) {
  return static_cast<RuntimeContext*>(context)->create_fence(
      device, info, allocator, fence);
}

void DestroyFence(
    void* context,
    VkDevice device,
    VkFence fence,
    const VkAllocationCallbacks* allocator) {
  static_cast<RuntimeContext*>(context)->destroy_fence(
      device, fence, allocator);
}

VkResult WaitForFences(
    void* context,
    VkDevice device,
    std::uint32_t count,
    const VkFence* fences,
    VkBool32 wait_all,
    std::uint64_t timeout) {
  return static_cast<RuntimeContext*>(context)->wait_for_fences(
      device, count, fences, wait_all, timeout);
}

VkResult Submit(
    void* context,
    VkQueue queue,
    std::uint32_t count,
    const VkSubmitInfo* submits,
    VkFence fence) {
  return static_cast<RuntimeContext*>(context)->queue_submit(
      queue, count, submits, fence);
}

template <typename Procedure>
bool LoadProcedure(
    const temporal::RuntimeDeviceInfo& device,
    Procedure* procedure,
    const char* name) {
  *procedure = reinterpret_cast<Procedure>(
      device.get_device_proc_addr(device.device, name));
  return *procedure != nullptr;
}

core::FeatureConfig MakeDlaaFeatureConfig(
    std::uint32_t width,
    std::uint32_t height,
    Preset preset) {
  core::FeatureConfig config = {
      .mode = NVSDK_NGX_PerfQuality_Value_DLAA,
      .render_width = width,
      .render_height = height,
      .output_width = width,
      .output_height = height,
      .create_flags =
          NVSDK_NGX_DLSS_Feature_Flags_IsHDR
          | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure,
  };
  config.presets.back() = static_cast<NVSDK_NGX_DLSS_Hint_Render_Preset>(
      NgxPresetValue(preset));
  return config;
}

core::OperationResult ConfigurePreset(
    RuntimeContext* state,
    Preset preset) {
  if (state == nullptr || state->ngx == nullptr
      || state->width == 0u || state->height == 0u) {
    return {
        .stage = core::OperationStage::kCreateFeature,
        .ngx_result = NVSDK_NGX_Result_FAIL_InvalidParameter,
    };
  }
  if (state->failed_preset == preset) {
    return {
        .stage = core::OperationStage::kCreateFeature,
        .ngx_result = NVSDK_NGX_Result_FAIL_UnableToInitializeFeature,
    };
  }

  const auto configured = state->ngx->ConfigureCachedFeature(
      MakeDlaaFeatureConfig(state->width, state->height, preset));
  if (!configured.Succeeded()) {
    state->failed_preset = preset;
    status.store(Status::kFailed, std::memory_order_release);
    reshade::log::message(
        reshade::log::level::error,
        ("DOOM 2016 Effects NGX preset switch failed: preset="
         + std::string(PresetName(preset))
         + " stage="
         + std::to_string(static_cast<std::uint32_t>(configured.stage))
         + " ngx=" + std::to_string(configured.ngx_result)
         + " vk=" + std::to_string(configured.vk_result))
            .c_str());
    return configured;
  }

  state->preset = preset;
  state->failed_preset.reset();
  status.store(
      configured.feature_created ? Status::kFeatureCreated : Status::kReady,
      std::memory_order_release);
  reshade::log::message(
      reshade::log::level::info,
      ("DOOM 2016 Effects: NGX DLAA preset "
       + std::string(PresetName(preset))
       + (configured.feature_created
              ? " created and activated live."
              : " reactivated from the bounded feature cache."))
          .c_str());
  return configured;
}

bool InitializeRuntime(
    const temporal::RuntimeDeviceInfo& device,
    std::uint32_t width,
    std::uint32_t height,
    Preset preset) {
  if (!device.ngx_extensions_enabled || width == 0u || height == 0u) {
    return false;
  }
  auto created = std::make_unique<RuntimeContext>();
  created->device = device;
  if (!LoadProcedure(device, &created->create_command_pool, "vkCreateCommandPool")
      || !LoadProcedure(device, &created->destroy_command_pool, "vkDestroyCommandPool")
      || !LoadProcedure(device, &created->allocate_command_buffers, "vkAllocateCommandBuffers")
      || !LoadProcedure(device, &created->free_command_buffers, "vkFreeCommandBuffers")
      || !LoadProcedure(device, &created->begin_command_buffer, "vkBeginCommandBuffer")
      || !LoadProcedure(device, &created->end_command_buffer, "vkEndCommandBuffer")
      || !LoadProcedure(device, &created->create_fence, "vkCreateFence")
      || !LoadProcedure(device, &created->destroy_fence, "vkDestroyFence")
      || !LoadProcedure(device, &created->wait_for_fences, "vkWaitForFences")
      || !LoadProcedure(device, &created->queue_submit, "vkQueueSubmit")) {
    return false;
  }
  const auto data_path = GetApplicationDataPath();
  if (data_path.empty()) return false;
  core::DeviceCreateInfo create_info = {
      .instance = device.instance,
      .physical_device = device.physical_device,
      .device = device.device,
      .graphics_queue = device.queue,
      .graphics_queue_family = device.queue_family,
      .get_instance_proc_addr = device.get_instance_proc_addr,
      .get_device_proc_addr = device.get_device_proc_addr,
      .project_id = kProjectId,
      .engine_version = kEngineVersion,
      .application_data_path = data_path,
      .feature_info = nullptr,
      .sdk_version = NVSDK_NGX_Version_API,
      .ngx = {
          .context = created.get(),
          .initialize_project = &InitializeProject,
          .get_capability_parameters = &GetCapabilityParameters,
          .get_parameter_i = &GetParameterI,
          .query_mode = &QueryMode,
          .allocate_parameters = &AllocateParameters,
          .destroy_parameters = &DestroyParameters,
          .create_feature = &CreateFeature,
          .evaluate_feature = &EvaluateFeature,
          .release_feature = &ReleaseFeature,
          .shutdown = &ShutdownNgx,
      },
      .vulkan = {
          .context = created.get(),
          .create_command_pool = &CreateCommandPool,
          .destroy_command_pool = &DestroyCommandPool,
          .allocate_command_buffers = &AllocateCommandBuffers,
          .free_command_buffers = &FreeCommandBuffers,
          .begin_command_buffer = &BeginCommandBuffer,
          .end_command_buffer = &EndCommandBuffer,
          .create_fence = &CreateFence,
          .destroy_fence = &DestroyFence,
          .wait_for_fences = &WaitForFences,
      },
      .submit_context = created.get(),
      .submit = &Submit,
  };
  created->ngx = std::make_unique<core::NgxContext>(std::move(create_info));
  const auto initialize = created->ngx->Initialize();
  if (!initialize.Succeeded()) {
    reshade::log::message(
        reshade::log::level::error,
        ("DOOM 2016 Effects NGX initialization failed: stage="
         + std::to_string(static_cast<std::uint32_t>(initialize.stage))
         + " ngx=" + std::to_string(initialize.ngx_result)
         + " vk=" + std::to_string(initialize.vk_result))
            .c_str());
    return false;
  }
  core::ModeSettings mode = {};
  const auto query = created->ngx->QueryMode(
      {
          .mode = NVSDK_NGX_PerfQuality_Value_DLAA,
          .output_width = width,
          .output_height = height,
      },
      &mode);
  if (!query.Succeeded() || mode.minimum_width > width
      || mode.minimum_height > height || mode.maximum_width < width
      || mode.maximum_height < height) {
    return false;
  }
  created->width = width;
  created->height = height;
  const auto configured = ConfigurePreset(created.get(), preset);
  if (!configured.Succeeded()) {
    return false;
  }
  reshade::log::message(
      reshade::log::level::info,
      ("DOOM 2016 Effects: NGX DLAA feature configured at "
       + std::to_string(width) + "x" + std::to_string(height)
       + " (preset " + PresetName(preset) + ", automatic exposure).")
          .c_str());
  runtime = std::move(created);
  return true;
}

}  // namespace

bool EnsureConfigured(
    const temporal::RuntimeDeviceInfo& device,
    std::uint32_t width,
    std::uint32_t height,
    Preset preset) {
  const std::scoped_lock lock(runtime_mutex);
  if (runtime != nullptr && runtime->device.device == device.device
      && runtime->width == width && runtime->height == height
      && runtime->preset == preset
      && runtime->ngx != nullptr && runtime->ngx->HasFeatures()) {
    status.store(Status::kReady, std::memory_order_release);
    return true;
  }
  if (runtime != nullptr) {
    if (runtime->device.device != device.device
        || runtime->width != width || runtime->height != height) {
      status.store(Status::kFailed, std::memory_order_release);
      return false;
    }
    status.store(Status::kInitializing, std::memory_order_release);
    return ConfigurePreset(runtime.get(), preset).Succeeded();
  }
  status.store(Status::kInitializing, std::memory_order_release);
  if (!InitializeRuntime(device, width, height, preset)) {
    status.store(Status::kFailed, std::memory_order_release);
    return false;
  }
  return true;
}

EvaluationResult Evaluate(const EvaluationRequest& request) {
  const std::scoped_lock lock(runtime_mutex);
  if (runtime == nullptr || runtime->ngx == nullptr
      || request.recording_key == 0u
      || request.command_buffer == VK_NULL_HANDLE
      || request.color == nullptr || request.depth == nullptr
      || request.motion_vectors == nullptr || request.output == nullptr
      || request.render_width == 0u || request.render_height == 0u
      || request.render_width != runtime->width
      || request.render_height != runtime->height) {
    return {};
  }

  // Feature creation has already completed on a private command buffer and
  // fence. DOOM reuses recorded game command buffers, so omitting Evaluate
  // from this first recording would leave a persistent Native-only buffer in
  // the rotation. Record the first Evaluate immediately; the generic core
  // still forces reset for this feature generation.
  if (status.load(std::memory_order_acquire) == Status::kFeatureCreated) {
    status.store(Status::kReady, std::memory_order_release);
  }

  const auto result = runtime->ngx->Evaluate({
      .recording_key = request.recording_key,
      .command_buffer = request.command_buffer,
      .color = request.color,
      .depth = request.depth,
      .motion_vectors = request.motion_vectors,
      .output = request.output,
      .exposure = nullptr,
      .jitter_x = request.jitter_x,
      .jitter_y = request.jitter_y,
      .motion_vector_scale_x = request.motion_vector_scale_x,
      .motion_vector_scale_y = request.motion_vector_scale_y,
      .pre_exposure = request.pre_exposure,
      .exposure_scale = 1.f,
      .render_width = request.render_width,
      .render_height = request.render_height,
      .one_time_submit = request.one_time_submit,
      .reset = request.reset,
  });
  if (!result.Succeeded() || !result.output_valid) {
    status.store(Status::kFailed, std::memory_order_release);
  } else {
    status.store(Status::kReady, std::memory_order_release);
  }
  return {
      .operation_stage = static_cast<std::uint32_t>(result.stage),
      .ngx_result = result.ngx_result,
      .vk_result = result.vk_result,
      .feature_generation = result.feature_generation,
      .recording_epoch = result.recording_epoch,
      .feature_creation_frame = false,
      .output_valid = result.Succeeded() && result.output_valid,
  };
}

void Shutdown(VkDevice device) noexcept {
  const std::scoped_lock lock(runtime_mutex);
  if (runtime == nullptr || runtime->device.device != device) return;
  if (runtime->ngx != nullptr) runtime->ngx->Shutdown();
  runtime.reset();
  status.store(Status::kUnavailable, std::memory_order_release);
}

Status GetStatus() noexcept {
  return status.load(std::memory_order_acquire);
}

const char* GetStatusText() noexcept {
  switch (GetStatus()) {
    case Status::kInitializing:
      return "NGX Initializing";
    case Status::kInitialized:
      return "NGX Initialized";
    case Status::kFeatureCreated:
      return "NGX Feature Created";
    case Status::kReady:
      return "NGX Feature Ready";
    case Status::kFailed:
      return "NGX Unavailable";
    default:
      return "Restart Required";
  }
}

}  // namespace renodx::games::doom2016::effects::dlss::ngx_runtime

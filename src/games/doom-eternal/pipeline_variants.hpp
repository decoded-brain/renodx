#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif

#include <windows.h>

#include <detours.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <span>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <embed/shaders.h>
#include <include/reshade.hpp>

#include "../../utils/hash.hpp"
#include "./runtime_contract.hpp"
#include "./supported_build.hpp"

namespace renodx::games::doom_eternal::pipeline_variants {

inline constexpr std::uint32_t kFirstCustomToneMapType = 1u;
inline constexpr std::uint32_t kLastCustomToneMapType = 7u;
inline constexpr std::size_t kVariantCount =
    kLastCustomToneMapType - kFirstCustomToneMapType + 1u;

inline const std::array<std::span<const std::uint8_t>, kVariantCount>
    kVariantBytecode = {
        __tonemapper_psychov17,
        __tonemapper_psychov22,
        __tonemapper_psychov24,
        __tonemapper_psychov25,
        __tonemapper_psychov30,
        __tonemapper_renodrt,
        __tonemapper_sdr_extended,
};

inline constexpr std::size_t kTargetOriginalByteSize = [] {
  for (const auto& candidate : supported_build::kCandidateShaders) {
    if (candidate.crc32 == supported_build::kNativeLutBuilderShaderCrc) {
      return candidate.original_byte_size;
    }
  }
  return std::size_t{0u};
}();

static_assert(kTargetOriginalByteSize == 34420u);

static_assert(
    supported_build::kCandidateShaders.size()
    <= sizeof(std::uint32_t) * 8u);

[[nodiscard]] constexpr std::uint32_t ShaderContractBit(
    std::uint32_t crc32) {
  for (std::size_t index = 0u;
       index < supported_build::kCandidateShaders.size();
       ++index) {
    if (supported_build::kCandidateShaders[index].crc32 == crc32) {
      return 1u << index;
    }
  }
  return 0u;
}

inline constexpr std::uint32_t kIntroOutputContractBit =
    ShaderContractBit(supported_build::kIntroOutputShaderCrc);
inline constexpr std::uint32_t kNativeLutBuilderContractBit =
    ShaderContractBit(supported_build::kNativeLutBuilderShaderCrc);
inline constexpr std::uint32_t kSceneColorGradeContractBit =
    ShaderContractBit(supported_build::kSceneColorGradeShaderCrc);
inline constexpr std::uint32_t kFinalSceneUiPqContractBit =
    ShaderContractBit(supported_build::kFinalSceneUiPqShaderCrc);
inline constexpr std::uint32_t kMandatoryCustomPathContractMask =
    kNativeLutBuilderContractBit | kSceneColorGradeContractBit
    | kFinalSceneUiPqContractBit;

static_assert(kIntroOutputContractBit != 0u);
static_assert(kNativeLutBuilderContractBit != 0u);
static_assert(kSceneColorGradeContractBit != 0u);
static_assert(kFinalSceneUiPqContractBit != 0u);
static_assert(
    (kMandatoryCustomPathContractMask & kIntroOutputContractBit) == 0u);

struct CachedVariants {
  std::array<VkPipeline, kVariantCount> pipelines = {};
  std::optional<VkAllocationCallbacks> allocator;
};

struct DeviceData {
  VkDevice device = VK_NULL_HANDLE;
  PFN_vkCreateShaderModule create_shader_module = nullptr;
  PFN_vkDestroyShaderModule destroy_shader_module = nullptr;
  PFN_vkCreateComputePipelines create_compute_pipelines = nullptr;
  PFN_vkDestroyPipeline destroy_pipeline = nullptr;
  std::shared_mutex mutex;
  std::unordered_map<VkShaderModule, std::uint32_t> shader_hashes;
  std::unordered_map<VkPipeline, CachedVariants> variants;
  std::atomic_uint32_t observed_shader_contract_mask = 0u;
  std::atomic_uint32_t observed_layout_contract_mask = 0u;
  std::atomic_uint32_t observed_shader_contract_mismatch_mask = 0u;
};

struct DiagnosticStats {
  std::uint64_t created_pipelines;
  std::uint64_t selected_pipeline_binds;
  std::uint64_t failed_variant_sets;
};

inline std::shared_mutex devices_mutex;
inline std::unordered_map<VkDevice, std::shared_ptr<DeviceData>> devices;
inline PFN_vkGetInstanceProcAddr reshade_get_instance_proc_addr = nullptr;
inline PFN_vkGetDeviceProcAddr reshade_get_device_proc_addr = nullptr;
inline std::atomic_bool hooks_attached = false;
inline std::atomic_bool early_events_registered = false;
inline std::atomic_bool late_events_registered = false;
inline thread_local bool creating_or_destroying_variant = false;
inline std::atomic_uint32_t tone_map_type = 0u;
inline std::atomic_uint64_t created_pipeline_count = 0u;
inline std::atomic_uint64_t selected_pipeline_bind_count = 0u;
inline std::atomic_uint64_t failed_variant_set_count = 0u;
inline std::atomic_uint32_t first_execution_mask = 0u;
inline std::atomic_bool create_compute_hook_logged = false;
inline std::atomic_bool create_compute_reentry_logged = false;
inline thread_local bool inside_create_compute_pipeline = false;

inline std::shared_ptr<DeviceData> FindDevice(VkDevice device) {
  const std::shared_lock lock(devices_mutex);
  const auto found = devices.find(device);
  return found == devices.end() ? nullptr : found->second;
}

inline std::uint32_t ComputeShaderHash(
    const VkShaderModuleCreateInfo* create_info) {
  if (create_info == nullptr || create_info->pCode == nullptr
      || create_info->codeSize == 0u) {
    return 0u;
  }
  return renodx::utils::hash::ComputeCRC32(
      reinterpret_cast<const std::uint8_t*>(create_info->pCode),
      create_info->codeSize);
}

[[nodiscard]] constexpr const supported_build::CandidateShaderContract*
FindCandidateShaderContract(std::uint32_t crc32) {
  for (const auto& candidate : supported_build::kCandidateShaders) {
    if (candidate.crc32 == crc32) return &candidate;
  }
  return nullptr;
}

[[nodiscard]] inline bool HasCompleteVariantSet(
    const CachedVariants& cached) {
  return std::all_of(
      cached.pipelines.begin(),
      cached.pipelines.end(),
      [](VkPipeline pipeline) { return pipeline != VK_NULL_HANDLE; });
}

[[nodiscard]] inline bool DeviceHasCompatiblePass(
    const std::shared_ptr<DeviceData>& data,
    std::uint32_t shader_crc32) {
  const std::uint32_t contract_bit = ShaderContractBit(shader_crc32);
  return data != nullptr && contract_bit != 0u
         && (data->observed_shader_contract_mismatch_mask.load(
                 std::memory_order_acquire)
             & contract_bit)
                == 0u
         && (data->observed_shader_contract_mask.load(
                 std::memory_order_acquire)
             & contract_bit)
                == contract_bit
         && (data->observed_layout_contract_mask.load(
                 std::memory_order_acquire)
             & contract_bit)
                == contract_bit;
}

[[nodiscard]] inline bool DeviceHasReadyCustomPath(
    const std::shared_ptr<DeviceData>& data) {
  if (data == nullptr
      || (data->observed_shader_contract_mismatch_mask.load(
              std::memory_order_acquire)
          & kMandatoryCustomPathContractMask)
             != 0u
      || (data->observed_shader_contract_mask.load(
              std::memory_order_acquire)
          & kMandatoryCustomPathContractMask)
             != kMandatoryCustomPathContractMask
      || (data->observed_layout_contract_mask.load(
              std::memory_order_acquire)
          & kMandatoryCustomPathContractMask)
             != kMandatoryCustomPathContractMask) {
    return false;
  }

  const std::shared_lock lock(data->mutex);
  return std::any_of(
      data->variants.begin(),
      data->variants.end(),
      [](const auto& entry) { return HasCompleteVariantSet(entry.second); });
}

template <typename T>
inline const T* FindInChain(
    const void* chain,
    VkStructureType structure_type) {
  auto* current = static_cast<const VkBaseInStructure*>(chain);
  while (current != nullptr) {
    if (current->sType == structure_type) {
      return reinterpret_cast<const T*>(current);
    }
    current = current->pNext;
  }
  return nullptr;
}

inline std::uint32_t FindComputeShaderHash(
    const std::shared_ptr<DeviceData>& data,
    const VkComputePipelineCreateInfo& create_info) {
  if (create_info.stage.stage != VK_SHADER_STAGE_COMPUTE_BIT) return 0u;
  if (create_info.stage.module != VK_NULL_HANDLE) {
    const std::shared_lock lock(data->mutex);
    const auto found = data->shader_hashes.find(create_info.stage.module);
    return found == data->shader_hashes.end() ? 0u : found->second;
  }
  const auto* inline_module = FindInChain<VkShaderModuleCreateInfo>(
      create_info.stage.pNext,
      VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
  if (inline_module == nullptr
      || inline_module->codeSize != kTargetOriginalByteSize) {
    return 0u;
  }
  return ComputeShaderHash(inline_module);
}

inline void DestroyCachedVariants(
    const std::shared_ptr<DeviceData>& data,
    CachedVariants* cached) {
  if (data == nullptr || data->destroy_pipeline == nullptr
      || cached == nullptr) {
    return;
  }

  const VkAllocationCallbacks* allocator =
      cached->allocator.has_value() ? &*cached->allocator : nullptr;
  creating_or_destroying_variant = true;
  for (auto& pipeline : cached->pipelines) {
    if (pipeline == VK_NULL_HANDLE) continue;
    data->destroy_pipeline(data->device, pipeline, allocator);
    pipeline = VK_NULL_HANDLE;
  }
  creating_or_destroying_variant = false;
}

inline bool CreateExactVariant(
    const std::shared_ptr<DeviceData>& data,
    VkPipelineCache pipeline_cache,
    const VkComputePipelineCreateInfo& original,
    const VkAllocationCallbacks* allocator,
    std::span<const std::uint8_t> replacement,
    VkPipeline* output) {
  if (data == nullptr || data->create_shader_module == nullptr
      || data->destroy_shader_module == nullptr
      || data->create_compute_pipelines == nullptr
      || data->destroy_pipeline == nullptr || output == nullptr
      || replacement.empty()
      || replacement.size() % sizeof(std::uint32_t) != 0u
      || original.stage.stage != VK_SHADER_STAGE_COMPUTE_BIT
      || original.stage.module == VK_NULL_HANDLE) {
    return false;
  }
  *output = VK_NULL_HANDLE;

  // A basePipelineIndex refers to another element of the application's
  // original batch. Replaying that index in a one-element variant call would
  // no longer be the same VkComputePipelineCreateInfo contract.
  if ((original.flags & VK_PIPELINE_CREATE_DERIVATIVE_BIT) != 0u
      && original.basePipelineIndex != -1) {
    return false;
  }

  // Replacing stage.module cannot coexist with an inline module or module
  // identifier in the same stage chain without changing more than one field.
  if (FindInChain<VkShaderModuleCreateInfo>(
          original.stage.pNext,
          VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO)
      != nullptr) {
    return false;
  }
#ifdef VK_EXT_shader_module_identifier
  if (FindInChain<VkPipelineShaderStageModuleIdentifierCreateInfoEXT>(
          original.stage.pNext,
          VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_MODULE_IDENTIFIER_CREATE_INFO_EXT)
      != nullptr) {
    return false;
  }
#endif

  std::vector<std::uint32_t> replacement_words(
      replacement.size() / sizeof(std::uint32_t));
  std::memcpy(
      replacement_words.data(),
      replacement.data(),
      replacement.size());
  const VkShaderModuleCreateInfo module_info = {
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0u,
      .codeSize = replacement.size(),
      .pCode = replacement_words.data(),
  };

  VkShaderModule replacement_module = VK_NULL_HANDLE;
  creating_or_destroying_variant = true;
  const VkResult module_result = data->create_shader_module(
      data->device,
      &module_info,
      allocator,
      &replacement_module);
  creating_or_destroying_variant = false;
  if (module_result != VK_SUCCESS
      || replacement_module == VK_NULL_HANDLE) {
    return false;
  }

  VkPipelineShaderStageCreateInfo replacement_stage = original.stage;
  replacement_stage.module = replacement_module;
  VkComputePipelineCreateInfo variant = original;
  variant.stage = replacement_stage;

  creating_or_destroying_variant = true;
  const VkResult pipeline_result = data->create_compute_pipelines(
      data->device,
      pipeline_cache,
      1u,
      &variant,
      allocator,
      output);
  data->destroy_shader_module(
      data->device,
      replacement_module,
      allocator);
  if (pipeline_result != VK_SUCCESS && *output != VK_NULL_HANDLE) {
    data->destroy_pipeline(data->device, *output, allocator);
    *output = VK_NULL_HANDLE;
  }
  creating_or_destroying_variant = false;
  return pipeline_result == VK_SUCCESS && *output != VK_NULL_HANDLE;
}

inline bool BuildVariants(
    const std::shared_ptr<DeviceData>& data,
    VkPipelineCache pipeline_cache,
    const VkComputePipelineCreateInfo& create_info,
    const VkAllocationCallbacks* allocator,
    VkPipeline original_pipeline) {
  if (data == nullptr || original_pipeline == VK_NULL_HANDLE
      || !runtime_contract::IsTargetExecutable()) {
    failed_variant_set_count.fetch_add(1u, std::memory_order_relaxed);
    return false;
  }

  {
    std::ostringstream message;
    message << "DOOM Eternal HDR native LUT pipeline contract: flags=0x"
            << std::hex << create_info.flags << std::dec
            << ", base_handle=0x"
            << std::hex
            << reinterpret_cast<std::uintptr_t>(
                   create_info.basePipelineHandle)
            << std::dec
            << ", base_index=" << create_info.basePipelineIndex
            << ", stage_pnext="
            << (create_info.stage.pNext != nullptr ? "yes" : "no")
            << ", pipeline_pnext="
            << (create_info.pNext != nullptr ? "yes" : "no")
            << ", specialization="
            << (create_info.stage.pSpecializationInfo != nullptr ? "yes"
                                                                 : "no")
            << ", allocator=" << (allocator != nullptr ? "yes" : "no")
            << ".";
    reshade::log::message(
        reshade::log::level::info,
        message.str().c_str());
  }

  CachedVariants cached;
  if (allocator != nullptr) cached.allocator = *allocator;
  for (std::size_t index = 0u; index < kVariantCount; ++index) {
    if (!CreateExactVariant(
            data,
            pipeline_cache,
            create_info,
            allocator,
            kVariantBytecode[index],
            &cached.pipelines[index])) {
      failed_variant_set_count.fetch_add(1u, std::memory_order_relaxed);
      DestroyCachedVariants(data, &cached);
      reshade::log::message(
          reshade::log::level::error,
          "DOOM Eternal HDR: exact-native LUT variant creation failed; the original game pipeline remains active.");
      return false;
    }
  }

  {
    const std::unique_lock lock(data->mutex);
    if (data->variants.contains(original_pipeline)) {
      DestroyCachedVariants(data, &cached);
      return true;
    }
    data->variants.emplace(original_pipeline, std::move(cached));
  }

  created_pipeline_count.fetch_add(
      kVariantCount,
      std::memory_order_relaxed);
  reshade::log::message(
      reshade::log::level::info,
      "DOOM Eternal HDR: cached seven exact-native native-LUT VkPipelines; mode 0 retains the original game pipeline.");
  return true;
}

VKAPI_ATTR VkResult VKAPI_CALL HookCreateShaderModule(
    VkDevice device,
    const VkShaderModuleCreateInfo* create_info,
    const VkAllocationCallbacks* allocator,
    VkShaderModule* shader_module) {
  const auto data = FindDevice(device);
  const auto downstream =
      data == nullptr
          ? reinterpret_cast<PFN_vkCreateShaderModule>(
                reshade_get_device_proc_addr(device, "vkCreateShaderModule"))
          : data->create_shader_module;
  if (downstream == nullptr) return VK_ERROR_INITIALIZATION_FAILED;

  const VkResult result = downstream(
      device,
      create_info,
      allocator,
      shader_module);
  if (result != VK_SUCCESS || data == nullptr || shader_module == nullptr
      || *shader_module == VK_NULL_HANDLE || creating_or_destroying_variant
      || create_info == nullptr) {
    return result;
  }

  const std::uint32_t hash = ComputeShaderHash(create_info);
  const auto* candidate = FindCandidateShaderContract(hash);
  if (candidate == nullptr) return result;

  const std::uint32_t contract_bit = ShaderContractBit(hash);
  if (create_info->codeSize != candidate->original_byte_size) {
    const std::uint32_t previously_logged =
        data->observed_shader_contract_mismatch_mask.fetch_or(
            contract_bit,
            std::memory_order_acq_rel);
    if ((previously_logged & contract_bit) == 0u) {
      std::ostringstream message;
      message << "DOOM Eternal HDR: " << candidate->role << " shader CRC 0x"
              << std::hex << hash << std::dec << " was observed with "
              << create_info->codeSize << " bytes instead of the captured "
              << candidate->original_byte_size
              << "; this pass remains on the original game pipeline.";
      reshade::log::message(
          reshade::log::level::warning,
          message.str().c_str());
    }
    return result;
  }

  data->observed_shader_contract_mask.fetch_or(
      contract_bit,
      std::memory_order_release);
  if (hash != supported_build::kNativeLutBuilderShaderCrc) return result;

  const std::unique_lock lock(data->mutex);
  data->shader_hashes[*shader_module] = hash;
  return result;
}

VKAPI_ATTR void VKAPI_CALL HookDestroyShaderModule(
    VkDevice device,
    VkShaderModule shader_module,
    const VkAllocationCallbacks* allocator) {
  const auto data = FindDevice(device);
  const auto downstream =
      data == nullptr
          ? reinterpret_cast<PFN_vkDestroyShaderModule>(
                reshade_get_device_proc_addr(device, "vkDestroyShaderModule"))
          : data->destroy_shader_module;
  if (data != nullptr && !creating_or_destroying_variant) {
    const std::unique_lock lock(data->mutex);
    data->shader_hashes.erase(shader_module);
  }
  if (downstream != nullptr) downstream(device, shader_module, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL HookCreateComputePipelines(
    VkDevice device,
    VkPipelineCache pipeline_cache,
    std::uint32_t create_info_count,
    const VkComputePipelineCreateInfo* create_infos,
    const VkAllocationCallbacks* allocator,
    VkPipeline* pipelines) {
  const auto data = FindDevice(device);
  const auto downstream =
      data == nullptr
          ? reinterpret_cast<PFN_vkCreateComputePipelines>(
                reshade_get_device_proc_addr(
                    device,
                    "vkCreateComputePipelines"))
          : data->create_compute_pipelines;
  if (downstream == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
  if (inside_create_compute_pipeline) {
    if (!create_compute_reentry_logged.exchange(
            true,
            std::memory_order_relaxed)) {
      reshade::log::message(
          reshade::log::level::error,
          "DOOM Eternal HDR: recursive vkCreateComputePipelines interception rejected; original pipelines remain selected.");
    }
    return VK_ERROR_INITIALIZATION_FAILED;
  }

  if (!create_compute_hook_logged.exchange(true, std::memory_order_relaxed)) {
    reshade::log::message(
        reshade::log::level::info,
        "DOOM Eternal HDR: exact-native vkCreateComputePipelines interception is active and non-recursive.");
  }

  std::vector<std::uint32_t> shader_hashes(create_info_count, 0u);
  if (data != nullptr && !creating_or_destroying_variant
      && create_infos != nullptr) {
    for (std::uint32_t index = 0u; index < create_info_count; ++index) {
      shader_hashes[index] = FindComputeShaderHash(
          data,
          create_infos[index]);
    }
  }

  inside_create_compute_pipeline = true;
  const VkResult result = downstream(
      device,
      pipeline_cache,
      create_info_count,
      create_infos,
      allocator,
      pipelines);
  inside_create_compute_pipeline = false;
  if (result != VK_SUCCESS || data == nullptr
      || creating_or_destroying_variant || create_infos == nullptr
      || pipelines == nullptr) {
    return result;
  }

  for (std::uint32_t index = 0u; index < create_info_count; ++index) {
    if (shader_hashes[index]
        != supported_build::kNativeLutBuilderShaderCrc) {
      continue;
    }
    BuildVariants(
        data,
        pipeline_cache,
        create_infos[index],
        allocator,
        pipelines[index]);
  }
  return result;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HookGetDeviceProcAddr(
    VkDevice device,
    const char* name) {
  if (name == nullptr || reshade_get_device_proc_addr == nullptr) return nullptr;
  const auto downstream = reshade_get_device_proc_addr(device, name);
  if (downstream == nullptr) return nullptr;
  if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&HookGetDeviceProcAddr);
  }
  if (std::strcmp(name, "vkCreateShaderModule") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&HookCreateShaderModule);
  }
  if (std::strcmp(name, "vkDestroyShaderModule") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&HookDestroyShaderModule);
  }
  if (std::strcmp(name, "vkCreateComputePipelines") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&HookCreateComputePipelines);
  }
  return downstream;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HookGetInstanceProcAddr(
    VkInstance instance,
    const char* name) {
  if (name == nullptr || reshade_get_instance_proc_addr == nullptr) return nullptr;
  const auto downstream = reshade_get_instance_proc_addr(instance, name);
  if (std::strcmp(name, "vkGetInstanceProcAddr") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&HookGetInstanceProcAddr);
  }
  if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&HookGetDeviceProcAddr);
  }
  if (downstream == nullptr) return nullptr;
  if (std::strcmp(name, "vkCreateShaderModule") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&HookCreateShaderModule);
  }
  if (std::strcmp(name, "vkDestroyShaderModule") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&HookDestroyShaderModule);
  }
  if (std::strcmp(name, "vkCreateComputePipelines") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&HookCreateComputePipelines);
  }
  return downstream;
}

inline bool AttachEarlyHooks() {
  if (hooks_attached.load(std::memory_order_acquire)) return true;
  if (!runtime_contract::IsTargetExecutable()) return false;

  HMODULE pinned_module = nullptr;
  if (GetModuleHandleExW(
          GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
              | GET_MODULE_HANDLE_EX_FLAG_PIN,
          reinterpret_cast<LPCWSTR>(&AttachEarlyHooks),
          &pinned_module)
      == FALSE) {
    return false;
  }

  const HMODULE reshade = GetModuleHandleW(L"ReShade64.dll");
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
      "DOOM Eternal HDR: exact-native Vulkan LUT pipeline hooks attached.");
  return true;
}

inline void OnInitDevice(reshade::api::device* device) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::vulkan
      || reshade_get_device_proc_addr == nullptr) {
    return;
  }

  const auto native = reinterpret_cast<VkDevice>(device->get_native());
  auto data = std::make_shared<DeviceData>();
  data->device = native;
  data->create_shader_module =
      reinterpret_cast<PFN_vkCreateShaderModule>(
          reshade_get_device_proc_addr(native, "vkCreateShaderModule"));
  data->destroy_shader_module =
      reinterpret_cast<PFN_vkDestroyShaderModule>(
          reshade_get_device_proc_addr(native, "vkDestroyShaderModule"));
  data->create_compute_pipelines =
      reinterpret_cast<PFN_vkCreateComputePipelines>(
          reshade_get_device_proc_addr(
              native,
              "vkCreateComputePipelines"));
  data->destroy_pipeline =
      reinterpret_cast<PFN_vkDestroyPipeline>(
          reshade_get_device_proc_addr(native, "vkDestroyPipeline"));
  if (data->create_compute_pipelines
      == reinterpret_cast<PFN_vkCreateComputePipelines>(
          &HookCreateComputePipelines)) {
    reshade::log::message(
        reshade::log::level::error,
        "DOOM Eternal HDR: downstream vkCreateComputePipelines resolved to the add-on hook; exact-native variants remain disabled for this device.");
    return;
  }
  if (data->create_shader_module == nullptr
      || data->destroy_shader_module == nullptr
      || data->create_compute_pipelines == nullptr
      || data->destroy_pipeline == nullptr) {
    reshade::log::message(
        reshade::log::level::error,
        "DOOM Eternal HDR: required native Vulkan LUT pipeline functions are unavailable.");
    return;
  }

  const std::unique_lock lock(devices_mutex);
  devices[native] = std::move(data);
}

inline void OnDestroyDevice(reshade::api::device* device) {
  if (device == nullptr) return;
  const auto native = reinterpret_cast<VkDevice>(device->get_native());

  std::shared_ptr<DeviceData> data;
  {
    const std::unique_lock lock(devices_mutex);
    const auto found = devices.find(native);
    if (found == devices.end()) return;
    data = std::move(found->second);
    devices.erase(found);
  }

  std::vector<CachedVariants> variants;
  {
    const std::unique_lock lock(data->mutex);
    variants.reserve(data->variants.size());
    for (auto& [_, cached] : data->variants) {
      variants.emplace_back(std::move(cached));
    }
    data->variants.clear();
    data->shader_hashes.clear();
  }
  for (auto& cached : variants) DestroyCachedVariants(data, &cached);
}

inline void OnDestroyPipeline(
    reshade::api::device* device,
    reshade::api::pipeline pipeline) {
  if (creating_or_destroying_variant || device == nullptr
      || pipeline.handle == 0u) {
    return;
  }
  const auto data = FindDevice(
      reinterpret_cast<VkDevice>(device->get_native()));
  if (data == nullptr) return;

  CachedVariants cached;
  {
    const std::unique_lock lock(data->mutex);
    const auto found = data->variants.find(
        reinterpret_cast<VkPipeline>(pipeline.handle));
    if (found == data->variants.end()) return;
    cached = std::move(found->second);
    data->variants.erase(found);
  }
  DestroyCachedVariants(data, &cached);
}

// ReShade dispatches this callback from its vkCmdBindPipeline interception.
// Register it only after mods::shader: that earlier callback records the
// original LUT pipeline, so command_action can push the injected constants at
// dispatch time. This late callback then changes only the native compute bind.
inline void HookCmdBindPipeline(
    reshade::api::command_list* command_list,
    reshade::api::pipeline_stage stages,
    reshade::api::pipeline pipeline) {
  if (command_list == nullptr || command_list->get_device() == nullptr
      || pipeline.handle == 0u
      || (static_cast<std::uint32_t>(stages)
          & static_cast<std::uint32_t>(
              reshade::api::pipeline_stage::all_compute))
             == 0u) {
    return;
  }

  const std::uint32_t selected = tone_map_type.load(
      std::memory_order_relaxed);
  if (selected < kFirstCustomToneMapType
      || selected > kLastCustomToneMapType) {
    return;
  }

  const auto data = FindDevice(reinterpret_cast<VkDevice>(
      command_list->get_device()->get_native()));
  if (!DeviceHasReadyCustomPath(data)) return;

  VkPipeline replacement = VK_NULL_HANDLE;
  {
    const std::shared_lock lock(data->mutex);
    const auto found = data->variants.find(
        reinterpret_cast<VkPipeline>(pipeline.handle));
    if (found == data->variants.end()
        || !HasCompleteVariantSet(found->second)) {
      return;
    }
    replacement = found->second.pipelines[selected - kFirstCustomToneMapType];
  }
  if (replacement == VK_NULL_HANDLE) return;

  command_list->bind_pipeline(
      reshade::api::pipeline_stage::all_compute,
      {reinterpret_cast<std::uint64_t>(replacement)});
  selected_pipeline_bind_count.fetch_add(1u, std::memory_order_relaxed);

  const std::uint32_t execution_bit = 1u << selected;
  const std::uint32_t previous = first_execution_mask.fetch_or(
      execution_bit,
      std::memory_order_relaxed);
  if ((previous & execution_bit) == 0u) {
    const std::string message =
        "DOOM Eternal HDR: executing exact-native native-LUT tone-map mode "
        + std::to_string(selected) + ".";
    reshade::log::message(
        reshade::log::level::info,
        message.c_str());
  }
}

inline void SetToneMapType(float value) {
  std::uint32_t selected = 0u;
  if (std::isfinite(value)) {
    selected = static_cast<std::uint32_t>(std::clamp(
        std::lround(value),
        0l,
        static_cast<long>(kLastCustomToneMapType)));
  }
  tone_map_type.store(selected, std::memory_order_release);
}

[[nodiscard]] inline std::uint32_t GetToneMapType() {
  return tone_map_type.load(std::memory_order_acquire);
}

inline void RecordLayoutContract(
    reshade::api::device* device,
    std::uint32_t shader_crc32) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::vulkan) {
    return;
  }
  const std::uint32_t contract_bit = ShaderContractBit(shader_crc32);
  if (contract_bit == 0u) return;
  const auto data = FindDevice(
      reinterpret_cast<VkDevice>(device->get_native()));
  if (data == nullptr) return;
  data->observed_layout_contract_mask.fetch_or(
      contract_bit,
      std::memory_order_release);
}

[[nodiscard]] inline bool HasCompatiblePass(
    reshade::api::command_list* command_list,
    std::uint32_t shader_crc32) {
  if (command_list == nullptr || command_list->get_device() == nullptr) {
    return false;
  }
  return DeviceHasCompatiblePass(
      FindDevice(reinterpret_cast<VkDevice>(
          command_list->get_device()->get_native())),
      shader_crc32);
}

[[nodiscard]] inline bool HasReadyCustomPath(
    reshade::api::command_list* command_list) {
  if (command_list == nullptr || command_list->get_device() == nullptr) {
    return false;
  }
  const auto data = FindDevice(reinterpret_cast<VkDevice>(
      command_list->get_device()->get_native()));
  return DeviceHasReadyCustomPath(data);
}

[[nodiscard]] inline bool HasAnyReadyCustomPath() {
  std::vector<std::shared_ptr<DeviceData>> snapshot;
  {
    const std::shared_lock lock(devices_mutex);
    snapshot.reserve(devices.size());
    for (const auto& [_, data] : devices) snapshot.push_back(data);
  }
  return std::any_of(
      snapshot.begin(),
      snapshot.end(),
      [](const auto& data) { return DeviceHasReadyCustomPath(data); });
}

[[nodiscard]] inline DiagnosticStats GetDiagnosticStats() {
  return {
      .created_pipelines =
          created_pipeline_count.load(std::memory_order_relaxed),
      .selected_pipeline_binds =
          selected_pipeline_bind_count.load(std::memory_order_relaxed),
      .failed_variant_sets =
          failed_variant_set_count.load(std::memory_order_relaxed),
  };
}

inline bool UseEarly(DWORD reason) {
  if (reason == DLL_PROCESS_DETACH) {
    if (early_events_registered.exchange(
            false,
            std::memory_order_acq_rel)) {
      reshade::unregister_event<reshade::addon_event::destroy_device>(
          OnDestroyDevice);
      reshade::unregister_event<reshade::addon_event::init_device>(
          OnInitDevice);
    }
    return true;
  }
  if (reason != DLL_PROCESS_ATTACH) return true;
  if (!AttachEarlyHooks()) {
    reshade::log::message(
        reshade::log::level::error,
        "DOOM Eternal HDR: failed to attach exact-native Vulkan LUT pipeline hooks; original game pipelines remain active.");
    return false;
  }
  if (!early_events_registered.exchange(
          true,
          std::memory_order_acq_rel)) {
    reshade::register_event<reshade::addon_event::init_device>(
        OnInitDevice);
    reshade::register_event<reshade::addon_event::destroy_device>(
        OnDestroyDevice);
  }
  return true;
}

inline void UseLate(DWORD reason) {
  if (reason == DLL_PROCESS_ATTACH) {
    if (late_events_registered.exchange(true, std::memory_order_acq_rel)) {
      return;
    }
    reshade::register_event<reshade::addon_event::destroy_pipeline>(
        OnDestroyPipeline);
    reshade::register_event<reshade::addon_event::bind_pipeline>(
        HookCmdBindPipeline);
    return;
  }
  if (reason != DLL_PROCESS_DETACH
      || !late_events_registered.exchange(
          false,
          std::memory_order_acq_rel)) {
    return;
  }
  tone_map_type.store(0u, std::memory_order_release);
  reshade::unregister_event<reshade::addon_event::bind_pipeline>(
      HookCmdBindPipeline);
  reshade::unregister_event<reshade::addon_event::destroy_pipeline>(
      OnDestroyPipeline);
}

}  // namespace renodx::games::doom_eternal::pipeline_variants

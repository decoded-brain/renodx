/*
 * Copyright (C) 2025 Carlos Lopez
 * SPDX-License-Identifier: MIT
 */

#define ImTextureID                   ImU64
#define RENODX_MODS_SWAPCHAIN_VERSION 2
#define DEBUG_LEVEL_0

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <deps/imgui/imgui.h>
#include <embed/shaders.h>
#include <wrl/client.h>
#include <include/reshade.hpp>

#include "../../mods/shader.hpp"
#include "../../mods/swapchain.hpp"
#include "../../utils/dlss_hook.hpp"
#include "../../utils/platform.hpp"
#include "../../utils/settings.hpp"
#include "../../utils/swapchain.hpp"
#include "./output_state.hpp"
#include "./shared.h"
#include "./supported_build.hpp"

namespace {

namespace supported_build = renodx::games::dyinglight2::supported_build;

constexpr float kPeakSourceAutomatic = 0.f;
constexpr float kPeakSourceManual = 1.f;
constexpr float kFallbackPeakNits = 1000.f;
constexpr int kMapperSchemaVersion = 4;
constexpr float kPreToneCarrierResourceTag = 534380.f;
constexpr float kGradedCarrierResourceTag = 534381.f;
constexpr std::uint32_t kPreToneRenderTargetViewCount = 8u;
constexpr std::uint32_t kPreToneShaderResourceViewCount = 2u;
constexpr std::uint32_t kPreToneUnorderedAccessViewCount = 1u;
constexpr std::uint32_t kGradedRenderTargetViewCount = 6u;
constexpr std::uint32_t kGradedShaderResourceViewCount = 8u;
constexpr std::uint32_t kGradedUnorderedAccessViewCount = 1u;
constexpr std::array<const char*, 7u> kToneMapLabels = {
    "Dying Light 2 Vanilla",
    "PsychoV-17",
    "PsychoV-22",
    "PsychoV-24",
    "PsychoV-25",
    "PsychoV-30",
    "RenoDRT",
};
constexpr auto kCarrierUsage =
    static_cast<reshade::api::resource_usage>(0x1CCCu);

renodx::utils::resource::ResourceUpgradeInfo pre_tone_carrier_clone_target = {
    .old_format = reshade::api::format::r8g8b8a8_typeless,
    .new_format = reshade::api::format::r16g16b16a16_typeless,
    .use_resource_view_cloning = true,
    .usage = kCarrierUsage,
    .ignore_reset = true,
    .dimensions = {
        .width = renodx::utils::resource::ResourceUpgradeInfo::BACK_BUFFER,
        .height = renodx::utils::resource::ResourceUpgradeInfo::BACK_BUFFER,
        .depth = 1,
    },
    .name = "Dying Light 2 pre-tone HDR carrier",
    .resource_tag = kPreToneCarrierResourceTag,
};

renodx::utils::resource::ResourceUpgradeInfo graded_carrier_clone_target = {
    .old_format = reshade::api::format::r8g8b8a8_typeless,
    .new_format = reshade::api::format::r16g16b16a16_typeless,
    .use_resource_view_cloning = true,
    .usage = kCarrierUsage,
    .ignore_reset = true,
    .dimensions = {
        .width = renodx::utils::resource::ResourceUpgradeInfo::BACK_BUFFER,
        .height = renodx::utils::resource::ResourceUpgradeInfo::BACK_BUFFER,
        .depth = 1,
    },
    .name = "Dying Light 2 graded scene/UI HDR carrier",
    .resource_tag = kGradedCarrierResourceTag,
};

ShaderInjectData shader_injection = {
    .peak_white_nits = kFallbackPeakNits,
    .diffuse_white_nits = 203.f,
    .graphics_white_nits = 203.f,
    .swap_chain_output_preset = DYINGLIGHT2_OUTPUT_HDR10,
    .tone_map_type = DYINGLIGHT2_TONEMAP_RENO_DRT,
    .tone_map_exposure = 1.f,
    .tone_map_highlights = 1.f,
    .tone_map_shadows = 1.f,
    .tone_map_contrast = 1.f,
    .tone_map_saturation = 1.f,
    .tone_map_highlight_saturation = 1.f,
    .psychov_cone_response = 1.f,
    .psychov_exposure_match = 1.f,
    .psychov_vanilla_slope = 1.f,
    .lut_strength = 1.f,
    .lut_scaling = 1.f,
    .color_volume_mode = DYINGLIGHT2_COLOR_VOLUME_OFF,
    .color_volume_strength = 0.f,
    .wide_pipeline_mode = DYINGLIGHT2_WIDE_PIPELINE_COMPATIBILITY,
    .wide_scene_valid = 0.f,
};

float current_settings_mode = 0.f;
constexpr float requested_output_mode = DYINGLIGHT2_OUTPUT_HDR10;
float requested_tone_map_type = DYINGLIGHT2_TONEMAP_RENO_DRT;
float requested_wide_pipeline_mode = DYINGLIGHT2_WIDE_PIPELINE_COMPATIBILITY;
float requested_color_volume_mode = DYINGLIGHT2_COLOR_VOLUME_OFF;
float requested_color_volume_target =
    DYINGLIGHT2_COLOR_VOLUME_TARGET_DISPLAY_P3;
float peak_brightness_source = kPeakSourceAutomatic;
float manual_peak_nits = kFallbackPeakNits;

float boot_wide_pipeline_mode = DYINGLIGHT2_WIDE_PIPELINE_COMPATIBILITY;
bool renderer_modules_attached = false;
bool incompatible_transfer_callback_registered = false;
std::atomic_bool dlss_hooks_attached = false;
std::atomic_bool dlss_hook_worker_started = false;
HANDLE dlss_hook_worker = nullptr;
HANDLE dlss_hook_stop_event = nullptr;
bool addon_initialized = false;
bool addon_pinned = false;
bool display_state_known = false;
bool display_hdr_supported = false;
bool display_hdr_enabled = false;
bool display_warning_visible = false;
std::atomic_bool restart_required = false;
std::atomic_bool output_state_dirty = true;
std::atomic_bool final_blit_replaced_this_frame = false;
std::atomic_bool final_output_path_latched = false;
std::atomic_uint32_t final_blit_output_preset_this_frame = 0u;
std::atomic_uint64_t current_output_generation = 1u;
std::atomic_uint64_t carrier_revoke_epoch = 1u;
std::atomic_uint64_t latched_output_generation = 0u;
std::atomic_uint64_t scene_hdr_committed_generation = 0u;
std::atomic_uint64_t scene_hdr_commit_pending_generation = 0u;
std::atomic_uint64_t pre_tone_carrier_generation = 0u;
std::atomic_uint64_t graded_carrier_generation = 0u;
std::atomic_uintptr_t generation_swapchain_identity = 0u;
std::atomic_uintptr_t generation_device_identity = 0u;
std::atomic_uint32_t generation_width = 0u;
std::atomic_uint32_t generation_height = 0u;
std::atomic_bool incompatible_transfer_revoke_pending = false;
std::atomic_bool carrier_view_destroy_revoke_pending = false;
std::atomic_bool carrier_barrier_revoke_pending = false;

std::optional<float> detected_peak_nits = std::nullopt;
std::optional<reshade::api::color_space> current_color_space = std::nullopt;
std::optional<bool> sdr_color_space_supported = std::nullopt;
std::optional<bool> hdr10_color_space_supported = std::nullopt;
reshade::api::swapchain* tracked_swapchain = nullptr;
std::uintptr_t tracked_swapchain_native = 0u;
std::uintptr_t tracked_swapchain_hwnd = 0u;
std::vector<std::uint64_t> primary_back_buffer_handles;
reshade::api::device* runtime_replacement_device = nullptr;
int applied_mapper = -1;
std::atomic_int rendered_mapper = -1;
std::atomic_int reported_final_input_kind = -1;
int reported_rendered_mapper = -1;
std::uint32_t primary_width = 0u;
std::uint32_t primary_height = 0u;
std::atomic_bool pre_tone_carrier_verified = false;
std::atomic_bool graded_carrier_verified = false;
std::atomic_bool pre_tone_carrier_failure_logged = false;
std::atomic_bool graded_carrier_failure_logged = false;
std::atomic_uint64_t pre_tone_srv_clone_handle = 0u;
std::atomic_uint64_t graded_srv_clone_handle = 0u;
std::atomic_uint64_t pre_tone_srv_view_handle = 0u;
std::atomic_uint64_t graded_srv_view_handle = 0u;
std::atomic_uint64_t pre_tone_resource_handle = 0u;
std::atomic_uint64_t graded_resource_handle = 0u;
std::atomic_uint64_t filmic_pre_tone_render_target_view_handle = 0u;
std::atomic_uint64_t rational_pre_tone_render_target_view_handle = 0u;
std::atomic_uint64_t graded_render_target_view_handle = 0u;

enum class FinalInputKind : std::uint32_t {
  NATIVE_SRGB = 0u,
  ENCODED_FLOAT_CARRIER = 1u,
};

struct PendingCarrierViewIdentity {
  reshade::api::resource_view original = {0u};
  reshade::api::resource_view clone = {0u};
  reshade::api::resource_usage usage = reshade::api::resource_usage::undefined;
  reshade::api::resource_view_desc original_desc = {};
  reshade::api::resource_view_desc clone_desc = {};
};

struct PendingCarrierResourceCleanup {
  std::uint64_t generation = 0u;
  std::uint64_t revoke_epoch = 0u;
  reshade::api::device* device = nullptr;
  std::uintptr_t native_device_identity = 0u;
  reshade::api::resource resource = {0u};
  reshade::api::resource clone_resource = {0u};
  reshade::api::resource_desc original_desc = {};
  reshade::api::resource_desc clone_desc = {};
  renodx::utils::resource::ResourceUpgradeInfo* clone_target = nullptr;
  std::vector<PendingCarrierViewIdentity> views;
};

struct CarrierDescriptorBackup {
  std::uint64_t original_handle = 0u;
  std::uint64_t clone_handle = 0u;
  D3D12_CPU_DESCRIPTOR_HANDLE backup_handle = {};
  D3D12_DESCRIPTOR_HEAP_TYPE heap_type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
  reshade::api::resource_usage usage = reshade::api::resource_usage::undefined;
  reshade::api::resource_view_desc original_desc = {};
  reshade::api::resource_view_desc clone_desc = {};
  bool created_clone = false;
};

struct CarrierDescriptorTransaction {
  std::uint64_t generation = 0u;
  std::uint64_t revoke_epoch = 0u;
  std::uintptr_t swapchain_identity = 0u;
  std::uintptr_t swapchain_native = 0u;
  std::uintptr_t native_device_identity = 0u;
  std::uint32_t width = 0u;
  std::uint32_t height = 0u;
  reshade::api::device* device = nullptr;
  reshade::api::resource resource = {0u};
  reshade::api::resource clone_resource = {0u};
  reshade::api::resource_desc original_resource_desc = {};
  reshade::api::resource_desc clone_resource_desc = {};
  renodx::utils::resource::ResourceUpgradeInfo* clone_target = nullptr;
  Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtv_backup_heap;
  Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srv_uav_backup_heap;
  std::vector<CarrierDescriptorBackup> descriptors;
  std::shared_ptr<std::mutex> operation_mutex = std::make_shared<std::mutex>();
  bool created_clone_resource = false;
  bool descriptor_slots_overwritten = false;
  bool prepared = false;
  bool verified = false;
  bool committed = false;
};

struct CarrierResourceActivity {
  reshade::api::device* device = nullptr;
  std::uintptr_t native_device_identity = 0u;
  reshade::api::resource resource = {0u};
  reshade::api::resource_desc desc = {};
  reshade::api::resource_usage initial_state =
      reshade::api::resource_usage::undefined;
  reshade::api::resource_usage current_state =
      reshade::api::resource_usage::undefined;
  std::uint64_t generation = 0u;
  std::uint64_t revoke_epoch = 0u;
  renodx::utils::resource::ResourceUpgradeInfo* clone_target = nullptr;
  std::uint64_t barrier_serial = 0u;
  bool tainted_before_prepare = false;
  bool prepared = false;
};

struct PendingCarrierCandidate {
  reshade::api::device* device = nullptr;
  reshade::api::resource resource = {0u};
  renodx::utils::resource::ResourceUpgradeInfo* target = nullptr;
  std::uint64_t generation = 0u;
  std::vector<std::uint64_t> view_handles;
  bool stable_native_draw = false;
};

struct FinalBlitEligibilityToken {
  bool valid = false;
  std::uint64_t generation = 0u;
  std::uintptr_t swapchain_identity = 0u;
  std::uintptr_t device_identity = 0u;
  std::uintptr_t command_list_identity = 0u;
  std::uint32_t output_preset = 0u;
};

std::mutex carrier_descriptor_transactions_mutex;
std::vector<std::shared_ptr<CarrierDescriptorTransaction>>
    carrier_descriptor_transactions;
std::vector<std::shared_ptr<CarrierDescriptorTransaction>>
    pending_carrier_descriptor_transactions;
std::vector<std::shared_ptr<CarrierDescriptorTransaction>>
    abandoned_carrier_descriptor_transactions;
std::vector<PendingCarrierResourceCleanup> pending_carrier_resource_cleanups;
std::atomic_bool carrier_rollback_work_pending = false;
std::mutex pending_carrier_candidates_mutex;
std::vector<PendingCarrierCandidate> pending_carrier_candidates;
std::vector<std::uint64_t> rejected_carrier_candidate_handles;
std::atomic_bool carrier_candidate_work_pending = false;
std::atomic_uint64_t carrier_destroy_revoke_claimed_generation = 0u;
std::mutex carrier_resource_activities_mutex;
std::vector<CarrierResourceActivity> carrier_resource_activities;
constexpr std::size_t kCarrierActivitySnapshotCapacity = 16u;
std::array<std::atomic_uint64_t, kCarrierActivitySnapshotCapacity>
    carrier_resource_activity_handles = {};
std::atomic_uint32_t carrier_resource_activity_count = 0u;
std::atomic_uint32_t carrier_resource_activity_sequence = 0u;
std::atomic_bool carrier_resource_activity_overflow = false;
thread_local bool carrier_barrier_mirror_active = false;
thread_local FinalBlitEligibilityToken final_blit_eligibility = {};

bool HasConflictingActiveCarrierTransaction(
    const CarrierDescriptorTransaction& pending);

std::string build_status = std::string(
    supported_build::kExecutableValidationWarning);
std::string peak_brightness_status =
    "Auto: waiting for the D3D12 display; using 1000 nits fallback.";
std::string active_mapper_status = "Active mapper: waiting for the tone draw.";
std::string display_warning =
    "Windows HDR is not enabled. Enable it before launching Dying Light 2; RenoDX HDR rendering is inactive and native SDR is preserved.";

renodx::utils::settings::Setting* peak_brightness_status_setting = nullptr;
renodx::utils::settings::Setting* active_mapper_status_setting = nullptr;

bool IsHdrOutputReady() {
  return display_state_known && display_hdr_supported && display_hdr_enabled;
}

bool IsOutputInjectionValid() {
  return renodx::games::dyinglight2::IsValidFinalInjection(
      shader_injection.peak_white_nits,
      shader_injection.diffuse_white_nits,
      shader_injection.graphics_white_nits,
      shader_injection.swap_chain_output_preset);
}

bool ConsumePendingFlag(std::atomic_bool* flag) {
  return flag != nullptr && flag->load(std::memory_order_acquire)
         && flag->exchange(false, std::memory_order_acq_rel);
}

void ResetOutputColorSpaceCache() {
  current_color_space.reset();
  sdr_color_space_supported.reset();
  hdr10_color_space_supported.reset();
}

void PublishPendingCarrierRollbackStateLocked() {
  carrier_rollback_work_pending.store(
      !pending_carrier_descriptor_transactions.empty()
          || !pending_carrier_resource_cleanups.empty(),
      std::memory_order_release);
}

void PublishPendingCarrierCandidateStateLocked() {
  carrier_candidate_work_pending.store(
      !pending_carrier_candidates.empty(),
      std::memory_order_release);
}

void SetFinalInputKind(FinalInputKind kind) {
  shader_injection.wide_scene_valid = static_cast<float>(kind);
}

void ResetCarrierState();

void RevokeOutputLatch() {
  carrier_revoke_epoch.fetch_add(1u, std::memory_order_acq_rel);
  pre_tone_carrier_generation.store(0u, std::memory_order_release);
  graded_carrier_generation.store(0u, std::memory_order_release);
  pre_tone_carrier_verified.store(false, std::memory_order_release);
  graded_carrier_verified.store(false, std::memory_order_release);
  pre_tone_srv_clone_handle.store(0u, std::memory_order_release);
  graded_srv_clone_handle.store(0u, std::memory_order_release);
  pre_tone_srv_view_handle.store(0u, std::memory_order_release);
  graded_srv_view_handle.store(0u, std::memory_order_release);
  pre_tone_resource_handle.store(0u, std::memory_order_release);
  graded_resource_handle.store(0u, std::memory_order_release);
  filmic_pre_tone_render_target_view_handle.store(
      0u,
      std::memory_order_release);
  rational_pre_tone_render_target_view_handle.store(
      0u,
      std::memory_order_release);
  graded_render_target_view_handle.store(0u, std::memory_order_release);
  final_output_path_latched.store(false, std::memory_order_release);
  latched_output_generation.store(0u, std::memory_order_release);
  scene_hdr_committed_generation.store(0u, std::memory_order_release);
  scene_hdr_commit_pending_generation.store(0u, std::memory_order_release);
  SetFinalInputKind(FinalInputKind::NATIVE_SRGB);
  current_output_generation.fetch_add(1u, std::memory_order_acq_rel);
  generation_swapchain_identity.store(
      reinterpret_cast<std::uintptr_t>(tracked_swapchain),
      std::memory_order_release);
  generation_device_identity.store(
      tracked_swapchain == nullptr
          ? 0u
          : reinterpret_cast<std::uintptr_t>(tracked_swapchain->get_device()),
      std::memory_order_release);
  generation_width.store(primary_width, std::memory_order_release);
  generation_height.store(primary_height, std::memory_order_release);
  pre_tone_carrier_failure_logged.store(false, std::memory_order_release);
  graded_carrier_failure_logged.store(false, std::memory_order_release);
  output_state_dirty.store(true, std::memory_order_release);
}

void CloseCarrierGenerationGates() {
  carrier_revoke_epoch.fetch_add(1u, std::memory_order_acq_rel);
  pre_tone_carrier_generation.store(0u, std::memory_order_release);
  graded_carrier_generation.store(0u, std::memory_order_release);
  scene_hdr_committed_generation.store(0u, std::memory_order_release);
  scene_hdr_commit_pending_generation.store(0u, std::memory_order_release);
  final_output_path_latched.store(false, std::memory_order_release);
  latched_output_generation.store(0u, std::memory_order_release);
  SetFinalInputKind(FinalInputKind::NATIVE_SRGB);
  output_state_dirty.store(true, std::memory_order_release);
}

void DiscardCurrentFrameOutputEvidence() {
  final_blit_replaced_this_frame.store(false, std::memory_order_release);
  final_blit_output_preset_this_frame.store(
      static_cast<std::uint32_t>(DYINGLIGHT2_OUTPUT_SDR),
      std::memory_order_release);
}

void OnIncompatibleCarrierTransfer(
    const renodx::utils::resource::upgrade::IncompatibleTransferInfo& info) {
  const auto pre_tone_resource =
      pre_tone_resource_handle.load(std::memory_order_acquire);
  const auto graded_resource =
      graded_resource_handle.load(std::memory_order_acquire);
  if ((info.source.handle == 0u || (info.source.handle != pre_tone_resource && info.source.handle != graded_resource))
      && (info.dest.handle == 0u || (info.dest.handle != pre_tone_resource && info.dest.handle != graded_resource))) {
    return;
  }

  CloseCarrierGenerationGates();
  incompatible_transfer_revoke_pending.store(true, std::memory_order_release);
}

extern "C" IMAGE_DOS_HEADER __ImageBase;

bool PinAddonModule() {
  HMODULE pinned_module = nullptr;
  if (GetModuleHandleExW(
          GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
              | GET_MODULE_HANDLE_EX_FLAG_PIN,
          reinterpret_cast<LPCWSTR>(&__ImageBase),
          &pinned_module)
          != 0
      && pinned_module != nullptr) {
    addon_pinned = true;
    reshade::log::message(
        reshade::log::level::info,
        "Dying Light 2 pinned the add-on for early Streamline hooks.");
    return true;
  }

  if (GetModuleHandleExW(
          GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
          reinterpret_cast<LPCWSTR>(&__ImageBase),
          &pinned_module)
          != 0
      && pinned_module != nullptr) {
    addon_pinned = true;
    reshade::log::message(
        reshade::log::level::warning,
        "Dying Light 2 incremented the add-on reference count because module pinning failed.");
    return true;
  }

  reshade::log::message(
      reshade::log::level::error,
      "Dying Light 2 could not keep the add-on resident; Streamline hooks were not installed.");
  return false;
}

void OverrideDlssgOptions(
    const sl::ViewportHandle&,
    sl::DLSSGOptions& options) {
  if (options.mode == sl::DLSSGMode::eOff) return;
  if (renodx::mods::swapchain::target_format
      != reshade::api::format::r10g10b10a2_unorm) {
    return;
  }

  static std::atomic_bool logged = false;
  if (!logged.load(std::memory_order_acquire)
      && !logged.exchange(true, std::memory_order_acq_rel)) {
    std::ostringstream message;
    message << "Dying Light 2 DLSSG mode="
            << static_cast<std::uint32_t>(options.mode)
            << ", formats: color="
            << options.colorBufferFormat
            << ", HUD-less=" << options.hudLessBufferFormat
            << ", UI=" << options.uiBufferFormat
            << "; overriding active/default color to R10G10B10A2 and HUD-less to RGBA16F.";
    reshade::log::message(
        reshade::log::level::info,
        message.str().c_str());
  }
  options.colorBufferFormat = DXGI_FORMAT_R10G10B10A2_UNORM;
  options.hudLessBufferFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
}

void PreserveDlssOptions(
    const sl::ViewportHandle&,
    sl::DLSSOptions&) {
  // Dying Light 2 owns DLSS SR exposure/HDR flags. The Streamline hook is
  // attached for clone-tag redirection and DLSSG formats only.
}

void ConfigureFrameGenerationHooks() {
  if (dlss_hooks_attached.load(std::memory_order_acquire)) return;
  const auto game_directory =
      renodx::utils::platform::GetCurrentProcessPath().parent_path();
  const auto streamline_path = game_directory / "sl.interposer.dll";
  if (GetModuleHandleW(L"sl.interposer.dll") == nullptr) {
    reshade::log::message(
        reshade::log::level::error,
        "Dying Light 2 could not find sl.interposer.dll during early initialization; Frame Generation integration remains disabled.");
    return;
  }
  renodx::utils::dlss_hook::streamline_interposer_file_path =
      streamline_path.string();
  renodx::utils::dlss_hook::nvngx_dlss_file_path =
      (game_directory / "nvngx_dlss.dll").string();
  renodx::utils::dlss_hook::hook_nvngx_dlss = false;
  renodx::utils::streamline::v2::override_dlssg_set_options =
      &OverrideDlssgOptions;
  renodx::utils::streamline::v2::override_dlss_set_options =
      &PreserveDlssOptions;
  if (!renodx::utils::dlss_hook::Use(DLL_PROCESS_ATTACH)) {
    renodx::utils::streamline::v2::override_dlssg_set_options = nullptr;
    renodx::utils::streamline::v2::override_dlss_set_options = nullptr;
    reshade::log::message(
        reshade::log::level::error,
        "Dying Light 2 failed to install the Streamline hook; clone-tag redirection remains disabled.");
    return;
  }
  dlss_hooks_attached.store(true, std::memory_order_release);
}

auto WINAPI WaitForStreamlineWorker(void*) -> DWORD {
  for (std::uint32_t attempt = 0u; attempt < 10'000u; ++attempt) {
    if (dlss_hook_stop_event != nullptr
        && WaitForSingleObject(dlss_hook_stop_event, 1u)
               == WAIT_OBJECT_0) {
      return 0u;
    }
    if (GetModuleHandleW(L"sl.interposer.dll") != nullptr) {
      ConfigureFrameGenerationHooks();
      return 0u;
    }
  }
  reshade::log::message(
      reshade::log::level::warning,
      "Dying Light 2 timed out waiting for sl.interposer.dll; Frame Generation clone-tag redirection was not installed.");
  return 0u;
}

void StartFrameGenerationHookWorker() {
  if (dlss_hook_worker_started.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  dlss_hook_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (dlss_hook_stop_event == nullptr) {
    dlss_hook_worker_started.store(false, std::memory_order_release);
    reshade::log::message(
        reshade::log::level::error,
        "Dying Light 2 failed to create the Streamline worker stop event.");
    return;
  }
  dlss_hook_worker = CreateThread(
      nullptr,
      0u,
      &WaitForStreamlineWorker,
      nullptr,
      0u,
      nullptr);
  if (dlss_hook_worker == nullptr) {
    CloseHandle(dlss_hook_stop_event);
    dlss_hook_stop_event = nullptr;
    dlss_hook_worker_started.store(false, std::memory_order_release);
    reshade::log::message(
        reshade::log::level::error,
        "Dying Light 2 failed to start the early Streamline hook worker.");
    return;
  }
}

void StopFrameGenerationHookWorker() {
  if (dlss_hook_stop_event != nullptr) {
    SetEvent(dlss_hook_stop_event);
  }
  if (dlss_hook_worker != nullptr) {
    WaitForSingleObject(dlss_hook_worker, 5'000u);
    CloseHandle(dlss_hook_worker);
    dlss_hook_worker = nullptr;
  }
  if (dlss_hook_stop_event != nullptr) {
    CloseHandle(dlss_hook_stop_event);
    dlss_hook_stop_event = nullptr;
  }
  dlss_hook_worker_started.store(false, std::memory_order_release);
}

std::span<const std::uint8_t> GetToneMapVariant(int mapper) {
  switch (mapper) {
    case 0:  return __dyinglight2_tonemap_vanilla;
    case 1:  return __dyinglight2_tonemap_psychov17;
    case 2:  return __dyinglight2_tonemap_psychov22;
    case 3:  return __dyinglight2_tonemap_psychov24;
    case 4:  return __dyinglight2_tonemap_psychov25;
    case 5:  return __dyinglight2_tonemap_psychov30;
    default: return __dyinglight2_tonemap_renodrt;
  }
}

int GetSelectedMapper() {
  return std::clamp(
      static_cast<int>(std::lround(requested_tone_map_type)),
      0,
      6);
}

bool IsD3D12CommandList(reshade::api::command_list* command_list) {
  return command_list != nullptr
         && command_list->get_device() != nullptr
         && command_list->get_device()->get_api()
                == reshade::api::device_api::d3d12;
}

bool IsPotentialCarrierResourceDesc(
    const reshade::api::resource_desc& desc) {
  return desc.type == reshade::api::resource_type::texture_2d
         && desc.texture.format == reshade::api::format::r8g8b8a8_typeless
         && desc.texture.depth_or_layers == 1u && desc.texture.levels == 1u
         && desc.texture.samples == 1u && desc.usage == kCarrierUsage
         && (primary_width == 0u || desc.texture.width == primary_width)
         && (primary_height == 0u || desc.texture.height == primary_height);
}

CarrierResourceActivity* FindCarrierResourceActivityLocked(
    reshade::api::device* device,
    reshade::api::resource resource) {
  const auto found = std::find_if(
      carrier_resource_activities.begin(),
      carrier_resource_activities.end(),
      [&](const CarrierResourceActivity& activity) {
        return activity.device == device
               && activity.resource.handle == resource.handle;
      });
  return found == carrier_resource_activities.end() ? nullptr : &*found;
}

void PublishCarrierResourceActivityHandlesLocked() {
  carrier_resource_activity_sequence.fetch_add(1u, std::memory_order_acq_rel);
  const auto count = std::min(
      carrier_resource_activities.size(),
      kCarrierActivitySnapshotCapacity);
  for (std::size_t index = 0u; index < count; ++index) {
    carrier_resource_activity_handles[index].store(
        carrier_resource_activities[index].resource.handle,
        std::memory_order_relaxed);
  }
  carrier_resource_activity_count.store(
      static_cast<std::uint32_t>(count),
      std::memory_order_relaxed);
  carrier_resource_activity_overflow.store(
      carrier_resource_activities.size() > kCarrierActivitySnapshotCapacity,
      std::memory_order_relaxed);
  carrier_resource_activity_sequence.fetch_add(1u, std::memory_order_release);
}

bool HasTrackedCarrierResource(
    std::span<const reshade::api::resource> resources) {
  if (resources.empty()) return false;
  for (;;) {
    const auto sequence_before = carrier_resource_activity_sequence.load(
        std::memory_order_acquire);
    if ((sequence_before & 1u) != 0u) continue;
    const auto activity_count = carrier_resource_activity_count.load(
        std::memory_order_relaxed);
    bool found = carrier_resource_activity_overflow.load(
        std::memory_order_relaxed);
    if (!found && activity_count != 0u) {
      for (const auto resource : resources) {
        if (resource.handle == 0u) continue;
        for (std::uint32_t index = 0u; index < activity_count; ++index) {
          if (carrier_resource_activity_handles[index].load(
                  std::memory_order_relaxed)
              == resource.handle) {
            found = true;
            break;
          }
        }
        if (found) break;
      }
    }
    if (sequence_before
        == carrier_resource_activity_sequence.load(std::memory_order_acquire)) {
      return found;
    }
  }
}

bool HasTrackedCarrierResource(reshade::api::resource resource) {
  return HasTrackedCarrierResource(
      std::span<const reshade::api::resource>(&resource, 1u));
}

void PruneCarrierResourceActivitiesForPrimary() {
  if (primary_width == 0u || primary_height == 0u) return;
  std::scoped_lock lock(carrier_resource_activities_mutex);
  std::erase_if(
      carrier_resource_activities,
      [](const CarrierResourceActivity& activity) {
        return activity.desc.texture.width != primary_width
               || activity.desc.texture.height != primary_height;
      });
  PublishCarrierResourceActivityHandlesLocked();
}

void OnInitCarrierResourceActivity(
    reshade::api::device* device,
    const reshade::api::resource_desc& desc,
    const reshade::api::subresource_data*,
    reshade::api::resource_usage initial_state,
    reshade::api::resource resource) {
  if (device == nullptr || device->get_api() != reshade::api::device_api::d3d12
      || resource.handle == 0u || !IsPotentialCarrierResourceDesc(desc)) {
    return;
  }
  std::scoped_lock lock(carrier_resource_activities_mutex);
  std::erase_if(
      carrier_resource_activities,
      [&](const CarrierResourceActivity& activity) {
        return activity.device == device
               && activity.resource.handle == resource.handle;
      });
  carrier_resource_activities.push_back({
      .device = device,
      .native_device_identity = device->get_native(),
      .resource = resource,
      .desc = desc,
      .initial_state = initial_state,
      .current_state = initial_state,
  });
  PublishCarrierResourceActivityHandlesLocked();
}

void EraseCarrierResourceActivity(
    reshade::api::device* device,
    reshade::api::resource resource) {
  std::scoped_lock lock(carrier_resource_activities_mutex);
  std::erase_if(
      carrier_resource_activities,
      [&](const CarrierResourceActivity& activity) {
        return activity.device == device
               && activity.resource.handle == resource.handle;
      });
  PublishCarrierResourceActivityHandlesLocked();
}

void EraseCarrierDeviceActivities(reshade::api::device* device) {
  std::scoped_lock lock(carrier_resource_activities_mutex);
  std::erase_if(
      carrier_resource_activities,
      [&](const CarrierResourceActivity& activity) {
        return activity.device == device;
      });
  PublishCarrierResourceActivityHandlesLocked();
}

bool GetSwapchainBackBufferHandles(
    reshade::api::swapchain* swapchain,
    std::uint32_t expected_width,
    std::uint32_t expected_height,
    std::vector<std::uint64_t>* handles) {
  if (swapchain == nullptr || handles == nullptr
      || swapchain->get_device() == nullptr) {
    return false;
  }
  const auto count = swapchain->get_back_buffer_count();
  if (count == 0u) return false;
  std::vector<std::uint64_t> captured;
  captured.reserve(count);
  for (std::uint32_t index = 0u; index < count; ++index) {
    const auto back_buffer = swapchain->get_back_buffer(index);
    if (back_buffer.handle == 0u
        || std::find(captured.begin(), captured.end(), back_buffer.handle)
               != captured.end()) {
      return false;
    }
    const auto desc = swapchain->get_device()->get_resource_desc(back_buffer);
    if (desc.texture.width != expected_width
        || desc.texture.height != expected_height
        || desc.texture.format != reshade::api::format::r10g10b10a2_unorm) {
      return false;
    }
    captured.push_back(back_buffer.handle);
  }
  *handles = std::move(captured);
  return true;
}

bool IsPrimaryBackBufferHandle(std::uint64_t handle) {
  return handle != 0u
         && std::ranges::find(primary_back_buffer_handles, handle)
                != primary_back_buffer_handles.end();
}

bool HasBackBufferRenderTargetForPrimarySwapchain(
    reshade::api::command_list* command_list,
    std::uint64_t expected_generation) {
  if (command_list == nullptr || tracked_swapchain == nullptr) return false;
  auto* device = command_list->get_device();
  if (device == nullptr || device->get_api() != reshade::api::device_api::d3d12
      || device != tracked_swapchain->get_device()
      || expected_generation == 0u
      || current_output_generation.load(std::memory_order_acquire)
             != expected_generation
      || generation_swapchain_identity.load(std::memory_order_acquire)
             != reinterpret_cast<std::uintptr_t>(tracked_swapchain)
      || generation_device_identity.load(std::memory_order_acquire)
             != reinterpret_cast<std::uintptr_t>(command_list->get_device())
      || tracked_swapchain->get_native() != tracked_swapchain_native
      || reinterpret_cast<std::uintptr_t>(tracked_swapchain->get_hwnd())
             != tracked_swapchain_hwnd) {
    return false;
  }
  const auto& render_targets =
      renodx::utils::swapchain::GetRenderTargets(command_list);
  if (render_targets.empty() || render_targets.front().handle == 0u) {
    return false;
  }
  const auto resource = renodx::utils::resource::GetResourceFromView(
      device,
      render_targets.front());
  const auto back_buffer = tracked_swapchain->get_current_back_buffer();
  if (resource.handle == 0u || resource.handle != back_buffer.handle
      || !IsPrimaryBackBufferHandle(back_buffer.handle)) {
    return false;
  }
  return generation_width.load(std::memory_order_acquire) == primary_width
         && generation_height.load(std::memory_order_acquire) == primary_height
         && current_output_generation.load(std::memory_order_acquire)
                == expected_generation;
}

bool IsFullSingleSubresourceTexture2DView(
    const reshade::api::resource_view_desc& desc) {
  return desc.type == reshade::api::resource_view_type::texture_2d
         && desc.texture.first_level == 0u
         && (desc.texture.level_count == 1u
             || desc.texture.level_count == UINT32_MAX)
         && desc.texture.first_layer == 0u
         && (desc.texture.layer_count == 0u || desc.texture.layer_count == 1u
             || desc.texture.layer_count == UINT32_MAX);
}

bool IsCarrierResourceCurrent(
    std::uint64_t generation,
    std::uint64_t carrier_generation,
    std::uint64_t resource_handle,
    std::uint64_t srv_view_handle,
    std::uint64_t srv_clone_handle,
    float expected_tag,
    renodx::utils::resource::ResourceUpgradeInfo* expected_target) {
  if (generation == 0u || carrier_generation != generation
      || resource_handle == 0u || srv_view_handle == 0u
      || srv_clone_handle == 0u || expected_target == nullptr
      || tracked_swapchain == nullptr
      || generation_swapchain_identity.load(std::memory_order_acquire)
             != reinterpret_cast<std::uintptr_t>(tracked_swapchain)
      || generation_device_identity.load(std::memory_order_acquire)
             != reinterpret_cast<std::uintptr_t>(tracked_swapchain->get_device())
      || generation_width.load(std::memory_order_acquire) != primary_width
      || generation_height.load(std::memory_order_acquire) != primary_height) {
    return false;
  }

  bool resource_current = false;
  std::uint64_t resource_clone_handle = 0u;
  const reshade::api::resource resource = {resource_handle};
  renodx::utils::resource::GetResourceInfo(
      resource,
      [&](const renodx::utils::resource::ResourceInfo& info) {
        resource_clone_handle = info.clone.handle;
        resource_current = !info.destroyed && !info.is_clone
                           && info.device == tracked_swapchain->get_device()
                           && info.clone_target == expected_target
                           && info.clone_enabled
                           && info.resource_tag == expected_tag
                           && info.clone.handle != 0u
                           && info.desc.type
                                  == reshade::api::resource_type::texture_2d
                           && info.desc.texture.format
                                  == reshade::api::format::r8g8b8a8_typeless
                           && info.desc.texture.width == primary_width
                           && info.desc.texture.height == primary_height
                           && info.desc.texture.depth_or_layers == 1u
                           && info.desc.texture.levels == 1u
                           && info.desc.texture.samples == 1u
                           && info.desc.usage == kCarrierUsage;
      });
  if (!resource_current) return false;

  bool view_current = false;
  renodx::utils::resource::GetResourceViewInfo(
      {srv_view_handle},
      [&](const renodx::utils::resource::ResourceViewInfo& info) {
        view_current = !info.destroyed && !info.is_clone
                       && info.device == tracked_swapchain->get_device()
                       && info.original_resource.handle == resource_handle
                       && info.clone_target == expected_target
                       && info.clone_enabled
                       && info.clone.handle == srv_clone_handle
                       && info.clone_resource.handle == resource_clone_handle
                       && info.usage
                              == reshade::api::resource_usage::shader_resource
                       && IsFullSingleSubresourceTexture2DView(info.desc)
                       && info.desc.format
                              == reshade::api::format::r8g8b8a8_unorm_srgb;
      });
  bool clone_resource_current = false;
  if (resource_clone_handle != 0u) {
    renodx::utils::resource::GetResourceInfo(
        {resource_clone_handle},
        [&](const renodx::utils::resource::ResourceInfo& info) {
          clone_resource_current = !info.destroyed && info.is_clone
                                   && info.device
                                          == tracked_swapchain->get_device()
                                   && info.fallback.handle == resource_handle
                                   && info.desc.texture.format
                                          == reshade::api::format::r16g16b16a16_typeless;
        });
  }
  bool clone_view_current = false;
  renodx::utils::resource::GetResourceViewInfo(
      {srv_clone_handle},
      [&](const renodx::utils::resource::ResourceViewInfo& info) {
        clone_view_current = !info.destroyed && info.is_clone
                             && info.device == tracked_swapchain->get_device()
                             && info.fallback.handle == srv_view_handle
                             && info.original_resource.handle == resource_handle
                             && info.clone_resource.handle
                                    == resource_clone_handle
                             && info.desc.format
                                    == reshade::api::format::r16g16b16a16_float;
      });
  return view_current && clone_resource_current && clone_view_current
         && current_output_generation.load(std::memory_order_acquire)
                == generation;
}

bool IsCarrierChainReady() {
  const auto generation = current_output_generation.load(
      std::memory_order_acquire);
  if (!renodx::games::dyinglight2::OwnsCarrierPair(
          generation,
          reinterpret_cast<std::uintptr_t>(tracked_swapchain),
          generation_swapchain_identity.load(std::memory_order_acquire),
          pre_tone_carrier_generation.load(std::memory_order_acquire),
          graded_carrier_generation.load(std::memory_order_acquire))
      || !pre_tone_carrier_verified.load(std::memory_order_acquire)
      || !graded_carrier_verified.load(std::memory_order_acquire)) {
    return false;
  }
  return IsCarrierResourceCurrent(
             generation,
             pre_tone_carrier_generation.load(std::memory_order_acquire),
             pre_tone_resource_handle.load(std::memory_order_acquire),
             pre_tone_srv_view_handle.load(std::memory_order_acquire),
             pre_tone_srv_clone_handle.load(std::memory_order_acquire),
             kPreToneCarrierResourceTag,
             &pre_tone_carrier_clone_target)
         && IsCarrierResourceCurrent(
             generation,
             graded_carrier_generation.load(std::memory_order_acquire),
             graded_resource_handle.load(std::memory_order_acquire),
             graded_srv_view_handle.load(std::memory_order_acquire),
             graded_srv_clone_handle.load(std::memory_order_acquire),
             kGradedCarrierResourceTag,
             &graded_carrier_clone_target);
}

bool IsSceneHdrChainCommitted() {
  const auto generation = current_output_generation.load(
      std::memory_order_acquire);
  return generation != 0u
         && scene_hdr_committed_generation.load(std::memory_order_acquire)
                == generation;
}

void CommitPendingSceneHdrGeneration() {
  if (scene_hdr_commit_pending_generation.load(std::memory_order_acquire)
      == 0u) {
    return;
  }
  const auto pending_generation = scene_hdr_commit_pending_generation.exchange(
      0u,
      std::memory_order_acq_rel);
  const auto current_generation = current_output_generation.load(
      std::memory_order_acquire);
  if (pending_generation == 0u || pending_generation != current_generation
      || !IsCarrierChainReady()) {
    return;
  }
  scene_hdr_committed_generation.store(current_generation, std::memory_order_release);
}

bool IsGradedOutputCarrierReady() {
  const auto generation = current_output_generation.load(
      std::memory_order_acquire);
  return tracked_swapchain != nullptr
         && graded_carrier_verified.load(std::memory_order_acquire)
         && graded_carrier_generation.load(std::memory_order_acquire)
                == generation
         && generation_swapchain_identity.load(std::memory_order_acquire)
                == reinterpret_cast<std::uintptr_t>(tracked_swapchain)
         && generation_device_identity.load(std::memory_order_acquire)
                == reinterpret_cast<std::uintptr_t>(
                    tracked_swapchain->get_device())
         && generation_width.load(std::memory_order_acquire) == primary_width
         && generation_height.load(std::memory_order_acquire) == primary_height
         && graded_resource_handle.load(std::memory_order_acquire) != 0u
         && graded_srv_view_handle.load(std::memory_order_acquire) != 0u
         && graded_srv_clone_handle.load(std::memory_order_acquire) != 0u;
}

struct CarrierResourceViewTopology {
  std::uint32_t render_target_count = 0u;
  std::uint32_t shader_resource_count = 0u;
  std::uint32_t unordered_access_count = 0u;
  std::uint32_t unsupported_view_count = 0u;
  std::vector<std::uint64_t> clonable_view_handles;
};

bool GetCarrierResourceViewTopology(
    reshade::api::device* device,
    reshade::api::resource resource,
    CarrierResourceViewTopology* topology,
    renodx::utils::resource::ResourceUpgradeInfo** existing_target) {
  if (device == nullptr || topology == nullptr || existing_target == nullptr
      || device->get_api() != reshade::api::device_api::d3d12
      || resource.handle == 0u || primary_width == 0u
      || primary_height == 0u) {
    return false;
  }
  const auto generation = current_output_generation.load(
      std::memory_order_acquire);
  const auto swapchain_identity = reinterpret_cast<std::uintptr_t>(
      tracked_swapchain);
  if (tracked_swapchain == nullptr || device != tracked_swapchain->get_device()
      || generation_swapchain_identity.load(std::memory_order_acquire)
             != swapchain_identity
      || generation_device_identity.load(std::memory_order_acquire)
             != reinterpret_cast<std::uintptr_t>(device)
      || generation_width.load(std::memory_order_acquire) != primary_width
      || generation_height.load(std::memory_order_acquire) != primary_height
      || current_output_generation.load(std::memory_order_acquire)
             != generation) {
    return false;
  }

  reshade::api::resource_desc resource_desc = {};
  std::vector<std::uint64_t> original_view_handles;
  bool eligible = false;
  const bool found_resource = renodx::utils::resource::GetResourceInfo(
      resource,
      [&](const renodx::utils::resource::ResourceInfo& info) {
        if (info.destroyed || info.is_clone) return;
        resource_desc = info.desc;
        *existing_target = info.clone_target;
        original_view_handles.assign(
            info.resource_view_handles.begin(),
            info.resource_view_handles.end());
        eligible = true;
      });
  if (!found_resource || !eligible
      || resource_desc.type != reshade::api::resource_type::texture_2d
      || resource_desc.texture.format
             != reshade::api::format::r8g8b8a8_typeless
      || resource_desc.texture.width != primary_width
      || resource_desc.texture.height != primary_height
      || resource_desc.texture.depth_or_layers != 1u
      || resource_desc.texture.levels != 1u
      || resource_desc.texture.samples != 1u
      || resource_desc.usage != kCarrierUsage) {
    return false;
  }

  topology->clonable_view_handles.reserve(original_view_handles.size());
  for (const auto handle : original_view_handles) {
    renodx::utils::resource::GetResourceViewInfo(
        {handle},
        [&](const renodx::utils::resource::ResourceViewInfo& info) {
          if (info.destroyed || info.is_clone
              || info.original_resource.handle != resource.handle) {
            return;
          }
          if (info.usage == reshade::api::resource_usage::render_target) {
            ++topology->render_target_count;
          } else if (info.usage
                     == reshade::api::resource_usage::shader_resource) {
            ++topology->shader_resource_count;
          } else if (info.usage
                     == reshade::api::resource_usage::unordered_access) {
            ++topology->unordered_access_count;
          } else {
            ++topology->unsupported_view_count;
            return;
          }
          topology->clonable_view_handles.push_back(handle);
        });
  }
  return true;
}

bool IsExactCarrierViewDesc(
    const renodx::utils::resource::ResourceViewInfo& info,
    reshade::api::resource resource,
    renodx::utils::resource::ResourceUpgradeInfo* clone_target,
    reshade::api::resource_view_desc* clone_desc) {
  if (clone_desc == nullptr || clone_target == nullptr || info.destroyed
      || info.is_clone || info.original_resource.handle != resource.handle
      || (info.usage != reshade::api::resource_usage::render_target
          && info.usage != reshade::api::resource_usage::shader_resource
          && info.usage != reshade::api::resource_usage::unordered_access)
      || !IsFullSingleSubresourceTexture2DView(info.desc)
      || (info.desc.format != reshade::api::format::r8g8b8a8_unorm
          && info.desc.format
                 != reshade::api::format::r8g8b8a8_unorm_srgb)) {
    return false;
  }
  *clone_desc = info.desc;
  clone_desc->format = clone_target->FindViewUpgrade(
      info.usage,
      info.desc.format);
  clone_desc->texture.first_level = 0u;
  clone_desc->texture.level_count = 1u;
  clone_desc->texture.first_layer = 0u;
  clone_desc->texture.layer_count = 1u;
  return clone_desc->format == reshade::api::format::r16g16b16a16_float;
}

void ClearCarrierTransactionPublication(
    const CarrierDescriptorTransaction& transaction,
    bool discard_created_clones) {
  for (const auto& descriptor : transaction.descriptors) {
    renodx::utils::resource::UpdateResourceViewInfo(
        {descriptor.original_handle},
        [&](renodx::utils::resource::ResourceViewInfo* info) {
          if (info->is_clone || info->clone.handle != descriptor.clone_handle) {
            return;
          }
          info->clone_enabled = false;
          info->clone_can_deactivate = true;
          info->clone_target = nullptr;
          if (discard_created_clones && descriptor.created_clone) {
            info->clone = {0u};
            info->clone_desc = {};
            info->clone_resource = {0u};
          }
        });
  }
  renodx::utils::resource::UpdateResourceInfo(
      transaction.resource,
      [&](renodx::utils::resource::ResourceInfo* info) {
        if (info->is_clone
            || info->clone.handle != transaction.clone_resource.handle) {
          return;
        }
        info->clone_enabled = false;
        info->clone_can_deactivate = true;
        info->clone_target = nullptr;
        info->resource_tag = -1.f;
        if (discard_created_clones && transaction.created_clone_resource) {
          info->clone = {0u};
          info->clone_desc = {};
        }
      });
}

void DestroyUnpublishedCarrierCloneView(
    const CarrierDescriptorTransaction& transaction,
    std::uint64_t original_handle,
    std::uint64_t clone_handle) {
  if (transaction.device == nullptr || original_handle == 0u
      || clone_handle == 0u) {
    return;
  }
  renodx::utils::resource::UpdateResourceViewInfo(
      {clone_handle},
      [&](renodx::utils::resource::ResourceViewInfo* info) {
        if (info->destroyed || !info->is_clone
            || info->device != transaction.device
            || info->view.handle != clone_handle
            || info->fallback.handle != original_handle
            || info->original_resource.handle != transaction.resource.handle
            || info->clone_resource.handle
                   != transaction.clone_resource.handle
            || info->clone_target != transaction.clone_target) {
          return;
        }
        // ReShade API virtual destruction does not emit a destroy_resource_view
        // add-on event, so keep the manually published tracker entry coherent.
        info->destroyed = true;
      });
  transaction.device->destroy_resource_view({clone_handle});
}

void DestroyUnpublishedCarrierClones(
    const CarrierDescriptorTransaction& transaction) {
  if (transaction.device == nullptr) return;
  for (auto it = transaction.descriptors.rbegin();
       it != transaction.descriptors.rend();
       ++it) {
    if (it->created_clone && it->clone_handle != 0u) {
      DestroyUnpublishedCarrierCloneView(
          transaction,
          it->original_handle,
          it->clone_handle);
    }
  }
  if (transaction.created_clone_resource
      && transaction.clone_resource.handle != 0u) {
    renodx::utils::resource::UpdateResourceInfo(
        transaction.clone_resource,
        [&](renodx::utils::resource::ResourceInfo* info) {
          if (info->destroyed || !info->is_clone
              || info->device != transaction.device
              || info->resource.handle != transaction.clone_resource.handle
              || info->fallback.handle != transaction.resource.handle) {
            return;
          }
          // Like view destruction above, this virtual call has no matching
          // ReShade resource event for the manually inserted tracker entry.
          info->destroyed = true;
        });
    transaction.device->destroy_resource(transaction.clone_resource);
  }
}

bool EqualCarrierViewDesc(
    const reshade::api::resource_view_desc& left,
    const reshade::api::resource_view_desc& right) {
  return left.type == right.type && left.format == right.format
         && left.texture.first_level == right.texture.first_level
         && left.texture.level_count == right.texture.level_count
         && left.texture.first_layer == right.texture.first_layer
         && left.texture.layer_count == right.texture.layer_count;
}

bool EqualCarrierResourceDesc(
    const reshade::api::resource_desc& left,
    const reshade::api::resource_desc& right) {
  return left.type == right.type && left.heap == right.heap
         && left.usage == right.usage && left.flags == right.flags
         && left.texture.width == right.texture.width
         && left.texture.height == right.texture.height
         && left.texture.depth_or_layers == right.texture.depth_or_layers
         && left.texture.levels == right.texture.levels
         && left.texture.format == right.texture.format
         && left.texture.samples == right.texture.samples;
}

void RestoreCarrierDescriptorTransaction(
    CarrierDescriptorTransaction* transaction,
    bool discard_created_clones) {
  if (transaction == nullptr || transaction->device == nullptr) return;
  if ((!discard_created_clones && !transaction->committed)
      || transaction->generation == 0u || transaction->width == 0u
      || transaction->height == 0u
      || transaction->original_resource_desc.texture.width
             != transaction->width
      || transaction->original_resource_desc.texture.height
             != transaction->height
      || transaction->device->get_native()
             != transaction->native_device_identity
      || transaction->swapchain_identity == 0u
      || transaction->swapchain_native == 0u) {
    return;
  }
  auto* native_device = reinterpret_cast<ID3D12Device*>(
      static_cast<std::uintptr_t>(transaction->device->get_native()));
  bool original_resource_valid = false;
  renodx::utils::resource::GetResourceInfo(
      transaction->resource,
      [&](const renodx::utils::resource::ResourceInfo& info) {
        original_resource_valid =
            !info.destroyed && !info.is_clone
            && info.device == transaction->device
            && info.resource.handle == transaction->resource.handle
            && EqualCarrierResourceDesc(
                info.desc,
                transaction->original_resource_desc)
            && (discard_created_clones
                || (info.clone.handle == transaction->clone_resource.handle
                    && (info.clone_target == transaction->clone_target
                        || info.clone_target == nullptr)
                    && EqualCarrierResourceDesc(
                        info.clone_desc,
                        transaction->clone_resource_desc)));
      });
  bool clone_resource_valid = false;
  renodx::utils::resource::GetResourceInfo(
      transaction->clone_resource,
      [&](const renodx::utils::resource::ResourceInfo& info) {
        clone_resource_valid =
            !info.destroyed && info.is_clone
            && info.device == transaction->device
            && info.fallback.handle == transaction->resource.handle
            && EqualCarrierResourceDesc(
                info.desc,
                transaction->clone_resource_desc);
      });
  if (!original_resource_valid || !clone_resource_valid) {
    if (discard_created_clones) {
      DestroyUnpublishedCarrierClones(*transaction);
    }
    return;
  }
  if (native_device != nullptr && transaction->descriptor_slots_overwritten) {
    for (const auto& descriptor : transaction->descriptors) {
      bool original_view_valid = false;
      renodx::utils::resource::GetResourceViewInfo(
          {descriptor.original_handle},
          [&](const renodx::utils::resource::ResourceViewInfo& info) {
            original_view_valid =
                !info.destroyed && !info.is_clone
                && info.device == transaction->device
                && info.original_resource.handle
                       == transaction->resource.handle
                && info.usage == descriptor.usage
                && EqualCarrierViewDesc(info.desc, descriptor.original_desc)
                && (discard_created_clones
                    || (info.clone.handle == descriptor.clone_handle
                        && info.clone_resource.handle
                               == transaction->clone_resource.handle
                        && (info.clone_target == transaction->clone_target
                            || info.clone_target == nullptr)
                        && EqualCarrierViewDesc(
                            info.clone_desc,
                            descriptor.clone_desc)));
          });
      bool clone_view_valid = false;
      renodx::utils::resource::GetResourceViewInfo(
          {descriptor.clone_handle},
          [&](const renodx::utils::resource::ResourceViewInfo& info) {
            clone_view_valid =
                !info.destroyed && info.is_clone
                && info.device == transaction->device
                && info.fallback.handle == descriptor.original_handle
                && info.original_resource.handle
                       == transaction->resource.handle
                && info.clone_resource.handle
                       == transaction->clone_resource.handle
                && info.usage == descriptor.usage
                && EqualCarrierViewDesc(info.desc, descriptor.clone_desc);
          });
      const auto expected_heap_type =
          descriptor.usage == reshade::api::resource_usage::render_target
              ? D3D12_DESCRIPTOR_HEAP_TYPE_RTV
              : D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
      if (!original_view_valid || !clone_view_valid
          || descriptor.heap_type != expected_heap_type
          || descriptor.backup_handle.ptr == 0u) {
        continue;
      }
      native_device->CopyDescriptorsSimple(
          1u,
          {static_cast<SIZE_T>(descriptor.original_handle)},
          descriptor.backup_handle,
          descriptor.heap_type);
    }
  }
  ClearCarrierTransactionPublication(
      *transaction,
      discard_created_clones);
  if (discard_created_clones) {
    DestroyUnpublishedCarrierClones(*transaction);
  }
}

bool IsCarrierTransactionCommitCurrent(
    const std::shared_ptr<CarrierDescriptorTransaction>& transaction,
    std::uint64_t generation) {
  if (transaction == nullptr || tracked_swapchain == nullptr
      || transaction->generation != generation
      || transaction->revoke_epoch
             != carrier_revoke_epoch.load(std::memory_order_acquire)
      || current_output_generation.load(std::memory_order_acquire)
             != generation
      || transaction->device != tracked_swapchain->get_device()
      || transaction->native_device_identity
             != tracked_swapchain->get_device()->get_native()
      || transaction->swapchain_identity
             != reinterpret_cast<std::uintptr_t>(tracked_swapchain)
      || transaction->swapchain_native != tracked_swapchain_native
      || transaction->width != primary_width
      || transaction->height != primary_height) {
    return false;
  }
  bool transaction_current = false;
  {
    std::scoped_lock lock(carrier_descriptor_transactions_mutex);
    transaction_current =
        std::find(
            carrier_descriptor_transactions.begin(),
            carrier_descriptor_transactions.end(),
            transaction)
            != carrier_descriptor_transactions.end()
        && !transaction->committed;
  }
  return transaction_current
         && transaction->revoke_epoch
                == carrier_revoke_epoch.load(std::memory_order_acquire)
         && current_output_generation.load(std::memory_order_acquire)
                == generation;
}

bool IsDescriptorCommitTargetLive(
    const CarrierDescriptorTransaction& transaction,
    const CarrierDescriptorBackup& descriptor) {
  bool original_view_valid = false;
  renodx::utils::resource::GetResourceViewInfo(
      {descriptor.original_handle},
      [&](const renodx::utils::resource::ResourceViewInfo& info) {
        original_view_valid =
            !info.destroyed && !info.is_clone
            && info.device == transaction.device
            && info.original_resource.handle == transaction.resource.handle
            && info.usage == descriptor.usage
            && info.clone_target == nullptr && !info.clone_enabled
            && (info.clone.handle == 0u
                || info.clone.handle == descriptor.clone_handle)
            && EqualCarrierViewDesc(info.desc, descriptor.original_desc);
      });
  bool clone_view_valid = false;
  renodx::utils::resource::GetResourceViewInfo(
      {descriptor.clone_handle},
      [&](const renodx::utils::resource::ResourceViewInfo& info) {
        clone_view_valid =
            !info.destroyed && info.is_clone
            && info.device == transaction.device
            && info.fallback.handle == descriptor.original_handle
            && info.original_resource.handle == transaction.resource.handle
            && info.clone_resource.handle == transaction.clone_resource.handle
            && info.usage == descriptor.usage
            && EqualCarrierViewDesc(info.desc, descriptor.clone_desc);
      });
  return original_view_valid && clone_view_valid;
}

bool HasExactLiveOriginalCarrierViewSet(
    reshade::api::resource resource,
    std::span<const std::uint64_t> expected_view_handles) {
  std::vector<std::uint64_t> tracked_view_handles;
  const bool resource_found = renodx::utils::resource::GetResourceInfo(
      resource,
      [&](const renodx::utils::resource::ResourceInfo& info) {
        tracked_view_handles.assign(
            info.resource_view_handles.begin(),
            info.resource_view_handles.end());
      });
  if (!resource_found) return false;
  std::vector<std::uint64_t> live_view_handles;
  live_view_handles.reserve(tracked_view_handles.size());
  for (const auto handle : tracked_view_handles) {
    renodx::utils::resource::GetResourceViewInfo(
        {handle},
        [&](const renodx::utils::resource::ResourceViewInfo& info) {
          if (!info.destroyed && !info.is_clone
              && info.original_resource.handle == resource.handle) {
            live_view_handles.push_back(handle);
          }
        });
  }
  std::vector<std::uint64_t> sorted_expected_view_handles(
      expected_view_handles.begin(),
      expected_view_handles.end());
  std::sort(live_view_handles.begin(), live_view_handles.end());
  std::sort(
      sorted_expected_view_handles.begin(),
      sorted_expected_view_handles.end());
  return live_view_handles == sorted_expected_view_handles;
}

bool RunD3D12CarrierTransaction(
    reshade::api::device* device,
    reshade::api::resource resource,
    renodx::utils::resource::ResourceUpgradeInfo* clone_target,
    std::vector<std::uint64_t> view_handles,
    std::uint64_t generation,
    bool prepare_only,
    reshade::api::resource_usage preparation_state,
    const char** failure_stage) {
  if (failure_stage != nullptr) *failure_stage = "none";
  const auto fail = [&](const char* stage) {
    if (failure_stage != nullptr) *failure_stage = stage;
    return false;
  };
  auto* native_device = device == nullptr
                            ? nullptr
                            : reinterpret_cast<ID3D12Device*>(
                                  static_cast<std::uintptr_t>(
                                      device->get_native()));
  if (native_device == nullptr || resource.handle == 0u
      || clone_target == nullptr || view_handles.empty()
      || generation == 0u) {
    return fail("invalid-input-contract");
  }
  std::sort(view_handles.begin(), view_handles.end());

  std::shared_ptr<CarrierDescriptorTransaction> committed;
  reshade::api::resource_desc original_desc = {};
  reshade::api::resource_desc clone_resource_desc = {};
  if (!prepare_only) {
    std::scoped_lock transactions_lock(carrier_descriptor_transactions_mutex);
    const auto prepared = std::find_if(
        carrier_descriptor_transactions.begin(),
        carrier_descriptor_transactions.end(),
        [&](const std::shared_ptr<CarrierDescriptorTransaction>& transaction) {
          return transaction != nullptr && transaction->prepared
                 && transaction->verified && !transaction->committed
                 && transaction->device == device
                 && transaction->resource.handle == resource.handle
                 && transaction->clone_target == clone_target
                 && transaction->generation == generation;
        });
    if (prepared != carrier_descriptor_transactions.end()) {
      committed = *prepared;
      original_desc = committed->original_resource_desc;
      clone_resource_desc = committed->clone_resource_desc;
    }
  }
  if (!prepare_only && committed == nullptr) {
    return fail("prepared-transaction-missing");
  }

  if (committed == nullptr) {
  CarrierDescriptorTransaction transaction = {
      .generation = generation,
      .revoke_epoch = carrier_revoke_epoch.load(std::memory_order_acquire),
      .swapchain_identity = reinterpret_cast<std::uintptr_t>(tracked_swapchain),
      .swapchain_native = tracked_swapchain_native,
      .native_device_identity = device->get_native(),
      .width = primary_width,
      .height = primary_height,
      .device = device,
      .resource = resource,
      .clone_target = clone_target,
  };
  reshade::api::resource_usage tracked_initial_state =
      reshade::api::resource_usage::undefined;
  bool original_resource_valid = false;
  renodx::utils::resource::GetResourceInfo(
      resource,
      [&](const renodx::utils::resource::ResourceInfo& info) {
        original_desc = info.desc;
        tracked_initial_state = info.initial_state;
        transaction.clone_resource = info.clone;
        original_resource_valid =
            !info.destroyed && !info.is_clone && info.device == device
            && info.clone_target == nullptr && !info.clone_enabled
            && info.resource_tag == -1.f
            && info.desc.type == reshade::api::resource_type::texture_2d
            && info.desc.texture.format
                   == reshade::api::format::r8g8b8a8_typeless
            && info.desc.texture.width == primary_width
            && info.desc.texture.height == primary_height
            && info.desc.texture.depth_or_layers == 1u
            && info.desc.texture.levels == 1u
            && info.desc.texture.samples == 1u
            && info.desc.usage == kCarrierUsage;
      });
  if (!original_resource_valid || tracked_initial_state != preparation_state) {
    return fail("original-resource-state-contract");
  }

  clone_resource_desc = original_desc;
  clone_resource_desc.texture.format = clone_target->new_format;
  clone_resource_desc.flags = reshade::api::resource_flags::none;
  transaction.original_resource_desc = original_desc;
  transaction.clone_resource_desc = clone_resource_desc;
  if (transaction.clone_resource.handle == 0u) {
    if (!device->create_resource(
            clone_resource_desc,
            nullptr,
            preparation_state,
            &transaction.clone_resource,
            nullptr)) {
      return fail("clone-resource-create");
    }
    transaction.created_clone_resource = true;
    renodx::utils::resource::UpsertResourceInfo(
        transaction.clone_resource,
        [&](renodx::utils::resource::ResourceInfo* info, bool) {
          *info = {
              .device = device,
              .desc = clone_resource_desc,
              .fallback_desc = original_desc,
              .resource = transaction.clone_resource,
              .fallback = resource,
              .is_clone = true,
              .extra_vram = renodx::utils::resource::ComputeTextureSize(
                  clone_resource_desc),
              .initial_state = preparation_state,
          };
        });
  }

  bool clone_resource_valid = false;
  renodx::utils::resource::GetResourceInfo(
      transaction.clone_resource,
      [&](const renodx::utils::resource::ResourceInfo& info) {
        clone_resource_valid = !info.destroyed && info.is_clone
                               && info.device == device
                               && info.fallback.handle == resource.handle
                               && info.desc.type
                                      == reshade::api::resource_type::texture_2d
                               && info.desc.texture.format
                                      == reshade::api::format::r16g16b16a16_typeless
                               && info.desc.texture.width == primary_width
                               && info.desc.texture.height == primary_height
                               && info.desc.texture.depth_or_layers == 1u
                               && info.desc.texture.levels == 1u
                               && info.desc.texture.samples == 1u;
      });
  if (!clone_resource_valid) {
    DestroyUnpublishedCarrierClones(transaction);
    return fail("clone-resource-contract");
  }

  transaction.descriptors.reserve(view_handles.size());
  std::uint32_t render_target_count = 0u;
  std::uint32_t shader_resource_count = 0u;
  std::uint32_t unordered_access_count = 0u;
  for (const auto original_handle : view_handles) {
    renodx::utils::resource::ResourceViewInfo original_view_info = {};
    bool original_view_valid = false;
    renodx::utils::resource::GetResourceViewInfo(
        {original_handle},
        [&](const renodx::utils::resource::ResourceViewInfo& info) {
          original_view_info = info;
          original_view_valid = IsExactCarrierViewDesc(
              info,
              resource,
              clone_target,
              &original_view_info.clone_desc);
        });
    if (!original_view_valid || original_view_info.clone_target != nullptr
        || original_view_info.clone_enabled) {
      DestroyUnpublishedCarrierClones(transaction);
      return fail("original-view-contract");
    }

    reshade::api::resource_view clone_view = original_view_info.clone;
    bool created_clone = false;
    if (clone_view.handle == 0u) {
      if (!device->create_resource_view(
              transaction.clone_resource,
              original_view_info.usage,
              original_view_info.clone_desc,
              &clone_view)) {
        DestroyUnpublishedCarrierClones(transaction);
        return fail("clone-view-create");
      }
      created_clone = true;
      renodx::utils::resource::UpsertResourceViewInfo(
          clone_view,
          [&](renodx::utils::resource::ResourceViewInfo* info, bool) {
            *info = {
                .device = device,
                .desc = original_view_info.clone_desc,
                .fallback_desc = original_view_info.desc,
                .view = clone_view,
                .fallback = {original_handle},
                .original_resource = resource,
                .clone_resource = transaction.clone_resource,
                .clone_target = clone_target,
                .usage = original_view_info.usage,
                .is_clone = true,
            };
          });
    }

    bool clone_view_valid = false;
    renodx::utils::resource::GetResourceViewInfo(
        clone_view,
        [&](const renodx::utils::resource::ResourceViewInfo& info) {
          clone_view_valid =
              !info.destroyed && info.is_clone && info.device == device
              && info.original_resource.handle == resource.handle
              && info.clone_resource.handle
                     == transaction.clone_resource.handle
              && info.usage == original_view_info.usage
              && info.desc.type
                     == reshade::api::resource_view_type::texture_2d
              && info.desc.format
                     == reshade::api::format::r16g16b16a16_float
              && info.desc.texture.first_level == 0u
              && info.desc.texture.level_count == 1u
              && info.desc.texture.first_layer == 0u
              && info.desc.texture.layer_count == 1u;
        });
    if (!clone_view_valid) {
      if (created_clone) {
        DestroyUnpublishedCarrierCloneView(
            transaction,
            original_handle,
            clone_view.handle);
      }
      DestroyUnpublishedCarrierClones(transaction);
      return fail("clone-view-contract");
    }
    transaction.descriptors.push_back({
        .original_handle = original_handle,
        .clone_handle = clone_view.handle,
        .heap_type = original_view_info.usage
                             == reshade::api::resource_usage::render_target
                         ? D3D12_DESCRIPTOR_HEAP_TYPE_RTV
                         : D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
        .usage = original_view_info.usage,
        .original_desc = original_view_info.desc,
        .clone_desc = original_view_info.clone_desc,
        .created_clone = created_clone,
    });
    if (original_view_info.usage
        == reshade::api::resource_usage::render_target) {
      ++render_target_count;
    } else if (
        original_view_info.usage
        == reshade::api::resource_usage::shader_resource) {
      ++shader_resource_count;
    } else if (
        original_view_info.usage
        == reshade::api::resource_usage::unordered_access) {
      ++unordered_access_count;
    } else {
      DestroyUnpublishedCarrierClones(transaction);
      return fail("unsupported-view-usage");
    }
  }

  const std::uint32_t expected_render_target_count =
      clone_target == &pre_tone_carrier_clone_target
          ? kPreToneRenderTargetViewCount
          : kGradedRenderTargetViewCount;
  const std::uint32_t expected_shader_resource_count =
      clone_target == &pre_tone_carrier_clone_target
          ? kPreToneShaderResourceViewCount
          : kGradedShaderResourceViewCount;
  const std::uint32_t expected_unordered_access_count =
      clone_target == &pre_tone_carrier_clone_target
          ? kPreToneUnorderedAccessViewCount
          : kGradedUnorderedAccessViewCount;
  if (render_target_count != expected_render_target_count
      || shader_resource_count != expected_shader_resource_count
      || unordered_access_count != expected_unordered_access_count
      || transaction.descriptors.size()
             != static_cast<std::size_t>(render_target_count
                                         + shader_resource_count
                                         + unordered_access_count)
      || transaction.descriptors.size() != view_handles.size()) {
    DestroyUnpublishedCarrierClones(transaction);
    return fail("view-topology-contract");
  }

  const auto create_backup_heap = [&](D3D12_DESCRIPTOR_HEAP_TYPE type,
                                      std::uint32_t count,
                                      Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>* heap) {
    if (count == 0u || heap == nullptr) return false;
    const D3D12_DESCRIPTOR_HEAP_DESC desc = {
        .Type = type,
        .NumDescriptors = count,
        .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE,
        .NodeMask = 0u,
    };
    return SUCCEEDED(native_device->CreateDescriptorHeap(
        &desc,
        IID_PPV_ARGS(heap->ReleaseAndGetAddressOf())));
  };
  if (!create_backup_heap(
          D3D12_DESCRIPTOR_HEAP_TYPE_RTV,
          render_target_count,
          &transaction.rtv_backup_heap)
      || !create_backup_heap(
          D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
          shader_resource_count + unordered_access_count,
          &transaction.srv_uav_backup_heap)) {
    DestroyUnpublishedCarrierClones(transaction);
    return fail("descriptor-backup-heap-create");
  }

  auto rtv_backup =
      transaction.rtv_backup_heap->GetCPUDescriptorHandleForHeapStart();
  auto srv_uav_backup =
      transaction.srv_uav_backup_heap->GetCPUDescriptorHandleForHeapStart();
  const auto rtv_increment = native_device->GetDescriptorHandleIncrementSize(
      D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
  const auto srv_uav_increment =
      native_device->GetDescriptorHandleIncrementSize(
          D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  for (auto& descriptor : transaction.descriptors) {
    descriptor.backup_handle = descriptor.heap_type
                                       == D3D12_DESCRIPTOR_HEAP_TYPE_RTV
                                   ? rtv_backup
                                   : srv_uav_backup;
    native_device->CopyDescriptorsSimple(
        1u,
        descriptor.backup_handle,
        {static_cast<SIZE_T>(descriptor.original_handle)},
        descriptor.heap_type);
    if (descriptor.heap_type == D3D12_DESCRIPTOR_HEAP_TYPE_RTV) {
      rtv_backup.ptr += rtv_increment;
    } else {
      srv_uav_backup.ptr += srv_uav_increment;
    }
  }

  committed = std::make_shared<CarrierDescriptorTransaction>(
      std::move(transaction));
  std::scoped_lock operation_lock(*committed->operation_mutex);
  bool transaction_rejected = false;
  {
    std::scoped_lock transactions_lock(carrier_descriptor_transactions_mutex);
    transaction_rejected =
        current_output_generation.load(std::memory_order_acquire) != generation
        || committed->revoke_epoch
               != carrier_revoke_epoch.load(std::memory_order_acquire)
        || std::any_of(
            carrier_descriptor_transactions.begin(),
            carrier_descriptor_transactions.end(),
            [&](const std::shared_ptr<CarrierDescriptorTransaction>& existing) {
              return existing != nullptr && existing->device == device
                     && existing->resource.handle == resource.handle;
            });
    if (!transaction_rejected) {
      committed->prepared = true;
      carrier_descriptor_transactions.push_back(committed);
    }
  }
  if (transaction_rejected) {
    DestroyUnpublishedCarrierClones(*committed);
    return fail("transaction-generation-rejected");
  }
  }
  const auto remove_transaction = [&]() {
    std::scoped_lock transactions_lock(carrier_descriptor_transactions_mutex);
    std::erase(carrier_descriptor_transactions, committed);
  };

  std::scoped_lock operation_lock(*committed->operation_mutex);
  if (prepare_only) return true;
  if (!committed->prepared || !committed->verified || committed->committed) {
    return fail("prepared-transaction-state");
  }

  bool precommit_resource_valid = false;
  std::vector<std::uint64_t> precommit_view_handles;
  const bool precommit_resource_found = renodx::utils::resource::GetResourceInfo(
      resource,
      [&](const renodx::utils::resource::ResourceInfo& info) {
        for (const auto handle : info.resource_view_handles) {
          renodx::utils::resource::GetResourceViewInfo(
              {handle},
              [&](const renodx::utils::resource::ResourceViewInfo& view_info) {
                if (!view_info.destroyed && !view_info.is_clone
                    && view_info.original_resource.handle == resource.handle) {
                  precommit_view_handles.push_back(handle);
                }
              });
        }
        precommit_resource_valid =
            !info.destroyed && !info.is_clone && info.device == device
            && info.resource.handle == resource.handle
            && EqualCarrierResourceDesc(info.desc, original_desc)
            && info.clone_target == nullptr
            && !info.clone_enabled
            && (info.clone.handle == 0u
                || info.clone.handle == committed->clone_resource.handle);
      });
  const char* precommit_failure = nullptr;
  const auto require_precommit = [&](bool condition, const char* stage) {
    if (!condition && precommit_failure == nullptr) precommit_failure = stage;
  };
  std::sort(precommit_view_handles.begin(), precommit_view_handles.end());
  if (precommit_view_handles != view_handles) {
    std::vector<std::uint64_t> missing_live_handles;
    std::vector<std::uint64_t> unexpected_live_handles;
    std::set_difference(
        view_handles.begin(),
        view_handles.end(),
        precommit_view_handles.begin(),
        precommit_view_handles.end(),
        std::back_inserter(missing_live_handles));
    std::set_difference(
        precommit_view_handles.begin(),
        precommit_view_handles.end(),
        view_handles.begin(),
        view_handles.end(),
        std::back_inserter(unexpected_live_handles));
    std::ostringstream message;
    message << "Dying Light 2 carrier precommit original-view-set mismatch"
            << " (resource=0x" << std::hex << resource.handle << std::dec
            << ", captured=" << view_handles.size()
            << ", live=" << precommit_view_handles.size() << ", missing=[";
    const auto append_view_state = [&](std::uint64_t handle) {
      bool found = false;
      message << "0x" << std::hex << handle << std::dec << '{';
      renodx::utils::resource::GetResourceViewInfo(
          {handle},
          [&](const renodx::utils::resource::ResourceViewInfo& info) {
            found = true;
            message << "usage=" << static_cast<std::uint32_t>(info.usage)
                    << ",destroyed=" << info.destroyed
                    << ",clone=" << info.is_clone << ",resource=0x"
                    << std::hex << info.original_resource.handle << std::dec;
          });
      if (!found) message << "untracked";
      message << '}';
    };
    for (std::size_t index = 0u; index < missing_live_handles.size(); ++index) {
      if (index != 0u) message << ',';
      append_view_state(missing_live_handles[index]);
    }
    message << "], unexpected=[";
    for (std::size_t index = 0u; index < unexpected_live_handles.size();
         ++index) {
      if (index != 0u) message << ',';
      append_view_state(unexpected_live_handles[index]);
    }
    message << "]).";
    reshade::log::message(
        reshade::log::level::error,
        message.str().c_str());
  }
  require_precommit(precommit_resource_found, "precommit-resource-missing");
  require_precommit(precommit_resource_valid, "precommit-resource-identity");
  require_precommit(
      precommit_view_handles == view_handles,
      "precommit-original-view-set");
  require_precommit(
      current_output_generation.load(std::memory_order_acquire) == generation,
      "precommit-generation");
  require_precommit(
      committed->revoke_epoch
          == carrier_revoke_epoch.load(std::memory_order_acquire),
      "precommit-revoke-epoch");
  require_precommit(
      committed->generation == generation && committed->device == device
          && committed->native_device_identity == device->get_native(),
      "precommit-device-token");
  require_precommit(
      committed->swapchain_identity
              == reinterpret_cast<std::uintptr_t>(tracked_swapchain)
          && committed->swapchain_native == tracked_swapchain_native
          && committed->width == primary_width
          && committed->height == primary_height,
      "precommit-swapchain-token");
  bool precommit_clone_resource_valid = false;
  renodx::utils::resource::GetResourceInfo(
      committed->clone_resource,
      [&](const renodx::utils::resource::ResourceInfo& info) {
        precommit_clone_resource_valid =
            !info.destroyed && info.is_clone && info.device == device
            && info.fallback.handle == resource.handle
            && EqualCarrierResourceDesc(info.desc, clone_resource_desc);
      });
  require_precommit(
      precommit_clone_resource_valid,
      "precommit-clone-resource");
  for (const auto& descriptor : committed->descriptors) {
    bool precommit_view_valid = false;
    const bool precommit_view_found = renodx::utils::resource::GetResourceViewInfo(
        {descriptor.original_handle},
        [&](const renodx::utils::resource::ResourceViewInfo& info) {
          precommit_view_valid =
              !info.destroyed && !info.is_clone && info.device == device
              && info.original_resource.handle == resource.handle
              && info.usage == descriptor.usage
              && EqualCarrierViewDesc(info.desc, descriptor.original_desc)
              && info.clone_target == nullptr
              && !info.clone_enabled
              && (info.clone.handle == 0u
                  || info.clone.handle == descriptor.clone_handle);
        });
    bool precommit_clone_view_valid = false;
    renodx::utils::resource::GetResourceViewInfo(
        {descriptor.clone_handle},
        [&](const renodx::utils::resource::ResourceViewInfo& info) {
          precommit_clone_view_valid =
              !info.destroyed && info.is_clone && info.device == device
              && info.fallback.handle == descriptor.original_handle
              && info.original_resource.handle == resource.handle
              && info.clone_resource.handle
                     == committed->clone_resource.handle
              && info.usage == descriptor.usage
              && EqualCarrierViewDesc(info.desc, descriptor.clone_desc);
        });
    require_precommit(precommit_view_found, "precommit-original-view-missing");
    require_precommit(precommit_view_valid, "precommit-original-view-identity");
    require_precommit(
        precommit_clone_view_valid,
        "precommit-clone-view-identity");
  }
  if (precommit_failure != nullptr) {
    RestoreCarrierDescriptorTransaction(committed.get(), true);
    remove_transaction();
    return fail(precommit_failure);
  }

  if (!HasExactLiveOriginalCarrierViewSet(resource, view_handles)) {
    RestoreCarrierDescriptorTransaction(committed.get(), true);
    remove_transaction();
    return fail("preoverwrite-original-view-set");
  }
  bool overwrite_valid = true;
  for (const auto& descriptor : committed->descriptors) {
    if (!IsCarrierTransactionCommitCurrent(committed, generation)
        || !IsDescriptorCommitTargetLive(*committed, descriptor)) {
      overwrite_valid = false;
      break;
    }
    committed->descriptor_slots_overwritten = true;
    native_device->CopyDescriptorsSimple(
        1u,
        {static_cast<SIZE_T>(descriptor.original_handle)},
        {static_cast<SIZE_T>(descriptor.clone_handle)},
        descriptor.heap_type);
    if (committed->revoke_epoch
            != carrier_revoke_epoch.load(std::memory_order_acquire)
        || current_output_generation.load(std::memory_order_acquire)
               != generation) {
      overwrite_valid = false;
      break;
    }
  }
  const bool postoverwrite_transaction_current =
      IsCarrierTransactionCommitCurrent(committed, generation);
  const bool postoverwrite_view_set_current =
      postoverwrite_transaction_current
      && HasExactLiveOriginalCarrierViewSet(resource, view_handles);
  if (!overwrite_valid || !postoverwrite_transaction_current
      || !postoverwrite_view_set_current) {
    const char* overwrite_failure =
        overwrite_valid && postoverwrite_transaction_current
            ? "postoverwrite-original-view-set"
            : "descriptor-overwrite-revalidation";
    RestoreCarrierDescriptorTransaction(committed.get(), true);
    remove_transaction();
    return fail(overwrite_failure);
  }

  bool publication_valid = false;
  if (IsCarrierTransactionCommitCurrent(committed, generation)) {
    renodx::utils::resource::UpdateResourceInfo(
        resource,
        [&](renodx::utils::resource::ResourceInfo* info) {
          if (!IsCarrierTransactionCommitCurrent(committed, generation)
              || info->destroyed || info->is_clone
              || info->clone_target != nullptr || info->clone_enabled) {
            return;
          }
          info->clone = committed->clone_resource;
          info->clone_desc = clone_resource_desc;
          info->clone_target = clone_target;
          info->clone_can_deactivate = true;
          publication_valid = true;
        });
  }
  for (const auto& descriptor : committed->descriptors) {
    bool view_published = false;
    if (publication_valid
        && IsCarrierTransactionCommitCurrent(committed, generation)
        && IsDescriptorCommitTargetLive(*committed, descriptor)) {
      renodx::utils::resource::UpdateResourceViewInfo(
          {descriptor.original_handle},
          [&](renodx::utils::resource::ResourceViewInfo* info) {
            if (!IsCarrierTransactionCommitCurrent(committed, generation)
                || info->destroyed || info->is_clone
                || info->device != device
                || info->original_resource.handle != resource.handle
                || info->usage != descriptor.usage
                || !EqualCarrierViewDesc(info->desc, descriptor.original_desc)
                || info->clone_target != nullptr || info->clone_enabled) {
              return;
            }
            info->clone = {descriptor.clone_handle};
            info->clone_desc = descriptor.clone_desc;
            info->clone_resource = committed->clone_resource;
            info->clone_target = clone_target;
            info->clone_can_deactivate = true;
            view_published = true;
          });
    }
    publication_valid = publication_valid && view_published;
  }
  if (publication_valid
      && IsCarrierTransactionCommitCurrent(committed, generation)) {
    bool resource_enabled = false;
    renodx::utils::resource::UpdateResourceInfo(
        resource,
        [&](renodx::utils::resource::ResourceInfo* info) {
          if (!IsCarrierTransactionCommitCurrent(committed, generation)
              || info->destroyed || info->is_clone
              || info->clone_target != clone_target
              || info->clone.handle != committed->clone_resource.handle) {
            return;
          }
          info->clone_enabled = true;
          info->resource_tag = clone_target->resource_tag;
          resource_enabled = true;
        });
    publication_valid = publication_valid && resource_enabled;
  }
  for (const auto& descriptor : committed->descriptors) {
    bool view_enabled = false;
    if (publication_valid
        && IsCarrierTransactionCommitCurrent(committed, generation)) {
      renodx::utils::resource::UpdateResourceViewInfo(
          {descriptor.original_handle},
          [&](renodx::utils::resource::ResourceViewInfo* info) {
            if (!IsCarrierTransactionCommitCurrent(committed, generation)
                || info->destroyed || info->is_clone
                || info->device != device
                || info->original_resource.handle != resource.handle
                || info->usage != descriptor.usage
                || !EqualCarrierViewDesc(info->desc, descriptor.original_desc)
                || info->clone_target != clone_target
                || info->clone.handle != descriptor.clone_handle) {
              return;
            }
            info->clone_enabled = true;
            view_enabled = true;
          });
    }
    publication_valid = publication_valid && view_enabled;
  }
  if (!publication_valid) {
    RestoreCarrierDescriptorTransaction(committed.get(), true);
    remove_transaction();
    return fail("publication-revalidation");
  }
  const bool final_transaction_current =
      IsCarrierTransactionCommitCurrent(committed, generation);
  const bool final_view_set_current =
      final_transaction_current
      && HasExactLiveOriginalCarrierViewSet(resource, view_handles);
  if (!final_transaction_current || !final_view_set_current) {
    const char* final_failure = final_transaction_current
                                    ? "final-original-view-set"
                                    : "final-commit-revalidation";
    RestoreCarrierDescriptorTransaction(committed.get(), true);
    remove_transaction();
    return fail(final_failure);
  }
  {
    std::scoped_lock transactions_lock(carrier_descriptor_transactions_mutex);
    if (committed->revoke_epoch
            == carrier_revoke_epoch.load(std::memory_order_acquire)
        && current_output_generation.load(std::memory_order_acquire)
               == generation
        && std::find(
               carrier_descriptor_transactions.begin(),
               carrier_descriptor_transactions.end(),
               committed)
               != carrier_descriptor_transactions.end()) {
      committed->committed = true;
    }
  }
  if (!committed->committed) {
    RestoreCarrierDescriptorTransaction(committed.get(), true);
    remove_transaction();
    return false;
  }
  return true;
}

bool PrepareD3D12CarrierTransaction(
    reshade::api::device* device,
    reshade::api::resource resource,
    renodx::utils::resource::ResourceUpgradeInfo* clone_target,
    std::vector<std::uint64_t> view_handles,
    std::uint64_t generation,
    reshade::api::resource_usage preparation_state,
    const char** failure_stage) {
  return RunD3D12CarrierTransaction(
      device,
      resource,
      clone_target,
      std::move(view_handles),
      generation,
      true,
      preparation_state,
      failure_stage);
}

bool CommitD3D12CarrierTransaction(
    reshade::api::device* device,
    reshade::api::resource resource,
    renodx::utils::resource::ResourceUpgradeInfo* clone_target,
    std::vector<std::uint64_t> view_handles,
    std::uint64_t generation,
    const char** failure_stage) {
  return RunD3D12CarrierTransaction(
      device,
      resource,
      clone_target,
      std::move(view_handles),
      generation,
      false,
      reshade::api::resource_usage::undefined,
      failure_stage);
}

bool PrepareCarrierTransactionAtCompleteTopology(
    reshade::api::device* device,
    reshade::api::resource resource,
    renodx::utils::resource::ResourceUpgradeInfo* clone_target,
    std::vector<std::uint64_t> view_handles,
    std::uint64_t generation,
    const char** failure_stage) {
  std::scoped_lock activity_lock(carrier_resource_activities_mutex);
  auto* activity = FindCarrierResourceActivityLocked(device, resource);
  const auto revoke_epoch = carrier_revoke_epoch.load(std::memory_order_acquire);
  if (activity == nullptr || activity->native_device_identity != device->get_native()
      || activity->tainted_before_prepare || activity->prepared
      || activity->barrier_serial != 0u
      || activity->current_state != activity->initial_state
      || activity->desc.texture.width != primary_width
      || activity->desc.texture.height != primary_height
      || current_output_generation.load(std::memory_order_acquire) != generation
      || generation_swapchain_identity.load(std::memory_order_acquire)
             != reinterpret_cast<std::uintptr_t>(tracked_swapchain)
      || generation_device_identity.load(std::memory_order_acquire)
             != reinterpret_cast<std::uintptr_t>(device)) {
    if (failure_stage != nullptr) *failure_stage = "preparation-activity-contract";
    return false;
  }
  activity->generation = generation;
  activity->revoke_epoch = revoke_epoch;
  activity->clone_target = clone_target;
  if (!PrepareD3D12CarrierTransaction(
          device,
          resource,
          clone_target,
          std::move(view_handles),
          generation,
          activity->current_state,
          failure_stage)) {
    activity->tainted_before_prepare = true;
    return false;
  }
  activity->prepared = true;
  return true;
}

bool MarkPreparedCarrierNativeDraw(
    reshade::api::device* device,
    reshade::api::resource resource,
    renodx::utils::resource::ResourceUpgradeInfo* clone_target,
    std::uint64_t generation,
    std::span<const std::uint64_t> live_view_handles) {
  std::scoped_lock activity_lock(carrier_resource_activities_mutex);
  auto* activity = FindCarrierResourceActivityLocked(device, resource);
  if (activity == nullptr || !activity->prepared
      || activity->tainted_before_prepare
      || activity->native_device_identity != device->get_native()
      || activity->generation != generation
      || activity->revoke_epoch
             != carrier_revoke_epoch.load(std::memory_order_acquire)
      || activity->clone_target != clone_target
      || activity->current_state != reshade::api::resource_usage::render_target) {
    if (activity != nullptr && !activity->prepared) {
      activity->tainted_before_prepare = true;
    }
    return false;
  }

  std::shared_ptr<CarrierDescriptorTransaction> prepared;
  {
    std::scoped_lock transactions_lock(carrier_descriptor_transactions_mutex);
    const auto found = std::find_if(
        carrier_descriptor_transactions.begin(),
        carrier_descriptor_transactions.end(),
        [&](const std::shared_ptr<CarrierDescriptorTransaction>& transaction) {
          return transaction != nullptr && transaction->prepared
                 && !transaction->committed && transaction->device == device
                 && transaction->resource.handle == resource.handle
                 && transaction->clone_target == clone_target
                 && transaction->generation == generation;
        });
    if (found != carrier_descriptor_transactions.end()) prepared = *found;
  }
  if (prepared == nullptr) return false;
  std::scoped_lock operation_lock(*prepared->operation_mutex);
  std::vector<std::uint64_t> prepared_view_handles;
  prepared_view_handles.reserve(prepared->descriptors.size());
  for (const auto& descriptor : prepared->descriptors) {
    prepared_view_handles.push_back(descriptor.original_handle);
  }
  std::vector<std::uint64_t> sorted_live_view_handles(
      live_view_handles.begin(),
      live_view_handles.end());
  std::sort(prepared_view_handles.begin(), prepared_view_handles.end());
  std::sort(sorted_live_view_handles.begin(), sorted_live_view_handles.end());
  if (prepared_view_handles != sorted_live_view_handles
      || prepared->revoke_epoch != activity->revoke_epoch
      || prepared->native_device_identity != activity->native_device_identity) {
    return false;
  }
  prepared->verified = true;
  return true;
}

bool IsPreparedCarrierReadyForCommit(
    reshade::api::device* device,
    reshade::api::resource resource,
    renodx::utils::resource::ResourceUpgradeInfo* clone_target,
    std::uint64_t generation) {
  std::scoped_lock activity_lock(carrier_resource_activities_mutex);
  const auto* activity = FindCarrierResourceActivityLocked(device, resource);
  return activity != nullptr && activity->prepared
         && !activity->tainted_before_prepare
         && activity->native_device_identity == device->get_native()
         && activity->generation == generation
         && activity->revoke_epoch
                == carrier_revoke_epoch.load(std::memory_order_acquire)
         && activity->clone_target == clone_target;
}

void RestoreCarrierDescriptorTransactions(
    std::uint64_t preserved_resource,
    renodx::utils::resource::ResourceUpgradeInfo* preserved_target,
    bool defer_restore,
    std::uint64_t abandoned_resource,
    reshade::api::device* abandoned_device,
    std::vector<PendingCarrierResourceCleanup> deferred_cleanups) {
  std::vector<std::shared_ptr<CarrierDescriptorTransaction>> transactions;
  std::vector<std::shared_ptr<CarrierDescriptorTransaction>> abandoned_transactions;
  std::vector<std::shared_ptr<CarrierDescriptorTransaction>> preserved_transactions;
  {
    std::scoped_lock lock(carrier_descriptor_transactions_mutex);
    if (abandoned_resource != 0u) {
      for (auto it = pending_carrier_descriptor_transactions.begin();
           it != pending_carrier_descriptor_transactions.end();) {
        if (*it != nullptr && (*it)->resource.handle == abandoned_resource
            && (abandoned_device == nullptr
                || (*it)->device == abandoned_device)) {
          abandoned_transactions.push_back(std::move(*it));
          it = pending_carrier_descriptor_transactions.erase(it);
        } else {
          ++it;
        }
      }
      std::erase_if(
          pending_carrier_resource_cleanups,
          [&](const PendingCarrierResourceCleanup& cleanup) {
            return cleanup.resource.handle == abandoned_resource
                   && (abandoned_device == nullptr
                       || cleanup.device == abandoned_device);
          });
    }
    if (abandoned_resource != 0u) {
      std::erase_if(
          deferred_cleanups,
          [&](const PendingCarrierResourceCleanup& cleanup) {
            return cleanup.resource.handle == abandoned_resource
                   && (abandoned_device == nullptr
                       || cleanup.device == abandoned_device);
          });
    }
    if (defer_restore && !deferred_cleanups.empty()) {
      pending_carrier_resource_cleanups.insert(
          pending_carrier_resource_cleanups.end(),
          std::make_move_iterator(deferred_cleanups.begin()),
          std::make_move_iterator(deferred_cleanups.end()));
    }
    for (auto it = carrier_descriptor_transactions.begin();
         it != carrier_descriptor_transactions.end();) {
      auto& transaction = *it;
      if (transaction == nullptr) {
        it = carrier_descriptor_transactions.erase(it);
        continue;
      }
      if (transaction->resource.handle == preserved_resource
          && transaction->clone_target == preserved_target
          && transaction->committed) {
        preserved_transactions.push_back(transaction);
        ++it;
        continue;
      }
      if (transaction->resource.handle == abandoned_resource) {
        abandoned_transactions.push_back(std::move(transaction));
        it = carrier_descriptor_transactions.erase(it);
        continue;
      }
      if (defer_restore) {
        pending_carrier_descriptor_transactions.push_back(
            std::move(transaction));
        it = carrier_descriptor_transactions.erase(it);
        continue;
      }
      transactions.push_back(std::move(transaction));
      it = carrier_descriptor_transactions.erase(it);
    }
    PublishPendingCarrierRollbackStateLocked();
  }
  for (const auto& transaction : preserved_transactions) {
    if (transaction == nullptr) continue;
    std::scoped_lock operation_lock(*transaction->operation_mutex);
    bool still_preserved = false;
    {
      std::scoped_lock lock(carrier_descriptor_transactions_mutex);
      still_preserved = transaction->committed
                        && std::find(
                               carrier_descriptor_transactions.begin(),
                               carrier_descriptor_transactions.end(),
                               transaction)
                               != carrier_descriptor_transactions.end();
    }
    if (still_preserved) {
      transaction->generation = current_output_generation.load(
          std::memory_order_acquire);
    }
  }
  for (const auto& transaction : transactions) {
    if (transaction == nullptr) continue;
    std::scoped_lock operation_lock(*transaction->operation_mutex);
    if (HasConflictingActiveCarrierTransaction(*transaction)) continue;
    RestoreCarrierDescriptorTransaction(
        transaction.get(),
        !transaction->committed);
  }
  for (const auto& transaction : abandoned_transactions) {
    if (transaction == nullptr) continue;
    std::scoped_lock operation_lock(*transaction->operation_mutex);
  }
}

bool HasCarrierDescriptorTransaction(
    reshade::api::resource resource,
    renodx::utils::resource::ResourceUpgradeInfo* clone_target,
    std::uint64_t generation,
    std::span<const std::uint64_t> live_view_handles) {
  if (tracked_swapchain == nullptr) return false;
  std::shared_ptr<CarrierDescriptorTransaction> found;
  {
    std::scoped_lock lock(carrier_descriptor_transactions_mutex);
    const auto it = std::find_if(
        carrier_descriptor_transactions.begin(),
        carrier_descriptor_transactions.end(),
        [&](const std::shared_ptr<CarrierDescriptorTransaction>& transaction) {
          return transaction != nullptr && transaction->committed
                 && transaction->device == tracked_swapchain->get_device()
                 && transaction->resource.handle == resource.handle
                 && transaction->clone_target == clone_target;
        });
    if (it != carrier_descriptor_transactions.end()) found = *it;
  }
  if (found == nullptr) return false;
  std::scoped_lock operation_lock(*found->operation_mutex);
  std::vector<std::uint64_t> transaction_view_handles;
  transaction_view_handles.reserve(found->descriptors.size());
  for (const auto& descriptor : found->descriptors) {
    transaction_view_handles.push_back(descriptor.original_handle);
  }
  std::vector<std::uint64_t> sorted_live_view_handles(
      live_view_handles.begin(),
      live_view_handles.end());
  std::sort(transaction_view_handles.begin(), transaction_view_handles.end());
  std::sort(sorted_live_view_handles.begin(), sorted_live_view_handles.end());
  if (transaction_view_handles != sorted_live_view_handles) return false;
  const bool descriptor_contracts_current = std::ranges::all_of(
      found->descriptors,
      [&](const CarrierDescriptorBackup& descriptor) {
        bool original_view_valid = false;
        renodx::utils::resource::GetResourceViewInfo(
            {descriptor.original_handle},
            [&](const renodx::utils::resource::ResourceViewInfo& info) {
              original_view_valid =
                  !info.destroyed && !info.is_clone && info.device == found->device
                  && info.original_resource.handle == found->resource.handle
                  && info.clone.handle == descriptor.clone_handle
                  && info.clone_resource.handle == found->clone_resource.handle
                  && info.clone_target == found->clone_target
                  && info.clone_enabled && info.usage == descriptor.usage
                  && EqualCarrierViewDesc(info.desc, descriptor.original_desc)
                  && EqualCarrierViewDesc(info.clone_desc, descriptor.clone_desc);
            });
        bool clone_view_valid = false;
        renodx::utils::resource::GetResourceViewInfo(
            {descriptor.clone_handle},
            [&](const renodx::utils::resource::ResourceViewInfo& info) {
              clone_view_valid =
                  !info.destroyed && info.is_clone && info.device == found->device
                  && info.fallback.handle == descriptor.original_handle
                  && info.original_resource.handle == found->resource.handle
                  && info.clone_resource.handle == found->clone_resource.handle
                  && info.clone_target == found->clone_target
                  && info.usage == descriptor.usage
                  && EqualCarrierViewDesc(info.desc, descriptor.clone_desc);
            });
        return original_view_valid && clone_view_valid;
      });
  if (!descriptor_contracts_current) return false;
  bool still_active = false;
  {
    std::scoped_lock lock(carrier_descriptor_transactions_mutex);
    still_active = std::find(
                       carrier_descriptor_transactions.begin(),
                       carrier_descriptor_transactions.end(),
                       found)
                   != carrier_descriptor_transactions.end();
  }
  return still_active && found->committed
         && found->swapchain_identity
                == reinterpret_cast<std::uintptr_t>(tracked_swapchain)
         && found->swapchain_native == tracked_swapchain_native
         && found->native_device_identity
                == tracked_swapchain->get_device()->get_native()
         && found->width == primary_width && found->height == primary_height
         && found->generation == generation;
}

bool ClaimCurrentCommittedCarrierDestroy(
    reshade::api::device* device,
    reshade::api::resource resource,
    const renodx::utils::resource::ResourceViewInfo* destroyed_view = nullptr) {
  if (device == nullptr || resource.handle == 0u || tracked_swapchain == nullptr
      || device != tracked_swapchain->get_device()) {
    return false;
  }
  const auto generation = current_output_generation.load(
      std::memory_order_acquire);
  const auto revoke_epoch = carrier_revoke_epoch.load(std::memory_order_acquire);
  if (generation == 0u
      || carrier_destroy_revoke_claimed_generation.load(
             std::memory_order_acquire)
             >= generation) {
    return false;
  }
  bool exact_owner = false;
  {
    std::scoped_lock lock(carrier_descriptor_transactions_mutex);
    exact_owner = std::ranges::any_of(
        carrier_descriptor_transactions,
        [&](const std::shared_ptr<CarrierDescriptorTransaction>& transaction) {
          if (transaction == nullptr || !transaction->prepared
              || !transaction->committed
              || transaction->device != device
              || transaction->resource.handle != resource.handle
              || transaction->generation != generation
              || transaction->revoke_epoch != revoke_epoch
              || transaction->swapchain_identity
                     != reinterpret_cast<std::uintptr_t>(tracked_swapchain)
              || transaction->swapchain_native != tracked_swapchain_native
              || transaction->native_device_identity != device->get_native()
              || transaction->width != primary_width
              || transaction->height != primary_height) {
            return false;
          }
          if (destroyed_view == nullptr) return true;
          if (destroyed_view->is_clone || destroyed_view->device != device
              || destroyed_view->view.handle == 0u
              || destroyed_view->original_resource.handle != resource.handle) {
            return false;
          }
          return std::ranges::any_of(
              transaction->descriptors,
              [&](const CarrierDescriptorBackup& descriptor) {
                const bool original_identity =
                    descriptor.original_handle == destroyed_view->view.handle
                    && descriptor.usage == destroyed_view->usage
                    && EqualCarrierViewDesc(
                        descriptor.original_desc,
                        destroyed_view->desc);
                return original_identity
                       && descriptor.clone_handle == destroyed_view->clone.handle
                       && destroyed_view->clone_enabled
                       && destroyed_view->clone_resource.handle
                              == transaction->clone_resource.handle
                       && destroyed_view->clone_target
                              == transaction->clone_target
                       && EqualCarrierViewDesc(
                           descriptor.clone_desc,
                           destroyed_view->clone_desc);
              });
        });
  }
  if (!exact_owner
      || current_output_generation.load(std::memory_order_acquire) != generation
      || carrier_revoke_epoch.load(std::memory_order_acquire) != revoke_epoch) {
    return false;
  }
  auto claimed_generation = carrier_destroy_revoke_claimed_generation.load(
      std::memory_order_acquire);
  while (claimed_generation < generation) {
    if (carrier_destroy_revoke_claimed_generation.compare_exchange_weak(
            claimed_generation,
            generation,
            std::memory_order_acq_rel,
            std::memory_order_acquire)) {
      return current_output_generation.load(std::memory_order_acquire)
                 == generation
             && carrier_revoke_epoch.load(std::memory_order_acquire)
                    == revoke_epoch;
    }
  }
  return false;
}

bool DiscardPreparedCarrierTransaction(
    reshade::api::device* device,
    reshade::api::resource resource) {
  std::shared_ptr<CarrierDescriptorTransaction> prepared;
  {
    std::scoped_lock transactions_lock(carrier_descriptor_transactions_mutex);
    const auto found = std::find_if(
        carrier_descriptor_transactions.begin(),
        carrier_descriptor_transactions.end(),
        [&](const std::shared_ptr<CarrierDescriptorTransaction>& transaction) {
          return transaction != nullptr && transaction->prepared
                 && !transaction->committed && transaction->device == device
                 && transaction->resource.handle == resource.handle;
        });
    if (found == carrier_descriptor_transactions.end()) return false;
    prepared = std::move(*found);
    carrier_descriptor_transactions.erase(found);
  }
  std::scoped_lock operation_lock(*prepared->operation_mutex);
  RestoreCarrierDescriptorTransaction(prepared.get(), true);
  return true;
}

void OnCarrierBarrier(
    reshade::api::command_list* command_list,
    std::uint32_t count,
    const reshade::api::resource* resources,
    const reshade::api::resource_usage* old_states,
    const reshade::api::resource_usage* new_states) {
  if (carrier_barrier_mirror_active || command_list == nullptr || count == 0u
      || resources == nullptr || old_states == nullptr || new_states == nullptr
      || tracked_swapchain == nullptr) {
    return;
  }
  auto* device = command_list->get_device();
  if (device == nullptr || device->get_api() != reshade::api::device_api::d3d12
      || device != tracked_swapchain->get_device()
      || !HasTrackedCarrierResource(
          std::span<const reshade::api::resource>(resources, count))) {
    return;
  }

  std::scoped_lock activity_lock(carrier_resource_activities_mutex);
  for (std::uint32_t index = 0u; index < count; ++index) {
    const auto resource = resources[index];
    if (resource.handle == 0u) continue;  // D3D12 global barrier.
    auto* activity = FindCarrierResourceActivityLocked(
        device, resource);
    if (activity == nullptr) continue;
    if (!activity->prepared) {
      activity->tainted_before_prepare = true;
      continue;
    }

    const auto generation = current_output_generation.load(
        std::memory_order_acquire);
    const auto revoke_epoch = carrier_revoke_epoch.load(
        std::memory_order_acquire);
    if (activity->generation != generation
        || activity->revoke_epoch != revoke_epoch
        || activity->native_device_identity != device->get_native()
        || activity->clone_target == nullptr) {
      continue;  // Revoked/stale preparations never receive new barriers.
    }

    const bool aliasing_barrier =
        old_states[index] == reshade::api::resource_usage::undefined
        && new_states[index] == reshade::api::resource_usage::general;

    std::shared_ptr<CarrierDescriptorTransaction> transaction;
    {
      std::scoped_lock transactions_lock(
          carrier_descriptor_transactions_mutex);
      const auto found = std::find_if(
          carrier_descriptor_transactions.begin(),
          carrier_descriptor_transactions.end(),
          [&](const std::shared_ptr<CarrierDescriptorTransaction>& candidate) {
            return candidate != nullptr && candidate->prepared
                   && candidate->device == device
                   && candidate->resource.handle == resource.handle
                   && candidate->generation == generation
                   && candidate->revoke_epoch == revoke_epoch
                   && candidate->clone_target == activity->clone_target;
          });
      if (found != carrier_descriptor_transactions.end()) {
        transaction = *found;
      }
    }
    if (transaction == nullptr) {
      std::ostringstream message;
      message << "Dying Light 2 carrier barrier lost its prepared transaction"
              << " (resource=0x" << std::hex << resource.handle << std::dec
              << ", generation=" << generation << ").";
      reshade::log::message(
          reshade::log::level::error,
          message.str().c_str());
      activity->tainted_before_prepare = true;
      CloseCarrierGenerationGates();
      carrier_barrier_revoke_pending.store(
          true,
          std::memory_order_release);
      continue;
    }

    std::scoped_lock operation_lock(*transaction->operation_mutex);
    bool transaction_current = false;
    {
      std::scoped_lock transactions_lock(
          carrier_descriptor_transactions_mutex);
      transaction_current = transaction->prepared
                            && transaction->clone_resource.handle != 0u
                            && transaction->native_device_identity
                                   == device->get_native()
                            && transaction->swapchain_identity
                                   == reinterpret_cast<std::uintptr_t>(
                                       tracked_swapchain)
                            && transaction->swapchain_native
                                   == tracked_swapchain_native
                            && transaction->width == primary_width
                            && transaction->height == primary_height
                            && std::find(
                                   carrier_descriptor_transactions.begin(),
                                   carrier_descriptor_transactions.end(),
                                   transaction)
                                   != carrier_descriptor_transactions.end();
    }
    if (!transaction_current
        || current_output_generation.load(std::memory_order_acquire)
               != generation
        || carrier_revoke_epoch.load(std::memory_order_acquire)
               != revoke_epoch) {
      continue;
    }

    // Callbacks are delivered while command lists are recorded, and multiple
    // lists may be recorded concurrently. A single wall-clock state value
    // therefore cannot validate old_states across lists. The clone was
    // prepared before the first carrier barrier, so mirror each native
    // transition in this same command list and let D3D12 preserve submission
    // ordering. An aliasing barrier belongs only to the original allocation;
    // the separately allocated clone has no alias relationship to mirror.
    if (!aliasing_barrier) {
      carrier_barrier_mirror_active = true;
      command_list->barrier(
          transaction->clone_resource,
          old_states[index],
          new_states[index]);
      carrier_barrier_mirror_active = false;
    }
    ++activity->barrier_serial;
    if (!aliasing_barrier) activity->current_state = new_states[index];
  }
}

bool IsCarrierCleanupIdentityCurrent(
    const PendingCarrierResourceCleanup& cleanup);

void DeactivateCarrierResource(
    const PendingCarrierResourceCleanup& cleanup) {
  if (!IsCarrierCleanupIdentityCurrent(cleanup)) return;
  renodx::utils::resource::UpdateResourceInfo(
      cleanup.resource,
      [&](renodx::utils::resource::ResourceInfo* info) {
        if (info->destroyed || info->is_clone || info->device != cleanup.device
            || info->resource.handle != cleanup.resource.handle
            || info->clone.handle != cleanup.clone_resource.handle
            || info->clone_target != cleanup.clone_target
            || !EqualCarrierResourceDesc(info->desc, cleanup.original_desc)
            || !EqualCarrierResourceDesc(info->clone_desc, cleanup.clone_desc)) {
          return;
        }
        info->clone_enabled = false;
        info->clone_can_deactivate = true;
        info->clone_target = nullptr;
        info->resource_tag = -1.f;
      });
  for (const auto& view : cleanup.views) {
    renodx::utils::resource::UpdateResourceViewInfo(
        view.original,
        [&](renodx::utils::resource::ResourceViewInfo* info) {
          if (info->destroyed || info->is_clone || info->device != cleanup.device
              || info->original_resource.handle != cleanup.resource.handle
              || info->clone.handle != view.clone.handle
              || info->clone_resource.handle != cleanup.clone_resource.handle
              || info->clone_target != cleanup.clone_target
              || info->usage != view.usage
              || !EqualCarrierViewDesc(info->desc, view.original_desc)
              || !EqualCarrierViewDesc(info->clone_desc, view.clone_desc)) {
            return;
          }
          info->clone_enabled = false;
          info->clone_can_deactivate = true;
          info->clone_target = nullptr;
        });
  }
}

std::vector<PendingCarrierResourceCleanup> CollectCarrierResourceCleanups(
    std::uint64_t preserved_resource,
    renodx::utils::resource::ResourceUpgradeInfo* preserved_target,
    std::uint64_t retiring_generation,
    std::uint64_t retiring_revoke_epoch) {
  std::vector<PendingCarrierResourceCleanup> cleanups;
  std::vector<std::shared_ptr<CarrierDescriptorTransaction>> transactions;
  {
    std::scoped_lock lock(carrier_descriptor_transactions_mutex);
    transactions = carrier_descriptor_transactions;
  }
  for (const auto& transaction : transactions) {
    if (transaction == nullptr) continue;
    std::scoped_lock operation_lock(*transaction->operation_mutex);
    if (!transaction->committed
        || (transaction->resource.handle == preserved_resource
            && transaction->clone_target == preserved_target)) {
      continue;
    }
    PendingCarrierResourceCleanup cleanup = {
        .generation = transaction->generation,
        .revoke_epoch = transaction->revoke_epoch,
        .device = transaction->device,
        .native_device_identity = transaction->native_device_identity,
        .resource = transaction->resource,
        .clone_resource = transaction->clone_resource,
        .original_desc = transaction->original_resource_desc,
        .clone_desc = transaction->clone_resource_desc,
        .clone_target = transaction->clone_target,
    };
    for (const auto& descriptor : transaction->descriptors) {
      cleanup.views.push_back({
          .original = {descriptor.original_handle},
          .clone = {descriptor.clone_handle},
          .usage = descriptor.usage,
          .original_desc = descriptor.original_desc,
          .clone_desc = descriptor.clone_desc,
      });
    }
    cleanups.push_back(std::move(cleanup));
  }
  renodx::utils::resource::ForEachResourceInfo(
      [&](const renodx::utils::resource::ResourceInfo& info) {
        auto* clone_target = info.clone_target;
        if (clone_target != &pre_tone_carrier_clone_target
            && clone_target != &graded_carrier_clone_target) {
          return;
        }
        if (info.resource.handle == preserved_resource
            && clone_target == preserved_target) {
          return;
        }
        if (std::any_of(
                cleanups.begin(),
                cleanups.end(),
                [&](const PendingCarrierResourceCleanup& cleanup) {
                  return cleanup.device == info.device
                         && cleanup.resource.handle == info.resource.handle
                         && cleanup.clone_target == clone_target;
                })) {
          return;
        }
        PendingCarrierResourceCleanup cleanup = {
            .generation = retiring_generation,
            .revoke_epoch = retiring_revoke_epoch,
            .device = info.device,
            .native_device_identity = info.device == nullptr
                                          ? 0u
                                          : info.device->get_native(),
            .resource = info.resource,
            .clone_resource = info.clone,
            .original_desc = info.desc,
            .clone_desc = info.clone_desc,
            .clone_target = clone_target,
        };
        for (const auto view_handle : info.resource_view_handles) {
          renodx::utils::resource::GetResourceViewInfo(
              {view_handle},
              [&](const renodx::utils::resource::ResourceViewInfo& view_info) {
                if (view_info.destroyed || view_info.is_clone
                    || view_info.original_resource.handle != info.resource.handle
                    || view_info.clone_target != clone_target) {
                  return;
                }
                cleanup.views.push_back({
                    .original = view_info.view,
                    .clone = view_info.clone,
                    .usage = view_info.usage,
                    .original_desc = view_info.desc,
                    .clone_desc = view_info.clone_desc,
                });
              });
        }
        cleanups.push_back(std::move(cleanup));
      });
  return cleanups;
}

bool HasConflictingActiveCarrierTransaction(
    const PendingCarrierResourceCleanup& cleanup) {
  std::vector<std::shared_ptr<CarrierDescriptorTransaction>> transactions;
  {
    std::scoped_lock lock(carrier_descriptor_transactions_mutex);
    transactions = carrier_descriptor_transactions;
  }
  for (const auto& transaction : transactions) {
    if (transaction == nullptr || transaction->device != cleanup.device
        || transaction->resource.handle != cleanup.resource.handle) {
      continue;
    }
    std::scoped_lock operation_lock(*transaction->operation_mutex);
    if (transaction->committed
        && (transaction->generation != cleanup.generation
            || transaction->revoke_epoch != cleanup.revoke_epoch
            || transaction->clone_resource.handle
                   != cleanup.clone_resource.handle
            || transaction->clone_target != cleanup.clone_target
            || !EqualCarrierResourceDesc(
                transaction->original_resource_desc,
                cleanup.original_desc)
            || !EqualCarrierResourceDesc(
                transaction->clone_resource_desc,
                cleanup.clone_desc))) {
      return true;
    }
  }
  return false;
}

bool HasConflictingActiveCarrierTransaction(
    const CarrierDescriptorTransaction& pending) {
  std::vector<std::shared_ptr<CarrierDescriptorTransaction>> transactions;
  {
    std::scoped_lock lock(carrier_descriptor_transactions_mutex);
    transactions = carrier_descriptor_transactions;
  }
  for (const auto& transaction : transactions) {
    if (transaction == nullptr || transaction.get() == &pending
        || transaction->device != pending.device
        || transaction->resource.handle != pending.resource.handle) {
      continue;
    }
    std::scoped_lock operation_lock(*transaction->operation_mutex);
    if (transaction->committed
        && (transaction->generation != pending.generation
            || transaction->revoke_epoch != pending.revoke_epoch
            || transaction->clone_resource.handle
                   != pending.clone_resource.handle
            || transaction->clone_target != pending.clone_target)) {
      return true;
    }
  }
  return false;
}

bool IsCarrierCleanupIdentityCurrent(
    const PendingCarrierResourceCleanup& cleanup) {
  if (cleanup.generation == 0u || cleanup.revoke_epoch == 0u
      || cleanup.device == nullptr || cleanup.resource.handle == 0u
      || cleanup.clone_resource.handle == 0u || cleanup.clone_target == nullptr
      || cleanup.native_device_identity != cleanup.device->get_native()) {
    return false;
  }
  const auto current_generation = current_output_generation.load(
      std::memory_order_acquire);
  const bool superseded_by_current_publication =
      renodx::games::dyinglight2::IsRetiredCarrierCleanupSuperseded(
          cleanup.generation,
          current_generation,
          cleanup.resource.handle,
          pre_tone_carrier_generation.load(std::memory_order_acquire),
          pre_tone_resource_handle.load(std::memory_order_acquire),
          pre_tone_carrier_verified.load(std::memory_order_acquire))
      || renodx::games::dyinglight2::IsRetiredCarrierCleanupSuperseded(
          cleanup.generation,
          current_generation,
          cleanup.resource.handle,
          graded_carrier_generation.load(std::memory_order_acquire),
          graded_resource_handle.load(std::memory_order_acquire),
          graded_carrier_verified.load(std::memory_order_acquire));
  if (HasConflictingActiveCarrierTransaction(cleanup)) return false;
  bool resource_valid = false;
  renodx::utils::resource::GetResourceInfo(
      cleanup.resource,
      [&](const renodx::utils::resource::ResourceInfo& info) {
        resource_valid = !info.destroyed && !info.is_clone
                         && info.device == cleanup.device
                         && info.clone.handle == cleanup.clone_resource.handle
                         && info.clone_target == cleanup.clone_target
                         && EqualCarrierResourceDesc(info.desc, cleanup.original_desc)
                         && EqualCarrierResourceDesc(info.clone_desc, cleanup.clone_desc);
      });
  bool clone_resource_valid = false;
  renodx::utils::resource::GetResourceInfo(
      cleanup.clone_resource,
      [&](const renodx::utils::resource::ResourceInfo& info) {
        clone_resource_valid = !info.destroyed && info.is_clone
                               && info.device == cleanup.device
                               && info.fallback.handle == cleanup.resource.handle
                               && EqualCarrierResourceDesc(
                                   info.desc,
                                   cleanup.clone_desc);
      });
  if (!resource_valid || !clone_resource_valid) return false;
  for (const auto& view : cleanup.views) {
    bool original_view_valid = false;
    renodx::utils::resource::GetResourceViewInfo(
        view.original,
        [&](const renodx::utils::resource::ResourceViewInfo& info) {
          original_view_valid =
              !info.destroyed && !info.is_clone && info.device == cleanup.device
              && info.original_resource.handle == cleanup.resource.handle
              && info.clone_resource.handle == cleanup.clone_resource.handle
              && info.clone.handle == view.clone.handle
              && info.clone_target == cleanup.clone_target
              && info.usage == view.usage
              && EqualCarrierViewDesc(info.desc, view.original_desc)
              && EqualCarrierViewDesc(info.clone_desc, view.clone_desc);
        });
    bool clone_view_valid = false;
    renodx::utils::resource::GetResourceViewInfo(
        view.clone,
        [&](const renodx::utils::resource::ResourceViewInfo& info) {
          clone_view_valid =
              !info.destroyed && info.is_clone && info.device == cleanup.device
              && info.fallback.handle == view.original.handle
              && info.original_resource.handle == cleanup.resource.handle
              && info.clone_resource.handle == cleanup.clone_resource.handle
              && info.usage == view.usage
              && EqualCarrierViewDesc(info.desc, view.clone_desc);
        });
    if (!original_view_valid || !clone_view_valid) return false;
  }
  return !superseded_by_current_publication;
}

void CloseCarrierResourceCloneGates(
    const std::vector<PendingCarrierResourceCleanup>& cleanups) {
  for (const auto& cleanup : cleanups) {
    if (!IsCarrierCleanupIdentityCurrent(cleanup)) continue;
    renodx::utils::resource::UpdateResourceInfo(
        cleanup.resource,
        [&](renodx::utils::resource::ResourceInfo* info) {
          if (info->destroyed || info->is_clone || info->device != cleanup.device
              || info->resource.handle != cleanup.resource.handle
              || info->clone.handle != cleanup.clone_resource.handle
              || info->clone_target != cleanup.clone_target
              || !EqualCarrierResourceDesc(info->desc, cleanup.original_desc)
              || !EqualCarrierResourceDesc(info->clone_desc, cleanup.clone_desc)) {
            return;
          }
          info->clone_enabled = false;
          info->clone_can_deactivate = true;
        });
    for (const auto& view : cleanup.views) {
      renodx::utils::resource::UpdateResourceViewInfo(
          view.original,
          [&](renodx::utils::resource::ResourceViewInfo* info) {
            if (info->destroyed || info->is_clone
                || info->device != cleanup.device
                || info->original_resource.handle != cleanup.resource.handle
                || info->clone.handle != view.clone.handle
                || info->clone_resource.handle != cleanup.clone_resource.handle
                || info->clone_target != cleanup.clone_target
                || info->usage != view.usage
                || !EqualCarrierViewDesc(info->desc, view.original_desc)
                || !EqualCarrierViewDesc(info->clone_desc, view.clone_desc)) {
              return;
            }
            info->clone_enabled = false;
            info->clone_can_deactivate = true;
          });
    }
  }
}

bool HasPendingCarrierRollbacks() {
  return carrier_rollback_work_pending.load(std::memory_order_acquire);
}

bool HasPendingCarrierRollbackForResource(
    reshade::api::device* device,
    reshade::api::resource resource) {
  std::scoped_lock lock(carrier_descriptor_transactions_mutex);
  return std::any_of(
             pending_carrier_descriptor_transactions.begin(),
             pending_carrier_descriptor_transactions.end(),
             [&](const std::shared_ptr<CarrierDescriptorTransaction>& transaction) {
               return transaction != nullptr && transaction->device == device
                      && transaction->resource.handle == resource.handle;
             })
         || std::any_of(
             pending_carrier_resource_cleanups.begin(),
             pending_carrier_resource_cleanups.end(),
             [&](const PendingCarrierResourceCleanup& cleanup) {
               return cleanup.device == device
                      && cleanup.resource.handle == resource.handle;
             });
}

void ProcessPendingCarrierRollbackBatch() {
  if (!carrier_rollback_work_pending.load(std::memory_order_acquire)) return;
  std::vector<std::shared_ptr<CarrierDescriptorTransaction>> transactions;
  std::vector<PendingCarrierResourceCleanup> cleanups;
  {
    std::scoped_lock lock(carrier_descriptor_transactions_mutex);
    transactions.swap(pending_carrier_descriptor_transactions);
    cleanups.swap(pending_carrier_resource_cleanups);
    PublishPendingCarrierRollbackStateLocked();
  }
  CloseCarrierResourceCloneGates(cleanups);
  for (const auto& transaction : transactions) {
    if (transaction == nullptr) continue;
    std::scoped_lock operation_lock(*transaction->operation_mutex);
    if (HasConflictingActiveCarrierTransaction(*transaction)) continue;
    RestoreCarrierDescriptorTransaction(
        transaction.get(),
        !transaction->committed);
  }
  for (const auto& cleanup : cleanups) {
    if (!IsCarrierCleanupIdentityCurrent(cleanup)) continue;
    DeactivateCarrierResource(cleanup);
  }
}

void RevokeCarrierGeneration(
    const char* reason,
    std::uint64_t preserved_resource = 0u,
    renodx::utils::resource::ResourceUpgradeInfo* preserved_target = nullptr,
    bool defer_view_cleanup = false,
    std::uint64_t abandoned_resource = 0u,
    reshade::api::device* abandoned_device = nullptr) {
  const auto retiring_generation = current_output_generation.load(
      std::memory_order_acquire);
  const auto retiring_revoke_epoch = carrier_revoke_epoch.load(
      std::memory_order_acquire);
  CloseCarrierGenerationGates();
  auto cleanups = CollectCarrierResourceCleanups(
      preserved_resource,
      preserved_target,
      retiring_generation,
      retiring_revoke_epoch);
  RevokeOutputLatch();
  if (!defer_view_cleanup) {
    CloseCarrierResourceCloneGates(cleanups);
  }
  RestoreCarrierDescriptorTransactions(
      preserved_resource,
      preserved_target,
      defer_view_cleanup,
      abandoned_resource,
      abandoned_device,
      defer_view_cleanup ? std::move(cleanups)
                         : std::vector<PendingCarrierResourceCleanup>{});
  if (!defer_view_cleanup) {
    for (const auto& cleanup : cleanups) {
      DeactivateCarrierResource(cleanup);
    }
  }
  if (reason != nullptr) {
    std::ostringstream message;
    message << "Dying Light 2 revoked HDR carrier generation "
            << current_output_generation.load(std::memory_order_acquire)
            << ": " << reason << ".";
    reshade::log::message(
        reshade::log::level::warning,
        message.str().c_str());
  }
}

void QueueCarrierCandidate(
    reshade::api::device* device,
    reshade::api::resource resource,
    renodx::utils::resource::ResourceUpgradeInfo* target,
    std::uint64_t generation,
    std::vector<std::uint64_t> view_handles,
    bool stable_native_draw) {
  const auto view_count = view_handles.size();
  std::scoped_lock lock(pending_carrier_candidates_mutex);
  if (std::ranges::find(
          rejected_carrier_candidate_handles,
          resource.handle)
      != rejected_carrier_candidate_handles.end()) {
    return;
  }
  std::erase_if(
      pending_carrier_candidates,
      [&](const PendingCarrierCandidate& candidate) {
        return candidate.device == device
               && candidate.resource.handle == resource.handle;
      });
  pending_carrier_candidates.push_back({
      .device = device,
      .resource = resource,
      .target = target,
      .generation = generation,
      .view_handles = std::move(view_handles),
      .stable_native_draw = stable_native_draw,
  });
  PublishPendingCarrierCandidateStateLocked();
  if (stable_native_draw) {
    std::ostringstream message;
    message << "Dying Light 2 queued stable native-draw carrier candidate (generation="
            << generation << ", resource=0x" << std::hex << resource.handle
            << std::dec << ", views=" << view_count << ").";
    reshade::log::message(reshade::log::level::info, message.str().c_str());
  }
}

void ProcessPendingCarrierCandidates(reshade::api::device* device) {
  if (!carrier_candidate_work_pending.load(std::memory_order_acquire)) return;
  std::vector<PendingCarrierCandidate> candidates;
  {
    std::scoped_lock lock(pending_carrier_candidates_mutex);
    candidates.swap(pending_carrier_candidates);
    PublishPendingCarrierCandidateStateLocked();
  }
  const auto generation = current_output_generation.load(
      std::memory_order_acquire);
  for (const auto& candidate : candidates) {
    if (candidate.device != device || candidate.generation != generation
        || candidate.resource.handle == 0u || candidate.target == nullptr
        || HasPendingCarrierRollbackForResource(device, candidate.resource)) {
      continue;
    }
    CarrierResourceViewTopology topology = {};
    renodx::utils::resource::ResourceUpgradeInfo* existing_target = nullptr;
    const bool resolved_topology = GetCarrierResourceViewTopology(
        device,
        candidate.resource,
        &topology,
        &existing_target);
    if (resolved_topology && existing_target != nullptr) {
      continue;
    }
    const bool topology_matches_target = resolved_topology
                                         && (candidate.target == &pre_tone_carrier_clone_target
                                                 ? topology.render_target_count == kPreToneRenderTargetViewCount
                                                       && topology.shader_resource_count
                                                              == kPreToneShaderResourceViewCount
                                                       && topology.unordered_access_count
                                                              == kPreToneUnorderedAccessViewCount
                                                       && topology.unsupported_view_count == 0u
                                                 : candidate.target == &graded_carrier_clone_target
                                                       && topology.render_target_count
                                                              == kGradedRenderTargetViewCount
                                                       && topology.shader_resource_count
                                                              == kGradedShaderResourceViewCount
                                                       && topology.unordered_access_count
                                                              == kGradedUnorderedAccessViewCount
                                                       && topology.unsupported_view_count == 0u);
    const bool complete_view_set =
        resolved_topology
        && topology.clonable_view_handles.size()
               == static_cast<std::size_t>(topology.render_target_count
                                           + topology.shader_resource_count
                                           + topology.unordered_access_count);
    auto captured_view_handles = candidate.view_handles;
    auto live_view_handles = topology.clonable_view_handles;
    std::sort(captured_view_handles.begin(), captured_view_handles.end());
    std::sort(live_view_handles.begin(), live_view_handles.end());
    if (!topology_matches_target || !complete_view_set
        || captured_view_handles != live_view_handles
        || !candidate.stable_native_draw
        || !IsPreparedCarrierReadyForCommit(
            device,
            candidate.resource,
            candidate.target,
            generation)) {
      continue;
    }

    const char* failure_stage = "unknown";
    if (!CommitD3D12CarrierTransaction(
            device,
            candidate.resource,
            candidate.target,
            std::move(live_view_handles),
            generation,
            &failure_stage)) {
      {
        std::scoped_lock lock(pending_carrier_candidates_mutex);
        rejected_carrier_candidate_handles.push_back(
            candidate.resource.handle);
      }
      RevokeCarrierGeneration(
          "carrier descriptor transaction failed", 0u, nullptr, true);
      std::ostringstream message;
      message << "Dying Light 2 carrier descriptor transaction failed once; retries for this resource are suppressed until ownership reset (stage="
              << failure_stage << ", target=" << candidate.target->name.c_str()
              << ", generation=" << generation << ", resource=0x" << std::hex
              << candidate.resource.handle << std::dec << ").";
      reshade::log::message(
          reshade::log::level::error,
          message.str().c_str());
      continue;
    }
    if (candidate.target == &graded_carrier_clone_target) {
      output_state_dirty.store(true, std::memory_order_release);
    }
    std::ostringstream message;
    message << "Dying Light 2 committed " << candidate.target->name.c_str()
            << " descriptor transaction (generation=" << generation
            << ", RTV=" << topology.render_target_count << ", SRV="
            << topology.shader_resource_count << ", UAV="
            << topology.unordered_access_count << ", resource=0x" << std::hex
            << candidate.resource.handle << std::dec << ").";
    reshade::log::message(
        reshade::log::level::info,
        message.str().c_str());
  }
}

void OnInitCarrierResourceView(
    reshade::api::device* device,
    reshade::api::resource resource,
    reshade::api::resource_usage,
    const reshade::api::resource_view_desc&,
    reshade::api::resource_view) {
  if (!IsHdrOutputReady() || !HasTrackedCarrierResource(resource)
      || HasPendingCarrierRollbackForResource(device, resource)) {
    return;
  }
  CarrierResourceViewTopology topology = {};
  renodx::utils::resource::ResourceUpgradeInfo* existing_target = nullptr;
  if (!GetCarrierResourceViewTopology(
          device,
          resource,
          &topology,
          &existing_target)) {
    return;
  }

  auto* target = existing_target;
  if (target == nullptr
      && topology.render_target_count == kPreToneRenderTargetViewCount
      && topology.shader_resource_count
             == kPreToneShaderResourceViewCount
      && topology.unordered_access_count
             == kPreToneUnorderedAccessViewCount
      && topology.unsupported_view_count == 0u) {
    target = &pre_tone_carrier_clone_target;
  } else if (
      target == nullptr
      && topology.render_target_count == kGradedRenderTargetViewCount
      && topology.shader_resource_count
             == kGradedShaderResourceViewCount
      && topology.unordered_access_count
             == kGradedUnorderedAccessViewCount
      && topology.unsupported_view_count == 0u) {
    target = &graded_carrier_clone_target;
  }
  if (target != &pre_tone_carrier_clone_target
      && target != &graded_carrier_clone_target) {
    return;
  }
  if (existing_target == nullptr) {
    const auto generation = current_output_generation.load(
        std::memory_order_acquire);
    const char* failure_stage = "unknown";
    if (PrepareCarrierTransactionAtCompleteTopology(
            device,
            resource,
            target,
            topology.clonable_view_handles,
            generation,
            &failure_stage)) {
      std::ostringstream message;
      message << "Dying Light 2 prepared " << target->name.c_str()
              << " before its first barrier/draw (generation=" << generation
              << ", RTV=" << topology.render_target_count << ", SRV="
              << topology.shader_resource_count << ", UAV="
              << topology.unordered_access_count << ", resource=0x" << std::hex
              << resource.handle << std::dec << ").";
      reshade::log::message(
          reshade::log::level::info,
          message.str().c_str());
    } else {
      std::ostringstream message;
      message << "Dying Light 2 refused unsafe late carrier preparation (stage="
              << failure_stage << ", target=" << target->name.c_str()
              << ", generation=" << generation << ", resource=0x" << std::hex
              << resource.handle << std::dec << ").";
      reshade::log::message(
          reshade::log::level::error,
          message.str().c_str());
    }
    return;
  }
  const bool topology_matches_target =
      target == &pre_tone_carrier_clone_target
          ? topology.render_target_count == kPreToneRenderTargetViewCount
                && topology.shader_resource_count
                       == kPreToneShaderResourceViewCount
                && topology.unordered_access_count
                       == kPreToneUnorderedAccessViewCount
                && topology.unsupported_view_count == 0u
          : topology.render_target_count == kGradedRenderTargetViewCount
                && topology.shader_resource_count
                       == kGradedShaderResourceViewCount
                && topology.unordered_access_count
                       == kGradedUnorderedAccessViewCount
                && topology.unsupported_view_count == 0u;
  const bool complete_view_set =
      topology.clonable_view_handles.size()
      == static_cast<std::size_t>(topology.render_target_count
                                  + topology.shader_resource_count
                                  + topology.unordered_access_count);
  if (!topology_matches_target || !complete_view_set) {
    RevokeCarrierGeneration(
        "carrier view topology drift", 0u, nullptr, true);
    reshade::log::message(
        reshade::log::level::error,
        "Dying Light 2 carrier view topology drifted; HDR replacements were revoked for this generation.");
    return;
  }

  const auto generation = current_output_generation.load(
      std::memory_order_acquire);
  if (!HasCarrierDescriptorTransaction(
          resource,
          target,
          generation,
          topology.clonable_view_handles)) {
    RevokeCarrierGeneration(
        "published carrier descriptor topology changed",
        0u,
        nullptr,
        true);
  }
}

bool OnToneMapReplace(reshade::api::command_list* command_list) {
  return renderer_modules_attached && IsHdrOutputReady()
         && IsOutputInjectionValid()
         && IsD3D12CommandList(command_list)
         && IsSceneHdrChainCommitted();
}

bool VerifyCarrierRenderTarget(
    reshade::api::command_list* command_list,
    float expected_tag,
    const char* label,
    std::atomic_bool* verified,
    std::atomic_bool* failure_logged,
    std::atomic_uint64_t* verified_render_target_view) {
  if (!IsHdrOutputReady() || !IsD3D12CommandList(command_list)
      || tracked_swapchain == nullptr
      || command_list->get_device() != tracked_swapchain->get_device()
      || verified == nullptr || failure_logged == nullptr
      || verified_render_target_view == nullptr) {
    return true;
  }
  const auto& render_targets =
      renodx::utils::swapchain::GetRenderTargets(command_list);
  if (render_targets.empty() || render_targets.front().handle == 0u) {
    return true;
  }

  const auto render_target = render_targets.front();
  auto generation = current_output_generation.load(
      std::memory_order_acquire);
  const auto existing_generation =
      expected_tag == kPreToneCarrierResourceTag
          ? pre_tone_carrier_generation.load(std::memory_order_acquire)
          : graded_carrier_generation.load(std::memory_order_acquire);
  if (verified->load(std::memory_order_acquire)
      && existing_generation == generation
      && verified_render_target_view->load(std::memory_order_acquire)
             == render_target.handle
      && generation_swapchain_identity.load(std::memory_order_acquire)
             == reinterpret_cast<std::uintptr_t>(tracked_swapchain)
      && generation_device_identity.load(std::memory_order_acquire)
             == reinterpret_cast<std::uintptr_t>(command_list->get_device())
      && generation_width.load(std::memory_order_acquire) == primary_width
      && generation_height.load(std::memory_order_acquire) == primary_height) {
    return true;
  }
  const auto resource = renodx::utils::resource::GetResourceFromView(
      command_list->get_device(),
      render_target);
  const auto existing_resource =
      expected_tag == kPreToneCarrierResourceTag
          ? pre_tone_resource_handle.load(std::memory_order_acquire)
          : graded_resource_handle.load(std::memory_order_acquire);
  auto* expected_target = expected_tag == kPreToneCarrierResourceTag
                              ? &pre_tone_carrier_clone_target
                              : &graded_carrier_clone_target;
  const std::uint32_t expected_render_target_count =
      expected_tag == kPreToneCarrierResourceTag
          ? kPreToneRenderTargetViewCount
          : kGradedRenderTargetViewCount;
  const std::uint32_t expected_shader_resource_count =
      expected_tag == kPreToneCarrierResourceTag
          ? kPreToneShaderResourceViewCount
          : kGradedShaderResourceViewCount;
  const std::uint32_t expected_unordered_access_count =
      expected_tag == kPreToneCarrierResourceTag
          ? kPreToneUnorderedAccessViewCount
          : kGradedUnorderedAccessViewCount;
  float resource_tag = -1.f;
  std::uint64_t resource_clone = 0u;
  bool clone_enabled = false;
  bool native_resource_contract_valid = false;
  bool resource_contract_valid = false;
  std::vector<std::uint64_t> resource_view_handles;
  if (resource.handle != 0u) {
    renodx::utils::resource::GetResourceInfo(
        resource,
        [&](const renodx::utils::resource::ResourceInfo& info) {
          resource_tag = info.resource_tag;
          resource_clone = info.clone.handle;
          clone_enabled = info.clone_enabled;
          resource_view_handles.assign(
              info.resource_view_handles.begin(),
              info.resource_view_handles.end());
          native_resource_contract_valid =
              !info.destroyed && !info.is_clone
              && info.device == command_list->get_device()
              && info.desc.type == reshade::api::resource_type::texture_2d
              && info.desc.texture.format
                     == reshade::api::format::r8g8b8a8_typeless
              && info.desc.texture.width == primary_width
              && info.desc.texture.height == primary_height
              && info.desc.texture.depth_or_layers == 1u
              && info.desc.texture.levels == 1u
              && info.desc.texture.samples == 1u
              && info.desc.usage == kCarrierUsage;
          resource_contract_valid = native_resource_contract_valid
                                    && info.clone_target == expected_target;
        });
  }
  std::uint64_t view_clone = 0u;
  bool render_target_contract_valid = false;
  renodx::utils::resource::GetResourceViewInfo(
      render_target,
      [&](const renodx::utils::resource::ResourceViewInfo& info) {
        view_clone = info.clone.handle;
        render_target_contract_valid =
            !info.destroyed && !info.is_clone
            && info.device == command_list->get_device()
            && info.original_resource.handle == resource.handle
            && info.clone_target == expected_target && info.clone_enabled
            && info.clone_resource.handle == resource_clone
            && info.usage == reshade::api::resource_usage::render_target;
      });
  std::uint32_t render_target_clone_count = 0u;
  std::uint32_t shader_resource_clone_count = 0u;
  std::uint32_t unordered_access_clone_count = 0u;
  std::uint32_t unsupported_view_count = 0u;
  std::uint64_t exact_shader_resource_clone = 0u;
  std::uint64_t exact_shader_resource_view = 0u;
  bool view_contracts_valid = true;
  std::vector<std::uint64_t> candidate_view_handles;
  for (const auto view_handle : resource_view_handles) {
    bool relevant_view = false;
    bool relevant_view_valid = false;
    renodx::utils::resource::GetResourceViewInfo(
        {view_handle},
        [&](const renodx::utils::resource::ResourceViewInfo& info) {
          if (info.destroyed || info.is_clone
              || info.original_resource.handle != resource.handle) {
            return;
          }
          if (info.usage == reshade::api::resource_usage::render_target) {
            relevant_view = true;
            ++render_target_clone_count;
          } else if (info.usage
                     == reshade::api::resource_usage::shader_resource) {
            relevant_view = true;
            ++shader_resource_clone_count;
            const bool exact_full_resource_srv =
                IsFullSingleSubresourceTexture2DView(info.desc)
                && info.desc.format
                       == reshade::api::format::r8g8b8a8_unorm_srgb;
            if (exact_full_resource_srv) {
              exact_shader_resource_clone = info.clone.handle;
              exact_shader_resource_view = view_handle;
            }
          } else if (
              info.usage == reshade::api::resource_usage::unordered_access) {
            relevant_view = true;
            ++unordered_access_clone_count;
          } else {
            ++unsupported_view_count;
          }
          relevant_view_valid = !relevant_view
                                || (info.clone.handle != 0u
                                    && info.clone_resource.handle
                                           == resource_clone
                                    && info.clone_target == expected_target
                                    && info.clone_enabled);
        });
    if (relevant_view && !relevant_view_valid) view_contracts_valid = false;
    if (relevant_view) candidate_view_handles.push_back(view_handle);
  }

  bool clone_resource_valid = false;
  if (resource_clone != 0u) {
    const auto clone_desc = command_list->get_device()->get_resource_desc(
        {resource_clone});
    clone_resource_valid =
        clone_desc.type == reshade::api::resource_type::texture_2d
        && clone_desc.texture.format
               == reshade::api::format::r16g16b16a16_typeless
        && clone_desc.texture.width == primary_width
        && clone_desc.texture.height == primary_height
        && clone_desc.texture.depth_or_layers == 1u
        && clone_desc.texture.levels == 1u
        && clone_desc.texture.samples == 1u;
  }
  bool valid = resource_tag == expected_tag && resource_contract_valid
               && resource_clone != 0u
               && view_clone != 0u
               && clone_enabled && clone_resource_valid
               && render_target_contract_valid && view_contracts_valid
               && render_target_clone_count
                      == expected_render_target_count
               && shader_resource_clone_count
                      == expected_shader_resource_count
               && unordered_access_clone_count
                      == expected_unordered_access_count
               && candidate_view_handles.size()
                      == static_cast<std::size_t>(render_target_clone_count
                                                  + shader_resource_clone_count
                                                  + unordered_access_clone_count)
               && unsupported_view_count == 0u
               && exact_shader_resource_clone != 0u
               && exact_shader_resource_view != 0u;

  if (!valid && resource.handle != 0u && resource_clone == 0u && !clone_enabled
      && render_target_clone_count == expected_render_target_count
      && shader_resource_clone_count == expected_shader_resource_count
      && unordered_access_clone_count == expected_unordered_access_count
      && candidate_view_handles.size()
             == static_cast<std::size_t>(render_target_clone_count
                                         + shader_resource_clone_count
                                         + unordered_access_clone_count)
      && unsupported_view_count == 0u) {
    if (!MarkPreparedCarrierNativeDraw(
            command_list->get_device(),
            resource,
            expected_target,
            generation,
            candidate_view_handles)) {
      std::scoped_lock activity_lock(carrier_resource_activities_mutex);
      if (auto* activity = FindCarrierResourceActivityLocked(
              command_list->get_device(), resource);
          activity != nullptr && !activity->prepared) {
        activity->tainted_before_prepare = true;
      }
      return true;
    }
    QueueCarrierCandidate(
        command_list->get_device(),
        resource,
        expected_target,
        generation,
        std::move(candidate_view_handles),
        true);
    failure_logged->store(false, std::memory_order_release);
    return true;
  }

  const bool owned_resource_changed =
      verified->load(std::memory_order_acquire)
      && (existing_generation != generation
          || existing_resource != resource.handle || !valid);
  if (owned_resource_changed) {
    RevokeCarrierGeneration(
        valid ? "the exact carrier resource changed at its native draw"
              : "the active carrier resource contract became invalid",
        valid ? resource.handle : 0u,
        valid ? expected_target : nullptr,
        true);
    generation = current_output_generation.load(std::memory_order_acquire);
  }

  valid = valid && tracked_swapchain != nullptr
          && generation_swapchain_identity.load(std::memory_order_acquire)
                 == reinterpret_cast<std::uintptr_t>(tracked_swapchain)
          && generation_device_identity.load(std::memory_order_acquire)
                 == reinterpret_cast<std::uintptr_t>(command_list->get_device())
          && generation_width.load(std::memory_order_acquire) == primary_width
          && generation_height.load(std::memory_order_acquire) == primary_height
          && current_output_generation.load(std::memory_order_acquire)
                 == generation;
  const bool carrier_already_current =
      valid && verified->load(std::memory_order_acquire)
      && existing_generation == generation
      && existing_resource == resource.handle;
  if (carrier_already_current) {
    verified_render_target_view->store(
        render_target.handle,
        std::memory_order_release);
    return true;
  }
  if (!valid
      && failure_logged->exchange(true, std::memory_order_acq_rel)) {
    return true;
  }
  std::ostringstream message;
  message << "Dying Light 2 " << label << " carrier contract "
          << (valid ? "verified" : "FAILED")
          << " (resource=0x" << std::hex << resource.handle
          << ", resource clone=0x" << resource_clone
          << ", view clone=0x" << view_clone << std::dec
          << ", RTV clones=" << render_target_clone_count
          << ", SRV clones=" << shader_resource_clone_count
          << ", UAV clones=" << unordered_access_clone_count
          << ", tag=" << resource_tag
          << ", enabled=" << (clone_enabled ? "true" : "false")
          << ").";
  reshade::log::message(
      valid ? reshade::log::level::info : reshade::log::level::error,
      message.str().c_str());
  if (valid) {
    failure_logged->store(false, std::memory_order_release);
    if (expected_tag == kPreToneCarrierResourceTag) {
      pre_tone_resource_handle.store(
          resource.handle,
          std::memory_order_release);
      pre_tone_srv_clone_handle.store(
          exact_shader_resource_clone,
          std::memory_order_release);
      pre_tone_srv_view_handle.store(
          exact_shader_resource_view,
          std::memory_order_release);
      pre_tone_carrier_generation.store(generation, std::memory_order_release);
    } else {
      graded_resource_handle.store(
          resource.handle,
          std::memory_order_release);
      graded_srv_clone_handle.store(
          exact_shader_resource_clone,
          std::memory_order_release);
      graded_srv_view_handle.store(
          exact_shader_resource_view,
          std::memory_order_release);
      graded_carrier_generation.store(generation, std::memory_order_release);
    }
    verified->store(true, std::memory_order_release);
    verified_render_target_view->store(
        render_target.handle,
        std::memory_order_release);
    if (expected_tag == kGradedCarrierResourceTag) {
      SetFinalInputKind(FinalInputKind::ENCODED_FLOAT_CARRIER);
    }
    if (IsCarrierChainReady()) {
      scene_hdr_commit_pending_generation.store(
          generation,
          std::memory_order_release);
    }
    output_state_dirty.store(true, std::memory_order_release);
  }
  return true;
}

bool OnPreToneCarrierDraw(
    reshade::api::command_list* command_list,
    std::atomic_uint64_t* verified_render_target_view) {
  return VerifyCarrierRenderTarget(
      command_list,
      kPreToneCarrierResourceTag,
      "pre-tone",
      &pre_tone_carrier_verified,
      &pre_tone_carrier_failure_logged,
      verified_render_target_view);
}

bool OnFilmicPreToneCarrierDraw(reshade::api::command_list* command_list) {
  return OnPreToneCarrierDraw(
      command_list,
      &filmic_pre_tone_render_target_view_handle);
}

bool OnRationalPreToneCarrierDraw(reshade::api::command_list* command_list) {
  return OnPreToneCarrierDraw(
      command_list,
      &rational_pre_tone_render_target_view_handle);
}

bool OnExposureReplace(reshade::api::command_list* command_list) {
  return renderer_modules_attached && IsHdrOutputReady()
         && IsOutputInjectionValid()
         && IsD3D12CommandList(command_list)
         && IsSceneHdrChainCommitted();
}

bool OnFilmicExposureReplace(reshade::api::command_list* command_list) {
  return OnExposureReplace(command_list);
}

bool OnRationalExposureReplace(reshade::api::command_list* command_list) {
  return OnExposureReplace(command_list);
}

bool OnToneMapDraw(reshade::api::command_list* command_list) {
  return VerifyCarrierRenderTarget(
      command_list,
      kGradedCarrierResourceTag,
      "graded scene/UI",
      &graded_carrier_verified,
      &graded_carrier_failure_logged,
      &graded_render_target_view_handle);
}

void OnToneMapReplacementDrawn(reshade::api::command_list*) {
  if (rendered_mapper.load(std::memory_order_relaxed) != applied_mapper) {
    rendered_mapper.store(applied_mapper, std::memory_order_release);
  }
}

reshade::api::resource_view GetPreToneCarrierSrv(
    reshade::api::command_list*) {
  if (!IsSceneHdrChainCommitted()) return {0u};
  return {pre_tone_srv_clone_handle.load(std::memory_order_acquire)};
}

bool IsFinalBlitEligibilityCurrent(
    reshade::api::command_list* command_list,
    const FinalBlitEligibilityToken& token) {
  return token.valid && command_list != nullptr
         && token.command_list_identity
                == reinterpret_cast<std::uintptr_t>(command_list)
         && current_output_generation.load(std::memory_order_acquire)
                == token.generation
         && reinterpret_cast<std::uintptr_t>(tracked_swapchain)
                == token.swapchain_identity
         && token.device_identity
                == reinterpret_cast<std::uintptr_t>(
                    command_list->get_device());
}

bool OnFinalBlitReplace(reshade::api::command_list* command_list) {
  final_blit_eligibility = {};
  const auto generation = current_output_generation.load(
      std::memory_order_acquire);
  const auto swapchain_identity = reinterpret_cast<std::uintptr_t>(
      tracked_swapchain);
  if (!renderer_modules_attached || !IsHdrOutputReady()
      || !IsD3D12CommandList(command_list)
      || !IsOutputInjectionValid()
      || !HasBackBufferRenderTargetForPrimarySwapchain(
          command_list,
          generation)) {
    return false;
  }
  const auto input_kind = shader_injection.wide_scene_valid >= 0.5f
                              ? FinalInputKind::ENCODED_FLOAT_CARRIER
                              : FinalInputKind::NATIVE_SRGB;
  const auto reported_kind = static_cast<int>(input_kind);
  if (reported_final_input_kind.load(std::memory_order_acquire)
          != reported_kind
      && reported_final_input_kind.exchange(
             reported_kind,
             std::memory_order_acq_rel)
             != reported_kind) {
    reshade::log::message(
        reshade::log::level::info,
        input_kind == FinalInputKind::ENCODED_FLOAT_CARRIER
            ? "Dying Light 2 final input: verified RGBA16F carrier (explicit sRGB decode)."
            : "Dying Light 2 final input: native R8 sRGB loading/video (hardware-decoded).");
  }
  final_blit_eligibility = {
      .valid = true,
      .generation = generation,
      .swapchain_identity = swapchain_identity,
      .device_identity = reinterpret_cast<std::uintptr_t>(
          command_list->get_device()),
      .command_list_identity = reinterpret_cast<std::uintptr_t>(command_list),
      .output_preset = shader_injection.swap_chain_output_preset >= 0.5f
                           ? static_cast<std::uint32_t>(
                                 DYINGLIGHT2_OUTPUT_HDR10)
                           : static_cast<std::uint32_t>(DYINGLIGHT2_OUTPUT_SDR),
  };
  return true;
}

void OnFinalBlitReplacementDrawn(reshade::api::command_list* command_list) {
  const auto eligibility = final_blit_eligibility;
  final_blit_eligibility = {};
  const auto generation = current_output_generation.load(
      std::memory_order_acquire);
  const auto swapchain_identity = reinterpret_cast<std::uintptr_t>(
      tracked_swapchain);
  if (!eligibility.valid
      || generation != eligibility.generation
      || swapchain_identity != eligibility.swapchain_identity
      || !IsFinalBlitEligibilityCurrent(command_list, eligibility)) {
    return;
  }
  final_blit_output_preset_this_frame.store(
      eligibility.output_preset,
      std::memory_order_release);
  if (latched_output_generation.load(std::memory_order_relaxed)
      != eligibility.generation) {
    latched_output_generation.store(
        eligibility.generation,
        std::memory_order_release);
    final_output_path_latched.store(true, std::memory_order_release);
  }
  final_blit_replaced_this_frame.store(true, std::memory_order_release);
}

renodx::mods::shader::CustomShaders custom_shaders = {
    {
        supported_build::kToneMapShaderCrc,
        {
            .crc32 = supported_build::kToneMapShaderCrc,
            .on_replace = &OnToneMapReplace,
            .on_draw = &OnToneMapDraw,
            .code_by_device = {
                {
                    reshade::api::device_api::d3d12,
                    __dyinglight2_tonemap_renodrt,
                },
            },
            .views = {
                {
                    .type = reshade::api::descriptor_type::texture_shader_resource_view,
                    .slot = 0u,
                    .space = 50u,
                    .get_view = &GetPreToneCarrierSrv,
                },
            },
            .on_replacement_drawn = &OnToneMapReplacementDrawn,
        },
    },
    {
        supported_build::kRationalExposureShaderCrc,
        {
            .crc32 = supported_build::kRationalExposureShaderCrc,
            .on_replace = &OnRationalExposureReplace,
            .on_draw = &OnRationalPreToneCarrierDraw,
            .code_by_device = {
                {
                    reshade::api::device_api::d3d12,
                    __0x2378686B,
                },
            },
        },
    },
    {
        supported_build::kFilmicExposureShaderCrc,
        {
            .crc32 = supported_build::kFilmicExposureShaderCrc,
            .on_replace = &OnFilmicExposureReplace,
            .on_draw = &OnFilmicPreToneCarrierDraw,
            .code_by_device = {
                {
                    reshade::api::device_api::d3d12,
                    __0x3E36DA5B,
                },
            },
        },
    },
    {
        supported_build::kFinalBlitShaderCrc,
        {
            .crc32 = supported_build::kFinalBlitShaderCrc,
            .on_replace = &OnFinalBlitReplace,
            .code_by_device = {
                {
                    reshade::api::device_api::d3d12,
                    __0xAD085E81,
                },
            },
            .on_replacement_drawn = &OnFinalBlitReplacementDrawn,
        },
    },
};

void UpdatePeakBrightnessStatusLabel() {
  if (peak_brightness_status_setting != nullptr) {
    peak_brightness_status_setting->label = peak_brightness_status;
  }
}

void UpdateActiveMapperStatus() {
  const int active = rendered_mapper.load(std::memory_order_acquire);
  if (active == reported_rendered_mapper || active < 0
      || active >= static_cast<int>(kToneMapLabels.size())) {
    return;
  }
  reported_rendered_mapper = active;
  active_mapper_status = std::string("Active mapper: ")
                         + kToneMapLabels[static_cast<std::size_t>(active)]
                         + ".";
  if (active_mapper_status_setting != nullptr) {
    active_mapper_status_setting->label = active_mapper_status;
  }
}

void ResolvePeakBrightness() {
  std::ostringstream status;
  if (peak_brightness_source >= 0.5f) {
    shader_injection.peak_white_nits = std::clamp(
        std::isfinite(manual_peak_nits) ? manual_peak_nits : kFallbackPeakNits,
        48.f,
        4000.f);
    status << "Manual: effective peak is "
           << std::lround(shader_injection.peak_white_nits) << " nits.";
  } else if (detected_peak_nits.has_value()
             && std::isfinite(*detected_peak_nits)
             && *detected_peak_nits >= 48.f
             && *detected_peak_nits <= 4000.f) {
    shader_injection.peak_white_nits = *detected_peak_nits;
    status << "Auto: monitor metadata reports "
           << std::lround(shader_injection.peak_white_nits) << " nits.";
  } else {
    shader_injection.peak_white_nits = kFallbackPeakNits;
    status << "Auto: HDR monitor peak is unavailable; using "
           << std::lround(kFallbackPeakNits) << " nits fallback.";
  }
  peak_brightness_status = status.str();
  UpdatePeakBrightnessStatusLabel();
}

void OnPeakBrightnessSettingsChanged() {
  ResolvePeakBrightness();
}

void UpdateRestartRequired() {
  restart_required.store(
      requested_wide_pipeline_mode != boot_wide_pipeline_mode,
      std::memory_order_release);
}

void UpdateColorVolumeSelection() {
  const int mode = std::clamp(
      static_cast<int>(std::lround(requested_color_volume_mode)),
      static_cast<int>(DYINGLIGHT2_COLOR_VOLUME_OFF),
      static_cast<int>(DYINGLIGHT2_COLOR_VOLUME_FULL_SCENE));
  const bool target_bt2020 = requested_color_volume_target
                             >= DYINGLIGHT2_COLOR_VOLUME_TARGET_BT2020;
  shader_injection.color_volume_mode = static_cast<float>(
      mode + (mode != static_cast<int>(DYINGLIGHT2_COLOR_VOLUME_OFF)
                      && target_bt2020
                  ? static_cast<int>(DYINGLIGHT2_COLOR_VOLUME_BT2020_OFFSET)
                  : 0));
}

bool IsPsychoVMode() {
  return requested_tone_map_type
             >= DYINGLIGHT2_TONEMAP_PSYCHOV_17
         && requested_tone_map_type
                <= DYINGLIGHT2_TONEMAP_PSYCHOV_30;
}

bool IsCustomToneMapMode() {
  return requested_tone_map_type
         != DYINGLIGHT2_TONEMAP_VANILLA;
}

bool IsCustomHdrToneMapMode() {
  return IsHdrOutputReady() && IsCustomToneMapMode();
}

renodx::utils::settings::Settings settings = {
    new renodx::utils::settings::Setting{
        .key = "BuildStatus",
        .value_type = renodx::utils::settings::SettingValueType::TEXT,
        .can_reset = false,
        .label = build_status,
        .section = "Status",
        .tint = 0xFF7F00,
        .is_sticky = true,
    },
    new renodx::utils::settings::Setting{
        .key = "RestartRequiredStatus",
        .value_type = renodx::utils::settings::SettingValueType::TEXT,
        .can_reset = false,
        .label = "Restart Dying Light 2 to apply the RenoDX or wide-pipeline change.",
        .section = "Status",
        .tint = 0xFF7F00,
        .is_visible = []() {
          return restart_required.load(std::memory_order_acquire);
        },
        .is_sticky = true,
    },
    new renodx::utils::settings::Setting{
        .key = "DisplayHDRStatus",
        .value_type = renodx::utils::settings::SettingValueType::TEXT,
        .can_reset = false,
        .label = display_warning,
        .section = "Status",
        .tint = 0xFF7F00,
        .is_visible = []() { return display_warning_visible; },
        .is_sticky = true,
    },
    new renodx::utils::settings::Setting{
        .key = "SettingsMode",
        .binding = &current_settings_mode,
        .value_type = renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = 0.f,
        .can_reset = false,
        .label = "Settings Mode",
        .labels = {"Simple", "Advanced"},
        .is_global = true,
    },
    new renodx::utils::settings::Setting{
        .key = "WideGamutPipeline",
        .binding = &requested_wide_pipeline_mode,
        .value_type = renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = DYINGLIGHT2_WIDE_PIPELINE_COMPATIBILITY,
        .can_reset = false,
        .label = "Wide Gamut Pipeline",
        .section = "Display Output",
        .tooltip = "Compatibility remains the production path until a separate scene/UI resource contract is proven. Changing this setting requires a game restart.",
        .labels = {"Compatibility", "Native BT.2020 (Unavailable)"},
        .is_enabled = []() { return false; },
        .on_change_value = [](float, float) { UpdateRestartRequired(); },
        .is_global = true,
        .is_sticky = true,
    },
    new renodx::utils::settings::Setting{
        .key = "ToneMapType",
        .binding = &requested_tone_map_type,
        .value_type = renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = DYINGLIGHT2_TONEMAP_RENO_DRT,
        .label = "Tone Mapper",
        .section = "Tone Mapping",
        .labels = {"Dying Light 2 Vanilla", "PsychoV-17", "PsychoV-22", "PsychoV-24", "PsychoV-25", "PsychoV-30", "RenoDRT"},
    },
    new renodx::utils::settings::Setting{
        .key = "PeakBrightnessSource",
        .binding = &peak_brightness_source,
        .value_type = renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = 0.f,
        .label = "Peak Brightness Source",
        .section = "Tone Mapping",
        .labels = {"Auto", "Manual"},
        .on_change_value = [](float, float) {
          OnPeakBrightnessSettingsChanged();
        },
    },
    new renodx::utils::settings::Setting{
        .key = "ToneMapPeakNits",
        .binding = &manual_peak_nits,
        .default_value = 1000.f,
        .can_reset = false,
        .label = "Manual Peak Brightness",
        .section = "Tone Mapping",
        .min = 48.f,
        .max = 4000.f,
        .is_enabled = []() { return peak_brightness_source >= 0.5f; },
        .on_change_value = [](float, float) { OnPeakBrightnessSettingsChanged(); },
    },
    peak_brightness_status_setting = new renodx::utils::settings::Setting{
        .key = "PeakBrightnessStatus",
        .value_type = renodx::utils::settings::SettingValueType::TEXT,
        .can_reset = false,
        .label = peak_brightness_status,
        .section = "Tone Mapping",
    },
    active_mapper_status_setting = new renodx::utils::settings::Setting{
        .key = "ActiveMapperStatus",
        .value_type = renodx::utils::settings::SettingValueType::TEXT,
        .can_reset = false,
        .label = active_mapper_status,
        .section = "Tone Mapping",
    },
    new renodx::utils::settings::Setting{
        .key = "ToneMapGameNits",
        .binding = &shader_injection.diffuse_white_nits,
        .default_value = 203.f,
        .label = "Game Brightness",
        .section = "Tone Mapping",
        .min = 48.f,
        .max = 500.f,
    },
    new renodx::utils::settings::Setting{
        .key = "ToneMapUINits",
        .binding = &shader_injection.graphics_white_nits,
        .default_value = 203.f,
        .label = "UI Brightness",
        .section = "Tone Mapping",
        .min = 48.f,
        .max = 500.f,
    },
    new renodx::utils::settings::Setting{
        .key = "HDRColorVolumeMode",
        .binding = &requested_color_volume_mode,
        .value_type = renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = DYINGLIGHT2_COLOR_VOLUME_OFF,
        .label = "HDR Color Volume",
        .section = "Tone Mapping",
        .tooltip = "Controlled color-volume reconstruction from the game's BT.709 scene signal. It does not recover native wide-gamut source data.",
        .labels = {"Off", "Highlights", "Full Scene"},
        .is_enabled = []() { return IsCustomHdrToneMapMode(); },
        .on_change_value = [](float, float) { UpdateColorVolumeSelection(); },
    },
    new renodx::utils::settings::Setting{
        .key = "HDRColorVolumeTarget",
        .binding = &requested_color_volume_target,
        .value_type = renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = DYINGLIGHT2_COLOR_VOLUME_TARGET_DISPLAY_P3,
        .label = "Color Volume Gamut",
        .section = "Tone Mapping",
        .tooltip = "Display P3 uses the D65 display primaries commonly reported as P3 by HDR analyzers. BT.2020 expands farther and is intentionally more aggressive.",
        .labels = {"Display P3 (D65)", "BT.2020"},
        .is_enabled = []() { return IsCustomHdrToneMapMode()
                                    && requested_color_volume_mode
                                           != DYINGLIGHT2_COLOR_VOLUME_OFF; },
        .on_change_value = [](float, float) { UpdateColorVolumeSelection(); },
    },
    new renodx::utils::settings::Setting{
        .key = "HDRColorVolumeStrength",
        .binding = &shader_injection.color_volume_strength,
        .default_value = 0.f,
        .label = "Gamut Expansion",
        .section = "Tone Mapping",
        .tooltip = "At 100%, maps the BT.709 boundary toward the selected gamut while preserving luminance and hue direction.",
        .max = 100.f,
        .is_enabled = []() { return IsCustomHdrToneMapMode()
                                    && requested_color_volume_mode
                                           != DYINGLIGHT2_COLOR_VOLUME_OFF; },
        .parse = [](float value) { return value * 0.01f; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeExposure",
        .binding = &shader_injection.tone_map_exposure,
        .default_value = 1.f,
        .label = "Exposure",
        .section = "Color Grading",
        .max = 2.f,
        .format = "%.2f",
        .is_enabled = []() { return IsCustomToneMapMode(); },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeHighlights",
        .binding = &shader_injection.tone_map_highlights,
        .default_value = 50.f,
        .label = "Highlights",
        .section = "Color Grading",
        .max = 100.f,
        .is_enabled = []() { return IsCustomToneMapMode(); },
        .parse = [](float value) { return value * 0.02f; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeShadows",
        .binding = &shader_injection.tone_map_shadows,
        .default_value = 50.f,
        .label = "Shadows",
        .section = "Color Grading",
        .max = 100.f,
        .is_enabled = []() { return IsCustomToneMapMode(); },
        .parse = [](float value) { return value * 0.02f; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeContrast",
        .binding = &shader_injection.tone_map_contrast,
        .default_value = 50.f,
        .label = "Contrast",
        .section = "Color Grading",
        .max = 100.f,
        .is_enabled = []() { return IsCustomToneMapMode(); },
        .parse = [](float value) { return value * 0.02f; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeSaturation",
        .binding = &shader_injection.tone_map_saturation,
        .default_value = 50.f,
        .label = "Saturation",
        .section = "Color Grading",
        .max = 100.f,
        .is_enabled = []() { return IsCustomToneMapMode(); },
        .parse = [](float value) { return value * 0.02f; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeHighlightSaturation",
        .binding = &shader_injection.tone_map_highlight_saturation,
        .default_value = 50.f,
        .label = "Highlight Saturation",
        .section = "Color Grading",
        .max = 100.f,
        .is_enabled = []() { return IsCustomToneMapMode(); },
        .parse = [](float value) { return value * 0.02f; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeConeResponse",
        .binding = &shader_injection.psychov_cone_response,
        .default_value = 50.f,
        .label = "PsychoV Cone Response",
        .section = "Color Grading",
        .max = 100.f,
        .parse = [](float value) { return value * 0.02f; },
        .is_visible = []() { return IsPsychoVMode(); },
    },
    new renodx::utils::settings::Setting{
        .key = "ToneMapPsychoVExposureMatch",
        .binding = &shader_injection.psychov_exposure_match,
        .value_type = renodx::utils::settings::SettingValueType::BOOLEAN,
        .default_value = 1.f,
        .label = "PsychoV Exposure Match",
        .section = "Color Grading",
        .is_visible = []() { return IsPsychoVMode(); },
    },
    new renodx::utils::settings::Setting{
        .key = "ToneMapPsychoVVanillaHDRSlope",
        .binding = &shader_injection.psychov_vanilla_slope,
        .default_value = 100.f,
        .label = "PsychoV Vanilla HDR Slope",
        .section = "Color Grading",
        .max = 100.f,
        .is_enabled = []() { return IsCustomToneMapMode(); },
        .parse = [](float value) { return value * 0.01f; },
        .is_visible = []() { return IsPsychoVMode(); },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeStrength",
        .binding = &shader_injection.lut_strength,
        .default_value = 100.f,
        .label = "LUT Strength",
        .section = "Color Grading",
        .max = 100.f,
        .parse = [](float value) { return value * 0.01f; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeLUTScaling",
        .binding = &shader_injection.lut_scaling,
        .default_value = 100.f,
        .label = "LUT Scaling",
        .section = "Color Grading",
        .max = 100.f,
        .is_enabled = []() { return IsCustomToneMapMode(); },
        .parse = [](float value) { return value * 0.01f; },
    },
};

void MigrateSettings() {
  int schema_version = 0;
  if (reshade::get_config_value(
          nullptr,
          "renodx",
          "DyingLight2MapperSchemaVersion",
          schema_version)
      && schema_version >= kMapperSchemaVersion) {
    return;
  }

  static constexpr std::array<const char*, 3u> kPresetSections = {
      "renodx-preset1",
      "renodx-preset2",
      "renodx-preset3",
  };
  for (const auto* section : kPresetSections) {
    if (schema_version < 1) {
      int legacy_mapper = 0;
      if (reshade::get_config_value(
              nullptr,
              section,
              "ToneMapType",
              legacy_mapper)) {
        const int migrated_mapper = legacy_mapper == 0 ? 0 : 6;
        reshade::set_config_value(
            nullptr,
            section,
            "ToneMapType",
            migrated_mapper);
      }

      float lut_scaling = 100.f;
      if (!reshade::get_config_value(
              nullptr,
              section,
              "ColorGradeLUTScaling",
              lut_scaling)) {
        reshade::set_config_value(
            nullptr,
            section,
            "ColorGradeLUTScaling",
            100.f);
      }
    }

    if (schema_version < 2) {
      int color_volume_mode = 0;
      if (!reshade::get_config_value(
              nullptr,
              section,
              "HDRColorVolumeMode",
              color_volume_mode)) {
        reshade::set_config_value(
            nullptr,
            section,
            "HDRColorVolumeMode",
            static_cast<int>(DYINGLIGHT2_COLOR_VOLUME_OFF));
      }

      float color_volume_strength = 100.f;
      if (!reshade::get_config_value(
              nullptr,
              section,
              "HDRColorVolumeStrength",
              color_volume_strength)) {
        reshade::set_config_value(
            nullptr,
            section,
            "HDRColorVolumeStrength",
            0.f);
      }
    }

    if (schema_version < 3) {
      int wide_pipeline_mode = 0;
      if (!reshade::get_config_value(
              nullptr,
              section,
              "WideGamutPipeline",
              wide_pipeline_mode)) {
        reshade::set_config_value(
            nullptr,
            section,
            "WideGamutPipeline",
            static_cast<int>(DYINGLIGHT2_WIDE_PIPELINE_COMPATIBILITY));
      }
    }

    if (schema_version < 4) {
      int color_volume_target = 0;
      if (!reshade::get_config_value(
              nullptr,
              section,
              "HDRColorVolumeTarget",
              color_volume_target)) {
        reshade::set_config_value(
            nullptr,
            section,
            "HDRColorVolumeTarget",
            static_cast<int>(
                DYINGLIGHT2_COLOR_VOLUME_TARGET_DISPLAY_P3));
      }
    }
  }
  reshade::set_config_value(
      nullptr,
      "renodx",
      "DyingLight2MapperSchemaVersion",
      kMapperSchemaVersion);
}

void OnPresetOff() {
  const bool updated = renodx::utils::settings::UpdateSettings({
      {"WideGamutPipeline", DYINGLIGHT2_WIDE_PIPELINE_COMPATIBILITY},
      {"ToneMapType", DYINGLIGHT2_TONEMAP_VANILLA},
      {"PeakBrightnessSource", kPeakSourceManual},
      {"ToneMapPeakNits", 203.f},
      {"ToneMapGameNits", 203.f},
      {"ToneMapUINits", 203.f},
      {"HDRColorVolumeMode", DYINGLIGHT2_COLOR_VOLUME_OFF},
      {"HDRColorVolumeTarget", DYINGLIGHT2_COLOR_VOLUME_TARGET_DISPLAY_P3},
      {"HDRColorVolumeStrength", 0.f},
      {"ColorGradeExposure", 1.f},
      {"ColorGradeHighlights", 50.f},
      {"ColorGradeShadows", 50.f},
      {"ColorGradeContrast", 50.f},
      {"ColorGradeSaturation", 50.f},
      {"ColorGradeHighlightSaturation", 50.f},
      {"ColorGradeConeResponse", 50.f},
      {"ToneMapPsychoVExposureMatch", 1.f},
      {"ToneMapPsychoVVanillaHDRSlope", 100.f},
      {"ColorGradeStrength", 100.f},
      {"ColorGradeLUTScaling", 100.f},
  });
  if (!updated) {
    reshade::log::message(
        reshade::log::level::error,
        "Dying Light 2 Preset Off contains an unknown setting key.");
  }
  renodx::utils::settings::SaveSettings("renodx-preset1");
  renodx::utils::settings::SaveGlobalSettings();
  ResolvePeakBrightness();
  UpdateColorVolumeSelection();
  applied_mapper = -1;
  UpdateRestartRequired();
}

void OnPresetChanged() {
  ResolvePeakBrightness();
  UpdateColorVolumeSelection();
  applied_mapper = -1;
}

void RefreshDisplayState(reshade::api::swapchain* swapchain) {
  const auto display_info =
      renodx::utils::swapchain::GetDisplayInfo(swapchain, false);
  display_state_known = true;
  display_hdr_supported = display_info.hdr_supported;
  display_hdr_enabled = display_info.hdr_enabled;
  display_warning_visible = !display_hdr_supported || !display_hdr_enabled;

  if (display_hdr_enabled
      && std::isfinite(display_info.peak_nits)
      && display_info.peak_nits >= 48.f
      && display_info.peak_nits <= 4000.f) {
    detected_peak_nits = display_info.peak_nits;
  } else {
    detected_peak_nits.reset();
  }

  ResolvePeakBrightness();
  output_state_dirty.store(true, std::memory_order_release);
}

std::optional<DXGI_COLOR_SPACE_TYPE> GetDxgiColorSpace(
    reshade::api::color_space color_space) {
  switch (color_space) {
    case reshade::api::color_space::srgb_nonlinear:
      return DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    case reshade::api::color_space::hdr10_st2084:
      return DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    default:
      return std::nullopt;
  }
}

std::optional<reshade::api::color_space> GetNativeColorSpace(
    reshade::api::swapchain* swapchain) {
  if (swapchain == nullptr || swapchain->get_native() == 0u) {
    return std::nullopt;
  }
  auto* native_swapchain = reinterpret_cast<IDXGISwapChain*>(
      static_cast<std::uintptr_t>(swapchain->get_native()));
  // DXGI exposes SetColorSpace1 on IDXGISwapChain3, but does not expose a
  // public GetColorSpace1. ReShade records the successfully applied value in
  // this stable private-data slot; reading it avoids relying on ReShade's
  // API-side color-space cache, which is intentionally allowed to be unknown.
  static constexpr GUID kSwapChainColorSpace = {
      0x018B57E4,
      0x1493,
      0x4953,
      {0xAD, 0xF2, 0xDE, 0x6D, 0x99, 0xCC, 0x05, 0xE5}};
  DXGI_COLOR_SPACE_TYPE native_color_space =
      DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
  UINT color_space_size = sizeof(native_color_space);
  const bool has_private_color_space =
      SUCCEEDED(native_swapchain->GetPrivateData(
          kSwapChainColorSpace,
          &color_space_size,
          &native_color_space))
      && color_space_size == sizeof(native_color_space);
  if (!has_private_color_space) {
    // P709 is the DXGI default for a newly created SDR swapchain. Do not
    // report an arbitrary HDR value when no successful SetColorSpace1 has
    // been recorded yet.
    native_color_space = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
  }
  if (native_color_space == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709) {
    return reshade::api::color_space::srgb_nonlinear;
  }
  if (native_color_space == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) {
    return reshade::api::color_space::hdr10_st2084;
  }
  return std::nullopt;
}

bool IsNativeColorSpaceSupported(
    reshade::api::swapchain* swapchain,
    reshade::api::color_space color_space) {
  const auto native_color_space = GetDxgiColorSpace(color_space);
  if (!native_color_space.has_value() || swapchain == nullptr
      || swapchain->get_native() == 0u) {
    return false;
  }
  auto* native_swapchain = reinterpret_cast<IDXGISwapChain*>(
      static_cast<std::uintptr_t>(swapchain->get_native()));
  IDXGISwapChain4* swapchain4 = nullptr;
  if (FAILED(native_swapchain->QueryInterface(IID_PPV_ARGS(&swapchain4)))
      || swapchain4 == nullptr) {
    return false;
  }
  UINT support = 0u;
  const HRESULT result = swapchain4->CheckColorSpaceSupport(
      *native_color_space,
      &support);
  swapchain4->Release();
  return SUCCEEDED(result)
         && (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) != 0u;
}

std::optional<bool>* GetColorSpaceSupportCache(
    reshade::api::color_space color_space) {
  if (color_space == reshade::api::color_space::srgb_nonlinear) {
    return &sdr_color_space_supported;
  }
  if (color_space == reshade::api::color_space::hdr10_st2084) {
    return &hdr10_color_space_supported;
  }
  return nullptr;
}

bool IsNativeColorSpaceSupportedCached(
    reshade::api::swapchain* swapchain,
    reshade::api::color_space color_space) {
  auto* cached = GetColorSpaceSupportCache(color_space);
  if (cached == nullptr) return false;
  if (!cached->has_value()) {
    *cached = IsNativeColorSpaceSupported(swapchain, color_space);
  }
  return **cached;
}

void ApplyOutputState(reshade::api::swapchain* swapchain) {
  const bool output_transition_requested = ConsumePendingFlag(
      &output_state_dirty);
  const auto output_generation = current_output_generation.load(
      std::memory_order_acquire);
  const bool valid_output_latch =
      final_output_path_latched.load(std::memory_order_acquire)
      && latched_output_generation.load(std::memory_order_acquire)
             == output_generation
      && generation_swapchain_identity.load(std::memory_order_acquire)
             == reinterpret_cast<std::uintptr_t>(swapchain)
      && tracked_swapchain == swapchain
      && tracked_swapchain_native == swapchain->get_native();
  const float desired_output_preset =
      requested_output_mode >= 0.5f && display_hdr_supported
              && display_hdr_enabled
              && (IsGradedOutputCarrierReady()
                  || valid_output_latch)
          ? DYINGLIGHT2_OUTPUT_HDR10
          : DYINGLIGHT2_OUTPUT_SDR;

  // The Present callback runs after the final game draw has already encoded
  // this frame. Match DXGI signaling to the encoding that was actually drawn,
  // then arm the requested preset for the next frame. This avoids a one-frame
  // SDR/PQ mismatch whenever the carrier chain or output mode changes.
  const bool encoded_game_frame = final_blit_replaced_this_frame.exchange(
      false,
      std::memory_order_acq_rel);
  const float rendered_output_preset =
      renodx::games::dyinglight2::ResolveRenderedOutputPreset(
          encoded_game_frame,
          valid_output_latch,
          final_blit_output_preset_this_frame.load(std::memory_order_acquire));
  const auto rendered_color_space =
      rendered_output_preset >= 0.5f
          ? reshade::api::color_space::hdr10_st2084
          : reshade::api::color_space::srgb_nonlinear;

  if (!current_color_space.has_value()) {
    current_color_space = GetNativeColorSpace(swapchain);
  }
  bool rendered_color_space_ready =
      current_color_space.has_value()
      && *current_color_space == rendered_color_space;
  bool rendered_color_space_supported = rendered_color_space_ready;
  if (rendered_color_space_ready) {
    if (auto* cached = GetColorSpaceSupportCache(rendered_color_space);
        cached != nullptr) {
      *cached = true;
    }
  } else {
    rendered_color_space_supported = IsNativeColorSpaceSupportedCached(
        swapchain,
        rendered_color_space);
    const bool color_space_change_succeeded =
        rendered_color_space_supported
        && renodx::utils::swapchain::ChangeColorSpace(
            swapchain,
            rendered_color_space);
    if (color_space_change_succeeded) {
      current_color_space = GetNativeColorSpace(swapchain);
      rendered_color_space_ready =
          current_color_space.has_value()
          && *current_color_space == rendered_color_space;
    }
    if (!rendered_color_space_ready) {
      display_warning_visible = true;
    }
  }

  const auto desired_color_space =
      desired_output_preset >= 0.5f
          ? reshade::api::color_space::hdr10_st2084
          : reshade::api::color_space::srgb_nonlinear;
  const bool desired_color_space_supported =
      desired_color_space == rendered_color_space
          ? rendered_color_space_supported
      : current_color_space.has_value()
              && *current_color_space == desired_color_space
          ? true
          : IsNativeColorSpaceSupportedCached(
                swapchain,
                desired_color_space);
  const bool signaled_output_preset_known = current_color_space.has_value();
  const float signaled_output_preset =
      signaled_output_preset_known
              && *current_color_space
                     == reshade::api::color_space::hdr10_st2084
          ? DYINGLIGHT2_OUTPUT_HDR10
      : signaled_output_preset_known ? DYINGLIGHT2_OUTPUT_SDR
                                     : rendered_output_preset;
  const auto decision = renodx::games::dyinglight2::ResolveOutputState(
      desired_output_preset,
      rendered_output_preset,
      signaled_output_preset,
      signaled_output_preset_known,
      rendered_color_space_ready,
      desired_color_space_supported);
  shader_injection.swap_chain_output_preset = decision.next_shader_preset;
  output_state_dirty.store(
      decision.unsettled
          || (output_transition_requested
              && rendered_output_preset != desired_output_preset),
      std::memory_order_release);
}

void OnPresent(
    reshade::api::command_queue* queue,
    reshade::api::swapchain* swapchain,
    const reshade::api::rect*,
    const reshade::api::rect*,
    std::uint32_t,
    const reshade::api::rect*) {
  if (queue == nullptr || swapchain == nullptr) return;
  auto* device = queue->get_device();
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::d3d12
      || !renodx::mods::swapchain::IsUpgraded(swapchain)) {
    return;
  }
  const bool incompatible_transfer = ConsumePendingFlag(
      &incompatible_transfer_revoke_pending);
  const bool barrier_failure = ConsumePendingFlag(
      &carrier_barrier_revoke_pending);
  if (incompatible_transfer || barrier_failure
      || HasPendingCarrierRollbacks()) {
    queue->wait_idle();
    if (incompatible_transfer) {
      RevokeCarrierGeneration(
          "an incompatible carrier copy or resolve was rejected");
    } else if (barrier_failure) {
      RevokeCarrierGeneration(
          "the committed carrier barrier state lost continuity");
    }
    ProcessPendingCarrierRollbackBatch();
  }
  const auto current_back_buffer = swapchain->get_current_back_buffer();
  if (current_back_buffer.handle == 0u) return;
  if (tracked_swapchain == nullptr) {
    if (swapchain->get_hwnd() == nullptr) return;
    const auto swapchain_desc = device->get_resource_desc(current_back_buffer);
    if (swapchain_desc.texture.width <= 1u
        || swapchain_desc.texture.height <= 1u) {
      return;
    }
    DiscardCurrentFrameOutputEvidence();
    std::vector<std::uint64_t> back_buffer_handles;
    if (!GetSwapchainBackBufferHandles(
            swapchain,
            swapchain_desc.texture.width,
            swapchain_desc.texture.height,
            &back_buffer_handles)) {
      return;
    }
    tracked_swapchain = swapchain;
    tracked_swapchain_native = swapchain->get_native();
    tracked_swapchain_hwnd = reinterpret_cast<std::uintptr_t>(
        swapchain->get_hwnd());
    primary_width = swapchain_desc.texture.width;
    primary_height = swapchain_desc.texture.height;
    primary_back_buffer_handles = std::move(back_buffer_handles);
    PruneCarrierResourceActivitiesForPrimary();
    ResetCarrierState();
    ResetOutputColorSpaceCache();
    RefreshDisplayState(swapchain);
  } else if (tracked_swapchain != swapchain
             || tracked_swapchain_native != swapchain->get_native()
             || tracked_swapchain_hwnd
                    != reinterpret_cast<std::uintptr_t>(swapchain->get_hwnd())) {
    return;
  } else if (!IsPrimaryBackBufferHandle(current_back_buffer.handle)) {
    const auto swapchain_desc = device->get_resource_desc(current_back_buffer);
    if (swapchain_desc.texture.width <= 1u
        || swapchain_desc.texture.height <= 1u) {
      return;
    }
    std::vector<std::uint64_t> back_buffer_handles;
    const bool back_buffer_set_valid = GetSwapchainBackBufferHandles(
        swapchain,
        swapchain_desc.texture.width,
        swapchain_desc.texture.height,
        &back_buffer_handles);
    if (!back_buffer_set_valid) return;
    if (primary_width != swapchain_desc.texture.width
        || primary_height != swapchain_desc.texture.height) {
      primary_width = swapchain_desc.texture.width;
      primary_height = swapchain_desc.texture.height;
      primary_back_buffer_handles = std::move(back_buffer_handles);
      PruneCarrierResourceActivitiesForPrimary();
      queue->wait_idle();
      ResetCarrierState();
      ProcessPendingCarrierRollbackBatch();
      ResetOutputColorSpaceCache();
      RefreshDisplayState(swapchain);
    } else if (!renodx::games::dyinglight2::IsSameBackBufferSet(
                   primary_back_buffer_handles,
                   back_buffer_handles)) {
      // Flip-model backbuffers are routinely recreated by graphics/FG mode
      // changes while the scene carriers survive unchanged. Update only the
      // final-output identity; scene-resource destruction owns carrier revoke.
      primary_back_buffer_handles = std::move(back_buffer_handles);
      DiscardCurrentFrameOutputEvidence();
    }
  }
  ProcessPendingCarrierCandidates(device);
  const int mapper = GetSelectedMapper();
  const auto mapper_switch = renodx::games::dyinglight2::ResolveMapperSwitch(
      mapper,
      applied_mapper,
      std::clamp(
          static_cast<int>(std::lround(shader_injection.tone_map_type)),
          0,
          6),
      runtime_replacement_device != device);
  if (mapper_switch.install_variant) {
    // AddRuntimeReplacement destroys the currently cached replacement PSO.
    // The previous mapper may still be referenced by an in-flight D3D12
    // command list, so retire it at this explicit user-driven transition.
    // This wait is never taken on steady-state Present calls.
    queue->wait_idle();
    renodx::utils::shader::AddRuntimeReplacement(
        device,
        supported_build::kToneMapShaderCrc,
        GetToneMapVariant(mapper_switch.target_mapper));
    runtime_replacement_device = device;
    applied_mapper = mapper_switch.target_mapper;
  }
  if (mapper_switch.publish_injection) {
    shader_injection.tone_map_type = static_cast<float>(
        mapper_switch.target_mapper);
  }
  CommitPendingSceneHdrGeneration();
  UpdateActiveMapperStatus();
  ApplyOutputState(swapchain);
}

void ResetCarrierState() {
  carrier_barrier_revoke_pending.store(false, std::memory_order_release);
  {
    std::scoped_lock lock(pending_carrier_candidates_mutex);
    pending_carrier_candidates.clear();
    rejected_carrier_candidate_handles.clear();
    PublishPendingCarrierCandidateStateLocked();
  }
  pre_tone_carrier_failure_logged.store(false, std::memory_order_release);
  graded_carrier_failure_logged.store(false, std::memory_order_release);
  RevokeCarrierGeneration(
      "primary carrier ownership reset", 0u, nullptr, true);
}

void OnInitSwapchain(reshade::api::swapchain* swapchain, bool resize) {
  if (swapchain == nullptr
      || swapchain->get_device()->get_api()
             != reshade::api::device_api::d3d12
      || !renodx::mods::swapchain::IsUpgraded(swapchain)) {
    return;
  }
  const auto desc = swapchain->get_device()->get_resource_desc(
      swapchain->get_current_back_buffer());
  if (desc.texture.width <= 1u || desc.texture.height <= 1u
      || swapchain->get_hwnd() == nullptr) {
    return;
  }
  if (tracked_swapchain != nullptr && tracked_swapchain != swapchain) {
    return;
  }
  const bool adopting_primary = tracked_swapchain == nullptr;
  if (adopting_primary) DiscardCurrentFrameOutputEvidence();
  const bool primary_identity_changed =
      !adopting_primary
      && (tracked_swapchain_native != swapchain->get_native()
          || tracked_swapchain_hwnd
                 != reinterpret_cast<std::uintptr_t>(swapchain->get_hwnd()));
  if (primary_identity_changed) return;
  std::vector<std::uint64_t> back_buffer_handles;
  if (!GetSwapchainBackBufferHandles(
          swapchain,
          desc.texture.width,
          desc.texture.height,
          &back_buffer_handles)) {
    return;
  }
  const bool primary_contract_changed =
      adopting_primary || desc.texture.width != primary_width
      || desc.texture.height != primary_height;
  tracked_swapchain = swapchain;
  tracked_swapchain_native = swapchain->get_native();
  tracked_swapchain_hwnd = reinterpret_cast<std::uintptr_t>(
      swapchain->get_hwnd());
  primary_width = desc.texture.width;
  primary_height = desc.texture.height;
  primary_back_buffer_handles = std::move(back_buffer_handles);
  PruneCarrierResourceActivitiesForPrimary();
  if (primary_contract_changed) {
    ResetCarrierState();
  } else if (resize && IsCarrierChainReady()) {
    reshade::log::message(
        reshade::log::level::info,
        "Dying Light 2 retained the topology-verified HDR carriers across a same-size ResizeBuffers.");
  }
  ResetOutputColorSpaceCache();
  RefreshDisplayState(swapchain);
}

void OnDestroySwapchain(reshade::api::swapchain* swapchain, bool resize) {
  if (tracked_swapchain != swapchain) return;
  DiscardCurrentFrameOutputEvidence();
  if (resize) {
    // ResizeBuffers notifications are also emitted for same-size mode changes
    // that retain the exact backbuffers and scene carriers. Defer ownership
    // invalidation to OnInitSwapchain, which compares the complete backbuffer
    // set; real carrier destruction still closes the gates synchronously.
    ResetOutputColorSpaceCache();
    return;
  }
  ResetCarrierState();
  tracked_swapchain = nullptr;
  tracked_swapchain_native = 0u;
  tracked_swapchain_hwnd = 0u;
  primary_width = 0u;
  primary_height = 0u;
  primary_back_buffer_handles.clear();
  generation_swapchain_identity.store(0u, std::memory_order_release);
  generation_device_identity.store(0u, std::memory_order_release);
  generation_width.store(0u, std::memory_order_release);
  generation_height.store(0u, std::memory_order_release);
  ResetOutputColorSpaceCache();
  display_state_known = false;
}

void OnDestroyCarrierResourceViewInfo(
    renodx::utils::resource::ResourceViewInfo* info) {
  if (info == nullptr
      || !HasTrackedCarrierResource(info->original_resource)) {
    return;
  }
  {
    std::scoped_lock activity_lock(carrier_resource_activities_mutex);
    if (auto* activity = FindCarrierResourceActivityLocked(
            info->device, info->original_resource);
        activity != nullptr && activity->prepared) {
      activity->tainted_before_prepare = true;
    }
  }
  if (!ClaimCurrentCommittedCarrierDestroy(
          info->device,
          info->original_resource,
          info)) {
    return;
  }
  // Close shader/output gates synchronously on the first exact view teardown.
  // The after-destroy callback performs the single transaction retirement once
  // the resource tracker has released its view-map callback.
  CloseCarrierGenerationGates();
  carrier_view_destroy_revoke_pending.store(true, std::memory_order_release);
}

void OnAfterCarrierDestroy() {
  if (ConsumePendingFlag(&carrier_view_destroy_revoke_pending)) {
    RevokeCarrierGeneration(
        "a carrier resource view was destroyed", 0u, nullptr, true);
  }
}

void OnDestroyResourceAudit(
    reshade::api::device* device,
    reshade::api::resource resource) {
  if (!HasTrackedCarrierResource(resource)) return;
  const bool discarded_prepared =
      DiscardPreparedCarrierTransaction(device, resource);
  EraseCarrierResourceActivity(device, resource);
  {
    std::scoped_lock lock(pending_carrier_candidates_mutex);
    std::erase_if(
        pending_carrier_candidates,
        [&](const PendingCarrierCandidate& candidate) {
          return candidate.device == device
                 && candidate.resource.handle == resource.handle;
        });
    std::erase(
        rejected_carrier_candidate_handles,
        resource.handle);
    PublishPendingCarrierCandidateStateLocked();
  }
  if (!discarded_prepared
      && ClaimCurrentCommittedCarrierDestroy(device, resource)) {
    RevokeCarrierGeneration(
        "a carrier resource was destroyed",
        0u,
        nullptr,
        true,
        resource.handle,
        device);
  }
}

void OnDestroyCarrierDevice(reshade::api::device* device) {
  if (device == nullptr) return;
  carrier_barrier_revoke_pending.store(false, std::memory_order_release);
  EraseCarrierDeviceActivities(device);
  {
    std::scoped_lock lock(pending_carrier_candidates_mutex);
    std::erase_if(
        pending_carrier_candidates,
        [&](const PendingCarrierCandidate& candidate) {
          return candidate.device == device;
        });
    rejected_carrier_candidate_handles.clear();
    PublishPendingCarrierCandidateStateLocked();
  }
  CloseCarrierGenerationGates();
  std::scoped_lock lock(carrier_descriptor_transactions_mutex);
  const auto abandon_matching = [&](auto* transactions) {
    for (auto it = transactions->begin(); it != transactions->end();) {
      if (*it != nullptr && (*it)->device == device) {
        abandoned_carrier_descriptor_transactions.push_back(std::move(*it));
        it = transactions->erase(it);
      } else {
        ++it;
      }
    }
  };
  abandon_matching(&carrier_descriptor_transactions);
  abandon_matching(&pending_carrier_descriptor_transactions);
  std::erase_if(
      pending_carrier_resource_cleanups,
      [&](const PendingCarrierResourceCleanup& cleanup) {
        return cleanup.device == device;
      });
  PublishPendingCarrierRollbackStateLocked();
}

void ConfigureRendererModules() {
  // Keep original PSOs and build the selected mapper variant on first use.
  // This also populates shader_pipeline_handles, allowing
  // AddRuntimeReplacement to invalidate and rebuild the existing D3D12 PSO
  // when ToneMapType changes at runtime.
  renodx::utils::shader::use_replace_async = true;
  renodx::mods::shader::on_create_pipeline_layout = [](
                                                        reshade::api::device* device,
                                                        std::span<reshade::api::pipeline_layout_param>) {
    return device != nullptr
           && device->get_api() == reshade::api::device_api::d3d12;
  };
  renodx::mods::shader::on_init_pipeline_layout = [](
                                                      reshade::api::device* device,
                                                      reshade::api::pipeline_layout,
                                                      std::span<const reshade::api::pipeline_layout_param>) {
    return device != nullptr
           && device->get_api() == reshade::api::device_api::d3d12;
  };
  renodx::mods::shader::force_pipeline_cloning = true;
  renodx::mods::shader::allow_multiple_push_constants = true;
  renodx::mods::shader::minimum_constant_buffer_stages =
      reshade::api::shader_stage::pixel;
  renodx::mods::shader::expected_constant_buffer_index = 13;
  renodx::mods::shader::expected_constant_buffer_space = 50;
  const int initial_mapper = GetSelectedMapper();
  custom_shaders.at(supported_build::kToneMapShaderCrc)
      .code_by_device[reshade::api::device_api::d3d12] =
      GetToneMapVariant(initial_mapper);
  shader_injection.tone_map_type = static_cast<float>(initial_mapper);

  renodx::mods::swapchain::ignored_device_apis = {
      reshade::api::device_api::d3d9,
      reshade::api::device_api::d3d10,
      reshade::api::device_api::d3d11,
      reshade::api::device_api::opengl,
      reshade::api::device_api::vulkan,
  };
  renodx::mods::swapchain::expected_constant_buffer_index = 13;
  renodx::mods::swapchain::expected_constant_buffer_space = 50;
  renodx::mods::swapchain::prevent_full_screen = false;
  renodx::mods::swapchain::force_borderless = false;
  renodx::mods::swapchain::force_screen_tearing = false;
  renodx::mods::swapchain::set_color_space = false;
  renodx::mods::swapchain::use_resource_cloning = true;
  renodx::mods::swapchain::use_resource_cloning_dx12_only = true;
  renodx::mods::swapchain::SetUseHDR10(true);
  // Carrier resources are classified after their complete view topology is
  // known, so no creation-order upgrade rule is installed here.
  renodx::mods::swapchain::resource_upgrade_infos.clear();
}

bool AttachAddon(HMODULE module) {
  if (addon_initialized) return true;
  DisableThreadLibraryCalls(module);
  if (!reshade::register_addon(module)) return false;
  addon_initialized = true;

  reshade::log::message(
      reshade::log::level::warning,
      build_status.c_str());

  MigrateSettings();
  renodx::utils::settings::on_preset_changed_callbacks.emplace_back(
      &OnPresetChanged);
  renodx::utils::settings::Use(
      DLL_PROCESS_ATTACH,
      &settings,
      &OnPresetOff);
  UpdateColorVolumeSelection();
  if (requested_wide_pipeline_mode
      != DYINGLIGHT2_WIDE_PIPELINE_COMPATIBILITY) {
    renodx::utils::settings::UpdateSetting(
        "WideGamutPipeline",
        DYINGLIGHT2_WIDE_PIPELINE_COMPATIBILITY);
    renodx::utils::settings::SaveGlobalSettings();
  }
  boot_wide_pipeline_mode = requested_wide_pipeline_mode;
  shader_injection.wide_pipeline_mode = boot_wide_pipeline_mode;
  shader_injection.wide_scene_valid = 0.f;
  restart_required.store(false, std::memory_order_release);
  ResolvePeakBrightness();

  if (!PinAddonModule()) return true;
  StartFrameGenerationHookWorker();
  ConfigureRendererModules();
  renderer_modules_attached = true;

  // Keeps dynamic mapper selection and display state synchronized after the
  // final draw has been moved out of the Present-time backbuffer proxy.
  reshade::register_event<reshade::addon_event::present>(OnPresent);
  reshade::register_event<reshade::addon_event::destroy_resource>(
      OnDestroyResourceAudit);
  reshade::register_event<reshade::addon_event::destroy_device>(
      OnDestroyCarrierDevice);
  renodx::mods::swapchain::Use(DLL_PROCESS_ATTACH, &shader_injection);
  // These are registered after RenoDX resource tracking. Carrier activity is
  // seeded at resource initialization, while barriers are mirrored only after
  // the exact descriptor topology has been prepared.
  reshade::register_event<reshade::addon_event::init_resource>(
      OnInitCarrierResourceActivity);
  reshade::register_event<reshade::addon_event::barrier>(OnCarrierBarrier);
  incompatible_transfer_callback_registered =
      renodx::utils::resource::upgrade::RegisterOnIncompatibleTransferCallback(
          OnIncompatibleCarrierTransfer);
  if (!incompatible_transfer_callback_registered) {
    reshade::log::message(
        reshade::log::level::error,
        "Dying Light 2 could not install the mixed-format transfer fail-open callback; HDR renderer modules remain disabled.");
    renodx::mods::swapchain::Use(DLL_PROCESS_DETACH, &shader_injection);
    reshade::unregister_event<reshade::addon_event::barrier>(OnCarrierBarrier);
    reshade::unregister_event<reshade::addon_event::init_resource>(
        OnInitCarrierResourceActivity);
    reshade::unregister_event<reshade::addon_event::destroy_resource>(
        OnDestroyResourceAudit);
    reshade::unregister_event<reshade::addon_event::destroy_device>(
        OnDestroyCarrierDevice);
    reshade::unregister_event<reshade::addon_event::present>(OnPresent);
    renderer_modules_attached = false;
    StopFrameGenerationHookWorker();
    return true;
  }
  renodx::utils::resource::RegisterOnDestroyResourceViewInfoCallback(
      OnDestroyCarrierResourceViewInfo);
  renodx::utils::resource::RegisterOnAfterDestroyCallback(
      OnAfterCarrierDestroy);
  // Register after RenoDX resource tracking. The complete original view set is
  // then safe to inspect without entering its map callbacks recursively.
  reshade::register_event<reshade::addon_event::init_resource_view>(
      OnInitCarrierResourceView);
  renodx::mods::shader::Use(
      DLL_PROCESS_ATTACH,
      custom_shaders,
      &shader_injection);
  reshade::register_event<reshade::addon_event::init_swapchain>(
      OnInitSwapchain);
  reshade::register_event<reshade::addon_event::destroy_swapchain>(
      OnDestroySwapchain);
  return true;
}

void DetachAddon(HMODULE module) {
  if (!addon_initialized) return;
  if (renderer_modules_attached) {
    StopFrameGenerationHookWorker();
    reshade::unregister_event<reshade::addon_event::destroy_swapchain>(
        OnDestroySwapchain);
    reshade::unregister_event<reshade::addon_event::init_swapchain>(
        OnInitSwapchain);
    reshade::unregister_event<reshade::addon_event::init_resource_view>(
        OnInitCarrierResourceView);
    reshade::unregister_event<reshade::addon_event::barrier>(OnCarrierBarrier);
    reshade::unregister_event<reshade::addon_event::init_resource>(
        OnInitCarrierResourceActivity);
    if (dlss_hooks_attached) {
      renodx::utils::streamline::v2::override_dlssg_set_options = nullptr;
      renodx::utils::streamline::v2::override_dlss_set_options = nullptr;
      renodx::utils::dlss_hook::Use(DLL_PROCESS_DETACH);
      renodx::utils::dlss_hook::hook_nvngx_dlss = true;
      dlss_hooks_attached.store(false, std::memory_order_release);
    }
    renodx::mods::shader::Use(
        DLL_PROCESS_DETACH,
        custom_shaders,
        &shader_injection);
    renodx::utils::resource::UnregisterOnDestroyResourceViewInfoCallback(
        OnDestroyCarrierResourceViewInfo);
    renodx::utils::resource::UnregisterOnAfterDestroyCallback(
        OnAfterCarrierDestroy);
    if (incompatible_transfer_callback_registered) {
      renodx::utils::resource::upgrade::UnregisterOnIncompatibleTransferCallback(
          OnIncompatibleCarrierTransfer);
      incompatible_transfer_callback_registered = false;
    }
    renodx::mods::swapchain::Use(
        DLL_PROCESS_DETACH,
        &shader_injection);
    reshade::unregister_event<reshade::addon_event::destroy_device>(
        OnDestroyCarrierDevice);
    reshade::unregister_event<reshade::addon_event::destroy_resource>(
        OnDestroyResourceAudit);
    reshade::unregister_event<reshade::addon_event::present>(OnPresent);
    renderer_modules_attached = false;
  }
  renodx::utils::settings::Use(
      DLL_PROCESS_DETACH,
      &settings,
      &OnPresetOff);
  reshade::unregister_addon(module);
  addon_initialized = false;
}

}  // namespace

extern "C" __declspec(dllexport) constexpr const char* NAME = "RenoDX";
extern "C" __declspec(dllexport) constexpr const char* DESCRIPTION =
    "RenoDX HDR for Dying Light 2 Stay Human (Steam, D3D12)";

extern "C" __declspec(dllexport) bool AddonInit(
    HMODULE addon_module,
    HMODULE) {
  return AttachAddon(addon_module);
}

extern "C" __declspec(dllexport) void AddonUninit(
    HMODULE addon_module,
    HMODULE) {
  if (!addon_pinned) DetachAddon(addon_module);
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    return AttachAddon(module) ? TRUE : FALSE;
  }
  if (reason == DLL_PROCESS_DETACH) {
    // Process termination owns the remaining handles and hooked modules. Avoid
    // event unregistration, waits, and Detours work while the loader lock is
    // tearing the process down. Explicit unload is handled only when unpinned.
    if (reserved == nullptr && !addon_pinned) DetachAddon(module);
  }
  return TRUE;
}

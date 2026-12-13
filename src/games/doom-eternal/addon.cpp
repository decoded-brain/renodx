/*
 * Copyright (C) 2026
 * SPDX-License-Identifier: MIT
 */

#define ImTextureID ImU64
#define DEBUG_LEVEL_0

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>

#include <deps/imgui/imgui.h>
#include <embed/shaders.h>
#include <include/reshade.hpp>

#include "../../mods/shader.hpp"
#include "../../templates/settings.hpp"
#include "../../utils/date.hpp"
#include "../../utils/settings.hpp"
#include "../../utils/swapchain.hpp"
#include "./pipeline_variants.hpp"
#include "./runtime_contract.hpp"
#include "./shared.h"
#include "./supported_build.hpp"

namespace {

namespace supported_build =
    renodx::games::doom_eternal::supported_build;
namespace runtime_contract =
    renodx::games::doom_eternal::runtime_contract;
namespace pipeline_variants =
    renodx::games::doom_eternal::pipeline_variants;

static_assert(
    supported_build::shader_abi_scaffold::kByteSize
    == sizeof(ShaderInjectData));
static_assert(
    supported_build::shader_abi_scaffold::kAlignment
    == alignof(ShaderInjectData));

constexpr float PEAK_SOURCE_AUTOMATIC = 0.f;
constexpr float PEAK_SOURCE_MANUAL = 1.f;
constexpr float FALLBACK_PEAK_NITS = 1000.f;
constexpr float DEFAULT_TONE_MAP_TYPE =
    DOOM_ETERNAL_TONEMAP_PSYCHOV_30;
constexpr int SETTINGS_SCHEMA_VERSION = 2;

ShaderInjectData shader_injection = {
    .peak_white_nits = FALLBACK_PEAK_NITS,
    .diffuse_white_nits = 203.f,
    .graphics_white_nits = 203.f,
    .tone_map_type = DEFAULT_TONE_MAP_TYPE,
    .tone_map_exposure = 1.f,
    .tone_map_highlights = 1.f,
    .tone_map_shadows = 1.f,
    .tone_map_contrast = 1.f,
    .tone_map_saturation = 1.f,
    .tone_map_highlight_saturation = 1.f,
    .psychov_cone_response = 1.f,
    .psychov_exposure_match = 1.f,
    .psychov_vanilla_slope = 1.f,
    .native_hdr_active = 0.f,
    .scene_path_active = 0.f,
    .scene_bt2020 = 0.f,
};

float requested_tone_map_type = DEFAULT_TONE_MAP_TYPE;
float peak_brightness_source = PEAK_SOURCE_AUTOMATIC;
float manual_peak_nits = FALLBACK_PEAK_NITS;
std::optional<float> detected_peak_nits = std::nullopt;
std::atomic_bool native_hdr_output_available = false;
std::atomic<reshade::api::swapchain*> tracked_swapchain = nullptr;
std::atomic_bool swapchain_runtime_ready = false;
std::atomic_bool peak_refresh_pending = false;

std::string peak_brightness_status =
    "Auto: waiting for the DOOM Eternal HDR window; using 1000 nits fallback.";
renodx::utils::settings::Setting* peak_brightness_status_setting = nullptr;

bool IsPsychoVMode() {
  return requested_tone_map_type >= DOOM_ETERNAL_TONEMAP_PSYCHOV_17
         && requested_tone_map_type <= DOOM_ETERNAL_TONEMAP_PSYCHOV_30;
}

bool UsesCustomColorGrading() {
  return requested_tone_map_type != DOOM_ETERNAL_TONEMAP_SDR_EXTENDED;
}

bool IsCustomToneMapSelected() {
  return requested_tone_map_type > DOOM_ETERNAL_TONEMAP_VANILLA
         && requested_tone_map_type <= DOOM_ETERNAL_TONEMAP_SDR_EXTENDED;
}

bool IsCustomToneMapApplied() {
  return shader_injection.tone_map_type > DOOM_ETERNAL_TONEMAP_VANILLA
         && shader_injection.tone_map_type <= DOOM_ETERNAL_TONEMAP_SDR_EXTENDED;
}

void ResetPerFramePathState() {
  shader_injection.scene_path_active = 0.f;
}

void ResetSwapchainPathState() {
  pipeline_variants::SetToneMapType(DOOM_ETERNAL_TONEMAP_VANILLA);
  shader_injection.native_hdr_active = 0.f;
  shader_injection.scene_path_active = 0.f;
  shader_injection.scene_bt2020 = 0.f;
}

void ApplyRequestedToneMapSelection() {
  pipeline_variants::SetToneMapType(
      native_hdr_output_available.load(std::memory_order_acquire)
              && shader_injection.native_hdr_active != 0.f
              && IsCustomToneMapSelected()
          ? requested_tone_map_type
          : DOOM_ETERNAL_TONEMAP_VANILLA);
  if (IsCustomToneMapSelected()) {
    if (!IsCustomToneMapApplied()) {
      // A cached Vanilla scene must not be interpreted as BT.2020. The custom
      // final stays disabled until a custom color-grade dispatch proves the
      // cached scene carrier's domain.
      shader_injection.scene_bt2020 = 0.f;
    }
    shader_injection.tone_map_type = requested_tone_map_type;
  } else if (shader_injection.scene_bt2020 == 0.f) {
    shader_injection.tone_map_type = DOOM_ETERNAL_TONEMAP_VANILLA;
  }
  ResetPerFramePathState();
}

void UpdatePeakBrightnessStatus() {
  if (peak_brightness_status_setting != nullptr) {
    peak_brightness_status_setting->label = peak_brightness_status;
  }
}

void ResolvePeakBrightness() {
  if (peak_brightness_source >= PEAK_SOURCE_MANUAL) {
    shader_injection.peak_white_nits = std::clamp(
        std::isfinite(manual_peak_nits) ? manual_peak_nits
                                        : FALLBACK_PEAK_NITS,
        48.f,
        4000.f);
    peak_brightness_status = std::format(
        "Manual: effective peak is {:.0f} nits.",
        shader_injection.peak_white_nits);
  } else if (detected_peak_nits.has_value()
             && std::isfinite(*detected_peak_nits)
             && *detected_peak_nits >= 48.f
             && *detected_peak_nits <= 4000.f) {
    shader_injection.peak_white_nits = *detected_peak_nits;
    peak_brightness_status = std::format(
        "Auto: monitor metadata reports {:.0f} nits.",
        shader_injection.peak_white_nits);
  } else {
    shader_injection.peak_white_nits = FALLBACK_PEAK_NITS;
    peak_brightness_status =
        "Auto: HDR monitor peak is unavailable; using 1000 nits fallback.";
  }
  UpdatePeakBrightnessStatus();
}

void RefreshDetectedPeak(reshade::api::swapchain* swapchain) {
  if (swapchain != nullptr) {
    detected_peak_nits = renodx::utils::swapchain::GetPeakNits(
        static_cast<HWND>(swapchain->get_hwnd()));
  } else {
    detected_peak_nits.reset();
  }
  ResolvePeakBrightness();
}

void OnPeakBrightnessSettingsChanged() {
  if (peak_brightness_source < PEAK_SOURCE_MANUAL) {
    auto* swapchain = tracked_swapchain.load(std::memory_order_acquire);
    if (swapchain != nullptr
        && swapchain_runtime_ready.load(std::memory_order_acquire)) {
      RefreshDetectedPeak(swapchain);
    } else {
      peak_refresh_pending.store(
          swapchain != nullptr,
          std::memory_order_release);
      detected_peak_nits.reset();
      ResolvePeakBrightness();
    }
  } else {
    peak_refresh_pending.store(false, std::memory_order_release);
    ResolvePeakBrightness();
  }
}

void OnToneMapTypeChanged(float, float current) {
  requested_tone_map_type = current;
  ApplyRequestedToneMapSelection();
}

void OnPresetChanged() {
  OnPeakBrightnessSettingsChanged();
  ApplyRequestedToneMapSelection();
}

void MigrateLegacyToneMapSettings() {
  int schema_version = 0;
  if (reshade::get_config_value(
          nullptr,
          "renodx",
          "DoomEternalSettingsSchemaVersion",
          schema_version)
      && schema_version >= SETTINGS_SCHEMA_VERSION) {
    return;
  }

  for (const char* section : {
           "renodx-preset1",
           "renodx-preset2",
           "renodx-preset3",
       }) {
    int tone_map_type = 0;
    if (reshade::get_config_value(
            nullptr,
            section,
            "ToneMapType",
            tone_map_type)
        && tone_map_type == 1) {
      // The legacy Eternal addon labelled value 1 as RenoDRT. In the stable
      // v1 public ABI, RenoDRT is value 6 and value 1 is PsychoV-17.
      reshade::set_config_value(
          nullptr,
          section,
          "ToneMapType",
          static_cast<int>(DOOM_ETERNAL_TONEMAP_RENO_DRT));
    }
  }

  reshade::set_config_value(
      nullptr,
      "renodx",
      "DoomEternalSettingsSchemaVersion",
      SETTINGS_SCHEMA_VERSION);
}

bool IsNativeHdrSwapchain(reshade::api::swapchain* swapchain) {
  if (swapchain == nullptr || swapchain->get_device() == nullptr
      || swapchain->get_device()->get_api()
             != reshade::api::device_api::vulkan
      || swapchain->get_back_buffer_count() == 0u
      || swapchain->get_color_space()
             != reshade::api::color_space::hdr10_st2084) {
    return false;
  }

  const auto back_buffer = swapchain->get_back_buffer(0u);
  if (back_buffer.handle == 0u) return false;
  const auto description =
      swapchain->get_device()->get_resource_desc(back_buffer);
  return description.type == reshade::api::resource_type::texture_2d
         && reshade::api::format_to_default_typed(
                description.texture.format)
                == reshade::api::format::r10g10b10a2_unorm;
}

void OnInitSwapchain(reshade::api::swapchain* swapchain, bool) {
  if (swapchain == nullptr
      || swapchain->get_device()->get_api()
             != reshade::api::device_api::vulkan) {
    return;
  }

  const bool is_native_hdr = IsNativeHdrSwapchain(swapchain);
  auto* current = tracked_swapchain.load(std::memory_order_acquire);
  if (!is_native_hdr && current != nullptr && current != swapchain) return;

  tracked_swapchain.store(swapchain, std::memory_order_release);
  native_hdr_output_available.store(
      is_native_hdr,
      std::memory_order_release);
  swapchain_runtime_ready.store(false, std::memory_order_release);
  peak_refresh_pending.store(
      peak_brightness_source < PEAK_SOURCE_MANUAL,
      std::memory_order_release);
  ResetSwapchainPathState();
  shader_injection.native_hdr_active = is_native_hdr ? 1.f : 0.f;
  ApplyRequestedToneMapSelection();
  detected_peak_nits.reset();
  ResolvePeakBrightness();
  reshade::log::message(
      reshade::log::level::info,
      "DOOM Eternal HDR: deferred monitor peak detection until the first completed swapchain present.");
}

void OnDestroySwapchain(reshade::api::swapchain* swapchain, bool) {
  auto* expected = swapchain;
  if (tracked_swapchain.compare_exchange_strong(
          expected,
          nullptr,
          std::memory_order_acq_rel)) {
    native_hdr_output_available.store(false, std::memory_order_release);
    swapchain_runtime_ready.store(false, std::memory_order_release);
    peak_refresh_pending.store(false, std::memory_order_release);
    detected_peak_nits.reset();
    ResetSwapchainPathState();
    ResolvePeakBrightness();
  }
}

void OnPresent(
    reshade::api::command_queue*,
    reshade::api::swapchain* swapchain,
    const reshade::api::rect*,
    const reshade::api::rect*,
    std::uint32_t,
    const reshade::api::rect*) {
  auto* current = tracked_swapchain.load(std::memory_order_acquire);
  if (current != nullptr && current == swapchain) {
    swapchain_runtime_ready.store(true, std::memory_order_release);
    if (peak_refresh_pending.exchange(false, std::memory_order_acq_rel)) {
      reshade::log::message(
          reshade::log::level::info,
          "DOOM Eternal HDR: deferred monitor peak detection begin.");
      RefreshDetectedPeak(swapchain);
      reshade::log::message(
          reshade::log::level::info,
          "DOOM Eternal HDR: deferred monitor peak detection complete.");
    }
  }
  if (current == nullptr || current == swapchain) ResetPerFramePathState();
}

bool HasNativeHdrOutput() {
  return native_hdr_output_available.load(std::memory_order_acquire)
         && shader_injection.native_hdr_active != 0.f;
}

bool OnReplaceIntro(reshade::api::command_list* command_list) {
  // Preserve the accepted startup behavior: this provisional pass may only
  // activate after the mandatory gameplay HDR chain is known complete, even
  // when its own shader and layout already match.
  return HasNativeHdrOutput() && IsCustomToneMapSelected()
         && pipeline_variants::HasReadyCustomPath(command_list)
         && pipeline_variants::HasCompatiblePass(
             command_list,
             supported_build::kIntroOutputShaderCrc)
         && shader_injection.scene_path_active == 0.f;
}

bool OnReplaceLutBuilder(reshade::api::command_list* command_list) {
  if (!HasNativeHdrOutput() || !IsCustomToneMapSelected()
      || !pipeline_variants::HasReadyCustomPath(command_list)) {
    return false;
  }
  shader_injection.tone_map_type = requested_tone_map_type;
  return true;
}

bool OnReplaceSceneColorGrade(reshade::api::command_list* command_list) {
  if (!HasNativeHdrOutput() || !IsCustomToneMapSelected()
      || !pipeline_variants::HasReadyCustomPath(command_list)) {
    // This is the handoff point from a cached custom BT.2020 scene back to the
    // game's native scene domain. Keep using the custom final until this
    // original color-grade dispatch actually occurs.
    shader_injection.scene_bt2020 = 0.f;
    shader_injection.tone_map_type = DOOM_ETERNAL_TONEMAP_VANILLA;
    return false;
  }

  shader_injection.tone_map_type = requested_tone_map_type;
  shader_injection.scene_path_active = 1.f;
  shader_injection.scene_bt2020 = 1.f;
  // Modes 1–6 use the native scene dispatch with their selected LUT.
  return requested_tone_map_type == DOOM_ETERNAL_TONEMAP_SDR_EXTENDED;
}

bool OnReplaceFinalSceneUiPq(reshade::api::command_list* command_list) {
  if (!HasNativeHdrOutput() || !IsCustomToneMapApplied()
      || shader_injection.scene_bt2020 == 0.f
      || !pipeline_variants::HasReadyCustomPath(command_list)) {
    return false;
  }
  shader_injection.scene_path_active = 1.f;
  return true;
}

static_assert(supported_build::kIntroOutputShaderCrc == 0xE67752B1u);
static_assert(supported_build::kNativeLutBuilderShaderCrc == 0x7EAD74D2u);
static_assert(supported_build::kSceneColorGradeShaderCrc == 0x0EBF1051u);
static_assert(supported_build::kFinalSceneUiPqShaderCrc == 0x36EAB036u);

renodx::mods::shader::CustomShaders custom_shaders = {
    {supported_build::kIntroOutputShaderCrc,
     {
         .crc32 = supported_build::kIntroOutputShaderCrc,
         .code = __0xE67752B1,
         .on_replace = &OnReplaceIntro,
     }},
    {supported_build::kNativeLutBuilderShaderCrc,
     {
         .crc32 = supported_build::kNativeLutBuilderShaderCrc,
         .on_replace = &OnReplaceLutBuilder,
     }},
    {supported_build::kSceneColorGradeShaderCrc,
     {
         .crc32 = supported_build::kSceneColorGradeShaderCrc,
         .code = __0x0EBF1051,
         .on_replace = &OnReplaceSceneColorGrade,
         .on_inject = [](reshade::api::command_list*) { return false; },
     }},
    {supported_build::kFinalSceneUiPqShaderCrc,
     {
         .crc32 = supported_build::kFinalSceneUiPqShaderCrc,
         .code = __0x36EAB036,
         .on_replace = &OnReplaceFinalSceneUiPq,
     }},
};

struct DescriptorBinding {
  std::uint32_t binding;
  reshade::api::descriptor_type type;
};

template <std::size_t N>
bool MatchesDescriptorTable(
    const reshade::api::pipeline_layout_param& parameter,
    const std::array<DescriptorBinding, N>& expected) {
  if (parameter.type
          != reshade::api::pipeline_layout_param_type::descriptor_table
      || parameter.descriptor_table.count != N
      || parameter.descriptor_table.ranges == nullptr) {
    return false;
  }

  for (std::size_t index = 0u; index < N; ++index) {
    const auto& actual = parameter.descriptor_table.ranges[index];
    if (actual.binding != expected[index].binding
        || actual.type != expected[index].type || actual.count != 1u
        || actual.array_size != 1u) {
      return false;
    }
  }
  return true;
}

bool MatchesNativePushConstants(
    const reshade::api::pipeline_layout_param& parameter,
    reshade::api::shader_stage required_visibility,
    bool exact_visibility,
    std::uint32_t expected_count) {
  if (parameter.type
          != reshade::api::pipeline_layout_param_type::push_constants
      || parameter.push_constants.binding != 0u
      || parameter.push_constants.count != expected_count) {
    return false;
  }

  if (exact_visibility) {
    return parameter.push_constants.visibility == required_visibility;
  }
  return (static_cast<std::uint32_t>(parameter.push_constants.visibility)
          & static_cast<std::uint32_t>(required_visibility))
         == static_cast<std::uint32_t>(required_visibility);
}

constexpr auto CBV = reshade::api::descriptor_type::constant_buffer;
constexpr auto SSB = reshade::api::descriptor_type::shader_storage_buffer;
constexpr auto TSRV =
    reshade::api::descriptor_type::texture_shader_resource_view;
constexpr auto TUAV =
    reshade::api::descriptor_type::texture_unordered_access_view;
constexpr auto SAMPLER = reshade::api::descriptor_type::sampler;

constexpr std::array LUT_SET_0 = {
    DescriptorBinding{0u, CBV},
    DescriptorBinding{1u, CBV},
};
constexpr std::array LUT_SET_1 = {
    DescriptorBinding{1u, TUAV},
};

constexpr std::array COLOR_GRADE_SET_0 = {
    DescriptorBinding{0u, CBV},
    DescriptorBinding{1u, CBV},
    DescriptorBinding{2u, SAMPLER},
    DescriptorBinding{3u, TSRV},
    DescriptorBinding{4u, SAMPLER},
    DescriptorBinding{5u, TSRV},
    DescriptorBinding{6u, TSRV},
    DescriptorBinding{7u, TSRV},
    DescriptorBinding{8u, TSRV},
    DescriptorBinding{9u, TSRV},
    DescriptorBinding{10u, SAMPLER},
    DescriptorBinding{11u, TSRV},
    DescriptorBinding{12u, SAMPLER},
    DescriptorBinding{13u, TSRV},
    DescriptorBinding{14u, TSRV},
    DescriptorBinding{15u, SAMPLER},
    DescriptorBinding{16u, TSRV},
    DescriptorBinding{17u, TSRV},
    DescriptorBinding{18u, SAMPLER},
    DescriptorBinding{19u, TSRV},
    DescriptorBinding{20u, TSRV},
    DescriptorBinding{21u, SAMPLER},
    DescriptorBinding{22u, TSRV},
};
constexpr std::array COLOR_GRADE_SET_1 = {
    DescriptorBinding{0u, CBV},
    DescriptorBinding{1u, TSRV},
    DescriptorBinding{2u, TSRV},
    DescriptorBinding{3u, TSRV},
    DescriptorBinding{4u, TSRV},
    DescriptorBinding{5u, TSRV},
    DescriptorBinding{6u, TSRV},
    DescriptorBinding{7u, TSRV},
    DescriptorBinding{8u, TSRV},
    DescriptorBinding{9u, SSB},
    DescriptorBinding{10u, TSRV},
    DescriptorBinding{11u, TUAV},
    DescriptorBinding{12u, TSRV},
    DescriptorBinding{13u, CBV},
    DescriptorBinding{14u, TSRV},
    DescriptorBinding{15u, CBV},
    DescriptorBinding{16u, CBV},
    DescriptorBinding{17u, TSRV},
    DescriptorBinding{18u, TUAV},
};

constexpr std::array FINAL_SET_0 = {
    DescriptorBinding{0u, CBV},
    DescriptorBinding{1u, CBV},
    DescriptorBinding{2u, SAMPLER},
    DescriptorBinding{3u, SAMPLER},
    DescriptorBinding{4u, SAMPLER},
};
constexpr std::array FINAL_SET_1 = {
    DescriptorBinding{0u, CBV},
    DescriptorBinding{1u, TSRV},
    DescriptorBinding{2u, TSRV},
    DescriptorBinding{3u, TSRV},
    DescriptorBinding{4u, TSRV},
    DescriptorBinding{5u, TUAV},
};

constexpr std::array INTRO_SET_0 = {
    DescriptorBinding{0u, CBV},
    DescriptorBinding{1u, CBV},
    DescriptorBinding{2u, SSB},
    DescriptorBinding{3u, SAMPLER},
};
constexpr std::array INTRO_SET_1 = {
    DescriptorBinding{0u, CBV},
};
constexpr std::array INTRO_SET_2 = {
    DescriptorBinding{0u, CBV},
    DescriptorBinding{1u, TSRV},
    DescriptorBinding{2u, TSRV},
    DescriptorBinding{3u, TSRV},
    DescriptorBinding{4u, TSRV},
};

bool MatchesCapturedTargetLayout(
    reshade::api::device* device,
    std::span<const reshade::api::pipeline_layout_param> parameters,
    std::uint32_t push_constant_count) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::vulkan) {
    return false;
  }

  if (parameters.size() == 3u
      && MatchesNativePushConstants(
          parameters[2],
          reshade::api::shader_stage::all_compute,
          false,
          push_constant_count)) {
    return (MatchesDescriptorTable(parameters[0], LUT_SET_0)
            && MatchesDescriptorTable(parameters[1], LUT_SET_1))
           || (MatchesDescriptorTable(parameters[0], FINAL_SET_0)
               && MatchesDescriptorTable(parameters[1], FINAL_SET_1));
  }

  return parameters.size() == 4u
         && MatchesDescriptorTable(parameters[0], INTRO_SET_0)
         && MatchesDescriptorTable(parameters[1], INTRO_SET_1)
         && MatchesDescriptorTable(parameters[2], INTRO_SET_2)
         && MatchesNativePushConstants(
             parameters[3],
             reshade::api::shader_stage::all,
             true,
             push_constant_count);
}

bool IsCapturedTargetLayout(
    reshade::api::device* device,
    std::span<reshade::api::pipeline_layout_param> parameters) {
  const std::span<const reshade::api::pipeline_layout_param> view = parameters;
  if (device != nullptr
      && device->get_api() == reshade::api::device_api::vulkan
      && view.size() == 3u
      && MatchesNativePushConstants(
          view[2],
          reshade::api::shader_stage::all_compute,
          false,
          4u)
      && MatchesDescriptorTable(view[0], COLOR_GRADE_SET_0)
      && MatchesDescriptorTable(view[1], COLOR_GRADE_SET_1)) {
    // Color grade is push-free. Record its exact native layout as a mandatory
    // compatibility contract, but do not add it to the injection whitelist.
    pipeline_variants::RecordLayoutContract(
        device,
        supported_build::kSceneColorGradeShaderCrc);
    return false;
  }

  if (!MatchesCapturedTargetLayout(device, view, 4u)) return false;
  if (view.size() == 3u
      && MatchesDescriptorTable(view[0], LUT_SET_0)
      && MatchesDescriptorTable(view[1], LUT_SET_1)) {
    pipeline_variants::RecordLayoutContract(
        device,
        supported_build::kNativeLutBuilderShaderCrc);
  } else if (view.size() == 3u
             && MatchesDescriptorTable(view[0], FINAL_SET_0)
             && MatchesDescriptorTable(view[1], FINAL_SET_1)) {
    pipeline_variants::RecordLayoutContract(
        device,
        supported_build::kFinalSceneUiPqShaderCrc);
  } else {
    pipeline_variants::RecordLayoutContract(
        device,
        supported_build::kIntroOutputShaderCrc);
  }
  return true;
}

bool IsInjectedTargetLayout(
    reshade::api::device* device,
    reshade::api::pipeline_layout,
    std::span<const reshade::api::pipeline_layout_param> parameters) {
  if (!MatchesCapturedTargetLayout(device, parameters, 20u)) return false;
  if (parameters.size() == 3u
      && MatchesDescriptorTable(parameters[0], LUT_SET_0)
      && MatchesDescriptorTable(parameters[1], LUT_SET_1)) {
    pipeline_variants::RecordLayoutContract(
        device,
        supported_build::kNativeLutBuilderShaderCrc);
  } else if (parameters.size() == 3u
             && MatchesDescriptorTable(parameters[0], FINAL_SET_0)
             && MatchesDescriptorTable(parameters[1], FINAL_SET_1)) {
    pipeline_variants::RecordLayoutContract(
        device,
        supported_build::kFinalSceneUiPqShaderCrc);
  } else {
    pipeline_variants::RecordLayoutContract(
        device,
        supported_build::kIntroOutputShaderCrc);
  }
  return true;
}

void OnPresetOff() {
  renodx::utils::settings::UpdateSettings({
      {"ToneMapType", DOOM_ETERNAL_TONEMAP_VANILLA},
      {"ColorGradeExposure", 1.f},
      {"ColorGradeHighlights", 50.f},
      {"ColorGradeShadows", 50.f},
      {"ColorGradeContrast", 50.f},
      {"ColorGradeSaturation", 50.f},
      {"ColorGradeHighlightSaturation", 50.f},
      {"ColorGradeConeResponse", 50.f},
      {"ToneMapPsychoVExposureMatch", 1.f},
      {"ToneMapPsychoVVanillaHDRSlope", 100.f},
  });
  ApplyRequestedToneMapSelection();
}

renodx::utils::settings::Settings settings =
    renodx::templates::settings::JoinSettings({
        []() {
          auto defaults =
              renodx::templates::settings::CreateDefaultSettings({
                  {"ToneMapType",
                   {
                       .binding = &requested_tone_map_type,
                       .default_value = DEFAULT_TONE_MAP_TYPE,
                       .labels = {
                           "Vanilla",
                           "PsychoV-17",
                           "PsychoV-22",
                           "PsychoV-24",
                           "PsychoV-25",
                           "PsychoV-30",
                           "RenoDRT",
                           "SDR Extended",
                       },
                       .parse = [](float value) { return value; },
                       .on_change_value = &OnToneMapTypeChanged,
                   }},
                  {"ToneMapPeakNits", {
                                          .binding = &manual_peak_nits,
                                          .default_value = FALLBACK_PEAK_NITS,
                                          .can_reset = false,
                                          .label = "Manual Peak Brightness",
                                          .tooltip = "Saved manual peak. Auto detection does not overwrite it.",
                                          .is_enabled = []() { return peak_brightness_source >= PEAK_SOURCE_MANUAL; },
                                          .on_change_value = [](float, float) { ResolvePeakBrightness(); },
                                      }},
                  {"ToneMapGameNits", {.binding = &shader_injection.diffuse_white_nits}},
                  {"ToneMapUINits", {.binding = &shader_injection.graphics_white_nits}},
                  {"ColorGradeExposure", {.binding = &shader_injection.tone_map_exposure, .is_enabled = &UsesCustomColorGrading}},
                  {"ColorGradeHighlights", {.binding = &shader_injection.tone_map_highlights, .is_enabled = &UsesCustomColorGrading}},
                  {"ColorGradeShadows", {.binding = &shader_injection.tone_map_shadows, .is_enabled = &UsesCustomColorGrading}},
                  {"ColorGradeContrast", {.binding = &shader_injection.tone_map_contrast, .is_enabled = &UsesCustomColorGrading}},
                  {"ColorGradeSaturation", {.binding = &shader_injection.tone_map_saturation, .is_enabled = &UsesCustomColorGrading}},
                  {"ColorGradeHighlightSaturation", {.binding = &shader_injection.tone_map_highlight_saturation, .is_enabled = &UsesCustomColorGrading}},
              });
          defaults.insert(
              defaults.begin() + 2,
              renodx::templates::settings::CreateSetting({
                  .key = "PeakBrightnessSource",
                  .binding = &peak_brightness_source,
                  .value_type =
                      renodx::utils::settings::SettingValueType::INTEGER,
                  .default_value = PEAK_SOURCE_AUTOMATIC,
                  .can_reset = true,
                  .label = "Peak Brightness Source",
                  .section = "Tone Mapping",
                  .labels = {"Auto", "Manual"},
                  .on_change_value = [](float, float) {
                    OnPeakBrightnessSettingsChanged();
                  },
              }));
          defaults.insert(
              defaults.begin() + 4,
              peak_brightness_status_setting =
                  renodx::templates::settings::CreateSetting({
                      .key = "PeakBrightnessStatus",
                      .value_type =
                          renodx::utils::settings::SettingValueType::TEXT,
                      .can_reset = false,
                      .label = peak_brightness_status,
                      .section = "Tone Mapping",
                  }));
          return defaults;
        }(),
        renodx::templates::settings::CreateSettings({
            {{
                .key = "ColorGradeConeResponse",
                .binding = &shader_injection.psychov_cone_response,
                .default_value = 50.f,
                .label = "Cone Response",
                .section = "Color Grading",
                .tooltip = "Controls PsychoV cone-response shaping.",
                .min = 0.f,
                .max = 100.f,
                .parse = [](float value) { return value * 0.02f; },
                .is_visible = []() { return IsPsychoVMode(); },
            }},
            {{
                .key = "ToneMapPsychoVExposureMatch",
                .binding = &shader_injection.psychov_exposure_match,
                .value_type =
                    renodx::utils::settings::SettingValueType::BOOLEAN,
                .default_value = 1.f,
                .label = "Exposure Match",
                .section = "Color Grading",
                .tooltip = "Matches PsychoV's 18% anchor to DOOM Eternal's native HDR curve.",
                .is_visible = []() { return IsPsychoVMode(); },
            }},
            {{
                .key = "ToneMapPsychoVVanillaHDRSlope",
                .binding = &shader_injection.psychov_vanilla_slope,
                .default_value = 100.f,
                .label = "Vanilla HDR Slope",
                .section = "Color Grading",
                .tooltip = "Blends PsychoV cone response toward DOOM Eternal's local native-curve slope.",
                .min = 0.f,
                .max = 100.f,
                .parse = [](float value) { return value * 0.01f; },
                .is_visible = []() { return IsPsychoVMode(); },
            }},
            {{
                .value_type =
                    renodx::utils::settings::SettingValueType::TEXT,
                .label = "Native HDR must be enabled in DOOM Eternal. Auto HDR and RTX HDR must be disabled.",
                .section = "Display Output",
            }},
            {{
                .value_type =
                    renodx::utils::settings::SettingValueType::TEXT,
                .label = "Native HDR inactive: custom HDR pipelines are disabled; enable r_hdrDisplay and restart the game.",
                .section = "Display Output",
                .tint = 0xFF7F00,
                .is_visible = []() {
                  return !native_hdr_output_available.load(
                      std::memory_order_acquire);
                },
            }},
            {{
                .value_type = renodx::utils::settings::SettingValueType::TEXT,
                .label = "Custom HDR inactive: this build has not matched every mandatory LUT, color-grade, final-output and layout contract; original game pipelines remain active.",
                .section = "Display Output",
                .tint = 0xFF7F00,
                .is_visible = []() {
                  return native_hdr_output_available.load(
                             std::memory_order_acquire)
                         && !pipeline_variants::HasAnyReadyCustomPath();
                },
            }},
            {{
                .value_type = renodx::utils::settings::SettingValueType::TEXT,
                .label = "DOOMEternalx64vk.exe; tested build documented, other builds use per-shader compatibility gates.",
                .section = "About",
            }},
            {{
                .value_type = renodx::utils::settings::SettingValueType::TEXT,
                .label = std::string("Build: ") + renodx::utils::date::ISO_DATE_TIME,
                .section = "About",
            }},
        }),
    });

}  // namespace

extern "C" __declspec(dllexport) constexpr const char* NAME = "RenoDX";
extern "C" __declspec(dllexport) constexpr const char* DESCRIPTION =
    "RenoDX native HDR for DOOM Eternal (Vulkan, experimental)";

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
  switch (reason) {
    case DLL_PROCESS_ATTACH:
      if (!runtime_contract::IsTargetExecutable()) {
        reshade::log::message(
            reshade::log::level::error,
            "DOOM Eternal HDR disabled: this add-on only targets the Vulkan DOOMEternalx64vk.exe process name.");
        return FALSE;
      }
      if (!reshade::register_addon(module)) return FALSE;

      reshade::log::message(
          reshade::log::level::info,
          "DOOM Eternal HDR: executable size and SHA-256 are not hard-gated; mandatory shader CRC, original byte size, layout, and native-HDR contracts control activation.");

      MigrateLegacyToneMapSettings();
      renodx::utils::settings::on_preset_changed_callbacks.emplace_back(
          &OnPresetChanged);
      renodx::utils::settings::Use(reason, &settings, &OnPresetOff);
      ApplyRequestedToneMapSelection();
      ResolvePeakBrightness();

      // Every injection-consuming target layout has a captured four-DWORD
      // native range. Color grade uses the original layout because its mode
      // selection is CPU-side and its restored native shader math has no
      // injected-data dependency.
      renodx::mods::shader::allow_multiple_push_constants = false;
      renodx::mods::shader::minimum_constant_buffer_stages =
          reshade::api::shader_stage::all_compute;
      renodx::mods::shader::on_create_pipeline_layout =
          &IsCapturedTargetLayout;
      renodx::mods::shader::on_init_pipeline_layout =
          &IsInjectedTargetLayout;
      if (!pipeline_variants::UseEarly(reason)) {
        renodx::utils::settings::Use(
            DLL_PROCESS_DETACH,
            &settings,
            &OnPresetOff);
        renodx::mods::shader::on_create_pipeline_layout = nullptr;
        renodx::mods::shader::on_init_pipeline_layout = nullptr;
        reshade::unregister_addon(module);
        return FALSE;
      }
      renodx::mods::shader::Use(reason, custom_shaders, &shader_injection);
      pipeline_variants::UseLate(reason);

      reshade::register_event<reshade::addon_event::init_swapchain>(
          OnInitSwapchain);
      reshade::register_event<reshade::addon_event::destroy_swapchain>(
          OnDestroySwapchain);
      reshade::register_event<reshade::addon_event::present>(OnPresent);
      break;

    case DLL_PROCESS_DETACH:
      reshade::unregister_event<reshade::addon_event::present>(OnPresent);
      reshade::unregister_event<reshade::addon_event::destroy_swapchain>(
          OnDestroySwapchain);
      reshade::unregister_event<reshade::addon_event::init_swapchain>(
          OnInitSwapchain);
      pipeline_variants::UseLate(reason);
      renodx::mods::shader::Use(reason, custom_shaders, &shader_injection);
      pipeline_variants::UseEarly(reason);
      renodx::utils::settings::Use(reason, &settings, &OnPresetOff);
      renodx::mods::shader::on_create_pipeline_layout = nullptr;
      renodx::mods::shader::on_init_pipeline_layout = nullptr;
      reshade::unregister_addon(module);
      break;
  }

  return TRUE;
}

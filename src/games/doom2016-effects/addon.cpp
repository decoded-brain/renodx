/*
 * Copyright (C) 2026 Carlos Lopez
 * SPDX-License-Identifier: MIT
 */

#define ImTextureID ImU64
#define DEBUG_LEVEL_0

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include <Windows.h>
#include <winver.h>

#include <deps/imgui/imgui.h>
#include <include/reshade.hpp>

#include "../../utils/date.hpp"
#include "../../utils/settings.hpp"
#include "dlss/dlss_policy.hpp"
#include "dlss/ngx_runtime.hpp"
#include "executable_gate.hpp"
#include "supported_build.hpp"
#include "temporal/native_observer.hpp"

namespace {

namespace supported_build =
    renodx::games::doom2016::effects::supported_build;
namespace executable_gate =
    renodx::games::doom2016::effects::executable_gate;
namespace native_observer =
    renodx::games::doom2016::effects::temporal::native_observer;
namespace vulkan_observer =
    renodx::games::doom2016::effects::temporal::vulkan_observer;
namespace ngx_runtime =
    renodx::games::doom2016::effects::dlss::ngx_runtime;
namespace dlaa_runtime =
    renodx::games::doom2016::effects::dlss::dlaa_runtime;
namespace dlss = renodx::games::doom2016::effects::dlss;
bool supported_executable = false;
bool raw_hooks_attached = false;
bool restart_required = false;
bool full_executable_verified = false;
HMODULE addon_module = nullptr;
float dlss_mode = 0.f;
float dlaa_preset = 0.f;
float dlaa_sharpening = 0.f;
dlss::Preset active_dlaa_preset = dlss::Preset::kK;
dlss::RuntimeVersion dlss_runtime_version = {};
bool active_dlaa_preset_supported = true;
bool selected_dlaa_preset_supported = true;

dlss::Mode CanonicalizeDlssMode(float value) {
  auto mode = dlss::ParsePersistedMode(value);
  if (!supported_build::kNgxDlaaEnabled
      || !active_dlaa_preset_supported) {
    mode = dlss::Mode::kNative;
  }
  return mode;
}

dlss::Preset CanonicalizeDlaaPreset(float value) {
  return dlss::ParsePersistedPreset(value);
}

void ConfigureStartupDlaaPreset(float value) {
  active_dlaa_preset = CanonicalizeDlaaPreset(value);
  dlaa_preset = static_cast<float>(active_dlaa_preset);
  active_dlaa_preset_supported = dlss::SupportsPreset(
      active_dlaa_preset, dlss_runtime_version);
  selected_dlaa_preset_supported = active_dlaa_preset_supported;
  native_observer::SetPreset(dlaa_preset);
}

void RequestDlaaPreset(float value) {
  const auto requested = CanonicalizeDlaaPreset(value);
  dlaa_preset = static_cast<float>(requested);
  const bool supported = dlss::SupportsPreset(
      requested, dlss_runtime_version);
  selected_dlaa_preset_supported = supported;
  if (supported) {
    active_dlaa_preset = requested;
    active_dlaa_preset_supported = true;
    native_observer::SetPreset(dlaa_preset);
  }
  reshade::log::message(
      supported ? reshade::log::level::info
                : reshade::log::level::warning,
      (std::string("DOOM 2016 Effects: DLAA preset ")
       + dlss::PresetName(requested)
       + (supported
              ? " selected live; the next temporal recording will activate its cached NGX feature and reset history."
              : " requires nvngx_dlss.dll 310.5.0 or newer; the active feature remains unchanged."))
          .c_str());
}

void ConfigureStartupDlssMode(float value) {
  dlss_mode = static_cast<float>(CanonicalizeDlssMode(value));
  native_observer::SetMode(dlss_mode);
}

void RequestDlssMode(float value) {
  const auto requested = CanonicalizeDlssMode(value);
  dlss_mode = static_cast<float>(requested);
  native_observer::SetMode(dlss_mode);
  reshade::log::message(
      reshade::log::level::info,
      requested == renodx::games::doom2016::effects::dlss::Mode::kDlaa
          ? "DOOM 2016 Effects: live DLAA requested; stale recording authorizations revoked and the next DLAA frame will reset history."
          : "DOOM 2016 Effects: live Native TAA requested; stale DLAA recording authorizations revoked.");
}

void ApplyDlaaSharpening(float value) {
  dlaa_sharpening = std::clamp(value, 0.f, 100.f);
  native_observer::SetSharpening(dlaa_sharpening);
}

void OnPresetOff() {
  RequestDlssMode(0.f);
  RequestDlaaPreset(0.f);
  ApplyDlaaSharpening(0.f);
}

std::filesystem::path GetModulePath(HMODULE module) {
  std::vector<wchar_t> path(1024u);
  for (;;) {
    const DWORD length = GetModuleFileNameW(
        module, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0u) return {};
    if (length < path.size() - 1u) {
      return std::filesystem::path(std::wstring(path.data(), length));
    }
    path.resize(path.size() * 2u);
  }
}

dlss::RuntimeVersion ReadDlssRuntimeVersion(
    const std::filesystem::path& path) {
  DWORD ignored = 0u;
  const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
  if (size == 0u) return {};
  std::vector<std::uint8_t> data(size);
  if (!GetFileVersionInfoW(path.c_str(), 0u, size, data.data())) return {};
  VS_FIXEDFILEINFO* info = nullptr;
  UINT info_size = 0u;
  if (!VerQueryValueW(
          data.data(),
          L"\\",
          reinterpret_cast<void**>(&info),
          &info_size)
      || info == nullptr || info_size < sizeof(VS_FIXEDFILEINFO)
      || info->dwSignature != VS_FFI_SIGNATURE) {
    return {};
  }
  return {
      .major = HIWORD(info->dwFileVersionMS),
      .minor = LOWORD(info->dwFileVersionMS),
      .patch = HIWORD(info->dwFileVersionLS),
      .build = LOWORD(info->dwFileVersionLS),
      .valid = true,
  };
}

std::string FormatDlssRuntimeVersion(const dlss::RuntimeVersion& version) {
  if (!version.valid) return "DLSS Runtime: unavailable";
  return "DLSS Runtime: " + std::to_string(version.major) + "."
         + std::to_string(version.minor) + "."
         + std::to_string(version.patch) + "."
         + std::to_string(version.build);
}

std::vector<std::string> ReadConfigArray(
    const char* section,
    const char* key) {
  std::size_t size = 0u;
  if (!reshade::get_config_value(
          nullptr, section, key, nullptr, &size)
      || size == 0u) {
    return {};
  }
  std::string raw(size, '\0');
  if (!reshade::get_config_value(
          nullptr, section, key, raw.data(), &size)) {
    return {};
  }
  std::vector<std::string> values;
  for (std::size_t offset = 0u; offset < raw.size();) {
    const auto length = std::strlen(raw.c_str() + offset);
    if (length == 0u) break;
    values.emplace_back(raw.c_str() + offset, length);
    offset += length + 1u;
  }
  return values;
}

bool EnsureLoadFromDllMainEntry() {
  const auto filename = GetModulePath(addon_module).filename().string();
  if (filename.empty()) return false;
  auto values = ReadConfigArray("ADDON", "LoadFromDllMain");
  if (std::any_of(
          values.begin(), values.end(), [&](const std::string& entry) {
            return _stricmp(
                       std::filesystem::path(entry)
                           .filename()
                           .string()
                           .c_str(),
                       filename.c_str())
                   == 0;
          })) {
    return false;
  }
  values.emplace_back(filename);
  std::string serialized;
  for (const auto& value : values) {
    serialized.append(value);
    serialized.push_back('\0');
  }
  reshade::set_config_value(
      nullptr,
      "ADDON",
      "LoadFromDllMain",
      serialized.data(),
      serialized.size());
  reshade::log::message(
      reshade::log::level::warning,
      "DOOM 2016 Effects: added addon to ADDON.LoadFromDllMain; restart required for NGX Vulkan extensions.");
  return true;
}

renodx::utils::settings::Setting* bootstrap_status =
    new renodx::utils::settings::Setting{
        .key = "DLSSBootstrapStatus",
        .value_type = renodx::utils::settings::SettingValueType::TEXT,
        .can_reset = false,
        .label = "Native",
        .section = "DLSS",
    };

renodx::utils::settings::Setting* runtime_version_status =
    new renodx::utils::settings::Setting{
        .value_type = renodx::utils::settings::SettingValueType::TEXT,
        .can_reset = false,
        .label = "DLSS Runtime: unavailable",
        .section = "DLSS",
    };

void UpdateStatus() {
  if (!supported_executable) {
    bootstrap_status->label = "Unsupported Build";
  } else if (!selected_dlaa_preset_supported) {
    bootstrap_status->label = "Preset L/M Requires DLSS 310.5+";
  } else if (restart_required) {
    bootstrap_status->label = "Restart Required";
  } else if (native_observer::GetMode()
             == renodx::games::doom2016::effects::dlss::Mode::kNative) {
    bootstrap_status->label = "Native";
  } else if (dlaa_runtime::GetLastStatus()
             != dlaa_runtime::FrameStatus::kNative) {
    bootstrap_status->label = dlaa_runtime::GetLastStatusText();
  } else if (ngx_runtime::GetStatus()
             != ngx_runtime::Status::kUnavailable) {
    bootstrap_status->label = ngx_runtime::GetStatusText();
  } else {
    bootstrap_status->label = native_observer::HasObservedTemporalPass()
                                  ? "Native Temporal Pass Observed"
                                  : "Native (Waiting for Temporal Pass)";
  }
}

void ShutdownDeviceRuntimes(VkDevice device) {
  if (device == VK_NULL_HANDLE
      || !vulkan_observer::ClaimDeviceRuntimeShutdown(device)) {
    return;
  }
  // Release the NGX feature before destroying the adapter images and views it
  // consumed. Both runtime shutdown paths are internally idempotent.
  ngx_runtime::Shutdown(device);
  dlaa_runtime::Shutdown(device);
}

void OnRawDeviceDestroyBegin(VkDevice device, void*) {
  ShutdownDeviceRuntimes(device);
}

void OnDestroyDevice(reshade::api::device* device) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::vulkan) {
    return;
  }
  ShutdownDeviceRuntimes(
      reinterpret_cast<VkDevice>(device->get_native()));
}

renodx::utils::settings::Settings settings = {
    new renodx::utils::settings::Setting{
        .key = "DLSSMode",
        .binding = &dlss_mode,
        .value_type =
            renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = 0.f,
        .can_reset = true,
        .label = "Temporal Anti-Aliasing",
        .section = "DLSS",
        .tooltip = "Switches live between DOOM's Native TAA and native-resolution DLAA. A mode change revokes stale command-buffer authorizations and resets DLAA history on the first new frame.",
        .labels = {"Native TAA", "DLAA"},
        .is_enabled = []() {
          return supported_executable
                 && supported_build::kNgxDlaaEnabled;
        },
        .on_change_value = [](float, float current) {
          RequestDlssMode(current);
        },
    },
    new renodx::utils::settings::Setting{
        .key = "DLAAPreset",
        .binding = &dlaa_preset,
        .value_type =
            renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = static_cast<float>(dlss::Preset::kK),
        .can_reset = true,
        .label = "DLAA Model Preset",
        .section = "DLSS",
        .tooltip = "K is NVIDIA's default and recommended DLAA preset. NVIDIA defines L primarily for Ultra Performance and M for Performance; using either with DLAA is an experimental A/B option. K/L/M switch live through a bounded three-feature cache, and every switch resets DLAA history. L/M require nvngx_dlss.dll 310.5.0 or newer.",
        .labels = {"K (DLAA Default)", "L (Experimental)", "M (Experimental)"},
        .is_enabled = []() {
          return supported_executable
                 && supported_build::kNgxDlaaEnabled;
        },
        .on_change_value = [](float, float current) {
          RequestDlaaPreset(current);
        },
    },
    new renodx::utils::settings::Setting{
        .key = "DLAASharpening",
        .binding = &dlaa_sharpening,
        .default_value = 0.f,
        .can_reset = true,
        .label = "DLAA Sharpening",
        .section = "DLSS",
        .tooltip = "Scene-linear RCAS applied after a successful NGX evaluation and before the native RT0 commit. Zero is an exact passthrough.",
        .min = 0.f,
        .max = 100.f,
        .is_enabled = []() {
          return supported_executable
                 && native_observer::GetMode() == dlss::Mode::kDlaa;
        },
        .on_change_value = [](float, float current) {
          ApplyDlaaSharpening(current);
        },
    },
    bootstrap_status,
    runtime_version_status,
    new renodx::utils::settings::Setting{
        .value_type = renodx::utils::settings::SettingValueType::TEXT,
        .can_reset = false,
        .label = std::string("Steam ")
                 + std::string(supported_build::kExecutableName)
                 + " Build "
                 + std::to_string(supported_build::kSteamBuildId)
                 + " only. Vulkan x64. DLAA runs after the complete native temporal pass and commits only RT0 after successful NGX evaluation.",
        .section = "About",
    },
    new renodx::utils::settings::Setting{
        .value_type = renodx::utils::settings::SettingValueType::TEXT,
        .can_reset = false,
        .label = std::string("Build: ") + renodx::utils::date::ISO_DATE_TIME,
        .section = "About",
    },
};

void OnPresent(
    reshade::api::command_queue*,
    reshade::api::swapchain*,
    const reshade::api::rect*,
    const reshade::api::rect*,
    std::uint32_t,
    const reshade::api::rect*) {
  if (supported_executable && !full_executable_verified) {
    full_executable_verified =
        executable_gate::IsSupportedHostExecutable();
    if (!full_executable_verified) supported_executable = false;
  }
  UpdateStatus();
}

std::atomic_bool addon_attached = false;

bool AttachAddon(HMODULE module) {
  addon_module = module;
  HMODULE pinned_module = nullptr;
  if (!GetModuleHandleExW(
          GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
              | GET_MODULE_HANDLE_EX_FLAG_PIN,
          reinterpret_cast<LPCWSTR>(&AttachAddon),
          &pinned_module)) {
    return false;
  }
  if (addon_attached.exchange(true, std::memory_order_acq_rel)) return true;
  DisableThreadLibraryCalls(module);
  if (!reshade::register_addon(module)) {
    addon_attached.store(false, std::memory_order_release);
    return false;
  }

  supported_executable =
      executable_gate::IsSupportedHostExecutableFast();

  renodx::utils::settings::Use(
      DLL_PROCESS_ATTACH,
      &settings,
      &OnPresetOff);
  const auto addon_path = GetModulePath(module);
  dlss_runtime_version = ReadDlssRuntimeVersion(
      addon_path.parent_path() / L"nvngx_dlss.dll");
  runtime_version_status->label = FormatDlssRuntimeVersion(
      dlss_runtime_version);
  ConfigureStartupDlaaPreset(dlaa_preset);
  ConfigureStartupDlssMode(dlss_mode);
  ApplyDlaaSharpening(dlaa_sharpening);
  reshade::register_event<reshade::addon_event::present>(OnPresent);
  reshade::register_event<reshade::addon_event::destroy_device>(
      OnDestroyDevice);
  if (supported_executable) {
    restart_required = EnsureLoadFromDllMainEntry();
    if constexpr (supported_build::kRawVulkanObserverEnabled) {
      vulkan_observer::SetDeviceDestroyBeginCallback(
          OnRawDeviceDestroyBegin, nullptr);
      raw_hooks_attached = vulkan_observer::AttachHooks();
      if (raw_hooks_attached) {
        vulkan_observer::Use(DLL_PROCESS_ATTACH);
      } else {
        reshade::log::message(
            reshade::log::level::error,
            "DOOM 2016 Effects: diagnostic raw Vulkan observer hooks could not be attached; Native TAA remains active.");
      }
    }
    native_observer::Use(DLL_PROCESS_ATTACH);
    reshade::log::message(
        reshade::log::level::info,
        raw_hooks_attached
            ? "DOOM 2016 Effects: exact temporal observer and fail-closed Vulkan DLAA path attached."
            : "DOOM 2016 Effects: raw Vulkan hooks unavailable; Native TAA remains active.");
  } else {
    reshade::log::message(
        reshade::log::level::warning,
        "DOOM 2016 Effects: unsupported executable identity; temporal observation remains disabled.");
  }
  UpdateStatus();
  return true;
}

}  // namespace

extern "C" __declspec(dllexport) constexpr const char* NAME =
    "RenoDX DOOM 2016 Effects";
extern "C" __declspec(dllexport) constexpr const char* DESCRIPTION =
    "NVIDIA DLAA for DOOM (2016) Steam Vulkan";

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    return AttachAddon(module) ? TRUE : FALSE;
  }
  if (reason == DLL_PROCESS_DETACH) {
    addon_attached.store(false, std::memory_order_release);
  }
  return TRUE;
}

#!/usr/bin/env python3

from __future__ import annotations

import argparse
from pathlib import Path


def function_body(source: str, signature: str, next_signature: str) -> str:
    start = source.rindex(signature)
    end = source.index(next_signature, start + len(signature))
    return source[start:end]


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--source-dir", required=True, type=Path)
    args = parser.parse_args()

    addon = (args.source_dir / "addon.cpp").read_text(encoding="utf-8")
    gate = (args.source_dir / "executable_gate.hpp").read_text(encoding="utf-8")
    observer = (
        args.source_dir / "temporal" / "native_observer.hpp"
    ).read_text(encoding="utf-8")
    vulkan_observer = (
        args.source_dir / "temporal" / "vulkan_observer.hpp"
    ).read_text(encoding="utf-8")
    policy = (args.source_dir / "dlss" / "dlss_policy.hpp").read_text(
        encoding="utf-8"
    )
    dlss_cmake = (args.source_dir / "dlss" / "CMakeLists.txt").read_text(
        encoding="utf-8"
    )
    shared_dlss_cmake = (
        args.source_dir.parents[1] / "utils" / "dlss" / "CMakeLists.txt"
    ).read_text(encoding="utf-8")
    detroit_dlss_cmake = (
        args.source_dir.parent / "detroitbecomehuman-effects" / "dlss" / "CMakeLists.txt"
    ).read_text(encoding="utf-8")
    ngx_runtime = (args.source_dir / "dlss" / "ngx_runtime.cpp").read_text(
        encoding="utf-8"
    )
    dlaa_runtime = (args.source_dir / "dlss" / "dlaa_runtime.cpp").read_text(
        encoding="utf-8"
    )
    adapter_runtime = (
        args.source_dir / "dlss" / "adapter_runtime.cpp"
    ).read_text(encoding="utf-8")
    supported = (args.source_dir / "supported_build.hpp").read_text(
        encoding="utf-8"
    )
    clean_launcher = (
        args.source_dir.parents[2] / "scripts" / "launch-doom2016-clean.ps1"
    ).read_text(encoding="utf-8")
    combined = "\n".join(
        [
            addon,
            gate,
            observer,
            vulkan_observer,
            policy,
            supported,
            ngx_runtime,
            dlaa_runtime,
            adapter_runtime,
        ]
    )

    assert '"RenoDX DOOM 2016 Effects"' in addon
    assert '"DLSSBootstrapStatus"' in addon
    assert '"Native"' in addon
    assert '"DLSSMode"' in addon
    assert '"DLAAPreset"' in addon
    assert '"DLAASharpening"' in addon
    assert "Unsupported Build" in addon
    assert "NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA" in ngx_runtime
    assert "NgxPresetValue(preset)" in ngx_runtime
    assert "PresetName(preset)" in ngx_runtime
    for preset in ("Preset_K", "Preset_L", "Preset_M"):
        assert preset in ngx_runtime
    assert "NVSDK_NGX_DLSS_Feature_Flags_AutoExposure" in ngx_runtime
    assert "NVSDK_NGX_DLSS_Feature_Flags_AlphaUpscaling" not in ngx_runtime
    assert "NVSDK_NGX_DLSS_Feature_Flags_DoSharpening" not in ngx_runtime
    for required in (
        "Preset::kK",
        "Preset::kL",
        "Preset::kM",
        "return 11u",
        "return 12u",
        "return 13u",
        "RuntimeAtLeast(version, 310u, 5u)",
    ):
        assert required in policy, required
    for required in (
        "GetFileVersionInfoSizeW",
        "GetFileVersionInfoW",
        "VerQueryValueW",
        "Preset L/M Requires DLSS 310.5+",
        "selected live; the next temporal recording will activate its cached NGX feature and reset history",
    ):
        assert required in addon, required
    startup_preset = function_body(
        addon,
        "void ConfigureStartupDlaaPreset(float value)",
        "void RequestDlaaPreset(float value)",
    )
    requested_preset = function_body(
        addon,
        "void RequestDlaaPreset(float value)",
        "void ConfigureStartupDlssMode(float value)",
    )
    assert "native_observer::SetPreset" in startup_preset
    assert "native_observer::SetPreset" in requested_preset
    assert "preset_restart_required" not in addon
    ensure_configured = function_body(
        ngx_runtime,
        "bool EnsureConfigured(",
        "EvaluationResult Evaluate(",
    )
    assert "ConfigurePreset(runtime.get(), preset)" in ensure_configured
    assert "ConfigureCachedFeature" in ngx_runtime
    assert "runtime->ngx->Shutdown()" not in ensure_configured
    for required in (
        "DISABLE_DLSS5_VK_BRIDGE",
        "VK_LOADER_LAYERS_DISABLE",
        "VK_LAYER_dlss5_vk_bridge",
        "dlss5-vk-bridge.dll",
    ):
        assert required in clean_launcher
    assert "kAuthorizationCapacity = 8u" in (
        args.source_dir / "dlss" / "temporal_mode_state.hpp"
    ).read_text(encoding="utf-8")

    for forbidden in (
        "ToneMapType",
        "ToneMapPeakNits",
        "ToneMapGameNits",
        "ToneMapUINits",
        "OutputMode",
        "mods/swapchain",
        "mods::swapchain",
        "doom2016/addon.cpp",
        "DETROIT_EFFECTS_ADDON",
        "0xB5506A45",
        "RGB9E5",
        "b52",
    ):
        assert forbidden not in combined, forbidden

    assert "0x09C364F3u" in supported
    assert "33792u" in supported
    assert "0x121000CCu" in supported
    assert "kHighFrequencyUboSize = 224u" in supported
    assert "kLowFrequencyUboSize = 112u" in supported
    assert "kRawVulkanObserverEnabled = true" in supported
    assert "kNgxDlaaEnabled = true" in supported
    assert "kRequiredVerificationBits" in policy
    assert "IsSupportedHostExecutable" in addon
    assert addon.index("IsSupportedHostExecutable") < addon.index(
        "native_observer::Use"
    )
    assert "vulkan_observer::AttachHooks" in addon
    assert addon.index("vulkan_observer::AttachHooks") < addon.index(
        "native_observer::Use"
    )
    assert "fail-closed Vulkan DLAA path attached" in addon
    # Both add-ons land in the same directory. Two independent copy commands
    # can interleave writes from different SDKs and corrupt nvngx_dlss.dll.
    assert "version" in dlss_cmake
    for target, cmake in (
        ("doom2016-effects", dlss_cmake),
        ("detroitbecomehuman-effects", detroit_dlss_cmake),
    ):
        assert f"renodx_link_dlss_addon({target})" in cmake
        assert "nvngx_dlss.dll" not in cmake
    assert shared_dlss_cmake.count("copy_if_different") == 1
    for required in (
        "function(renodx_link_dlss_addon target)",
        "if(NOT TARGET renodx_dlss_runtime_copy)",
        "add_dependencies(${target} renodx_dlss_runtime_copy)",
        "${RENODX_DLSS_SDK_ROOT}/lib/Windows_x86_64/rel/nvngx_dlss.dll",
        "$<TARGET_FILE_DIR:${target}>/nvngx_dlss.dll",
        "nvsdk_ngx_khr_s.lib",
        "nvsdk_ngx_khr_s_dbg.lib",
        "renodx_dlss_vulkan",
        "DOOM2016_EFFECTS_DLSS_SDK_ROOT",
        "${PROJECT_SOURCE_DIR}/external/DLSS",
    ):
        assert required in shared_dlss_cmake, required
    assert "doom2016-effects-package" not in dlss_cmake
    assert not (args.source_dir / "dlss" / "package.cmake").exists()
    assert "LoadFromDllMain" in addon
    assert "kNgxBootstrapEnabled = true" in supported
    assert "kNgxDlaaEnabled = true" in supported
    assert "->Evaluate(" in ngx_runtime
    assert "AdapterRuntime::Prepare" in adapter_runtime
    assert "AdapterRuntime::CommitAfterNgx" in adapter_runtime
    assert "ngx_runtime::Evaluate" in dlaa_runtime
    assert "ngx_runtime::EnsureConfigured" in dlaa_runtime
    assert "mode_state->GetPreset()" in dlaa_runtime
    assert "adapter.CommitAfterNgx" in dlaa_runtime
    assert ".sharpening = mode_state->GetSharpening()" in dlaa_runtime
    assert "cmd_push_constants" in adapter_runtime
    assert "native_color_rt1" not in adapter_runtime
    for extension in (
        "VK_KHR_get_physical_device_properties2",
        "VK_NVX_binary_import",
        "VK_NVX_image_view_handle",
        "VK_KHR_buffer_device_address",
        "VK_KHR_push_descriptor",
    ):
        assert extension in supported
    assert "kTemporalPixelShaderCrc" in observer
    assert "COMMAND_TYPE_DIRECT_DRAW" in observer
    assert "matched_shader_stage" in observer
    assert "shader::PIXEL_INDEX" in observer
    assert "return {};" in observer
    for forbidden in (".bypass = true", ".replay = true", "post_callback"):
        assert forbidden not in observer
    for required in (
        "LayerBeginCommandBuffer",
        "LayerCmdBindDescriptorSets",
        "LayerCmdEndRenderPass",
        "LayerCmdEndRenderPass2",
        "dynamic_offset_count != 2u",
        "LayerBindBufferMemory",
        "LayerMapMemory",
        "GetCommandRecordingMetadata",
        "RegisterSubmissionTemporalProbe",
        "CaptureSubmittedTemporalPayload",
        "MarkTemporalRenderPassPending",
        "ReadMappedBuffer",
        "ClaimDeviceRuntimeShutdown",
        "NotifyDeviceDestroyBegin",
        "MarkDownstreamDeviceDestroyObserved",
        "RemoveDeviceState",
    ):
        assert required in vulkan_observer, required
    for forbidden in (
        "vkDeviceWaitIdle",
        "vkQueueWaitIdle",
    ):
        assert forbidden not in vulkan_observer, forbidden
        assert forbidden not in adapter_runtime, forbidden
        assert forbidden not in dlaa_runtime, forbidden
    assert "FindTrackedDeviceFunction(name)" not in function_body(
        vulkan_observer,
        "VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HookGetInstanceProcAddr(\n    VkInstance instance,",
        "[[nodiscard]] inline bool AttachHooks()",
    )
    print("DOOM 2016 Effects DLAA source ownership contract: PASS")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3

from __future__ import annotations

import argparse
from collections.abc import Callable
from pathlib import Path


EFFECTS_DEVICE_NAMES = {
    "vkDestroyDevice",
    "vkBeginCommandBuffer",
    "vkCmdBindPipeline",
    "vkCmdNextSubpass",
    "vkCmdEndRenderPass",
    "vkCmdNextSubpass2",
    "vkCmdEndRenderPass2",
    "vkCmdBindDescriptorSets",
    "vkCmdPushDescriptorSetKHR",
    "vkUpdateDescriptorSets",
    "vkAllocateDescriptorSets",
    "vkFreeDescriptorSets",
    "vkResetDescriptorPool",
    "vkDestroyDescriptorPool",
    "vkCreateDescriptorUpdateTemplate",
    "vkDestroyDescriptorUpdateTemplate",
    "vkUpdateDescriptorSetWithTemplate",
    "vkBindBufferMemory",
    "vkBindBufferMemory2",
    "vkMapMemory",
    "vkUnmapMemory",
    "vkDestroyBuffer",
    "vkFreeMemory",
}

HDR_DEVICE_NAMES = {
    "vkCreateShaderModule",
    "vkDestroyShaderModule",
    "vkCreateGraphicsPipelines",
}


def function_body(source: str, signature: str, next_signature: str) -> str:
    start = source.rindex(signature)
    end = source.index(next_signature, start + len(signature))
    return source[start:end]


def simulate_chain(order: tuple[str, str], name: str) -> tuple[int, list[str]]:
    base_count = 0
    owners: list[str] = []

    def base() -> str:
        nonlocal base_count
        base_count += 1
        return "base"

    next_call: Callable[[], str] = base
    for owner in order:
        owned = EFFECTS_DEVICE_NAMES if owner == "effects" else HDR_DEVICE_NAMES
        downstream = next_call

        def layer(
            owner: str = owner,
            owned: set[str] = owned,
            downstream: Callable[[], str] = downstream,
        ) -> str:
            result = downstream()
            if name in owned:
                owners.append(owner)
                return owner
            return result

        next_call = layer
    next_call()
    return base_count, owners


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--effects-source", required=True, type=Path)
    parser.add_argument("--hdr-source", required=True, type=Path)
    parser.add_argument("--addon-source", required=True, type=Path)
    args = parser.parse_args()

    effects = args.effects_source.read_text(encoding="utf-8")
    hdr = args.hdr_source.read_text(encoding="utf-8")
    addon = args.addon_source.read_text(encoding="utf-8")

    assert EFFECTS_DEVICE_NAMES.isdisjoint(HDR_DEVICE_NAMES)
    for name in EFFECTS_DEVICE_NAMES:
        assert f'"{name}"' in effects, name
    for name in HDR_DEVICE_NAMES:
        assert f'"{name}"' in hdr, name

    effects_gdpa = function_body(
        effects,
        "VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HookGetDeviceProcAddr(\n    VkDevice device,",
        "VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HookGetInstanceProcAddr(\n    VkInstance instance,",
    )
    hdr_gdpa = function_body(
        hdr,
        "VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HookGetDeviceProcAddr(\n    VkDevice device,",
        "VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HookGetInstanceProcAddr(\n    VkInstance instance,",
    )
    assert effects_gdpa.index("const auto downstream") < effects_gdpa.index(
        "FindTrackedDeviceFunction"
    )
    assert 'std::strcmp(name, "vkDestroyDevice")' in effects_gdpa
    assert hdr_gdpa.index("const auto downstream") < hdr_gdpa.index(
        'std::strcmp(name, "vkCreateShaderModule")'
    )
    assert effects.count("DetourAttach(") == 4
    assert "AttachDirectDescriptorHooks" in effects
    assert "direct_cmd_bind_descriptor_sets" in effects
    assert "direct_update_descriptor_sets" in effects
    assert hdr.count("DetourAttach(") == 2
    assert addon.index("vulkan_observer::AttachHooks") < addon.index(
        "vulkan_observer::Use"
    )
    assert addon.index("vulkan_observer::Use") < addon.index(
        "native_observer::Use"
    )

    effects_destroy = function_body(
        effects,
        "VKAPI_ATTR void VKAPI_CALL HookDestroyDevice(\n    VkDevice device,",
        "VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HookGetDeviceProcAddr(\n    VkDevice device,",
    )
    assert effects_destroy.index("NotifyDeviceDestroyBegin(device)") < (
        effects_destroy.index("downstream(device, allocator)")
    )
    assert effects_destroy.index("downstream(device, allocator)") < (
        effects_destroy.index("RemoveDeviceState(dispatch_key, state.get())")
    )
    assert "vkDeviceWaitIdle" not in effects_destroy
    assert "vkQueueWaitIdle" not in effects_destroy

    observer_destroy = function_body(
        effects,
        "inline void OnDestroyDevice(reshade::api::device* device)",
        "inline void Use(DWORD reason)",
    )
    assert "MarkDownstreamDeviceDestroyObserved" in observer_destroy
    assert "devices.erase" not in observer_destroy
    assert "RemoveDeviceState" not in observer_destroy

    addon_shutdown = function_body(
        addon,
        "void ShutdownDeviceRuntimes(VkDevice device)",
        "void OnRawDeviceDestroyBegin(VkDevice device, void*)",
    )
    assert addon_shutdown.index("ClaimDeviceRuntimeShutdown") < (
        addon_shutdown.index("ngx_runtime::Shutdown")
    )
    assert addon_shutdown.index("ngx_runtime::Shutdown") < (
        addon_shutdown.index("dlaa_runtime::Shutdown")
    )
    assert addon.index("SetDeviceDestroyBeginCallback") < addon.index(
        "vulkan_observer::AttachHooks"
    )

    for order in (("effects", "hdr"), ("hdr", "effects")):
        for name in EFFECTS_DEVICE_NAMES | HDR_DEVICE_NAMES | {"vkCmdDrawIndexed"}:
            base_count, owners = simulate_chain(order, name)
            assert base_count == 1, (order, name, base_count)
            expected = int(name in EFFECTS_DEVICE_NAMES) + int(name in HDR_DEVICE_NAMES)
            assert len(owners) == expected, (order, name, owners)

    print("DOOM 2016 Effects/HDR static hook-chain contract: PASS")


if __name__ == "__main__":
    main()

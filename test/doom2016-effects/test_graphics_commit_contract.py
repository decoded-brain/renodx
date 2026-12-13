#!/usr/bin/env python3

from __future__ import annotations

import argparse
from pathlib import Path


def require(source: str, *needles: str) -> None:
    for needle in needles:
        assert needle in source, f"missing contract token: {needle}"


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--source-root", required=True, type=Path)
    args = parser.parse_args()

    dlss = args.source_root / "src" / "games" / "doom2016-effects" / "dlss"
    header = (dlss / "adapter_runtime.hpp").read_text(encoding="utf-8")
    runtime = (dlss / "adapter_runtime.cpp").read_text(encoding="utf-8")
    vertex = (
        dlss / "shaders" / "doom2016_dlaa_commit_fullscreen.vert.slang"
    ).read_text(encoding="utf-8")
    fragment = (
        dlss / "shaders" / "doom2016_dlaa_commit_color.frag.slang"
    ).read_text(encoding="utf-8")
    prepare_fragment = (
        dlss / "shaders" / "doom2016_dlaa_prepare_graphics.frag.slang"
    ).read_text(encoding="utf-8")

    require(
        header,
        "AdapterImage ngx_output",
        "AdapterImage prepared_color",
        "AdapterImage native_color_rt0",
        "float sharpening",
        "bool ngx_succeeded",
        "bool output_valid",
        "std::uint64_t mode_generation",
        "std::uint64_t authorization_generation",
        "bool post_render_pass_boundary",
        "bool native_temporal_final_subpass",
        "bool downstream_rebinds_graphics_state",
        "struct AdapterPrepareInfo",
        "AdapterUniformBuffer high_frequency_constants",
        "AdapterUniformBuffer low_frequency_constants",
        "AdapterImage native_temporal_color",
        "AdapterPreparedFrame",
        "AdapterResult Prepare(",
    )
    for forbidden in (
        "native_color_rt1",
        "auxiliary_rt",
        "outputs[1]",
        "history_output",
    ):
        assert forbidden not in header
        assert forbidden not in runtime

    require(
        runtime,
        "VK_FORMAT_R16G16B16A16_SFLOAT",
        "VK_FORMAT_B10G11R11_UFLOAT_PACK32",
        "VK_FORMAT_R16G16_SFLOAT",
        "source.layout != kNgxEvaluateLayout",
        "target.layout != kNativeConsumerLayout",
        "source.image == target.image",
        "source.width != target.width",
        "VK_IMAGE_USAGE_SAMPLED_BIT",
        "VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT",
        "IsSingleColorSubresource",
        "IsSingleDepthSubresource",
        "info.mode_generation != info.authorization_generation",
        "info.native_temporal_color.image == info.current_color.image",
        "commit_info.prepared_color.image != expected_prepared_color.image",
        "bundle->prepared_color_view != info.prepared_color.view",
        "std::isfinite(info.sharpening)",
        "PFN_vkCmdPushConstants cmd_push_constants",
        "struct alignas(16) CommitConstants",
        "static_assert(sizeof(CommitConstants) == 16u)",
        ".size = sizeof(CommitConstants)",
        "procedures.cmd_push_constants(",
    )
    require(
        runtime,
        ".attachmentCount = 1u",
        ".colorAttachmentCount = 1u",
        ".loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE",
        ".storeOp = VK_ATTACHMENT_STORE_OP_STORE",
        ".finalLayout = kNativeConsumerLayout",
        "VK_PIPELINE_BIND_POINT_GRAPHICS",
        "procedures.cmd_draw(info.command_buffer, 3u, 1u, 0u, 0u)",
    )
    require(
        runtime,
        ".oldLayout = kNgxEvaluateLayout",
        ".newLayout = kNativeConsumerLayout",
        ".oldLayout = kNativeConsumerLayout",
        ".newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL",
        ".newLayout = kNgxEvaluateLayout",
        "VK_ACCESS_SHADER_WRITE_BIT",
        "VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT",
        "VK_ACCESS_SHADER_READ_BIT",
        "VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT",
    )
    for forbidden in (
        "vkCmdDispatch",
        "vkCmdCopy",
        "vkCmdBlit",
        "vkQueueSubmit",
        "vkQueueWaitIdle",
        "vkDeviceWaitIdle",
        "VK_DESCRIPTOR_TYPE_STORAGE_IMAGE",
    ):
        assert forbidden not in runtime

    commit = runtime[
        runtime.index("AdapterResult AdapterRuntime::CommitAfterNgx(") :
        runtime.index("AdapterResult AdapterRuntime::RetireCommandBuffer(")
    ]
    record = commit.index("impl_->RecordCommit(commit_info, found->second)")
    assert commit.index("impl_->ValidateCommitInfo(commit_info)") < record
    assert commit.index("impl_->CreateBundle(commit_info, &bundle)") < record
    assert commit.index("impl_->RefreshBundle(commit_info, &found->second)") < record

    require(vertex, "gl_VertexIndex", "gl_Position")
    require(
        fragment,
        "layout(set = 0, binding = 0) uniform sampler2D NgxOutputColor",
        "layout(set = 0, binding = 1) uniform sampler2D PreparedColorReference",
        "layout(location = 0) out vec3 NativeTemporalColor",
        "LoadNgxColor(pixel, extent - ivec2(1))",
        "texelFetch(PreparedColorReference, pixel, 0)",
        "layout(push_constant) uniform CommitSettings",
        "ApplyDlaaRcas(pixel, color, sharpening)",
        "if (sharpening > 0.0)",
        "lobe *= sharpening",
        "float normalization = max(",
        "highlight_target - output_luma",
        "correction_direction = color / output_luma",
        "isnan(value)",
        "isinf(value)",
    )
    assert "layout(location = 1)" not in fragment
    require(
        prepare_fragment,
        "layout(set = 0, binding = 0, std140)",
        "layout(set = 0, binding = 1, std140)",
        "layout(set = 0, binding = 2) uniform sampler2D DepthTexture",
        "layout(set = 0, binding = 3) uniform sampler2D ObjectMotionTexture",
        "layout(set = 0, binding = 4) uniform sampler2D CurrentColorTexture",
        "layout(set = 0, binding = 5) uniform sampler2D NativeTemporalColorTexture",
        "layout(location = 0) out vec4 PreparedColor",
        "layout(location = 1) out vec2 PreparedMotion",
        "supported_native_luma = min(native_luma, local_max_luma)",
        "current_luma / max(local_max_luma, kEpsilon)",
        "clamp(highlight_target, 0.0, kMaximumTransport)",
    )
    print("DOOM 2016 Effects graphics commit source contract: PASS")


if __name__ == "__main__":
    main()

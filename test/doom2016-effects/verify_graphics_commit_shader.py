#!/usr/bin/env python3

from __future__ import annotations

import argparse
import json
import re
import subprocess
from pathlib import Path


def run_checked(arguments: list[str]) -> str:
    result = subprocess.run(
        arguments,
        check=False,
        capture_output=True,
        text=True,
        encoding="utf-8",
    )
    if result.returncode != 0:
        raise AssertionError(
            f"command failed ({result.returncode}): {arguments}\n"
            f"stdout:\n{result.stdout}\nstderr:\n{result.stderr}"
        )
    return result.stdout


def parse_embedded_bytes(path: Path, symbol: str) -> bytes:
    source = path.read_text(encoding="utf-8")
    match = re.search(
        rf"{re.escape(symbol)}\[\]\s*=\s*\{{(.*?)\}};",
        source,
        re.DOTALL,
    )
    assert match is not None
    return bytes(int(value) for value in re.findall(r"\b\d+\b", match.group(1)))


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--vertex-spirv", required=True, type=Path)
    parser.add_argument("--fragment-spirv", required=True, type=Path)
    parser.add_argument("--prepare-spirv", required=True, type=Path)
    parser.add_argument("--vertex-embed", type=Path)
    parser.add_argument("--fragment-embed", type=Path)
    parser.add_argument("--prepare-embed", type=Path)
    parser.add_argument("--vertex-source", required=True, type=Path)
    parser.add_argument("--fragment-source", required=True, type=Path)
    parser.add_argument("--prepare-source", required=True, type=Path)
    parser.add_argument("--spirv-val", required=True, type=Path)
    parser.add_argument("--spirv-cross", required=True, type=Path)
    args = parser.parse_args()

    vertex_payload = args.vertex_spirv.read_bytes()
    fragment_payload = args.fragment_spirv.read_bytes()
    prepare_payload = args.prepare_spirv.read_bytes()
    assert vertex_payload[:4] == b"\x03\x02\x23\x07"
    assert fragment_payload[:4] == b"\x03\x02\x23\x07"
    assert prepare_payload[:4] == b"\x03\x02\x23\x07"

    if args.vertex_embed is not None:
        assert parse_embedded_bytes(
            args.vertex_embed,
            "__doom2016_dlaa_commit_fullscreen_base",
        ) == vertex_payload
    if args.fragment_embed is not None:
        assert parse_embedded_bytes(
            args.fragment_embed,
            "__doom2016_dlaa_commit_color_base",
        ) == fragment_payload
    if args.prepare_embed is not None:
        assert parse_embedded_bytes(
            args.prepare_embed,
            "__doom2016_dlaa_prepare_graphics_base",
        ) == prepare_payload

    for spirv in (
        args.vertex_spirv,
        args.fragment_spirv,
        args.prepare_spirv,
    ):
        run_checked(
            [str(args.spirv_val), "--target-env", "vulkan1.1", str(spirv)]
        )

    vertex_reflection = json.loads(
        run_checked(
            [str(args.spirv_cross), str(args.vertex_spirv), "--reflect"]
        )
    )
    assert vertex_reflection["entryPoints"] == [
        {"name": "main", "mode": "vert"}
    ]
    assert not vertex_reflection.get("inputs")
    assert not vertex_reflection.get("textures")
    assert not vertex_reflection.get("images")

    fragment_reflection = json.loads(
        run_checked(
            [str(args.spirv_cross), str(args.fragment_spirv), "--reflect"]
        )
    )
    assert fragment_reflection["entryPoints"] == [
        {"name": "main", "mode": "frag"}
    ]
    assert [
        (item["set"], item["binding"], item["name"])
        for item in fragment_reflection["textures"]
    ] == [
        (0, 0, "NgxOutputColor"),
        (0, 1, "PreparedColorReference"),
    ]
    assert [
        (item["location"], item["type"])
        for item in fragment_reflection["outputs"]
    ] == [(0, "vec3")]
    assert not fragment_reflection.get("images")
    assert not fragment_reflection.get("ubos")
    assert not fragment_reflection.get("ssbos")
    push_constants = fragment_reflection.get("push_constants", [])
    assert len(push_constants) == 1
    push_type = fragment_reflection.get("types", {}).get(
        push_constants[0].get("type")
    )
    assert push_type is not None
    assert [
        (member.get("name"), member.get("type"), member.get("offset"))
        for member in push_type.get("members", [])
    ] == [("values", "vec4", 0)]

    prepare_reflection = json.loads(
        run_checked(
            [str(args.spirv_cross), str(args.prepare_spirv), "--reflect"]
        )
    )
    assert prepare_reflection["entryPoints"] == [
        {"name": "main", "mode": "frag"}
    ]
    assert sorted(
        (item["set"], item["binding"], item["block_size"])
        for item in prepare_reflection["ubos"]
    ) == [(0, 0, 224), (0, 1, 112)]
    assert sorted(
        (item["set"], item["binding"], item["name"])
        for item in prepare_reflection["textures"]
    ) == [
        (0, 2, "DepthTexture"),
        (0, 3, "ObjectMotionTexture"),
        (0, 4, "CurrentColorTexture"),
        (0, 5, "NativeTemporalColorTexture"),
    ]
    assert sorted(
        (item["location"], item["type"])
        for item in prepare_reflection["outputs"]
    ) == [(0, "vec4"), (1, "vec2")]
    assert not prepare_reflection.get("images")
    assert not prepare_reflection.get("ssbos")

    vertex_source = args.vertex_source.read_text(encoding="utf-8")
    fragment_source = args.fragment_source.read_text(encoding="utf-8")
    prepare_source = args.prepare_source.read_text(encoding="utf-8")
    assert "gl_VertexIndex" in vertex_source
    assert "SV_VertexID" in vertex_source  # explanatory comment only
    assert "gl_FragCoord" in fragment_source
    assert "LoadNgxColor(pixel, extent - ivec2(1))" in fragment_source
    assert "texelFetch(PreparedColorReference, pixel, 0)" in fragment_source
    assert "layout(push_constant) uniform CommitSettings" in fragment_source
    assert "vec4 values" in fragment_source
    assert "ApplyDlaaRcas(pixel, color, sharpening)" in fragment_source
    assert "if (sharpening > 0.0)" in fragment_source
    assert "lobe *= sharpening" in fragment_source
    assert "float normalization = max(" in fragment_source
    assert "isnan(sharpening)" in fragment_source
    assert "isinf(sharpening)" in fragment_source
    assert "highlight_target - output_luma" in fragment_source
    assert "correction_direction = color / output_luma" in fragment_source
    assert "vec3(kMaximumTransport)" in fragment_source
    assert "layout(location = 1)" not in fragment_source
    assert "layout(location = 0) out vec4 PreparedColor" in prepare_source
    assert "layout(location = 1) out vec2 PreparedMotion" in prepare_source
    assert "NativeTemporalColorTexture" in prepare_source
    assert "local_max_luma" in prepare_source
    assert "supported_native_luma = min(native_luma, local_max_luma)" in prepare_source
    assert "current_luma / max(local_max_luma, kEpsilon)" in prepare_source
    assert "clamp(highlight_target, 0.0, kMaximumTransport)" in prepare_source
    assert "0.2125999927520752" in prepare_source
    assert "0.7152000069618225" in prepare_source
    assert "0.0722000002861023" in prepare_source
    assert "previous_uv * low_frequency.resolutionscale.xy" in prepare_source
    assert "imageStore" not in prepare_source
    print("DOOM 2016 Effects graphics commit shaders: PASS")


if __name__ == "__main__":
    main()

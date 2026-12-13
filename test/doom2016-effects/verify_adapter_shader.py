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


def parse_embedded_bytes(path: Path) -> bytes:
    source = path.read_text(encoding="utf-8")
    match = re.search(
        r"__doom2016_dlaa_prepare_color_motion_base\[\]\s*=\s*\{(.*?)\};",
        source,
        re.DOTALL,
    )
    assert match is not None
    return bytes(int(value) for value in re.findall(r"\b\d+\b", match.group(1)))


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--spirv", required=True, type=Path)
    parser.add_argument("--embed", required=True, type=Path)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--spirv-val", required=True, type=Path)
    parser.add_argument("--spirv-cross", required=True, type=Path)
    args = parser.parse_args()

    payload = args.spirv.read_bytes()
    assert payload[:4] == b"\x03\x02\x23\x07"
    assert parse_embedded_bytes(args.embed) == payload
    run_checked(
        [str(args.spirv_val), "--target-env", "vulkan1.1", str(args.spirv)]
    )
    reflection = json.loads(
        run_checked([str(args.spirv_cross), str(args.spirv), "--reflect"])
    )
    assert reflection["entryPoints"] == [
        {
            "name": "main",
            "mode": "comp",
            "workgroup_size": [8, 8, 1],
            "workgroup_size_is_spec_constant_id": [False, False, False],
        }
    ]
    ubos = sorted(reflection["ubos"], key=lambda item: item["binding"])
    assert [(item["set"], item["binding"], item["block_size"]) for item in ubos] == [
        (0, 0, 224),
        (0, 1, 112),
    ]
    assert sorted(
        (item["set"], item["binding"], item["name"])
        for item in reflection["textures"]
    ) == [
        (0, 2, "DepthTexture"),
        (0, 3, "ObjectMotionTexture"),
        (0, 4, "CurrentColorTexture"),
    ]
    assert sorted(
        (
            item["set"],
            item["binding"],
            item["name"],
            item["format"],
            item.get("writeonly", False),
        )
        for item in reflection["images"]
    ) == [
        (0, 5, "OutputColor", "rgba16f", True),
        (0, 6, "OutputMotion", "rg16f", True),
    ]
    high_members = reflection["types"][ubos[0]["type"]]["members"]
    low_members = reflection["types"][ubos[1]["type"]]["members"]
    assert len(high_members) == 14
    assert len(low_members) == 7
    assert high_members[0]["name"] == "texsize" and high_members[0]["offset"] == 0
    assert high_members[13]["name"] == "motionblurparms" and high_members[13]["offset"] == 208
    assert low_members[0]["name"] == "projectionmatrixz" and low_members[0]["offset"] == 0
    assert low_members[6]["name"] == "globalvieworigin" and low_members[6]["offset"] == 96

    source = args.source.read_text(encoding="utf-8")
    assert "greaterThanEqual(pixel, imageSize(OutputColor))" in source
    assert "greaterThanEqual(pixel, imageSize(OutputMotion))" in source
    assert "textureGatherOffsets" in source
    assert "ivec2(-1, -1)" in source and "ivec2(1, 1)" in source
    assert "current_uv += nearest.xy * high_frequency.texsize.zw" in source
    assert "GetLinearDepth(nearest.z)" in source
    assert "textureLod(\n        ObjectMotionTexture,\n        current_uv" in source
    assert "texelFetch(DepthTexture" not in source
    assert "texelFetch(ObjectMotionTexture" not in source
    assert "object_motion.x < 1.0" in source
    assert "current_uv" in source and "previous_uv" in source
    assert "isnan(motion)" in source and "isinf(motion)" in source
    print("DOOM 2016 Effects adapter shader contract: PASS")


if __name__ == "__main__":
    main()

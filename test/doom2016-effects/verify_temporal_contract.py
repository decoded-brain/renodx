#!/usr/bin/env python3

from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
from pathlib import Path
from typing import Any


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


def normalized_reflection(reflection: dict[str, Any]) -> dict[str, Any]:
    types = reflection.get("types", {})
    ubos = []
    for ubo in reflection.get("ubos", []):
        type_info = types[ubo["type"]]
        ubos.append(
            {
                "binding": ubo["binding"],
                "name": ubo["name"],
                "block_size": ubo["block_size"],
                "members": {
                    member["name"]: member["offset"]
                    for member in type_info.get("members", [])
                },
            }
        )
    return {
        "entry_points": [
            {"name": item["name"], "stage": item["mode"]}
            for item in reflection.get("entryPoints", [])
        ],
        "ubos": sorted(ubos, key=lambda item: item["binding"]),
        "textures": sorted(
            [
                {"binding": item["binding"], "name": item["name"]}
                for item in reflection.get("textures", [])
            ],
            key=lambda item: item["binding"],
        ),
        "outputs": sorted(
            [
                {"location": item["location"], "name": item["name"]}
                for item in reflection.get("outputs", [])
            ],
            key=lambda item: item["location"],
        ),
    }


def validate_spirv(
    path: Path,
    expected: dict[str, Any],
    spirv_val: Path,
    spirv_cross: Path,
    include_members: bool,
) -> None:
    payload = path.read_bytes()
    assert len(payload) == expected["byte_size"]
    assert hashlib.sha256(payload).hexdigest().upper() == expected["sha256"]
    validation = subprocess.run(
        [str(spirv_val), "--target-env", "vulkan1.1", str(path)],
        check=False,
        capture_output=True,
        text=True,
        encoding="utf-8",
    )
    if expected.get("validator_expected_valid", True):
        assert validation.returncode == 0, validation.stderr
    else:
        assert validation.returncode != 0
        assert expected["known_validator_error"] in validation.stderr
    reflection = json.loads(
        run_checked([str(spirv_cross), str(path), "--reflect"])
    )
    normalized = normalized_reflection(reflection)
    assert normalized["entry_points"] == [
        {"name": expected["entry_point"], "stage": expected["stage"]}
    ]
    expected_ubos = []
    for item in expected["ubos"]:
        normalized_item = {
            "binding": item["binding"],
            "name": item["name"],
            "block_size": item["block_size"],
            "members": item.get("members", {}) if include_members else {},
        }
        expected_ubos.append(normalized_item)
    actual_ubos = normalized["ubos"]
    if not include_members:
        for item in actual_ubos:
            item["members"] = {}
    assert actual_ubos == expected_ubos
    assert normalized["textures"] == [
        {"binding": item["binding"], "name": item["name"]}
        for item in expected["textures"]
    ]
    assert [item["location"] for item in normalized["outputs"]] == [
        item["location"] for item in expected["outputs"]
    ]


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--expected", required=True, type=Path)
    parser.add_argument("--supported-build", required=True, type=Path)
    parser.add_argument("--spirv-val", required=True, type=Path)
    parser.add_argument("--spirv-cross", required=True, type=Path)
    parser.add_argument("--temporal-spirv", type=Path)
    parser.add_argument("--consumer-spirv", type=Path)
    args = parser.parse_args()

    expected = json.loads(args.expected.read_text(encoding="utf-8"))
    supported = args.supported_build.read_text(encoding="utf-8")
    temporal = expected["temporal"]
    consumer = expected["first_consumer"]
    assert temporal["crc32"] == "0x09C364F3"
    assert temporal["byte_size"] == 33792
    assert temporal["vertex_crc32"] == "0x121000CC"
    assert [item["binding"] for item in temporal["ubos"]] == [0, 1]
    assert [item["binding"] for item in temporal["textures"]] == [2, 3, 4, 5, 6]
    assert [item["location"] for item in temporal["outputs"]] == [0, 1]
    assert consumer["crc32"] == "0x2AB648CD"
    assert consumer["routing"] == {
        "temporal_color_output_location": 0,
        "consumer_color_binding": 2,
        "temporal_auxiliary_output_location": 1,
        "consumer_auxiliary_binding": 3,
    }
    for token in (
        "0x09C364F3u",
        "33792u",
        "0x121000CCu",
        "816u",
        "kHighFrequencyUboSize = 224u",
        "kLowFrequencyUboSize = 112u",
    ):
        assert token in supported, token

    if args.temporal_spirv is not None:
        validate_spirv(
            args.temporal_spirv,
            temporal,
            args.spirv_val,
            args.spirv_cross,
            include_members=True,
        )
    if args.consumer_spirv is not None:
        validate_spirv(
            args.consumer_spirv,
            consumer,
            args.spirv_val,
            args.spirv_cross,
            include_members=False,
        )
    print("DOOM 2016 Effects temporal/consumer contract: PASS")


if __name__ == "__main__":
    main()

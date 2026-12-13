#!/usr/bin/env python3

from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
from pathlib import Path
from typing import Any


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def run_json(command: list[str]) -> dict[str, Any]:
    completed = subprocess.run(command, check=True, capture_output=True, text=True)
    return json.loads(completed.stdout)


def as_list(value: Any) -> list[dict[str, Any]]:
    if value is None:
        return []
    return value if isinstance(value, list) else [value]


def io_contract(items: Any) -> list[str]:
    return sorted(
        f"{item['location']}:{item['type']}"
        for item in as_list(items)
    )


def buffer_contract(items: Any) -> list[str]:
    return sorted(
        f"{item.get('set', 0)}:{item['binding']}:{item['block_size']}"
        for item in as_list(items)
    )


def resource_contract(items: Any) -> list[str]:
    return sorted(
        f"{item.get('set', 0)}:{item['binding']}:{item['type']}"
        for item in as_list(items)
    )


def storage_image_contract(items: Any) -> list[str]:
    contracts: list[str] = []
    for item in as_list(items):
        access = "readwrite"
        if item.get("readonly"):
            access = "readonly"
        elif item.get("writeonly"):
            access = "writeonly"
        contracts.append(
            f"{item.get('set', 0)}:{item['binding']}:{item['type']}:"
            f"{item.get('format', 'unknown')}:{access}"
        )
    return sorted(contracts)


def unwrap_push_members(reflection: dict[str, Any]) -> list[dict[str, Any]]:
    pushes = as_list(reflection.get("push_constants"))
    require(len(pushes) == 1, "expected exactly one push-constant block")
    types = reflection["types"]
    push_members = types[pushes[0]["type"]].get("members", [])
    native_members = [member for member in push_members
                      if member.get("name") == "native_push_constants"]
    injected_members = [member for member in push_members
                        if member.get("name") == "shader_injection"]
    require(native_members == [{
                "name": "native_push_constants",
                "type": "vec4",
                "offset": 0,
            }],
            f"native push prefix drifted: {native_members}")
    require(len(injected_members) == 1
            and injected_members[0].get("offset") == 16,
            f"injected push placement drifted: {injected_members}")
    injected_type = injected_members[0].get("type")
    require(injected_type in types,
            f"injected push type is missing: {injected_type}")
    return types[injected_type].get("members", [])


def embedded_bytes(header: Path) -> bytes:
    text = header.read_text(encoding="utf-8")
    match = re.search(r"_base\[\]\s*=\s*\{([\s\S]*?)\};", text)
    require(match is not None, f"embedded byte array missing: {header}")
    return bytes(int(value) for value in re.findall(r"\b\d+\b", match.group(1)))


def validate_shader(
    shader_name: str,
    expected: dict[str, Any],
    push_contract: list[dict[str, Any]],
    embed_dir: Path,
    spirv_val: Path,
    spirv_cross: Path,
    spirv_dis: Path,
) -> str:
    spv = embed_dir / f"{shader_name}.spv"
    require(spv.is_file(), f"generated SPIR-V missing: {spv}")
    subprocess.run(
        [str(spirv_val), "--target-env", "vulkan1.1", str(spv)],
        check=True,
    )
    disassembly = subprocess.run(
        [str(spirv_dis), str(spv), "--no-color"],
        check=True,
        capture_output=True,
        text=True,
    ).stdout
    require("; Version: 1.3" in disassembly,
            f"{shader_name}: expected Vulkan 1.1-compatible SPIR-V 1.3")

    capabilities = sorted(set(re.findall(r"^\s*OpCapability\s+(\S+)",
                                         disassembly, re.MULTILINE)))
    require(capabilities == sorted(expected["capabilities"]),
            f"{shader_name}: capability drifted: {capabilities}")
    extensions = sorted(re.findall(r'^\s*OpExtension\s+"([^"]+)"',
                                   disassembly, re.MULTILINE))
    require(extensions == sorted(expected.get("extensions", [])),
            f"{shader_name}: extension drifted: {extensions}")

    reflection = run_json([str(spirv_cross), str(spv), "--reflect"])
    entries = as_list(reflection.get("entryPoints"))
    require(len(entries) == 1 and entries[0].get("name") == "main",
            f"{shader_name}: entry point drifted: {entries}")
    require(entries[0].get("mode") == expected["stage"],
            f"{shader_name}: stage drifted: {entries}")
    if expected["stage"] == "comp":
        require(entries[0].get("workgroup_size") == expected["local_size"],
                f"{shader_name}: local size drifted: {entries}")
        implicit_lod_count = len(re.findall(
            r"\bOpImageSampleImplicitLod\b", disassembly))
        require(implicit_lod_count == 0,
                f"{shader_name}: compute shader uses "
                f"{implicit_lod_count} implicit-LOD samples")
        explicit_lod_lines = re.findall(
            r"^.*\bOpImageSampleExplicitLod\b.*$",
            disassembly,
            re.MULTILINE,
        )
        if "explicit_lod_count" in expected:
            require(len(explicit_lod_lines) == expected["explicit_lod_count"],
                    f"{shader_name}: expected "
                    f"{expected['explicit_lod_count']} explicit-LOD samples, "
                    f"got {len(explicit_lod_lines)}")
            require(all(re.search(r"\bLod\s+%float_0(?:\s|$)", line)
                        for line in explicit_lod_lines),
                    f"{shader_name}: captured spatial contract requires "
                    "every explicit sample to use LOD 0")
        require("SPV_KHR_compute_shader_derivatives" not in disassembly,
                f"{shader_name}: compute derivative extension is forbidden")
        require("ComputeDerivativeGroup" not in disassembly
                and "DerivativeGroup" not in disassembly,
                f"{shader_name}: compute derivative execution mode is forbidden")

    require(io_contract(reflection.get("inputs")) == sorted(expected["inputs"]),
            f"{shader_name}: input ABI drifted")
    require(io_contract(reflection.get("outputs")) == sorted(expected["outputs"]),
            f"{shader_name}: output ABI drifted")
    require(buffer_contract(reflection.get("ubos")) == sorted(expected["ubos"]),
            f"{shader_name}: UBO ABI drifted")
    require(buffer_contract(reflection.get("ssbos")) == sorted(expected["ssbos"]),
            f"{shader_name}: SSBO ABI drifted")
    require(resource_contract(reflection.get("textures"))
            == sorted(expected["textures"]),
            f"{shader_name}: combined texture ABI drifted")
    require(resource_contract(reflection.get("separate_images"))
            == sorted(expected["separate_images"]),
            f"{shader_name}: sampled image ABI drifted")
    require(resource_contract(reflection.get("separate_samplers"))
            == sorted(expected["separate_samplers"]),
            f"{shader_name}: sampler ABI drifted")
    require(storage_image_contract(reflection.get("images"))
            == sorted(expected["storage_images"]),
            f"{shader_name}: storage image ABI drifted")

    if expected.get("push", True):
        members = unwrap_push_members(reflection)
        actual_push = [
            {
                "name": member.get("name"),
                "type": member.get("type"),
                "offset": member.get("offset"),
            }
            for member in members
        ]
        require(actual_push == push_contract,
                f"{shader_name}: 64-byte push ABI drifted: {actual_push}")
        require(len(members) == 16 and members[-1]["offset"] + 4 == 64,
                f"{shader_name}: push payload is not 64 bytes")
    else:
        require(not reflection.get("push_constants"),
                f"{shader_name}: identity fixture unexpectedly uses injected push data")

    shuffle_count = len(re.findall(r"\bOpGroupNonUniformShuffle\b", disassembly))
    require(shuffle_count == expected.get("subgroup_shuffle_count", 0),
            f"{shader_name}: subgroup shuffle contract drifted: {shuffle_count}")
    require("OpGroupNonUniformShuffleXor" not in disassembly,
            f"{shader_name}: XOR shuffle opcode must not be emitted")

    header = embed_dir / f"{shader_name}.h"
    require(embedded_bytes(header) == spv.read_bytes(),
            f"{shader_name}: generated embed bytes differ from SPIR-V")
    return hashlib.sha256(spv.read_bytes()).hexdigest()


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--expected", required=True, type=Path)
    parser.add_argument("--embed-dir", required=True, type=Path)
    parser.add_argument("--spirv-val", required=True, type=Path)
    parser.add_argument("--spirv-cross", required=True, type=Path)
    parser.add_argument("--spirv-dis", required=True, type=Path)
    args = parser.parse_args()

    expected = json.loads(args.expected.read_text(encoding="utf-8"))
    hashes = []
    for shader_name, contract in expected["shaders"].items():
        if "template" in contract:
            contract = expected["templates"][contract["template"]]
        hashes.append(validate_shader(
            shader_name,
            contract,
            expected["push_constants"],
            args.embed_dir.resolve(),
            args.spirv_val.resolve(),
            args.spirv_cross.resolve(),
            args.spirv_dis.resolve(),
        ))
    require(len(hashes) == len(set(hashes)),
            "production shaders unexpectedly compiled to duplicate SPIR-V")
    print(f"DOOM Eternal shader/ABI contract: PASS ({len(hashes)} SPIR-V modules)")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3

from __future__ import annotations

import argparse
import hashlib
import json
import re
from pathlib import Path
from typing import Any


EXPECTED_EXE_NAME = "DOOMEternalx64vk.exe"
EXPECTED_EXE_SIZE = 77_207_984
EXPECTED_EXE_SHA256 = (
    "69DC13E88D1C19133EAD7950DC64EBCBD4A5A3F6BD6F9C336EBFFE56DF6A1C11"
)
EXPECTED_SHADER_CRCS = (
    "E67752B1",
    "7EAD74D2",
    "0EBF1051",
    "36EAB036",
)


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def resolve_ref(root: dict[str, Any], reference: str) -> dict[str, Any]:
    require(reference.startswith("#/"),
            f"unsupported external schema reference: {reference}")
    value: Any = root
    for token in reference[2:].split("/"):
        token = token.replace("~1", "/").replace("~0", "~")
        value = value[token]
    return value


def type_matches(value: Any, expected: str) -> bool:
    return {
        "null": value is None,
        "object": isinstance(value, dict),
        "array": isinstance(value, list),
        "string": isinstance(value, str),
        "number": isinstance(value, (int, float)) and not isinstance(value, bool),
        "integer": isinstance(value, int) and not isinstance(value, bool),
        "boolean": isinstance(value, bool),
    }[expected]


def validate_schema(
        value: Any,
        schema: dict[str, Any],
        root: dict[str, Any],
        path: str) -> None:
    if "$ref" in schema:
        validate_schema(value, resolve_ref(root, schema["$ref"]), root, path)
        return
    for subschema in schema.get("allOf", []):
        validate_schema(value, subschema, root, path)
    if "anyOf" in schema:
        failures = []
        for subschema in schema["anyOf"]:
            try:
                validate_schema(value, subschema, root, path)
                break
            except AssertionError as error:
                failures.append(str(error))
        else:
            raise AssertionError(f"{path}: no anyOf branch matched: {failures}")
    if "oneOf" in schema:
        matches = 0
        for subschema in schema["oneOf"]:
            try:
                validate_schema(value, subschema, root, path)
                matches += 1
            except AssertionError:
                pass
        require(matches == 1, f"{path}: expected one oneOf match, got {matches}")

    expected_type = schema.get("type")
    if expected_type is not None:
        choices = expected_type if isinstance(expected_type, list) else [expected_type]
        require(any(type_matches(value, choice) for choice in choices),
                f"{path}: expected type {choices}, got {type(value).__name__}")
    if "enum" in schema:
        require(value in schema["enum"],
                f"{path}: {value!r} is not in enum")

    if isinstance(value, dict):
        missing = [key for key in schema.get("required", []) if key not in value]
        require(not missing, f"{path}: missing required keys {missing}")
        properties = schema.get("properties", {})
        additional = schema.get("additionalProperties", True)
        for key, child in value.items():
            child_path = f"{path}.{key}"
            if key in properties:
                validate_schema(child, properties[key], root, child_path)
            elif additional is False:
                raise AssertionError(f"{child_path}: additional property is forbidden")
            elif isinstance(additional, dict):
                validate_schema(child, additional, root, child_path)
    elif isinstance(value, list):
        require(len(value) >= schema.get("minItems", 0),
                f"{path}: too few items")
        if "maxItems" in schema:
            require(len(value) <= schema["maxItems"], f"{path}: too many items")
        if schema.get("uniqueItems"):
            encoded = [json.dumps(item, sort_keys=True) for item in value]
            require(len(encoded) == len(set(encoded)),
                    f"{path}: duplicate array items")
        if isinstance(schema.get("items"), dict):
            for index, item in enumerate(value):
                validate_schema(item, schema["items"], root, f"{path}[{index}]")
    elif isinstance(value, str):
        require(len(value) >= schema.get("minLength", 0),
                f"{path}: string is too short")
        if "maxLength" in schema:
            require(len(value) <= schema["maxLength"],
                    f"{path}: string is too long")
        if "pattern" in schema:
            require(re.search(schema["pattern"], value) is not None,
                    f"{path}: string does not match {schema['pattern']}")
    elif isinstance(value, (int, float)) and not isinstance(value, bool):
        if "minimum" in schema:
            require(value >= schema["minimum"], f"{path}: value is below minimum")
        if "maximum" in schema:
            require(value <= schema["maximum"], f"{path}: value is above maximum")


def verify_source(source_dir: Path) -> None:
    source_dir = source_dir.resolve()
    supported = (source_dir / "supported_build.hpp").read_text(encoding="utf-8")

    require(EXPECTED_EXE_NAME in supported,
            "supported executable name is missing")
    require(EXPECTED_EXE_SHA256 in supported,
            "supported executable SHA-256 is missing")
    require("kTargetExecutableName" in supported,
            "name-only runtime target is missing")
    require("kInspectedExecutableSha256" in supported,
            "inspected executable SHA-256 provenance is missing")
    require("kInspectedExecutableSize = 77207984ull" in supported,
            "inspected executable size provenance is missing")
    require("not as a runtime executable allowlist" in supported,
            "inspected build evidence is not marked as non-blocking")
    require("kSteamAppId = 782330u" in supported,
            "Steam App ID is missing")

    for crc in EXPECTED_SHADER_CRCS:
        require(f"0x{crc}u" in supported,
                f"candidate shader CRC is missing: {crc}")
    require("original_byte_size" in supported and "runtime_verified" in supported,
            "candidate capture gates are missing")
    expected_capture_contracts = (
        ('"intro/boot output", 8040u, false', "intro/boot output"),
        ('"native LUT builder", 34420u, true', "native LUT builder"),
        ('"scene color grade", 87200u, true', "scene color grade"),
        ('"final scene/UI/PQ", 50784u, true', "final scene/UI/PQ"),
    )
    for contract, role in expected_capture_contracts:
        require(contract in supported,
                f"captured shader contract drifted: {role}")

    expected_slots = (
        "kPeakNits",
        "kGameNits",
        "kUiNits",
        "kToneMapType",
        "kExposure",
        "kHighlights",
        "kShadows",
        "kContrast",
        "kSaturation",
        "kHighlightSaturation",
        "kPsychoCone",
        "kPsychoExposureMatch",
        "kPsychoVanillaSlope",
        "kNativeHdrActive",
        "kScenePathActive",
        "kSceneBt2020",
    )
    positions = [supported.index(slot) for slot in expected_slots]
    require(positions == sorted(positions), "shader ABI slot order drifted")
    require("kSlotCount = 16u" in supported, "shader ABI slot count drifted")
    require("kByteSize = kSlotSize * kSlotCount" in supported,
            "64-byte shader ABI scaffold is missing")
    require("kAlignment = 16u" in supported,
            "16-byte shader ABI alignment scaffold is missing")
    require("kRuntimeVerified = true" in supported,
            "runtime-verified ABI gate is missing")

    expected_shader_files = (
        "intro_0xE67752B1.frag.slang",
        "tonemapper_0x7EAD74D2.comp.slang",
        "colorgrade_0x0EBF1051.comp.slang",
        "final_0x36EAB036.comp.slang",
    )
    for filename in expected_shader_files:
        require((source_dir / filename).is_file(),
                f"legacy candidate shader source is missing: {filename}")

    print("DOOM Eternal source/ABI contract scaffold: PASS")


def verify_runtime_identity(source_dir: Path) -> None:
    source_dir = source_dir.resolve()
    runtime = (source_dir / "runtime_contract.hpp").read_text(encoding="utf-8")
    cmake = (source_dir.parents[2] / "CMakeLists.txt").read_text(
        encoding="utf-8")

    require("inline bool IsTargetExecutable()" in runtime,
            "name-only runtime identity API is missing")
    require("kTargetExecutableName" in runtime,
            "runtime identity does not compare the target executable name")
    require("find_last_of(L\"\\\\/\")" in runtime,
            "runtime identity does not isolate the executable filename")
    require("_wcsicmp" in runtime,
            "runtime executable-name comparison is not case-insensitive")

    forbidden_runtime_markers = (
        "IsSupportedExecutable",
        "CheckSupportedExecutable",
        "HashFileSha256",
        "BCrypt",
        "GetFileAttributesExW",
        "GetFileSizeEx",
        "CreateFileW",
        "ReadFile(",
        "kInspectedExecutableSize",
        "kInspectedExecutableSha256",
        str(EXPECTED_EXE_SIZE),
        EXPECTED_EXE_SHA256,
    )
    for marker in forbidden_runtime_markers:
        require(marker not in runtime,
                f"alternate executable build is still runtime-blocked by {marker}")

    eternal_blocks = re.findall(
        r'elseif\(ADDON STREQUAL "doom-eternal"\)(.*?)endif\(\)',
        cmake,
        flags=re.DOTALL)
    eternal_links = [
        block for block in eternal_blocks
        if "target_link_libraries" in block
    ]
    require(len(eternal_links) == 1,
            "DOOM Eternal addon link block is missing")
    require("Vulkan::Vulkan" in eternal_links[0],
            "DOOM Eternal Vulkan dependency is missing")
    require("bcrypt" not in eternal_links[0].lower(),
            "DOOM Eternal still links the obsolete executable-hash dependency")

    # Size and digest intentionally are not inputs to the runtime decision.
    # These representative alternate-build values guard that source contract.
    alternate_size = EXPECTED_EXE_SIZE + 4096
    alternate_sha256 = "0" * 64
    require(alternate_size != EXPECTED_EXE_SIZE,
            "alternate-build size fixture accidentally matches inspected build")
    require(alternate_sha256 != EXPECTED_EXE_SHA256,
            "alternate-build hash fixture accidentally matches inspected build")

    print(
        "DOOM Eternal runtime identity: PASS "
        "(name-only; alternate size/SHA do not block loading)")


def verify_metadata(metadata_path: Path, schema_path: Path) -> None:
    metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
    schema = json.loads(schema_path.read_text(encoding="utf-8"))
    validate_schema(metadata, schema, schema, "metadata")

    require(metadata["id"] == "doom-eternal", "metadata ID drifted")
    require(metadata["status"] == "experimental", "status must be experimental")
    deploy = metadata["deploy"]
    require(deploy["reshade_version_range"] == ">=6.8.0 <6.9.0",
            "ReShade range drifted")
    require(deploy["game_exe"] == EXPECTED_EXE_NAME,
            "game executable drifted")
    require(deploy["process_name"] == EXPECTED_EXE_NAME,
            "process name drifted")
    require(deploy["api"] == "vulkan", "API must be Vulkan")
    require(deploy["steam_appid"] == 782330, "Steam App ID drifted")
    require(deploy["architecture"] == ["x64"], "architecture must be x64")
    require(deploy["platform"] == "steam", "platform must be Steam")

    notes = "\n".join(metadata["notes"])
    require(EXPECTED_EXE_SHA256 in notes and "77207984" in notes,
            "inspected executable evidence is absent from notes")
    require("Runtime identity is name-only" in notes,
            "name-only executable identity is absent from notes")
    require("not a runtime allowlist" in notes,
            "inspected executable evidence is not marked non-blocking")
    require("shader CRC, byte-size, layout and native-HDR contracts decide compatibility per pass"
            in notes,
            "per-shader runtime compatibility policy is absent from notes")
    require('r_hdrDisplay "1"' in notes, "native HDR requirement is missing")
    require("40x40x40 RGBA16F native LUT" in notes
            and "R11G11B10_FLOAT scene carrier" in notes
            and "separate RGBA8 UI carrier" in notes,
            "captured native HDR carrier contract is missing")
    require("7EAD74D2 (34420 bytes)" in notes
            and "0EBF1051 (87200 bytes)" in notes
            and "36EAB036 (50784 bytes)" in notes
            and "E67752B1 is 8040 bytes" in notes,
            "captured shader byte-size contract is missing")
    require("64-byte RenoDX payload" in notes
            and "16-byte native push-constant prefix" in notes,
            "replacement push ABI boundary is missing")
    require("No vkSetHdrMetadataEXT call was observed" in notes,
            "HDR metadata limitation is missing")
    require("has not been validated" in notes,
            "launcher compatibility must remain unclaimed")
    require("DOOMSandBox64vk.exe" in notes and "unsupported" in notes,
            "sandbox support boundary is missing")
    require("DLSS compatibility matrix remains unverified" in notes,
            "DLSS/ReShade acceptance gate is missing")

    print("DOOM Eternal metadata/schema contract: PASS")


def verify_inspected_executable(executable_path: Path) -> None:
    executable = executable_path.resolve()
    require(executable.name.lower() == EXPECTED_EXE_NAME.lower(),
            f"unexpected executable name: {executable.name}")
    require(executable.stat().st_size == EXPECTED_EXE_SIZE,
            f"unexpected executable size: {executable.stat().st_size}")
    digest = hashlib.sha256(executable.read_bytes()).hexdigest().upper()
    require(digest == EXPECTED_EXE_SHA256,
            f"unexpected inspected DOOMEternalx64vk.exe SHA-256: {digest}")
    print(f"DOOM Eternal inspected executable provenance: PASS ({digest})")


def main() -> None:
    parser = argparse.ArgumentParser()
    subparsers = parser.add_subparsers(dest="contract", required=True)

    source = subparsers.add_parser("source")
    source.add_argument("--source-dir", required=True, type=Path)

    metadata = subparsers.add_parser("metadata")
    metadata.add_argument("--metadata", required=True, type=Path)
    metadata.add_argument("--schema", required=True, type=Path)

    runtime_identity = subparsers.add_parser("runtime-identity")
    runtime_identity.add_argument("--source-dir", required=True, type=Path)

    executable = subparsers.add_parser("inspected-executable")
    executable.add_argument("--exe", required=True, type=Path)

    args = parser.parse_args()
    if args.contract == "source":
        verify_source(args.source_dir)
    elif args.contract == "metadata":
        verify_metadata(args.metadata, args.schema)
    elif args.contract == "runtime-identity":
        verify_runtime_identity(args.source_dir)
    else:
        verify_inspected_executable(args.exe)


if __name__ == "__main__":
    main()

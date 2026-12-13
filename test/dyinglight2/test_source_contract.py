#!/usr/bin/env python3

from __future__ import annotations

import argparse
import hashlib
import re
from pathlib import Path


P30_ORIGINAL_SHA256 = (
    "01E075AB1E9FD79469E160FCD05F54277DE8B47C76CC3C4A425E4DAA7F164F58"
)
P30_ORIGINAL_NORMALIZED_SHA256 = (
    "5C20BD6A89A8281678553E302C9DAB23FDA185C325DA167E2292C7A34A2A0BAF"
)
TLOU_COMMIT = "4f0a278d"
TLOU_SHA256 = {
    "psychov_test24.hlsli":
        "FE71577D87665B76DB7E0DBCEC9B920530036A86B35715B2AEF24F52615CCFF1",
    "psychov_test25.hlsli":
        "3DFFEDCA8D6953A275574B1CC58D19C89C8F96CC38DF9BF7D48AADA1FE5D6A10",
    "psychov_test25_nrg.hlsli":
        "F6CB5AC90CF0BE7E2D79C05EAD73694FF7364B502FCBE359484B40405D9A1C7B",
}


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def read_text(path: Path) -> str:
    require(path.is_file(), f"required source file is missing: {path.name}")
    return path.read_text(encoding="utf-8")


def normalized_bytes(path: Path) -> bytes:
    require(path.is_file(), f"required provenance file is missing: {path.name}")
    return path.read_bytes().replace(b"\r\n", b"\n")


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()


def reconstruct_nrg_source(data: bytes) -> bytes:
    return data.replace(
        b"SRC_GAMES_DYINGLIGHT2_PSYCHOV_TEST25_NRG_HLSLI_",
        b"SRC_GAMES_DISHONORED2_TEST25_NRG_HLSLI_",
    )


def reconstruct_p30_source(data: bytes) -> bytes:
    reconstructed = data.replace(
        b'#include "../../shaders/color/rgb.hlsl"',
        b'#include "../../color/rgb.hlsl"',
        1,
    )
    return reconstructed[:-1] if reconstructed.endswith(b"\n") else reconstructed


def extract_function(source: str, name: str) -> str:
    match = re.search(
        rf"\b(?:void|bool|auto|DWORD|float|float3|float4|ResolvedFinalInput)"
        rf"(?:\s+WINAPI)?\s+"
        rf"{re.escape(name)}\s*\(",
        source,
    )
    require(match is not None, f"function is missing: {name}")
    brace = source.find("{", match.end())
    require(brace >= 0, f"function body is missing: {name}")
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[brace:index + 1]
    raise AssertionError(f"unterminated function body: {name}")


def extract_setting_block(source: str, key: str) -> str:
    marker = re.search(rf'\.key\s*=\s*"{re.escape(key)}"', source)
    require(marker is not None, f"setting is missing: {key}")
    brace = source.rfind("{", 0, marker.start())
    require(brace >= 0, f"setting initializer is malformed: {key}")
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[brace:index + 1]
    raise AssertionError(f"unterminated setting initializer: {key}")


def require_default(source: str, key: str, *expected: str) -> None:
    block = extract_setting_block(source, key)
    choices = "|".join(re.escape(value) for value in expected)
    require(
        re.search(
            rf"\.default_value\s*=\s*(?:{choices})",
            block,
        ) is not None,
        f"{key} default must remain one of {expected}",
    )


def expand_called_contracts(source: str, block: str, prefixes: str) -> str:
    expanded = [block]
    seen: set[str] = set()
    for helper in re.findall(
        rf"\b((?:{prefixes})[A-Za-z_]\w*)\s*\(",
        block,
    ):
        if helper in seen:
            continue
        seen.add(helper)
        if re.search(
            rf"\b(?:void|bool|auto|DWORD|float|float3|float4)"
            rf"(?:\s+WINAPI)?\s+{re.escape(helper)}\s*\(",
            source,
        ) is not None:
            expanded.append(extract_function(source, helper))
    return "\n".join(expanded)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--source-dir", required=True, type=Path)
    args = parser.parse_args()
    source_dir = args.source_dir.resolve()
    repository_root = source_dir.parents[2]

    addon = read_text(source_dir / "addon.cpp")
    shared = read_text(source_dir / "shared.h")
    common = read_text(source_dir / "tonemapper_common.hlsli")
    tonemapper_reference = read_text(
        source_dir / "tonemapper_reference.hlsli"
    )
    color_volume = read_text(source_dir / "color_volume.hlsli")
    wide_gamut = read_text(source_dir / "wide_gamut_common.hlsli")
    output_state = read_text(source_dir / "output_state.hpp")
    output_bridge = read_text(source_dir / "output_bridge.hlsli")
    supported = read_text(source_dir / "supported_build.hpp")
    tonemap_math_harness = read_text(
        repository_root / "test/dyinglight2/shaders/tonemap_math.hlsl"
    )
    tonemap_test_cmake = read_text(
        repository_root / "test/dyinglight2/CMakeLists.txt"
    )

    require(
        "DYINGLIGHT2_MAPPER_BRIDGE_ONLY" in tonemap_math_harness
        and '#include "../../../src/games/dyinglight2/tonemapper_common.hlsli"'
        in tonemap_math_harness
        and "DyingLight2ToneMapScene" in tonemap_math_harness,
        "the D3D12 mapper harness must execute the shipping game-local bridge",
    )
    for duplicated_mapper_math in (
        "psychotm_test17(",
        "psychotm_test22(",
        "psychotm_test24(",
        "psychotm_test25(",
        "psychotm_test30(",
        "renodrt::Config",
        "BoundPsychoV",
    ):
        require(
            duplicated_mapper_math not in tonemap_math_harness,
            "the mapper harness must not duplicate production math: "
            f"{duplicated_mapper_math}",
        )
    require(
        re.search(
            r"set\(DYINGLIGHT2_MATH_MODES\s+vanilla\s+psychov17\s+"
            r"psychov22\s+psychov24\s+psychov25\s+psychov30\s+renodrt\)",
            tonemap_test_cmake,
        ) is not None,
        "the production mapper harness must compile stable IDs 0 through 6",
    )
    require(
        "has_current_reference_marker" in common
        and "const bool has_valid_psychov_reference = has_current_reference_marker;"
        in common
        and re.search(
            r"DYINGLIGHT2_COMPILED_TONE_MAP_TYPE\s*>=\s*1\s*&&\s*"
            r"DYINGLIGHT2_COMPILED_TONE_MAP_TYPE\s*<=\s*6",
            common,
        ) is not None,
        "every custom mapper, including RenoDRT, must require the current-frame "
        "pre-tone marker",
    )

    expected_modes = [
        ("DYINGLIGHT2_TONEMAP_VANILLA", "0.f", "Vanilla"),
        ("DYINGLIGHT2_TONEMAP_PSYCHOV_17", "1.f", "PsychoV-17"),
        ("DYINGLIGHT2_TONEMAP_PSYCHOV_22", "2.f", "PsychoV-22"),
        ("DYINGLIGHT2_TONEMAP_PSYCHOV_24", "3.f", "PsychoV-24"),
        ("DYINGLIGHT2_TONEMAP_PSYCHOV_25", "4.f", "PsychoV-25"),
        ("DYINGLIGHT2_TONEMAP_PSYCHOV_30", "5.f", "PsychoV-30"),
        ("DYINGLIGHT2_TONEMAP_RENO_DRT", "6.f", "RenoDRT"),
    ]
    for symbol, value, label in expected_modes:
        require(
            re.search(rf"#define\s+{symbol}\s+{re.escape(value)}", shared)
            is not None,
            f"stable tone-map ID missing for {symbol}",
        )
        if label == "Vanilla":
            require(
                re.search(r'"(?:Dying Light 2 )?Vanilla"', addon) is not None,
                "tone-map label missing: Vanilla",
            )
        else:
            require(f'"{label}"' in addon, f"tone-map label missing: {label}")
    require_default(
        addon,
        "ToneMapType",
        "6.f",
        "DYINGLIGHT2_TONEMAP_RENO_DRT",
    )
    labels_block = re.search(
        r"\.labels\s*=\s*\{([\s\S]*?)\}",
        extract_setting_block(addon, "ToneMapType"),
    )
    require(labels_block is not None, "tone-map label list is missing")
    actual_labels = re.findall(r'"([^"]+)"', labels_block.group(1))
    require(
        actual_labels
        in (
            [
                "Vanilla", "PsychoV-17", "PsychoV-22", "PsychoV-24",
                "PsychoV-25", "PsychoV-30", "RenoDRT",
            ],
            [
                "Dying Light 2 Vanilla", "PsychoV-17", "PsychoV-22",
                "PsychoV-24", "PsychoV-25", "PsychoV-30", "RenoDRT",
            ],
        ),
        "tone-map labels/order drifted from stable IDs 0..6",
    )

    expected_members = [
        "peak_white_nits", "diffuse_white_nits", "graphics_white_nits",
        "swap_chain_output_preset", "tone_map_type", "tone_map_exposure",
        "tone_map_highlights", "tone_map_shadows", "tone_map_contrast",
        "tone_map_saturation", "tone_map_highlight_saturation",
        "psychov_cone_response", "psychov_exposure_match",
        "psychov_vanilla_slope", "lut_strength", "lut_scaling",
        "color_volume_mode", "color_volume_strength",
        "wide_pipeline_mode", "wide_scene_valid",
    ]
    struct = re.search(
        r"struct\s+alignas\(16\)\s+ShaderInjectData\s*\{([\s\S]*?)\};",
        shared,
    )
    require(struct is not None, "aligned ShaderInjectData declaration is missing")
    members = re.findall(r"\bfloat\s+(\w+)\s*;", struct.group(1))
    require(members == expected_members, "80-byte ShaderInjectData field order drifted")
    require("static_assert(sizeof(ShaderInjectData) == 80u)" in shared,
            "80-byte C++ ABI assertion is missing")
    require("static_assert(alignof(ShaderInjectData) == 16u)" in shared,
            "16-byte C++ ABI alignment assertion is missing")
    for offset, member in enumerate(expected_members):
        require(
            re.search(
                rf"static_assert\(offsetof\(ShaderInjectData,\s*{member}\)\s*==\s*"
                rf"{offset * 4}u\)",
                shared,
            ) is not None,
            f"ShaderInjectData offset assertion drifted for {member}",
        )
    require(
        re.search(
            r"cbuffer\s+shader_injection\s*:\s*register\(b13,\s*space50\)\s*\{"
            r"[\s\S]*?ShaderInjectData\s+shader_injection\s*:\s*packoffset\(c0\)",
            shared,
        ) is not None,
        "D3D12 b13/space50 injection transport is missing",
    )
    require(
        re.search(
            r"#define\s+RENODX_COLOR_VOLUME_MODE\s+"
            r"shader_injection\.color_volume_mode",
            shared,
        ) is not None
        and re.search(
            r"#define\s+RENODX_COLOR_VOLUME_STRENGTH\s+"
            r"shader_injection\.color_volume_strength",
            shared,
        ) is not None,
        "the 80-byte shader ABI must expose both HDR color-volume controls",
    )
    require(
        "RENODX_WIDE_PIPELINE_MODE" in shared
        and "shader_injection.wide_pipeline_mode" in shared
        and "RENODX_WIDE_SCENE_VALID" in shared
        and "shader_injection.wide_scene_valid" in shared,
        "the preserved 80-byte ABI must expose wide-pipeline mode and validity",
    )
    require(
        re.search(
            r"ShaderInjectData\s+shader_injection\s*=\s*\{[\s\S]*?"
            r"\.color_volume_mode\s*=\s*"
            r"(?:0(?:\.0*)?f?|[A-Za-z_]\w*(?:Off|OFF)\w*)"
            r"[\s\S]*?"
            r"\.color_volume_strength\s*=\s*0(?:\.0*)?f?"
            r"[\s\S]*?\.wide_pipeline_mode\s*=\s*"
            r"DYINGLIGHT2_WIDE_PIPELINE_COMPATIBILITY"
            r"[\s\S]*?\.wide_scene_valid\s*=\s*0(?:\.0*)?f?",
            addon,
        ) is not None,
        "neutral runtime defaults must disable gamut expansion and keep the "
        "unproven wide pipeline fail-closed",
    )

    carrier_contracts = [
        r"#define\s+RENODX_GAMMA_CORRECTION\s+GAMMA_CORRECTION_NONE",
        r"#define\s+RENODX_INTERMEDIATE_SCALING\s+"
        r"\(100\.f\s*/\s*RENODX_GRAPHICS_WHITE_NITS\)",
        r"#define\s+RENODX_INTERMEDIATE_ENCODING\s+ENCODING_SRGB",
        r"#define\s+RENODX_INTERMEDIATE_COLOR_SPACE\s+"
        r"color::convert::COLOR_SPACE_BT709",
        r"#define\s+RENODX_SWAP_CHAIN_DECODING\s+ENCODING_SRGB",
        r"#define\s+RENODX_SWAP_CHAIN_DECODING_COLOR_SPACE\s+"
        r"color::convert::COLOR_SPACE_BT709",
    ]
    for contract in carrier_contracts:
        require(re.search(contract, shared) is not None,
                f"native sRGB UI carrier contract is missing: {contract}")

    wrappers = {
        "dyinglight2_tonemap_vanilla.ps_5_1.hlsl": 0,
        "dyinglight2_tonemap_psychov17.ps_5_1.hlsl": 1,
        "dyinglight2_tonemap_psychov22.ps_5_1.hlsl": 2,
        "dyinglight2_tonemap_psychov24.ps_5_1.hlsl": 3,
        "dyinglight2_tonemap_psychov25.ps_5_1.hlsl": 4,
        "dyinglight2_tonemap_psychov30.ps_5_1.hlsl": 5,
        "dyinglight2_tonemap_renodrt.ps_5_1.hlsl": 6,
    }
    for filename, mode in wrappers.items():
        wrapper = read_text(source_dir / filename)
        require(
            re.search(
                rf"#define\s+DYINGLIGHT2_COMPILED_TONE_MAP_TYPE\s+{mode}\b",
                wrapper,
            ) is not None,
            f"compile-time mapper ID drifted in {filename}",
        )
        require(
            re.search(r"#define\s+DYINGLIGHT2_USE_PRE_TONE_CLONE\s+1\b", wrapper)
            is not None,
            f"shipping mapper does not sample the proven float carrier: {filename}",
        )
        require('#include "./tonemapper_common.hlsli"' in wrapper,
                f"shared tone-map include missing in {filename}")
    require(
        not list(source_dir.glob("*.ps_5_x.hlsl"))
        and not list(source_dir.glob("*.vs_5_x.hlsl")),
        "D3D12 production shaders must use exact SM 5.1 targets, not ps/vs_5_x",
    )

    for mode in (
        "vanilla", "psychov17", "psychov22", "psychov24", "psychov25",
        "psychov30", "renodrt",
    ):
        require(
            f"__dyinglight2_tonemap_{mode}" in addon,
            f"embedded bytecode is not wired for the {mode} variant",
        )

    require('#include "../../shaders/tonemap/psychov/test17.hlsl"' in common,
            "PsychoV-17 must use the shared RenoDX implementation")
    require('#include "../../shaders/tonemap/psychov/test22.hlsl"' in common,
            "PsychoV-22 must use the shared RenoDX implementation")
    for filename in ("psychov_test24.hlsli", "psychov_test25.hlsli"):
        require(f'#include "./{filename}"' in common,
                f"game-local mapper include is missing: {filename}")
        require(
            sha256(normalized_bytes(source_dir / filename)) == TLOU_SHA256[filename],
            f"{filename} no longer matches pinned source commit {TLOU_COMMIT}",
        )
    require('#include "./psychov_test30.hlsli"' in common,
            "game-local PsychoV-30 include is missing")

    nrg = normalized_bytes(source_dir / "psychov_test25_nrg.hlsli")
    require(
        sha256(reconstruct_nrg_source(nrg))
        == TLOU_SHA256["psychov_test25_nrg.hlsli"],
        "P25 NRG changed beyond the approved Dying Light 2 include-guard rename",
    )
    require(b"DISHONORED2" not in nrg and b"DYINGLIGHT2" in nrg,
            "P25 NRG include guard was not corrected game-locally")

    p30 = normalized_bytes(source_dir / "psychov_test30.hlsli")
    require(
        sha256(reconstruct_p30_source(p30)) == P30_ORIGINAL_NORMALIZED_SHA256,
        "PsychoV-30 changed beyond the approved game-local include path",
    )
    require(b"SPDX-License-Identifier: MIT" in p30,
            "PsychoV-30 MIT license notice is missing")
    require(
        P30_ORIGINAL_SHA256 in (supported + common),
        "PsychoV-30 supplied raw-source SHA-256 is not recorded",
    )
    require(
        re.search(
            r"psychotm_test30\([\s\S]*?\n\s*0(?:\.0*)?f?\s*\);",
            common,
        ) is not None,
        "PsychoV-30 auto-compression must remain an explicit zero argument",
    )

    renodrt_contracts = [
        r"config\s*=\s*renodx::tonemap::renodrt::config::Create\(\)",
        r"config\.nits_peak\s*=\s*RENODX_PEAK_WHITE_NITS\s*;",
        r"config\.mid_gray_value\s*=\s*(?:0?\.18f?|"
        r"DYINGLIGHT2_REFERENCE_GRAY)\s*;",
        r"config\.mid_gray_nits\s*=\s*(?:0?\.18f?|"
        r"DYINGLIGHT2_REFERENCE_GRAY)\s*\*\s*"
        r"RENODX_DIFFUSE_WHITE_NITS\s*;",
        r"config\.exposure\s*=\s*RENODX_TONE_MAP_EXPOSURE\s*;",
        r"config\.highlights\s*=\s*RENODX_TONE_MAP_HIGHLIGHTS\s*;",
        r"config\.shadows\s*=\s*RENODX_TONE_MAP_SHADOWS\s*;",
        r"config\.contrast\s*=\s*RENODX_TONE_MAP_CONTRAST\s*;",
        r"config\.saturation\s*=\s*RENODX_TONE_MAP_SATURATION\s*;",
        r"config\.dechroma\s*=\s*0(?:\.0*)?f?\s*;",
        r"config\.blowout\s*=\s*-\s*\(\s*"
        r"RENODX_TONE_MAP_HIGHLIGHT_SATURATION\s*-\s*1(?:\.0*)?f?\s*\)\s*;",
        r"config\.flare\s*=\s*0(?:\.0*)?f?\s*;",
        r"config\.hue_correction_strength\s*=\s*1(?:\.0*)?f?\s*;",
        r"config\.tone_map_method\s*=\s*renodx::tonemap::renodrt::config::"
        r"tone_map_method::DANIELE\s*;",
        r"config\.working_color_space\s*=\s*"
        r"renodx::color::convert::COLOR_SPACE_BT709\s*;",
        r"config\.clamp_color_space\s*=\s*"
        r"renodx::color::convert::COLOR_SPACE_BT2020\s*;",
        r"config\.clamp_peak\s*=\s*"
        r"renodx::color::convert::COLOR_SPACE_BT2020\s*;",
        r"config\.scaling_method\s*=\s*renodx::tonemap::renodrt::config::"
        r"scaling_method::LUMINANCE\s*;",
        r"renodx::tonemap::renodrt::BT709\s*\(",
    ]
    for contract in renodrt_contracts:
        require(re.search(contract, common) is not None,
                f"DOOM-parity RenoDRT configuration drifted: {contract}")
    require(
        re.search(
            r"return\s+renodx::tonemap::renodrt::BT709\s*\(",
            common,
        ) is not None
        and re.search(
            r"return\s+max\s*\(\s*"
            r"renodx::tonemap::renodrt::BT709",
            common,
        ) is None,
        "RenoDRT must retain its signed BT.709 representation after physical "
        "BT.2020 gamut/peak limiting",
    )
    require(
        "#if DYINGLIGHT2_COMPILED_TONE_MAP_TYPE != 3" in common
        and re.search(
            r"psychotm_test24\([\s\S]*?"
            r"RENODX_TONE_MAP_HIGHLIGHT_SATURATION",
            common,
        ) is not None,
        "P24 must consume Highlight Saturation internally while the common "
        "post-map adjustment skips that variant",
    )
    require(
        re.search(
            r"UpgradeToneMap\s*\(\s*untonemapped\s*,\s*neutral_sdr\s*,\s*"
            r"graded_sdr\s*,\s*saturate\(RENODX_LUT_SCALING\)\s*,\s*"
            r"0(?:\.0*)?f?\s*\)",
            common,
        ) is not None,
        "custom mappers must reconstruct the graded high-range signal from the "
        "neutral SDR proxy",
    )
    require(
        re.search(
            r"#if\s+DYINGLIGHT2_COMPILED_TONE_MAP_TYPE\s*==\s*0[\s\S]*?"
            r"neutral_sdr\s*=\s*native_clipped\s*;[\s\S]*?#else[\s\S]*?"
            r"NeutralSDR\s*\(\s*untonemapped\s*\)",
            common,
        ) is not None,
        "native hard clip may be the neutral reference only for Vanilla or the "
        "invalid-injection fallback",
    )
    require(
        re.search(
            r"if\s*\(\s*!has_valid_injection\s*\)\s*return\s*;",
            common,
        ) is not None,
        "an invalid frame-current reference must return the byte-faithful native result",
    )

    tone_scene = extract_function(common, "DyingLight2ToneMapScene")
    tone_main = extract_function(common, "main")
    require(
        "DyingLight2HasValidInjection" not in shared
        and "DyingLight2HasValidInjection" not in tone_main
        and "const bool has_valid_injection = has_valid_psychov_reference"
        in tone_main,
        "per-pixel injection validation must stay on the C++ replacement gate; "
        "the tone shader only validates its frame-current GPU sideband",
    )
    require(
        '#include "./color_volume.hlsli"' in common,
        "the production tone path must include the game-local color-volume helper",
    )
    for wide_contract in (
        "DyingLight2LinearBt2020FromBt709",
        "DyingLight2LinearBt709FromBt2020",
        "DyingLight2Bt2020Luminance",
        "DyingLight2BoundPhysicalBt2020",
        "DyingLight2SanitizeLinearColor",
    ):
        require(
            wide_contract in wide_gamut,
            f"wide-gamut color contract is missing: {wide_contract}",
        )
    color_volume_function_names = re.findall(
        r"\b(?:float3|float4|void)\s+(DyingLight2\w*ColorVolume\w*)\s*\(",
        color_volume,
        re.IGNORECASE,
    )
    require(
        color_volume_function_names,
        "HDR color-volume behavior must live in an explicit game-local helper",
    )
    color_volume_contract = tone_main + "\n" + "\n".join(
        extract_function(color_volume, name) for name in color_volume_function_names
    )
    require(
        "RENODX_COLOR_VOLUME_MODE" in color_volume_contract
        and "RENODX_COLOR_VOLUME_STRENGTH" in color_volume_contract,
        "HDR color-volume logic must consume both ABI controls",
    )
    require(
        "RENODX_SWAP_CHAIN_OUTPUT_PRESET" in color_volume_contract
        and re.search(
            r"output_preset\s*<\s*0\.5f?",
            color_volume_contract,
        ) is not None,
        "wide color volume must be gated to HDR output instead of affecting SDR",
    )
    require(
        re.search(
            r"tone_map_type\s*<\s*0\.5f?",
            color_volume_contract,
        ) is not None,
        "Vanilla mode must be an exact color-volume pass-through",
    )
    color_volume_call = re.search(
        r"DyingLight2\w*ColorVolume\w*\s*\(",
        tone_main,
        re.IGNORECASE,
    )
    require(
        color_volume_call is not None
        and tone_main.find("if (!has_valid_injection) return;")
        < color_volume_call.start()
        < tone_main.find("RenderIntermediatePass"),
        "color-volume expansion must run only after valid scene tone mapping and "
        "before carrier encoding",
    )
    require(
        re.search(
            r"DyingLight2\w*ColorVolume\w*\s*\(\s*o0\.xyz\s*,\s*"
            r"RENODX_SWAP_CHAIN_OUTPUT_PRESET\s*,\s*"
            r"DYINGLIGHT2_COMPILED_TONE_MAP_TYPE\s*,",
            tone_main,
            re.IGNORECASE,
        ) is not None,
        "each precompiled mapper must pass its compile-time ID to color-volume "
        "handling so Vanilla eliminates the WCG hot path",
    )
    early_pass_through = color_volume_contract.find("return signed_bt709;")
    require(
        early_pass_through >= 0
        and early_pass_through < color_volume_contract.find("ZeroNaN"),
        "Off, SDR, Vanilla, and invalid color-volume paths must return before "
        "sanitizing or changing the native scene signal",
    )
    require(
        "renodx::color::y::from::BT709(finite_bt709)" in color_volume_contract
        and not re.search(
            r"signal_relative\s*=\s*max\s*\(\s*positive_bt709",
            color_volume_contract,
        ),
        "color-volume luminance gates must use CIE Y rather than max-channel "
        "brightness",
    )

    supported_digits = supported.replace("'", "")
    require("24811796" in supported_digits and "1.29.2" in supported,
            "tested Steam/game build identity must remain informational")
    require(
        re.search(r"kToneMapShaderCrc\s*=\s*0xDDFB51E2", supported)
        is not None,
        "current tone-map shader CRC is missing",
    )
    rational_exposure_bridge = read_text(
        source_dir / "0x2378686B.ps_5_1.hlsl"
    )
    require(
        re.search(r"kRationalExposureShaderCrc\s*=\s*0x2378686B", supported)
        is not None
        and "DyingLight2BuildRationalExposureReference"
        in rational_exposure_bridge,
        "the alternate rational pre-tone writer must transport its dynamic "
        "reference instead of being classified as loading/UI",
    )
    require(
        re.search(r"kFilmicExposureShaderCrc\s*=\s*0x3E36DA5B", supported)
        is not None,
        "current filmic exposure/SDR-curve shader CRC is missing",
    )
    require(
        re.search(r"kLensFlareShaderCrc\s*=\s*0x43BA757D", supported)
        is not None,
        "the native lens-flare pass diagnostic identity is missing",
    )
    for removed_executable_identity_symbol in (
        "kExecutableName",
        "kExecutableVersion",
        "kExecutableSize",
        "ValidationResult",
        "Validate(",
        "_wcsicmp",
        "file_size(",
        "kExecutableSha256",
        "HashFileSha256",
        "class Sha256",
        "actual_sha256",
        "ReadFile(",
    ):
        require(
            removed_executable_identity_symbol not in supported,
            "executable identity validation code remains: "
            f"{removed_executable_identity_symbol}",
        )
    require(
        "kExecutableValidationWarning" in supported
        and "executable identity validation is disabled" in supported
        and "targets Steam build 24811796" in supported
        and "supported_build::kExecutableValidationWarning" in addon
        and '.key = "BuildStatus"' in addon
        and ".label = build_status" in addon,
        "the addon must retain a visible warning after removing every "
        "executable identity gate",
    )
    attach_build_validation = extract_function(addon, "AttachAddon")
    require(
        "supported_build::Validate" not in attach_build_validation
        and "GetFileVersion(" not in attach_build_validation
        and "build_supported" not in addon
        and "RenoDX renderer disabled: unsupported executable" not in addon
        and "reshade::log::level::warning" in attach_build_validation
        and "build_status.c_str()" in attach_build_validation,
        "the warning must remain sticky and logged without blocking renderer attach",
    )

    require("#define RENODX_MODS_SWAPCHAIN_VERSION 2" in addon,
            "Dying Light 2 must pin swapchain module ABI version 2")
    require("device_api::d3d12" in addon,
            "D3D12 device gate is missing")
    require(
        re.search(
            r"code_by_device\s*\[\s*reshade::api::device_api::d3d11\s*\]",
            addon,
        ) is None
        and re.search(r"device_api::d3d11\s*,\s*__", addon) is None,
        "D3D11 bytecode registration is forbidden",
    )
    configure_modules = extract_function(addon, "ConfigureRendererModules")
    require(
        re.search(
            r"ignored_device_apis\s*=\s*\{[\s\S]*?device_api::d3d11",
            configure_modules,
        ) is not None,
        "D3D11 must be named in the ignored-device set",
    )
    require("use_resource_cloning_dx12_only = true" in addon,
            "resource cloning must be restricted to D3D12")
    require("renodx::utils::shader::use_replace_async = true" in configure_modules,
            "mapper variants require tracked asynchronous D3D12 PSO replacement")
    configure_framegen = extract_function(addon, "ConfigureFrameGenerationHooks")
    require("sl.interposer.dll" in configure_framegen
            and "nvngx_dlss.dll" in configure_framegen
            and "override_dlssg_set_options" in configure_framegen
            and "override_dlss_set_options" in configure_framegen
            and "hook_nvngx_dlss = false" in configure_framegen
            and "dlss_hook::Use(DLL_PROCESS_ATTACH)" in configure_framegen,
            "DLSS Frame Generation must receive RenoDX clone-tag redirection")
    dlssg_override = extract_function(addon, "OverrideDlssgOptions")
    require("DXGI_FORMAT_R10G10B10A2_UNORM" in dlssg_override
            and "DXGI_FORMAT_R16G16B16A16_FLOAT" in dlssg_override
            and "options.mode == sl::DLSSGMode::eOff" in dlssg_override
            and "options.colorBufferFormat == 0u" not in dlssg_override
            and "options.hudLessBufferFormat == 0u" not in dlssg_override,
            "DLSSG color/HUD-less formats must match the upgraded resources "
            "for active/default-format calls without replacing native UI")
    preserve_dlss = extract_function(addon, "PreserveDlssOptions")
    require("colorBuffersHDR" not in preserve_dlss
            and "useAutoExposure" not in preserve_dlss,
            "DLSS SR options must preserve the game's native exposure/HDR flags")
    framegen_worker = extract_function(addon, "WaitForStreamlineWorker")
    start_framegen_worker = extract_function(
        addon, "StartFrameGenerationHookWorker"
    )
    require("GetModuleHandleW" in framegen_worker
            and "ConfigureFrameGenerationHooks();" in framegen_worker
            and "CreateThread" in start_framegen_worker
            and "CloseHandle" in start_framegen_worker
            and "dlss_hook::Use(DLL_PROCESS_DETACH)" in addon,
            "the pinned add-on must install Streamline immediately after it is "
            "mapped, outside the loader lock, and detach it at process exit")
    pin_addon = extract_function(addon, "PinAddonModule")
    require("GET_MODULE_HANDLE_EX_FLAG_PIN" in pin_addon
            and "GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS" in pin_addon,
            "Streamline detours require the add-on module to remain resident")
    require("AddonInit" in addon and "AddonUninit" in addon
            and "if (!addon_pinned) DetachAddon(addon_module)" in addon
            and "reserved == nullptr && !addon_pinned" in addon,
            "auxiliary ReShade unload cycles must retain pinned Streamline "
            "callbacks, while process termination avoids teardown work under "
            "the loader lock")
    require(
        re.search(r"kPreToneRenderTargetViewCount\s*=\s*8u", addon)
        is not None
        and re.search(r"kPreToneShaderResourceViewCount\s*=\s*2u", addon)
        is not None
        and re.search(r"kPreToneUnorderedAccessViewCount\s*=\s*1u", addon)
        is not None
        and re.search(r"kGradedRenderTargetViewCount\s*=\s*6u", addon)
        is not None
        and re.search(r"kGradedShaderResourceViewCount\s*=\s*8u", addon)
        is not None
        and re.search(r"kGradedUnorderedAccessViewCount\s*=\s*1u", addon)
        is not None,
        "carrier classification must retain the captured 8/2/1 and 6/8/1 "
        "topologies",
    )
    require(
        addon.count(".use_resource_view_cloning = true") >= 2
        and addon.count(".usage = kCarrierUsage") >= 2
        and addon.count(".ignore_reset = true") >= 2
        and "Dying Light 2 pre-tone HDR carrier" in addon
        and "Dying Light 2 graded scene/UI HDR carrier" in addon,
        "the two pointer-stable clone targets must retain exact resource and "
        "semantic contracts",
    )
    require(
        "kInitialPreToneCarrierIndex" not in addon
        and "kReloadPreToneCarrierIndex" not in addon
        and "kResizePreToneCarrierIndex" not in addon
        and "kDlssgOffPreToneCarrierIndex" not in addon
        and "kEarlyStreamlinePreToneCarrierIndex" not in addon
        and "SetUpgradeInfos" not in addon,
        "carrier ownership must not regress to unstable creation ordinals or "
        "replace live clone-target storage",
    )
    topology_matcher = extract_function(addon, "GetCarrierResourceViewTopology")
    require(
        "r8g8b8a8_typeless" in topology_matcher
        and "primary_width" in topology_matcher
        and "primary_height" in topology_matcher
        and "depth_or_layers != 1u" in topology_matcher
        and "texture.levels != 1u" in topology_matcher
        and "texture.samples != 1u" in topology_matcher
        and "resource_desc.usage != kCarrierUsage" in topology_matcher
        and "render_target_count" in topology_matcher
        and "shader_resource_count" in topology_matcher
        and "unordered_access_count" in topology_matcher
        and "resource_usage::unordered_access" in topology_matcher
        and "unsupported_view_count" in topology_matcher,
        "the game-local classifier must combine the exact resource contract "
        "with the captured view topology",
    )
    full_texture_2d_view = extract_function(
        addon, "IsFullSingleSubresourceTexture2DView"
    )
    require(
        "level_count == 1u" in full_texture_2d_view
        and "level_count == UINT32_MAX" in full_texture_2d_view
        and "layer_count == 0u" in full_texture_2d_view
        and "layer_count == 1u" in full_texture_2d_view
        and "layer_count == UINT32_MAX" in full_texture_2d_view,
        "D3D12 non-array Texture2D full-view semantics must accept ignored layer "
        "count zero and all-mips/all-layers sentinels",
    )
    exact_carrier_view = extract_function(addon, "IsExactCarrierViewDesc")
    require(
        "IsFullSingleSubresourceTexture2DView" in exact_carrier_view
        and "resource_usage::unordered_access" in exact_carrier_view
        and "clone_desc->texture.level_count = 1u" in exact_carrier_view
        and "clone_desc->texture.layer_count = 1u" in exact_carrier_view,
        "original D3D12 view identity must retain raw descriptors while clone "
        "views are canonicalized to one mip and one layer",
    )
    require(
        addon.count("IsFullSingleSubresourceTexture2DView(") >= 4,
        "the semantic Texture2D full-view contract must be shared by commit, "
        "readiness, and exact carrier SRV selection",
    )
    init_carrier_view = extract_function(addon, "OnInitCarrierResourceView")
    process_carrier_candidates = extract_function(
        addon, "ProcessPendingCarrierCandidates"
    )
    carrier_transaction = extract_function(
        addon, "RunD3D12CarrierTransaction"
    )
    require(
        "IsHdrOutputReady" in init_carrier_view
        and "pre_tone_carrier_clone_target" in init_carrier_view
        and "graded_carrier_clone_target" in init_carrier_view
        and "unsupported_view_count == 0u" in init_carrier_view
        and "PrepareCarrierTransactionAtCompleteTopology" in init_carrier_view
        and "QueueCarrierCandidate" not in init_carrier_view
        and "CommitD3D12CarrierTransaction" not in init_carrier_view
        and "CommitD3D12CarrierTransaction" in process_carrier_candidates
        and process_carrier_candidates.find(
            "carrier_candidate_work_pending.load"
        ) < process_carrier_candidates.find("pending_carrier_candidates_mutex")
        and "candidate.stable_native_draw" in process_carrier_candidates
        and "IsPreparedCarrierReadyForCommit" in process_carrier_candidates
        and "topology_matches_target" in process_carrier_candidates
        and "complete_view_set" in process_carrier_candidates
        and "topology.unordered_access_count" in process_carrier_candidates
        and "kPreToneUnorderedAccessViewCount" in process_carrier_candidates
        and "kGradedUnorderedAccessViewCount" in process_carrier_candidates
        and "kPreToneUnorderedAccessViewCount" in init_carrier_view
        and "kGradedUnorderedAccessViewCount" in init_carrier_view
        and "captured_view_handles != live_view_handles"
        in process_carrier_candidates
        and "else if (candidate.stable_native_draw)"
        not in process_carrier_candidates
        and "UpdateResourceInfo" not in init_carrier_view
        and "UpdateResourceViewsCloneState" not in init_carrier_view,
        "the exact topology must prepare clones before its first barrier/draw; "
        "only a verified native-draw candidate may commit at Present",
    )
    has_carrier_transaction = extract_function(
        addon, "HasCarrierDescriptorTransaction"
    )
    require(
        "std::span<const std::uint64_t> live_view_handles" in addon
        and "transaction_view_handles != sorted_live_view_handles"
        in has_carrier_transaction
        and "descriptor_contracts_current" in has_carrier_transaction
        and "info.clone_enabled" in has_carrier_transaction
        and "topology.clonable_view_handles" in init_carrier_view,
        "a published current-build UAV topology must retain exact descriptor membership "
        "and revoke immediately when any live view is added, removed, or loses its clone",
    )
    require(
        "create_resource(" in carrier_transaction
        and "create_resource_view(" in carrier_transaction
        and "CreateDescriptorHeap" in carrier_transaction
        and "rtv_backup_heap" in carrier_transaction
        and "srv_uav_backup_heap" in carrier_transaction
        and "unordered_access_count" in carrier_transaction
        and "expected_unordered_access_count" in carrier_transaction
        and "shader_resource_count + unordered_access_count"
        in carrier_transaction
        and "return fail(\"unsupported-view-usage\")" in carrier_transaction
        and "CopyDescriptorsSimple" in carrier_transaction
        and "backup_handle" in carrier_transaction
        and "descriptor_slots_overwritten = true" in carrier_transaction
        and "committed->committed = true" in carrier_transaction
        and "D3D12_DESCRIPTOR_HEAP_TYPE_RTV" in carrier_transaction
        and "D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV"
        in carrier_transaction,
        "early preparation must stage all clones and back up every native RTV/SRV/UAV "
        "descriptor before a separately verified commit publishes the transaction",
    )
    process_candidates = extract_function(
        addon, "ProcessPendingCarrierCandidates"
    )
    queue_candidate = extract_function(addon, "QueueCarrierCandidate")
    require(
        "const char** failure_stage" in addon
        and "return fail(\"original-resource-state-contract\")"
        in carrier_transaction
        and "return fail(\"original-view-contract\")" in carrier_transaction
        and "return fail(precommit_failure)" in carrier_transaction
        and "precommit-original-view-set" in carrier_transaction
        and "precommit-clone-view-identity" in carrier_transaction
        and "&failure_stage" in process_candidates
        and "rejected_carrier_candidate_handles.push_back" in process_candidates
        and "retries for this resource are suppressed" in process_candidates
        and "rejected_carrier_candidate_handles" in queue_candidate,
        "carrier transaction failure must report one precise stage and suppress "
        "the same stable resource instead of revoking every Present",
    )
    require(
        "carrier_revoke_epoch.load" in carrier_transaction
        and carrier_transaction.count("IsCarrierTransactionCommitCurrent") >= 5
        and "IsDescriptorCommitTargetLive" in carrier_transaction
        and carrier_transaction.count("HasExactLiveOriginalCarrierViewSet") >= 3
        and "preoverwrite-original-view-set" in carrier_transaction
        and "postoverwrite-original-view-set" in carrier_transaction
        and "final-original-view-set" in carrier_transaction
        and "transaction_rejected" in carrier_transaction,
        "commit must re-check generation, revoke epoch, transaction state, and "
        "exact live RTV/SRV/UAV membership at every overwrite/publication boundary",
    )
    exact_live_view_set = extract_function(
        addon, "HasExactLiveOriginalCarrierViewSet"
    )
    require(
        "info.resource_view_handles" in exact_live_view_set
        and "GetResourceViewInfo" in exact_live_view_set
        and "!info.destroyed && !info.is_clone" in exact_live_view_set
        and "live_view_handles == sorted_expected_view_handles"
        in exact_live_view_set,
        "TOCTOU checks must compare the complete live original view set, including "
        "dynamic UAVs, without enumerating maps from inside publication callbacks",
    )
    init_carrier_activity = extract_function(
        addon, "OnInitCarrierResourceActivity"
    )
    prepare_carrier = extract_function(
        addon, "PrepareCarrierTransactionAtCompleteTopology"
    )
    mark_prepared_draw = extract_function(
        addon, "MarkPreparedCarrierNativeDraw"
    )
    carrier_activity_snapshot = extract_function(
        addon, "HasTrackedCarrierResource"
    )
    carrier_barrier = extract_function(addon, "OnCarrierBarrier")
    require(
        "initial_state = initial_state" in init_carrier_activity
        and "current_state = initial_state" in init_carrier_activity
        and "tainted_before_prepare" in prepare_carrier
        and "barrier_serial != 0u" in prepare_carrier
        and "activity->current_state != activity->initial_state" in prepare_carrier
        and "PrepareD3D12CarrierTransaction" in prepare_carrier
        and "resource_usage::render_target" in mark_prepared_draw
        and "prepared->verified = true" in mark_prepared_draw,
        "carrier clones must be prepared at their exact initial state before any "
        "barrier/draw and verified only at the native RTV draw",
    )
    require(
        "carrier_barrier_mirror_active" in carrier_barrier
        and "HasTrackedCarrierResource" in carrier_barrier
        and "carrier_resource_activity_sequence.load" in carrier_activity_snapshot
        and "carrier_resource_activity_handles[index].load"
        in carrier_activity_snapshot
        and "activity_count != 0u" in carrier_activity_snapshot
        and carrier_barrier.find("HasTrackedCarrierResource")
        < carrier_barrier.find("scoped_lock activity_lock")
        and "resource.handle == 0u" in carrier_barrier
        and "old_states[index]" in carrier_barrier
        and "new_states[index]" in carrier_barrier
        and "transaction->prepared" in carrier_barrier
        and "transaction->clone_resource" in carrier_barrier
        and "aliasing_barrier" in carrier_barrier
        and "!aliasing_barrier" in carrier_barrier
        and "command_list->barrier" in carrier_barrier
        and "carrier_barrier_revoke_pending.store" in carrier_barrier,
        "D3D12 barriers must mirror every prepared/committed carrier transition "
        "in the same command list without a false global recording-order check",
    )
    require(
        "addon_event::init_resource>(\n      OnInitCarrierResourceActivity)" in addon
        and "addon_event::barrier>(OnCarrierBarrier)" in addon
        and "unregister_event<reshade::addon_event::barrier>(OnCarrierBarrier)"
        in addon
        and "ConsumePendingFlag(\n      &carrier_barrier_revoke_pending)" in addon
        and "the committed carrier barrier state lost continuity" in addon,
        "barrier tracking must attach after resource tracking, detach cleanly, "
        "and retire a mismatched generation at the next safe Present boundary",
    )
    destroy_unpublished = extract_function(
        addon, "DestroyUnpublishedCarrierClones"
    )
    destroy_unpublished_view = extract_function(
        addon, "DestroyUnpublishedCarrierCloneView"
    )
    require(
        "UpdateResourceInfo" in destroy_unpublished
        and "info->destroyed = true" in destroy_unpublished
        and "DestroyUnpublishedCarrierCloneView" in destroy_unpublished
        and "UpdateResourceViewInfo" in destroy_unpublished_view
        and "info->destroyed = true" in destroy_unpublished_view
        and "destroy_resource_view" in destroy_unpublished_view,
        "manual API clone destruction must identity-guard and retire its manually "
        "inserted tracker entries because virtual API destroys emit no add-on events",
    )
    restore_transactions = extract_function(
        addon, "RestoreCarrierDescriptorTransactions"
    )
    require(
        "transaction->committed" in restore_transactions
        and "pending_carrier_descriptor_transactions.push_back"
        in restore_transactions
        and "operation_lock" in restore_transactions
        and "transaction->generation =" in restore_transactions
        and "restore_pending" not in addon,
        "only committed preserved transactions may be retagged, under their "
        "operation mutex; in-flight tokens must move to pending rollback",
    )
    transaction_lock = carrier_transaction.find(
        "carrier_descriptor_transactions_mutex"
    )
    rejected_cleanup = carrier_transaction.find(
        "DestroyUnpublishedCarrierClones(*committed)", transaction_lock
    )
    lock_scope_end = carrier_transaction.find("}\n  if (transaction_rejected)", transaction_lock)
    require(
        0 <= transaction_lock < lock_scope_end < rejected_cleanup,
        "stale staged clones must be extracted/rejected under the transaction "
        "mutex and destroyed only after releasing it",
    )
    backup_copy = carrier_transaction.find("descriptor.backup_handle")
    commit_copy = carrier_transaction.find(
        "{static_cast<SIZE_T>(descriptor.clone_handle)}", backup_copy
    )
    target_publication = carrier_transaction.find(
        "info->clone_target = clone_target", commit_copy
    )
    require(
        0 <= backup_copy < commit_copy < target_publication,
        "all native descriptors must be backed up before clone descriptors are "
        "committed and before clone_target publication",
    )
    require(
        "addon_event::init_resource_view" in addon
        and addon.find("mods::swapchain::Use(DLL_PROCESS_ATTACH")
        < addon.find("addon_event::init_resource_view"),
        "carrier view classification must run after RenoDX resource tracking",
    )
    init_swapchain = extract_function(addon, "OnInitSwapchain")
    require("desc.texture.width <= 1u" in init_swapchain
            and "desc.texture.height <= 1u" in init_swapchain,
            "the temporary Streamline 1x1 swapchain must not replace the scene "
            "carrier contract")
    require("SetUpgradeInfos" not in init_swapchain
            and "tracked_swapchain != swapchain" in init_swapchain
            and "primary_back_buffer_handles" in init_swapchain
            and "GetSwapchainBackBufferHandles" in init_swapchain
            and "primary_contract_changed" in init_swapchain
            and "ResetCarrierState" in init_swapchain,
            "only the stable primary swapchain may own a generation, while "
            "same-size flip-model recreation must retain scene carriers")
    present = extract_function(addon, "OnPresent")
    known_back_buffer = present.find("!IsPrimaryBackBufferHandle")
    full_back_buffer_scan = present.find(
        "GetSwapchainBackBufferHandles", known_back_buffer
    )
    require(
        "tracked_swapchain != swapchain" in present
        and "tracked_swapchain_native != swapchain->get_native()" in present
        and "primary_back_buffer_handles" in present
        and "GetSwapchainBackBufferHandles" in present
        and "IsSameBackBufferSet" in present
        and 0 <= known_back_buffer < full_back_buffer_scan
        and "ResetCarrierState" in present,
        "steady Present must trust the already validated flip-model set, while "
        "unknown backbuffers trigger the full format/dimension recapture",
    )
    apply_output = extract_function(addon, "ApplyOutputState")
    require("IsCarrierChainReady()" not in apply_output
            and "IsGradedOutputCarrierReady()" in apply_output
            and "final_output_path_latched.load" in apply_output
            and "requested_output_mode" in apply_output
            and "display_hdr_supported" in apply_output
            and "display_hdr_enabled" in apply_output
            and "final_blit_replaced_this_frame.exchange" in apply_output
            and "ResolveRenderedOutputPreset" in apply_output
            and "final_blit_output_preset_this_frame.store" not in apply_output
            and "rendered_output_preset" in apply_output
            and "rendered_color_space" in apply_output
            and "ChangeColorSpace" in apply_output
            and "if (!current_color_space.has_value())" in apply_output
            and "IsNativeColorSpaceSupportedCached" in apply_output
            and "signaled_output_preset_known" in apply_output
            and ".value_or(" not in apply_output
            and "output_state_dirty.store" in apply_output,
            "the exact final pass must keep UI/loading output in the selected "
            "mode and synchronize DXGI color space to the frame being presented")
    chain_ready = extract_function(addon, "IsCarrierChainReady")
    for chain_member in (
        "pre_tone_carrier_verified.load",
        "graded_carrier_verified.load",
        "pre_tone_resource_handle.load",
        "graded_resource_handle.load",
        "pre_tone_srv_clone_handle.load",
        "graded_srv_clone_handle.load",
        "pre_tone_srv_view_handle.load",
        "graded_srv_view_handle.load",
        "pre_tone_carrier_generation.load",
        "graded_carrier_generation.load",
    ):
        require(chain_member in chain_ready,
                f"full carrier readiness is missing {chain_member}")
    carrier_current = extract_function(addon, "IsCarrierResourceCurrent")
    require(
        "GetResourceInfo" in carrier_current
        and "GetResourceViewInfo" in carrier_current
        and "resource_handle" in carrier_current
        and "srv_view_handle" in carrier_current
        and "srv_clone_handle" in carrier_current
        and "carrier_generation != generation" in carrier_current
        and "clone_target == expected_target" in carrier_current
        and "resource_tag == expected_tag" in carrier_current,
        "a cached verified flag must be backed by the exact live resource, SRV, "
        "clone, tag, target, and generation",
    )
    verify_carrier = extract_function(addon, "VerifyCarrierRenderTarget")
    verified_fast_path = verify_carrier.find(
        "if (verified->load(std::memory_order_acquire)"
    )
    resource_view_lookup = verify_carrier.find("GetResourceFromView(")
    full_topology_audit = verify_carrier.find(
        "renodx::utils::resource::GetResourceInfo("
    )
    require(
        0 <= verified_fast_path < resource_view_lookup < full_topology_audit
        and "existing_generation == generation" in verify_carrier
        and "existing_resource == resource.handle" in verify_carrier
        and "verified_render_target_view->load" in verify_carrier
        and "verified_render_target_view->store" in verify_carrier
        and "render_target_clone_count" in verify_carrier
        and "== expected_render_target_count" in verify_carrier
        and "shader_resource_clone_count" in verify_carrier
        and "== expected_shader_resource_count" in verify_carrier
        and "unordered_access_clone_count" in verify_carrier
        and "== expected_unordered_access_count" in verify_carrier
        and "UAV clones=" in verify_carrier
        and "unsupported_view_count == 0u" in verify_carrier
        and "carrier_already_current" in verify_carrier
        and "if (carrier_already_current)" in verify_carrier
        and "verified_render_target_view->store" in verify_carrier
        and verify_carrier.count("output_state_dirty.store") == 1
        and verify_carrier.count("reshade::log::message") == 1
        and "existing_resource != resource.handle" in verify_carrier
        and "RevokeCarrierGeneration" in verify_carrier,
        "an unchanged verified generation must bypass the full topology audit, "
        "while changed carriers still revalidate, revoke, and republish exactly",
    )
    tone_replace = extract_function(addon, "OnToneMapReplace")
    scene_hdr_committed = extract_function(addon, "IsSceneHdrChainCommitted")
    commit_scene_hdr = extract_function(addon, "CommitPendingSceneHdrGeneration")
    require("IsSceneHdrChainCommitted()" in tone_replace
            and "IsHdrOutputReady()" in tone_replace
            and "IsOutputInjectionValid()" in tone_replace
            and "scene_hdr_committed_generation.load" in scene_hdr_committed
            and "current_output_generation.load" in scene_hdr_committed
            and "IsCarrierChainReady()" in commit_scene_hdr,
            "the exact live carrier audit must publish one generation token so "
            "steady tone/exposure draws avoid repeating the topology audit")
    require(
        "active_pre_tone_writer_crc" not in addon,
        "tone eligibility must use the current carrier marker in shader code, not "
        "a process-global writer latch shared across D3D12 command lists",
    )
    require("OnPreToneCarrierDraw" in addon
            and "OnToneMapDraw" in addon
            and "VerifyCarrierRenderTarget" in addon,
            "both carrier views must be verified at their exact native draw families")
    require("GetPreToneCarrierSrv" in addon
            and ".slot = 0u" in addon
            and ".space = 50u" in addon,
            "the tone PSO must receive the verified pre-tone clone at t0/space50")
    require("OnFinalBlitReplace" in addon
            and "__0xAD085E81" in addon,
            "the final blit replacement must remain registered")
    final_blit_replace = extract_function(addon, "OnFinalBlitReplace")
    require("IsCarrierChainReady()" not in final_blit_replace
            and "IsOutputInjectionValid" in final_blit_replace
        and "IsHdrOutputReady()" in final_blit_replace
        and "final_blit_eligibility" in final_blit_replace
        and "renderer_modules_attached" in final_blit_replace
        and "IsD3D12CommandList" in final_blit_replace
        and "HasBackBufferRenderTarget" in final_blit_replace,
            "the exact D3D12 final pass must cover scene, UI, and loading frames "
            "without depending on the pre-tone scene chain")
    attach_addon = extract_function(addon, "AttachAddon")
    detach_addon = extract_function(addon, "DetachAddon")
    require(
        "state::Use(DLL_PROCESS_ATTACH)" not in attach_addon
        and "state::Use(DLL_PROCESS_DETACH)" not in detach_addon
        and "trace_descriptor_tables.store" not in addon,
        "the final carrier marker must avoid full command-state and descriptor "
        "tracking on the D3D12 render thread",
    )
    final_eligibility_current = extract_function(
        addon, "IsFinalBlitEligibilityCurrent"
    )
    require(
        "ResolveBoundFinalInput" not in final_eligibility_current
        and "IsGradedOutputCarrierReady" not in final_eligibility_current
        and "HasBackBufferRenderTargetForPrimarySwapchain"
        not in final_eligibility_current,
        "the immediate post-command callback must consume its prevalidated token "
        "without repeating resource/view/backbuffer queries",
    )
    for eligibility_field in (
        "current_output_generation",
        "tracked_swapchain",
        "device_identity",
        "command_list_identity",
    ):
        require(
            eligibility_field in final_eligibility_current,
            "final flag binding/post-success revalidation is missing: "
            f"{eligibility_field}",
        )
    for premature_state_write in (
        "final_blit_output_preset_this_frame.store",
        "final_output_path_latched.store(true",
        "final_blit_replaced_this_frame.store(true",
    ):
        require(
            premature_state_write not in final_blit_replace,
            "final-output state must not be published by the eligibility callback "
            f"before replacement succeeds: {premature_state_write}",
        )
    applied_callback_registration = re.search(
        r"supported_build::kFinalBlitShaderCrc[\s\S]{0,1200}?\."
        r"(on_replacement_applied|on_replaced_drawn|on_replacement_drawn)"
        r"\s*=\s*&?([A-Za-z_]\w*)",
        addon,
    )
    require(
        applied_callback_registration is not None,
        "the final blit must publish output state from an actual-replacement callback",
    )
    applied_callback = extract_function(
        addon,
        applied_callback_registration.group(2),
    )
    applied_callback_contract = expand_called_contracts(
        addon,
        applied_callback,
        "Publish|Record|Latch|Mark|Set",
    )
    for applied_state_write in (
        "final_blit_output_preset_this_frame.store",
        "final_output_path_latched.store(true",
        "final_blit_replaced_this_frame.store(true",
    ):
        require(
            applied_state_write in applied_callback_contract,
            "the actual-replacement callback must publish the rendered-frame state: "
            f"{applied_state_write}",
        )
    require(
        re.search(
            r"Texture2D<float4>\s+renodx_pre_tone\s*:\s*"
            r"register\(t0,\s*space50\)",
            common,
        ) is not None
        and "renodx_pre_tone.SampleLevel" in common
        and "renodx_pre_tone.Load" in common,
        "shipping tone shaders must read the explicit float pre-tone SRV",
    )
    require("#define DYINGLIGHT2_USE_PRE_TONE_CLONE 0" in common
            and "t0.SampleLevel" in common
            and "t0.Load" in common,
            "the standalone live baseline must retain its native t0 fallback")
    destroy_audit = extract_function(addon, "OnDestroyResourceAudit")
    require(
        "ClaimCurrentCommittedCarrierDestroy" in destroy_audit
        and "RevokeCarrierGeneration" in destroy_audit
        and "pre_tone_resource_handle.load" not in destroy_audit
        and "graded_resource_handle.load" not in destroy_audit
        and "resource_tag" not in destroy_audit,
        "resource teardown must revoke only an exact active committed transaction, "
        "not stale tags or cached carrier handles",
    )
    require("addon_event::destroy_resource" in addon,
            "carrier destruction audit must be registered and detached")
    require("kLensFlareShaderCrc" not in addon
            and "__0x43BA757D" not in addon,
            "native lens flare targets a different resource and must not "
            "replace or validate the graded carrier")
    require("OnDestroyResourceRearm" not in addon
            and "carrier_rearm_pending" not in addon
            and "destroyed_carrier_mask" not in addon,
            "topology-classified carriers must recover independently without "
            "ordinal rearm state or live-vector replacement")

    generation_state_names = set(re.findall(
        r"(?:std::atomic(?:_[A-Za-z0-9_]+|<[^;>]+>)|"
        r"std::u?int(?:32|64)_t|u?int(?:32|64)_t)\s+"
        r"([A-Za-z_]\w*generation\w*)",
        addon,
        re.IGNORECASE,
    ))
    require(
        len(generation_state_names) >= 2,
        "output latching requires separate current and latched generation state",
    )
    require(
        len([name for name in generation_state_names if name in apply_output]) >= 2
        and ("==" in apply_output or "!=" in apply_output),
        "ApplyOutputState must accept a latch only from the current output generation",
    )
    require(
        len([
            name for name in generation_state_names
            if name in applied_callback_contract
        ]) >= 2,
        "the actual-replacement callback must latch the generation it rendered",
    )
    require(
        "generation != eligibility.generation" in applied_callback_contract
        and "swapchain_identity != eligibility.swapchain_identity"
        in applied_callback_contract,
        "the post-success callback must reject an eligibility token from an old "
        "generation or swapchain",
    )

    reset_carriers = extract_function(addon, "ResetCarrierState")
    revoke_output_latch = extract_function(addon, "RevokeOutputLatch")
    reset_contract = expand_called_contracts(
        addon,
        reset_carriers,
        "Reset|Revoke|Invalidate",
    )
    require(
        "final_output_path_latched.store(false" in reset_contract
        and any(
            re.search(
                rf"\b{re.escape(name)}\s*\.\s*"
                r"(?:fetch_add|store|exchange)\s*\(",
                reset_contract,
            ) is not None
            for name in generation_state_names
        ),
        "topology reset must revoke the latch and advance/invalidate its generation",
    )
    require(
        "final_blit_replaced_this_frame.store(false" not in revoke_output_latch
        and "final_blit_output_preset_this_frame.store" not in revoke_output_latch,
        "generation revoke after a successful final draw must preserve current-"
        "frame encoded preset evidence until Present consumes it",
    )
    deactivate_resource = extract_function(addon, "DeactivateCarrierResource")
    restore_transaction = extract_function(
        addon, "RestoreCarrierDescriptorTransaction"
    )
    revoke_generation = extract_function(addon, "RevokeCarrierGeneration")
    close_gate_position = revoke_generation.find("CloseCarrierGenerationGates")
    collect_cleanup_position = revoke_generation.find(
        "CollectCarrierResourceCleanups"
    )
    advance_generation_position = revoke_generation.find("RevokeOutputLatch")
    require(
        "retiring_generation" in revoke_generation
        and "retiring_revoke_epoch" in revoke_generation
        and 0 <= close_gate_position < collect_cleanup_position
        < advance_generation_position,
        "revoke must capture the retiring token and close HDR gates before any "
        "potentially long resource/descriptor cleanup collection",
    )
    require(
        "clone_enabled = false" in deactivate_resource
        and "clone_target = nullptr" in deactivate_resource
        and "resource_tag = -1.f" in deactivate_resource
        and "cleanup.clone_resource.handle" in deactivate_resource
        and "EqualCarrierResourceDesc" in deactivate_resource
        and "EqualCarrierViewDesc" in deactivate_resource,
        "generation revoke must deactivate resource and view clones and clear "
        "their semantic ownership after descriptor restoration",
    )
    require(
        "descriptor.backup_handle" in restore_transaction
        and "CopyDescriptorsSimple" in restore_transaction
        and "EqualCarrierResourceDesc" in restore_transaction
        and "EqualCarrierViewDesc" in restore_transaction
        and "clone_view_valid" in restore_transaction
        and "descriptor.heap_type != expected_heap_type" in restore_transaction
        and "RestoreCarrierDescriptorTransactions" in revoke_generation
        and "abandoned_resource" in addon,
        "revoke must restore only exact live descriptor identities and abandon a "
        "destroyed resource transaction without descriptor writes",
    )
    destroy_view_info = extract_function(
        addon, "OnDestroyCarrierResourceViewInfo"
    )
    discard_prepared = extract_function(
        addon, "DiscardPreparedCarrierTransaction"
    )
    claim_carrier_destroy = extract_function(
        addon, "ClaimCurrentCommittedCarrierDestroy"
    )
    require(
        "carrier_descriptor_transactions" in claim_carrier_destroy
        and "transaction->prepared" in claim_carrier_destroy
        and "transaction->committed" in claim_carrier_destroy
        and "transaction->generation != generation" in claim_carrier_destroy
        and "transaction->revoke_epoch != revoke_epoch" in claim_carrier_destroy
        and "transaction->descriptors" in claim_carrier_destroy
        and "descriptor.original_handle" in claim_carrier_destroy
        and "destroyed_view->clone_enabled" in claim_carrier_destroy
        and "destroyed_view->clone_resource.handle" in claim_carrier_destroy
        and "carrier_destroy_revoke_claimed_generation.compare_exchange_weak"
        in claim_carrier_destroy,
        "only one exact active committed transaction owner may claim teardown "
        "for a given output generation",
    )
    require(
        "transaction->prepared" in discard_prepared
        and "!transaction->committed" in discard_prepared
        and "RestoreCarrierDescriptorTransaction(prepared.get(), true)"
        in discard_prepared
        and "DiscardPreparedCarrierTransaction" in addon,
        "an unpublished prepared carrier must discard staging without claiming "
        "or advancing the active committed HDR generation",
    )
    for forbidden_destroy_action in (
        "GetResourceInfo", "UpdateResourceInfo", "GetResourceViewInfo",
        "UpdateResourceViewInfo", "RevokeCarrierGeneration",
        "carrier_descriptor_transactions_mutex", "CopyDescriptorsSimple",
        "destroy_resource",
    ):
        require(
            forbidden_destroy_action not in destroy_view_info,
            "destroy-info callback must only close gates and enqueue deferred "
            f"revoke state: {forbidden_destroy_action}",
        )
    require(
        "ClaimCurrentCommittedCarrierDestroy" in destroy_view_info
        and "CloseCarrierGenerationGates" in destroy_view_info
        and "carrier_view_destroy_revoke_pending.store(true" in destroy_view_info,
        "the first exact view teardown must atomically close gates and defer one rollback",
    )
    require(
        "RegisterOnAfterDestroyCallback" in addon
        and "UnregisterOnAfterDestroyCallback" in addon
        and "OnAfterCarrierDestroy" in addon,
        "destroy rollback must transition only after the tracker releases its "
        "resource-view map lock",
    )
    require(
        "queue->wait_idle()" in present
        and "HasPendingCarrierRollbacks" in present
        and "ProcessPendingCarrierRollbackBatch" in present,
        "rare live descriptor rollback must wait for the D3D12 queue at Present",
    )
    has_pending_rollback = extract_function(
        addon, "HasPendingCarrierRollbacks"
    )
    require(
        "carrier_rollback_work_pending.load" in has_pending_rollback
        and "scoped_lock" not in has_pending_rollback,
        "steady Present must reject empty rollback work without taking the "
        "descriptor-transaction mutex",
    )
    process_rollback = extract_function(
        addon, "ProcessPendingCarrierRollbackBatch"
    )
    close_position = process_rollback.find("CloseCarrierResourceCloneGates")
    restore_position = process_rollback.find("RestoreCarrierDescriptorTransaction")
    clear_position = process_rollback.find("DeactivateCarrierResource")
    require(
        0 <= close_position < restore_position < clear_position,
        "safe-boundary rollback must close clone-enabled publication, restore "
        "native descriptors, then clear clone target/tag metadata",
    )
    require(
        "transactions.swap(pending_carrier_descriptor_transactions)"
        in process_rollback
        and "cleanups.swap(pending_carrier_resource_cleanups)"
        in process_rollback
        and "HasConflictingActiveCarrierTransaction" in process_rollback,
        "descriptor backups and identity-complete publication cleanup must be "
        "snapshotted as one batch, and a newer active transaction must win",
    )
    cleanup_identity = extract_function(addon, "IsCarrierCleanupIdentityCurrent")
    close_clone_gates = extract_function(addon, "CloseCarrierResourceCloneGates")
    require(
        "cleanup.generation" in addon
        and "cleanup.revoke_epoch" in addon
        and "cleanup.native_device_identity" in addon
        and "cleanup.clone_resource.handle" in cleanup_identity
        and "view.clone.handle" in cleanup_identity
        and "IsRetiredCarrierCleanupSuperseded" in addon
        and "pre_tone_carrier_verified.load" in addon
        and "graded_carrier_verified.load" in addon
        and "HasConflictingActiveCarrierTransaction(cleanup)" in addon
        and "UpdateResourceViewsCloneState" not in close_clone_gates,
        "queued cleanup must carry and revalidate full old resource/view identity "
        "without ever assigning an old clone_target to a recycled handle",
    )
    destroy_device = extract_function(addon, "OnDestroyCarrierDevice")
    require(
        "abandoned_carrier_descriptor_transactions" in destroy_device
        and "pending_carrier_descriptor_transactions" in destroy_device
        and "pending_carrier_resource_cleanups" in destroy_device
        and "CopyDescriptorsSimple" not in destroy_device
        and "destroy_resource" not in destroy_device
        and "addon_event::destroy_device" in addon,
        "device teardown must abandon active and pending tokens without later "
        "dereferencing the destroyed device",
    )
    destroy_swapchain = extract_function(addon, "OnDestroySwapchain")
    resize_destroy_branch = re.search(
        r"if\s*\(\s*resize\s*\)\s*\{([\s\S]*?)\n\s*\}",
        destroy_swapchain,
    )
    require(
        "DiscardCurrentFrameOutputEvidence" in destroy_swapchain
        and resize_destroy_branch is not None
        and "ResetCarrierState" not in resize_destroy_branch.group(1)
        and "primary_back_buffer_handles.clear" not in resize_destroy_branch.group(1),
        "authoritative swapchain destruction must discard encoded-frame evidence "
        "without preemptively revoking same-size retained carriers",
    )
    incompatible_transfer = extract_function(
        addon, "OnIncompatibleCarrierTransfer"
    )
    require(
        "info.source.handle" in incompatible_transfer
        and "info.dest.handle" in incompatible_transfer
        and "pre_tone_resource_handle.load" in incompatible_transfer
        and "graded_resource_handle.load" in incompatible_transfer
        and "incompatible_transfer_revoke_pending.store(true"
        in incompatible_transfer
        and "RevokeCarrierGeneration" not in incompatible_transfer
        and "RegisterOnIncompatibleTransferCallback" in addon
        and "UnregisterOnIncompatibleTransferCallback" in addon,
        "incompatible copy/resolve callbacks must atomically close replacement "
        "gates and defer full generation cleanup to Present",
    )
    close_generation_gates = extract_function(addon, "CloseCarrierGenerationGates")
    require(
        "carrier_revoke_epoch.fetch_add" in close_generation_gates,
        "destroy and incompatible-transfer callbacks must advance the revoke "
        "epoch before commit can overwrite or publish descriptors",
    )

    require("kRationalExposureShaderCrc" in addon
            and "__0x2378686B" in addon
            and ".on_draw = &OnRationalPreToneCarrierDraw" in addon
            and ".on_replace = &OnRationalExposureReplace" in addon
            and "kFilmicExposureShaderCrc" in addon
            and "__0x3E36DA5B" in addon
            and "OnExposureReplace" in addon
            and ".on_draw = &OnFilmicPreToneCarrierDraw" in addon
            and ".on_replace = &OnFilmicExposureReplace" in addon,
            "both observed current-build pre-tone writers must identify and "
            "replace the same carrier with writer-specific references")
    exposure_replace = extract_function(addon, "OnExposureReplace")
    require(
        "IsSceneHdrChainCommitted()" in exposure_replace
        and "IsOutputInjectionValid()" in exposure_replace
        and "scene_hdr_committed_generation.load" in scene_hdr_committed,
        "exposure replacement must consume the same validated injection and "
        "committed carrier-generation token as tone mapping",
    )
    require('#include "./tonemapper_reference.hlsli"' in common
            and "DyingLight2EvalFilmicNeutral"
            in tonemapper_reference
            and "DyingLight2FilmicNeutralDerivative"
            in tonemapper_reference
            and "DyingLight2SolveFilmicNeutral"
            in tonemapper_reference
            and "DyingLight2BuildFilmicReference"
            in tonemapper_reference
            and "401194C9 3E2E8AAD 3FD898F2 3F4CDBDD 3E0FA098"
            in tonemapper_reference
            and "401147AE 3E2E147B 3FD851EC 3F4CCCCD 3E0F5C29"
            in tonemapper_reference
            and "45669D2E2080FDB9B9F9ED6F2CF1036226A2FD07C6410E6C9499F96A99C83840"
            in tonemapper_reference
            and "29687C0E2119D27277328BED1CE7886B572B01E4BF1EA2FA5F3C67A4A9E218ED"
            in tonemapper_reference
            and "0.600000024f" in tonemapper_reference,
            "PsychoV matching must derive from both captured current-build "
            "filmic profiles with recorded provenance rather than a guessed "
            "static ACES tuple")
    psycho_reference = extract_function(
        common, "DyingLight2ResolvePsychoVReference"
    )
    require("RENODX_PSYCHOV_EXPOSURE_MATCH" in psycho_reference
            and "captured_anchor_input" in psycho_reference
            and "captured_anchor_output" in psycho_reference
            and "captured_local_slope" in psycho_reference
            and "exposure_match_gain" in psycho_reference
            and "DivideSafe" in psycho_reference
            and "DYINGLIGHT2_REFERENCE_GRAY" in psycho_reference
            and "graded_untonemapped *= vanilla_reference.x" in common,
            "PsychoV Exposure Match must apply the frame-current captured "
            "midgray gain explicitly, independently of Vanilla HDR Slope")
    require(
        "reference_lut_encoded" in tone_main
        and "reference_lut_linear" in tone_main
        and "captured_anchor_output" in tone_main
        and "t1.SampleLevel" in tone_main,
        "PsychoV Exposure Match must target the active game LUT's neutral-gray "
        "output instead of assuming a fixed 0.18 vanilla result",
    )
    exposure_match = extract_function(
        common, "DyingLight2MatchPsychoVExposure"
    )
    require(
        "RENODX_PSYCHOV_EXPOSURE_MATCH" in exposure_match
        and "psychov_luminance" in exposure_match
        and "vanilla_luminance" in exposure_match
        and "distance_from_midgray" in exposure_match
        and "midtone_weight" in exposure_match
        and "exposure_gain" in exposure_match
        and "0.25f" in exposure_match
        and "4.f" in exposure_match
        and "DyingLight2MatchPsychoVExposure" in common,
        "PsychoV Exposure Match must visibly align LUT-graded midtones while "
        "leaving distant shadows and HDR highlights to the selected mapper",
    )
    require(
        re.search(
            r"max\(RENODX_PSYCHOV_CONE_RESPONSE,\s*0\.f\)\s*"
            r"\*\s*lerp\(",
            common,
        ) is not None,
        "PsychoV Cone Response must multiply the vanilla-slope blend instead "
        "of being overridden by it",
    )

    filmic_exposure_bridge = read_text(
        source_dir / "0x3E36DA5B.ps_5_1.hlsl"
    )
    require(
        re.search(
            r"Texture2D<float4>\s+t0\s*:\s*register\(t0\)",
            filmic_exposure_bridge,
        ) is not None
        and re.search(
            r"Texture2D<float4>\s+t1\s*:\s*register\(t1\)",
            filmic_exposure_bridge,
        ) is not None
        and re.search(
            r"cbuffer\s+cb0\s*:\s*register\(b0\)[\s\S]*?float4\s+cb0\[2\]",
            filmic_exposure_bridge,
        ) is not None,
        "filmic exposure bridge drifted from the captured t0/t1/b0 interface",
    )
    require("source.rgb * exposure" in filmic_exposure_bridge
            and "o0.rgb = exposed" in filmic_exposure_bridge,
            "filmic HDR bridge must preserve sampled eye adaptation and defer "
            "only the destructive SDR curve")
    require("0.600000024f * exposed" in filmic_exposure_bridge
            and "cb0[1].xxx" in filmic_exposure_bridge
            and "saturate(numerator / denominator)" in filmic_exposure_bridge,
            "Vanilla and invalid injection must preserve the exact captured "
            "per-channel filmic curve")
    require(
        '#include "./tonemapper_reference.hlsli"'
        in filmic_exposure_bridge
        and "DyingLight2BuildFilmicReference" in filmic_exposure_bridge
        and "DYINGLIGHT2_FILMIC_REFERENCE_MARKER" in filmic_exposure_bridge
        and re.search(
            r"pixel\.y\s*==\s*0u[\s\S]*?pixel\.x\s*<\s*3u",
            filmic_exposure_bridge,
        ) is not None
        and re.search(
            r"o0\.a\s*=\s*pixel\.x\s*==\s*0u",
            filmic_exposure_bridge,
        ) is not None,
        "the filmic writer must transport its dynamic anchor/slope plus a "
        "marker through the proven-unused RGBA16F alpha sideband",
    )
    require(
        "valid_reference" in filmic_exposure_bridge
        and "any(isnan(reference))" in filmic_exposure_bridge
        and "any(isinf(reference))" in filmic_exposure_bridge
        and filmic_exposure_bridge.find("if (valid_reference)")
        < filmic_exposure_bridge.find("return;")
        < filmic_exposure_bridge.find("const float3 curve_input"),
        "an invalid dynamic filmic reference must fall through to the exact "
        "native curve instead of bypassing it",
    )
    require(
        "renodx_pre_tone.Load" in tone_main
        and ".a" in tone_main
        and "captured_reference_marker" in tone_main
        and "has_valid_psychov_reference" in tone_main
        and "DYINGLIGHT2_FILMIC_REFERENCE_MARKER" in tone_main,
        "PsychoV must validate and consume the frame-current alpha sideband "
        "instead of a static reference",
    )

    present = extract_function(addon, "OnPresent")
    require("AddRuntimeReplacement" in present,
            "Present must apply the selected runtime tone-map replacement")
    require(
        "kToneMapShaderCrc" in present or "0xDDFB51E2" in present,
        "Present replacement is not scoped to the current tone-map CRC",
    )
    require(
        re.search(
            r"register_event\s*<\s*reshade::addon_event::present\s*>\s*"
            r"\(\s*OnPresent\s*\)",
            addon,
        ) is not None,
        "OnPresent runtime-replacement callback is not registered",
    )
    require("GetToneMapVariant(mapper_switch.target_mapper)" in present,
            "runtime mapper selection must install the selected precompiled PSO variant")
    tone_map_setting = extract_setting_block(addon, "ToneMapType")
    require(
        ".binding = &requested_tone_map_type" in tone_map_setting
        and ".binding = &shader_injection.tone_map_type" not in tone_map_setting
        and "ResolveMapperSwitch" in present,
        "UI-selected mapper state must remain separate from the injected writer "
        "mode until the matching PSO variant is installed",
    )
    install_mapper_position = present.find("AddRuntimeReplacement")
    mapper_wait_position = present.find("queue->wait_idle()")
    publish_mapper_position = present.find("shader_injection.tone_map_type =")
    require(
        0 <= mapper_wait_position < install_mapper_position
        < publish_mapper_position,
        "Present must retire the previous D3D12 PSO, install the selected "
        "precompiled variant, and only then publish its injected mapper ID",
    )
    configure_renderer = extract_function(addon, "ConfigureRendererModules")
    require(
        configure_renderer.find("GetToneMapVariant(initial_mapper)")
        < configure_renderer.find("shader_injection.tone_map_type =")
        and "const int initial_mapper = GetSelectedMapper()" in configure_renderer,
        "cold-start mapper variant must be selected before publishing the initial "
        "writer mode injection",
    )

    setting_keys = re.findall(r'\.key\s*=\s*"([^"]+)"', addon)
    duplicates = sorted({key for key in setting_keys if setting_keys.count(key) > 1})
    require(not duplicates, f"persistent setting keys must be unique: {duplicates}")
    required_keys = {
        "SettingsMode", "WideGamutPipeline", "ToneMapType",
        "PeakBrightnessSource", "ToneMapPeakNits", "ToneMapGameNits",
        "ToneMapUINits", "ColorGradeExposure", "ColorGradeHighlights",
        "ColorGradeShadows", "ColorGradeContrast", "ColorGradeSaturation",
        "ColorGradeHighlightSaturation", "ColorGradeConeResponse",
        "ToneMapPsychoVExposureMatch", "ToneMapPsychoVVanillaHDRSlope",
        "ColorGradeStrength", "ColorGradeLUTScaling",
        "HDRColorVolumeMode", "HDRColorVolumeTarget", "HDRColorVolumeStrength",
    }
    require(required_keys.issubset(set(setting_keys)),
            f"required settings are missing: {sorted(required_keys - set(setting_keys))}")
    require(
        'key = "RenoDXEnabled"' not in addon
        and "requested_renodx_enabled" not in addon
        and "boot_renodx_enabled" not in addon,
        "the supported HDR-only addon must not expose a redundant RenoDX Enabled toggle",
    )
    require(
        'key = "OutputMode"' not in addon
        and "output_mode_setting" not in addon
        and "output_mode_was_persisted" not in addon
        and re.search(
            r"requested_output_mode\s*=\s*DYINGLIGHT2_OUTPUT_HDR10",
            addon,
        ) is not None,
        "Dying Light 2 must expose an HDR-only addon contract without a runtime output toggle",
    )
    require_default(
        addon,
        "PeakBrightnessSource",
        "0.f",
        "kPeakSourceAutomatic",
    )
    require_default(addon, "ToneMapPeakNits", "1000.f", "kFallbackPeakNits")
    require_default(addon, "ToneMapGameNits", "203.f")
    require_default(addon, "ToneMapUINits", "203.f")
    require_default(addon, "HDRColorVolumeStrength", "0.f")
    require_default(
        addon,
        "HDRColorVolumeTarget",
        "0.f",
        "DYINGLIGHT2_COLOR_VOLUME_TARGET_DISPLAY_P3",
    )
    for key in (
        "ColorGradeExposure",
        "ColorGradeHighlights",
        "ColorGradeShadows",
        "ColorGradeContrast",
        "ColorGradeSaturation",
        "ColorGradeHighlightSaturation",
        "ColorGradeLUTScaling",
    ):
        require(
            "IsCustomToneMapMode()" in extract_setting_block(addon, key),
            f"{key} must be disabled in exact Vanilla mode",
        )
    require(
        "IsCustomToneMapMode()"
        not in extract_setting_block(addon, "ColorGradeStrength"),
        "native LUT Strength must remain available in Vanilla mode",
    )
    color_volume_mode_setting = extract_setting_block(addon, "HDRColorVolumeMode")
    wide_pipeline_setting = extract_setting_block(addon, "WideGamutPipeline")
    require(
        ".binding = &requested_wide_pipeline_mode" in wide_pipeline_setting
        and '"Compatibility"' in wide_pipeline_setting
        and '"Native BT.2020 (Unavailable)"' in wide_pipeline_setting
        and ".is_enabled = []() { return false; }" in wide_pipeline_setting
        and "UpdateRestartRequired" in wide_pipeline_setting
        and "shader_injection.wide_scene_valid = 0.f" in addon,
        "the unproven wide mode must be visible, restart-only, unavailable, "
        "and fail-closed",
    )
    require(
        ".binding = &requested_color_volume_mode" in color_volume_mode_setting
        and "SettingValueType::INTEGER" in color_volume_mode_setting
        and re.search(
            r"\.default_value\s*=\s*"
            r"(?:0(?:\.0*)?f?|[A-Za-z_]\w*(?:Off|OFF)\w*)",
            color_volume_mode_setting,
        ) is not None
        and '"Off"' in color_volume_mode_setting
        and '"Highlights"' in color_volume_mode_setting,
        "HDRColorVolumeMode must expose Off as the neutral default",
    )
    color_volume_target_setting = extract_setting_block(
        addon, "HDRColorVolumeTarget"
    )
    require(
        ".binding = &requested_color_volume_target"
        in color_volume_target_setting
        and "SettingValueType::INTEGER" in color_volume_target_setting
        and '"Display P3 (D65)"' in color_volume_target_setting
        and '"BT.2020"' in color_volume_target_setting
        and "UpdateColorVolumeSelection" in color_volume_target_setting,
        "HDRColorVolumeTarget must expose runtime Display-P3 and BT.2020 targets",
    )
    update_color_volume = extract_function(addon, "UpdateColorVolumeSelection")
    require(
        "requested_color_volume_mode" in update_color_volume
        and "requested_color_volume_target" in update_color_volume
        and "DYINGLIGHT2_COLOR_VOLUME_BT2020_OFFSET" in update_color_volume
        and "shader_injection.color_volume_mode" in update_color_volume,
        "the target selector must encode the target without growing ShaderInjectData",
    )
    color_volume_strength_setting = extract_setting_block(
        addon, "HDRColorVolumeStrength"
    )
    require(
        ".binding = &shader_injection.color_volume_strength"
        in color_volume_strength_setting
        and re.search(
            r"\.parse\s*=\s*\[\]\(float\s+value\)\s*\{\s*"
            r"return\s+value\s*\*\s*0\.01f\s*;\s*\}",
            color_volume_strength_setting,
        ) is not None,
        "HDRColorVolumeStrength must parse the 0..100 UI value to 0..1",
    )

    preset_off = extract_function(addon, "OnPresetOff")
    preset_keys = set(re.findall(r'\{\s*"([^"]+)"\s*,', preset_off))
    require(preset_keys.issubset(set(setting_keys)),
            f"Preset Off references undeclared keys: {sorted(preset_keys - set(setting_keys))}")
    required_preset_keys = required_keys - {"SettingsMode"}
    require(required_preset_keys.issubset(preset_keys),
            f"Preset Off omits required resets: {sorted(required_preset_keys - preset_keys)}")
    require(
        re.search(
            r'\{\s*"HDRColorVolumeMode"\s*,\s*'
            r'(?:0(?:\.0*)?f?|[A-Za-z_]\w*(?:Off|OFF)\w*)\s*\}',
            preset_off,
        ) is not None
        and re.search(
            r'\{\s*"HDRColorVolumeTarget"\s*,\s*'
            r'DYINGLIGHT2_COLOR_VOLUME_TARGET_DISPLAY_P3\s*\}',
            preset_off,
        ) is not None
        and re.search(
            r'\{\s*"HDRColorVolumeStrength"\s*,\s*0(?:\.0*)?f?\s*\}',
            preset_off,
        ) is not None,
        "Preset Off must disable HDR color volume and reset its target",
    )
    schema_version = re.search(
        r"kMapperSchemaVersion\s*=\s*(\d+)",
        addon,
    )
    require(
        schema_version is not None and int(schema_version.group(1)) >= 4,
        "the settings schema must advance for the color-volume target migration",
    )
    migrate_settings = extract_function(addon, "MigrateSettings")
    for key, migrated_default, default_pattern in (
        (
            "HDRColorVolumeMode",
            "Off (0)",
            r"(?:0(?:\.0*)?f?|[A-Za-z_]\w*(?:Off|OFF)\w*)",
        ),
        ("HDRColorVolumeStrength", "0", r"0(?:\.0*)?f?"),
        (
            "HDRColorVolumeTarget",
            "Display P3 (0)",
            r"(?:0(?:\.0*)?f?|DYINGLIGHT2_COLOR_VOLUME_TARGET_DISPLAY_P3)",
        ),
        (
            "WideGamutPipeline",
            "Compatibility (0)",
            r"(?:0(?:\.0*)?f?|DYINGLIGHT2_WIDE_PIPELINE_COMPATIBILITY)",
        ),
    ):
        require(
            migrate_settings.count(f'"{key}"') >= 2
            and re.search(
                rf'"{re.escape(key)}"[\s\S]{{0,500}}?'
                rf'{default_pattern}',
                migrate_settings,
            ) is not None,
            f"settings migration must initialize missing {key} to "
            f"{migrated_default}",
        )
    require("ColorGradeLUTScaling" in addon,
            "LUT scaling must use a key distinct from legacy ColorGradeStrength")

    lowered_addon = addon.lower()
    for forbidden in (
        '"fxautoexposure"', '"fxlensflare"', "custom_auto_exposure",
        "custom_lens_flare",
    ):
        require(forbidden not in lowered_addon,
                f"abandoned exposure/lens-flare registration remains: {forbidden}")

    require("swap_chain_proxy_shaders" not in addon
            and "__swap_chain_proxy" not in addon,
            "DLSS Frame Generation requires direct final output without a "
            "Present-time backbuffer clone")
    all_shader_text = "\n".join(
        read_text(path)
        for path in source_dir.iterdir()
        if path.suffix.lower() in {".hlsl", ".hlsli"}
    )
    require(
        re.search(r"inverse[\s_-]*tone[\s_-]*map", all_shader_text, re.IGNORECASE)
        is None,
        "final-frame inverse tone mapping is forbidden",
    )

    final_blit = read_text(source_dir / "0xAD085E81.ps_5_1.hlsl")
    final_blit_main = extract_function(final_blit, "main")
    require("t0.SampleLevel" in final_blit
            and "DYINGLIGHT2_FINAL_CARRIER_MARKER" in common
            and "o0.w = DYINGLIGHT2_FINAL_CARRIER_MARKER" in common
            and "DyingLight2HasCarrierMarker" not in output_bridge
            and "DyingLight2UsesEncodedFloatCarrier" in final_blit
            and "DyingLight2UsesEncodedFloatCarrier" in output_bridge
            and "alpha_sample < 0.999f" in output_bridge
            and "color.a" in final_blit
            and "RENODX_FINAL_INPUT_KIND" in final_blit
            and "t0.GetDimensions" not in final_blit
            and "t0.Load" not in final_blit
            and "encoded_float_carrier" in final_blit,
            "final output must combine the verified input-kind flag with "
            "the local float-carrier alpha marker so opaque UI pixels are "
            "decoded while native loading/video is not decoded twice")
    require(
        "renodx_final_input_kind" not in final_blit
        and "register(t0, space50)" not in final_blit
        and ".get_view = &GetFinalInputKindSrv" not in addon
        and "RENODX_FINAL_INPUT_KIND" in shared
        and "SetFinalInputKind(FinalInputKind::ENCODED_FLOAT_CARRIER)"
        in addon
        and addon.count("SetFinalInputKind(FinalInputKind::NATIVE_SRGB)") >= 2
        and "ResolveBoundFinalInput" not in addon
        and "FinalInputFlagResources" not in addon
        and "trace_descriptor_tables" not in addon
        and "state::Use" not in addon,
        "the exact final input-domain flag must reuse the existing b13 cbuffer "
        "without descriptor injection or tracking hot paths",
    )
    require("DyingLight2ApplyNativeFinalExponent" in output_bridge
            and "DyingLight2ResolveFinalInput" in final_blit
            and "DyingLight2DecodeCarrierAndApplyFinalExponent" in output_bridge
            and "DyingLight2ResolveFinalInput" in output_bridge
            and output_bridge.count("if (any(exponent != 1.f))") == 2
            and "float3 resolved = abs(color)" in output_bridge
            and "float3 resolved = display_linear" in output_bridge
            and "exp2(exponent * log2(resolved))" in output_bridge
            and "renodx::math::SignPow" in output_bridge
            and "renodx::draw::DecodeColor" in output_bridge,
            "the final bridge must retain native exponent math for fail-open "
            "while preserving signed WCG after carrier decoding")
    require(
        "00 00 80 3F" in output_bridge
        and "70F2E3AECDBD1688F053D82A18FE586EF114D93ECAAC7B584D3EADED815158DA"
        in output_bridge,
        "the supported-build final exponent contract must retain its lossless "
        "1.0f capture bytes and artifact provenance",
    )
    cpp_final_injection = extract_function(
        output_state, "IsValidFinalInjection"
    )
    for cpp_field in (
        "peak_nits >= 48.f", "peak_nits <= 4000.f",
        "game_nits >= 48.f", "game_nits <= 500.f",
        "ui_nits >= 48.f", "ui_nits <= 500.f",
        "output_preset == 0.f", "output_preset == 1.f",
    ):
        require(
            cpp_field in cpp_final_injection,
            f"C++ final eligibility drifted from the HLSL fail-open gate: "
            f"{cpp_field}",
        )
    require(
        cpp_final_injection.count("std::isfinite") == 3,
        "C++ final eligibility must reject non-finite peak, game, and UI nits",
    )
    cpp_output_gate = extract_function(addon, "IsOutputInjectionValid")
    require(
        "IsValidFinalInjection" in cpp_output_gate
        and "shader_injection.peak_white_nits" in cpp_output_gate
        and "shader_injection.diffuse_white_nits" in cpp_output_gate
        and "shader_injection.graphics_white_nits" in cpp_output_gate
        and "shader_injection.swap_chain_output_preset" in cpp_output_gate,
        "one C++ replacement gate must own complete injection validation",
    )
    require(
        "DyingLight2HasValidInjection" not in all_shader_text
        and "IsOutputInjectionValid()" in tone_replace
        and "IsOutputInjectionValid()" in exposure_replace
        and "IsOutputInjectionValid()" in final_blit_replace
        and final_blit_replace.find("IsOutputInjectionValid()")
        < final_blit_replace.find("HasBackBufferRenderTarget"),
        "invalid injection must fail open before replacement so fullscreen "
        "pixel shaders do not repeat uniform finite/range checks",
    )
    require("output_config.swap_chain_decoding = renodx::draw::ENCODING_NONE"
            in final_blit
            and "renodx::draw::SwapChainPass(" in final_blit,
            "the proven final game draw must own the shared forward SDR/HDR10 "
            "output conversion")
    require("ToneMapPass" not in final_blit
            and "renodrt" not in final_blit.lower()
            and "psychov" not in final_blit.lower(),
            "final blit must not own scene tone mapping")
    require(
        re.search(
            r"(?:HDR_COLOR_VOLUME|ColorVolume|wide[\s_-]*color|\bWCG\b|"
            r"GamutCompress|bt2020::)",
            final_blit,
            re.IGNORECASE,
        ) is None,
        "the scene/UI/video final shader must not apply wide-color-volume expansion",
    )

    print("Dying Light 2 D3D12 HDR source/provenance contract: PASS")


if __name__ == "__main__":
    main()

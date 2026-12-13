#!/usr/bin/env python3

from __future__ import annotations

import argparse
import math
import re
from pathlib import Path


MODE_IDS = {
    "DOOM_ETERNAL_TONEMAP_VANILLA": 0.0,
    "DOOM_ETERNAL_TONEMAP_PSYCHOV_17": 1.0,
    "DOOM_ETERNAL_TONEMAP_PSYCHOV_22": 2.0,
    "DOOM_ETERNAL_TONEMAP_PSYCHOV_24": 3.0,
    "DOOM_ETERNAL_TONEMAP_PSYCHOV_25": 4.0,
    "DOOM_ETERNAL_TONEMAP_PSYCHOV_30": 5.0,
    "DOOM_ETERNAL_TONEMAP_RENO_DRT": 6.0,
    "DOOM_ETERNAL_TONEMAP_SDR_EXTENDED": 7.0,
}


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def remove_comments(source: str) -> str:
    source = re.sub(r"/\*.*?\*/", "", source, flags=re.DOTALL)
    return re.sub(r"//[^\r\n]*", "", source)


def compact(source: str) -> str:
    return re.sub(r"\s+", "", remove_comments(source))


def extract_balanced(
        source: str,
        opening_index: int,
        opening: str,
        closing: str) -> tuple[str, int]:
    require(source[opening_index] == opening, "balanced-source opener drifted")
    depth = 0
    for index in range(opening_index, len(source)):
        token = source[index]
        if token == opening:
            depth += 1
        elif token == closing:
            depth -= 1
            if depth == 0:
                return source[opening_index + 1:index], index + 1
    raise AssertionError(f"unterminated {opening}{closing} source block")


def extract_function(source: str, name: str) -> str:
    source = remove_comments(source)
    match = re.search(rf"\b{re.escape(name)}\s*\(", source)
    require(match is not None, f"source function is missing: {name}")
    parameters_start = source.find("(", match.start())
    _, after_parameters = extract_balanced(source, parameters_start, "(", ")")
    body_start = source.find("{", after_parameters)
    require(body_start >= 0, f"source function has no body: {name}")
    body, _ = extract_balanced(source, body_start, "{", "}")
    return body


def split_arguments(arguments: str) -> list[str]:
    result: list[str] = []
    start = 0
    depths = {"(": 0, "[": 0, "{": 0}
    matching_open = {")": "(", "]": "[", "}": "{"}
    for index, token in enumerate(arguments):
        if token in depths:
            depths[token] += 1
        elif token in matching_open:
            depths[matching_open[token]] -= 1
        elif token == "," and not any(depths.values()):
            result.append(arguments[start:index].strip())
            start = index + 1
    result.append(arguments[start:].strip())
    return result


def call_arguments(source: str, function_name: str) -> list[str]:
    source = remove_comments(source)
    match = re.search(rf"\b{re.escape(function_name)}\s*\(", source)
    require(match is not None, f"source call is missing: {function_name}")
    opening = source.find("(", match.start())
    arguments, _ = extract_balanced(source, opening, "(", ")")
    return split_arguments(arguments)


def sanitize_channel(value: float, cap: float) -> float:
    # Mirrors ZeroNaN, the non-negative clamp, and the finite stress-input cap
    # in the final shader. The cap also turns positive infinity finite.
    if math.isnan(value):
        value = 0.0
    value = max(value, 0.0)
    return min(value, cap)


def soft_peak_gate(rgb: tuple[float, float, float], peak_nits: float) -> tuple[float, float, float]:
    peak = max(peak_nits, 1.0)
    color = tuple(sanitize_channel(channel, peak * 65536.0) for channel in rgb)
    scene_max = max(color)
    knee = peak * 0.9
    if scene_max > knee:
        overshoot = (scene_max - knee) / max(peak - knee, 0.000001)
        compressed_max = knee + (peak - knee) * (1.0 - math.exp(-overshoot))
        scale = compressed_max / scene_max
        color = tuple(channel * scale for channel in color)
    return color


def verify_soft_peak_math() -> None:
    stress_inputs = (
        (0.0, 0.0, 0.0),
        (-1.0, -1000.0, -math.inf),
        (-25.0, 25.0, 50.0),
        (1e300, 1e300, 1e300),
        (math.nan, 100.0, 200.0),
        (math.inf, math.inf, math.inf),
        (-math.inf, math.nan, math.inf),
    )

    for peak in (1000.0, 4000.0):
        for rgb in stress_inputs:
            first = soft_peak_gate(rgb, peak)
            second = soft_peak_gate(rgb, peak)
            require(first == second,
                    f"soft peak output is non-deterministic at {peak:g} nits: {rgb}")
            require(all(math.isfinite(channel) for channel in first),
                    f"soft peak output is non-finite at {peak:g} nits: {rgb} -> {first}")
            require(all(0.0 <= channel <= peak * 1.01 for channel in first),
                    f"soft peak output exceeded the selected peak at {peak:g} nits: {first}")

        previous = -1.0
        neutral_samples = (
            0.0,
            peak * 0.01,
            peak * 0.25,
            peak * 0.5,
            peak * 0.9,
            peak * 0.900001,
            peak,
            peak * 2.0,
            peak * 16.0,
            peak * 65536.0,
            1e300,
        )
        for sample in neutral_samples:
            output = soft_peak_gate((sample, sample, sample), peak)
            require(output[0] == output[1] == output[2],
                    f"neutral ramp lost neutrality at {peak:g} nits: {output}")
            require(output[0] + 1e-12 >= previous,
                    f"neutral ramp is not monotonic at {peak:g} nits: {previous} -> {output[0]}")
            previous = output[0]

        below_knee = (
            (peak * 0.1, peak * 0.05, peak * 0.01),
            (peak * 0.9, peak * 0.45, peak * 0.225),
            (peak * 0.3, peak * 0.9, peak * 0.6),
        )
        for rgb in below_knee:
            require(soft_peak_gate(rgb, peak) == rgb,
                    f"soft peak changed a value at or below its 90% knee: {rgb}")

        hue_samples = (
            (peak * 2.0, peak, peak * 0.25),
            (peak * 0.5, peak * 4.0, peak * 1.5),
            (peak * 8.0, peak * 2.0, peak * 16.0),
        )
        for rgb in hue_samples:
            output = soft_peak_gate(rgb, peak)
            input_max = max(rgb)
            output_max = max(output)
            require(output_max <= peak * 1.01,
                    f"hue sample exceeded the selected peak: {output}")
            for input_channel, output_channel in zip(rgb, output):
                input_ratio = input_channel / input_max
                output_ratio = output_channel / output_max
                require(math.isclose(
                            input_ratio,
                            output_ratio,
                            rel_tol=1e-12,
                            abs_tol=1e-12),
                        f"uniform peak compression changed RGB ratios: {rgb} -> {output}")


def verify_reference_units_math() -> None:
    for game_nits in (100.0, 203.0, 400.0):
        for native_nits in (0.0, 0.18, 18.0, 100.0, 1000.0):
            reference_v100 = native_nits * 0.01
            psychov_relative = reference_v100 * 100.0 / game_nits
            displayed_nits = psychov_relative * game_nits
            require(math.isfinite(psychov_relative),
                    "PsychoV reference-unit conversion produced a non-finite value")
            require(math.isclose(
                        displayed_nits,
                        native_nits,
                        rel_tol=1e-12,
                        abs_tol=1e-12),
                    "V100 to Game Brightness conversion did not preserve native nits")

    require(math.isclose(18.0 * 203.0 / 203.0, 18.0),
            "default RenoDRT mid-gray no longer preserves Eternal's 18-nit anchor")
    for game_nits in (100.0, 203.0, 400.0):
        mapped_mid_gray = 18.0 * game_nits / 203.0
        require(math.isfinite(mapped_mid_gray) and mapped_mid_gray > 0.0,
                "RenoDRT Game Brightness scaling produced an invalid mid-gray")


def smoothstep(edge0: float, edge1: float, value: float) -> float:
    normalized = min(max((value - edge0) / (edge1 - edge0), 0.0), 1.0)
    return normalized * normalized * (3.0 - 2.0 * normalized)


def native_shadow_match(
        display_rgb: tuple[float, float, float],
        neutral_display_rgb: tuple[float, float, float],
        native_rgb: tuple[float, float, float]) -> tuple[float, float, float]:
    if (not all(math.isfinite(channel) for channel in neutral_display_rgb)
            or not all(math.isfinite(channel) for channel in native_rgb)):
        return display_rgb
    bt2020_y = (0.2627, 0.6780, 0.0593)
    neutral_y = max(sum(channel * weight for channel, weight in zip(
        neutral_display_rgb, bt2020_y)), 0.0)
    native_y = max(sum(channel * weight
                       for channel, weight in zip(native_rgb, bt2020_y)), 0.0)
    if neutral_y <= 0.000001:
        return display_rgb
    shadow_weight = 1.0 - smoothstep(4.5, 18.0, native_y)
    native_shadow_gain = min(native_y / neutral_y, 1.0)
    scale = 1.0 + (native_shadow_gain - 1.0) * shadow_weight
    return tuple(channel * scale for channel in display_rgb)


def verify_native_shadow_match_math() -> None:
    neutral = (12.0, 6.0, 3.0)
    neutral_y = sum(channel * weight for channel, weight in zip(
        neutral, (0.2627, 0.6780, 0.0593)))

    full_match = native_shadow_match(neutral, neutral, (4.5, 4.5, 4.5))
    full_match_y = sum(channel * weight for channel, weight in zip(
        full_match, (0.2627, 0.6780, 0.0593)))
    require(math.isclose(full_match_y, 4.5, rel_tol=1e-12, abs_tol=1e-12),
            "RenoDRT shadows no longer fully match darker native luminance at 4.5 nits")

    require(native_shadow_match(neutral, neutral, (18.0, 18.0, 18.0)) == neutral,
            "native shadow match changes RenoDRT at the 18-nit anchor")
    require(native_shadow_match(neutral, neutral, (100.0, 100.0, 100.0)) == neutral,
            "native shadow match changes RenoDRT midtones or highlights")
    require(native_shadow_match(
                (1.0, 1.0, 1.0),
                (1.0, 1.0, 1.0),
                (4.5, 4.5, 4.5))
            == (1.0, 1.0, 1.0),
            "native shadow match can lift a darker RenoDRT value")
    require(native_shadow_match(
                (0.0, 0.0, 0.0),
                (0.0, 0.0, 0.0),
                (0.0, 0.0, 0.0))
            == (0.0, 0.0, 0.0),
            "native shadow match changed absolute black")

    measured_neutral = (3.236229,) * 3
    measured_native = (0.541758,) * 3
    measured_output = native_shadow_match(
        measured_neutral,
        measured_neutral,
        measured_native)
    require(all(math.isclose(
                    channel,
                    0.541758,
                    rel_tol=1e-12,
                    abs_tol=1e-12)
                for channel in measured_output),
            "measured lifted RenoDRT shadow no longer resolves to native luminance")
    measured_controlled = native_shadow_match(
        tuple(channel * 1.5 for channel in measured_neutral),
        measured_neutral,
        measured_native)
    require(all(math.isclose(
                    controlled_channel / neutral_channel,
                    1.5,
                    rel_tol=1e-12,
                    abs_tol=1e-12)
                for controlled_channel, neutral_channel in zip(
                    measured_controlled, measured_output)),
            "measured native shadow correction suppresses user-control response")

    fail_open_display = (12.0, 6.0, 3.0)
    for invalid_reference in (
            (math.nan, 1.0, 1.0),
            (math.inf, 1.0, 1.0),
            (-math.inf, 1.0, 1.0)):
        require(native_shadow_match(
                    fail_open_display,
                    invalid_reference,
                    (1.0, 1.0, 1.0)) == fail_open_display,
                "invalid neutral RenoDRT reference no longer fails open")
        require(native_shadow_match(
                    fail_open_display,
                    fail_open_display,
                    invalid_reference) == fail_open_display,
                "invalid native shadow reference no longer fails open")

    for native_nits in (0.0, 0.1, 1.0, 4.5, 8.0, 11.25, 15.0, 18.0, 100.0):
        output = native_shadow_match(neutral, neutral, (native_nits,) * 3)
        output_y = sum(channel * weight for channel, weight in zip(
            output, (0.2627, 0.6780, 0.0593)))
        require(all(math.isfinite(channel) for channel in output),
                f"native shadow match produced non-finite output at {native_nits:g} nits")
        require(output_y <= neutral_y + 1e-12,
                f"native shadow match lifted RenoDRT at {native_nits:g} nits")
        output_max = max(output)
        if output_max == 0.0:
            require(native_nits == 0.0,
                    "native shadow match collapsed a non-black reference")
            continue
        for input_channel, output_channel in zip(neutral, output):
            require(math.isclose(
                        input_channel / max(neutral),
                        output_channel / output_max,
                        rel_tol=1e-12,
                        abs_tol=1e-12),
                    f"uniform native shadow scaling changed hue at {native_nits:g} nits")

    previous_output_y = -1.0
    for step in range(0, 201):
        native_nits = step * 0.1
        output = native_shadow_match(neutral, neutral, (native_nits,) * 3)
        output_y = sum(channel * weight for channel, weight in zip(
            output, (0.2627, 0.6780, 0.0593)))
        require(output_y + 1e-12 >= previous_output_y,
                f"native shadow gain is not monotonic near {native_nits:g} nits")
        previous_output_y = output_y

    controlled = (24.0, 9.0, 3.0)
    matched_neutral = native_shadow_match(
        neutral, neutral, (1.0, 1.0, 1.0))
    matched_controlled = native_shadow_match(
        controlled, neutral, (1.0, 1.0, 1.0))
    for actual, baseline, actual_matched, baseline_matched in zip(
            controlled, neutral, matched_controlled, matched_neutral):
        require(math.isclose(
                    actual_matched / baseline_matched,
                    actual / baseline,
                    rel_tol=1e-12,
                    abs_tol=1e-12),
                "native shadow gain no longer preserves user-control deltas")


def verify_sdr_extension() -> None:
    # The three curve vectors were read from the native HDR color-grade dispatch.
    def filmic(x: float) -> float:
        return min(1.0, max(0.0, 2.492836475 * (
            (x * (0.22 * x + 0.03) + 0.002) /
            (x * (0.22 * x + 0.30) + 0.06) - 0.033333331)))

    for color in [(1, 1, 1), (1, 0.12, 0.02), (0.02, 0.12, 1)]:
        for headroom in (0.0, 1.0, 4.0, 24.0):
            previous_peak = 0.0
            for intensity in (0.0, 0.18, 0.99999, 1.0, 1.00001, 2, 4, 16, 100, 10000):
                reference = [filmic(value * intensity) for value in color]
                excess = max(intensity - 1, 0)
                shoulder = excess * (excess / (1 + excess))
                t = min(1.0, max(0.0, (max(reference) - 0.6) / 0.3))
                gain = 1 + t * t * (3 - 2 * t) * headroom * shoulder / max(headroom + shoulder, 1e-6)
                output = [value * gain for value in reference]
                assert previous_peak <= max(output) <= 1 + headroom
                previous_peak = max(output)
                if intensity <= 1 or headroom == 0:
                    assert output == reference
                if intensity == 1.00001:
                    assert gain - 1 < 2e-10
                if intensity == 16 and headroom > 0:
                    assert max(output) > 1
                for a, b in zip(reference, output):
                    assert math.isclose(a * max(output), b * max(reference), abs_tol=1e-12)


def verify_mode_ids(shared: str) -> None:
    definitions = {
        name: float(value.rstrip("fF"))
        for name, value in re.findall(
            r"^\s*#\s*define\s+"
            r"(DOOM_ETERNAL_TONEMAP_[A-Z0-9_]+)\s+"
            r"([0-9]+(?:\.[0-9]*)?[fF]?)\b",
            remove_comments(shared),
            flags=re.MULTILINE)
    }
    for name, expected in MODE_IDS.items():
        require(definitions.get(name) == expected,
                f"stable tone-map mode ID drifted: {name}={definitions.get(name)!r}")


def verify_default_tone_mapper(addon: str) -> None:
    addon_compact = compact(addon)
    require(
        "constexprfloatDEFAULT_TONE_MAP_TYPE="
        "DOOM_ETERNAL_TONEMAP_PSYCHOV_30;" in addon_compact,
        "new and reset settings no longer default to PsychoV-30")
    for marker, behavior in (
            (".tone_map_type=DEFAULT_TONE_MAP_TYPE,",
             "initial shader payload"),
            ("floatrequested_tone_map_type=DEFAULT_TONE_MAP_TYPE;",
             "initial requested selection"),
            (".default_value=DEFAULT_TONE_MAP_TYPE,",
             "ToneMapType setting reset")):
        require(marker in addon_compact,
                f"{behavior} no longer uses the PsychoV-30 default")

    preset_off = compact(extract_function(addon, "OnPresetOff"))
    require(
        "{\"ToneMapType\",DOOM_ETERNAL_TONEMAP_VANILLA}" in preset_off,
        "Preset Off must keep selecting the original Vanilla pipeline")

    migration = compact(extract_function(addon, "MigrateLegacyToneMapSettings"))
    require("tone_map_type==1" in migration
            and "static_cast<int>(DOOM_ETERNAL_TONEMAP_RENO_DRT)"
            in migration,
            "legacy explicit RenoDRT selections are no longer preserved")


def verify_mapper_source(common: str, tonemapper: str) -> None:
    common_compact = compact(common)
    require("config.mid_gray_nits=18.f*game_nits/203.f;" in common_compact,
            "RenoDRT no longer anchors default neutral gray at native 18 nits")
    require("config.mid_gray_nits=0.18f*game_nits;" not in common_compact,
            "the lifted 36.54-nit RenoDRT default mid-gray returned")
    scale_100 = re.search(
        r"output_nits_per_unit=100(?:\.0*)?f;",
        common_compact)
    require(scale_100 is not None,
            "RenoDRT absolute-nits 100-nit output scale is missing")
    scale_game = common_compact.find("output_nits_per_unit=game_nits;", scale_100.end())
    require(scale_game >= 0,
            "PsychoV Game Brightness output scale is missing")
    branch = common_compact.rfind(
        "#ifDOOM_ETERNAL_TONEMAP_VARIANT==6",
        0,
        scale_100.start())
    otherwise = common_compact.find("#else", scale_100.end(), scale_game)
    require(branch >= 0 and otherwise >= 0,
            "RenoDRT and PsychoV output scales are not in distinct mapper branches")
    require(
        "float3display_bt2020_nits=display_bt2020*output_nits_per_unit;"
        in common_compact
        and "returndisplay_bt2020_nits;" in common_compact,
        "mapper output is no longer converted with its selected nits scale")

    shadow_match = compact(extract_function(
        common,
        "DoomEternalMatchNativeShadows"))
    for marker in (
            "any(isnan(neutral_display_bt2020_nits))",
            "any(isinf(native_bt2020_nits))",
            "renodx::color::y::from::BT2020(neutral_display_bt2020_nits)",
            "renodx::color::y::from::BT2020(native_bt2020_nits)",
            "1.f-smoothstep(4.5f,18.f,native_luminance_nits)",
            "min(native_luminance_nits/neutral_luminance_nits,1.f)",
            "display_bt2020_nits*lerp(1.f,native_shadow_gain,native_shadow_weight)"):
        require(marker in shadow_match,
                f"RenoDRT native-shadow contract marker is missing: {marker}")

    require(
        "#ifDOOM_ETERNAL_TONEMAP_VARIANT==6"
        "display_bt2020_nits=DoomEternalMatchNativeShadows("
        "display_bt2020_nits,neutral_display_bt2020*output_nits_per_unit,"
        "native_display_bt2020_nits);"
        "#endif" in common_compact,
        "native shadow matching is no longer isolated to RenoDRT")
    require(
        "neutral_config.mid_gray_nits=18.f;"
        "neutral_config.exposure=1.f;"
        "neutral_config.highlights=1.f;"
        "neutral_config.shadows=1.f;"
        "neutral_config.contrast=1.f;"
        "neutral_config.saturation=1.f;"
        "neutral_config.blowout=0.f;" in common_compact,
        "neutral RenoDRT shadow reference no longer excludes user controls")

    p30_arguments = call_arguments(common, "psychotm_test30")
    require(compact(p30_arguments[-1]) == "0.f",
            "PsychoV-30 automatic compression must remain explicit 0.f")

    tonemapper_compact = compact(tonemapper)
    exact_input_markers = (
        "_1577=_128(_1585);",
        "_1577*=_1427._m31;",
        "float3untonemapped=_1577;",
        "vec3_1594=_1577;",
    )
    for marker in exact_input_markers:
        require(marker in tonemapper_compact,
                f"exact native pre-curve input marker is missing: {marker}")
    require("_1577*3.5" not in tonemapper_compact
            and "_m31/3.5" not in tonemapper_compact,
            "legacy 3.5 input calibration returned to the custom LUT path")

    native_eval = compact(extract_function(
        tonemapper,
        "DoomEternalEvalVanillaNeutral"))
    require("_133(custom_input.xxx,native_min,native_max)" in native_eval,
            "native V(x) no longer evaluates the exact custom pre-curve input")
    require("native_output.x*0.01f" in native_eval,
            "native absolute-nits response is no longer normalized to V100")
    require("native_input_scale" not in tonemapper_compact,
            "obsolete native/custom input scaling remains in the V(x) solver")
    require(
        "#ifDOOM_ETERNAL_TONEMAP_VARIANT==6"
        "constfloat3native_display_bt2020_nits=_133(_1594,_1596,_1598);"
        in tonemapper_compact,
        "RenoDRT no longer evaluates the native curve for the same pre-curve input")

    solver = compact(extract_function(
        tonemapper,
        "DoomEternalResolvePsychoVReference"))
    solver_markers = (
        "DoomEternalEvalVanillaNeutral(",
        "upper_output<neutral",
        "upper_input*=2.f",
        "middle_input=(lower_input+upper_input)*0.5f",
        "reference_input=upper_input",
        "reference_output=DoomEternalEvalVanillaNeutral(",
        "derivative_lower_input",
        "derivative_upper_input",
        "candidate=reference_input*max(derivative,0.f)/max(reference_output,0.000001f)",
        "local_log_slope",
        "psychov_reference_output=reference_output*100.f/max(RENODX_DIFFUSE_WHITE_NITS,0.000001f)",
        "lerp(neutral,psychov_reference_output,match_strength)",
    )
    for marker in solver_markers:
        require(marker in solver,
                f"native V(x) anchor/slope solver marker is missing: {marker}")


def verify_colorgrade_source(colorgrade: str) -> None:
    colorgrade_compact = compact(colorgrade)
    require(
        "_934=max(vec3(0.0),mix(vec3(_52(_3750)),_934,vec3(_281._m53)));"
        in colorgrade_compact,
        "color-grade LUT coordinate no longer preserves the native _m53 mix")
    require("lerpValue" not in remove_comments(colorgrade),
            "legacy forced LUT-coordinate chroma mix returned")

    symmetric_taps = (
        "_940=_941.SampleLevel(_728,vec4(_901+_910,_772.y,0.0,0.0).xy,0.0).xyz;",
        "_961=_941.SampleLevel(_728,vec4(_901-_910,_772.y,0.0,0.0).xy,0.0).xyz;",
        "_993=_994.SampleLevel(_728,vec4(_901+_910,_772.y,0.0,0.0).xy,0.0).xyz;",
        "_1014=_994.SampleLevel(_728,vec4(_901-_910,_772.y,0.0,0.0).xy,0.0).xyz;",
    )
    for marker in symmetric_taps:
        require(marker in colorgrade_compact,
                f"symmetric color-grade sampling tap is missing: {marker}")
    require(
        "_1561=_1562.SampleLevel(_562,"
        in colorgrade_compact,
        "captured color-grade sampler _562 is not used for texture _1562")


def verify_cached_scene_handoff(addon: str) -> None:
    apply_selection = compact(extract_function(
        addon,
        "ApplyRequestedToneMapSelection"))
    reset_frame = compact(extract_function(addon, "ResetPerFramePathState"))
    scene_grade = compact(extract_function(
        addon,
        "OnReplaceSceneColorGrade"))
    final_scene = compact(extract_function(
        addon,
        "OnReplaceFinalSceneUiPq"))

    require("shader_injection.scene_bt2020=0.f;" in apply_selection,
            "mode selection no longer invalidates an unproven cached scene domain")
    require("shader_injection.scene_path_active=0.f;" in reset_frame,
            "per-frame scene execution marker is not reset")
    require("scene_bt2020" not in reset_frame,
            "per-frame reset incorrectly discards the cached scene-domain handoff")

    scene_markers = (
        "shader_injection.scene_bt2020=0.f;",
        "shader_injection.tone_map_type=DOOM_ETERNAL_TONEMAP_VANILLA;",
        "returnfalse;",
        "shader_injection.tone_map_type=requested_tone_map_type;",
        "shader_injection.scene_path_active=1.f;",
        "shader_injection.scene_bt2020=1.f;",
    )
    require("returnrequested_tone_map_type==DOOM_ETERNAL_TONEMAP_SDR_EXTENDED;" in scene_grade,
            "the extended scene shader must only bind for mode 7")
    require(".on_replace=&OnReplaceSceneColorGrade,.on_inject=[](reshade::api::command_list*){returnfalse;}" in compact(addon),
            "push-free scene replacement would be skipped by the injection-layout gate")
    for marker in scene_markers:
        require(marker in scene_grade,
                f"cached-scene color-grade handoff marker is missing: {marker}")

    require("shader_injection.scene_bt2020==0.f" in final_scene,
            "final replacement no longer gates on the cached BT.2020 scene domain")
    require("shader_injection.scene_path_active=1.f;" in final_scene,
            "final replacement no longer records current-frame scene execution")


def verify_ready_variant_gates(addon: str, variants: str) -> None:
    for callback in (
            "OnReplaceLutBuilder",
            "OnReplaceSceneColorGrade",
            "OnReplaceFinalSceneUiPq"):
        callback_body = compact(extract_function(addon, callback))
        require("pipeline_variants::HasReadyCustomPath(command_list)"
                in callback_body,
                f"{callback} no longer fails open until all mandatory native-path contracts are ready")

    readiness = compact(extract_function(variants, "HasReadyCustomPath"))
    readiness_markers = (
        "command_list==nullptr",
        "command_list->get_device()==nullptr",
        "data=FindDevice(",
        "returnDeviceHasReadyCustomPath(data);",
    )
    for marker in readiness_markers:
        require(marker in readiness,
                f"custom-path readiness marker is missing: {marker}")

    device_readiness = compact(extract_function(
        variants,
        "DeviceHasReadyCustomPath"))
    for marker in (
            "observed_shader_contract_mismatch_mask.load(std::memory_order_acquire)",
            "observed_shader_contract_mask.load(std::memory_order_acquire)",
            "observed_layout_contract_mask.load(std::memory_order_acquire)",
            "kMandatoryCustomPathContractMask",
            "HasCompleteVariantSet(entry.second)"):
        require(marker in device_readiness,
                f"per-device custom-path readiness marker is missing: {marker}")

    any_readiness = compact(extract_function(
        variants,
        "HasAnyReadyCustomPath"))
    for marker in (
            "std::shared_locklock(devices_mutex);",
            "snapshot.push_back(data);",
            "DeviceHasReadyCustomPath(data)"):
        require(marker in any_readiness,
                f"thread-safe global readiness marker is missing: {marker}")


def verify_per_shader_compatibility_gate(addon: str, variants: str) -> None:
    source = compact(variants)
    require(
        "kMandatoryCustomPathContractMask="
        "kNativeLutBuilderContractBit|kSceneColorGradeContractBit|"
        "kFinalSceneUiPqContractBit;" in source,
        "mandatory custom path no longer requires LUT, color-grade, and final shader contracts")
    require(
        "(kMandatoryCustomPathContractMask&kIntroOutputContractBit)==0u"
        in source,
        "provisional intro shader became a mandatory custom-path dependency")
    for marker in (
            "std::atomic_uint32_tobserved_shader_contract_mask=0u;",
            "std::atomic_uint32_tobserved_layout_contract_mask=0u;",
            "std::atomic_uint32_tobserved_shader_contract_mismatch_mask=0u;"):
        require(marker in source,
                f"per-device compatibility state is missing: {marker}")

    contract_bits = compact(extract_function(variants, "ShaderContractBit"))
    for marker in (
            "index<supported_build::kCandidateShaders.size()",
            "kCandidateShaders[index].crc32==crc32",
            "return1u<<index;",
            "return0u;"):
        require(marker in contract_bits,
                f"candidate shader-bit mapping marker is missing: {marker}")

    complete_variants = compact(extract_function(
        variants,
        "HasCompleteVariantSet"))
    for marker in (
            "cached.pipelines.begin()",
            "cached.pipelines.end()",
            "pipeline!=VK_NULL_HANDLE"):
        require(marker in complete_variants,
                f"seven-variant completeness marker is missing: {marker}")

    module_hook = compact(extract_function(
        variants,
        "HookCreateShaderModule"))
    module_markers = (
        "candidate=FindCandidateShaderContract(hash);",
        "if(candidate==nullptr)returnresult;",
        "create_info->codeSize!=candidate->original_byte_size",
        "observed_shader_contract_mismatch_mask.fetch_or(",
        "observed_shader_contract_mask.fetch_or(",
        "if(hash!=supported_build::kNativeLutBuilderShaderCrc)returnresult;",
        "data->shader_hashes[*shader_module]=hash;",
    )
    for marker in module_markers:
        require(marker in module_hook,
                f"shader CRC-and-size compatibility marker is missing: {marker}")
    require(
        module_hook.find("create_info->codeSize!=candidate->original_byte_size")
        < module_hook.find("observed_shader_contract_mask.fetch_or("),
        "a mismatched shader size can be marked compatible")
    require(
        module_hook.find("observed_shader_contract_mask.fetch_or(")
        < module_hook.find(
            "if(hash!=supported_build::kNativeLutBuilderShaderCrc)returnresult;"),
        "non-LUT mandatory shaders are not persisted in the observed mask")

    layout_record = compact(extract_function(
        variants,
        "RecordLayoutContract"))
    for marker in (
            "device->get_api()!=reshade::api::device_api::vulkan",
            "contract_bit=ShaderContractBit(shader_crc32);",
            "if(contract_bit==0u)return;",
            "observed_layout_contract_mask.fetch_or("):
        require(marker in layout_record,
                f"captured-layout compatibility marker is missing: {marker}")

    pass_compatibility = compact(extract_function(
        variants,
        "DeviceHasCompatiblePass"))
    for marker in (
            "contract_bit=ShaderContractBit(shader_crc32);",
            "observed_shader_contract_mismatch_mask.load(std::memory_order_acquire)",
            "observed_shader_contract_mask.load(std::memory_order_acquire)",
            "observed_layout_contract_mask.load(std::memory_order_acquire)"):
        require(marker in pass_compatibility,
                f"per-pass compatibility marker is missing: {marker}")

    addon_compact = compact(addon)
    for crc_name in (
            "kNativeLutBuilderShaderCrc",
            "kSceneColorGradeShaderCrc",
            "kFinalSceneUiPqShaderCrc"):
        require(
            "pipeline_variants::RecordLayoutContract("
            f"device,supported_build::{crc_name});" in addon_compact,
            f"captured layout is not recorded for mandatory pass {crc_name}")
    intro = compact(extract_function(addon, "OnReplaceIntro"))
    require(
        "pipeline_variants::HasCompatiblePass("
        "command_list,supported_build::kIntroOutputShaderCrc)" in intro,
        "optional intro replacement can execute without its own exact shader-and-layout contract")
    require("pipeline_variants::HasReadyCustomPath(command_list)" in intro,
            "provisional intro path no longer preserves the accepted startup gate on the complete gameplay HDR chain")
    require(
        "!pipeline_variants::HasAnyReadyCustomPath()" in addon_compact,
        "settings UI no longer exposes an incompatible-build fail-open warning")

    bind = compact(extract_function(variants, "HookCmdBindPipeline"))
    require("if(!DeviceHasReadyCustomPath(data))return;" in bind,
            "custom LUT substitution no longer fails open on incomplete per-device contracts")
    require("!HasCompleteVariantSet(found->second)" in bind,
            "custom LUT substitution no longer requires its exact seven-pipeline cache")

    require("runtime_contract::IsSupportedExecutable" not in source,
            "exact executable hash gate remains in the exact-native pipeline owner")
    require(source.count("runtime_contract::IsTargetExecutable()") >= 2,
            "name-only target-process gate is missing from native hook setup")


def verify_deferred_peak_refresh(addon: str) -> None:
    addon_compact = compact(addon)
    require("std::atomic_boolswapchain_runtime_ready=false;" in addon_compact,
            "swapchain runtime readiness state is missing")
    require("std::atomic_boolpeak_refresh_pending=false;" in addon_compact,
            "deferred peak-refresh state is missing")

    init_swapchain = compact(extract_function(addon, "OnInitSwapchain"))
    require("swapchain_runtime_ready.store(false,std::memory_order_release);"
            in init_swapchain,
            "swapchain initialization no longer starts in a not-ready state")
    require("peak_refresh_pending.store("
            "peak_brightness_source<PEAK_SOURCE_MANUAL,"
            "std::memory_order_release);" in init_swapchain,
            "automatic peak detection is not queued during swapchain initialization")
    require("RefreshDetectedPeak(" not in init_swapchain,
            "DXGI monitor enumeration returned to the Vulkan init_swapchain callback")

    present = compact(extract_function(addon, "OnPresent"))
    present_markers = (
        "swapchain_runtime_ready.store(true,std::memory_order_release);",
        "peak_refresh_pending.exchange(false,std::memory_order_acq_rel)",
        "RefreshDetectedPeak(swapchain);",
    )
    for marker in present_markers:
        require(marker in present,
                f"first-Present deferred peak-refresh marker is missing: {marker}")

    destroy_swapchain = compact(extract_function(addon, "OnDestroySwapchain"))
    require("swapchain_runtime_ready.store(false,std::memory_order_release);"
            in destroy_swapchain,
            "swapchain destruction no longer clears runtime readiness")
    require("peak_refresh_pending.store(false,std::memory_order_release);"
            in destroy_swapchain,
            "swapchain destruction no longer cancels deferred peak detection")


def verify_layout_filter(addon: str) -> None:
    uncommented = remove_comments(addon)
    require(re.search(
                r"allow_multiple_push_constants\s*=\s*false\s*;",
                uncommented) is not None,
            "blanket multiple-push-constant injection was re-enabled")
    require(re.search(
                r"on_create_pipeline_layout\s*=\s*&?\s*"
                r"IsCapturedTargetLayout\s*;",
                uncommented) is not None,
            "captured exact-layout filter is not assigned to shader injection")
    require(re.search(
                r"on_init_pipeline_layout\s*=\s*&?\s*"
                r"IsInjectedTargetLayout\s*;",
                uncommented) is not None,
            "injected exact-layout filter is not assigned to layout initialization")

    layout_filter = compact(extract_function(
        addon,
        "MatchesCapturedTargetLayout"))
    for marker in (
            "device->get_api()!=reshade::api::device_api::vulkan",
            "parameters.size()==3u",
            "parameters.size()==4u",
            "LUT_SET_0",
            "LUT_SET_1",
            "FINAL_SET_0",
            "FINAL_SET_1",
            "INTRO_SET_0",
            "INTRO_SET_1",
            "INTRO_SET_2"):
        require(marker in layout_filter,
                f"captured exact-layout filter marker is missing: {marker}")
    require("COLOR_GRADE_SET_0" not in layout_filter
            and "COLOR_GRADE_SET_1" not in layout_filter,
            "push-free color grade returned to the injection-layout whitelist")

    create_filter = compact(extract_function(addon, "IsCapturedTargetLayout"))
    require(
        "MatchesCapturedTargetLayout(device,parameters,4u)" in create_filter
        or "MatchesCapturedTargetLayout(device,view,4u)" in create_filter,
            "create-layout filter no longer matches the four-DWORD native range")
    init_filter = compact(extract_function(addon, "IsInjectedTargetLayout"))
    require("MatchesCapturedTargetLayout(device,parameters,20u)"
            in init_filter,
            "init-layout filter no longer verifies the injected 20-DWORD range")


def verify_pipeline_variants(addon: str, variants: str) -> None:
    variants_compact = compact(variants)
    require("kFirstCustomToneMapType=1u;" in variants_compact,
            "exact-native variants no longer reserve mode 0 for the game pipeline")
    require("kLastCustomToneMapType=7u;" in variants_compact,
            "exact-native custom-mode range drifted")
    require("kVariantCount=kLastCustomToneMapType-kFirstCustomToneMapType+1u;"
            in variants_compact,
            "exact-native variant count no longer derives to seven custom modes")
    require("std::atomic_uint32_ttone_map_type=0u;" in variants_compact,
            "exact-native pipeline manager no longer initializes to original mode 0")

    embedded_variants = re.findall(
        r"\b(__tonemapper_(?:psychov(?:17|22|24|25|30)|renodrt|sdr_extended))\b",
        remove_comments(variants))
    require(embedded_variants == [
                "__tonemapper_psychov17",
                "__tonemapper_psychov22",
                "__tonemapper_psychov24",
                "__tonemapper_psychov25",
                "__tonemapper_psychov30",
                "__tonemapper_renodrt",
                "__tonemapper_sdr_extended",
            ],
            f"seven precreated mode bytecodes drifted: {embedded_variants}")

    create_exact = compact(extract_function(variants, "CreateExactVariant"))
    create_markers = (
        "VkPipelineShaderStageCreateInforeplacement_stage=original.stage;",
        "replacement_stage.module=replacement_module;",
        "VkComputePipelineCreateInfovariant=original;",
        "variant.stage=replacement_stage;",
        "data->create_compute_pipelines(",
    )
    for marker in create_markers:
        require(marker in create_exact,
                f"exact VkComputePipelineCreateInfo clone marker is missing: {marker}")
    require(set(re.findall(r"\bvariant\.([A-Za-z_]\w*)=", create_exact)) == {"stage"},
            "exact-native variant mutates VkComputePipelineCreateInfo fields other than stage")
    require(set(re.findall(
                r"\breplacement_stage\.([A-Za-z_]\w*)=",
                create_exact)) == {"module"},
            "exact-native variant mutates shader-stage fields other than module")

    combined = remove_comments(addon + "\n" + variants)
    require("AddRuntimeReplacement" not in combined,
            "native LUT variants must not use AddRuntimeReplacement")
    require("RemoveRuntimeReplacements" not in combined,
            "native LUT variants must not use RemoveRuntimeReplacements")

    bind = compact(extract_function(variants, "HookCmdBindPipeline"))
    bind_markers = (
        "selected=tone_map_type.load(",
        "selected<kFirstCustomToneMapType",
        "selected>kLastCustomToneMapType",
        "data->variants.find(reinterpret_cast<VkPipeline>(pipeline.handle))",
        "pipelines[selected-kFirstCustomToneMapType]",
        "command_list->bind_pipeline(",
        "reshade::api::pipeline_stage::all_compute",
    )
    for marker in bind_markers:
        require(marker in bind,
                f"bind-time exact-native selection marker is missing: {marker}")

    destroy_cached = compact(extract_function(
        variants,
        "DestroyCachedVariants"))
    require("data->destroy_pipeline(data->device,pipeline,allocator);"
            in destroy_cached,
            "cached exact-native VkPipelines are not destroyed")
    require("pipeline=VK_NULL_HANDLE;" in destroy_cached,
            "destroyed cached pipeline handles are not cleared")

    destroy_pipeline = compact(extract_function(variants, "OnDestroyPipeline"))
    require("data->variants.erase(found);" in destroy_pipeline
            and "DestroyCachedVariants(data,&cached);" in destroy_pipeline,
            "original-pipeline retirement no longer retires its variants")

    destroy_device = compact(extract_function(variants, "OnDestroyDevice"))
    require("data->variants.clear();" in destroy_device
            and "DestroyCachedVariants(data,&cached);" in destroy_device,
            "device retirement no longer drains exact-native variants")

    late_lifecycle = compact(extract_function(variants, "UseLate"))
    for marker in (
            "register_event<reshade::addon_event::destroy_pipeline>(OnDestroyPipeline);",
            "register_event<reshade::addon_event::bind_pipeline>(HookCmdBindPipeline);",
            "unregister_event<reshade::addon_event::bind_pipeline>(HookCmdBindPipeline);",
            "unregister_event<reshade::addon_event::destroy_pipeline>(OnDestroyPipeline);"):
        require(marker in late_lifecycle,
                f"exact-native lifecycle event marker is missing: {marker}")

    addon_compact = compact(addon)
    reset_swapchain = compact(extract_function(
        addon,
        "ResetSwapchainPathState"))
    require(
        "pipeline_variants::SetToneMapType("
        "DOOM_ETERNAL_TONEMAP_VANILLA);" in reset_swapchain,
        "swapchain retirement no longer resets exact-native selection to mode 0")

    apply_selection = compact(extract_function(
        addon,
        "ApplyRequestedToneMapSelection"))
    owner_selection = (
        "pipeline_variants::SetToneMapType("
        "native_hdr_output_available.load(std::memory_order_acquire)"
        "&&shader_injection.native_hdr_active!=0.f"
        "&&IsCustomToneMapSelected()"
        "?requested_tone_map_type"
        ":DOOM_ETERNAL_TONEMAP_VANILLA);"
    )
    require(owner_selection in apply_selection,
            "bind-time custom selection is not gated by active native HDR ownership")
    lut_entry = re.search(
        r"\{supported_build::kNativeLutBuilderShaderCrc,\{(.*?)\}\},"
        r"\{supported_build::kSceneColorGradeShaderCrc,",
        addon_compact)
    require(lut_entry is not None,
            "native LUT custom-shader tracking entry is missing")
    require(".code=" not in lut_entry.group(1),
            "mode 0 no longer retains the original native LUT pipeline")

    early = addon_compact.find("pipeline_variants::UseEarly(reason)")
    shader_use = addon_compact.find(
        "renodx::mods::shader::Use(reason,custom_shaders,&shader_injection)",
        early)
    late = addon_compact.find("pipeline_variants::UseLate(reason)", shader_use)
    require(early >= 0 and shader_use > early and late > shader_use,
            "exact-native hook, shader tracking, and late bind ordering drifted")


def verify_soft_peak_source(final_shader: str) -> None:
    source = remove_comments(final_shader)
    source_compact = compact(final_shader)
    native_srgb_decode = compact(extract_function(final_shader, "_24"))
    require("_23<=0.040449999272823333740234375" in native_srgb_decode
            and "_147=_23/12.9200000762939453125;" in native_srgb_decode
            and "2.400000095367431640625" in native_srgb_decode,
            "final input decode no longer preserves the captured native sRGB transfer")
    require("RENODX_TONE_MAP_TYPE" not in native_srgb_decode
            and "GammaSafe" not in native_srgb_decode,
            "custom tone-map gamma decoding returned to the native sRGB helper")

    initial_scene = (
        "vec3_723=mix(_697.xyz,"
        "_632.SampleLevel(_636,_473.xy,0.0).xyz,_445._m3.zzz);"
        "_723=max(vec3(0.0),_723);"
    )
    require(initial_scene in source_compact,
            "final scene initialization no longer clamps the mixed _723 carrier")
    require("_723=max(vec3(0.0),_697.xyz);" not in source_compact,
            "final scene initialization regressed to discarding the mixed carrier")

    patterns = (
        (r"max\s*\(\s*renodx::math::ZeroNaN\s*\([^)]*\)\s*,\s*"
         r"0(?:\.0*)?[fF]?\s*\.xxx\s*\)",
         "NaN and negative scene sanitization"),
        (r"renodx_peak_nits\s*=\s*max\s*\(\s*"
         r"RENODX_PEAK_WHITE_NITS\s*,\s*1(?:\.0*)?[fF]?\s*\)",
         "selected peak floor"),
        (r"min\s*\(\s*[^,]+\s*,\s*\(\s*renodx_peak_nits\s*\*\s*"
         r"65536(?:\.0*)?[fF]?\s*\)\s*\.xxx\s*\)",
         "finite positive-infinity stress cap"),
        (r"renodx_peak_knee\s*=\s*renodx_peak_nits\s*\*\s*"
         r"0\.9(?:0*)?[fF]?", "90% peak knee"),
        (r"if\s*\(\s*renodx_scene_max\s*>\s*renodx_peak_knee\s*\)",
         "below-knee identity branch"),
        (r"1(?:\.0*)?[fF]?\s*-\s*exp\s*\(\s*-\s*renodx_overshoot\s*\)",
         "soft exponential shoulder"),
        (r"\*=\s*renodx_compressed_max\s*/\s*renodx_scene_max\s*;",
         "uniform hue-preserving RGB scale"),
    )
    for pattern, behavior in patterns:
        require(re.search(pattern, source) is not None,
                f"final soft-peak source contract lost {behavior}")


def verify_source_contract(source_dir: Path) -> None:
    shared = (source_dir / "shared.h").read_text(encoding="utf-8")
    common = (source_dir / "common.slang").read_text(encoding="utf-8")
    tonemapper = (source_dir / "tonemapper_0x7EAD74D2.comp.slang").read_text(
        encoding="utf-8")
    colorgrade = (source_dir / "colorgrade_0x0EBF1051.comp.slang").read_text(
        encoding="utf-8")
    final_shader = (source_dir / "final_0x36EAB036.comp.slang").read_text(
        encoding="utf-8")
    addon = (source_dir / "addon.cpp").read_text(encoding="utf-8")
    variants = (source_dir / "pipeline_variants.hpp").read_text(
        encoding="utf-8")

    verify_mode_ids(shared)
    verify_default_tone_mapper(addon)
    verify_mapper_source(common, tonemapper)
    verify_colorgrade_source(colorgrade)
    verify_cached_scene_handoff(addon)
    verify_ready_variant_gates(addon, variants)
    verify_per_shader_compatibility_gate(addon, variants)
    verify_deferred_peak_refresh(addon)
    verify_layout_filter(addon)
    verify_pipeline_variants(addon, variants)
    verify_soft_peak_source(final_shader)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--source-dir", required=True, type=Path)
    args = parser.parse_args()

    verify_sdr_extension()
    verify_soft_peak_math()
    verify_reference_units_math()
    verify_native_shadow_match_math()
    verify_source_contract(args.source_dir.resolve())
    print("DOOM Eternal deterministic math/behavior contract: PASS")


if __name__ == "__main__":
    main()

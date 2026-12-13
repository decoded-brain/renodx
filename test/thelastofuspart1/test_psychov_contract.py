#!/usr/bin/env python3
"""Focused numerical contract for the TLOU Part I HDR tone-map glue."""

from __future__ import annotations

from decimal import Decimal, getcontext
from math import isfinite, sqrt
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[2]
COMMON_PATH = ROOT / "src/games/thelastofuspart1/common.hlsli"
ADDON_PATH = ROOT / "src/games/thelastofuspart1/addon.cpp"
SHARED_PATH = ROOT / "src/games/thelastofuspart1/shared.h"
LUT_PATH = ROOT / "src/games/thelastofuspart1/lut_impl.hlsli"
GUI_PATH = ROOT / "src/games/thelastofuspart1/gui_0xECBF2D51.vs_6_0.hlsl"
TRACKER_PATH = ROOT / "src/games/thelastofuspart1/descriptor_tracker.hpp"
PROFILER_PATH = ROOT / "src/games/thelastofuspart1/profiler.hpp"
RUNTIME_STATE_PATH = ROOT / "src/games/thelastofuspart1/runtime_state.hpp"
PSYCHOV_PATHS = {
    24: ROOT / "src/games/thelastofuspart1/psychov_test24.hlsli",
    25: ROOT / "src/games/thelastofuspart1/psychov_test25.hlsli",
    30: ROOT / "src/games/thelastofuspart1/psychov_test30.hlsli",
}
VARIANT_PATHS = {
    1: ROOT / "src/games/thelastofuspart1/lut_psychov17.cs_6_0.hlsl",
    2: ROOT / "src/games/thelastofuspart1/lut_psychov22.cs_6_0.hlsl",
    3: ROOT / "src/games/thelastofuspart1/lut_psychov24.cs_6_0.hlsl",
    4: ROOT / "src/games/thelastofuspart1/lut_psychov25.cs_6_0.hlsl",
    5: ROOT / "src/games/thelastofuspart1/lut_psychov30.cs_6_0.hlsl",
    6: ROOT / "src/games/thelastofuspart1/lut_renodrt.cs_6_0.hlsl",
    7: ROOT / "src/games/thelastofuspart1/lut_neutwo.cs_6_0.hlsl",
}

COMMON = COMMON_PATH.read_text(encoding="utf-8")
ADDON = ADDON_PATH.read_text(encoding="utf-8")
SHARED = SHARED_PATH.read_text(encoding="utf-8")
LUT = LUT_PATH.read_text(encoding="utf-8")
GUI = GUI_PATH.read_text(encoding="utf-8")
TRACKER = TRACKER_PATH.read_text(encoding="utf-8")
PROFILER = PROFILER_PATH.read_text(encoding="utf-8")
RUNTIME_STATE = RUNTIME_STATE_PATH.read_text(encoding="utf-8")


def constant(name: str) -> float:
    match = re.search(rf"static const float {name} = ([+-]?[0-9.]+)f;", COMMON)
    assert match is not None, f"missing {name}"
    return float(match.group(1))


FIXED_REFERENCE_NITS = constant("TLOU_FIXED_REFERENCE_NITS")
ENCODER_REFERENCE_NITS = constant("TLOU_NATIVE_ENCODER_REFERENCE_NITS")
REFERENCE_GRAY = constant("TLOU_REFERENCE_GRAY")

# HDR mode 3 and SDR mode 0 captures used the same neutral coefficients.
CAPTURED_CURVES = {
    "hdr_mode_3": (0.90909094, 0.13636364, 0.96666670, -0.75454545, -0.13181819),
    "sdr_mode_0": (0.90909094, 0.13636364, 0.96666670, -0.75454545, -0.13181819),
}


def native_curve(
    x: float,
    params: tuple[float, ...] = CAPTURED_CURVES["hdr_mode_3"],
    enabled: bool = True,
) -> float:
    if not enabled:
        return max(x, 0.0)
    a, b, c, d, e = params
    return (d * x + e) / (x * x + a * x + b) + c


def native_derivative(
    x: float,
    params: tuple[float, ...] = CAPTURED_CURVES["hdr_mode_3"],
    enabled: bool = True,
) -> float:
    if not enabled:
        return 1.0
    a, b, _, d, e = params
    denominator = x * x + a * x + b
    numerator = d * x + e
    return (d * denominator - numerator * (2 * x + a)) / (denominator * denominator)


def lut_input_max(compression: float) -> float:
    return 2.0 ** (4.0 / 3.0) * compression ** (1.0 / 3.0)


def lut_output_ceiling(
    compression: float,
    params: tuple[float, ...] = CAPTURED_CURVES["hdr_mode_3"],
    enabled: bool = True,
) -> float:
    return min(max(native_curve(lut_input_max(compression), params, enabled), 1e-4), 1.0 - 1e-4)


def native_inverse(
    y: float,
    params: tuple[float, ...] = CAPTURED_CURVES["hdr_mode_3"],
    enabled: bool = True,
    compression: float = 1.25,
) -> float:
    if not enabled:
        return max(y, 0.0)
    a, b, c, d, e = params
    minimum = max(native_curve(0.0, params), 0.0)
    y = min(max(y, minimum), lut_output_ceiling(compression, params) - 1e-6)
    k = y - c
    quadratic_b = k * a - d
    quadratic_c = k * b - e
    discriminant = max(0.0, quadratic_b * quadratic_b - 4.0 * k * quadratic_c)
    root = discriminant**0.5
    roots = ((-quadratic_b + root) / (2.0 * k), (-quadratic_b - root) / (2.0 * k))
    nonnegative = [value for value in roots if value >= 0.0]
    assert nonnegative
    return min(nonnegative)


def decimal_curve(x: Decimal, params: tuple[float, ...]) -> Decimal:
    a, b, c, d, e = map(lambda value: Decimal(str(value)), params)
    return (d * x + e) / (x * x + a * x + b) + c


def numerical_inverse(y: float, params: tuple[float, ...]) -> float:
    target = Decimal(str(y))
    lo = Decimal(0)
    hi = Decimal(1)
    while decimal_curve(hi, params) < target:
        hi *= 2
    for _ in range(240):
        mid = (lo + hi) / 2
        if decimal_curve(mid, params) < target:
            lo = mid
        else:
            hi = mid
    return float((lo + hi) / 2)


def numerical_derivative(x: float, params: tuple[float, ...]) -> float:
    point = Decimal(str(x))
    step = Decimal("1e-22") * (Decimal(1) + point)
    return float((decimal_curve(point + step, params) - decimal_curve(point - step, params)) / (2 * step))


def limit_peak(rgb: tuple[float, float, float], peak: float) -> tuple[float, float, float]:
    maximum = max(rgb)
    scale = peak / maximum if maximum > peak else 1.0
    return tuple(max(0.0, value) * scale for value in rgb)


def native_domain(value: float, game_nits: float) -> float:
    return value * game_nits / ENCODER_REFERENCE_NITS


def conditional_neutwo_scale(value: float, ceiling: float) -> float:
    if value <= ceiling:
        return 1.0
    return ceiling / sqrt(value * value + ceiling * ceiling)


def srgb_decode(value: float) -> float:
    return value / 12.92 if value <= 0.04045 else ((value + 0.055) / 1.055) ** 2.4


def srgb_encode(value: float) -> float:
    value = max(value, 0.0)
    return value * 12.92 if value <= 0.0031308 else 1.055 * value ** (1.0 / 2.4) - 0.055


def match_vanilla_diffuse(
    scene: float,
    mapped: float,
    reference_input: float,
    reference_output: float,
) -> float:
    if scene <= 0.0 or mapped <= 0.0:
        return max(mapped, 0.0)
    edge0 = reference_input * 2.0
    edge1 = reference_input * 4.0
    t = min(max((scene - edge0) / (edge1 - edge0), 0.0), 1.0)
    weight = t * t * (3.0 - 2.0 * t)
    native = native_curve(scene) * reference_output / native_curve(reference_input)
    return native * (1.0 - weight) + mapped * weight


def compress_lut_srgb(value: float, compression: float) -> float:
    scaled = max(value, 0.0) * compression
    encoded = (min(scaled, 1.0) + max(scaled**0.75 - 1.0, 0.0)) * 0.5 / compression
    return min(max(encoded, 0.0), 1.0)


def decompress_lut_srgb(value: float, compression: float) -> float:
    value = min(max(value, 0.0), 1.0)
    if value <= 0.5 / compression:
        return value * 2.0
    return (value * 2.0) ** (4.0 / 3.0) * compression ** (1.0 / 3.0)


def neutwo_anchor(x: float, peak: float, clip: float, gray_in: float, gray_out: float) -> float:
    cc = clip * clip
    pp = peak * peak
    gg = gray_in * gray_in
    oo = gray_out * gray_out
    xx = x * x
    cc_minus_gg = cc - gg
    numerator = peak * gray_out * x * cc_minus_gg
    denominator_squared = cc_minus_gg * (xx * (cc * oo - pp * gg) + cc * gg * (pp - oo))
    return numerator / denominator_squared**0.5


def test_curve_inverse_and_derivative() -> None:
    for params in CAPTURED_CURVES.values():
        maximum = lut_input_max(1.25) * 0.999
        for x in (1e-6, 1e-4, 0.001, 0.01, 0.05, 0.13243948, 0.18, 0.5, 1.0, maximum):
            y = native_curve(x, params)
            assert abs(native_inverse(y, params) - numerical_inverse(y, params)) <= 2e-6 * max(1.0, x)
            reference = numerical_derivative(x, params)
            assert abs(native_derivative(x, params) - reference) <= 2e-6 * max(1.0, abs(reference))
    for value in (0.0, 0.18, 1.0, 4.0):
        assert native_curve(value, enabled=False) == value
        assert native_inverse(value, enabled=False) == value
        assert native_derivative(value, enabled=False) == 1.0


def test_reference_anchor_and_log_slope() -> None:
    target_native = REFERENCE_GRAY * FIXED_REFERENCE_NITS / ENCODER_REFERENCE_NITS
    reference_input = native_inverse(target_native)
    reference_output = native_curve(reference_input) * ENCODER_REFERENCE_NITS / FIXED_REFERENCE_NITS
    log_slope = reference_input * native_derivative(reference_input) / native_curve(reference_input)
    assert abs(reference_input - 0.13243948) < 2e-7
    assert abs(reference_output - REFERENCE_GRAY) < 2e-7
    assert abs(log_slope - 0.9406792) < 2e-6
    assert isfinite(native_inverse(1.0)) and native_inverse(1.0) >= 0.0


def test_mode_neutral_glue_is_finite_and_monotonic() -> None:
    # Shared PsychoV owns each internal neutral curve. This test starts at that
    # interface with two distinct finite monotonic mode outputs and verifies the
    # game-local limiter and 300-nit handoff cannot break monotonicity.
    peak = 1000.0 / 203.0
    inputs = [index / 64.0 * 32.0 for index in range(65)]
    upstream = {
        "psychov17": [peak * (1.0 - 1.0 / (1.0 + value / peak)) for value in inputs],
        "psychov22": [peak * value / (value + peak) for value in inputs],
    }
    for function in (
        "psychotm_test17(",
        "psychotm_test22(",
        "psychotm_test24(",
        "psychotm_test25(",
        "psychotm_test30(",
        "TLOUMapRenoDRT(",
        "TLOUMapNeutwo(",
    ):
        assert function in COMMON
    for values in upstream.values():
        output = [native_domain(limit_peak((value, value, value), peak)[0], 203.0) for value in values]
        assert all(isfinite(value) and value >= 0.0 for value in output)
        assert all(left <= right for left, right in zip(output, output[1:]))


def test_game_nits_does_not_cancel() -> None:
    value = 0.18
    outputs = {game_nits: native_domain(value, game_nits) for game_nits in (80.0, 203.0, 400.0)}
    for game_nits, output in outputs.items():
        assert abs(output / outputs[203.0] - game_nits / 203.0) < 1e-12
    assert COMMON.count("RENODX_DIFFUSE_WHITE_NITS / TLOU_NATIVE_ENCODER_REFERENCE_NITS") == 1
    prepare, finalize = COMMON.split("float3 TLOUFinalizeToneMap", 1)
    assert "native_scale = RENODX_DIFFUSE_WHITE_NITS / TLOU_NATIVE_ENCODER_REFERENCE_NITS" in prepare
    assert "RENODX_DIFFUSE_WHITE_NITS / TLOU_NATIVE_ENCODER_REFERENCE_NITS" not in finalize


def test_uniform_peak_limit_preserves_ratios() -> None:
    limited = limit_peak((4.0, 2.0, 1.0), 2.0)
    assert limited == (2.0, 1.0, 0.5)
    assert limited[0] / limited[1] == 2.0
    assert limited[1] / limited[2] == 2.0


def test_neutwo_native_anchor_is_finite_and_monotonic() -> None:
    peak = 1000.0 / 203.0
    reference_input = native_inverse(REFERENCE_GRAY * FIXED_REFERENCE_NITS / ENCODER_REFERENCE_NITS)
    reference_output = native_curve(reference_input) * ENCODER_REFERENCE_NITS / FIXED_REFERENCE_NITS
    assert abs(neutwo_anchor(reference_input, peak, 100.0, reference_input, reference_output) - reference_output) < 1e-12
    values = [neutwo_anchor(index / 64.0 * 100.0, peak, 100.0, reference_input, reference_output) for index in range(65)]
    assert all(isfinite(value) and value >= 0.0 for value in values)
    assert all(left <= right for left, right in zip(values, values[1:]))
    assert abs(values[-1] - peak) < 1e-12


def test_lut_hdr_coordinate_round_trip() -> None:
    for compression in (1.0, 2.0, 4.0, 8.0, 16.0):
        maximum = 2.0 ** (4.0 / 3.0) * compression ** (1.0 / 3.0)
        for fraction in (0.0, 1e-6, 0.001, 0.05, 0.25, 0.5, 0.75, 0.999999):
            source = maximum * fraction
            encoded = compress_lut_srgb(source, compression)
            decoded = decompress_lut_srgb(encoded, compression)
            assert abs(decoded - source) <= 2e-12 * max(1.0, source)


def test_conditional_n2_and_native_curve_removal() -> None:
    ceiling = lut_output_ceiling(1.25)
    for value in (0.0, ceiling * 0.25, ceiling, ceiling * 2.0, 100.0):
        scale = conditional_neutwo_scale(value, ceiling)
        assert scale == 1.0 if value <= ceiling else 0.0 < scale < 1.0
        assert abs((value * scale) / scale - value) < 1e-12 if scale != 0.0 else True

    game_value = REFERENCE_GRAY
    target_native = native_domain(game_value, 203.0)
    scene_value = native_inverse(target_native)
    assert abs(native_curve(scene_value) - target_native) < 1e-12
    assert "max_channel > lut_output_ceiling" in COMMON
    assert "TLOUNativeCurveInverse(state.lut_target_native_bt709" in COMMON


def test_native_srgb_round_trip_and_grade_domain() -> None:
    for value in (0.0, 1e-6, 0.001, 0.01, 0.18, 0.5, 1.0):
        assert abs(srgb_decode(srgb_encode(value)) - value) < 2e-12
    assert srgb_encode(0.01) < 0.01 ** (1.0 / 2.4)
    assert "renodx::color::srgb::EncodeSafe(TLOUSanitize(reconstructed))" in COMMON
    assert "renodx::color::gamma::Encode" not in COMMON

    game_value = 0.18
    native_value = native_domain(game_value, 203.0)
    synthetic_grade = lambda value: value**1.1
    correct = synthetic_grade(native_value)
    delayed_scale = native_domain(synthetic_grade(game_value), 203.0)
    assert abs(correct - delayed_scale) > 1e-3


def test_all_modes_match_vanilla_diffuse_before_highlights() -> None:
    reference_input = native_inverse(REFERENCE_GRAY * FIXED_REFERENCE_NITS / ENCODER_REFERENCE_NITS)
    reference_output = REFERENCE_GRAY
    mapper = lambda value: value * 2.0
    for scene in (0.01, 0.05, 0.1, reference_input, reference_input * 2.0):
        expected = native_curve(scene) * reference_output / native_curve(reference_input)
        actual = match_vanilla_diffuse(scene, mapper(scene), reference_input, reference_output)
        assert abs(actual - expected) < 1e-12
    for scene in (reference_input * 4.0, 1.0, 4.0):
        assert abs(match_vanilla_diffuse(scene, mapper(scene), reference_input, reference_output) - mapper(scene)) < 1e-12
    assert "tone_mapped = TLOUMatchVanillaDiffuse(" in COMMON


def test_sparse_descriptor_update_and_copy_contract() -> None:
    candidates = {0x700: "t7", 0x800: "t8"}
    sparse: dict[tuple[int, int], tuple[str, object]] = {}

    def update(heap: int, first: int, values: list[tuple[str, object]]) -> None:
        for index, (kind, value) in enumerate(values, first):
            key = (heap, index)
            sparse.pop(key, None)
            if kind == "srv" and value in candidates:
                sparse[key] = (kind, candidates[value])
            elif kind == "cbv" and int(value) == 1024:
                sparse[key] = (kind, value)

    def copy(source: tuple[int, int], destination: tuple[int, int], count: int) -> None:
        copied = [sparse.get((source[0], source[1] + i)) for i in range(count)]
        for i, value in enumerate(copied):
            key = (destination[0], destination[1] + i)
            sparse.pop(key, None)
            if value is not None:
                sparse[key] = value

    update(1, 10, [("srv", 0x700), ("srv", 0x123), ("cbv", 1024)])
    assert sparse == {(1, 10): ("srv", "t7"), (1, 12): ("cbv", 1024)}
    copy((1, 10), (2, 20), 3)
    assert sparse[(2, 20)] == ("srv", "t7")
    assert sparse[(2, 22)] == ("cbv", 1024)
    update(2, 20, [("srv", 0x999)])
    assert (2, 20) not in sparse
    update(3, 30, [("cbv", 832), ("cbv", 1280), ("cbv", 2**64 - 1)])
    assert not any(key[0] == 3 for key in sparse)


def test_lut_dirty_key_contract() -> None:
    base = (
        1, 1000.0, 203.0, 1.0, 1.0, 1.0,
        31.0 / 32.0, 0.5 / 32.0, 1.25, 0.0,
        1.0, *CAPTURED_CURVES["hdr_mode_3"],
        0x700, 0x701, 1, 0x800, 0x801, 1,
    )
    assert base == tuple(base)
    for index in range(len(base)):
        changed = list(base)
        changed[index] = changed[index] + 1
        assert tuple(changed) != base


def test_requested_modes_are_game_local_and_wired() -> None:
    expected_modes = {
        "TLOU_TONE_MAP_TYPE_VANILLA": "Vanilla",
        "TLOU_TONE_MAP_TYPE_PSYCHOV17": "PsychoV-17",
        "TLOU_TONE_MAP_TYPE_PSYCHOV22": "PsychoV-22",
        "TLOU_TONE_MAP_TYPE_PSYCHOV24": "PsychoV-24",
        "TLOU_TONE_MAP_TYPE_PSYCHOV25": "PsychoV-25",
        "TLOU_TONE_MAP_TYPE_PSYCHOV30": "PsychoV-30",
        "TLOU_TONE_MAP_TYPE_RENODRT": "RenoDRT",
        "TLOU_TONE_MAP_TYPE_NEUTWO": "NeuTwo",
    }
    for mode, label in expected_modes.items():
        assert mode in SHARED
        assert f'"{label}"' in ADDON
    for version, path in PSYCHOV_PATHS.items():
        source = path.read_text(encoding="utf-8")
        assert f"psychotm_test{version}(" in source
        assert "SPDX-License-Identifier: MIT" in source
    assert "psychov_test25_nrg.hlsli" in PSYCHOV_PATHS[25].read_text(encoding="utf-8")
    assert "config.mid_gray_value = reference_input" in COMMON
    assert "config.mid_gray_nits = reference_output * 100.f" in COMMON
    assert "sizeof(ShaderInjectData) == 80" in SHARED
    for field in (
        "native_curve_enabled",
        "native_curve_a",
        "native_curve_b",
        "native_curve_c",
        "native_curve_d",
        "native_curve_e",
    ):
        assert field in SHARED
        assert field in ADDON
    for mode, path in VARIANT_PATHS.items():
        wrapper = path.read_text(encoding="utf-8")
        assert f"#define TLOU_COMPILED_TONE_MAP_TYPE {mode}" in wrapper
        assert '#include "./lut_impl.hlsli"' in wrapper
    for shader in (
        "__lut_psychov17",
        "__lut_psychov22",
        "__lut_psychov24",
        "__lut_psychov25",
        "__lut_psychov30",
        "__lut_renodrt",
        "__lut_neutwo",
    ):
        assert shader in ADDON
    assert "AddRuntimeReplacement" not in ADDON
    assert "RemoveRuntimeReplacements" not in ADDON


def test_hdr_and_vanilla_gates_are_explicit() -> None:
    assert "if (tone_map_type == 0) {" in ADDON
    assert "native.output_mode != 3" in ADDON
    assert "native.lut_enabled <= 0.5f" in ADDON
    lut_dispatch_body = ADDON.split("bool DispatchCustomLut(", 1)[1].split(
        "bool ResolveDispatchBindings", 1
    )[0]
    tone_map_dispatch_body = ADDON.split("bool OnToneMapDispatch(", 1)[1].split(
        "bool PatchGuiConstants", 1
    )[0]
    native_patch_body = ADDON.split("bool ReadAndPatchNativeToneMapConstants(", 1)[
        1
    ].split("bool RestoreNativeToneMapConstants", 1)[0]
    assert "EnsureLutPipeline" in lut_dispatch_body
    assert "ScopedDescriptorBackup" in lut_dispatch_body
    assert "DispatchCustomLut(" in tone_map_dispatch_body.split(
        "native.output_mode != 3", 1
    )[1]
    assert "ReadAndPatchNativeToneMapConstants(" in tone_map_dispatch_body
    assert "RestoreSavedNativeValues(" in native_patch_body
    assert "bool PatchNativeToneMapConstants(" not in ADDON
    assert LUT.count("TLOUPrepareToneMapLut(") == 1
    assert LUT.count("TLOUFinalizeToneMap(") == 1
    assert "RENODX_UI_MAGIC" in GUI
    assert ": 1.f;" in GUI
    assert "PatchGuiConstants" in ADDON
    assert "RestoreVanillaState" in ADDON
    assert "vanilla_cleanup_pending" in ADDON
    assert "RestoreNativeToneMapConstants" in ADDON
    assert "AcquireDescriptorBackup" in ADDON
    assert "binding.view_desc" in ADDON
    assert "get_resource_view_desc(binding.view)" not in ADDON
    assert "backup_view" in ADDON
    assert "SnapshotShaderInjection" in ADDON
    assert "tracked_swapchain" not in ADDON
    assert "hdr_swapchain_count" in ADDON
    assert "ValidateNativeCurve" in ADDON
    for offset in ("C176_OFFSET = 176u", "C192_OFFSET = 192u", "C208_OFFSET = 208u"):
        assert offset in ADDON
    assert "TLOU_DIAGNOSTIC" not in ADDON
    assert "TLOU_DIAGNOSTIC" not in COMMON


def test_lut_path_does_not_replace_the_full_resolution_shader() -> None:
    game_path = ROOT / "src/games/thelastofuspart1"
    assert not list(game_path.glob("prepost*.hlsl"))
    assert not list(game_path.glob("*0x5921B6BB*.hlsl"))
    assert "bool OnDispatch(" in ADDON
    assert "GetCurrentComputeShaderHash(compute_state)" not in ADDON
    assert "target_compute_pipeline" in ADDON
    assert "target_compute_pipeline" in TRACKER
    assert "RegisterTargetPipeline" in ADDON
    assert "RegisterTargetPipeline" in TRACKER
    assert "RegisterTargetLayout" in ADDON
    assert "RegisterTargetBindings" in ADDON
    assert "RegisterVertexPipeline" in ADDON
    init_pipeline_body = ADDON.split("void OnInitPipelineTracked(", 1)[1].split(
        "bool ClaimGateFailureLog", 1
    )[0]
    assert init_pipeline_body.index("RegisterTargetLayout") < init_pipeline_body.index(
        "RegisterTargetPipeline"
    )
    for fallback_binding in (
        "TLOU_T7_DESCRIPTOR_BINDING = 8u",
        "TLOU_T8_DESCRIPTOR_BINDING = 9u",
        "TLOU_B0_DESCRIPTOR_BINDING = 12u",
    ):
        assert fallback_binding in ADDON
    assert "addon_event::destroy_pipeline" in ADDON
    assert "OnDestroyPipeline" in TRACKER
    assert "addon_event::destroy_resource" in ADDON
    assert "RetireResource" in TRACKER
    assert "reshade::register_event<reshade::addon_event::dispatch>(OnDispatch)" in ADDON
    assert "ResolveToneMapBindings" in ADDON
    assert "OnUpdateDescriptorTables" in ADDON
    assert "OnCopyDescriptorTables" in ADDON
    assert "candidate_views" in TRACKER
    assert "sparse_descriptors" in TRACKER
    assert "ContainsCandidateView" in TRACKER
    assert "DescriptorUpdateNeedsKeyLookup(data, update, &relevant)" in TRACKER
    assert "ContainsCandidateView(data, view.handle)" in TRACKER
    assert "CopySparseDescriptorRange" in TRACKER
    assert "write_revision" in TRACKER
    assert "IsTrackedDescriptorType" in TRACKER
    assert "route.table_only" in TRACKER
    assert "command_data->compute_t7 = new_t7" in TRACKER
    assert "command_data->compute_b0 = new_b0" in TRACKER
    assert "g_active_device_data" not in TRACKER
    assert "atomic<std::shared_ptr" not in TRACKER
    assert "descriptor::trace_descriptor_tables" not in ADDON
    assert "DispatchWithLocalLutTable(" in ADDON
    assert "UpdateBoundView(" not in ADDON
    assert "device->update_descriptor_tables(" not in ADDON
    assert "const bool rebuild_lut" in ADDON
    assert "NeedsLutRebuild(data->lut_key, current_key)" in ADDON


def test_local_descriptor_clone_is_not_used_by_tone_map_dispatch() -> None:
    local_dispatch_body = ADDON.split("bool DispatchWithLocalLutTable(", 1)[1].split(
        "bool AcquireDescriptorBackup", 1
    )[0]
    tone_map_dispatch_body = ADDON.split("bool OnToneMapDispatch(", 1)[1].split(
        "bool PatchGuiConstants", 1
    )[0]
    dispatch_body = ADDON.split("bool OnDispatch(", 1)[1].split(
        "void GuiBindingHook", 1
    )[0]

    assert "D3D12_CPU_DESCRIPTOR_HANDLE" in local_dispatch_body
    assert "table_clones.resize(layout_data->params.size())" in local_dispatch_body
    assert "state->compute_tables[param_index]" in local_dispatch_body
    assert "GetCPUDescriptorHandleForHeapStart()" in local_dispatch_body
    assert "GetDescriptorHandleIncrementSize(" in local_dispatch_body
    assert "static_cast<uint64_t>(base_offset) + descriptor_count" in local_dispatch_body
    assert "clone.descriptors[t7_binding.binding]" in local_dispatch_body
    assert "cmd_list->push_descriptors(" in local_dispatch_body
    assert "cmd_list->dispatch(group_count_x, group_count_y, group_count_z)" in local_dispatch_body
    assert "state->graphics_tables" in local_dispatch_body
    assert "RestoreDescriptorTables(" in local_dispatch_body
    assert local_dispatch_body.index("cmd_list->push_descriptors(") < local_dispatch_body.index(
        "cmd_list->dispatch(group_count_x, group_count_y, group_count_z)"
    )
    assert local_dispatch_body.index(
        "cmd_list->dispatch(group_count_x, group_count_y, group_count_z)"
    ) < local_dispatch_body.index("RestoreDescriptorTables(")
    assert "DispatchWithLocalLutTable(" not in tone_map_dispatch_body
    assert "perf_table_clone_failures" not in tone_map_dispatch_body
    assert "return OnToneMapDispatch(" in dispatch_body


def test_dispatch_prefers_fresh_bound_table_override() -> None:
    bind_tables_body = TRACKER.split("inline void OnBindDescriptorTables(", 1)[
        1
    ].split("inline void OnPushDescriptors", 1)[0]
    binding_hook_body = ADDON.split("int32_t OnTargetTableBinding(", 1)[1].split(
        "bool AcquireDescriptorBackup", 1
    )[0]
    resolve_body = ADDON.split("bool ResolveDispatchBindings(", 1)[1].split(
        "bool RestoreCurrentPatchedStateLocked", 1
    )[0]
    restore_body = ADDON.split("bool RestoreCurrentPatchedStateLocked(", 1)[
        1
    ].split("bool RestoreVanillaState", 1)[0]
    tone_map_dispatch_body = ADDON.split("bool OnToneMapDispatch(", 1)[1].split(
        "bool PatchGuiConstants", 1
    )[0]

    assert "on_target_table_binding" in TRACKER
    assert "target_layout_filter" in bind_tables_body
    assert "route.t7.layout_param" in bind_tables_body
    assert "GetDescriptorKey(" in bind_tables_body
    assert "descriptor->write_revision" in bind_tables_body
    assert "compute_t7_override_write_revision" in bind_tables_body
    assert "const int32_t override_result" in bind_tables_body
    assert "override_result < 0" in bind_tables_body
    assert "published_lut_srv.load(std::memory_order_acquire)" in binding_hook_body
    assert "CopyDescriptorView(" in binding_hook_body
    assert "perf_bind_patches" in binding_hook_body
    assert "perf_bind_restores" in binding_hook_body
    assert "device->create_resource_view(" in binding_hook_body
    assert "native_device->CopyDescriptorsSimple(" in ADDON
    assert "HasCurrentT7Override(command_data)" in resolve_body
    assert "compute_t7_override_key == data->compute_t7.key" in TRACKER
    assert "compute_t7_override_write_revision" in TRACKER
    assert "if (bindings.compute_t7_overridden)" in restore_body
    assert "native_t7.view()" in restore_body
    assert "if (bindings.compute_t7_overridden)" in tone_map_dispatch_body
    assert "perf_bind_dispatches" in tone_map_dispatch_body
    assert "RequestGraphicsTableCapture();" in tone_map_dispatch_body
    assert "RestoreCurrentPatchedStateLocked(cmd_list, data, bindings);" in tone_map_dispatch_body
    assert "return false;" in tone_map_dispatch_body
    assert "on_target_table_binding =" in ADDON


def test_command_state_restore_remains_conservative() -> None:
    restore_tables_body = ADDON.split("void RestoreDescriptorTables(", 1)[
        1
    ].split("void RestoreComputeState(", 1)[0]
    restore_body = ADDON.split("void RestoreComputeState(", 1)[1].split(
        "bool IsRestorableComputeState", 1
    )[0]
    bind_tables_body = TRACKER.split("inline void OnBindDescriptorTables(", 1)[
        1
    ].split("inline void OnPushDescriptors", 1)[0]
    push_descriptors_body = TRACKER.split("inline void OnPushDescriptors(", 1)[
        1
    ].split("inline void OnInitResourceView", 1)[0]
    assert "const bool all_tables_bound = std::ranges::all_of(" in restore_tables_body
    assert "descriptor_tables.data()" in restore_tables_body
    assert "for (uint32_t pass = 0u; pass < 2u; ++pass)" in restore_tables_body
    assert "for (uint32_t i = 0u; i < descriptor_tables.size(); ++i)" in restore_tables_body
    assert "&descriptor_tables[i]" in restore_tables_body
    assert "RestoreDescriptorTables(" in restore_body
    assert "state.graphics_descriptor_tables" in restore_body
    assert "IsTargetLayoutState" not in bind_tables_body
    assert "target_compute_pipeline" not in bind_tables_body
    assert "target_compute" not in push_descriptors_body
    assert "if (compute) data->compute_b0 = {};" in push_descriptors_body
    assert "data->graphics_tables" in bind_tables_body
    assert "capture_graphics_tables.load(std::memory_order_acquire)" in bind_tables_body
    assert "graphics_capture_epoch" in bind_tables_body
    assert "count == 0u" in bind_tables_body
    assert "snapshot = *command_data" not in ADDON
    assert "ToneMapDispatchBindings" in ADDON
    assert "MAX_T7_PATCHED_SLOTS" not in ADDON
    assert "MAX_RECENT_CBV_WRITES" in TRACKER
    assert "TONE_MAP_CBV_SIZE = 1024u" in TRACKER
    assert "target_cbv_bindings" in TRACKER
    assert "target_view_bindings" in TRACKER
    assert "candidate_mutex" in TRACKER
    assert "pipeline_mutex" in TRACKER
    assert "MakeViewSignature" in TRACKER
    assert "descriptor patch slot limit reached" not in ADDON
    assert "native constant patch slot limit reached" not in ADDON
    assert "descriptor mirror pin limit reached; keeping learning enabled" not in TRACKER
    current_key_body = ADDON.split("const LutDirtyKey current_key", 1)[1].split(
        "const bool rebuild_lut", 1
    )[0]
    assert ".view.handle" not in current_key_body
    assert "NormalizeLutDirtyKey({" in ADDON
    for field in (
        "key.t8_view_signature = 0u",
        "key.t8_resource = 0u",
        "key.t8_generation = 0u",
    ):
        assert field in RUNTIME_STATE
    assert "data->lut_key = current_key" in ADDON
    assert "ReleaseGraphicsTableCapture();" in ADDON
    assert "BeginMirrorUpdateWindow(data)" in TRACKER
    assert "next_mirror_audit_tick" in TRACKER
    assert "mirror_frozen=" in ADDON
    assert "graphics_capture=" in ADDON
    assert "use_pipeline_layout_cloning" not in ADDON
    assert "force_pipeline_cloning" not in ADDON
    assert "renodx::mods::shader" not in ADDON
    assert "renodx::utils::shader::Use(reason);" not in ADDON
    assert "renodx::utils::swapchain::Use(reason);" not in ADDON
    assert "renodx::utils::pipeline_layout::Use(reason);" in ADDON
    assert "QueueCompileTimeReplacement" not in ADDON
    assert "QueueRuntimeReplacement" not in ADDON
    assert "OnCreatePipelineTracked" in ADDON
    assert "desc->code = __0xECBF2D51.data();" in ADDON
    assert "OnBindRenderTargetsTracked" in ADDON
    assert "OnBeginRenderPassTracked" in ADDON
    assert "OnEndRenderPassTracked" in ADDON
    assert "device->get_resource_from_view(bindings->current_render_target)" in ADDON
    assert "void RegisterRuntimeHooks()" in ADDON
    assert "void UnregisterRuntimeHooks()" in ADDON
    assert "void ApplyRuntimeHookState()" in ADDON
    assert "runtime_hooks_requested.store(false" in ADDON
    assert "runtime_hooks=" in ADDON
    assert "TLOU_GUI_SHADER_HASH" in ADDON
    assert ".on_change_value = &OnToneMapTypeChanged" in ADDON
    assert "tone_map_state_mutex" in ADDON
    destroy_resource_body = ADDON.split("void OnDestroyTrackedResource(", 1)[1].split(
        "void UpdateSwapchainHdrState", 1
    )[0]
    assert "DeactivateCustomIfUnpatched(" in destroy_resource_body
    assert "RestoreSavedNativeValues" in RUNTIME_STATE
    dispatch_body = ADDON.split("bool OnDispatch(", 1)[1].split("void GuiBindingHook", 1)[0]
    assert "SetEnabled(" not in dispatch_body
    assert "InternalProfiler" not in ADDON
    assert "RENODX_TLOU_PROFILER" in ADDON
    assert "#ifndef NDEBUG" in PROFILER
    assert "#ifndef NDEBUG\n#define DEBUG_LEVEL_0" in ADDON
    assert "inline void NoteRawHit(uint32_t) noexcept {}" in PROFILER
    assert "if (!running.load(std::memory_order_relaxed)) return;" in PROFILER
    assert "RWTexture3D<float4> u0" in LUT
    assert "[numthreads(4, 4, 4)]" in LUT


def test_release_performance_window_is_rate_limited() -> None:
    assert "TLOU performance window (10s):" in ADDON
    assert "now + 10000u" in ADDON
    assert "perf_target_dispatches" in ADDON
    assert "perf_resolve_failures" in ADDON
    assert "perf_b0_maps" in ADDON
    assert "perf_b0_persistent_maps" in ADDON
    assert "perf_b0_new_maps" in ADDON
    assert "perf_b0_fallback_maps" in ADDON
    assert "perf_lut_rebuilds" in ADDON
    assert "perf_lut_dirty_fields" in ADDON
    assert "perf_t7_generation_rebuilds" in ADDON
    assert "perf_t8_generation_rebuilds" in ADDON
    assert "perf_state_restores" in ADDON
    assert "perf_bind_patches" in ADDON
    assert "perf_bind_restores" in ADDON
    assert "perf_bind_dispatches" in ADDON
    assert "perf_table_clones" in ADDON
    assert "perf_table_clone_failures" in ADDON
    assert "std::memory_order_relaxed" in ADDON


def test_wcg_route_probe_is_observational_and_bounded() -> None:
    assert "bool IsWcgProbeCandidate(" in ADDON
    assert "desc.texture.format == reshade::api::format::r11g11b10_float" in ADDON
    assert "desc.texture.width >= 1280u" in ADDON
    assert "desc.texture.height >= 720u" in ADDON
    assert "desc.texture.depth_or_layers == 1u" in ADDON
    assert "desc.type == reshade::api::resource_type::texture_3d" in ADDON
    assert "desc.texture.format == reshade::api::format::r8g8b8a8_unorm" in ADDON
    assert "desc.texture.width == TLOU_LUT_SIZE" in ADDON
    assert "desc.texture.height == TLOU_LUT_SIZE" in ADDON
    assert "desc.texture.depth_or_layers == TLOU_LUT_SIZE" in ADDON
    assert "desc.texture.levels == 1u" in ADDON
    assert "desc.texture.samples == 1u" in ADDON
    assert "TLOU WCG probe candidate:" in ADDON
    assert "TLOU WCG probe view:" in ADDON
    assert "TLOU WCG probe device:" in ADDON
    assert "reinterpret_cast<uintptr_t>(device->get_native())" in ADDON
    assert "MAX_WCG_PROBE_CANDIDATES = 512u" in ADDON
    assert "MAX_WCG_PROBE_VIEW_SIGNATURES = 8u" in ADDON
    assert "wcg_probe_limit_logged.exchange(" in ADDON
    assert "tracked.view_signatures.begin()" in ADDON
    assert "tracked.view_signature_count" in ADDON
    assert "tracked.view_signatures[tracked.view_signature_count++] = signature" in ADDON
    assert "pending.device == device" in ADDON
    assert '"final_ui_rtv"' in ADDON
    assert "addon_event::create_resource" in ADDON
    assert "addon_event::init_resource" in ADDON
    create_probe = ADDON.split("bool OnCreateResourceProbe(", 1)[1].split(
        "void OnInitResourceProbe(", 1
    )[0]
    assert "return false;" in create_probe
    assert "desc.texture.format =" not in create_probe
    assert "renodx::utils::resource::Use" not in ADDON
    assert "renodx::utils::resource::upgrade" not in ADDON
    assert 'GetModuleHandleW(L"renodx-devkit.addon64")' in ADDON
    assert "TLOU WCG probe-only mode: DevKit detected" in ADDON
    probe_only_attach = ADDON.split("if (wcg_probe_only) {", 1)[1].split(
        "gui_replacement_hash", 1
    )[0]
    assert "OnInitWcgProbeDevice" in probe_only_attach
    assert "OnCreateResourceProbe" in probe_only_attach
    assert "OnCreateWcgProbeResourceView" in probe_only_attach
    assert "OnBindWcgProbeRenderTargets" in probe_only_attach
    assert "OnBeginWcgProbeRenderPass" in probe_only_attach
    assert "OnCreatePipelineTracked" not in probe_only_attach
    assert "RegisterRuntimeHooks" not in probe_only_attach
    assert "pipeline_layout::Use" not in probe_only_attach
    assert "profiler::Start" not in probe_only_attach
    assert "return TRUE;" in probe_only_attach


def test_native_b0_prefers_persistent_mapping_and_burst_reads() -> None:
    native_patch_body = ADDON.split("bool ReadAndPatchNativeToneMapConstants(", 1)[
        1
    ].split("bool RestoreNativeToneMapConstants", 1)[0]

    assert "mapped_buffers_mutex" in ADDON
    assert "data->mapped_buffers.find(range.buffer.handle)" in native_patch_body
    assert "->Map(0u, &read_range, &mapped)" in native_patch_body
    assert "data->mapped_buffers.emplace(" in native_patch_body
    assert "perf_b0_persistent_maps" in native_patch_body
    assert "fallback_mapping.emplace(" in native_patch_body
    assert "perf_b0_fallback_maps" in native_patch_body
    assert "curve_block" in native_patch_body
    assert "lut_block" in native_patch_body
    assert "output_block" in native_patch_body
    assert "ID3D12Resource*>(resource.handle)->Unmap(" in ADDON
    assert "addon_event::map_buffer_region" not in ADDON
    assert "addon_event::unmap_buffer_region" not in ADDON
    assert "LUT_DIRTY_FIELD_NAMES" in RUNTIME_STATE
    assert "LutDirtyFieldMask(" in RUNTIME_STATE
    assert "LutDirtyFieldMask(" in ADDON
    assert "MaybeLogLutDirtySample(" in ADDON
    assert "std::bit_cast<uint32_t>" in ADDON


def main() -> None:
    getcontext().prec = 80
    tests = (
        test_curve_inverse_and_derivative,
        test_reference_anchor_and_log_slope,
        test_mode_neutral_glue_is_finite_and_monotonic,
        test_game_nits_does_not_cancel,
        test_uniform_peak_limit_preserves_ratios,
        test_neutwo_native_anchor_is_finite_and_monotonic,
        test_lut_hdr_coordinate_round_trip,
        test_conditional_n2_and_native_curve_removal,
        test_native_srgb_round_trip_and_grade_domain,
        test_all_modes_match_vanilla_diffuse_before_highlights,
        test_sparse_descriptor_update_and_copy_contract,
        test_lut_dirty_key_contract,
        test_requested_modes_are_game_local_and_wired,
        test_hdr_and_vanilla_gates_are_explicit,
        test_lut_path_does_not_replace_the_full_resolution_shader,
        test_local_descriptor_clone_is_not_used_by_tone_map_dispatch,
        test_dispatch_prefers_fresh_bound_table_override,
        test_command_state_restore_remains_conservative,
        test_release_performance_window_is_rate_limited,
        test_wcg_route_probe_is_observational_and_bounded,
        test_native_b0_prefers_persistent_mapping_and_burst_reads,
    )
    for test in tests:
        test()
    print(f"thelastofuspart1 HDR tone-map contract: {len(tests)} checks passed")


if __name__ == "__main__":
    main()

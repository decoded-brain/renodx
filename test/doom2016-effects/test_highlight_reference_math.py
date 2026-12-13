#!/usr/bin/env python3

from __future__ import annotations

import math
import struct


LUMA = (0.2125999927520752, 0.7152000069618225, 0.0722000002861023)
EPSILON = 1.0e-6
MAXIMUM_TRANSPORT = 65024.0


def sanitize(color: tuple[float, float, float]) -> tuple[float, float, float]:
    return tuple(
        0.0 if not math.isfinite(channel) else max(channel, 0.0)
        for channel in color
    )


def luminance(color: tuple[float, float, float]) -> float:
    return sum(channel * coefficient for channel, coefficient in zip(color, LUMA))


def smoothstep(low: float, high: float, value: float) -> float:
    value = min(max((value - low) / (high - low), 0.0), 1.0)
    return value * value * (3.0 - 2.0 * value)


def prepare_target(
    current: tuple[float, float, float],
    neighborhood: list[tuple[float, float, float]],
    native_temporal: tuple[float, float, float],
) -> float:
    current = sanitize(current)
    current_luma = luminance(current)
    local_max_luma = max(luminance(sanitize(sample)) for sample in neighborhood)
    native_luma = luminance(sanitize(native_temporal))
    supported_native_luma = min(native_luma, local_max_luma)
    center_support = smoothstep(
        0.25,
        0.75,
        current_luma / max(local_max_luma, EPSILON),
    )
    highlight_gate = smoothstep(0.18, 1.0, local_max_luma)
    return min(
        max(max(current_luma, supported_native_luma)
            * center_support
            * highlight_gate, 0.0),
        MAXIMUM_TRANSPORT,
    )


def commit(
    current: tuple[float, float, float],
    output: tuple[float, float, float],
    highlight_target: float,
) -> tuple[float, float, float]:
    current = sanitize(current)
    output = sanitize(output)
    if not math.isfinite(highlight_target):
        highlight_target = 0.0
    highlight_target = min(max(highlight_target, 0.0), MAXIMUM_TRANSPORT)
    output_luma = luminance(output)
    current_luma = luminance(current)
    correction_luma = max(highlight_target - output_luma, 0.0)
    if output_luma > EPSILON:
        direction = tuple(channel / output_luma for channel in output)
    elif current_luma > EPSILON:
        direction = tuple(channel / current_luma for channel in current)
    else:
        direction = (1.0, 1.0, 1.0)
    return tuple(
        min(max(channel + guide * correction_luma, 0.0), MAXIMUM_TRANSPORT)
        for channel, guide in zip(output, direction)
    )


def rcas(
    center: tuple[float, float, float],
    north: tuple[float, float, float],
    west: tuple[float, float, float],
    east: tuple[float, float, float],
    south: tuple[float, float, float],
    sharpening: float,
) -> tuple[float, float, float]:
    center = sanitize(center)
    if not math.isfinite(sharpening) or sharpening <= 0.0:
        return center
    sharpening = min(sharpening, 1.0)
    ring = [sanitize(sample) for sample in (north, west, east, south)]
    lumas = [luminance(sample) for sample in (*ring[:2], center, *ring[2:])]
    normalization = max(max(lumas), 1.0)
    north_luma, west_luma, center_luma, east_luma, south_luma = [
        value / normalization for value in lumas
    ]
    minimum_ring = min(north_luma, west_luma, east_luma, south_luma)
    maximum_ring = min(
        max(north_luma, west_luma, east_luma, south_luma), 0.99
    )
    hit_minimum = minimum_ring / max(4.0 * maximum_ring, EPSILON)
    denominator = 4.0 * minimum_ring - 4.0
    if abs(denominator) < EPSILON:
        denominator = -EPSILON if denominator < 0.0 else EPSILON
    hit_maximum = (1.0 - maximum_ring) / denominator
    lobe = max(-0.1875, min(max(-hit_minimum, hit_maximum), 0.0))
    lobe *= sharpening
    noise = 0.25 * (
        north_luma + west_luma + east_luma + south_luma
    ) - center_luma
    maximum_luma = max(
        north_luma, west_luma, center_luma, east_luma, south_luma
    )
    minimum_luma = min(
        north_luma, west_luma, center_luma, east_luma, south_luma
    )
    noise = min(
        max(abs(noise) / max(maximum_luma - minimum_luma, EPSILON), 0.0),
        1.0,
    )
    lobe *= 1.0 - 0.5 * noise
    sharpened_luma = (
        (north_luma + west_luma + east_luma + south_luma) * lobe
        + center_luma
    ) / (4.0 * lobe + 1.0)
    ratio = sharpened_luma / center_luma if center_luma > EPSILON else 1.0
    ratio = min(max(ratio, 0.0), 4.0)
    return tuple(channel * ratio for channel in center)


def close(left: float, right: float, tolerance: float = 1.0e-6) -> bool:
    return abs(left - right) <= tolerance * max(abs(left), abs(right), 1.0)


def main() -> None:
    black_neighborhood = [(0.0, 0.0, 0.0)] * 9
    assert prepare_target(
        (0.0, 0.0, 0.0),
        black_neighborhood,
        (100.0, 100.0, 100.0),
    ) == 0.0

    dark_edge = [(0.05, 0.05, 0.05)] * 8 + [(20.0, 8.0, 1.0)]
    assert prepare_target((0.05, 0.05, 0.05), dark_edge, (4.0, 2.0, 0.5)) == 0.0

    orange = (8.0, 2.0, 0.25)
    target = prepare_target(orange, [orange] * 9, (10.0, 3.0, 0.5))
    assert luminance(orange) <= target <= luminance((10.0, 3.0, 0.5))

    unchanged = (4.0, 1.0, 0.125)
    assert commit(orange, unchanged, 0.0) == unchanged
    assert commit(orange, unchanged, luminance(unchanged) * 0.5) == unchanged

    dim_cyan = (0.0, 0.5, 1.0)
    corrected_cyan = commit((0.0, 2.0, 4.0), dim_cyan, 3.0)
    assert corrected_cyan[0] == 0.0
    assert close(corrected_cyan[2] / corrected_cyan[1], 2.0)
    assert close(luminance(corrected_cyan), 3.0)

    zero_output = commit(orange, (0.0, 0.0, 0.0), 2.0)
    assert close(zero_output[0] / zero_output[1], orange[0] / orange[1])
    assert close(zero_output[1] / zero_output[2], orange[1] / orange[2])
    assert close(luminance(zero_output), 2.0)

    finite = commit(
        (math.nan, 1.0, math.inf),
        (math.inf, -1.0, math.nan),
        math.nan,
    )
    assert all(math.isfinite(channel) for channel in finite)

    source = (2.0, 0.5, 0.125)
    assert rcas(source, source, source, source, source, 0.0) == source
    flat = rcas(source, source, source, source, source, 1.0)
    assert all(close(left, right) for left, right in zip(flat, source))
    sharpened = rcas(
        source,
        (0.25, 0.0625, 0.015625),
        (0.25, 0.0625, 0.015625),
        (0.25, 0.0625, 0.015625),
        (0.25, 0.0625, 0.015625),
        1.0,
    )
    assert luminance(sharpened) >= luminance(source)
    assert close(sharpened[0] / sharpened[1], source[0] / source[1])
    assert close(sharpened[1] / sharpened[2], source[1] / source[2])
    hdr_sharpened = rcas(
        (4000.0, 1000.0, 250.0),
        (500.0, 125.0, 31.25),
        (500.0, 125.0, 31.25),
        (500.0, 125.0, 31.25),
        (500.0, 125.0, 31.25),
        0.5,
    )
    assert all(math.isfinite(channel) for channel in hdr_sharpened)

    maximum = prepare_target(
        (MAXIMUM_TRANSPORT,) * 3,
        [(MAXIMUM_TRANSPORT,) * 3] * 9,
        (math.inf,) * 3,
    )
    assert 0.0 <= maximum <= MAXIMUM_TRANSPORT
    half_round_trip = struct.unpack("e", struct.pack("e", target))[0]
    assert math.isfinite(half_round_trip)
    assert abs(half_round_trip - target) <= max(abs(target) * 1.0e-3, 1.0e-3)

    print("DOOM 2016 Effects highlight reference math: PASS")


if __name__ == "__main__":
    main()

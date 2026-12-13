#!/usr/bin/env python3

from __future__ import annotations

import argparse
import math
import re
import struct
from pathlib import Path


CAPTURED_PROFILES = {
    "menu": {
        "words": (
            0x401194C9,
            0x3E2E8AAD,
            0x3FD898F2,
            0x3F4CDBDD,
            0x3E0FA098,
        ),
        "constant": "DYINGLIGHT2_FILMIC_MENU_ABCD",
        "coefficient_e": "DYINGLIGHT2_FILMIC_MENU_E",
        "anchor": 0.1778316161649013,
        "slope": 1.0814903392009967,
    },
    "gameplay": {
        "words": (
            0x401147AE,
            0x3E2E147B,
            0x3FD851EC,
            0x3F4CCCCD,
            0x3E0F5C29,
        ),
        "constant": "DYINGLIGHT2_FILMIC_GAMEPLAY_ABCD",
        "coefficient_e": "DYINGLIGHT2_FILMIC_GAMEPLAY_E",
        "anchor": 0.17800303500938677,
        "slope": 1.0811315461304885,
    },
}
INPUT_SCALE = 0.600000024
REFERENCE_GRAY = 0.18


def float_from_word(word: int) -> float:
    return struct.unpack("<f", struct.pack("<I", word))[0]


def word_from_float(value: float) -> int:
    return struct.unpack("<I", struct.pack("<f", value))[0]


def source_float(source: str, name: str) -> float:
    match = re.search(
        rf"static\s+const\s+float\s+{re.escape(name)}\s*=\s*"
        rf"([+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?)[fF]?\s*;",
        source,
    )
    if match is None:
        raise AssertionError(f"production reference constant is missing: {name}")
    return float(match.group(1))


def source_float4(source: str, name: str) -> tuple[float, ...]:
    match = re.search(
        rf"static\s+const\s+float4\s+{re.escape(name)}\s*=\s*float4\("
        rf"([\s\S]*?)\)\s*;",
        source,
    )
    if match is None:
        raise AssertionError(f"production reference vector is missing: {name}")
    values = re.findall(
        r"[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?",
        match.group(1),
    )
    if len(values) != 4:
        raise AssertionError(f"production reference vector is malformed: {name}")
    return tuple(float(value) for value in values)


def evaluate(x: float, coefficients: tuple[float, ...]) -> float:
    a, b, c, d, e = coefficients
    y = max(x, 0.0) * INPUT_SCALE
    return ((a * y + b) * y) / (y * (c * y + d) + e)


def derivative(x: float, coefficients: tuple[float, ...]) -> float:
    a, b, c, d, e = coefficients
    y = max(x, 0.0) * INPUT_SCALE
    numerator = a * y * y + b * y
    denominator = c * y * y + d * y + e
    numerator_derivative = 2.0 * a * y + b
    denominator_derivative = 2.0 * c * y + d
    return INPUT_SCALE * (
        numerator_derivative * denominator
        - numerator * denominator_derivative
    ) / (denominator * denominator)


def solve(output: float, coefficients: tuple[float, ...]) -> float:
    a, b, c, d, e = coefficients
    quadratic_a = a - output * c
    quadratic_b = b - output * d
    quadratic_c = -output * e
    discriminant = max(
        quadratic_b * quadratic_b
        - 4.0 * quadratic_a * quadratic_c,
        0.0,
    )
    y = (-quadratic_b + math.sqrt(discriminant)) / (2.0 * quadratic_a)
    return y / INPUT_SCALE


def rational_evaluate(x: float, coefficients: tuple[float, ...]) -> float:
    a, b, c, d = coefficients
    safe_x = max(x, 0.0)
    return safe_x * (a * safe_x + c) / (b * safe_x + d)


def rational_derivative(x: float, coefficients: tuple[float, ...]) -> float:
    a, b, c, d = coefficients
    safe_x = max(x, 0.0)
    numerator = a * safe_x * safe_x + c * safe_x
    denominator = b * safe_x + d
    numerator_derivative = 2.0 * a * safe_x + c
    return (
        numerator_derivative * denominator - numerator * b
    ) / (denominator * denominator)


def rational_solve(
    output: float,
    coefficients: tuple[float, ...],
) -> float:
    a, b, c, d = coefficients
    quadratic_b = c - output * b
    quadratic_c = -output * d
    discriminant = max(
        quadratic_b * quadratic_b - 4.0 * a * quadratic_c,
        0.0,
    )
    return (-quadratic_b + math.sqrt(discriminant)) / (2.0 * a)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--reference", required=True, type=Path)
    args = parser.parse_args()

    source = args.reference.read_text(encoding="utf-8")
    input_scale = source_float(source, "DYINGLIGHT2_FILMIC_INPUT_SCALE")
    if word_from_float(input_scale) != word_from_float(INPUT_SCALE):
        raise AssertionError(
            "production filmic input scale drifted: "
            f"0x{word_from_float(input_scale):08X}"
        )

    summaries = []
    for label, profile in CAPTURED_PROFILES.items():
        captured_words = profile["words"]
        words = " ".join(f"{word:08X}" for word in captured_words)
        if words not in source:
            raise AssertionError(
                f"captured {label} filmic provenance drifted"
            )

        coefficients = source_float4(source, profile["constant"]) + (
            source_float(source, profile["coefficient_e"]),
        )
        coefficient_words = tuple(
            word_from_float(value) for value in coefficients
        )
        if coefficient_words != captured_words:
            actual = " ".join(
                f"{word:08X}" for word in coefficient_words
            )
            raise AssertionError(
                f"production {label} coefficients drifted: {actual}"
            )

        anchor = solve(REFERENCE_GRAY, coefficients)
        if abs(anchor - profile["anchor"]) > 2e-6:
            raise AssertionError(f"captured {label} anchor drifted: {anchor}")
        output = evaluate(anchor, coefficients)
        if abs(output - REFERENCE_GRAY) > 1e-7:
            raise AssertionError(
                f"captured {label} anchor output drifted: {output}"
            )

        analytic = derivative(anchor, coefficients)
        step = 1e-5
        measured = (
            evaluate(anchor + step, coefficients)
            - evaluate(anchor - step, coefficients)
        ) / (2.0 * step)
        relative_error = abs(analytic - measured) / max(
            abs(analytic),
            1e-12,
        )
        if relative_error > 1e-6:
            raise AssertionError(
                f"{label} analytic derivative disagrees with measurement: "
                f"{relative_error}"
            )

        log_slope = anchor * analytic / output
        if abs(log_slope - profile["slope"]) > 2e-5:
            raise AssertionError(
                f"captured {label} log slope drifted: {log_slope}"
            )
        carried_anchor = struct.unpack(
            "<e",
            struct.pack("<e", anchor),
        )[0]
        carried_slope = struct.unpack(
            "<e",
            struct.pack("<e", log_slope),
        )[0]
        if abs(carried_anchor - anchor) * 203.0 > 0.10:
            raise AssertionError(
                f"{label} RGBA16F sideband exceeds anchor tolerance"
            )
        if abs(carried_slope - log_slope) > 0.001:
            raise AssertionError(
                f"{label} RGBA16F sideband exceeds slope tolerance"
            )
        summaries.append(f"{label}={anchor:.9f}/{log_slope:.9f}")

    for function_name in (
        "DyingLight2EvalRationalExposureNeutral",
        "DyingLight2RationalExposureNeutralDerivative",
        "DyingLight2SolveRationalExposureNeutral",
        "DyingLight2BuildRationalExposureReference",
    ):
        if function_name not in source:
            raise AssertionError(
                f"production rational reference helper is missing: {function_name}"
            )

    for coefficients in (
        (1.0, 0.2, 0.05, 1.0),
        (0.8, 0.1, 0.02, 0.9),
        (1.4, 0.35, 0.08, 1.2),
    ):
        anchor = rational_solve(REFERENCE_GRAY, coefficients)
        output = rational_evaluate(anchor, coefficients)
        if not math.isfinite(anchor) or anchor <= 0.0:
            raise AssertionError("rational anchor is not positive and finite")
        if abs(output - REFERENCE_GRAY) > 1e-9:
            raise AssertionError(
                f"rational anchor output drifted: {output}"
            )
        analytic = rational_derivative(anchor, coefficients)
        step = 1e-5
        measured = (
            rational_evaluate(anchor + step, coefficients)
            - rational_evaluate(anchor - step, coefficients)
        ) / (2.0 * step)
        if abs(analytic - measured) / max(abs(analytic), 1e-12) > 1e-8:
            raise AssertionError(
                "rational analytic derivative disagrees with measurement"
            )

    print(
        "Dying Light 2 dynamic filmic reference oracle: PASS ("
        + ", ".join(summaries)
        + ")"
    )


if __name__ == "__main__":
    main()

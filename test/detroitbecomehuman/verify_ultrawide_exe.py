#!/usr/bin/env python3
"""Validate Detroit Build 12158144 before enabling its ultrawide redirects."""

from __future__ import annotations

import argparse
import hashlib
from dataclasses import dataclass
from pathlib import Path


EXPECTED_SHA256 = "ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF"
EXPECTED_SIZE = 57_986_328


@dataclass(frozen=True)
class Signature:
    name: str
    pattern: str
    expected_offset: int
    patch_offset: int
    original_bytes: bytes


SIGNATURES = (
    Signature(
        name="camera aspect getter context",
        pattern=(
            "F3 0F 10 05 3D 0C D4 01 C3 F3 0F 10 05 80 0C D4 01 "
            "C3 CC CC CC"
        ),
        expected_offset=0x15BB03,
        patch_offset=0x15BB0C,
        original_bytes=bytes.fromhex("F3 0F 10 05 80 0C D4 01"),
    ),
    Signature(
        name="native Scaleform UI anchor half-extent (must stay unpatched)",
        pattern=(
            "48 8B 03 48 8B CB FF 50 10 48 8B 03 48 8B CB "
            "F3 44 0F 10 35 3F B0 2D 01 44 0F 28 C0 F3 45 0F 59 C6"
        ),
        expected_offset=0xBC14F5,
        patch_offset=0xBC1504,
        original_bytes=bytes.fromhex("F3 44 0F 10 35 3F B0 2D 01"),
    ),
    Signature(
        name="native Scaleform UI projection call (must stay unpatched)",
        pattern="F3 0F 11 64 24 30 F3 0F 11 74 24 28 F3 0F 11 6C 24 20 E8 0B 3A 01 00",
        expected_offset=0xBC187E,
        patch_offset=0xBC1890,
        original_bytes=bytes.fromhex("E8 0B 3A 01 00"),
    ),
    Signature(
        name="native Scaleform UI layout aspect (must stay unpatched)",
        pattern="8B C6 F3 48 0F 2A C0 F3 44 0F 5E D8 EB 04 45 0F 28 DC",
        expected_offset=0xBC14E3,
        patch_offset=0xBC14EA,
        original_bytes=bytes.fromhex("F3 44 0F 5E D8"),
    ),
    Signature(
        name="Scaleform widget-scale loads before native anchor placement",
        pattern="F3 0F 10 A3 D0 00 00 00 41 0F 28 D4 F3 0F 10 AB D4 00 00 00 41 0F 28 DC F3 41 0F 59 C6",
        expected_offset=0xBC1519,
        patch_offset=0xBC1531,
        original_bytes=bytes.fromhex("F3 41 0F 59 C6"),
    ),
    Signature(
        name="native display-change handler requesting renderer refresh",
        pattern="48 8B 05 AF EC 8D 02 48 85 C0 0F 84 78 06 00 00 B9 00 01 00 00 66 09 48 1A",
        expected_offset=0x130AA2,
        patch_offset=0x130AB2,
        original_bytes=bytes.fromhex("B9 00 01 00 00 66 09 48 1A"),
    ),
    Signature(
        name="UI model matrix scale X store",
        pattern="F3 0F 10 83 D0 00 00 00 F3 0F 11 45 80 F3 0F 10 83 D4 00 00 00 F3 0F 11 45 94",
        expected_offset=0xBC16F1,
        patch_offset=0xBC16F9,
        original_bytes=bytes.fromhex("F3 0F 11 45 80"),
    ),
    Signature(
        name="UI model matrix scale Y store",
        pattern="F3 0F 10 83 D0 00 00 00 F3 0F 11 45 80 F3 0F 10 83 D4 00 00 00 F3 0F 11 45 94",
        expected_offset=0xBC16F1,
        patch_offset=0xBC1706,
        original_bytes=bytes.fromhex("F3 0F 11 45 94"),
    ),
)


def parse_pattern(pattern: str) -> tuple[int | None, ...]:
    return tuple(None if token == "??" else int(token, 16) for token in pattern.split())


def find_matches(image: bytes, pattern: tuple[int | None, ...]) -> list[int]:
    if not pattern or len(pattern) > len(image):
        return []

    exact_runs: list[tuple[int, bytes]] = []
    run_start = 0
    while run_start < len(pattern):
        while run_start < len(pattern) and pattern[run_start] is None:
            run_start += 1
        run_end = run_start
        while run_end < len(pattern) and pattern[run_end] is not None:
            run_end += 1
        if run_end > run_start:
            exact_runs.append((run_start, bytes(pattern[run_start:run_end])))
        run_start = run_end

    if not exact_runs:
        return list(range(len(image) - len(pattern) + 1))

    anchor_offset, anchor = max(exact_runs, key=lambda item: len(item[1]))
    matches: list[int] = []
    search_from = 0
    while True:
        anchor_match = image.find(anchor, search_from)
        if anchor_match < 0:
            break
        candidate = anchor_match - anchor_offset
        if candidate >= 0 and candidate + len(pattern) <= len(image) and all(
            expected is None or image[candidate + index] == expected
            for index, expected in enumerate(pattern)
        ):
            matches.append(candidate)
        search_from = anchor_match + 1
    return matches


def validate(exe_path: Path) -> list[str]:
    image = exe_path.read_bytes()
    errors: list[str] = []
    if len(image) != EXPECTED_SIZE:
        errors.append(f"file size mismatch: expected {EXPECTED_SIZE}, got {len(image)}")
    actual_sha256 = hashlib.sha256(image).hexdigest().upper()
    if actual_sha256 != EXPECTED_SHA256:
        errors.append(f"SHA-256 mismatch: expected {EXPECTED_SHA256}, got {actual_sha256}")

    for signature in SIGNATURES:
        matches = find_matches(image, parse_pattern(signature.pattern))
        if matches != [signature.expected_offset]:
            formatted = ", ".join(f"0x{offset:X}" for offset in matches) or "none"
            errors.append(
                f"{signature.name} signature: expected exactly 0x{signature.expected_offset:X}, got {formatted}"
            )
        actual_bytes = image[
            signature.patch_offset : signature.patch_offset + len(signature.original_bytes)
        ]
        if actual_bytes != signature.original_bytes:
            errors.append(
                f"{signature.name} bytes at 0x{signature.patch_offset:X}: "
                f"expected {signature.original_bytes.hex(' ').upper()}, got {actual_bytes.hex(' ').upper()}"
            )

    constants = (
        ("vanilla 16:9 aspect", 0x1E9C194, bytes.fromhex("39 8E E3 3F")),
        ("native UI half-extent", 0x1E9BF4C, bytes.fromhex("00 00 00 3F")),
    )
    for name, offset, expected in constants:
        actual = image[offset : offset + len(expected)]
        if actual != expected:
            errors.append(
                f"{name} at 0x{offset:X}: expected {expected.hex(' ').upper()}, got {actual.hex(' ').upper()}"
            )

    # WM_DISPLAYCHANGE (0x7e) must dispatch to the handler above. This is the
    # native path used to refresh the cached aspect without editing renderer data.
    dispatch_index = image[0x131188 + 0x7E - 2 : 0x131188 + 0x7E - 1]
    if len(dispatch_index) != 1:
        errors.append("native display-change dispatch table is truncated")
    else:
        offset = 0x131158 + dispatch_index[0] * 4
        if int.from_bytes(image[offset : offset + 4], "little") != 0x1314A2:
            errors.append("WM_DISPLAYCHANGE no longer dispatches to the native render refresh handler")

    # Both native callers publish widget+0x110 to its own Movie. The vtable
    # replacement is restricted to these return addresses at runtime.
    caller = bytes.fromhex("48 8B 8B B0 01 00 00 48 8D 93 10 01 00 00 48 8B 01 FF 90 F8 01 00 00")
    if find_matches(image, tuple(caller)) != [0xBC1966, 0xBC1B40]:
        errors.append("native UI projection publication callers no longer match")
    setter = bytes.fromhex("40 53 48 83 EC 20 48 8B 49 18 48 8B DA 33 D2 48 8B 01 FF 90 80 00 00 00 48 85 C0 74 12 4C 8B 00 48 8B D3 48 8B C8 48 83 C4 20 5B 49 FF 60 38 48 83 C4 20 5B C3")
    if image[0x10B02D0:0x10B02D0 + len(setter)] != setter:
        errors.append("native Movie projection setter ABI no longer matches")
    if int.from_bytes(image[0x1A06070:0x1A06078], "little") != 0x1410B0CD0:
        errors.append("native Movie projection vtable slot no longer matches")
    # Constructor-derived owner layout: virtual name getter and the published
    # update method must still belong to this exact widget class.
    if int.from_bytes(image[0x1E8DCC8:0x1E8DCD0], "little") != 0x140BC1540:
        errors.append("native UI widget name getter no longer matches")
    if image[0xBC0B40:0xBC0B56] != bytes.fromhex("48 8B 91 D8 01 00 00 48 8D 05 4A D9 DF 01 48 85 D2 48 0F 45 C2 C3"):
        errors.append("native UI widget name offset no longer matches")

    scale_setter = bytes.fromhex("48 89 5C 24 10 57 48 83 EC 60 48 8B D9 8B FA 48 8B 89 38 02 00 00 48 85 C9 74 23 8B C2 C6 44 24")
    if image[0x10A7500:0x10A7500+len(scale_setter)] != scale_setter:
        errors.append("native Scaleform scale-mode setter no longer matches")
    if image[0x10B1EE0:0x10B1EE7] != bytes.fromhex("8B 81 F0 00 00 00 C3"):
        errors.append("native Scaleform scale-mode getter no longer matches")
    if int.from_bytes(image[0x1A05EE8:0x1A05EF0], "little") != 0x1410A7F00:
        errors.append("native scale-mode setter vtable slot no longer matches")
    if int.from_bytes(image[0x1A05EF0:0x1A05EF8], "little") != 0x1410B28E0:
        errors.append("native scale-mode getter vtable slot no longer matches")

    return errors


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True, type=Path)
    args = parser.parse_args()

    if not args.exe.is_file():
        parser.error(f"Detroit executable does not exist: {args.exe}")

    errors = validate(args.exe)
    if errors:
        for error in errors:
            print(f"FAIL: {error}")
        return 1

    print(f"PASS: {args.exe}")
    print(f"SHA-256: {EXPECTED_SHA256}")
    for signature in SIGNATURES:
        print(
            f"{signature.name}: signature=0x{signature.expected_offset:X}, "
            f"patch=0x{signature.patch_offset:X}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

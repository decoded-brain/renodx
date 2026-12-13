#!/usr/bin/env python3

from __future__ import annotations

import argparse
import hashlib
from pathlib import Path


SUPPORTED_EXECUTABLES = {
    "A32DF8FFA042090F14FE0A200F1C5D7DDDF9C947FAC223916C252F826F1ECF11":
        ("GOG", 101520384),
    "3D8B4393649F80BDAE85C19AE2C985C45EC9AC54F74AB04A18816E30EAD63C21":
        ("Steam", 101529088),
}


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True, type=Path)
    args = parser.parse_args()
    executable = args.exe.resolve()
    if executable.name.lower() != "doomx64vk.exe":
        raise AssertionError(f"unexpected executable name: {executable.name}")
    digest = hashlib.sha256(executable.read_bytes()).hexdigest().upper()
    supported = SUPPORTED_EXECUTABLES.get(digest)
    if supported is None:
        raise AssertionError(f"unsupported DOOMx64vk.exe SHA-256: {digest}")
    platform, expected_size = supported
    if executable.stat().st_size != expected_size:
        raise AssertionError(
            f"{platform} DOOMx64vk.exe size mismatch: "
            f"{executable.stat().st_size} != {expected_size}"
        )
    print(f"DOOM 2016 executable contract: PASS ({platform}, {digest})")


if __name__ == "__main__":
    main()

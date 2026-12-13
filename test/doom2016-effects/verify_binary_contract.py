#!/usr/bin/env python3

from __future__ import annotations

import argparse
from pathlib import Path


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--addon", required=True, type=Path)
    args = parser.parse_args()

    payload = args.addon.read_bytes()
    lower = payload.lower()
    assert payload[:2] == b"MZ"
    assert b"nvngx" in lower
    assert b"vulkan-1.dll" not in lower
    assert b"raw vulkan recording/dynamic-ubo observer hooks attached" in lower
    assert b"fail-closed vulkan dlaa path attached" in lower
    assert b"ngx dlaa feature configured" in lower
    assert b"dlaa frame sample" in lower
    assert b"dlaa model preset" in lower
    assert b"310.5.0" in lower
    assert b"vkcmdpushconstants" in lower
    assert b"vkdevicewaitidle" not in lower
    assert b"vkqueuewaitidle" not in lower
    print("DOOM 2016 Effects DLAA binary contract: PASS")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3

from __future__ import annotations

import argparse
import hashlib
from pathlib import Path


EXPECTED_NAME = "DOOMx64vk.exe"
EXPECTED_SIZE = 101529088
EXPECTED_SHA256 = "3D8B4393649F80BDAE85C19AE2C985C45EC9AC54F74AB04A18816E30EAD63C21"


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True, type=Path)
    args = parser.parse_args()
    executable = args.exe.resolve()
    assert executable.name.casefold() == EXPECTED_NAME.casefold()
    assert executable.stat().st_size == EXPECTED_SIZE
    digest = hashlib.sha256(executable.read_bytes()).hexdigest().upper()
    assert digest == EXPECTED_SHA256
    print("DOOM 2016 Effects executable contract: PASS")


if __name__ == "__main__":
    main()

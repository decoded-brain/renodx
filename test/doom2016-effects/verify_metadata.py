#!/usr/bin/env python3

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--metadata", required=True, type=Path)
    parser.add_argument("--schema", required=True, type=Path)
    parser.add_argument("--doom-test-dir", required=True, type=Path)
    args = parser.parse_args()

    sys.path.insert(0, str(args.doom_test_dir))
    from verify_metadata import validate  # type: ignore

    metadata = json.loads(args.metadata.read_text(encoding="utf-8"))
    schema = json.loads(args.schema.read_text(encoding="utf-8"))
    validate(metadata, schema, schema, "metadata")

    assert metadata["id"] == "doom2016-effects"
    assert metadata["variant"] == "Steam Vulkan DLAA"
    assert metadata["status"] == "experimental"
    assert metadata["tags"] == ["Effects", "Vulkan"]
    deploy = metadata["deploy"]
    assert deploy["reshade_version_range"] == ">=6.8.0 <6.9.0"
    assert deploy["game_exe"] == "DOOMx64vk.exe"
    assert deploy["api"] == "vulkan"
    assert deploy["platform"] == "steam"
    assert deploy["steam_appid"] == 379720
    assert deploy["architecture"] == ["x64"]
    assert "gog_product_id" not in deploy
    notes = "\n".join(metadata["notes"])
    assert "13954591" in notes
    assert "3D8B4393649F80BDAE85C19AE2C985C45EC9AC54F74AB04A18816E30EAD63C21" in notes
    assert "101529088 bytes" in notes
    assert "NGX Evaluate" in notes
    assert "commits only temporal color RT0" in notes
    assert "nvngx_dlss.dll" in notes
    assert "310.5.0" in notes and "Presets L and M" in notes
    assert "scene-linear RCAS" in notes and "exact passthrough" in notes
    assert "LoadFromDllMain" in notes
    assert "GOG" in notes and "not supported" in notes
    assert "OpenGL" in notes and "Proton" in notes
    assert "Frame Generation" in notes and "Streamline" in notes
    print("DOOM 2016 Effects metadata/schema contract: PASS")


if __name__ == "__main__":
    main()

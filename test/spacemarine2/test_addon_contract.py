"""Check addon and compiled scene-output contracts without launching the game."""

from pathlib import Path
import re
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
SOURCE = (ROOT / "src/games/spacemarine2/addon.cpp").read_text()


class AddonContractTests(unittest.TestCase):
    def test_scene_separation_leaves_transparent_ui_layer(self):
        dxc = ROOT / "bin/dxc.exe"
        if not dxc.is_file():
            self.skipTest("Repo-local DXC is required for the compiled shader contract")
        shader = ROOT / "src/games/spacemarine2/extras/fill_0x0A4344AF.ps_6_0.hlsl"
        with tempfile.TemporaryDirectory() as directory:
            assembly = Path(directory) / "fill.ll"
            subprocess.run(
                [str(dxc), "-T", "ps_6_0", "-E", "main", "-HV", "2021", "-O3",
                 "-Fo", str(Path(directory) / "fill.dxil"), "-Fc", str(assembly), str(shader)],
                check=True, capture_output=True, text=True,
            )
            compiled = assembly.read_text()
        outputs = re.findall(
            r"call void @dx\.op\.storeOutput\.f32\(i32 5, i32 0, i32 0, i8 ([0-3]), float ([^)]+)\)",
            compiled,
        )
        self.assertEqual(
            dict(outputs), {str(channel): "0.000000e+00" for channel in range(4)},
            "Extracted scene alpha must not become an opaque black UI layer over cutscenes",
        )
        self.assertIn("call void @dx.op.textureStore.f32", compiled, "HDR scene output must remain")

    def test_scene_separation_shader_is_registered_once(self):
        registry = SOURCE.split("custom_shaders = {", 1)[1].split("ShaderInjectData", 1)[0]
        hashes = re.findall(r"(?:OutputTextureShaderEntry|CustomShaderEntry)\((0x[0-9A-F]+)\)", registry)
        self.assertEqual(len(hashes), len(set(hashes)), "Duplicate shader registration hides a missing pass")
        self.assertIn("OutputTextureShaderEntry(0x0A4344AF)", registry)

    def test_off_resets_existing_color_controls(self):
        declared = set(re.findall(r'\.key = "([^"]+)"', SOURCE))
        reset_body = SOURCE.split("void OnPresetOff()", 1)[1].split("\n}", 1)[0]
        reset = set(re.findall(r'UpdateSetting\("([^"]+)"', reset_body))
        self.assertFalse(reset - declared, f"Unknown reset keys: {reset - declared}")
        required = {key for key in declared if key.startswith(("ColorGrade", "PsychoV"))}
        required.update({"ToneMapType", "ToneMapPeakNits", "ToneMapGameNits", "ToneMapUINits"})
        self.assertFalse(required - reset, f"Off leaves controls active: {required - reset}")

    def test_saved_tonemapper_indices_still_start_with_vanilla_and_renodrt(self):
        setting = SOURCE.split('.key = "ToneMapType"', 1)[1].split("new renodx::", 1)[0]
        labels = re.search(r"\.labels = \{([^}]+)\}", setting).group(1)
        self.assertEqual(re.findall(r'"([^"]+)"', labels)[:2], ["Vanilla", "RenoDRT"])


if __name__ == "__main__":
    unittest.main()

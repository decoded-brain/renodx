# AGENTS: DOOM Eternal native Vulkan HDR addon

Scope: files under `src/games/doom-eternal/`.

Inherit the repository root and `src/games/AGENTS.md`. This file records the
captured DOOM Eternal exceptions and safety boundary.

## Stability and runtime identity

- Preserve the prior Release rollback until a new Release completes runtime
  acceptance. The 2026-08-26 rollback has SHA-256
  `80B80CEFF59B71B22B15D7668A4E51F455AE053B930797FEBD47DF698AD774F0`
  and size `2080256` bytes.
- Never deploy a Debug game addon for gameplay. Debug is limited to DevKit,
  offline tests, and attached diagnostics.
- Runtime identity is name-only x64 Vulkan `DOOMEternalx64vk.exe`. Never use
  executable size or SHA-256 as a runtime allowlist.
- The inspected build has size `77207984` and SHA-256
  `69DC13E88D1C19133EAD7950DC64EBCBD4A5A3F6BD6F9C336EBFFE56DF6A1C11`.
  Preserve these values as provenance and offline-test evidence only.
- Other `DOOMEternalx64vk.exe` builds may load the addon but remain unverified;
  captured shader byte size, CRC, layout and native-HDR state decide whether
  each replacement activates. An incompatible pass must fail open to the
  original game pipeline.
- Do not claim sandbox, PC Mod Preview, another process name, or another
  ReShade range without separate capture and runtime proof.

## Captured rendering contract

| Stage | Contract |
|---|---|
| LUT | CRC `0x7EAD74D2`, 34420-byte original SPIR-V, compute 8x8x8, dispatch 5x5x5, native 40-cubed RGBA16F LUT |
| Scene grade | CRC `0x0EBF1051`, 87200 bytes, compute 8x8x1, full-resolution R11G11B10_FLOAT scene carrier |
| Final output | CRC `0x36EAB036`, 50784 bytes, separate R11G11B10_FLOAT scene and RGBA8 UI, direct RGB10A2/ST2084 swapchain UAV and general-to-present barrier |
| Intro | CRC `0xE67752B1`, 8040 bytes; replacement execution remains provisional until a boot capture proves it |

- Preserve the native HDR10 swapchain. Do not add a proxy or resource upgrade
  unless a new capture proves a real bottleneck.
- Never inverse-tone-map a completed SDR frame.
- The LUT output and scene carrier are display-linear BT.2020 in absolute nits
  on the custom path. Final output owns the hue-preserving scene peak gate, UI
  display-light scaling, and PQ encoding.
- `scene_bt2020` is persistent because Eternal can present cached scene frames
  without rerunning LUT/colorgrade. `scene_path_active` alone is per-frame.

## Pipeline and shader ABI

- Keep the existing descriptive `.slang` names and compile-time mapper variant
  names. This overrides the generic CRC-named HLSL rule.
- Vanilla binds the original game LUT pipeline. P17/P22/P24/P25/P30/RenoDRT
  and SDR Extended are separately compiled SPIR-V modules; do not add a giant runtime mapper
  branch.
- Compile with profile
  `glsl_450+spirv_1_3+spvGroupNonUniform+spvGroupNonUniformShuffle` and
  `-restrictive-capability-check`; validate with Vulkan 1.1.
- Compute shaders must use explicit LOD. Do not reintroduce implicit-LOD
  sampling or compute-derivative extensions.
- Preserve the captured subgroup shuffle capability contract and the exact
  descriptor fixtures in `test/doom-eternal/expected_shader_interfaces.json`.
- Preserve the 64-byte, 16-byte-aligned `ShaderInjectData`. Injection-consuming
  replacement SPIR-V has a 16-byte native push prefix followed by this payload
  at byte 16; the restored push-free color-grade replacement is the explicit
  exception.
- Restrict layout injection to the captured LUT, final, and intro structural
  fingerprints. Color grade retains its original layout because mode selection
  is CPU-side and the restored native shader math has no injected-data use. Do
  not enable blanket multiple-push-constant injection.
- Do not destroy/recreate mapper pipelines on a live setting change. Precreate
  variants and select them at bind; retire them only at the proven native
  pipeline/device lifecycle point.

## Mapper provenance

- P17/P22 use shared RenoDX sources.
- P24/P25/P25 NRG derive from commit `4f0a278d`; preserve notices and the
  game-local include-guard-only NRG change.
- P30 preserves raw source SHA-256
  `01E075AB1E9FD79469E160FCD05F54277DE8B47C76CC3C4A425E4DAA7F164F58`,
  its MIT notice, and explicit final `compression = 0.f`.
- SDR Extended is mode 7. Its LUT preserves native RGB and carries game white (negative alpha at x=0) and peak (positive alpha at x=1) to push-free color grade. Other modes write unit alpha. Extend the live SDR filmic result in linear light before the final UI/PQ pass.
- Custom LUT variants consume the captured native pre-curve signal
  `_128(lut_coordinate) * _m31`; do not restore the legacy fixed `3.5`
  scene-to-LUT calibration.

## Verification

- Build and test Debug and Release separately; run `ctest -L doom-eternal`
  immediately after each matching build because generated shader output is
  shared between configurations.
- Compilation proves only static contracts. Runtime acceptance separately
  requires actual target execution, finite readbacks, peak/UI/black-floor
  measurements, mode/slider response, lifecycle, DLSS/Present-From-Compute,
  and performance coverage.
- Do not place dumps, SPIR-V, EXR, cache, or capture artifacts in this subtree.

# AGENTS: DOOM (2016) Vulkan HDR addon

Scope: files under `src/games/doom2016/`.

This file contains only DOOM-specific rules. Inherit the repository root
`AGENTS.md` and `src/games/AGENTS.md` for Git policy, general C++/shader style,
addon conventions, verification, and PR guidance. User instructions remain
authoritative.

## Stability baseline

- Preserve the accepted production path before attempting cleanup,
  instrumentation, optimization, stricter Vulkan filtering, or lifecycle
  changes.
- The known-good source baseline is commit `e9e3d3d3`.
- As of 2026-08-25, the last gameplay-proven deployed Release addon has
  SHA-256
  `F5A87DFE9DE2D479FB124079793CF7BE625B4EE8F56812776FE960C6C121719A`.
  Its size is `2878976` bytes. The local rollback checkpoint, when present, is
  `build/doom2016-checkpoints/20260825-0726-known-good-F5A87DFE/`. Update this
  dated baseline only after equivalent runtime acceptance.
- Before replacing a deployed addon, ensure DOOM is not running, create a
  timestamped backup, record the old SHA-256, deploy only the Release artifact,
  and verify candidate/deployed hash equality for that exact artifact.
- Never deploy a Debug addon for ordinary gameplay or visual acceptance. Debug
  builds enable framework assertions and are reserved for attached diagnostics.
- Runtime launch, process control, deployment, or global ReShade/Vulkan changes
  must be explicitly in scope; source-edit permission alone does not authorize
  them.
- Keep diagnostic environment modes opt-in. Do not change the production
  default merely to collect additional logging.
- Treat edits to `pipeline_variants.hpp`, `postprocess_common.hlsli`,
  `viewcolor_output.frag.slang`, `shared.h`, or the proxy configuration as high
  risk. Do not combine them with speculative cleanup or unrelated refactors.
- If a candidate regresses startup, menu entry, gameplay, colors, controls,
  Vulkan submission, or resource tracking, restore the known-good addon and
  stop stacking speculative changes.

## Supported runtime boundary

- Support only the inspected GOG x64 Vulkan executable recorded in
  `supported_build.hpp` and `metadata.json`:
  - executable: `DOOMx64vk.exe`;
  - size: `101520384` bytes;
  - SHA-256:
    `A32DF8FFA042090F14FE0A200F1C5D7DDDF9C947FAC223916C252F826F1ECF11`;
  - GOG product ID: `1390579243`;
  - ReShade range: `>=6.8.0 <6.9.0`.
- Do not broaden support to Steam, `DOOMx64.exe`, OpenGL, another executable
  hash, or another ReShade range without separate capture and runtime proof.
- Keep executable identity, shader CRCs, original shader byte sizes, metadata,
  and contract tests synchronized.
- Preserve stable setting keys and tone-mapper IDs. Any migration requires
  explicit compatibility handling and updated contract tests.

## Rendering architecture and invariants

| Stage | Captured contract | Required behavior |
|---|---|---|
| Post-process | CRC `0xF600527E`; two full-resolution `R11G11B10_FLOAT` outputs | Preserve the proven pre-SDR float scene/effects carrier and select one of seven separately compiled tone-map pipelines. |
| Final output | CRC `0x49CBC37F`; separately sampled scene and GUI | Composite UI in display-light space, preserve alpha/premultiplication behavior, apply the final peak gate, convert to BT.2020, and encode PQ. |
| Swapchain proxy | Game-facing `RGBA16F` clone to real `RGB10A2`/ST2084 swapchain | Remain a thin copy of already encoded PQ values; do not add tone mapping or RenoDX color math. |

- Never inverse-tone-map the completed SDR backbuffer. If the pre-SDR carrier
  is lost, stop and re-trace the pipeline instead of adding a final-frame
  reconstruction.
- Keep post-process and final-output replacements paired in production. Test a
  change to either pass with both enabled.
- Create replacement pipelines from the live native
  `VkGraphicsPipelineCreateInfo` and replace only the fragment module. Preserve
  the original layout, render pass, subpass, fixed-function state, entry point,
  specialization contract, `pNext`, allocator, pipeline cache, derivative
  semantics, and unaffected shader stages.
- Do not reconstruct the target pipelines through ReShade's abstract
  `device::create_pipeline`; that path caused Vulkan submission failure on the
  inspected build even with byte-identical fragment SPIR-V.
- Preserve fail-open behavior: executable mismatch or variant-creation failure
  must leave the original game pipeline active.
- Preserve hook ordering: early native Vulkan interception must attach before
  the game's pipeline creation, while late bind substitution attaches only
  after shader injection is registered.
- Do not introduce broad resource upgrades or descriptor rewrites without a
  capture proving every resource/view/copy alias in the affected chain.
- Do not attempt live Vulkan output-mode recreation without new proof. SDR/HDR10
  Output Mode and Preset Off currently require a cold restart.
- Do not claim explicit static HDR metadata publication while
  `VK_EXT_hdr_metadata` is unavailable on the inspected device path.
- Do not apply UI-nits scaling to an unproven offscreen or baked UI path.
- Keep P25's full-resolution implementation marked provisional until its
  sustained timing gate is measured; do not silently simplify the algorithm.

## Shader source exception and ABI

This directory intentionally overrides the CRC-named HLSL rule in
`src/games/AGENTS.md`.

- Keep the descriptive `.frag.slang` and `.vert.slang` module names. Target
  CRCs live in `supported_build.hpp`; do not rename these files to
  `{CRC32}.{TARGET}.hlsl`.
- Keep each Vanilla/PsychoV/RenoDRT mode as an independent compile-time module.
  Do not replace them with one full-resolution runtime branch containing every
  mapper.
- Generated SPIR-V and embedded headers belong under
  `build/doom2016.include/embed`; never commit them.
- Compile production modules with Slang profile `glsl_450+spirv_1_3`. The
  inspected game creates a Vulkan 1.1 device; do not raise the SPIR-V version
  without new runtime evidence.
- Validate production modules with `spirv-val --target-env vulkan1.1`. Do not
  introduce `DrawParameters` or another capability unsupported by the captured
  device path.
- Preserve the 64-byte, 16-byte-aligned `ShaderInjectData` ABI. Any layout
  change requires synchronized updates to:
  - `shared.h` field order and C++ `static_assert`s;
  - every Slang consumer;
  - `test/doom2016/expected_shader_interfaces.json` offsets;
  - source, reflection, and embedded-byte contract tests.
- Treat `test/doom2016/expected_shader_interfaces.json` as the descriptor and
  push-constant ABI fixture; do not change bindings to make a replacement easier.
- Preserve `scene_path_active` and `scene_bt2020` as actual carrier-domain gates,
  not inferred mode aliases.

## Mapper provenance

- PsychoV-17 and PsychoV-22 use the shared RenoDX implementations.
- PsychoV-24, PsychoV-25, and the P25 NRG shim derive from RenoDX commit
  `4f0a278d`. Do not make unrelated edits or reformat the imported sources.
- PsychoV-30 derives from the supplied source with raw SHA-256
  `01E075AB1E9FD79469E160FCD05F54277DE8B47C76CC3C4A425E4DAA7F164F58`.
  Preserve its MIT notice, the game-local include-path-only change, and explicit
  `compression = 0.f` semantics.
- Keep all provenance transformations reconstructable by
  `test/doom2016/test_source_contract.py`.
- Do not add a global hue correction for peak-dependent PsychoV cone-response
  behavior. Validate mapper changes with neutral ramps and hue sweeps instead.

## Build prerequisites

Run commands from the repository root in an x64 Visual Studio 2022 developer
shell. DOOM is x64-only; do not use an x86 preset.

Required tooling:

- CMake 3.27 or newer, Ninja, MSVC v143, LLVM/`clang-cl`, and Windows SDK
  10.0.26100.0 or newer;
- Vulkan SDK discoverable by CMake;
- Python 3 and recursive Git submodules;
- repo-local `bin/fxc.exe`, `dxc.exe`, `dxcompiler.dll`, `slangc.exe`, and
  `glslang.exe`;
- with tests enabled: repo-local `spirv-val.exe`, `spirv-cross.exe`, and
  `spirv-dis.exe`.

Inspect or update the managed tools with:

```powershell
git submodule update --init --recursive
powershell -ExecutionPolicy Bypass -File .\scripts\setup-dev-env.ps1 `
  -Update -Tools dxc,slang,glslang
```

The setup script does not manage the three SPIR-V inspection tools required by
the DOOM shader contract; verify those files separately. Configured minimums are
DXC 1.9.2602, Slang 2026.14.1, and glslang 16.5.0. Do not use `-Install` merely
to refresh tools; it may attempt Windows SDK installation.

## Focused build and automated tests

`RENODX_BUILD_TESTS` defaults to `OFF`. Configure it explicitly, and configure
the executable contract when the inspected GOG binary is available:

```powershell
cmake --preset clang-x64 -DRENODX_BUILD_TESTS=ON `
  "-DDOOM2016_EXE=<absolute-path-to-verified-DOOMx64vk.exe>"
```

Build and test each configuration before moving to runtime work:

```powershell
cmake --build --preset clang-x64-debug `
  --target doom2016 doom2016_tonemap_math_vulkan --verbose
ctest --test-dir build -C Debug -L doom2016 --output-on-failure

cmake --build --preset clang-x64-release `
  --target doom2016 doom2016_tonemap_math_vulkan --verbose
ctest --test-dir build -C Release -L doom2016 --output-on-failure
```

- Run CTest immediately after building the matching configuration because the
  generated addon shader directory is shared by Debug and Release.
- Expect four focused tests without `DOOM2016_EXE`, or five with it:
  `doom2016_source_contract`, `doom2016_shader_contract`,
  `doom2016_metadata_contract`, optional `doom2016_executable_contract`, and
  `doom2016_tonemap_math_vulkan`.
- The shader contract validates ten embedded production modules against Vulkan
  1.1/SPIR-V 1.3, reflection, descriptors, push constants, and embedded bytes.
- If shared shader, injection, resource-upgrade, or swapchain code changes,
  build and run the corresponding framework suites as well:

```powershell
cmake --build --preset clang-x64-release --target `
  shader_source_compatibility_tests `
  shader_injection_behavior_tests `
  resource_upgrade_transfer_tests `
  resource_upgrade_transfer_vulkan_tests `
  swapchain_proxy_barrier_states_tests

ctest --test-dir build -C Release `
  -R '^(shader_source_compatibility|shader_injection_behavior_d3d12|resource_upgrade_transfer_.*|swapchain_proxy_barrier_states_vulkan)$' `
  --output-on-failure
```

- Current CI builds the x64 Release configuration but does not enable
  `RENODX_BUILD_TESTS`, run CTest, or provide a dedicated DOOM job. Do not claim
  that the focused suite is already enforced by CI.
- Compilation and static contracts do not prove gameplay, visual HDR, output
  signaling, or performance.

## Deployment and runtime acceptance

- Final acceptance uses `build/Release/renodx-doom2016.addon64` without the
  DevKit, RenderDoc, Nsight, Auto HDR, or RTX HDR.
- Do not place local `dxgi.dll` or `opengl32.dll` proxies in the game directory
  for this global Vulkan ReShade setup.
- Disable third-party implicit Vulkan layers such as RTSS, OBS Vulkan capture,
  and Steam overlay/Fossilize during acceptance. DOOM's upper-right performance
  statistics are the game's own overlay, not RTSS.
- Cold-start and verify splash/startup, main menu, gameplay, stable colors,
  every affected tone mapper, Peak Auto/Manual, grading controls, UI, and clean
  shutdown.
- Check `ReShade.log` for creation and execution of both exact-native target
  pipelines, RGB10A2/ST2084 output, and absence of submission failures, device
  loss, validation errors, and resource-tracker assertions.
- Use synchronized captures from a fixed scene for visual, peak, or grading
  changes. Record actual output range and frame-time evidence; appearance alone
  is not proof.
- Preserve the prior addon and rollback path until a candidate completes at
  least two cold starts and all relevant runtime coverage.
- Before claiming the full acceptance contract, require:
  - finite intermediate and final values with no NaN/Inf;
  - synthetic peak no more than 1% above the selected target;
  - gameplay p99.99 no more than `1.03 x peak` and absolute max no more than
    `1.10 x peak`;
  - UI white at `203 nits +/- 5%` and black floor at or below `0.005 nits` in a
    controlled black region;
  - no more than 2% sustained warmed-up frame-time regression;
  - P25 activation below 16.7 ms, otherwise a cached/debounced rebuild path;
  - repeated mode cycles, two cold restarts, and coverage of HUD, menus,
    subtitles, automap, loading, and video.
- If a category is not measured, keep it documented as provisional instead of
  weakening the gate.

## Known current limitations

- Output Mode and Preset Off require restart to restore the Vulkan swapchain and
  original SDR output path.
- Explicit static HDR metadata is not published because the captured device
  does not expose `VK_EXT_hdr_metadata`.
- P25 sustained performance, exact UI-white measurement, black-floor
  measurement, and complete subtitles/automap/loading/video coverage remain
  provisional.
- The accepted layout injection is structurally broader than the two target
  CRCs, while actual replacements remain CRC-gated. Do not tighten or expand it
  without a byte-identical identity baseline followed by Release runtime tests.
- Process-exit logging may report that the pinned RenoDX addon was not
  unregistered after swapchain/device teardown. Do not conflate that warning
  with device loss, but do not claim clean detach semantics either.

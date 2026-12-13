# AGENTS: Detroit: Become Human

Scope: `src/games/detroitbecomehuman/`.

This file adds Detroit-specific guidance. The repository-root and
`src/games/AGENTS.md` instructions still apply. Keep durable workflow details
here; keep investigation notes, captures, and one-off experiments out of it.

## Architecture and ownership

- This is an experimental, native-Vulkan, x64-only mod for the supported Steam
  executable recorded in `supported_build.hpp`. Treat that file as the source
  of truth for the executable identity, observed shader CRCs, and live-evidence
  revisions. Keep the matching user-facing facts in `metadata.json` synchronized.
- `addon.cpp` is one shared translation unit compiled into two add-ons:
  - `detroitbecomehuman` builds the HDR Core path and embeds only `hdr/` shaders.
  - `../detroitbecomehuman-effects/addon.cpp` defines
    `DETROIT_EFFECTS_ADDON` and includes this `addon.cpp`; it builds optional
    DLAA, DOF, motion-blur, render-debug, retinal, and ultrawide behavior from
    the sibling `detroitbecomehuman-effects/` tree.
- Code outside the `DETROIT_EFFECTS_ADDON` branches can affect both DLLs. Build
  and test both targets after changing `addon.cpp`, `shared.h`,
  `supported_build.hpp`, shared settings/state, or cross-add-on contracts.
- `hdr/` owns the scene, UI, final OETF, HDR-safe CAS, intermediate color-space,
  and display-peak logic for HDR Core. Do not move optional effects or the NGX
  runtime back into this directory without an explicitly requested architecture
  change.
- `shared.h` is a C++/Slang ABI shared by producers and replacement shaders.
  `ShaderInjectData` is a reflected 112-byte Vulkan push-constant payload; keep
  field order, bit packing, C++ size checks, shader decoding, and tests in sync.
- `ultrawide.hpp` owns the signature-gated aspect and Scaleform projection patch
  specifications plus transactional rollback. A patch-plan change must retain
  exact original-byte validation, reverse-order rollback, and executable tests.
- Tests live in `test/detroitbecomehuman/`, outside this file's directory scope.
  Update those tests and interface fixtures in the same change whenever a
  Detroit contract changes.

## Safety and behavioral contracts

- Fail closed to the native game path for an unsupported executable, mismatched
  shader/module identity, incomplete DOF chain, missing NGX/runtime resources,
  reduced DLAA render extents, stale Vulkan state, or failed synchronization.
- Supporting a new executable or shader revision requires new binary identity,
  fresh shader/resource/pass-order evidence, updated contract fixtures, and a
  new evidence revision. Start new evidence gates disabled; do not merely replace
  a hash, size, RVA, CRC, or module-size constant.
- Preserve literal Vanilla/Preset Off branches and neutral defaults. Optional
  modes must not silently alter native TAA, native DOF, SDR/video/loading paths,
  or unsupported builds.
- Preserve the HDR Core/Effects isolation boundary. HDR Core must remain usable
  without the Effects DLL, the Effects early Vulkan interposition, NGX, or
  `nvngx_dlss.dll`.
- Keep loader-lock behavior conservative: do not add teardown, Vulkan work,
  ReShade calls, waits, or other blocking operations to `DLL_PROCESS_DETACH`.
  The current modules are pinned and require a full process restart.
- Do not infer that native UI is untouched merely because a scene shader is the
  apparent target. Detroit's aspect getter and Scaleform projection patches can
  have shared consumers. Establish call-site or live-frame separation before
  changing UI/aspect behavior, and test both 16:9 and ultrawide layouts.
- A successful build, passing CTest, add-on load message, enabled UI option, or
  swapchain color-space log is not runtime proof of HDR preservation, DLAA
  evaluation, visual correctness, pass order, or performance.

## Shader conventions

- Detroit Vulkan entry shaders use Slang and the form
  `{descriptive_name_}0x{CRC32}.{frag|comp}.slang`. The trailing CRC selects the
  generated `embed/0x{CRC32}.spv` and `.h` names. Keep the stage and original
  shader CRC explicit.
- Files such as `.hlsli`, shared `.slang`, and `shared.h` are includes, not
  standalone replacement entries. Do not add a stage suffix unless CMake should
  compile and embed the file as an entry point.
- Keep descriptor sets, bindings, push-constant ranges, workgroup sizes, image
  formats, and read/write semantics aligned with the captured Vulkan contract.
  Update `test/detroitbecomehuman/expected_shader_interfaces.json` and
  `test/detroitbecomehuman/verify_shader_contract.py` when an interface change
  is intentional.
- Preserve the frame-authored scene carrier and separate scene, UI, video, and
  loading behavior. Do not reinterpret a native BT.709 intermediate as BT.2020
  solely from a saved setting.
- Keep original/Vanilla math locally visible and make enhanced behavior opt-in.
  Use the applicable repository workflow skill before changing swapchain,
  tonemap/LUT, HDR, or native-DOF behavior.
- Generated SPIR-V, embedded headers, reflection dumps, captures, archives, and
  decompiler output are validation artifacts. Do not promote or commit them as
  product source unless the task explicitly requires it and provenance is clear.

## Setup and build

Run commands from the repository root in a Visual Studio 2022 developer
environment where `ninja.exe` and `clang-cl.exe` resolve. The Windows SDK,
submodules, repo-local shader tools, and NVIDIA DLSS SDK files must be available;
`VULKAN_SDK` must point to a discoverable Vulkan SDK when it is not registered
system-wide.

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\setup-dev-env.ps1 -Update -Tools dxc,slang,glslang
git submodule update --init --recursive
cmake --preset clang-x64 -DRENODX_BUILD_TESTS=ON
```

Build the smallest affected target during iteration. For a completed shared or
release-facing change, build both add-ons and the Detroit test dependencies in
Debug and Release:

```powershell
cmake --build --preset clang-x64-debug --target detroitbecomehuman detroitbecomehuman-effects renodx_test_suites
cmake --build --preset clang-x64-release --target detroitbecomehuman detroitbecomehuman-effects renodx_test_suites
```

Expected DLLs are:

- `build/Debug/renodx-detroitbecomehuman.addon64`
- `build/Debug/renodx-detroitbecomehuman-effects.addon64`
- the corresponding files under `build/Release/`

Never use an x86 preset for Detroit; CMake intentionally skips both Detroit
add-on targets for non-64-bit builds.

## Automated validation

Run the focused test while iterating, then the full Detroit label for a completed
code or shader change:

```powershell
ctest --test-dir build -C Debug -L detroitbecomehuman --output-on-failure
ctest --test-dir build -C Release -L detroitbecomehuman --output-on-failure
```

Useful focused routes include:

```powershell
ctest --test-dir build -C Release -R '^detroitbecomehuman_(hdr_cas_gates|ui_brightness_gates|psychov_contract|peak_brightness|shader_contract)$' --output-on-failure
ctest --test-dir build -C Release -R '^detroitbecomehuman_ultrawide' --output-on-failure
```

- Configure `DETROIT_BECOME_HUMAN_EXE` only with a locally verified supported
  executable when running the optional executable-contract tests. Never weaken
  those tests to accept a different binary.
- For metadata-only changes, at minimum parse `metadata.json`, compare every
  feature/package claim with current source and package contents, and run the
  repository's current metadata/schema validation path when preparing a release.

  ```powershell
  Get-Content -Raw .\src\games\detroitbecomehuman\metadata.json | ConvertFrom-Json | Out-Null
  ```

- Always finish with `git diff --check` and inspect generated shader interfaces
  when shader source or shared payloads changed.

## Runtime validation and deployment

- Deploy only when requested. Confirm `DetroitBecomeHuman.exe` is not running,
  make a hash-verified rollback copy, copy only the requested Debug/Release
  artifacts, and compare installed/source hashes. Never overwrite a loaded DLL.
- Fully restart the game after adding, replacing, or removing either add-on;
  live unload/reload is unsupported.
- Validate HDR Core alone first when isolation is relevant, then validate Core
  plus Effects. Exercise Vanilla/Preset Off, SDR, HDR10, loading/video, scene,
  UI, and device/swapchain recreation paths affected by the change.
- Use RenoDX DevKit/MCP captures for claims about live resources, bindings,
  execution order, barriers, or NGX evaluation. DLAA is active only when a
  successful evaluation writes output that the subsequent pipeline consumes.
- Judge HDR on the HDR display and, when needed, with HDR Analysis/readback or
  synchronized captures. Ordinary SDR screenshots can misrepresent HDR10.
- Report static/build/test evidence separately from in-game behavior, visual
  evidence, HDR correctness, and measured performance. State every untested gap.

# RenoDX DevKit MCP tool workflows

Use the schemas advertised by the current bridge as authoritative. The names and examples below match the current repository documentation; re-check tool declarations when the bridge changes.

## Contents

- [Connect and select a device](#connect-and-select-a-device)
- [Capture and inspect a frame](#capture-and-inspect-a-frame)
- [Inspect and dump shaders](#inspect-and-dump-shaders)
- [Analyze original and cloned resources](#analyze-original-and-cloned-resources)
- [Load and unload live shaders](#load-and-unload-live-shaders)
- [Experimental texture replacement](#experimental-texture-replacement)
- [Recovery matrix](#recovery-matrix)

## Connect and select a device

Call sequentially:

```text
renodx_list_connections({})
renodx_connect({ pipe: "renodx-devkit-mcp-<pid>" })
devkit_status({})
devkit_select_device({ deviceIndex: 0 })
```

`renodx_connect` also accepts `{ index: N }`. Prefer an exact pipe after inspecting the returned connection list. Re-run discovery after every game restart because the PID-specific name and all resource handles change.

Use `devkit_status` to compare device API, swapchain count/format/dimensions, pipeline count, tracked shaders, snapshot state, and captured draws. Select the actual renderer rather than an auxiliary D3D device.

## Capture and inspect a frame

```text
devkit_queue_snapshot({ deviceIndex: 0 })
devkit_snapshot_summary({ deviceIndex: 0 })
devkit_list_draws({ deviceIndex: 0, offset: 0, limit: 100 })
devkit_list_shaders({ deviceIndex: 0, offset: 0, limit: 100, stage: "pixel_shader" })
devkit_get_draw({ deviceIndex: 0, drawIndex: 1234 })
```

Useful `devkit_list_draws` filters include:

- `shaderHash`
- `activeShaderStage`
- `method`
- `minPipelineCount`
- `minRenderTargetCount`
- `minSrvCount`
- `minUavCount`
- `minConstantCount`

Wait for `snapshotActive: false` before treating the cache as complete. List late ranges first, then filter by a candidate hash. Fetch full draw details only for narrowed candidates.

## Inspect and dump shaders

```text
devkit_get_shader({
  deviceIndex: 0,
  shaderHash: "0x1234ABCD",
  view: "summary"
})

devkit_get_shader({
  deviceIndex: 0,
  shaderHash: "0x1234ABCD",
  views: ["disassembly", "decompilation"],
  maxTextLength: 50000
})

devkit_dump_shader({
  deviceIndex: 0,
  shaderHash: "0x1234ABCD",
  outputPath: "C:\\repo\\tmp\\game\\original\\0x1234ABCD.cso"
})
```

Set the tools path first when the game folder can supply conflicting compiler DLLs:

```text
devkit_set_tools_path({ path: "C:\\repo\\bin" })
```

DXBC SM4/5 decompilation uses `cmd_Decompiler.exe`; DXIL SM6 uses the internal DXC path. Decompilation is best-effort, so retain original bytecode and disassembly.

## Analyze original and cloned resources

```text
devkit_analyze_resource({
  deviceIndex: 0,
  resourceViewHandle: "0x00000123456789AB",
  preferClone: false,
  outputPath: "C:\\repo\\tmp\\game\\captures\\original.exr"
})

devkit_analyze_resource({
  deviceIndex: 0,
  resourceViewHandle: "0x00000123456789AB",
  preferClone: true,
  outputPath: "C:\\repo\\tmp\\game\\captures\\clone.exr"
})
```

`previewMode` may be `clamped` or `neutwo`. Use the default/numeric analysis for proof; preview modes are for inspection.

To test clone hotswap deliberately:

```text
devkit_set_resource_clone({
  deviceIndex: 0,
  resourceHandle: "0x0000012345670000",
  enabled: true
})
```

Use a resource handle for clone control and a resource-view handle for readback. Disable the clone after the comparison. A successful clone toggle alone does not prove the draw consumed it.

`devkit_dump_resource_with_hash` writes a hash-named PNG for texture workflows. It is not an HDR-preserving substitute for EXR analysis.

## Load and unload live shaders

```text
devkit_set_live_shader_path({ path: "C:\\repo\\tmp\\game\\live" })
devkit_load_live_shaders({ deviceIndex: 0 })
devkit_get_shader({
  deviceIndex: 0,
  shaderHash: "0x1234ABCD",
  view: "summary"
})
devkit_unload_live_shaders({ deviceIndex: 0 })
```

Require the exact shader to report `source=File`. Confirm its profile, bindings, target draw, and output; a successful compile is insufficient.

Keep only editable source files in the live directory. A hash-matched `.cso` can shadow HLSL. After unloading, restore a clean disabled path when accidental cold-start activation would be harmful.

## Experimental texture replacement

Use only for an explicit texture-replacement investigation:

- `devkit_set_texture_replace_enabled`
- `devkit_set_texture_replace_rules`
- `devkit_get_texture_replace_state`
- `devkit_list_texture_replace_observations`
- `devkit_clear_texture_replace_observations`
- `devkit_dump_texture_replace_observation`
- `devkit_reload_texture_replace_boot_cache`
- `devkit_replace_resource_with_file`

Start with narrow format/dimension/upload-path rules. Treat `boot/` replacements as persistent across startup and disable or remove them before a vanilla capture.

## Recovery matrix

| Symptom | Likely meaning | Recovery |
|---|---|---|
| No connections | Game is not running, DevKit did not load, or the addon/bridge path is wrong | Inspect the fresh `ReShade.log`, game process, addon artifact, and bridge registration; hand off setup work to `setup-game-mod-dev`. |
| Win32 2 / file not found | Selected PID pipe belongs to an exited game | Call `renodx_list_connections`, select the current pipe, then call `devkit_status`. |
| Win32 233 / no process on other end | Backend is tearing down or the pipe died | Stop calls to that selection, verify the game process/log, rediscover, and reconnect after a clean session. |
| Win32 121 / semaphore timeout | A stale client owns the instance or the backend reached its connection limit | Avoid rapid reconnect loops; verify the current pipe and restart the bridge/game session when necessary. |
| `Transport closed` | MCP bridge/client path is stale or the bridge exited; the game backend may still exist | Verify the registered bridge executable, restart/reconnect the bridge, list connections, and check status before recapturing. |
| Snapshot stays queued | No present occurred, game is paused/minimized, or renderer/device selection is wrong | Put the game in the requested state, confirm the active device, then wait for a present; do not stack queue requests. |
| Snapshot has very few draws | Menu/loading/paused/auxiliary frame or wrong device | Compare swapchain/device state and capture the requested gameplay state before drawing conclusions. |
| Shader decompilation unavailable | Unsupported container/profile or missing tools | Set the repo tools path, use disassembly, dump original bytecode, and use external tools as fallback. |
| Live shader compiles but has no effect | Wrong hash/profile/device/draw, stale binary shadowing source, or replacement did not execute | Verify `source=File`, target draw presence, live directory contents, bindings, and synchronized output resource. |
| Original is clipped but clone is not | Upgrade may preserve HDR outside the original UNORM view | Analyze both views numerically/with EXR and prove the consumer actually uses the clone before implementing the add-on path. |

## Session hygiene

- Handles and draw indices expire on restart, resize, device recreation, or resource topology change.
- `devkit_analyze_resource` reads current live contents; it is not snapshot-exact.
- Do not build or overwrite an add-on DLL while the game has it loaded.
- Back up existing deployed add-ons before copying a new build.
- Keep DevKit-only, 1:1 live baseline, production add-on, and final non-DevKit acceptance as distinct runs.

---
name: operate-renodx-devkit-mcp
description: "RenoDX workflow for operating a live DevKit MCP session: discover or reconnect PID-specific pipes, select the active D3D11/D3D12/Vulkan device, configure tools and live shader paths, capture snapshots, filter and inspect draws/shaders/bindings, dump or decompile shaders, analyze original and cloned resources as EXR/PNG, load or unload live shader replacements, and recover from Transport closed or Win32 2/121/233 errors. Use when a user says RenoDX MCP, DevKit MCP, renodx_list_connections, devkit_status, queue a snapshot, inspect a draw/resource/shader, use MCP for rendering debug, verify source=File, compare original versus clone, or diagnose a stale/dead DevKit pipe."
---

# Operate RenoDX DevKit MCP

Operate an already built and registered RenoDX DevKit MCP session. Establish a healthy connection, collect the smallest live capture that answers the question, and report the exact evidence boundary.

## Boundaries and handoffs

| Need | Use |
|---|---|
| Build/register the bridge, install ReShade/DevKit, create or resume a game mod | `setup-game-mod-dev` |
| Operate the live pipe, snapshot, draw/shader/resource inspection, live replacement, or clone comparison | This skill |
| Trace swapchain ownership, HDR source survival, UI separation, or resource-upgrade architecture | `swapchain-resource-analysis` |
| Change a proven tonemap/LUT/PsychoV/RenoDRT shader | `handle-sdr-tonemap-lut` |

Do not turn a DevKit experiment into shipping logic. Move proven registrations, resource upgrades, and shaders into the game add-on, then validate without DevKit.

## Required session facts

Record before changing live state:

- RenoDX repository root and `bin` tools path.
- Target game process/PID, graphics API, and requested capture state such as gameplay, menu, or loading.
- Whether the game currently loads DevKit only or also a production game add-on.
- Current connection, selected device, live shader path, and active live replacements.
- Scratch locations for original bytecode, EXR dumps, and editable live sources.

Use DevKit only for a vanilla capture when production replacements or resource upgrades would contaminate the evidence.

## Evidence ladder

Keep these claims separate:

1. A pipe exists.
2. A device is active and presents frames.
3. A snapshot captured the requested state.
4. A draw/shader interface and pass order are proven.
5. A resource readback proves numeric range/format, optionally through a clone.
6. A live shader reports `source=File` and executes on the target draw.
7. The game output, signaling, stability, and performance are validated.

Never treat connection counts, shader counts, a queued snapshot, a successful compile, or a PNG preview as proof of HDR, UI separation, pass order, or visual correctness.

## Core workflow

### 1. Connect to the current backend

1. Call `renodx_list_connections` first.
2. If exactly one healthy backend exists, allow auto-connect; otherwise call `renodx_connect` with the exact current pipe or index.
3. Prefer the PID-specific pipe belonging to the target game. Do not reuse a pipe selected before a restart.
4. Call `devkit_status` after connecting. If it fails, rediscover connections instead of repeatedly calling through a dead selection.

### 2. Select the rendering device

Compare each device's API, swapchain, dimensions, pipeline count, tracked shaders, and captured draws. Select the device that owns the real renderer; ignore auxiliary devices with no meaningful draws unless evidence proves they matter.

Do not assume device `0` or the largest shader count is correct across restarts.

### 3. Configure safe paths

- Point `devkit_set_tools_path` at the active checkout's `bin` directory before DXBC/DXIL decompilation.
- Point `devkit_set_live_shader_path` at a clean, deliberate directory.
- Use an ignored temporary folder for investigation and a game mod folder only when it contains editable sources without stale replacements or dumped binaries.
- Store original `.cso` files under `tmp/{game}/original`, never under `src/games/{game}`.

Query a path before changing it when another investigation may be active. Do not leave a diagnostic live path armed across a cold start.

### 4. Capture one requested frame state

1. Ensure the user/game is in the requested state.
2. Call `devkit_queue_snapshot` once.
3. Wait for the next present, then call `devkit_snapshot_summary` until capture is complete.
4. Confirm the draw/shader counts are plausible for gameplay versus menu/loading before interpreting the frame.

Do not keep queueing snapshots while one is active. A small draw count may be a real menu, paused, minimized, or copy-only frame rather than a failed capture.

### 5. Trace draws and shaders

Start at late-frame draws and work backward. Use `devkit_list_draws` with offsets and filters, then `devkit_get_draw` for exact candidates.

Record:

- draw index/method and active shader stage;
- shader hashes and target/profile;
- render-target and SRV/UAV handles, formats, dimensions, and clone flags;
- constant-buffer bindings and blend state;
- the observed order of scene composite, tonemap, UI, video/loading, and final blit candidates.

Use `devkit_get_shader` for summary, disassembly, or decompilation. Treat CRCs, handles, draw indices, and descriptors as session/build-specific evidence.

### 6. Prove a shader baseline before modifying behavior

1. Dump original bytecode outside the live/mod folder.
2. Decompile through `devkit_get_shader` when available; use the dumped shader and repo tools only as fallback.
3. Create a register- and behavior-preserving 1:1 source replacement.
4. Load it with `devkit_load_live_shaders`.
5. Verify `devkit_get_shader` reports `source=File` for the exact hash/profile.
6. Compare the same frozen or synchronized input/output resource before adding HDR or grading math.

Unload failed or diagnostic replacements immediately. Invalid injection data must execute the native path.

### 7. Analyze resources numerically

Use `devkit_analyze_resource` with the exact current `resourceViewHandle`.

- Save `.exr` for HDR-preserving RGBA16F evidence.
- Use `.png` only as an SDR preview.
- Compare original and `preferClone: true` when testing an upgraded carrier.
- Record finite min/max/percentiles and NaN/Inf counts, not only an image.

Resource analysis reads current live contents, not a frozen historical snapshot. Re-capture handles after restart, resize, recreation, or topology change.

### 8. Restore session hygiene

- Call `devkit_unload_live_shaders` after a probe or failed experiment.
- Restore the live path to a known clean/disabled directory.
- Disable temporary clone or texture-replacement state when it is no longer needed.
- Preserve original dumps and evidence artifacts outside shipping source folders.
- Report what remains active before ending the session.

## Recovery and advanced tools

Read [tool workflows and recovery](./references/tool-workflows.md) for current call shapes, clone/readback recipes, experimental texture replacement, and Win32 pipe failures.

Stop and report the evidence gap when:

- no current backend/device can be identified;
- the pipe repeatedly dies during capture;
- the requested draw/resource is absent from the captured state;
- only a completed SDR backbuffer is available for an HDR claim;
- a clone cannot be distinguished from the original;
- shader bindings/profile or resource topology do not match the intended target.

## Completion report

Report concisely:

- selected pipe, PID, device index/API, swapchain dimensions/format;
- snapshot state and draw/shader counts;
- inspected draw indices, shader hashes/profiles, bindings, and resource formats;
- original versus clone numeric findings and artifact paths;
- live replacement status, including whether `source=File` was proven and unloaded;
- connection/runtime caveats and the next handoff skill;
- which claims are connection-only, source/static, numeric runtime, visual, or still unverified.

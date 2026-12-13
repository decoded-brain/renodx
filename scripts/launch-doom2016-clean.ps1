param(
  [Parameter(Mandatory = $true)]
  [string] $GameDirectory,

  [ValidateSet('SteamOverlay', 'AllExternal')]
  [string] $IsolationMode = 'SteamOverlay',

  [switch] $MeasureHandles,

  [ValidateRange(0, 3600)]
  [int] $WarmupSeconds = 30,

  [ValidateRange(5, 300)]
  [int] $SampleSeconds = 30,

  [ValidateRange(1, 30)]
  [int] $SampleIntervalSeconds = 2,

  [ValidateRange(-1, 12)]
  [int] $AntiAliasingMode = -1
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$gameDirectoryFull = [System.IO.Path]::GetFullPath($GameDirectory)
$exePath = Join-Path $gameDirectoryFull 'DOOMx64vk.exe'
if (-not (Test-Path -LiteralPath $exePath -PathType Leaf)) {
  throw "DOOMx64vk.exe not found: $exePath"
}

$existing = @(Get-Process -Name 'DOOMx64vk' -ErrorAction SilentlyContinue)
if ($existing.Count -ne 0) {
  throw "DOOMx64vk is already running (PID(s): $($existing.Id -join ', ')). Close it first; an existing process cannot inherit new environment variables."
}

$processStartInfo = [System.Diagnostics.ProcessStartInfo]::new()
$processStartInfo.FileName = $exePath
$processStartInfo.WorkingDirectory = $gameDirectoryFull
$processStartInfo.UseShellExecute = $false
$processStartInfo.CreateNoWindow = $false
if ($AntiAliasingMode -ge 0) {
  $processStartInfo.ArgumentList.Add('+r_antialiasing')
  $processStartInfo.ArgumentList.Add(
    $AntiAliasingMode.ToString([Globalization.CultureInfo]::InvariantCulture))
}

foreach ($name in @(
  'VK_INSTANCE_LAYERS',
  'VK_ADD_LAYER_PATH',
  'VK_LAYER_PATH',
  'VK_LOADER_LAYERS_ENABLE',
  'VK_LOADER_LAYERS_DISABLE',
  'ENABLE_DLSS5_VK_BRIDGE',
  'DISABLE_VK_LAYER_reshade_1',
  'DISABLE_VK_LAYER_reshade_2'
)) {
  [void] $processStartInfo.EnvironmentVariables.Remove($name)
}

$processStartInfo.EnvironmentVariables['SteamAppId'] = '379720'
$processStartInfo.EnvironmentVariables['SteamGameId'] = '379720'

$disableVariables = [ordered] @{
  'DISABLE_DLSS5_VK_BRIDGE' = '1'
  'VK_LOADER_LAYERS_DISABLE' = 'VK_LAYER_dlss5_vk_bridge'
  'DISABLE_VK_LAYER_VALVE_steam_overlay_1' = '1'
}

if ($IsolationMode -eq 'AllExternal') {
  $disableVariables['DISABLE_VULKAN_OBS_CAPTURE'] = '1'
  $disableVariables['DISABLE_RTSS_LAYER'] = '1'
  $disableVariables['DISABLE_VK_LAYER_VALVE_steam_fossilize_1'] = '1'
  $disableVariables['EOS_OVERLAY_DISABLE_VULKAN_WIN64'] = '1'
  $disableVariables['DISABLE_VULKAN_RENDERDOC_CAPTURE_1_45'] = '1'

  $instrumentationLayerPattern =
    'OBS|RTSS|steam_overlay|steam_fossilize|EOS_Overlay|RENDERDOC|NV_(nomad|GPU_Trace|ngfx_capture|shader_debugger)'

  foreach ($registryPath in @(
    'Registry::HKEY_LOCAL_MACHINE\SOFTWARE\Khronos\Vulkan\ImplicitLayers',
    'Registry::HKEY_CURRENT_USER\SOFTWARE\Khronos\Vulkan\ImplicitLayers'
  )) {
    if (-not (Test-Path -LiteralPath $registryPath)) { continue }

    foreach ($property in
        (Get-ItemProperty -LiteralPath $registryPath).PSObject.Properties) {
      if ($property.Name -match '^PS' -or
          -not (Test-Path -LiteralPath $property.Name -PathType Leaf)) {
        continue
      }

      try {
        $manifest = Get-Content -LiteralPath $property.Name -Raw |
          ConvertFrom-Json
        $layerName = [string] $manifest.layer.name
      } catch {
        continue
      }

      if ($layerName -eq 'VK_LAYER_reshade' -or
          $layerName -notmatch $instrumentationLayerPattern) {
        continue
      }

      $enableEnvironment =
        $manifest.layer.PSObject.Properties['enable_environment']
      if ($null -ne $enableEnvironment) {
        foreach ($entry in
            $enableEnvironment.Value.PSObject.Properties) {
          [void] $processStartInfo.EnvironmentVariables.Remove($entry.Name)
        }
      }
      $disableEnvironment =
        $manifest.layer.PSObject.Properties['disable_environment']
      if ($null -ne $disableEnvironment) {
        foreach ($entry in
            $disableEnvironment.Value.PSObject.Properties) {
          $disableVariables[$entry.Name] = [string] $entry.Value
        }
      }
    }
  }
}

foreach ($entry in $disableVariables.GetEnumerator()) {
  $processStartInfo.EnvironmentVariables[$entry.Key] = $entry.Value
}

$doomProcess = [System.Diagnostics.Process]::Start($processStartInfo)
if ($null -eq $doomProcess) {
  throw 'ProcessStartInfo returned no process.'
}
Write-Host "Started direct DOOM process, PID $($doomProcess.Id)."

function Get-ModuleNames([int] $ProcessId) {
  $process = [System.Diagnostics.Process]::GetProcessById($ProcessId)
  try {
    return @($process.Modules | ForEach-Object { $_.ModuleName })
  } finally {
    $process.Dispose()
  }
}

$moduleNames = @()
$moduleDeadline = [DateTime]::UtcNow.AddSeconds(45)
do {
  if ($doomProcess.HasExited) {
    $replacement = @(
      Get-Process -Name 'DOOMx64vk' -ErrorAction SilentlyContinue |
        Where-Object { $_.Id -ne $doomProcess.Id }
    )
    if ($replacement.Count -ne 0) {
      throw "The direct process exited and Steam started replacement PID(s) $($replacement.Id -join ', '). Environment inheritance is unverified."
    }
    throw "DOOM exited before RenoDX initialization (exit code $($doomProcess.ExitCode))."
  }

  try {
    $moduleNames = @(Get-ModuleNames $doomProcess.Id)
  } catch {
    $moduleNames = @()
  }
  if (($moduleNames -contains 'ReShade64.dll') -and
      ($moduleNames -contains 'renodx-doom2016.addon64')) {
    break
  }
  Start-Sleep -Milliseconds 500
} while ([DateTime]::UtcNow -lt $moduleDeadline)

if ($moduleNames -notcontains 'ReShade64.dll') {
  throw "PID $($doomProcess.Id) did not load ReShade64.dll within 45 seconds."
}
if ($moduleNames -notcontains 'renodx-doom2016.addon64') {
  throw "PID $($doomProcess.Id) loaded ReShade but not renodx-doom2016.addon64."
}

$forbiddenModules = @(
  'dlss5-vk-bridge.dll',
  'SteamOverlayVulkanLayer64.dll'
)
if ($IsolationMode -eq 'AllExternal') {
  $forbiddenModules += @(
    'RTSSHooks64.dll',
    'RTSSVkLayer64.dll',
    'graphics-hook64.dll',
    'VkLayer_steam_fossilize64.dll',
    'EOSOVH-Win64-Shipping.dll',
    'renderdoc.dll',
    'WarpVizTarget.dll',
    'ngfx-capture-interception.dll',
    'Nvda.Graphics.Interception.dll',
    'ShaderDebuggerAPIInjection.dll'
  )
}
$loadedForbiddenModules = @(
  $moduleNames |
    Where-Object { $forbiddenModules -contains $_ } |
    Sort-Object -Unique
)
if ($loadedForbiddenModules.Count -ne 0) {
  throw "$IsolationMode launch verification failed for PID $($doomProcess.Id); still loaded: $($loadedForbiddenModules -join ', '). The process remains running for inspection."
}

$result = [ordered] @{
  ProcessId = $doomProcess.Id
  Executable = $exePath
  IsolationMode = $IsolationMode
  ReShadeLoaded = $true
  AddonLoaded = $true
  AppliedDisableVariables = ($disableVariables.Keys -join '; ')
  AntiAliasingMode = $AntiAliasingMode
  HandleSlopePerSecond = $null
  PrivateMiBPerSecond = $null
}

if ($MeasureHandles) {
  if ($WarmupSeconds -gt 0) {
    Write-Host "Warm-up: $WarmupSeconds seconds. Reach a stable gameplay scene before sampling."
    Start-Sleep -Seconds $WarmupSeconds
  }

  $sampleCount = [Math]::Floor($SampleSeconds / $SampleIntervalSeconds) + 1
  $samples = [System.Collections.Generic.List[object]]::new()
  $stopwatch = [System.Diagnostics.Stopwatch]::StartNew()
  for ($index = 0; $index -lt $sampleCount; ++$index) {
    if ($doomProcess.HasExited) { throw 'DOOM exited during handle sampling.' }
    $doomProcess.Refresh()
    $samples.Add([pscustomobject] @{
      Time = $stopwatch.Elapsed.TotalSeconds
      Handles = [double] $doomProcess.HandleCount
      PrivateBytes = [double] $doomProcess.PrivateMemorySize64
    })
    if ($index + 1 -lt $sampleCount) {
      Start-Sleep -Seconds $SampleIntervalSeconds
    }
  }

  function Get-LinearSlope($Rows, [string] $PropertyName) {
    [double] $sumX = 0
    [double] $sumY = 0
    [double] $sumXX = 0
    [double] $sumXY = 0
    foreach ($row in $Rows) {
      [double] $x = $row.Time
      [double] $y = $row.$PropertyName
      $sumX += $x
      $sumY += $y
      $sumXX += $x * $x
      $sumXY += $x * $y
    }
    [double] $count = $Rows.Count
    [double] $denominator = ($count * $sumXX) - ($sumX * $sumX)
    if ([Math]::Abs($denominator) -lt 1e-9) {
      return [double]::NaN
    }
    return (($count * $sumXY) - ($sumX * $sumY)) / $denominator
  }

  $result.HandleSlopePerSecond =
    [Math]::Round((Get-LinearSlope $samples 'Handles'), 3)
  $result.PrivateMiBPerSecond =
    [Math]::Round((Get-LinearSlope $samples 'PrivateBytes') / 1MB, 3)
  if ($result.HandleSlopePerSecond -gt 10) {
    Write-Warning "Handle growth remains abnormal: $($result.HandleSlopePerSecond) handles/second."
  }
}

[pscustomobject] $result

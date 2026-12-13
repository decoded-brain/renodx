# Use the same SDK for all Windows x64 builds without modifying the runner image.
$ErrorActionPreference = 'Stop'
$version = '1.4.357.0'
$sha256 = '81f474711e9042f4cd22b31b2f7a8870db2e428b21586fb43dd80150be97310d'
$sdk = Join-Path $env:RUNNER_TEMP "VulkanSDK-$version"

if (-not (Test-Path -LiteralPath "$sdk\Lib\vulkan-1.lib")) {
  $installer = Join-Path $env:RUNNER_TEMP "vulkansdk-$version.exe"
  $url = "https://sdk.lunarg.com/sdk/download/$version/windows/vulkansdk-windows-X64-$version.exe"
  Invoke-WebRequest -Uri $url -OutFile $installer -MaximumRetryCount 2
  if ((Get-FileHash -LiteralPath $installer -Algorithm SHA256).Hash -ne $sha256) {
    throw "Vulkan SDK $version checksum mismatch"
  }

  $arguments = "--root ""$sdk"" --accept-licenses --default-answer --confirm-command install copy_only=1"
  $process = Start-Process -FilePath $installer -ArgumentList $arguments -Wait -PassThru -WindowStyle Hidden
  if ($process.ExitCode -ne 0) {
    throw "Vulkan SDK setup failed with exit code $($process.ExitCode)"
  }
}

foreach ($file in 'Include\vulkan\vulkan.h', 'Lib\vulkan-1.lib') {
  if (-not (Test-Path -LiteralPath (Join-Path $sdk $file) -PathType Leaf)) {
    throw "Vulkan SDK is missing $file"
  }
}
"VULKAN_SDK=$sdk" >> $env:GITHUB_ENV

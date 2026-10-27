# build_prism_x86.ps1 - Rebuild the vendored 32-bit prism.dll (screen reader / TTS library).
#
# Prism upstream only publishes x64/arm64 Windows binaries, but the game is a
# 32-bit executable, so the DLL is built from source with MSVC for Win32.
# Requires Visual Studio 2022 or later with the C++ workload (x86 tools).
#
# Usage: powershell -ExecutionPolicy Bypass -File pc/tools/build_prism_x86.ps1 [-Tag v0.18.3]
param(
    [string]$Tag = "v0.18.3",
    [string]$WorkDir = "$env:TEMP\prism-build"
)
$ErrorActionPreference = "Stop"

$dest = Join-Path $PSScriptRoot "..\lib\prism"
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$cmake = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if (-not (Test-Path $cmake)) { $cmake = "cmake" }

if (-not (Test-Path $WorkDir)) {
    git clone --depth 1 --branch $Tag https://github.com/ethindp/prism.git $WorkDir
}
& $cmake -S $WorkDir -B "$WorkDir\build-x86" -A Win32 `
    -DPRISM_ENABLE_DEMOS=OFF -DPRISM_ENABLE_TESTS=OFF -DPRISM_ENABLE_SHIMS=OFF -DPRISM_ENABLE_LINTING=OFF
& $cmake --build "$WorkDir\build-x86" --config Release --parallel

Copy-Item "$WorkDir\build-x86\Release\prism.dll" $dest -Force
Copy-Item "$WorkDir\include\prism.h" $dest -Force
Copy-Item "$WorkDir\build-x86\generated\include\prism_version.h" $dest -Force
Copy-Item "$WorkDir\LICENSE" (Join-Path $dest "LICENSE-PRISM.txt") -Force
Copy-Item "$WorkDir\NOTICE" (Join-Path $dest "NOTICE-PRISM.txt") -Force
Write-Host "prism.dll ($Tag, Win32) copied to $dest"

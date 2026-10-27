# fetch_steamaudio.ps1 - Download the 32-bit Steam Audio runtime used by the optional HRTF mode.
#
# phonon.dll (Valve Steam Audio, Apache-2.0) is ~46 MB, so it is not committed.
# The game loads it only when "hrtf=1" is set in settings.ini (or toggled in the
# Accessibility options); without it the game uses normal stereo audio.
#
# Usage: powershell -ExecutionPolicy Bypass -File pc/tools/fetch_steamaudio.ps1 [-Version 4.8.1]
param(
    [string]$Version = "4.8.1"
)
$ErrorActionPreference = "Stop"

$root = Resolve-Path (Join-Path $PSScriptRoot "..")
$dest = Join-Path $root "lib\steamaudio"
$zip = Join-Path $env:TEMP "steamaudio_$Version.zip"
$url = "https://github.com/ValveSoftware/steam-audio/releases/download/v$Version/steamaudio_$Version.zip"

if (-not (Test-Path $zip)) {
    Write-Host "Downloading $url"
    Invoke-WebRequest -Uri $url -OutFile $zip
}
$tmp = Join-Path $env:TEMP "steamaudio_$Version"
if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
Expand-Archive -Path $zip -DestinationPath $tmp

New-Item -ItemType Directory -Force $dest | Out-Null
Copy-Item (Join-Path $tmp "steamaudio\lib\windows-x86\phonon.dll") $dest -Force
Copy-Item (Join-Path $tmp "steamaudio\include\phonon.h") $dest -Force
Copy-Item (Join-Path $tmp "steamaudio\include\phonon_interfaces.h") $dest -Force
Copy-Item (Join-Path $tmp "steamaudio\include\phonon_version.h") $dest -Force
Copy-Item (Join-Path $tmp "steamaudio\THIRDPARTY.md") (Join-Path $dest "THIRDPARTY-STEAMAUDIO.md") -Force
Remove-Item -Recurse -Force $tmp
Write-Host "Steam Audio $Version (windows-x86) installed to $dest"
Write-Host "Re-run the build so phonon.dll is copied next to AnimalCrossing.exe."

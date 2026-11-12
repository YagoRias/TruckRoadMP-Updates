# Deploys the freshly built client DLL to every place it is loaded from.
#
#   * <repo>\bin                    - the runtime directory of the launcher
#   * <Desktop>\TruckRoadMP\bin     - the installed copy the players actually use
#
# The client is published under both names: `truckroad.dll` is the canonical name and
# `dinput8.dll` is the DirectInput proxy copy that is dropped next to the game.
param(
    [string]$DllPath = "D:\TruckRoadMP\client\build\bin\truckroad.dll",
    [string]$DesktopInstall = "$env:USERPROFILE\Desktop\TruckRoadMP"
)

$ErrorActionPreference = "Stop"

if (!(Test-Path $DllPath)) { throw "Client DLL not found: $DllPath" }

$targets = @(
    "D:\TruckRoadMP\bin",
    (Join-Path $DesktopInstall "bin")
)

foreach ($dir in $targets) {
    if (!(Test-Path $dir)) {
        Write-Host "[SKIP] $($dir) does not exist" -ForegroundColor DarkGray
        continue
    }
    Copy-Item $DllPath (Join-Path $dir "truckroad.dll") -Force
    Copy-Item $DllPath (Join-Path $dir "dinput8.dll") -Force
    $f = Get-Item (Join-Path $dir "truckroad.dll")
    Write-Host ("[OK] {0}  ({1} bytes, {2})" -f $f.FullName, $f.Length, $f.LastWriteTime) -ForegroundColor Green
}

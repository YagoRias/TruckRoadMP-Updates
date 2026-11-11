$ErrorActionPreference = "Stop"

# Native build tools (cargo / cmake / g++) write their progress to stderr. With
# $ErrorActionPreference = "Stop" PowerShell turns those stderr lines into terminating
# errors and aborts the packaging run even though the tool succeeded. This helper runs a
# native command with the preference temporarily relaxed and lets the caller check
# $LASTEXITCODE, which is the real success indicator.
function Invoke-NativeCommand {
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [string[]]$Arguments = @()
    )
    $previous = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        # Out-Host keeps the tool output on the console instead of the pipeline, so the
        # function returns the exit code only.
        & $FilePath @Arguments | Out-Host
        return $LASTEXITCODE
    }
    finally {
        $ErrorActionPreference = $previous
    }
}

# Stamp version.json with the real release version + build time (UTC) so the updater and users see a fresh build
$releaseVersion = "v0.3.6"
$vj = [ordered]@{ version = $releaseVersion; name = "TruckRoadMP"; updated_at = (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ss.000Z") }
$vjJson = ($vj | ConvertTo-Json)
[IO.File]::WriteAllText("D:\TruckRoadMP\version.json", $vjJson, (New-Object Text.UTF8Encoding $false))
if (Test-Path "D:\TruckRoadMP\launcher-dist\resources\app") {
    [IO.File]::WriteAllText("D:\TruckRoadMP\launcher-dist\resources\app\version.json", $vjJson, (New-Object Text.UTF8Encoding $false))
}

Write-Host "Creating Release Packages for v0.3.6 (Native Rust AAA Launcher + Zero-Dependency GameHelper + GPS Radar)..." -ForegroundColor Cyan

$stageRoot = "D:\TruckRoadMP\target\packaging_stage"
if (Test-Path $stageRoot) { Remove-Item $stageRoot -Recurse -Force }
New-Item -ItemType Directory -Path $stageRoot | Out-Null

# Clean up previous zip files from Desktop
$oldZips = @(
    "$env:USERPROFILE\Desktop\TruckRoadMP-Lite-v0.1.0-Direct.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.1.0-Alpha.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.2.0.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.2.4.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.2.5.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.2.6.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.2.7.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.2.8.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.2.9.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.3.0.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.3.1.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Patch-v0.3.1.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.3.2.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Patch-v0.3.2.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.3.3.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Patch-v0.3.3.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.3.4.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Patch-v0.3.4.zip",
    "D:\TruckRoadMP\TruckRoadMP-Client-v0.3.1.zip",
    "D:\TruckRoadMP\TruckRoadMP-Client-v0.3.2.zip",
    "D:\TruckRoadMP\TruckRoadMP-Client-v0.3.3.zip",
    "D:\TruckRoadMP\TruckRoadMP-Client-v0.3.4.zip"
)
foreach ($z in $oldZips) {
    if (Test-Path $z) { Remove-Item $z -Force -ErrorAction SilentlyContinue }
}

# Stop any running instances to allow binary updates
Stop-Process -Name "TruckRoadLauncher", "truckroad-launcher", "gamehelper" -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 500

# Ensure GCC Runtime DLLs exist in bin
$mingwBin = "C:\Users\demir\AppData\Local\Microsoft\WinGet\Packages\BrechtSanders.WinLibs.POSIX.MSVCRT.LLVM_Microsoft.Winget.Source_8wekyb3d8bbwe\mingw64\bin"
if (Test-Path "$mingwBin\libgcc_s_seh-1.dll") {
    Copy-Item "$mingwBin\libgcc_s_seh-1.dll" -Destination "D:\TruckRoadMP\bin\" -Force
    Copy-Item "$mingwBin\libstdc++-6.dll" -Destination "D:\TruckRoadMP\bin\" -Force
    Copy-Item "$mingwBin\libwinpthread-1.dll" -Destination "D:\TruckRoadMP\bin\" -Force
}

# 1. Rebuild Rust Workspace (TruckRoadLauncher.exe, truckroad-auth.exe, truckroad-server.exe)
Write-Host "Compiling native Rust Launcher, Auth Security Core, and Server (cargo build --release)..." -ForegroundColor Yellow
$cargoExit = Invoke-NativeCommand -FilePath "cargo" -Arguments @("build", "--release")
if ($cargoExit -ne 0) { throw "Cargo build failed with code $cargoExit" }

Copy-Item "D:\TruckRoadMP\target\release\TruckRoadLauncher.exe" "D:\TruckRoadMP\TruckRoadLauncher.exe" -Force
Copy-Item "D:\TruckRoadMP\target\release\TruckRoadLauncher.exe" "D:\TruckRoadMP\bin\TruckRoadLauncher.exe" -Force
Copy-Item "D:\TruckRoadMP\target\release\TruckRoadLauncher.exe" "D:\TruckRoadMP\bin\truckroad-launcher.exe" -Force
Copy-Item "D:\TruckRoadMP\target\release\truckroad-auth.exe" "D:\TruckRoadMP\bin\truckroad-auth.exe" -Force
Copy-Item "D:\TruckRoadMP\target\release\truckroad-server.exe" "D:\TruckRoadMP\bin\truckroad-server.exe" -Force

# 2. Sync UI assets to project root src
Write-Host "Syncing UI assets to root src directory..." -ForegroundColor Yellow
if (!(Test-Path "D:\TruckRoadMP\src")) {
    New-Item -ItemType Directory -Path "D:\TruckRoadMP\src" -Force | Out-Null
}
Copy-Item "D:\TruckRoadMP\launcher-gui\src\*" -Destination "D:\TruckRoadMP\src\" -Recurse -Force

# 3. Rebuild C++ Client DLL and dinput8 proxy
Write-Host "Compiling client DLL (truckroad.dll / dinput8.dll)..." -ForegroundColor Yellow
$cmakeExit = Invoke-NativeCommand -FilePath "cmake" -Arguments @("--build", "D:\TruckRoadMP\client\build", "--config", "Release")
if ($cmakeExit -ne 0) { throw "CMake build failed with code $cmakeExit" }

if (Test-Path "D:\TruckRoadMP\client\build\bin\truckroad.dll") {
    Copy-Item "D:\TruckRoadMP\client\build\bin\truckroad.dll" "D:\TruckRoadMP\bin\truckroad.dll" -Force
    Copy-Item "D:\TruckRoadMP\client\build\bin\truckroad.dll" "D:\TruckRoadMP\bin\dinput8.dll" -Force
}

# 3.5 Rebuild Silent Native GameHelper (Phase 1 Injector) - Fully Static, Zero MinGW DLL dependencies
Write-Host "Compiling silent GameHelper (gamehelper.exe)..." -ForegroundColor Yellow
$gppExit = Invoke-NativeCommand -FilePath "g++" -Arguments @("-O3", "-municode", "-mwindows", "-static", "-static-libgcc", "-static-libstdc++", "D:\TruckRoadMP\gamehelper\main.cpp", "-o", "D:\TruckRoadMP\bin\gamehelper.exe", "-lshlwapi", "-lpsapi")
if ($gppExit -ne 0) { throw "GameHelper build failed with code $gppExit" }

# -------------------------------------------------------------
# 4. Package Full Client v0.3.6 ZIP (Pure Native Rust - Zero Electron!)
# -------------------------------------------------------------
Write-Host "Staging Full Client v0.3.6 package..." -ForegroundColor Yellow
$clientStage = "$stageRoot\full\TruckRoadMP"
New-Item -ItemType Directory -Path "$clientStage\bin" -Force | Out-Null
New-Item -ItemType Directory -Path "$clientStage\src" -Force | Out-Null
New-Item -ItemType Directory -Path "$clientStage\assets" -Force | Out-Null
New-Item -ItemType Directory -Path "$clientStage\tools" -Force | Out-Null
New-Item -ItemType Directory -Path "$clientStage\deploy" -Force | Out-Null

Copy-Item "D:\TruckRoadMP\NASIL_KURULUR.txt" -Destination "$clientStage\NASIL_KURULUR.txt" -Force
Copy-Item "D:\TruckRoadMP\TruckRoadLauncher.exe" -Destination "$clientStage\TruckRoadLauncher.exe" -Force
Copy-Item "D:\TruckRoadMP\version.json" -Destination "$clientStage\version.json" -Force
Copy-Item "D:\TruckRoadMP\ncz_zones.txt" -Destination "$clientStage\ncz_zones.txt" -Force -ErrorAction SilentlyContinue
Copy-Item "D:\TruckRoadMP\deploy\*" -Destination "$clientStage\deploy\" -Recurse -Force

# UI Source (HTML, CSS, JS, fonts, audio, truck hero photos)
Copy-Item "D:\TruckRoadMP\src\*" -Destination "$clientStage\src\" -Recurse -Force

# Assets (only sounds and branding icons needed in root assets)
New-Item -ItemType Directory -Path "$clientStage\assets\sounds" -Force | Out-Null
if (Test-Path "D:\TruckRoadMP\assets\sounds") {
    Copy-Item "D:\TruckRoadMP\assets\sounds\*" -Destination "$clientStage\assets\sounds\" -Recurse -Force
}
if (Test-Path "D:\TruckRoadMP\assets\app_icon.ico") {
    Copy-Item "D:\TruckRoadMP\assets\app_icon.ico" -Destination "$clientStage\assets\app_icon.ico" -Force
}

# Binaries + Essential Core DLLs + Map Radar Database
Copy-Item "D:\TruckRoadMP\bin\truckroad.dll" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\dinput8.dll" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\gamehelper.exe" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\TruckRoadLauncher.exe" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-auth.exe" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\scs-telemetry.dll" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-server.exe" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-server-linux" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\libgcc_s_seh-1.dll" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\libstdc++-6.dll" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\libwinpthread-1.dll" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\roads.bin" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\ncz_zones.txt" -Destination "$clientStage\bin\" -Force

# Tools
Copy-Item "D:\TruckRoadMP\tools\standalone_test_bot.py" -Destination "$clientStage\tools\" -Force
Copy-Item "D:\TruckRoadMP\tools\Start-TestBot.bat" -Destination "$clientStage\tools\" -Force

$clientZipDest = "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.3.6.zip"
$clientZipLocal = "D:\TruckRoadMP\TruckRoadMP-Client-v0.3.6.zip"
if (Test-Path $clientZipDest) { Remove-Item $clientZipDest -Force }
if (Test-Path $clientZipLocal) { Remove-Item $clientZipLocal -Force }

Compress-Archive -Path "$stageRoot\full\TruckRoadMP" -DestinationPath $clientZipDest -CompressionLevel Optimal
Copy-Item $clientZipDest -Destination $clientZipLocal -Force
$clientSizeMb = [math]::Round((Get-Item $clientZipDest).Length / 1MB, 2)
Write-Host "[OK] Created $clientZipDest and $clientZipLocal (Size: $clientSizeMb MB)" -ForegroundColor Green

# -------------------------------------------------------------
# 5. Package Patch v0.3.6 ZIP (For Native Auto-Updater)
# -------------------------------------------------------------
Write-Host "Staging Patch v0.3.6 package..." -ForegroundColor Yellow
$patchStage = "$stageRoot\patch"
New-Item -ItemType Directory -Path "$patchStage\bin" -Force | Out-Null
New-Item -ItemType Directory -Path "$patchStage\src" -Force | Out-Null

Copy-Item "D:\TruckRoadMP\TruckRoadLauncher.exe" -Destination "$patchStage\TruckRoadLauncher.exe" -Force
Copy-Item "D:\TruckRoadMP\version.json" -Destination "$patchStage\version.json" -Force
Copy-Item "D:\TruckRoadMP\ncz_zones.txt" -Destination "$patchStage\ncz_zones.txt" -Force -ErrorAction SilentlyContinue
Copy-Item "D:\TruckRoadMP\src\*" -Destination "$patchStage\src\" -Recurse -Force

Copy-Item "D:\TruckRoadMP\bin\truckroad.dll" -Destination "$patchStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\dinput8.dll" -Destination "$patchStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\gamehelper.exe" -Destination "$patchStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\TruckRoadLauncher.exe" -Destination "$patchStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-auth.exe" -Destination "$patchStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\scs-telemetry.dll" -Destination "$patchStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\libgcc_s_seh-1.dll" -Destination "$patchStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\libstdc++-6.dll" -Destination "$patchStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\libwinpthread-1.dll" -Destination "$patchStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\roads.bin" -Destination "$patchStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\ncz_zones.txt" -Destination "$patchStage\bin\" -Force

# Backward compatibility for legacy folders if present
New-Item -ItemType Directory -Path "$patchStage\launcher-dist\bin" -Force | Out-Null
New-Item -ItemType Directory -Path "$patchStage\launcher-dist\resources\bin" -Force | Out-Null
New-Item -ItemType Directory -Path "$patchStage\launcher-dist\resources\app\src" -Force | Out-Null
Copy-Item "D:\TruckRoadMP\bin\truckroad-auth.exe" -Destination "$patchStage\launcher-dist\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-auth.exe" -Destination "$patchStage\launcher-dist\resources\bin\" -Force
Copy-Item "D:\TruckRoadMP\src\*" -Destination "$patchStage\launcher-dist\resources\app\src\" -Recurse -Force
Copy-Item "D:\TruckRoadMP\version.json" -Destination "$patchStage\launcher-dist\resources\app\version.json" -Force

$patchZipTarget = "D:\TruckRoadMP\target\TruckRoadMP-Patch-v0.3.6.zip"
$patchZipDesktop = "$env:USERPROFILE\Desktop\TruckRoadMP-Patch-v0.3.6.zip"
if (Test-Path $patchZipTarget) { Remove-Item $patchZipTarget -Force }
if (Test-Path $patchZipDesktop) { Remove-Item $patchZipDesktop -Force }

Compress-Archive -Path "$patchStage\*" -DestinationPath $patchZipTarget -CompressionLevel Optimal
Copy-Item $patchZipTarget -Destination $patchZipDesktop -Force
$patchSizeMb = [math]::Round((Get-Item $patchZipTarget).Length / 1MB, 2)
Write-Host "[OK] Created $patchZipTarget and $patchZipDesktop (Size: $patchSizeMb MB)" -ForegroundColor Green

# -------------------------------------------------------------
# 6. Synchronize user Desktop installation if present
# -------------------------------------------------------------
$desktopInstalls = @(
    "$env:USERPROFILE\Desktop\TruckRoadMP",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.2.7\TruckRoadMP"
)
foreach ($desktopInstall in $desktopInstalls) {
    if (Test-Path $desktopInstall) {
        Write-Host "Updating local desktop installation at $desktopInstall..." -ForegroundColor Yellow
        Copy-Item "D:\TruckRoadMP\TruckRoadLauncher.exe" -Destination "$desktopInstall\TruckRoadLauncher.exe" -Force
        Copy-Item "D:\TruckRoadMP\version.json" -Destination "$desktopInstall\version.json" -Force
        Copy-Item "D:\TruckRoadMP\ncz_zones.txt" -Destination "$desktopInstall\ncz_zones.txt" -Force -ErrorAction SilentlyContinue

        New-Item -ItemType Directory -Path "$desktopInstall\src" -Force | Out-Null
        Copy-Item "D:\TruckRoadMP\src\*" -Destination "$desktopInstall\src\" -Recurse -Force

        New-Item -ItemType Directory -Path "$desktopInstall\bin" -Force | Out-Null
        Copy-Item "D:\TruckRoadMP\bin\truckroad.dll" -Destination "$desktopInstall\bin\truckroad.dll" -Force
        Copy-Item "D:\TruckRoadMP\bin\dinput8.dll" -Destination "$desktopInstall\bin\dinput8.dll" -Force
        Copy-Item "D:\TruckRoadMP\bin\TruckRoadLauncher.exe" -Destination "$desktopInstall\bin\TruckRoadLauncher.exe" -Force
        Copy-Item "D:\TruckRoadMP\bin\truckroad-launcher.exe" -Destination "$desktopInstall\bin\truckroad-launcher.exe" -Force
        Copy-Item "D:\TruckRoadMP\bin\truckroad-auth.exe" -Destination "$desktopInstall\bin\truckroad-auth.exe" -Force
        Copy-Item "D:\TruckRoadMP\bin\scs-telemetry.dll" -Destination "$desktopInstall\bin\scs-telemetry.dll" -Force
        Copy-Item "D:\TruckRoadMP\bin\gamehelper.exe" -Destination "$desktopInstall\bin\gamehelper.exe" -Force
        Copy-Item "D:\TruckRoadMP\bin\libgcc_s_seh-1.dll" -Destination "$desktopInstall\bin\libgcc_s_seh-1.dll" -Force
        Copy-Item "D:\TruckRoadMP\bin\libstdc++-6.dll" -Destination "$desktopInstall\bin\libstdc++-6.dll" -Force
        Copy-Item "D:\TruckRoadMP\bin\libwinpthread-1.dll" -Destination "$desktopInstall\bin\libwinpthread-1.dll" -Force
        Copy-Item "D:\TruckRoadMP\bin\roads.bin" -Destination "$desktopInstall\bin\roads.bin" -Force
        Copy-Item "D:\TruckRoadMP\bin\ncz_zones.txt" -Destination "$desktopInstall\bin\ncz_zones.txt" -Force

        New-Item -ItemType Directory -Path "$desktopInstall\tools" -Force | Out-Null
        Copy-Item "D:\TruckRoadMP\tools\standalone_test_bot.py" -Destination "$desktopInstall\tools\" -Force
        Copy-Item "D:\TruckRoadMP\tools\Start-TestBot.bat" -Destination "$desktopInstall\tools\" -Force

        # If old launcher-dist exists, also refresh app assets there
        if (Test-Path "$desktopInstall\launcher-dist\resources\app") {
            Copy-Item "D:\TruckRoadMP\src\*" -Destination "$desktopInstall\launcher-dist\resources\app\src\" -Recurse -Force
            Copy-Item "D:\TruckRoadMP\version.json" -Destination "$desktopInstall\launcher-dist\resources\app\version.json" -Force
        }
        Write-Host "[OK] Desktop installation successfully updated to Native Rust v0.3.6 at $desktopInstall!" -ForegroundColor Green
    }
}

# Cleanup stage
Remove-Item $stageRoot -Recurse -Force

# Refresh Windows Shell Icon Cache
python -c "import ctypes; ctypes.windll.shell32.SHChangeNotify(0x08000000, 0, 0, 0)" 2>$null

Write-Host "==========================================================" -ForegroundColor Green
Write-Host "Zero-Dependency Packaging Complete for v0.3.6!" -ForegroundColor Green
Write-Host "Full Client ZIP Size: $clientSizeMb MB" -ForegroundColor Green
Write-Host "Patch ZIP Size:       $patchSizeMb MB" -ForegroundColor Green
Write-Host "==========================================================" -ForegroundColor Green

$ErrorActionPreference = "Stop"

Write-Host "Creating Release Packages for v0.3.1..." -ForegroundColor Cyan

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
    "$env:USERPROFILE\Desktop\TruckRoadMP-Patch-v0.2.7.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Patch-v0.2.8.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Patch-v0.2.9.zip",
    "$env:USERPROFILE\Desktop\TruckRoadMP-Patch-v0.3.0.zip",
    "D:\TruckRoadMP\TruckRoadMP-Client-v0.2.8.zip",
    "D:\TruckRoadMP\TruckRoadMP-Client-v0.2.9.zip",
    "D:\TruckRoadMP\TruckRoadMP-Client-v0.3.0.zip"
)
foreach ($z in $oldZips) {
    if (Test-Path $z) { Remove-Item $z -Force }
}

# Rebuild Rust Binaries (truckroad-auth.exe, truckroad-server.exe)
Write-Host "Compiling native Rust security core and server (cargo build --release)..." -ForegroundColor Yellow
cargo build --release
if ($LASTEXITCODE -ne 0) { throw "Cargo build failed with code $LASTEXITCODE" }
Copy-Item "D:\TruckRoadMP\target\release\truckroad-auth.exe" "D:\TruckRoadMP\bin\truckroad-auth.exe" -Force
Copy-Item "D:\TruckRoadMP\target\release\truckroad-server.exe" "D:\TruckRoadMP\bin\truckroad-server.exe" -Force
New-Item -ItemType Directory -Path "D:\TruckRoadMP\launcher-dist\bin" -Force | Out-Null
New-Item -ItemType Directory -Path "D:\TruckRoadMP\launcher-dist\resources\bin" -Force | Out-Null
Copy-Item "D:\TruckRoadMP\target\release\truckroad-auth.exe" "D:\TruckRoadMP\launcher-dist\bin\truckroad-auth.exe" -Force
Copy-Item "D:\TruckRoadMP\target\release\truckroad-auth.exe" "D:\TruckRoadMP\launcher-dist\resources\bin\truckroad-auth.exe" -Force

# Rebuild C++ Client DLL and dinput8 proxy
Write-Host "Compiling client DLL (TruckRoadClient.dll / dinput8.dll)..." -ForegroundColor Yellow
cmake --build "D:\TruckRoadMP\client\build" --config Release
if ($LASTEXITCODE -ne 0) { throw "CMake build failed with code $LASTEXITCODE" }

# Sync launcher-gui files into launcher-dist/resources/app
Write-Host "Syncing launcher-gui to launcher-dist..." -ForegroundColor Yellow
$distApp = "D:\TruckRoadMP\launcher-dist\resources\app"
Copy-Item "D:\TruckRoadMP\launcher-gui\main.js" -Destination "$distApp\main.js" -Force
Copy-Item "D:\TruckRoadMP\launcher-gui\preload.js" -Destination "$distApp\preload.js" -Force
Copy-Item "D:\TruckRoadMP\launcher-gui\package.json" -Destination "$distApp\package.json" -Force
Copy-Item "D:\TruckRoadMP\version.json" -Destination "$distApp\version.json" -Force
Copy-Item "D:\TruckRoadMP\launcher-gui\src\*" -Destination "$distApp\src\" -Recurse -Force
if (Test-Path "D:\TruckRoadMP\launcher-gui\assets") {
    Copy-Item "D:\TruckRoadMP\launcher-gui\assets\*" -Destination "$distApp\assets\" -Recurse -Force
}

# Ensure fresh binaries are copied to bin and launcher-dist
if (Test-Path "D:\TruckRoadMP\client\build\bin\TruckRoadClient.dll") {
    Copy-Item "D:\TruckRoadMP\client\build\bin\TruckRoadClient.dll" "D:\TruckRoadMP\bin\TruckRoadClient.dll" -Force
    Copy-Item "D:\TruckRoadMP\client\build\bin\TruckRoadClient.dll" "D:\TruckRoadMP\bin\dinput8.dll" -Force
    Copy-Item "D:\TruckRoadMP\client\build\bin\TruckRoadClient.dll" "D:\TruckRoadMP\launcher-dist\resources\TruckRoadClient.dll" -Force
}

# -------------------------------------------------------------
# 1. Package Full Client v0.3.0 ZIP
# -------------------------------------------------------------
$clientStage = "$stageRoot\full\TruckRoadMP"
New-Item -ItemType Directory -Path "$clientStage\bin" -Force | Out-Null
New-Item -ItemType Directory -Path "$clientStage\assets" -Force | Out-Null

Copy-Item "D:\TruckRoadMP\NASIL_KURULUR.txt" -Destination "$clientStage\NASIL_KURULUR.txt" -Force
Copy-Item "D:\TruckRoadMP\TruckRoadLauncher.exe" -Destination "$clientStage\TruckRoadLauncher.exe" -Force
Copy-Item "D:\TruckRoadMP\version.json" -Destination "$clientStage\version.json" -Force

# Assets
Copy-Item "D:\TruckRoadMP\assets\*" -Destination "$clientStage\assets" -Recurse -Force

# Binaries
Copy-Item "D:\TruckRoadMP\bin\TruckRoadClient.dll" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\dinput8.dll" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\TruckRoadLauncher.exe" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-launcher.exe" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\gamehelper.exe" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-auth.exe" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\scs-telemetry.dll" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-server.exe" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-server-linux" -Destination "$clientStage\bin\" -Force

# Tools
New-Item -ItemType Directory -Path "$clientStage\tools" -Force | Out-Null
Copy-Item "D:\TruckRoadMP\tools\standalone_test_bot.py" -Destination "$clientStage\tools\" -Force
Copy-Item "D:\TruckRoadMP\tools\Start-TestBot.bat" -Destination "$clientStage\tools\" -Force

# Launcher Dist (excluding logs and temporary files)
Copy-Item "D:\TruckRoadMP\launcher-dist" -Destination "$clientStage\launcher-dist" -Recurse -Force
if (Test-Path "$clientStage\launcher-dist\truckroad_launcher.log") {
    Remove-Item "$clientStage\launcher-dist\truckroad_launcher.log" -Force
}

$clientZipDest = "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.3.1.zip"
$clientZipLocal = "D:\TruckRoadMP\TruckRoadMP-Client-v0.3.1.zip"
if (Test-Path $clientZipDest) { Remove-Item $clientZipDest -Force }
if (Test-Path $clientZipLocal) { Remove-Item $clientZipLocal -Force }

Compress-Archive -Path "$stageRoot\full\TruckRoadMP" -DestinationPath $clientZipDest -CompressionLevel Optimal
Copy-Item $clientZipDest -Destination $clientZipLocal -Force
Write-Host "[OK] Created $clientZipDest and $clientZipLocal (v0.3.1)" -ForegroundColor Green

# -------------------------------------------------------------
# 2. Package Patch v0.3.1 ZIP (For Auto-Updater)
# -------------------------------------------------------------
$patchStage = "$stageRoot\patch"
New-Item -ItemType Directory -Path "$patchStage\bin" -Force | Out-Null
New-Item -ItemType Directory -Path "$patchStage\launcher-dist\resources\app" -Force | Out-Null

Copy-Item "D:\TruckRoadMP\bin\TruckRoadClient.dll" -Destination "$patchStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\dinput8.dll" -Destination "$patchStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\gamehelper.exe" -Destination "$patchStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-launcher.exe" -Destination "$patchStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-auth.exe" -Destination "$patchStage\bin\" -Force
New-Item -ItemType Directory -Path "$patchStage\launcher-dist\bin" -Force | Out-Null
New-Item -ItemType Directory -Path "$patchStage\launcher-dist\resources\bin" -Force | Out-Null
Copy-Item "D:\TruckRoadMP\bin\truckroad-auth.exe" -Destination "$patchStage\launcher-dist\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-auth.exe" -Destination "$patchStage\launcher-dist\resources\bin\" -Force
Copy-Item "D:\TruckRoadMP\version.json" -Destination "$patchStage\version.json" -Force

Copy-Item "D:\TruckRoadMP\launcher-dist\resources\app\*" -Destination "$patchStage\launcher-dist\resources\app\" -Recurse -Force

$patchZipTarget = "D:\TruckRoadMP\target\TruckRoadMP-Patch-v0.3.1.zip"
$patchZipDesktop = "$env:USERPROFILE\Desktop\TruckRoadMP-Patch-v0.3.1.zip"
if (Test-Path $patchZipTarget) { Remove-Item $patchZipTarget -Force }
if (Test-Path $patchZipDesktop) { Remove-Item $patchZipDesktop -Force }

Compress-Archive -Path "$patchStage\*" -DestinationPath $patchZipTarget -CompressionLevel Optimal
Copy-Item $patchZipTarget -Destination $patchZipDesktop -Force
Write-Host "[OK] Created $patchZipTarget and $patchZipDesktop (v0.3.1)" -ForegroundColor Green

# 3. Synchronize user Desktop installation if present
$desktopInstall = "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.2.7\TruckRoadMP"
if (Test-Path $desktopInstall) {
    Write-Host "Updating local desktop installation at $desktopInstall..." -ForegroundColor Yellow
    Copy-Item "D:\TruckRoadMP\version.json" -Destination "$desktopInstall\version.json" -Force
    Copy-Item "D:\TruckRoadMP\bin\TruckRoadClient.dll" -Destination "$desktopInstall\bin\TruckRoadClient.dll" -Force
    Copy-Item "D:\TruckRoadMP\bin\dinput8.dll" -Destination "$desktopInstall\bin\dinput8.dll" -Force
    Copy-Item "D:\TruckRoadMP\bin\truckroad-auth.exe" -Destination "$desktopInstall\bin\truckroad-auth.exe" -Force
    New-Item -ItemType Directory -Path "$desktopInstall\launcher-dist\bin" -Force | Out-Null
    New-Item -ItemType Directory -Path "$desktopInstall\launcher-dist\resources\bin" -Force | Out-Null
    Copy-Item "D:\TruckRoadMP\bin\truckroad-auth.exe" -Destination "$desktopInstall\launcher-dist\bin\truckroad-auth.exe" -Force
    Copy-Item "D:\TruckRoadMP\bin\truckroad-auth.exe" -Destination "$desktopInstall\launcher-dist\resources\bin\truckroad-auth.exe" -Force
    Copy-Item "D:\TruckRoadMP\bin\TruckRoadClient.dll" -Destination "$desktopInstall\launcher-dist\resources\TruckRoadClient.dll" -Force
    New-Item -ItemType Directory -Path "$desktopInstall\tools" -Force | Out-Null
    Copy-Item "D:\TruckRoadMP\tools\standalone_test_bot.py" -Destination "$desktopInstall\tools\" -Force
    Copy-Item "D:\TruckRoadMP\tools\Start-TestBot.bat" -Destination "$desktopInstall\tools\" -Force
    Copy-Item "D:\TruckRoadMP\launcher-gui\main.js" -Destination "$desktopInstall\launcher-dist\resources\app\main.js" -Force
    Copy-Item "D:\TruckRoadMP\launcher-gui\preload.js" -Destination "$desktopInstall\launcher-dist\resources\app\preload.js" -Force
    Copy-Item "D:\TruckRoadMP\launcher-gui\package.json" -Destination "$desktopInstall\launcher-dist\resources\app\package.json" -Force
    Copy-Item "D:\TruckRoadMP\version.json" -Destination "$desktopInstall\launcher-dist\resources\app\version.json" -Force
    Copy-Item "D:\TruckRoadMP\launcher-gui\src\*" -Destination "$desktopInstall\launcher-dist\resources\app\src\" -Recurse -Force
}

# Cleanup stage
Remove-Item $stageRoot -Recurse -Force

# Refresh Windows Shell Icon Cache
python -c "import ctypes; ctypes.windll.shell32.SHChangeNotify(0x08000000, 0, 0, 0)" 2>$null

Write-Host "Packaging complete for v0.3.1!" -ForegroundColor Cyan

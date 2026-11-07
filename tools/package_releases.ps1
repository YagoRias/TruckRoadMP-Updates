$ErrorActionPreference = "Stop"

Write-Host "Creating Release Packages..." -ForegroundColor Cyan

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
    "D:\TruckRoadMP\TruckRoadMP-Lite-v0.1.0-Direct.zip",
    "D:\TruckRoadMP\TruckRoadMP-Client-v0.1.0-Alpha.zip",
    "D:\TruckRoadMP\TruckRoadMP-Client-v0.2.0.zip",
    "D:\TruckRoadMP\TruckRoadMP-Client-v0.2.4.zip",
    "D:\TruckRoadMP\TruckRoadMP-Client-v0.2.5.zip",
    "D:\TruckRoadMP\TruckRoadMP-Client-v0.2.6.zip",
    "D:\TruckRoadMP\TruckRoadMP-Client-v0.2.7.zip",
    "D:\TruckRoadMP\TruckRoadMP-Client-v0.2.8.zip"
)
foreach ($z in $oldZips) {
    if (Test-Path $z) { Remove-Item $z -Force }
}

# -------------------------------------------------------------
# Package Full Client v0.2.9 ZIP
# -------------------------------------------------------------
$clientStage = "$stageRoot\full\TruckRoadMP"
New-Item -ItemType Directory -Path "$clientStage\bin" -Force | Out-Null
New-Item -ItemType Directory -Path "$clientStage\assets" -Force | Out-Null

Copy-Item "D:\TruckRoadMP\NASIL_KURULUR.txt" -Destination "$clientStage\NASIL_KURULUR.txt" -Force
Copy-Item "D:\TruckRoadMP\TruckRoadLauncher.exe" -Destination "$clientStage\TruckRoadLauncher.exe" -Force

# Assets
Copy-Item "D:\TruckRoadMP\assets\*" -Destination "$clientStage\assets" -Recurse -Force

# Binaries
Copy-Item "D:\TruckRoadMP\bin\TruckRoadClient.dll" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\TruckRoadLauncher.exe" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-launcher.exe" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\gamehelper.exe" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\scs-telemetry.dll" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-server.exe" -Destination "$clientStage\bin\" -Force
Copy-Item "D:\TruckRoadMP\bin\truckroad-server-linux" -Destination "$clientStage\bin\" -Force

# Launcher Dist (excluding logs and temporary files)
Copy-Item "D:\TruckRoadMP\launcher-dist" -Destination "$clientStage\launcher-dist" -Recurse -Force
if (Test-Path "$clientStage\launcher-dist\truckroad_launcher.log") {
    Remove-Item "$clientStage\launcher-dist\truckroad_launcher.log" -Force
}

$clientZipDest = "$env:USERPROFILE\Desktop\TruckRoadMP-Client-v0.2.9.zip"
$clientZipLocal = "D:\TruckRoadMP\TruckRoadMP-Client-v0.2.9.zip"
if (Test-Path $clientZipDest) { Remove-Item $clientZipDest -Force }
if (Test-Path $clientZipLocal) { Remove-Item $clientZipLocal -Force }

Compress-Archive -Path "$stageRoot\full\TruckRoadMP" -DestinationPath $clientZipDest -CompressionLevel Optimal
Copy-Item $clientZipDest -Destination $clientZipLocal -Force
Write-Host "[OK] Created $clientZipDest and $clientZipLocal (v0.2.9)" -ForegroundColor Green

# Cleanup stage
Remove-Item $stageRoot -Recurse -Force

# Refresh Windows Shell Icon Cache
python -c "import ctypes; ctypes.windll.shell32.SHChangeNotify(0x08000000, 0, 0, 0)" 2>$null

Write-Host "Packaging complete!" -ForegroundColor Cyan

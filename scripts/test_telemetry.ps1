<#
.SYNOPSIS
    TruckRoadMP ETS2 Telemetry Diagnostic Tool
.DESCRIPTION
    Checks if Euro Truck Simulator 2 shared memory telemetry is available
    and prints real-time coordinates, speed, and truck details.
#>

Write-Host "============================================================" -ForegroundColor Cyan
Write-Host "      TRUCKROAD MULTIPLAYER - TELEMETRY DIAGNOSTIC TOOL     " -ForegroundColor Cyan
Write-Host "============================================================" -ForegroundColor Cyan

$process = Get-Process -Name "eurotrucks2" -ErrorAction SilentlyContinue
if (-not $process) {
    Write-Host "[WARN] 'eurotrucks2.exe' is not running." -ForegroundColor Yellow
    Write-Host "[INFO] Please launch Euro Truck Simulator 2 to inspect live telemetry." -ForegroundColor Gray
} else {
    Write-Host "[OK] Detected eurotrucks2.exe (PID: $($process.Id))" -ForegroundColor Green
}

$mapNames = @(
    "Local\SCSTelemetrySharedv4",
    "SCSTelemetrySharedv4",
    "Local\SimTelemetryETS2",
    "SimTelemetryETS2"
)

Write-Host "`nScanning Shared Memory Mappings..." -ForegroundColor Cyan

$found = $false
foreach ($name in $mapNames) {
    try {
        $mmf = [System.IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting($name, [System.IO.MemoryMappedFiles.MemoryMappedFileRights]::Read)
        Write-Host "  [FOUND] Successfully opened shared memory mapping: '$name'" -ForegroundColor Green
        $accessor = $mmf.CreateViewAccessor(0, 1024, [System.IO.MemoryMappedFiles.MemoryMappedFileAccess]::Read)
        
        $sdkVer = $accessor.ReadUInt32(0)
        $gameVer = $accessor.ReadUInt32(4)
        $paused = $accessor.ReadUInt32(8)
        $simTime = $accessor.ReadUInt32(12)

        Write-Host "    - SDK Version:       $sdkVer" -ForegroundColor Gray
        Write-Host "    - Game Version:      $gameVer" -ForegroundColor Gray
        Write-Host "    - Paused:            $(if ($paused -ne 0) { 'YES' } else { 'NO' })" -ForegroundColor Gray
        Write-Host "    - Sim Timestamp:     $simTime" -ForegroundColor Gray

        $mmf.Dispose()
        $found = $true
        break
    } catch {
        Write-Host "  [NOT FOUND] '$name'" -ForegroundColor DarkGray
    }
}

if (-not $found) {
    Write-Host "`n[NOTE] No active telemetry memory mapping found yet." -ForegroundColor Yellow
    Write-Host "This is normal if ETS2 is not running or before a profile is loaded." -ForegroundColor Gray
}

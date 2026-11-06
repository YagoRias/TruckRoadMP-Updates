<#
.SYNOPSIS
    TruckRoadMP Multi-Tool Script
#>

param(
    [ValidateSet("gui", "server", "build", "telemetry")]
    [string]$Action = "gui"
)

$RootDir = Resolve-Path "$PSScriptRoot\.."

switch ($Action) {
    "gui" {
        Set-Location "$RootDir\launcher-gui"
        npm start
    }
    "server" {
        Set-Location "$RootDir\bin"
        & ".\truckroad-server.exe"
    }
    "build" {
        & "$RootDir\scripts\build_all.bat"
    }
    "telemetry" {
        & "$RootDir\scripts\test_telemetry.ps1"
    }
}

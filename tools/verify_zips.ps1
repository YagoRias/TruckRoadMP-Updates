param(
    [string]$Version = "v0.3.15"
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.IO.Compression.FileSystem

$zips = @(
    @{ Label = "Full Client"; Path = "D:\TruckRoadMP\TruckRoadMP-Client-$Version.zip"; Prefix = "TruckRoadMP/" },
    @{ Label = "Patch";       Path = "D:\TruckRoadMP\target\TruckRoadMP-Patch-$Version.zip"; Prefix = "" }
)

$requiredRelative = @(
    "TruckRoadLauncher.exe",
    "version.json",
    "bin/truckroad.dll",
    "bin/dinput8.dll",
    "bin/gamehelper.exe",
    "bin/truckroad-auth.exe",
    "src/index.html",
    "src/styles/main.css",
    "src/styles/components.css",
    "src/js/app.js",
    "src/js/live_map.js",
    "src/js/audio.js",
    "src/assets/ats_logo.png",
    "src/assets/app_icon_tr.png",
    "src/assets/cinematic_ets2.webp",
    "src/assets/cinematic_ats.webp",
    "src/assets/map/europe_base.webp",
    "src/assets/map/europe_map_meta.json",
    "src/assets/sounds/ui_hover.wav",
    "src/assets/sounds/ui_click.wav",
    "src/assets/sounds/ui_confirm.wav",
    "src/assets/sounds/ui_error.wav",
    "src/assets/sounds/ui_switch.wav",
    "assets/backgrounds/ets2_sunset.jpg",
    "assets/backgrounds/ets2_convoy_night.jpg",
    "assets/backgrounds/ats_highway_dusk.jpg"
)

$allOk = $true
foreach ($z in $zips) {
    Write-Host "=== VERIFYING $($z.Label): $($z.Path) ===" -ForegroundColor Cyan
    if (-not (Test-Path $z.Path)) {
        Write-Host "  [FAIL] ZIP missing: $($z.Path)" -ForegroundColor Red
        $allOk = $false
        continue
    }
    $archive = [System.IO.Compression.ZipFile]::OpenRead($z.Path)
    try {
        $names = @($archive.Entries | ForEach-Object { $_.FullName -replace '\\', '/' })
        $sizeMb = [math]::Round((Get-Item $z.Path).Length / 1MB, 2)
        Write-Host "  Entries: $($names.Count) | Size: $sizeMb MB"

        foreach ($rel in $requiredRelative) {
            $expected = "$($z.Prefix)$rel"
            if ($names -contains $expected) {
                $entry = $archive.Entries | Where-Object { ($_.FullName -replace '\\', '/') -eq $expected } | Select-Object -First 1
                Write-Host ("  [OK]   {0,-48} ({1} bytes)" -f $expected, $entry.Length) -ForegroundColor Green
            } else {
                Write-Host "  [FAIL] MISSING: $expected" -ForegroundColor Red
                $allOk = $false
            }
        }

        $bad = @($names | Where-Object { $_ -match 'UI_Refs|TruckRoadMP_UI_Refs|\.env$|trump_server\.key' })
        if ($bad.Count -gt 0) {
            Write-Host "  [FAIL] FORBIDDEN ENTRIES FOUND: $($bad -join ', ')" -ForegroundColor Red
            $allOk = $false
        } else {
            Write-Host "  [OK]   Zero UI_Refs / secret files found" -ForegroundColor Green
        }
    } finally {
        $archive.Dispose()
    }
}

if (-not $allOk) {
    exit 1
}
Write-Host "=== ALL ZIP VERIFICATIONS PASSED ($Version) ===" -ForegroundColor Green

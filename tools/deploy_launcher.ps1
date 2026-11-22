# Launcher ve istemci guncellemesini yerel kurulum dizinine kurar:
#   - Rust launcher binary'si (TruckRoadLauncher.exe), auth & server binary'leri
#   - C++ istemci DLL (truckroad.dll, dinput8.dll)
#   - Tum arayuz dosyalari (src/index.html, src/styles/*.css, src/js/*.js, src/assets/*)
#   - Arka plan gorselleri (assets/backgrounds/*) ve version.json
# Hedef: Desktop\TruckRoadMP.
$ErrorActionPreference = 'Stop'

$repo = 'D:\TruckRoadMP'
$dest = 'C:\Users\demir\Desktop\TruckRoadMP'

if (-not (Test-Path $dest)) { Write-Output "HEDEF YOK: $dest"; exit 1 }

New-Item -ItemType Directory -Path (Join-Path $dest 'bin') -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $dest 'src') -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $dest 'assets\backgrounds') -Force | Out-Null

# 1) Rust launcher + auth + server binary'leri
$built = Join-Path $repo 'target\release\TruckRoadLauncher.exe'
if (-not (Test-Path $built)) { $built = Join-Path $repo 'TruckRoadLauncher.exe' }
if (Test-Path $built) {
    Copy-Item -Path $built -Destination (Join-Path $dest 'TruckRoadLauncher.exe') -Force
    Copy-Item -Path $built -Destination (Join-Path $dest 'bin\TruckRoadLauncher.exe') -Force
    Copy-Item -Path $built -Destination (Join-Path $dest 'bin\truckroad-launcher.exe') -Force
    Write-Output "[OK] TruckRoadLauncher.exe ($((Get-Item $built).Length) bayt)"
} else {
    Write-Output "[!] Launcher binary bulunamadi: $built"
}

foreach ($binName in @('truckroad.dll', 'dinput8.dll', 'truckroad-auth.exe', 'truckroad-server.exe', 'gamehelper.exe')) {
    $srcBin = Join-Path $repo "bin\$binName"
    if (Test-Path $srcBin) {
        try {
            Copy-Item -Path $srcBin -Destination (Join-Path $dest "bin\$binName") -Force
            Write-Output "[OK] bin\$binName"
        } catch {
            Write-Output "[!] kopyalanamadi (kilitli olabilir): bin\$binName"
        }
    }
}

# 2) Tum arayuz dosyalari (src/index.html, src/styles/*.css, src/js/*.js dahil live_map.js)
Copy-Item -Path (Join-Path $repo 'src\*') -Destination (Join-Path $dest 'src\') -Recurse -Force
Write-Output "[OK] src\* (tum HTML/CSS/JS/manifest dosyalari senkronize edildi)"

# 3) Arka plan gorselleri ve ses/ikon varliklari
if (Test-Path (Join-Path $repo 'assets\backgrounds')) {
    Copy-Item -Path (Join-Path $repo 'assets\backgrounds\*') -Destination (Join-Path $dest 'assets\backgrounds\') -Recurse -Force
    Write-Output "[OK] assets\backgrounds\*"
}
if (Test-Path (Join-Path $repo 'assets\sounds')) {
    New-Item -ItemType Directory -Path (Join-Path $dest 'assets\sounds') -Force | Out-Null
    Copy-Item -Path (Join-Path $repo 'assets\sounds\*') -Destination (Join-Path $dest 'assets\sounds\') -Recurse -Force
}
if (Test-Path (Join-Path $repo 'assets\app_icon.ico')) {
    Copy-Item -Path (Join-Path $repo 'assets\app_icon.ico') -Destination (Join-Path $dest 'assets\app_icon.ico') -Force
}

# 4) version.json
if (Test-Path (Join-Path $repo 'version.json')) {
    Copy-Item -Path (Join-Path $repo 'version.json') -Destination (Join-Path $dest 'version.json') -Force
    Write-Output "[OK] version.json"
}

$stats = Join-Path $env:APPDATA 'truckroad-launcher\truckroad_driver_stats.json'
if (Test-Path $stats) { Write-Output "[i] istatistik dosyasi: $stats" }

Write-Output "Launcher ve istemci guncellemesi tamamlandi."

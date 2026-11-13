# Launcher guncellemesini kurar:
#   - Rust launcher binary'si (TruckRoadLauncher.exe)
#   - Arayuz dosyalari (src/index.html, src/js/*.js)
# Hedef: once calistirilan launcher'in bulundugu dizin (Desktop/TruckRoadMP).
$ErrorActionPreference = 'Stop'

$repo = 'D:\TruckRoadMP'
$dest = 'C:\Users\demir\Desktop\TruckRoadMP'

if (-not (Test-Path $dest)) { Write-Output "HEDEF YOK: $dest"; exit 1 }

# 1) Rust launcher binary'si
$built = Join-Path $repo 'target\release\TruckRoadLauncher.exe'
if (-not (Test-Path $built)) { $built = Join-Path $repo 'target\release\truckroad-launcher.exe' }
if (Test-Path $built) {
    Copy-Item -Path $built -Destination (Join-Path $dest 'TruckRoadLauncher.exe') -Force
    Copy-Item -Path $built -Destination (Join-Path $dest 'bin\TruckRoadLauncher.exe') -Force
    Write-Output "[OK] TruckRoadLauncher.exe  ($((Get-Item $built).Length) bayt)"
} else {
    Write-Output "[!] Launcher binary bulunamadi: $built"
}

# 2) Arayuz dosyalari
$files = @(
    'index.html',
    'js\app.js',
    'js\audio.js',
    'js\i18n.js'
)
foreach ($f in $files) {
    $src = Join-Path $repo "src\$f"
    $dst = Join-Path $dest "src\$f"
    if ((Test-Path $src) -and (Test-Path (Split-Path $dst))) {
        Copy-Item -Path $src -Destination $dst -Force
        Write-Output "[OK] src\$f"
    } else {
        Write-Output "[!] atlandi: src\$f"
    }
}

# 3) Kullanici oturumundaki eski istatistik dosyasi guncellenir (yeni alan eklendi)
$stats = Join-Path $env:APPDATA 'truckroad-launcher\truckroad_driver_stats.json'
if (Test-Path $stats) { Write-Output "[i] istatistik dosyasi: $stats" }

Write-Output "Launcher guncellemesi tamamlandi."

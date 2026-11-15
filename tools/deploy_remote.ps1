# Uzak sunucuya (HidenCloud / olivia.hidencloud.com) guncel sunucu yukler.
#
# Panel bilgisi:
#   SFTP   : sftp://yagome-182981.ef54c3a8@olivia.hidencloud.com:2022
#   Parola : panel parolasi ile ayni  (OpenSSH sftp etkilesimli sorar)
#
# Kullanim (terminalde, parolayi sifre olarak gir):
#   powershell -ExecutionPolicy Bypass -File tools\deploy_remote.ps1 -RemoteDir /home/yagome/server
#
# Once sadece dosyalari yukler. Servisi yeniden baslatma komutu
# -RestartCommand ile verilir (panel hangi komutla baslatiyorsa onu yaz).
param(
    [string]$Host_ = "olivia.hidencloud.com",
    [int]$Port = 2022,
    [string]$User = "yagome-182981.ef54c3a8",
    [string]$RemoteDir = "/home/yagome/server",
    [string]$LocalDir = "D:\TruckRoadMP\server-deploy-vds",
    [string]$RestartCommand = "",
    [switch]$ListOnly
)

$ErrorActionPreference = "Stop"

$sftp = "C:\Windows\System32\OpenSSH\sftp.exe"
if (!(Test-Path $sftp)) { throw "sftp bulunamadi: $sftp" }
if (!(Test-Path $LocalDir)) { throw "yerel klasor yok: $LocalDir" }

Write-Host "=== Yuklenecek dosyalar ===" -ForegroundColor Cyan
Get-ChildItem $LocalDir -File |
    Where-Object { $_.Extension -in ".x64", ".linux", ".arm64", ".js", ".json", ".env" -or $_.Name -eq ".env" } |
    Select-Object Name, @{n = "KB"; e = { [math]::Round($_.Length / 1KB, 1) } } |
    Format-Table -AutoSize

if ($ListOnly) { return }

$batch = Join-Path $env:TEMP "trmp_sftp_cmds.txt"
$cmds = New-Object System.Collections.Generic.List[string]
$cmds.Add("lcd `"$LocalDir`"")
$cmds.Add("cd `"$RemoteDir`"")

$upload = @(
    "truckroad-server-x64",
    "truckroad-server-arm64",
    "truckroad-server-linux",
    "index.js",
    "bot.js",
    "package.json",
    ".env"
)
foreach ($f in $upload) {
    if (Test-Path (Join-Path $LocalDir $f)) {
        $cmds.Add("put `"$f`" `"$f`"")
    } else {
        Write-Host ("  (atlandi, yok): " + $f) -ForegroundColor DarkYellow
    }
}
$cmds.Add("chmod 755 truckroad-server-x64")
$cmds.Add("chmod 755 truckroad-server-arm64")
$cmds.Add("chmod 755 truckroad-server-linux")
$cmds.Add("ls -la")
$cmds.Add("bye")

Set-Content -Path $batch -Value $cmds -Encoding ASCII

Write-Host ""
Write-Host "=== SFTP: $User@$Host_`:$Port -> $RemoteDir ===" -ForegroundColor Cyan
Write-Host "Parola sorulacak: panel parolasi ile ayni." -ForegroundColor Yellow
& $sftp -P $Port -o StrictHostKeyChecking=accept-new -b $batch "$User@$Host_"
$code = $LASTEXITCODE
if ($code -ne 0) { throw "sftp hata kodu $code" }

Write-Host ""
Write-Host "=== Dosyalar yuklendi ===" -ForegroundColor Green
if ($RestartCommand) {
    Write-Host "Servisi yeniden baslatmak icin panele gec ve su komutu calistir:" -ForegroundColor Yellow
    Write-Host ("    " + $RestartCommand) -ForegroundColor White
    Write-Host "Sonra sunucunun portu dinledigini dogrula:"
    Write-Host "    python tools\standalone_test_bot.py --server olivia.hidencloud.com --port 24699" -ForegroundColor White
} else {
    Write-Host "Simdi panelden servisi yeniden baslat (Restart) ve sonra dogrula:" -ForegroundColor Yellow
    Write-Host "    python tools\standalone_test_bot.py --server olivia.hidencloud.com --port 24699" -ForegroundColor White
}

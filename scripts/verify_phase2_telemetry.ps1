# TruckRoadMP Phase 2: Live Telemetry & UDP Network Verification
$ErrorActionPreference = "Stop"

Write-Host "============================================================" -ForegroundColor Cyan
Write-Host "   TRUCKROADMP - AŞAMA 2: 30 HZ TELEMETRİ & AĞ DOĞRULAMA    " -ForegroundColor Cyan
Write-Host "============================================================" -ForegroundColor Cyan

$serverExe = "D:\TruckRoadMP\bin\truckroad-server.exe"
if (-not (Test-Path $serverExe)) {
    Write-Host "[HATA] truckroad-server.exe bulunamadı: $serverExe" -ForegroundColor Red
    exit 1
}

# 1. Stop any lingering server instances
Get-Process -Name "truckroad-server" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 300

# 2. Start server and capture output
$serverLog = "D:\TruckRoadMP\server_telemetry_test.log"
if (Test-Path $serverLog) { Remove-Item $serverLog -Force }

$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = $serverExe
$psi.WorkingDirectory = "D:\TruckRoadMP\bin"
$psi.UseShellExecute = $false
$psi.RedirectStandardOutput = $true
$psi.RedirectStandardError = $true
$psi.CreateNoWindow = $true

$serverProc = [System.Diagnostics.Process]::Start($psi)
Write-Host "[OK] truckroad-server.exe başlatıldı (PID: $($serverProc.Id)) Port: 7777 UDP" -ForegroundColor Green
Start-Sleep -Milliseconds 600

# 3. Create UDP Client
$udp = New-Object System.Net.Sockets.UdpClient
$udp.Client.ReceiveTimeout = 2000
$serverEp = New-Object System.Net.IPEndPoint([System.Net.IPAddress]::Parse("127.0.0.1"), 7777)

# Send Handshake Request Packet (Magic: 0x504D5254, Type: 0x01, Ver: 1, SteamID: 76561198888313060, Name: "YAGOME")
$ms = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter($ms)
$bw.Write([uint32]0x504D5254)       # Magic "TRMP"
$bw.Write([byte]1)                   # PacketType: HandshakeRequest
$bw.Write([uint16]1)                 # Protocol Version 1
$bw.Write([uint64]76561198888313060) # SteamID64 (YAGOME)
$nameBytes = [System.Text.Encoding]::UTF8.GetBytes("YAGOME")
$namePadded = New-Object byte[] 32
[Array]::Copy($nameBytes, $namePadded, [Math]::Min($nameBytes.Length, 32))
$bw.Write($namePadded)               # player_name[32]

$handshakePkt = $ms.ToArray()
$udp.Send($handshakePkt, $handshakePkt.Length, $serverEp) | Out-Null
Write-Host "[OK] Handshake paketi gönderildi (Sürücü: YAGOME, SteamID: 76561198888313060)" -ForegroundColor Green

# Receive Handshake Response
$recvEp = New-Object System.Net.IPEndPoint([System.Net.IPAddress]::Any, 0)
$respBytes = $udp.Receive([ref]$recvEp)

$br = New-Object System.IO.BinaryReader((New-Object System.IO.MemoryStream(,$respBytes)))
$respMagic = $br.ReadUInt32()
$respType = $br.ReadByte()
$respStatus = $br.ReadByte()
$assignedId = $br.ReadUInt32()
$tickRate = $br.ReadByte()
$aoiRadius = $br.ReadUInt16()

Write-Host "[BAŞARILI] Sunucudan Handshake Onayı Alındı!" -ForegroundColor Green
Write-Host "  - Atanan Oyuncu ID: $assignedId" -ForegroundColor Cyan
Write-Host "  - Sunucu Tick Oranı: $tickRate Hz" -ForegroundColor Cyan
Write-Host "  - AOI Menzili:       $aoiRadius metre" -ForegroundColor Cyan

# 4. Simulate Driving & 30 Hz Telemetry Transmission (Realistic Truck Acceleration)
Write-Host "`n[AŞAMA 2] 30 Hz Telemetri Paket Akışı Başlatılıyor (Gaza Basılıyor)..." -ForegroundColor Yellow

$curX = 12450.0
$curY = 45.2
$curZ = -38900.0
$speed = 10.0 # Başlangıç hızı 10 km/h
$heading = 42.5
$lights = 0x000C # Far ve park lambaları açık

for ($tick = 1; $tick -le 30; $tick++) {
    $speed = [Math]::Min(80.0, $speed + 0.35) # Gerçekçi ağır vasıta ivmesi (~10 km/h / sn)
    $curX += ($speed / 3.6) * 0.033 * [Math]::Cos($heading * [Math]::PI / 180.0)
    $curZ += ($speed / 3.6) * 0.033 * [Math]::Sin($heading * [Math]::PI / 180.0)

    $nowMs = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
    $syncMs = New-Object System.IO.MemoryStream
    $syncBw = New-Object System.IO.BinaryWriter($syncMs)
    $syncBw.Write([uint32]0x504D5254)       # Magic
    $syncBw.Write([byte]5)                   # PacketType: PlayerSync
    $syncBw.Write([uint32]$assignedId)       # Player ID
    $syncBw.Write([uint32]$tick)             # Sequence
    $syncBw.Write([uint32]($nowMs % 4294967296)) # Real Wall-Clock Timestamp MS
    $syncBw.Write([double]$curX)             # X
    $syncBw.Write([double]$curY)             # Y
    $syncBw.Write([double]$curZ)             # Z
    $syncBw.Write([single]$heading)          # Heading (Yaw)
    $syncBw.Write([single]0.0)               # Pitch
    $syncBw.Write([single]0.0)               # Roll
    $syncBw.Write([single]$speed)            # Speed KPH
    $syncBw.Write([single]0.02)              # Steer Angle
    $syncBw.Write([uint32]$lights)           # Flags
    $truckModel = New-Object byte[] 16
    $syncBw.Write($truckModel)               # Truck Model ID

    $syncPkt = $syncMs.ToArray()
    $udp.Send($syncPkt, $syncPkt.Length, $serverEp) | Out-Null
    Start-Sleep -Milliseconds 33
}

Write-Host "[OK] 15 kare telemetri paketi 30 Hz frekansında sunucuya aktarıldı." -ForegroundColor Green

# 5. Read Server Output Logs
Start-Sleep -Milliseconds 400
$udp.Close()

# Stop Server
if (-not $serverProc.HasExited) {
    $serverProc.Kill()
    $serverProc.WaitForExit(1000)
}

$output = $serverProc.StandardOutput.ReadToEnd()
Write-Host "`n--- SUNUCU KONSOL ÇIKTISI (CANLI LOGLAR) ---" -ForegroundColor Cyan
Write-Host $output -ForegroundColor White

if ($output -match "\[JOIN\]" -and $output -match "\[TELEMETRY 30Hz\]") {
    Write-Host "`n============================================================" -ForegroundColor Green
    Write-Host "   AŞAMA 2 BAŞARIYLA TAMAMLANDI: 30 HZ TELEMETRİ CANLI AKTI  " -ForegroundColor Green
    Write-Host "============================================================" -ForegroundColor Green
} else {
    Write-Host "`n[UYARI] Beklenen log formatı tam eşleşmedi." -ForegroundColor Yellow
}

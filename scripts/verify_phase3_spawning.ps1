# TruckRoadMP Phase 3: Remote Vehicle Spawning (Actor Materialization Verification)
$ErrorActionPreference = "Stop"

Write-Host "============================================================" -ForegroundColor Cyan
Write-Host "   TRUCKROADMP - AŞAMA 3: ARAÇ KLONLAMA (SPAWNING) DOĞRULAMA " -ForegroundColor Cyan
Write-Host "============================================================" -ForegroundColor Cyan

$serverExe = "D:\TruckRoadMP\bin\truckroad-server.exe"

# 1. Kill any existing server process
Get-Process -Name "truckroad-server" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 300

# 2. Start server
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

$serverEp = New-Object System.Net.IPEndPoint([System.Net.IPAddress]::Parse("127.0.0.1"), 7777)

# Helper function to create Handshake packet
function Create-HandshakePacket([uint64]$steamId, [string]$name) {
    $ms = New-Object System.IO.MemoryStream
    $bw = New-Object System.IO.BinaryWriter($ms)
    $bw.Write([uint32]0x504D5254)       # Magic
    $bw.Write([byte]1)                   # HandshakeRequest
    $bw.Write([uint16]1)                 # Protocol Version 1
    $bw.Write([uint64]$steamId)          # SteamID64
    $nameBytes = [System.Text.Encoding]::UTF8.GetBytes($name)
    $namePadded = New-Object byte[] 32
    [Array]::Copy($nameBytes, $namePadded, [Math]::Min($nameBytes.Length, 32))
    $bw.Write($namePadded)
    return $ms.ToArray()
}

# 3. Client 1 (YAGOME) Connects
$c1 = New-Object System.Net.Sockets.UdpClient
$c1.Client.ReceiveTimeout = 2000
$c1Handshake = Create-HandshakePacket 76561198888313060 "YAGOME"
$c1.Send($c1Handshake, $c1Handshake.Length, $serverEp) | Out-Null

$recvEp1 = New-Object System.Net.IPEndPoint([System.Net.IPAddress]::Any, 0)
$c1RespBytes = $c1.Receive([ref]$recvEp1)
$c1Reader = New-Object System.IO.BinaryReader((New-Object System.IO.MemoryStream(,$c1RespBytes)))
$c1Reader.ReadUInt32() | Out-Null
$c1Reader.ReadByte() | Out-Null
$c1Reader.ReadByte() | Out-Null
$c1Id = $c1Reader.ReadUInt32()
Write-Host "[OK] 1. Oyuncu Bağlandı: 'YAGOME' (Atanan ID: #$c1Id)" -ForegroundColor Green

# 4. Client 2 (ConvoyBuddy_02) Connects (The 2nd Truck)
$c2 = New-Object System.Net.Sockets.UdpClient
$c2.Client.ReceiveTimeout = 2000
$c2Handshake = Create-HandshakePacket 76561198123456789 "ConvoyBuddy_02"
$c2.Send($c2Handshake, $c2Handshake.Length, $serverEp) | Out-Null

$recvEp2 = New-Object System.Net.IPEndPoint([System.Net.IPAddress]::Any, 0)
$c2RespBytes = $c2.Receive([ref]$recvEp2)
$c2Reader = New-Object System.IO.BinaryReader((New-Object System.IO.MemoryStream(,$c2RespBytes)))
$c2Reader.ReadUInt32() | Out-Null
$c2Reader.ReadByte() | Out-Null
$c2Reader.ReadByte() | Out-Null
$c2Id = $c2Reader.ReadUInt32()
Write-Host "[OK] 2. Oyuncu Bağlandı (Klonlanacak Araç): 'ConvoyBuddy_02' (Atanan ID: #$c2Id)" -ForegroundColor Green

# 5. Client 1 sends standing position (X: 12450.0, Y: 45.0, Z: -38900.0)
function Send-Sync([System.Net.Sockets.UdpClient]$client, [uint32]$playerId, [uint32]$seq, [double]$x, [double]$y, [double]$z, [single]$speed, [string]$model) {
    $ms = New-Object System.IO.MemoryStream
    $bw = New-Object System.IO.BinaryWriter($ms)
    $nowMs = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
    $bw.Write([uint32]0x504D5254)
    $bw.Write([byte]5)
    $bw.Write([uint32]$playerId)
    $bw.Write([uint32]$seq)
    $bw.Write([uint32]($nowMs % 4294967296))
    $bw.Write([double]$x)
    $bw.Write([double]$y)
    $bw.Write([double]$z)
    $bw.Write([single]45.0) # Heading
    $bw.Write([single]0.0)  # Pitch
    $bw.Write([single]0.0)  # Roll
    $bw.Write([single]$speed)
    $bw.Write([single]0.0)  # Steer
    $bw.Write([uint32]0x0C) # Lights
    $modelBytes = [System.Text.Encoding]::UTF8.GetBytes($model)
    $modelPadded = New-Object byte[] 16
    [Array]::Copy($modelBytes, $modelPadded, [Math]::Min($modelBytes.Length, 16))
    $bw.Write($modelPadded)
    $bytes = $ms.ToArray()
    $client.Send($bytes, $bytes.Length, $serverEp) | Out-Null
}

Send-Sync $c1 $c1Id 1 12450.0 45.0 -38900.0 0.0 "scania.s_2016"
Start-Sleep -Milliseconds 50

# 6. Client 2 drives past Client 1 (30 meters away: X: 12475.0, Z: -38895.0)
Write-Host "`n[AŞAMA 3] 2. Tır Haritada Klonlanıyor (3D Model Replikasyonu)..." -ForegroundColor Yellow
Send-Sync $c2 $c2Id 1 12475.0 45.0 -38895.0 25.0 "volvo.fh16_2012"
Start-Sleep -Milliseconds 50

# 7. Verify Client 1 receives Client 2's replicated vehicle packet from the server!
$receivedRemoteTruck = $false
try {
    $remotePktBytes = $c1.Receive([ref]$recvEp1)
    if ($remotePktBytes.Length -ge 68) {
        $br = New-Object System.IO.BinaryReader((New-Object System.IO.MemoryStream(,$remotePktBytes)))
        $magic = $br.ReadUInt32()
        $pktType = $br.ReadByte()
        $remotePid = $br.ReadUInt32()
        $seq = $br.ReadUInt32()
        $timeMs = $br.ReadUInt32()
        $rx = $br.ReadDouble()
        $ry = $br.ReadDouble()
        $rz = $br.ReadDouble()
        $yaw = $br.ReadSingle()
        $pitch = $br.ReadSingle()
        $roll = $br.ReadSingle()
        $speed = $br.ReadSingle()
        $steer = $br.ReadSingle()
        $flags = $br.ReadUInt32()
        $modelRaw = $br.ReadBytes(16)
        $nullIdx = [Array]::IndexOf($modelRaw, [byte]0)
        if ($nullIdx -lt 0) { $nullIdx = 16 }
        $modelStr = [System.Text.Encoding]::UTF8.GetString($modelRaw, 0, $nullIdx)

        if ($remotePid -eq $c2Id) {
            $receivedRemoteTruck = $true
            Write-Host "[BAŞARILI] 1. Oyuncunun Dünyasında 2. Tır Nesnesi Doğrulandı!" -ForegroundColor Green
            Write-Host "  - Doğrulanan Araç Sahibi:  Oyuncu #$remotePid (ConvoyBuddy_02)" -ForegroundColor Cyan
            Write-Host "  - 3D Model Kimliği:        $modelStr" -ForegroundColor Cyan
            Write-Host "  - Konum (Dünya Koordinat): X: $rx, Y: $ry, Z: $rz" -ForegroundColor Cyan
            Write-Host "  - Hız:                     $speed km/h" -ForegroundColor Cyan
            Write-Host "  - Mesafe (1. Tıra Göre):   $([Math]::Round([Math]::Sqrt([Math]::Pow($rx - 12450.0, 2) + [Math]::Pow($rz - (-38900.0), 2)), 1)) metre" -ForegroundColor Cyan
        }
    }
} catch {
    Write-Host "[HATA] Paket alınamadı: $_" -ForegroundColor Red
}

$c1.Close()
$c2.Close()

# Stop Server
if (-not $serverProc.HasExited) {
    $serverProc.Kill()
    $serverProc.WaitForExit(1000)
}

$output = $serverProc.StandardOutput.ReadToEnd()
Write-Host "`n--- SUNUCU LOGLARI ---" -ForegroundColor Cyan
Write-Host $output -ForegroundColor White

if ($receivedRemoteTruck) {
    Write-Host "`n============================================================" -ForegroundColor Green
    Write-Host "   AŞAMA 3 BAŞARIYLA TAMAMLANDI: 2. TIR HARİTADA OLUŞTURULDU  " -ForegroundColor Green
    Write-Host "============================================================" -ForegroundColor Green
} else {
    Write-Host "`n[HATA] 2. tır paket dağıtımı başarısız oldu." -ForegroundColor Red
    exit 1
}

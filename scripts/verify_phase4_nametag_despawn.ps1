# TruckRoadMP Phase 4: Name Replication & Despawn Verification
$ErrorActionPreference = "Stop"

Write-Host "============================================================" -ForegroundColor Cyan
Write-Host "   TRUCKROADMP - AŞAMA 4: İSİM REPLİKASYONU & DESPAWN TESTİ " -ForegroundColor Cyan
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

# 3. Client 1 (Demir / YAGOME) Connects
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
Write-Host "[OK] 1. Oyuncu Bağlandı: 'YAGOME' (ID: #$c1Id)" -ForegroundColor Green

# 4. Client 2 (Friend / BABAAHMUS) Connects with UNIQUE SteamID
$c2 = New-Object System.Net.Sockets.UdpClient
$c2.Client.ReceiveTimeout = 2000
$c2Handshake = Create-HandshakePacket 76561198999888777 "BABAAHMUS"
$c2.Send($c2Handshake, $c2Handshake.Length, $serverEp) | Out-Null

$recvEp2 = New-Object System.Net.IPEndPoint([System.Net.IPAddress]::Any, 0)
$c2RespBytes = $c2.Receive([ref]$recvEp2)
$c2Reader = New-Object System.IO.BinaryReader((New-Object System.IO.MemoryStream(,$c2RespBytes)))
$c2Reader.ReadUInt32() | Out-Null
$c2Reader.ReadByte() | Out-Null
$c2Reader.ReadByte() | Out-Null
$c2Id = $c2Reader.ReadUInt32()
Write-Host "[OK] 2. Oyuncu Bağlandı: 'BABAAHMUS' (ID: #$c2Id)" -ForegroundColor Green

function Send-Sync([System.Net.Sockets.UdpClient]$client, [uint32]$playerId, [uint32]$seq, [double]$x, [double]$y, [double]$z, [single]$speed, [string]$model, [uint32]$flags = 0x0C) {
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
    $bw.Write([uint32]$flags) # Flags
    $modelBytes = [System.Text.Encoding]::UTF8.GetBytes($model)
    $modelPadded = New-Object byte[] 16
    [Array]::Copy($modelBytes, $modelPadded, [Math]::Min($modelBytes.Length, 16))
    $bw.Write($modelPadded)
    $bytes = $ms.ToArray()
    $client.Send($bytes, $bytes.Length, $serverEp) | Out-Null
}

# 5. Client 1 sends initial position
Send-Sync $c1 $c1Id 1 12450.0 45.0 -38900.0 0.0 "scania.s_2016"
Start-Sleep -Milliseconds 40

# 6. Client 2 sends position near Client 1
Send-Sync $c2 $c2Id 1 12460.0 45.0 -38900.0 15.0 "mercedes.actros"
Start-Sleep -Milliseconds 40

# 7. Verify Client 1 receives PlayerSync AND PlayerSpawn with real name 'BABAAHMUS'
$receivedSpawn = $false
$spawnPlayerName = ""

for ($attempt = 1; $attempt -le 5; $attempt++) {
    try {
        $pkt = $c1.Receive([ref]$recvEp1)
        if ($pkt.Length -ge 5) {
            $type = $pkt[4]
            if ($type -eq 6) { # PlayerSpawn
                $br = New-Object System.IO.BinaryReader((New-Object System.IO.MemoryStream(,$pkt)))
                $br.ReadUInt32() | Out-Null # Magic
                $br.ReadByte() | Out-Null   # Type
                $spawnPlayerId = $br.ReadUInt32()
                $sid = $br.ReadUInt64()
                $nameRaw = $br.ReadBytes(32)
                $nullIdx = [Array]::IndexOf($nameRaw, [byte]0)
                if ($nullIdx -lt 0) { $nullIdx = 32 }
                $spawnPlayerName = [System.Text.Encoding]::UTF8.GetString($nameRaw, 0, $nullIdx)
                if ($spawnPlayerId -eq $c2Id -and $spawnPlayerName -eq "BABAAHMUS") {
                    $receivedSpawn = $true
                    Write-Host "[BAŞARILI] PlayerSpawn alındı! Gerçek İsim: '$spawnPlayerName' (SteamID: $sid, ID: #$spawnPlayerId)" -ForegroundColor Green
                    break
                }
            }
        }
    } catch {}
}

# 8. Test Client 2 Disconnecting -> Client 1 receives PlayerDespawnPacket
$msDc = New-Object System.IO.MemoryStream
$bwDc = New-Object System.IO.BinaryWriter($msDc)
$bwDc.Write([uint32]0x504D5254)
$bwDc.Write([byte]9) # PacketType::Disconnect
$dcPkt = $msDc.ToArray()
$c2.Send($dcPkt, $dcPkt.Length, $serverEp) | Out-Null
Start-Sleep -Milliseconds 60

$receivedDespawn = $false
for ($attempt = 1; $attempt -le 10; $attempt++) {
    try {
        $pkt = $c1.Receive([ref]$recvEp1)
        if ($pkt.Length -ge 9) {
            $type = $pkt[4]
            if ($type -eq 7) { # PlayerDespawn
                $br = New-Object System.IO.BinaryReader((New-Object System.IO.MemoryStream(,$pkt)))
                $br.ReadUInt32() | Out-Null
                $br.ReadByte() | Out-Null
                $despawnId = $br.ReadUInt32()
                if ($despawnId -eq $c2Id) {
                    $receivedDespawn = $true
                    Write-Host "[BAŞARILI] PlayerDespawn alındı! Oyuncu #$despawnId ayrıldı ve haritadan silindi." -ForegroundColor Green
                    break
                }
            }
        }
    } catch {}
}

$c1.Close()
$c2.Close()

if (-not $serverProc.HasExited) {
    $serverProc.Kill()
    $serverProc.WaitForExit(1000)
}

if ($receivedSpawn -and $receivedDespawn) {
    Write-Host "`n============================================================" -ForegroundColor Green
    Write-Host "   AŞAMA 4 BAŞARIYLA TAMAMLANDI: İSİM VE DESPAWN DOĞRULANDI " -ForegroundColor Green
    Write-Host "============================================================" -ForegroundColor Green
} else {
    Write-Host "`n[HATA] Doğrulama eksik: Spawn=$receivedSpawn, Despawn=$receivedDespawn" -ForegroundColor Red
    exit 1
}

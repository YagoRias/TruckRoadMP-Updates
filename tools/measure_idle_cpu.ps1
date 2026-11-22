param(
    [string]$ExePath = "D:\TruckRoadMP\TruckRoadLauncher.exe",
    [int]$WarmupSeconds = 25,
    [int]$SampleSeconds = 30
)

$ErrorActionPreference = "Stop"

function Get-CpuSnapshot {
    param([int]$ProcId)
    $p = Get-Process -Id $ProcId -ErrorAction Stop
    [pscustomobject]@{
        Cpu       = $p.CPU
        Threads   = $p.Threads.Count
        WorkingSetMB = [math]::Round($p.WorkingSet64 / 1MB, 2)
        PrivateMB   = [math]::Round($p.PrivateMemorySize64 / 1MB, 2)
        Id        = $p.Id
    }
}

if (-not (Test-Path $ExePath)) { throw "Launcher not found: $ExePath" }

Write-Host "=== TruckRoadMP Idle CPU Smoke Test ===" -ForegroundColor Cyan
Write-Host "Exe: $ExePath"

$proc = Start-Process -FilePath $ExePath -WorkingDirectory (Split-Path $ExePath) -PassThru
Write-Host "Started PID $($proc.Id). Warming up ${WarmupSeconds}s..." -ForegroundColor Yellow
Start-Sleep -Seconds $WarmupSeconds

# WebView2 child processes belong to the launcher too - measure them as well.
$children = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($proc.Id)" -ErrorAction SilentlyContinue)
Write-Host "WebView2 child processes: $($children.Count)"

$allIds = @($proc.Id) + @($children | ForEach-Object { $_.ProcessId })

$before = @{}
foreach ($id in $allIds) {
    try { $before[$id] = Get-CpuSnapshot -ProcId $id } catch { }
}

$logicalCores = (Get-CimInstance Win32_ComputerSystem).NumberOfLogicalProcessors
Write-Host "Sampling ${SampleSeconds}s across $logicalCores logical cores..." -ForegroundColor Yellow
$sw = [System.Diagnostics.Stopwatch]::StartNew()
Start-Sleep -Seconds $SampleSeconds
$sw.Stop()
$elapsed = $sw.Elapsed.TotalSeconds

$totalCpuDelta = 0.0
foreach ($id in $allIds) {
    try {
        $after = Get-CpuSnapshot -ProcId $id
        if ($before.ContainsKey($id)) {
            $delta = $after.Cpu - $before[$id].Cpu
            if ($delta -gt 0) {
                $totalCpuDelta += $delta
                Write-Host ("  PID {0}: cpu_delta={1:N3}s threads={2} ws={3}MB" -f $id, $delta, $after.Threads, $after.WorkingSetMB)
            }
        }
    } catch { }
}

$proc.Refresh()
$totalWsMB = [math]::Round($proc.WorkingSet64 / 1MB, 2)
$totalPrivMB = [math]::Round($proc.PrivateMemorySize64 / 1MB, 2)

$oneCorePct = [math]::Round(($totalCpuDelta / $elapsed) * 100, 3)
$systemPct = [math]::Round(($totalCpuDelta / $elapsed) * 100 / $logicalCores, 3)

Write-Host ""
Write-Host "--- RESULT ---" -ForegroundColor Cyan
Write-Host ("Measured window : {0:N1}s" -f $elapsed)
Write-Host ("Total CPU delta : {0:N3}s" -f $totalCpuDelta)
Write-Host ("Idle CPU (1 core): {0:N3} %" -f $oneCorePct)
Write-Host ("Idle CPU (system, $logicalCores cores): {0:N3} %" -f $systemPct)
Write-Host ("Launcher RAM     : {0} MB working set / {1} MB private" -f $totalWsMB, $totalPrivMB)

try { Stop-Process -Id $proc.Id -Force -ErrorAction Stop } catch { }

if ($systemPct -lt 1.0) {
    Write-Host "RESULT: PASS - idle system CPU ${systemPct}% < 1%" -ForegroundColor Green
    exit 0
} else {
    Write-Host "RESULT: FAIL - idle system CPU ${systemPct}% >= 1%" -ForegroundColor Red
    exit 1
}

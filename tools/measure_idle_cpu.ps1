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

# ── WebView2 tree RAM ────────────────────────────────────────────────────────
# WebView2 spawns a browser process, a GPU process, a renderer per webview and
# several utility processes. They are SIBLINGS of the launcher (children of the
# webview host), not children of the launcher process itself, so they have to
# be resolved through the whole process tree instead of ParentProcessId.
function Get-WebView2Tree {
    param([int]$RootPid)
    $all = @(Get-CimInstance Win32_Process)
    $ids = New-Object System.Collections.Generic.HashSet[int]
    [void]$ids.Add($RootPid)
    $changed = $true
    while ($changed) {
        $changed = $false
        foreach ($p in $all) {
            if ($ids.Contains([int]$p.ParentProcessId) -and -not $ids.Contains([int]$p.ProcessId)) {
                [void]$ids.Add([int]$p.ProcessId); $changed = $true
            }
        }
    }
    $rows = @()
    foreach ($id in $ids) {
        $gp = Get-Process -Id $id -ErrorAction SilentlyContinue
        if (-not $gp) { continue }
        $rows += [pscustomobject]@{
            Id = $id; Name = $gp.ProcessName
            WS = [math]::Round($gp.WorkingSet64 / 1MB, 2)
            Priv = [math]::Round($gp.PrivateMemorySize64 / 1MB, 2)
            Threads = $gp.Threads.Count
        }
    }
    return $rows
}

$tree = Get-WebView2Tree -RootPid $proc.Id
$wvRows = @($tree | Where-Object { $_.Name -like '*WebView2*' -or $_.Name -like 'msedge*' })
$wvWsMB = [math]::Round((($wvRows | Measure-Object -Property WS -Sum).Sum), 2)
$wvPrivMB = [math]::Round((($wvRows | Measure-Object -Property Priv -Sum).Sum), 2)

Write-Host ""
Write-Host "--- WEBVIEW2 PROCESS TREE ---" -ForegroundColor Cyan
foreach ($r in ($tree | Sort-Object -Property WS -Descending)) {
    Write-Host ("  {0,-26} ws={1,8} MB  priv={2,8} MB  threads={3}" -f $r.Name, $r.WS, $r.Priv, $r.Threads)
}
Write-Host ("  WebView2 TOTAL working set : {0} MB   private: {1} MB" -f $wvWsMB, $wvPrivMB)

$oneCorePct = [math]::Round(($totalCpuDelta / $elapsed) * 100, 3)
$systemPct = [math]::Round(($totalCpuDelta / $elapsed) * 100 / $logicalCores, 3)

Write-Host ""
Write-Host "--- RESULT ---" -ForegroundColor Cyan
Write-Host ("Measured window : {0:N1}s" -f $elapsed)
Write-Host ("Total CPU delta : {0:N3}s" -f $totalCpuDelta)
Write-Host ("Idle CPU (1 core): {0:N3} %" -f $oneCorePct)
Write-Host ("Idle CPU (system, $logicalCores cores): {0:N3} %" -f $systemPct)
Write-Host ("Launcher RAM     : {0} MB working set / {1} MB private" -f $totalWsMB, $totalPrivMB)
Write-Host ("TOTAL RAM (launcher + WebView2 tree): {0} MB working set / {1} MB private" -f ([math]::Round($totalWsMB + $wvWsMB, 2)), ([math]::Round($totalPrivMB + $wvPrivMB, 2)))

try { Stop-Process -Id $proc.Id -Force -ErrorAction Stop } catch { }

if ($systemPct -lt 1.0) {
    Write-Host "RESULT: PASS - idle system CPU ${systemPct}% < 1%" -ForegroundColor Green
    exit 0
} else {
    Write-Host "RESULT: FAIL - idle system CPU ${systemPct}% >= 1%" -ForegroundColor Red
    exit 1
}

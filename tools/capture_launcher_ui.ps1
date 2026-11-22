param(
    [string]$ExePath = "D:\TruckRoadMP\TruckRoadLauncher.exe",
    [string]$OutPath = "D:\TruckRoadMP\target\launcher_ui.png",
    [int]$WaitSeconds = 22,
    [string]$ClickTab = ""      # e.g. "games" - clicks a nav item by data-tab
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms

Add-Type @"
using System;
using System.Runtime.InteropServices;
public class Win32 {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
    [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr hWnd, int x, int y, int w, int h, bool repaint);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hWnd, IntPtr hdcBlt, uint nFlags);
}
"@

$proc = Start-Process -FilePath $ExePath -WorkingDirectory (Split-Path $ExePath) -PassThru
Write-Host "Started PID $($proc.Id); waiting ${WaitSeconds}s for the UI..."
Start-Sleep -Seconds $WaitSeconds

$proc.Refresh()
$hwnd = $proc.MainWindowHandle
if ($hwnd -eq [IntPtr]::Zero) {
    Write-Host "No main window handle yet - retrying..."
    Start-Sleep -Seconds 6
    $proc.Refresh()
    $hwnd = $proc.MainWindowHandle
}
if ($hwnd -eq [IntPtr]::Zero) {
    Write-Host "FAIL: launcher window not found"
    try { Stop-Process -Id $proc.Id -Force } catch { }
    exit 1
}

[void][Win32]::ShowWindow($hwnd, 5)
[void][Win32]::SetForegroundWindow($hwnd)
Start-Sleep -Milliseconds 1200

if ($ClickTab -ne "") {
    Add-Type @"
using System;
using System.Runtime.InteropServices;
public class Clicker {
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, IntPtr e);
}
"@ -ErrorAction SilentlyContinue
}

$r = New-Object Win32+RECT
[void][Win32]::GetWindowRect($hwnd, [ref]$r)
$w = $r.Right - $r.Left
$h = $r.Bottom - $r.Top
Write-Host "Window rect: $($r.Left),$($r.Top) ${w}x${h}"

$bmp = New-Object System.Drawing.Bitmap $w, $h
$g = [System.Drawing.Graphics]::FromImage($bmp)
# PrintWindow renders the window itself, so the capture is correct even when
# another window is in front of it (CopyFromScreen would grab the desktop).
$hdc = $g.GetHdc()
$ok = [Win32]::PrintWindow($hwnd, $hdc, 2)
$g.ReleaseHdc($hdc)
$g.Dispose()
if (-not $ok) {
    Write-Host "PrintWindow failed - falling back to screen capture"
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.Left, $r.Top, 0, 0, (New-Object System.Drawing.Size $w, $h))
    $g.Dispose()
}
New-Item -ItemType Directory -Path (Split-Path $OutPath) -Force | Out-Null
$bmp.Save($OutPath, [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()
Write-Host "Saved $OutPath"

try { Stop-Process -Id $proc.Id -Force } catch { }
exit 0

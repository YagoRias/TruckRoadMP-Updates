param(
    [string]$ExePath = "D:\TruckRoadMP\TruckRoadLauncher.exe",
    [string]$OutPath = "D:\TruckRoadMP\target\launcher_map.png",
    [int]$WaitSeconds = 20
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

Add-Type @"
using System;
using System.Runtime.InteropServices;
public class Win32 {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hWnd, IntPtr hdcBlt, uint nFlags);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, IntPtr e);
}
"@

$proc = Start-Process -FilePath $ExePath -WorkingDirectory (Split-Path $ExePath) -PassThru
Write-Host "Started PID $($proc.Id); waiting ${WaitSeconds}s..."
Start-Sleep -Seconds $WaitSeconds
$proc.Refresh()
$hwnd = $proc.MainWindowHandle
if ($hwnd -eq [IntPtr]::Zero) { Start-Sleep -Seconds 6; $proc.Refresh(); $hwnd = $proc.MainWindowHandle }
if ($hwnd -eq [IntPtr]::Zero) { Write-Host "FAIL: no window"; Stop-Process -Id $proc.Id -Force; exit 1 }

[void][Win32]::ShowWindow($hwnd, 5)
[void][Win32]::SetForegroundWindow($hwnd)
Start-Sleep -Milliseconds 900

$r = New-Object Win32+RECT
[void][Win32]::GetWindowRect($hwnd, [ref]$r)
$w = $r.Right - $r.Left
$h = $r.Bottom - $r.Top

# Click the "Harita" item in the left icon rail (fixed offset from the window
# origin) so the map tab opens. Click twice: the first click can be consumed
# by the window manager to give it focus.
$px = $r.Left + 40
$py = $r.Top + 222
[void][Win32]::SetCursorPos($px, $py)
Start-Sleep -Milliseconds 300
for ($i = 0; $i -lt 2; $i++) {
    [Win32]::mouse_event(0x0002, 0, 0, 0, [IntPtr]::Zero)
    [Win32]::mouse_event(0x0004, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 400
}
Write-Host "Clicked the Harita nav item at $px,$py - waiting for the canvas..."
Start-Sleep -Seconds 8

$bmp = New-Object System.Drawing.Bitmap $w, $h
$g = [System.Drawing.Graphics]::FromImage($bmp)
$hdc = $g.GetHdc()
$ok = [Win32]::PrintWindow($hwnd, $hdc, 2)
$g.ReleaseHdc($hdc)
$g.Dispose()
if (-not $ok) {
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

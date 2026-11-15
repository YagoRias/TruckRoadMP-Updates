# Injecter a DLL into a running 64 bit process (the live test of the client).
#
#   powershell -ExecutionPolicy Bypass -File tools/inject_dll.ps1 -ProcessId 5596 -Dll "D:\TruckRoadMP\bin\dinput8.dll"
param(
    [Parameter(Mandatory = $true)][int]$ProcessId,
    [Parameter(Mandatory = $true)][string]$Dll
)

$ErrorActionPreference = "Stop"

if (!(Test-Path $Dll)) { throw "DLL yok: $Dll" }
$Dll = (Resolve-Path $Dll).Path
if ([IntPtr]::Size -ne 8) { throw "64 bit PowerShell gerekli" }

$code = @"
using System;
using System.Runtime.InteropServices;
public static class Injector {
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern IntPtr GetModuleHandleA(string name);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern IntPtr GetProcAddress(IntPtr module, string name);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern IntPtr VirtualAllocEx(IntPtr proc, IntPtr addr, UIntPtr size, uint type, uint protect);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool WriteProcessMemory(IntPtr proc, IntPtr addr, byte[] data, UIntPtr size, out UIntPtr written);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern IntPtr CreateRemoteThread(IntPtr proc, IntPtr attr, UIntPtr stack, IntPtr start, IntPtr param, uint flags, IntPtr tid);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern uint WaitForSingleObject(IntPtr handle, uint ms);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool CloseHandle(IntPtr handle);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool GetExitCodeThread(IntPtr thread, out uint code);
}
"@

Add-Type -TypeDefinition $code -Language CSharp

$PROCESS_ALL = 0x1F0FFF
$MEM_COMMIT = 0x1000
$MEM_RESERVE = 0x2000
$PAGE_RW = 0x04

$proc = [Injector]::OpenProcess($PROCESS_ALL, $false, $ProcessId)
if ($proc -eq [IntPtr]::Zero) { throw "Sürece acilamadi (hata $([Runtime.InteropServices.Marshal]::GetLastWin32Error()))" }

$kernel = [Injector]::GetModuleHandleA("kernel32.dll")
$loadLibrary = [Injector]::GetProcAddress($kernel, "LoadLibraryA")
if ($loadLibrary -eq [IntPtr]::Zero) { throw "LoadLibraryA bulunamadi" }

$bytes = [Text.Encoding]::ASCII.GetBytes($Dll + [char]0)
$size = [UIntPtr]::new([uint64]$bytes.Length)
$remote = [Injector]::VirtualAllocEx($proc, [IntPtr]::Zero, $size, ($MEM_COMMIT -bor $MEM_RESERVE), $PAGE_RW)
if ($remote -eq [IntPtr]::Zero) { throw "Hafiza ayrilamadi (hata $([Runtime.InteropServices.Marshal]::GetLastWin32Error()))" }

$written = [UIntPtr]::Zero
if (![Injector]::WriteProcessMemory($proc, $remote, $bytes, $size, [ref]$written)) {
    throw "Yazilamadi (hata $([Runtime.InteropServices.Marshal]::GetLastWin32Error()))"
}

$thread = [Injector]::CreateRemoteThread($proc, [IntPtr]::Zero, [UIntPtr]::new(0), $loadLibrary, $remote, 0, [IntPtr]::Zero)
if ($thread -eq [IntPtr]::Zero) { throw "Uzak is parcacigi olusturulamadi (hata $([Runtime.InteropServices.Marshal]::GetLastWin32Error()))" }

[void][Injector]::WaitForSingleObject($thread, 15000)
$exit = 0
[void][Injector]::GetExitCodeThread($thread, [ref]$exit)
[void][Injector]::CloseHandle($thread)
[void][Injector]::CloseHandle($proc)

Write-Host ("Enjekte edildi: {0}  ->  PID {1}  (LoadLibrary sonucu 0x{2:X})" -f $Dll, $ProcessId, $exit)

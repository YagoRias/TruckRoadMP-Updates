Add-Type -AssemblyName System.IO.Compression.FileSystem

Write-Host "=== VERIFYING TruckRoadMP-Client-v0.1.0-Alpha.zip (Key binaries) ===" -ForegroundColor Cyan
$full = [System.IO.Compression.ZipFile]::OpenRead("D:\TruckRoadMP\TruckRoadMP-Client-v0.1.0-Alpha.zip")
foreach ($entry in $full.Entries) {
    if ($entry.FullName -like "*bin*" -or $entry.FullName -like "*.exe" -or $entry.FullName -like "*.dll" -or $entry.FullName -like "*.txt") {
        Write-Host ("  {0,-45} : {1} bytes" -f $entry.FullName, $entry.Length)
    }
}
$full.Dispose()

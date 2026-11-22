param(
    [string[]]$Only = @(),
    [string]$GameExe = ""
)

$ErrorActionPreference = "Continue"

# Native compilers write progress to stderr; with $ErrorActionPreference="Stop" that
# would abort the run. Keep it relaxed and judge success by $LASTEXITCODE.
function Invoke-Native {
    param([string]$FilePath, [string[]]$Arguments = @())
    $prev = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        & $FilePath @Arguments 2>&1 | Out-Host
        return $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $prev
    }
}

$root = "D:\TruckRoadMP"
Set-Location $root

# ── Project compile convention ──────────────────────────────────────────────
# docs\DEV handover.md documents the canonical command as:
#     g++ -std=c++17 -I client/include -o tools\X.exe tools\X.cpp
# WITHOUT an -O flag. That matters: test_vehicle_render_math asserts sub-0.5 mm
# camera-space accuracy at +-150 km, and -O2/-O3 float contraction breaks it
# (7 false failures). Never add -O2 here.
$INC = @("-I", "client\include")
$LIBS = @("-lws2_32", "-luser32", "-lgdi32", "-ladvapi32", "-liphlpapi")

# ── Packages that exercise real client code need the client translation units ─
$HEAVY_INC = @("-I", "client\include", "-I", "client\deps\imgui", "-I", "client\deps\imgui\backends",
                "-I", "client\deps\minhook\include", "-I", "client\third_party")
$HEAVY_LIBS = @("-lws2_32", "-luser32", "-lgdi32", "-ladvapi32", "-liphlpapi", "-lpsapi",
                 "-lwinmm", "-ldxgi", "-ld3d11", "-ld3dcompiler", "-ldwmapi", "-lole32", "-lshell32")

$CLIENT_SRC = @(Get-ChildItem client\src\*.cpp | ForEach-Object { $_.FullName })
$CLIENT_SRC += @(
    "client\deps\imgui\imgui.cpp", "client\deps\imgui\imgui_draw.cpp",
    "client\deps\imgui\imgui_tables.cpp", "client\deps\imgui\imgui_widgets.cpp",
    "client\deps\imgui\backends\imgui_impl_win32.cpp", "client\deps\imgui\backends\imgui_impl_dx11.cpp",
    "client\deps\minhook\src\buffer.c", "client\deps\minhook\src\hook.c",
    "client\deps\minhook\src\trampoline.c", "client\deps\minhook\src\hde\hde64.c"
)

# Packages that need the full client linked in.
$HEAVY = @("test_interpolation_and_guards", "test_proximity_and_fix", "test_client_hotkey_telemetry")
# Light-weight extra translation unit.
$srcMap = @{ "test_engine_patterns" = @("client\src\engine_probe.cpp") }

# ── verify_exec_pattern is an interactive tool: it needs a real game binary ──
$needsGameExe = @("verify_exec_pattern")

$tests = Get-ChildItem "tools\test_*.cpp" | ForEach-Object { $_.BaseName }
if ($Only.Count -gt 0) { $tests = $tests | Where-Object { $Only -contains $_ } }
$tests = $tests | Sort-Object -Unique

$passed = @(); $failed = @(); $skipped = @()

foreach ($t in $tests) {
    $src = "tools\$t.cpp"
    $exe = "tools\$t.exe"
    if (-not (Test-Path $src)) { $skipped += "$t (no source)"; continue }

    if ($needsGameExe -contains $t) {
        if (-not $GameExe -or -not (Test-Path $GameExe)) {
            $skipped += "$t (interactive: needs eurotrucks2.exe / amtrucks.exe)"
            continue
        }
    }

    $inc = $INC; $libs = $LIBS; $sources = @($src)
    if ($srcMap.ContainsKey($t)) { $sources += $srcMap[$t] }

    if ($HEAVY -contains $t) {
        $inc = $HEAVY_INC; $libs = $HEAVY_LIBS
        # A test that #includes a client .cpp directly - or that provides its own
        # stub for one of its symbols - must not get that translation unit linked
        # a second time, otherwise the linker reports duplicate symbols.
        $excluded = @()
        $excluded += (Select-String -Path $src -Pattern '#include\s+"(\.\./client/src/[^"]+\.cpp)"' -AllMatches |
                      ForEach-Object { $_.Matches } | ForEach-Object { $_.Groups[1].Value } |
                      ForEach-Object { ($_ -replace '^\.\./', '' -replace '/', '\') })
        $stubbed = @()
        $stubbed += (Select-String -Path $src -Pattern '^\s*(void|int|bool|float|uint32_t|uint64_t|double)\s+(\w+)::(\w+)\s*\(' |
                      ForEach-Object { $_.Matches } | ForEach-Object { $_.Groups[2].Value })
        if ($stubbed -contains "SiiInjector") { $excluded += "client\src\sii_injector.cpp" }
        $sources += @($CLIENT_SRC | Where-Object { $rel = $_.ToString(); -not ($excluded | Where-Object { $rel.EndsWith($_) }) })
    }

    Write-Host "=== BUILD $t ===" -ForegroundColor Cyan
    $args = @("-std=c++17") + $inc + $sources + @("-o", $exe) + $libs
    if ($needsGameExe -contains $t) { $args += $GameExe }
    $rc = Invoke-Native -FilePath "g++" -Arguments $args
    if ($rc -ne 0) {
        Write-Host "  [BUILD FAIL] $t (exit $rc)" -ForegroundColor Red
        $failed += "$t (build)"
        continue
    }

    Write-Host "=== RUN $t ===" -ForegroundColor Cyan
    $rc2 = Invoke-Native -FilePath ".\$exe"
    if ($rc2 -eq 0) {
        Write-Host "  [PASS] $t" -ForegroundColor Green
        $passed += $t
    } else {
        Write-Host "  [FAIL] $t (exit $rc2)" -ForegroundColor Red
        $failed += "$t (run)"
    }
}

Write-Host ""
Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host ("C++ TEST SUMMARY: {0} PASS | {1} FAIL | {2} SKIPPED" -f $passed.Count, $failed.Count, $skipped.Count) -ForegroundColor Cyan
foreach ($p in $passed) { Write-Host "  [PASS] $p" -ForegroundColor Green }
foreach ($f in $failed) { Write-Host "  [FAIL] $f" -ForegroundColor Red }
foreach ($s in $skipped) { Write-Host "  [SKIP] $s" -ForegroundColor Yellow }
Write-Host "==========================================================" -ForegroundColor Cyan

if ($failed.Count -gt 0) { exit 1 }
exit 0

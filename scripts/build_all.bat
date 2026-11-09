@echo off
title TruckRoadMP - Full Build Script
echo ============================================================
echo               BUILDING TRUCKROAD MULTIPLAYER                
echo ============================================================

echo [1/3] Building Rust Workspace (Shared, Server, Launcher)...
cd /d "%~dp0\.."
cargo build --release --workspace
if errorlevel 1 (
    echo [ERROR] Rust workspace build failed!
    pause
    exit /b 1
)

echo [2/3] Building C++ Client DLL...
cd /d "%~dp0\..\client"
cmake -B build -G "Ninja"
cmake --build build
if errorlevel 1 (
    echo [ERROR] C++ Client DLL build failed!
    pause
    exit /b 1
)

echo [3/3] Compiling Native Launchers with Embedded Brand Icons...
cd /d "%~dp0\.."
if not exist "bin" mkdir "bin"
windres -i tools/launcher_bootstrap.rc -o tools/launcher_bootstrap_res.o
windres -i gamehelper/gamehelper.rc -o gamehelper/gamehelper_res.o
gcc -O2 -municode -mwindows tools/launcher_bootstrap.c tools/launcher_bootstrap_res.o -lshlwapi -o TruckRoadLauncher.exe
g++ -O2 -municode -static-libgcc -static-libstdc++ gamehelper/main.cpp gamehelper/gamehelper_res.o -lshlwapi -lpsapi -o bin/gamehelper.exe

copy /y "target\release\truckroad-server.exe" "bin\"
copy /y "client\build\bin\TruckRoadClient.dll" "bin\"
copy /y "TruckRoadLauncher.exe" "bin\TruckRoadLauncher.exe"
copy /y "bin\gamehelper.exe" "truckroad-launcher.exe"
copy /y "bin\gamehelper.exe" "bin\truckroad-launcher.exe"

python -c "import ctypes; ctypes.windll.shell32.SHChangeNotify(0x08000000, 0, 0, 0)" 2>nul

echo ============================================================
echo   [SUCCESS] ALL TRUCKROAD ARTIFACTS BUILT SUCCESSFULLY!     
echo ============================================================
pause

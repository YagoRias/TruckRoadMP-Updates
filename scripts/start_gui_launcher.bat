@echo off
title TruckRoadMP Launcher
cd /d "%~dp0..\launcher-gui"

echo [1/2] Baslatici servisi hazirlaniyor...
start /b "" node server.js
timeout /t 1 /nobreak >nul

echo [2/2] TruckRoadMP Arayuzu aciliyor...
set "EDGE_EXE=C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"
if not exist "%EDGE_EXE%" set "EDGE_EXE=C:\Program Files\Microsoft\Edge\Application\msedge.exe"

if exist "%EDGE_EXE%" (
    start "" "%EDGE_EXE%" --user-data-dir="%~dp0.launcher_cache" --app="http://127.0.0.1:28888" --window-size=1120,700
) else (
    start http://127.0.0.1:28888
)

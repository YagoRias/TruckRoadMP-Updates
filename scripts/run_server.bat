@echo off
title TruckRoadMP Dedicated Server
cd /d "%~dp0\..\bin"
echo Starting TruckRoadMP Dedicated Server on 0.0.0.0:7777...
truckroad-server.exe
pause

@echo off
title TruckRoadMP - Canli Anti-Cheat Test Araci
cd /d "%~dp0"
cls
echo ============================================================
echo         TRUCKROAD MULTIPLAYER - CANLI SUNUCU TESTI
echo ============================================================
echo.
python tools\test_anticheat_live.py
echo.
echo Test tamamlandi. Pencereyi kapatmak icin bir tusa basin...
pause >nul

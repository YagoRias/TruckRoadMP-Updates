@echo off
title TruckRoadMP Discord Bot
chcp 65001 > nul
echo ====================================================
echo      TruckRoadMP Discord Server Builder Bot
echo ====================================================
echo.

python -m pip install -r requirements.txt
if %ERRORLEVEL% NEQ 0 (
    echo [HATA] Paketler yuklenirken sorun olustu!
    pause
    exit /b %ERRORLEVEL%
)

echo.
echo [BILGI] Bot baslatiliyor...
python bot.py
pause

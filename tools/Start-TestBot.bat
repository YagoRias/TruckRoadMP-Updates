@echo off
setlocal enabledelayedexpansion
title TruckRoadMP - Standalone 2-Player Test Bot
cls
echo ======================================================================
echo    TruckRoadMP Standalone 2-Player Test Bot (Solo Multiplayer Test)
echo ======================================================================
echo.
echo Bu arac, arkadasiniz cevrimdisiyken oyunda 2. bir gercek oyuncu gibi
echo sunucuya baglanarak konvoy, telsiz ve isimlik testleri yapmanizi saglar.
echo.
echo 1. Yerel Test Sunucusuna Baglan (127.0.0.1:7777)
echo 2. Canli HidenCloud Sunucusuna Baglan (olivia.hidencloud.com:24699)
echo 3. Ozel IP ve Port Gir
echo.
set /p choice="Seciminiz (1/2/3) [Varsayilan: 2]: "

if "%choice%"=="1" (
    python "%~dp0standalone_test_bot.py" --server 127.0.0.1 --port 7777 --mirror
) else if "%choice%"=="3" (
    set /p srv="Sunucu Adresi: "
    set /p prt="Port: "
    python "%~dp0standalone_test_bot.py" --server !srv! --port !prt! --mirror
) else (
    python "%~dp0standalone_test_bot.py" --server olivia.hidencloud.com --port 24699 --mirror
)

pause

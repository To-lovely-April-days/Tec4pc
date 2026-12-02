@echo off
rem Double-click to remove the autostart installed by install-autostart.bat.
rem This file is ASCII only on purpose: cmd reads .bat in the system code page,
rem so Chinese text here would turn into garbage. The real work (and the Chinese
rem messages) is in autostart.ps1 next to it.
setlocal
net session >nul 2>&1
if errorlevel 1 (
  echo Asking for administrator rights...
  powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0autostart.ps1" -Remove
echo.
pause

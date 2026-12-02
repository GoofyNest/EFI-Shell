@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Update-USB.ps1"
set "result=%errorlevel%"
pause
exit /b %result%

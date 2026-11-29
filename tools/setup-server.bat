@echo off
setlocal
rem Installs GrandCoopIV.Server.exe, client\GrandCoopIV.Client.dll, and GrandCoopIV.Server.ini
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup-server.ps1" %*
set "EXITCODE=%ERRORLEVEL%"
echo.
pause
exit /b %EXITCODE%

@echo off
rem Builds the LarpCity Neo RR project and installs it into ..\LarpNeo-RR\bin. Never touches ..\Larp.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0BUILD-NEO-RR.ps1"
echo.
echo Log: "%~dp0build-neo-rr.log"
pause

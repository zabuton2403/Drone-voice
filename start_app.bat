@echo off
rem Start the Drone Voice app
rem   start_app.bat                 : auto-discover ESP32
rem   start_app.bat 127.0.0.1       : connect to emulator
rem   start_app.bat 192.168.x.x     : specify ESP32 IP
chcp 65001 > nul
cd /d "%~dp0"
set PYTHONIOENCODING=utf-8
where python3.15 > nul 2>&1 && (set PY=python3.15) || (set PY=python)
if "%~1"=="" (
  %PY% pc_app\server.py
) else (
  %PY% pc_app\server.py --esp-ip %1
)
pause

@echo off
rem Start the ESP32 emulator (test without hardware)
chcp 65001 > nul
cd /d "%~dp0"
set PYTHONIOENCODING=utf-8
where python3.15 > nul 2>&1 && (set PY=python3.15) || (set PY=python)
%PY% tools\esp32_emulator.py
pause

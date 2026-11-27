@echo off
rem Start emulator + app together (test without hardware)
cd /d "%~dp0"
start "ESP32 Emulator" cmd /c start_emulator.bat
call start_app.bat 127.0.0.1

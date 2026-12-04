@echo off
if exist "%~dp0TJCap.exe" (
    start "" "%~dp0TJCap.exe"
) else if exist "%~dp0dist-win64\TJCap.exe" (
    start "" "%~dp0dist-win64\TJCap.exe"
) else (
    start "" "%~dp0ios_vcam_gui.exe"
)

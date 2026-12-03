@echo off
setlocal
if exist "%~dp0EDM Studio.exe" (
    start "" "%~dp0EDM Studio.exe"
    exit /b
)
if not exist "%~dp0edm.exe" (
    echo Build edm.exe with scripts\build-host.ps1 first.
    pause
    exit /b 1
)
where pythonw.exe >nul 2>&1
if errorlevel 1 (
    echo Install Windows Python with Tcl/Tk and add it to PATH.
    pause
    exit /b 1
)
start "" pythonw.exe "%~dp0studio.py"

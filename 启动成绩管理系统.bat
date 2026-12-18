@echo off
chcp 65001 >nul
title Student Grade System
cd /d "%~dp0"

if not exist "GradeSystem.exe" (
    echo.
    echo   [ERROR] GradeSystem.exe not found in this folder.
    echo   Please keep this .bat file together with GradeSystem.exe.
    echo.
    pause
    exit /b 1
)

GradeSystem.exe

echo.
echo   System stopped.
pause

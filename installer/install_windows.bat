@echo off
chcp 65001 >nul
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install_windows.ps1" %*
set "EXITCODE=%ERRORLEVEL%"
if "%EXITCODE%"=="0" goto :done
echo.
echo 安装程序退出，代码 %EXITCODE%。
pause
:done
endlocal & exit /b %EXITCODE%

@echo off
setlocal
rem Pure-ASCII bootstrap: keep console codepage consistent with run_client_local.cmd
if defined RUN_CLIENT_LOCAL_CP goto :main
for /f "tokens=2 delims=:" %%a in ('chcp') do set "OLD_CP=%%a"
chcp 936 >nul
set "RUN_CLIENT_LOCAL_CP=1"
cmd.exe /d /c ""%~f0" %*"
set "EXIT_CODE=%errorlevel%"
if defined OLD_CP chcp %OLD_CP% >nul 2>&1
exit /b %EXIT_CODE%

:main
rem 首帧截图模式：写出 800x600 PPM 后客户端保持运行，不自动退出。
cd /d "%~dp0"
if not exist ".rea" mkdir ".rea"
echo [模式] 首帧截图（客户端保持运行，不会自动退出）
echo [截图] %~dp0.rea\client_capture.ppm
echo [日志] %~dp0.rea\client_capture.log
call "%~dp0run_client_local.cmd" --capture "%~dp0.rea\client_capture.ppm" --log "%~dp0.rea\client_capture.log" %*
exit /b %errorlevel%

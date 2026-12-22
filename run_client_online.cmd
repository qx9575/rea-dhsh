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
rem 在线聊天模式：仅登录与双向聊天，不保存任何凭据。
cd /d "%~dp0"
if not exist ".rea" mkdir ".rea"
echo [模式] 在线聊天（仅登录与聊天，不保存凭据）
echo [日志] %~dp0.rea\client_online.log
call "%~dp0run_client_local.cmd" --online --log "%~dp0.rea\client_online.log" %*
exit /b %errorlevel%

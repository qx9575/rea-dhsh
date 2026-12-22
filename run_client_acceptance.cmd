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
rem 公告/Lua 验收模式：加载真实 bulletin2.scp，F8 隐藏/重开公告。
cd /d "%~dp0"
if not exist ".rea" mkdir ".rea"
echo [模式] 公告/Lua 验收（按 F8 隐藏或重开公告窗口）
echo [日志] %~dp0.rea\client_acceptance.log
call "%~dp0run_client_local.cmd" --acceptance --log "%~dp0.rea\client_acceptance.log" %*
exit /b %errorlevel%

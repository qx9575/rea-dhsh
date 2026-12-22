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
rem 协议回放模式：拖放 .dhr1 文件到脚本上，或将 .dhr1 作为第一个参数传入。
if "%~1"=="" goto :usage
if /i not "%~x1"==".dhr1" goto :usage
set "REPLAY_FILE=%~f1"
if not exist "%REPLAY_FILE%" goto :missing
cd /d "%~dp0"
if not exist ".rea" mkdir ".rea"
echo [模式] 协议回放：%REPLAY_FILE%
echo [日志] %~dp0.rea\client_replay.log
call "%~dp0run_client_local.cmd" --replay "%REPLAY_FILE%" --log "%~dp0.rea\client_replay.log" %2 %3 %4 %5 %6 %7 %8 %9
exit /b %errorlevel%

:usage
echo [错误] 请拖放一个 .dhr1 回放文件到本脚本上，或将 .dhr1 文件作为第一个参数传入：
echo   %~nx0 "D:\path\to\replay.dhr1"
call :pause_on_double_click
exit /b 2

:missing
echo [错误] 回放文件不存在：%REPLAY_FILE%
call :pause_on_double_click
exit /b 1

:pause_on_double_click
echo %cmdcmdline% | findstr /i /c:" /c " >nul
if errorlevel 1 exit /b 0
pause
exit /b 0

@echo off
setlocal
rem Pure-ASCII bootstrap: normalize console codepage to GBK so Chinese lines parse
rem identically whether the caller console was 936, 65001 or another codepage.
if defined RUN_CLIENT_LOCAL_CP goto :main
for /f "tokens=2 delims=:" %%a in ('chcp') do set "OLD_CP=%%a"
chcp 936 >nul
set "RUN_CLIENT_LOCAL_CP=1"
cmd.exe /d /c ""%~f0" %*"
set "EXIT_CODE=%errorlevel%"
if defined OLD_CP chcp %OLD_CP% >nul 2>&1
exit /b %EXIT_CODE%

:main
rem 一键启动本地复刻客户端（离线默认模式），支持任意当前目录运行或双击。
set "ROOT_DIR=%~dp0"
set "ROOT_DIR=%ROOT_DIR:~0,-1%"
cd /d "%ROOT_DIR%"

set "CLIENT_EXE=%ROOT_DIR%\client\build\Release\dhsh_client.exe"

rem 环境变量可覆盖；未设置时优先使用已验证的 1.50.42 资源目录。
if not defined DHSH_SHDATA if exist "F:\tools\dhsh\shdata\config.pak" set "DHSH_SHDATA=F:\tools\dhsh\shdata"
if not defined DHSH_SHDATA if exist "F:\tools\dhsh2\shdata\config.pak" set "DHSH_SHDATA=F:\tools\dhsh2\shdata"
if not defined DHSH_SHDATA set "DHSH_SHDATA=F:\tools\dhsh\shdata"
if not defined DHSH_MAP_CACHE set "DHSH_MAP_CACHE=%ROOT_DIR%\client\build\map-cache"

if not exist "%CLIENT_EXE%" goto :err_exe
if not exist "%DHSH_SHDATA%\config.pak" goto :err_shdata
if not exist "%DHSH_MAP_CACHE%\client_map_cache.json" goto :err_cache

echo [启动] %CLIENT_EXE%
echo [资源] %DHSH_SHDATA%
echo [缓存] %DHSH_MAP_CACHE%
"%CLIENT_EXE%" --shdata "%DHSH_SHDATA%" --cache "%DHSH_MAP_CACHE%" %*
set "EXIT_CODE=%errorlevel%"
if not "%EXIT_CODE%"=="0" goto :err_exit
exit /b 0

:err_exe
echo [错误] 未找到复刻客户端程序：
echo   %CLIENT_EXE%
echo 请先在仓库根目录配置并构建 Release：
echo   cmake -S client -B client/build -G "Visual Studio 18 2026" -A Win32 -DPython3_EXECUTABLE="E:/anaconda3/python.exe"
echo   cmake --build client/build --config Release --parallel 4
call :pause_on_double_click
exit /b 1

:err_shdata
echo [错误] 未找到游戏只读资源目录或 config.pak：
echo   %DHSH_SHDATA%
echo 请确认资源目录，或通过环境变量覆盖后重试：
echo   set DHSH_SHDATA=F:\tools\dhsh\shdata
call :pause_on_double_click
exit /b 1

:err_cache
echo [错误] 未找到应天府地图缓存：
echo   %DHSH_MAP_CACHE%
echo 请先生成地图缓存（或设置 DHSH_MAP_CACHE 指向已有缓存）：
echo   python tools/client_map_cache.py --shdata "%DHSH_SHDATA%" --map YingTianFu --cache "%DHSH_MAP_CACHE%"
call :pause_on_double_click
exit /b 1

:err_exit
echo [错误] 客户端异常退出，退出码：%EXIT_CODE%
call :pause_on_double_click
exit /b %EXIT_CODE%

:pause_on_double_click
rem 双击或 cmd /c 启动时暂停以便查看错误；被其他脚本 call 时不阻塞。
echo %cmdcmdline% | findstr /i /c:" /c " >nul
if errorlevel 1 exit /b 0
pause
exit /b 0

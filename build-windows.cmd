@echo off
setlocal
cd /d "%~dp0" || exit /b 1
if /i "%~d0"=="C:" (
    echo DailyCard requires a workspace outside C:.
    exit /b 1
)

set "TEMP=%CD%\build\tmp"
set "TMP=%TEMP%"
set "npm_config_cache=%CD%\build\npm-cache"
set "npm_config_update_notifier=false"
set "VSCMD_SKIP_SENDTELEMETRY=1"
set "DOTNET_CLI_HOME=%CD%\build\dotnet"
if not exist "%TEMP%" mkdir "%TEMP%" || exit /b 1

rem CMake and Ninja must parse the same localized MSVC /showIncludes prefix.
for /f "tokens=2 delims=:" %%p in ('chcp') do set "oldCP=%%p"
chcp 65001 >nul
call :build
set "result=%errorlevel%"
chcp %oldCP% >nul
exit /b %result%

:build
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" goto :missing_msvc
for /f "usebackq tokens=*" %%i in (`"%vswhere%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vshome=%%i"
if not defined vshome goto :missing_msvc
call "%vshome%\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1

call npm.cmd --prefix web-ui ci --no-audit --no-fund || exit /b 1
call npm.cmd --prefix web-ui run build || exit /b 1
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo || exit /b 1
cmake --build build --parallel 8 || exit /b 1
ctest --test-dir build --output-on-failure || exit /b 1
echo Ready: "%CD%\build\src\app\DailyCard.exe"
exit /b 0

:missing_msvc
echo Visual Studio with x64 C++ tools and Windows SDK is required.
exit /b 1

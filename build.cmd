@echo off
rem ============================================================
rem  MacDock Lite 一键编译（需要 Visual Studio 2022 Build Tools）
rem  用法：双击本文件，或在命令行执行 build.cmd
rem  产物：dist\MacDockLite.exe（单文件，静态 CRT，零依赖）
rem ============================================================
setlocal

set ROOT=%~dp0
set BUILD=%ROOT%build
set DIST=%ROOT%dist

where cmake >nul 2>nul
if errorlevel 1 (
    echo [错误] 未找到 cmake，请先安装 CMake 3.25+ 并加入 PATH。
    exit /b 1
)

if not exist "%BUILD%" mkdir "%BUILD%"

rem 优先使用 "Visual Studio 17 2022" 生成器（会自动定位 MSVC 与 Windows SDK）
cmake -S "%ROOT%." -B "%BUILD%" -G "Visual Studio 17 2022" -A x64
if errorlevel 1 exit /b 1

cmake --build "%BUILD%" --config Release --parallel
if errorlevel 1 exit /b 1

if not exist "%DIST%" mkdir "%DIST%"
copy /Y "%BUILD%\Release\MacDockLite.exe" "%DIST%\MacDockLite.exe" >nul
echo.
echo [完成] 产物：%DIST%\MacDockLite.exe
endlocal

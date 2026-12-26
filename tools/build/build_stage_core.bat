@echo off
rem Builds stage_core (JUCE-based audio core) with MSVC + Ninja.
rem Uses the static CRT (/MT) to match Godot's Windows template builds.
setlocal
rem Use UTF-8 for the console code page while building: with a non-ASCII project
rem path (e.g. Chinese folder names), cl.exe otherwise emits /showIncludes paths
rem in the OEM code page, ninja stores them in .ninja_deps, cannot resolve them
rem afterwards and rebuilds every object on every run.
chcp 65001 >nul
set ROOT=%~dp0..\..

set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
set VSROOT=
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VSROOT=%%i
if not defined VSROOT (
    echo Visual Studio with the MSVC x64 toolset was not found.
    exit /b 1
)
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

rem If the selected compiler changed since the last configure (e.g. another
rem Visual Studio install became the newest one), CMake would drop its cache and
rem silently fall back to a Debug build. Wipe the build dir in that case.
set "CL_PATH="
for /f "delims=" %%i in ('where cl 2^>nul') do if not defined CL_PATH set "CL_PATH=%%i"
set "CL_PATH=%CL_PATH:\=/%"
rem The compiler path is remembered in build\stage_core\.stage_compiler.txt
rem after each configure (CMakeCache only stores UNINITIALIZED=cl because the
rem compiler is passed with -D). Compare from inside the build directory with
rem relative ASCII names and keep %CL_PATH% on plain lines: it contains "(x86)"
rem which cmd.exe would mis-parse inside parenthesised blocks.
set "STAGE_CACHE_MATCH=-1"
if not exist "%ROOT%\build\stage_core\CMakeCache.txt" goto :stage_core_configure
pushd "%ROOT%\build\stage_core"
if not exist .stage_compiler.txt goto :stage_core_compiler_mismatch
> .stage_compiler.cur echo %CL_PATH%
fc /b .stage_compiler.cur .stage_compiler.txt >nul 2>nul
if errorlevel 1 goto :stage_core_compiler_mismatch
set "STAGE_CACHE_MATCH=0"
:stage_core_compiler_mismatch
if exist .stage_compiler.cur del .stage_compiler.cur >nul 2>nul
popd
if "%STAGE_CACHE_MATCH%"=="0" goto :stage_core_configure
echo Compiler changed, cleaning build\stage_core ...
rmdir /s /q "%ROOT%\build\stage_core"

:stage_core_configure
cmake -S "%ROOT%\modules\stage_core" -B "%ROOT%\build\stage_core" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl
if errorlevel 1 exit /b 1
pushd "%ROOT%\build\stage_core"
> .stage_compiler.txt echo %CL_PATH%
popd

cmake --build "%ROOT%\build\stage_core" --config Release --parallel
if errorlevel 1 exit /b 1
echo stage_core build OK

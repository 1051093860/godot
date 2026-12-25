@echo off
rem Builds the trimmed Stage engine binary (template_debug, Windows x86_64).
rem Usage: tools\build\build_stage.bat [extra scons args...]
rem Set STAGE_JOBS to override the parallel job count (default 4; the full
rem build is memory hungry on 16 GB machines).
setlocal
set ROOT=%~dp0..\..
cd /d "%ROOT%"

if "%STAGE_JOBS%"=="" set STAGE_JOBS=4

call tools\build\build_stage_core.bat
if errorlevel 1 exit /b 1

scons platform=windows target=template_debug arch=x86_64 profile=tools/build/dev.py -j %STAGE_JOBS% %*
exit /b %errorlevel%

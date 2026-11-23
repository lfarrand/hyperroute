@echo off
setlocal
REM Plan item 32 (step 04) handover launcher for Lee's Windows PC.
REM DO NOT run while another router benchmark holds the PC timing slot.
REM Usage:
REM   launch_item32.cmd                       (runs prepare-inputs, build, and all 6 ab_bench jobs)
REM   launch_item32.cmd plan                  (prints exact commands and checks readiness; runs nothing)
REM   launch_item32.cmd prepare-inputs        (exports 29 boards + synthetic sealed board via KiCad 10)
REM   launch_item32.cmd build                 (builds all 13 binaries outside the clone)
REM   launch_item32.cmd run --job exp1a-msvc-isa

set SCRIPT_DIR=%~dp0
set KICAD_BIN=C:\Program Files\KiCad\10.0\bin
set KICAD_PY=%KICAD_BIN%\python.exe
set WORK_ROOT=D:\hr-item32-2026-11-23

call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
  echo error: vcvars64.bat failed >&2
  exit /b 1
)
set "PATH=%KICAD_BIN%;%PATH%"

if "%~1"=="" (
  "%KICAD_PY%" "%SCRIPT_DIR%run_item32.py" all --work-root "%WORK_ROOT%"
) else (
  "%KICAD_PY%" "%SCRIPT_DIR%run_item32.py" %*
)
exit /b %errorlevel%

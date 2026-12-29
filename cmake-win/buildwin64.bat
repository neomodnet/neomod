@echo off
setlocal
cd /d "%~dp0"

:: Check for Visual Studio environment
if "%VSCMD_VER%"=="" (
    echo Error: Run this from a Visual Studio Developer Command Prompt
    echo Use "x64 Native Tools Command Prompt for VS" or run vcvars64.bat
    exit /b 1
)

set "BUILD_TYPE=RelWithDebInfo"
set "JOBS=%NUMBER_OF_PROCESSORS%"
set "CLEAN="

:parse_args
if "%~1"=="" goto args_done
if "%~1"=="--debug" (
    set "BUILD_TYPE=Debug"
    shift
    goto parse_args
)
if "%~1"=="--release" (
    set "BUILD_TYPE=Release"
    shift
    goto parse_args
)
if "%~1"=="--clean" (
    set "CLEAN=1"
    shift
    goto parse_args
)
if "%~1"=="--clean-cache" (
    echo Cleaning dependency cache...
    if exist "depcache" rmdir /s /q "depcache"
    shift
    goto parse_args
)
if "%~1"=="--jobs" (
    set "JOBS=%~2"
    shift
    shift
    goto parse_args
)
if "%~1"=="--help" (
    echo Usage: buildwin64.bat [options]
    echo Options:
    echo   --debug       Build Debug instead of RelWithDebInfo
    echo   --release     Build Release, without debug symbols
    echo   --clean       Clean build directory before building
    echo   --clean-cache Clean dependency cache
    echo   --jobs n      i.e. make -j
    echo   --help        Show this help
    exit /b 0
)
echo Unknown argument: %~1
echo Use --help for usage information
exit /b 1
:args_done

set "BUILD_DIR=%cd%\build-msvc-%BUILD_TYPE%"
set "INSTALL_DIR=%cd%\dist-%BUILD_TYPE%"
set "CMAKE_BUILD_PARALLEL_LEVEL=%JOBS%"

if defined CLEAN (
    echo Cleaning build directory...
    if exist "%BUILD_DIR%" rmdir /s /q "%BUILD_DIR%"
)

:: configuring also builds the dependencies
cmake -S . -B "%BUILD_DIR%" -A x64 -DCMAKE_BUILD_TYPE=%BUILD_TYPE% -DCMAKE_INSTALL_PREFIX="%INSTALL_DIR%"
if errorlevel 1 (
    echo Configuration failed
    exit /b 1
)

cmake --build "%BUILD_DIR%" --config %BUILD_TYPE%
if errorlevel 1 (
    echo Build failed
    exit /b 1
)

cmake --install "%BUILD_DIR%" --config %BUILD_TYPE%
if errorlevel 1 (
    echo Install failed
    exit /b 1
)

echo.
echo Build completed successfully!
echo Executable: %INSTALL_DIR%\bin\neomod.exe

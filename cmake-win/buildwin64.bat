@echo off
setlocal
cd /d "%~dp0"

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
if "%~1"=="--clang" (
    set "CC=clang-cl"
    set "CXX=clang-cl"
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
    echo   --clang       Build with clang-cl, same as setting CC and CXX to it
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

:: load the visual studio environment, unless this is already an x64 developer prompt
if "%VSCMD_ARG_TGT_ARCH%"=="x64" goto env_done
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VS_DIR="
if exist "%VSWHERE%" for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS_DIR=%%i"
if not defined VS_DIR (
    echo Error: couldn't find a Visual Studio installation with the C++ tools
    exit /b 1
)
call "%VS_DIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:env_done

:: the visual studio generator ignores CC and CXX, so clang-cl builds use ninja
set "COMPILER=msvc"
set "GENERATOR=-A x64"
echo "%CXX%" | findstr /i /c:"clang-cl" >nul || goto compiler_done
set "COMPILER=clang"
set "GENERATOR=-G Ninja"
:: the clang that comes with visual studio isn't always in PATH
where clang-cl >nul 2>nul || set "PATH=%PATH%;%VCINSTALLDIR%Tools\Llvm\x64\bin"
:compiler_done

set "BUILD_DIR=%cd%\build-%COMPILER%-%BUILD_TYPE%"
set "INSTALL_DIR=%cd%\dist-%COMPILER%-%BUILD_TYPE%"
set "CMAKE_BUILD_PARALLEL_LEVEL=%JOBS%"

if defined CLEAN (
    echo Cleaning build directory...
    if exist "%BUILD_DIR%" rmdir /s /q "%BUILD_DIR%"
)

:: configuring also builds the dependencies
cmake -S . -B "%BUILD_DIR%" %GENERATOR% -DCMAKE_BUILD_TYPE=%BUILD_TYPE% -DCMAKE_INSTALL_PREFIX="%INSTALL_DIR%"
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

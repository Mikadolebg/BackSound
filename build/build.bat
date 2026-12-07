@echo off
rem Builds this copy of BackSound through WSL (the build needs Linux).
rem Documentation: README.md.
rem
rem   build.bat                  the package, in out\
rem   build.bat test             host tests
rem   build.bat render           host renders, in out\renders\
rem   build.bat save-toolchain   saves the toolchain for offline builds
rem   build.bat fuzz [seconds]   libFuzzer on the audio file readers
rem
rem WSL distribution: Debian, or the one named in BACKSOUND_WSL_DISTRO.

setlocal
if not defined BACKSOUND_WSL_DISTRO set "BACKSOUND_WSL_DISTRO=Debian"

rem Linux path of this folder ("." avoids a trailing backslash escaping the
rem closing quote).
set "BUILD_WSL="
for /f "usebackq delims=" %%P in (`wsl.exe -d %BACKSOUND_WSL_DISTRO% -- wslpath -a "%~dp0."`) do set "BUILD_WSL=%%P"
if not defined BUILD_WSL (
    echo [build.bat] WSL distribution "%BACKSOUND_WSL_DISTRO%" is not available.
    pause
    exit /b 1
)

wsl.exe -d %BACKSOUND_WSL_DISTRO% -- bash "%BUILD_WSL%/build.sh" %*
if errorlevel 1 (
    echo.
    echo [build.bat] FAILED
    pause
    exit /b 1
)

echo.
echo [build.bat] OK
pause
endlocal

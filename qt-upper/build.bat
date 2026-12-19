@echo off
REM =========================================================
REM build.bat -- build the Qt upper computer with MinGW + CMake
REM
REM Usage: run build.bat from this directory.
REM Output: build\EdgeGatewayUpper.exe
REM =========================================================

setlocal

REM Adjust these paths to your Qt / MinGW / CMake installation
set QT_DIR=E:\Qt\6.8.3\mingw_64
set MINGW_DIR=E:\Qt\Tools\mingw1310_64
set CMAKE_EXE=E:\stm32\cubeCLT\CMake\bin\cmake.exe

set PATH=%MINGW_DIR%\bin;%QT_DIR%\bin;%PATH%

echo === Configure ===
"%CMAKE_EXE%" -S "%~dp0." -B "%~dp0build" -G "MinGW Makefiles" -DCMAKE_PREFIX_PATH=%QT_DIR% -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 goto fail

echo.
echo === Build ===
"%CMAKE_EXE%" --build "%~dp0build" -j 8
if errorlevel 1 goto fail

echo.
echo === Deploy Qt runtime DLLs ===
if exist "%QT_DIR%\bin\windeployqt.exe" (
    "%QT_DIR%\bin\windeployqt.exe" --no-translations --no-opengl-sw "%~dp0build\EdgeGatewayUpper.exe"
)

echo.
echo Build finished: %~dp0build\EdgeGatewayUpper.exe
goto end

:fail
echo.
echo Build failed. Check the messages above.

:end
endlocal

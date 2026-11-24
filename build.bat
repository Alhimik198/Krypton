@echo off
setlocal

set "VCPKG_ROOT=D:\vcpkg"
set "COMMONLIB_SSE_FOLDER=D:\SKSE_dev\donors\CommonLibSSE-NG"
set "BUILD_DIR=D:\SKSE_dev\Krypton\build"

if /I "%1"=="clean" (
    if exist "%BUILD_DIR%" rd /s /q "%BUILD_DIR%"
)

if not exist "%BUILD_DIR%" mkdir "%BUILD_DIR%"

echo === Configuring Krypton CMake (Static Single-DLL, MSVC 14.44) ===
cmake -B "%BUILD_DIR%" -S "D:\SKSE_dev\Krypton" ^
    -G "Visual Studio 17 2022" -A x64 -T version=14.44 ^
    -DCMAKE_TOOLCHAIN_FILE="%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" ^
    -DVCPKG_TARGET_TRIPLET="x64-windows-static" ^
    -DVCPKG_MANIFEST_MODE=OFF ^
    -DCMAKE_PREFIX_PATH="D:/vcpkg/installed/x64-windows-static"

if %ERRORLEVEL% NEQ 0 (
    echo [ERROR] CMake configuration failed.
    exit /b %ERRORLEVEL%
)

echo === Building Krypton (Release) ===
cmake --build "%BUILD_DIR%" --config Release -- /m

if %ERRORLEVEL% EQU 0 (
    echo [SUCCESS] Krypton compiled and deployed.
) else (
    echo [ERROR] Build failed.
    exit /b %ERRORLEVEL%
)

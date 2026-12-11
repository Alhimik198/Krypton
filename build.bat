@echo off
setlocal

rem ---------------------------------------------------------------------------
rem Krypton build script. Every path can be overridden from the environment:
rem   VCPKG_ROOT            vcpkg checkout             (default D:\vcpkg)
rem   COMMONLIB_SSE_FOLDER  CommonLibSSE-NG checkout   (default ..\donors\CommonLibSSE-NG-alandtse,
rem                         one DLL for SE 1.5.97 and AE 1.6.x)
rem   KRYPTON_DEPLOY_DIR       SKSE\Plugins deploy target (default: MO2 "test" mod below;
rem                         set to "none" to disable deploy)
rem   KRYPTON_DEPLOY_DIR_AE second SKSE\Plugins target, AE 1.6.1170 build (default: the SKYRIM
rem                         AEGIS MO2 "Krypton" mod; "none" disables it)
rem   KRYPTON_MO2_INI_AE    ModOrganizer.ini of the AE build (written into the Krypton.ini there)
rem   MSVC_TOOLSET          -T toolset spec            (default version=14.44)
rem Usage: build.bat [clean]
rem ---------------------------------------------------------------------------

set "SRC_DIR=%~dp0"
if "%SRC_DIR:~-1%"=="\" set "SRC_DIR=%SRC_DIR:~0,-1%"
set "BUILD_DIR=%SRC_DIR%\build"

if not defined VCPKG_ROOT set "VCPKG_ROOT=D:\vcpkg"
if not defined COMMONLIB_SSE_FOLDER set "COMMONLIB_SSE_FOLDER=%SRC_DIR%\..\donors\CommonLibSSE-NG-alandtse"
if not defined KRYPTON_DEPLOY_DIR set "KRYPTON_DEPLOY_DIR=X:\LastriumApp\legacy-build-9\modpack\mods\test\SKSE\Plugins"
if /I "%KRYPTON_DEPLOY_DIR%"=="none" set "KRYPTON_DEPLOY_DIR="
if not defined KRYPTON_DEPLOY_DIR_AE set "KRYPTON_DEPLOY_DIR_AE=X:\LastriumApp\SKYRIM AEGIS\MO2\mods\Krypton\SKSE\Plugins"
if /I "%KRYPTON_DEPLOY_DIR_AE%"=="none" set "KRYPTON_DEPLOY_DIR_AE="
if not defined KRYPTON_MO2_INI_AE set "KRYPTON_MO2_INI_AE=X:\LastriumApp\SKYRIM AEGIS\MO2\ModOrganizer.ini"
if not defined MSVC_TOOLSET set "MSVC_TOOLSET=version=14.44"

if /I "%1"=="clean" (
    if exist "%BUILD_DIR%" rd /s /q "%BUILD_DIR%"
)

if not exist "%BUILD_DIR%" mkdir "%BUILD_DIR%"

echo === Configuring Krypton CMake (Static Single-DLL, MSVC %MSVC_TOOLSET%) ===
cmake -B "%BUILD_DIR%" -S "%SRC_DIR%" ^
    -G "Visual Studio 17 2022" -A x64 -T %MSVC_TOOLSET% ^
    -DCMAKE_TOOLCHAIN_FILE="%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" ^
    -DVCPKG_TARGET_TRIPLET="x64-windows-static" ^
    -DVCPKG_MANIFEST_MODE=OFF ^
    -DCMAKE_PREFIX_PATH="%VCPKG_ROOT%\installed\x64-windows-static" ^
    -DCOMMONLIB_SSE_FOLDER="%COMMONLIB_SSE_FOLDER%" ^
    -DKRYPTON_DEPLOY_DIR="%KRYPTON_DEPLOY_DIR%" ^
    -DKRYPTON_DEPLOY_DIR_AE="%KRYPTON_DEPLOY_DIR_AE%" ^
    -DKRYPTON_MO2_INI_AE="%KRYPTON_MO2_INI_AE%"

if %ERRORLEVEL% NEQ 0 (
    echo [ERROR] CMake configuration failed.
    exit /b %ERRORLEVEL%
)

echo === Building Krypton (Release) ===
cmake --build "%BUILD_DIR%" --config Release -- /m

if %ERRORLEVEL% EQU 0 (
    echo [SUCCESS] Krypton compiled.
) else (
    echo [ERROR] Build failed.
    exit /b %ERRORLEVEL%
)

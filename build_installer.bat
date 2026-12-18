@echo off
setlocal EnableDelayedExpansion

cd /d "%~dp0"

echo ================================================================
echo  SearchWin Release + Native Installer Build Pipeline (x64)
echo ================================================================

call build.bat
if errorlevel 1 exit /b 1

where cl.exe >nul 2>nul
if errorlevel 1 (
    set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
    if exist "!VSWHERE!" (
        for /f "usebackq tokens=*" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
            set "VSINSTALL=%%i"
        )
    )
    if defined VSINSTALL (
        if exist "!VSINSTALL!\VC\Auxiliary\Build\vcvars64.bat" (
            call "!VSINSTALL!\VC\Auxiliary\Build\vcvars64.bat" >nul
        )
    ) else if exist "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" (
        call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
    )
)

if not exist "build" mkdir "build"
if not exist "dist"  mkdir "dist"

set "CFLAGS=/nologo /std:c11 /utf-8 /O2 /Oi /GL /MT /W4 /D NDEBUG /Fo"build\\""
set "LFLAGS=/LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO"
set "UI_LIBS=user32.lib gdi32.lib comctl32.lib shell32.lib ole32.lib uuid.lib advapi32.lib dwmapi.lib"

echo.
echo [4/7] Compiling native Uninstaller (Uninstall.exe)...
rc.exe /nologo /c65001 /fo build\uninstall.res installer\uninstall.rc
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% installer\uninstall_main.c /Fe"build\Uninstall.exe" /link %LFLAGS% /SUBSYSTEM:WINDOWS build\uninstall.res %UI_LIBS%
if errorlevel 1 exit /b 1

echo [5/7] Compiling LZMS payload packer (pack_payload.exe)...
cl.exe /nologo /std:c11 /utf-8 /O2 /MT /W4 /D NDEBUG /Fo"build\\" installer\pack_payload.c /Fe"build\pack_payload.exe" /link /OPT:REF /OPT:ICF cabinet.lib
if errorlevel 1 exit /b 1

echo [6/7] Packing release binaries into LZMS solid payload...
build\pack_payload.exe build\payload.bin "SearchWin.exe=SearchWin.exe" "sw.exe=sw.exe" "Uninstall.exe=build\Uninstall.exe" "README.md=README.md"
if errorlevel 1 exit /b 1

echo [7/7] Compiling standalone installer (dist\SearchWin-Setup-1.0.0-x64.exe)...
rc.exe /nologo /c65001 /fo build\setup.res installer\setup.rc
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% installer\setup_main.c /Fe"dist\SearchWin-Setup-1.0.0-x64.exe" /link %LFLAGS% /SUBSYSTEM:WINDOWS build\setup.res %UI_LIBS% cabinet.lib
if errorlevel 1 exit /b 1

echo.
echo ================================================================
echo [RELEASE INSTALLER BUILD SUCCESS]
for %%F in (dist\SearchWin-Setup-1.0.0-x64.exe SearchWin.exe sw.exe build\Uninstall.exe) do (
    echo   - %%F  ^(%%~zF bytes^)
)
echo ================================================================
exit /b 0

@echo off
setlocal EnableDelayedExpansion

cd /d "%~dp0"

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

where cl.exe >nul 2>nul
if errorlevel 1 (
    echo [ERROR] MSVC cl.exe not found. Please install Visual Studio C++ Build Tools.
    exit /b 1
)

if not exist "build" mkdir "build"

echo [1/3] Compiling Win32 resources...
rc.exe /nologo /c65001 /fo build\resource.res res\resource.rc
if errorlevel 1 exit /b 1

set "CFLAGS=/nologo /std:c11 /utf-8 /O2 /Oi /GL /MT /W4 /D NDEBUG /Fo"build\\""
set "LIBS=user32.lib gdi32.lib comctl32.lib comdlg32.lib shell32.lib shlwapi.lib ole32.lib uxtheme.lib dwmapi.lib advapi32.lib delayimp.lib"
set "LFLAGS=/LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO"
set "GUI_DELAY=/DELAYLOAD:ole32.dll /DELAYLOAD:comdlg32.dll"

echo [2/3] Compiling SearchWin.exe (Win32 Native GUI)...
cl.exe %CFLAGS% src\main.c src\ui.c src\settings.c src\settings_ui.c src\drives.c src\index.c src\watcher.c src\search.c /Fe"SearchWin.exe" /link %LFLAGS% %GUI_DELAY% /SUBSYSTEM:WINDOWS build\resource.res %LIBS%
if errorlevel 1 exit /b 1

echo [3/3] Compiling sw.exe (Fast CLI Companion)...
cl.exe %CFLAGS% src\sw_cli.c src\drives.c src\index.c src\search.c /Fe"sw.exe" /link %LFLAGS% /SUBSYSTEM:CONSOLE %LIBS%
if errorlevel 1 exit /b 1

echo.
echo [BUILD SUCCESS]
for %%F in (SearchWin.exe sw.exe) do (
    echo   - %%F  ^(%%~zF bytes^)
)
exit /b 0

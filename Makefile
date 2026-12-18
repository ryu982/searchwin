# NMAKE Makefile for SearchWin (Pure C11 + Win32 API)

CC      = cl.exe
RC      = rc.exe
CFLAGS  = /nologo /std:c11 /utf-8 /O2 /Oi /GL /MT /W4 /D NDEBUG /Fo"build\\"
LIBS    = user32.lib gdi32.lib comctl32.lib comdlg32.lib shell32.lib shlwapi.lib ole32.lib uxtheme.lib dwmapi.lib advapi32.lib delayimp.lib
LFLAGS  = /LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO
DELAY   = /DELAYLOAD:ole32.dll /DELAYLOAD:comdlg32.dll

all: dirs SearchWin.exe sw.exe

dirs:
	@if not exist build mkdir build

build\resource.res: res\resource.rc res\resource.h res\app.manifest res\app.ico
	$(RC) /nologo /c65001 /fo build\resource.res res\resource.rc

SearchWin.exe: src\main.c src\ui.c src\settings.c src\settings_ui.c src\drives.c src\index.c src\watcher.c src\search.c src\common.h src\ui.h src\settings.h src\settings_ui.h src\drives.h src\index.h src\watcher.h src\search.h build\resource.res
	$(CC) $(CFLAGS) src\main.c src\ui.c src\settings.c src\settings_ui.c src\drives.c src\index.c src\watcher.c src\search.c /Fe"SearchWin.exe" /link $(LFLAGS) $(DELAY) /SUBSYSTEM:WINDOWS build\resource.res $(LIBS)

sw.exe: src\sw_cli.c src\drives.c src\index.c src\search.c src\common.h src\drives.h src\index.h src\search.h
	$(CC) $(CFLAGS) src\sw_cli.c src\drives.c src\index.c src\search.c /Fe"sw.exe" /link $(LFLAGS) /SUBSYSTEM:CONSOLE $(LIBS)

clean:
	@if exist build rmdir /s /q build
	@if exist SearchWin.exe del /q SearchWin.exe
	@if exist sw.exe del /q sw.exe

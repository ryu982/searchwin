#ifndef SEARCHWIN_UI_H
#define SEARCHWIN_UI_H

#include "common.h"

/* Launch the native Win32 SearchWin GUI application */
int ui_run_app(HINSTANCE hInstance, int nCmdShow, bool start_in_tray, bool force_show);

#endif /* SEARCHWIN_UI_H */

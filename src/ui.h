#ifndef SUPERFIND_UI_H
#define SUPERFIND_UI_H

#include "common.h"

/* Launch the native Win32 SuperFind GUI application */
int ui_run_app(HINSTANCE hInstance, int nCmdShow, bool start_in_tray, bool force_show);

#endif /* SUPERFIND_UI_H */

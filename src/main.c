#include "common.h"
#include "ui.h"

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;
    sw_common_init();
    bool start_in_tray = (lpCmdLine && sw_wcs_icontains(lpCmdLine, L"--tray"));
    bool force_show    = (lpCmdLine && sw_wcs_icontains(lpCmdLine, L"--show"));
    return ui_run_app(hInstance, nCmdShow, start_in_tray, force_show);
}

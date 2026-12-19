#include "setup_common.h"
#include "payload_fmt.h"

#define IDU_CHK_PURGE   4001
#define IDU_BTN_REMOVE  4002
#define IDU_BTN_CANCEL  4003

typedef struct UninstUi {
    HWND      hwnd;
    HINSTANCE hInst;
    UINT      dpi;
    HFONT     fontTitle;
    HFONT     fontReg;
    HFONT     fontBold;
    HFONT     fontSmall;
    HBRUSH    brBg;
    HICON     hIcon;
    HWND      chkPurge;
    wchar_t   installDir[MAX_PATH];
    bool      confirmed;
    bool      purgeData;
    bool      done;
} UninstUi;

static UninstUi g_un;

static inline int udpi(int px) {
    return MulDiv(px, (int)(g_un.dpi ? g_un.dpi : 96), 96);
}

static void get_self_install_dir(wchar_t *out, size_t cap) {
    wchar_t exe[MAX_PATH] = {0};
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    wchar_t *slash = wcsrchr(exe, L'\\');
    if (slash) *slash = L'\0';
    wcsncpy(out, exe, cap - 1);
    out[cap - 1] = L'\0';
    sw_trim_trailing_slash(out);
}

static bool perform_uninstall(const wchar_t *install_dir, bool purge_data) {
    /* 1. Stop running SuperFind cleanly */
    sw_stop_running_superfind();

    /* 2. Remove auto-start and Add/Remove Programs entries */
    sw_set_autostart_reg(NULL, false);
    RegDeleteKeyW(HKEY_CURRENT_USER, SW_UNINSTALL_REG_KEY);

    /* 3. Remove install directory from user PATH */
    sw_modify_user_path(install_dir, false);

    /* 4. Remove Start Menu & Desktop shortcuts */
    wchar_t sm_dir[MAX_PATH] = {0};
    if (sw_get_start_menu_dir(sm_dir, SW_ARRAY_LEN(sm_dir))) {
        sw_delete_dir_recursive(sm_dir);
    }
    wchar_t desk_lnk[MAX_PATH] = {0};
    if (sw_get_desktop_shortcut_path(desk_lnk, SW_ARRAY_LEN(desk_lnk))) {
        DeleteFileW(desk_lnk);
    }

    /* 5. Remove installed application files */
    static const wchar_t *const files[] = {
        L"SuperFind.exe", L"sf.exe", L"README.md"
    };
    for (size_t i = 0; i < SW_ARRAY_LEN(files); i++) {
        wchar_t fp[MAX_PATH + 32];
        _snwprintf(fp, SW_ARRAY_LEN(fp), L"%s\\%s", install_dir, files[i]);
        SetFileAttributesW(fp, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(fp);
    }

    /* 6. Optionally wipe cached DB & settings */
    if (purge_data) {
        wchar_t local_app[MAX_PATH] = {0};
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, local_app)) && local_app[0]) {
            wchar_t data_dir[MAX_PATH + 32];
            _snwprintf(data_dir, SW_ARRAY_LEN(data_dir), L"%s\\SuperFind", local_app);
            sw_delete_dir_recursive(data_dir);
        }
    }

    /* 7. Schedule clean self-deletion of Uninstall.exe and empty install folder */
    wchar_t self_exe[MAX_PATH] = {0};
    GetModuleFileNameW(NULL, self_exe, MAX_PATH);

    wchar_t cmd[1024];
    _snwprintf(cmd, SW_ARRAY_LEN(cmd),
               L"cmd.exe /c \"ping -n 2 127.0.0.1 >nul & del /f /q \"%s\" & rd /q \"%s\"\"",
               self_exe, install_dir);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, L"C:\\", &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return true;
}

static LRESULT CALLBACK uninst_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_un.hwnd = hwnd;
            DWORD pref = 2;
            DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref));

            wchar_t path_msg[MAX_PATH + 128];
            _snwprintf(path_msg, SW_ARRAY_LEN(path_msg),
                       L"설치 경로: %s\n\n프로그램 파일, 바로가기, 시작프로그램 등록 및 PATH 설정을 제거합니다.",
                       g_un.installDir);

            HWND lbl = CreateWindowExW(0, L"STATIC", path_msg, WS_CHILD | WS_VISIBLE | SS_LEFT,
                                       udpi(24), udpi(82), udpi(410), udpi(56), hwnd, NULL, g_un.hInst, NULL);
            SendMessageW(lbl, WM_SETFONT, (WPARAM)g_un.fontReg, TRUE);

            g_un.chkPurge = CreateWindowExW(
                0, L"BUTTON",
                L"검색 캐시 DB 및 사용자 설정(%LOCALAPPDATA%\\SuperFind)도 함께 삭제",
                WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP,
                udpi(24), udpi(148), udpi(420), udpi(24), hwnd, (HMENU)IDU_CHK_PURGE, g_un.hInst, NULL
            );
            SendMessageW(g_un.chkPurge, WM_SETFONT, (WPARAM)g_un.fontReg, TRUE);

            HWND btnRem = CreateWindowExW(
                0, L"BUTTON", L"제거",
                WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP,
                udpi(252), udpi(194), udpi(92), udpi(32), hwnd, (HMENU)IDU_BTN_REMOVE, g_un.hInst, NULL
            );
            HWND btnCan = CreateWindowExW(
                0, L"BUTTON", L"취소",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                udpi(352), udpi(194), udpi(92), udpi(32), hwnd, (HMENU)IDU_BTN_CANCEL, g_un.hInst, NULL
            );
            SendMessageW(btnRem, WM_SETFONT, (WPARAM)g_un.fontBold, TRUE);
            SendMessageW(btnCan, WM_SETFONT, (WPARAM)g_un.fontReg, TRUE);
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);

            RECT rcTop = { 0, 0, rc.right, udpi(66) };
            HBRUSH brTop = CreateSolidBrush(RGB(255, 255, 255));
            FillRect(hdc, &rcTop, brTop);
            DeleteObject(brTop);

            HPEN pen = CreatePen(PS_SOLID, 1, RGB(222, 227, 236));
            HGDIOBJ oldP = SelectObject(hdc, pen);
            MoveToEx(hdc, 0, udpi(66), NULL);
            LineTo(hdc, rc.right, udpi(66));
            SelectObject(hdc, oldP);
            DeleteObject(pen);

            if (g_un.hIcon) {
                DrawIconEx(hdc, udpi(22), udpi(17), g_un.hIcon, udpi(32), udpi(32), 0, NULL, DI_NORMAL);
            }

            SetBkMode(hdc, TRANSPARENT);
            HGDIOBJ oldF = SelectObject(hdc, g_un.fontTitle);
            SetTextColor(hdc, RGB(24, 28, 36));
            RECT rt = { udpi(66), udpi(14), rc.right - udpi(16), udpi(40) };
            DrawTextW(hdc, L"SuperFind 제거", -1, &rt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            SelectObject(hdc, g_un.fontSmall);
            SetTextColor(hdc, RGB(92, 100, 114));
            RECT rs = { udpi(66), udpi(38), rc.right - udpi(16), udpi(56) };
            DrawTextW(hdc, L"컴퓨터에서 SuperFind를 완전히 제거합니다.", -1, &rs, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            SelectObject(hdc, oldF);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_ERASEBKGND: {
            HDC hdc = (HDC)wParam;
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, g_un.brBg);
            return 1;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = (HDC)wParam;
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(24, 28, 36));
            return (LRESULT)g_un.brBg;
        }

        case WM_COMMAND: {
            UINT id = LOWORD(wParam);
            if (id == IDU_BTN_REMOVE) {
                g_un.purgeData = (SendMessageW(g_un.chkPurge, BM_GETCHECK, 0, 0) == BST_CHECKED);
                g_un.confirmed = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == IDU_BTN_CANCEL) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            g_un.done = true;
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;
    (void)nCmdShow;

    wchar_t install_dir[MAX_PATH] = {0};
    get_self_install_dir(install_dir, SW_ARRAY_LEN(install_dir));

    bool silent = sw_wcs_has_flag(lpCmdLine, L"/S") || sw_wcs_has_flag(lpCmdLine, L"/SILENT");
    bool purge  = sw_wcs_has_flag(lpCmdLine, L"/PURGE");

    if (silent) {
        perform_uninstall(install_dir, purge);
        return 0;
    }

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    ZeroMemory(&g_un, sizeof(g_un));
    g_un.hInst = hInstance;
    wcsncpy(g_un.installDir, install_dir, SW_ARRAY_LEN(g_un.installDir) - 1);

    HDC hdc = GetDC(NULL);
    g_un.dpi = (UINT)GetDeviceCaps(hdc, LOGPIXELSX);
    ReleaseDC(NULL, hdc);

    g_un.hIcon     = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_SETUP_ICON));
    g_un.brBg      = CreateSolidBrush(RGB(246, 248, 252));
    g_un.fontTitle = CreateFontW(-udpi(18), 0, 0, 0, FW_BOLD,     FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    g_un.fontBold  = CreateFontW(-udpi(13), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    g_un.fontReg   = CreateFontW(-udpi(13), 0, 0, 0, FW_NORMAL,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    g_un.fontSmall = CreateFontW(-udpi(12), 0, 0, 0, FW_NORMAL,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = uninst_wnd_proc;
    wc.hInstance = hInstance;
    wc.hIcon = g_un.hIcon;
    wc.hIconSm = g_un.hIcon;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = L"SuperFindUninstallWnd";
    RegisterClassExW(&wc);

    int w = udpi(472);
    int h = udpi(278);
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;

    HWND hwnd = CreateWindowExW(
        0, L"SuperFindUninstallWnd", L"SuperFind 제거",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
        x, y, w, h, NULL, NULL, hInstance, NULL
    );
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    DeleteObject(g_un.fontTitle);
    DeleteObject(g_un.fontBold);
    DeleteObject(g_un.fontReg);
    DeleteObject(g_un.fontSmall);
    DeleteObject(g_un.brBg);

    if (g_un.confirmed) {
        perform_uninstall(install_dir, g_un.purgeData);
        MessageBoxW(NULL, L"SuperFind가 정상적으로 제거되었습니다.", L"SuperFind 제거 완료", MB_ICONINFORMATION);
    }
    return 0;
}

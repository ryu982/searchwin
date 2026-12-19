#include "settings_ui.h"

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

/* Settings Window Control IDs */
#define IDS_TAB_CTRL        3001
#define IDS_BTN_RESET_ALL   3002
#define IDS_BTN_OK          3003
#define IDS_BTN_CANCEL      3004
#define IDS_BTN_APPLY       3005

/* Tab 0: General & Hotkey */
#define IDS_CHK_HK_ENABLE   3101
#define IDS_HK_CAPTURE      3102
#define IDS_BTN_HK_DEFAULT  3103
#define IDS_BTN_HK_CLEAR    3104
#define IDS_CHK_AUTOSTART   3105
#define IDS_CHK_START_MIN   3106
#define IDS_CHK_MIN_TRAY    3107
#define IDS_CHK_TOPMOST     3108

/* Tab 1: Search */
#define IDS_CHK_HIDDEN      3201
#define IDS_CHK_HIGHLIGHT   3202
#define IDS_CHK_SINGLE_CLK  3203
#define IDS_CHK_DEF_VIRT    3204
#define IDS_CHK_DEF_PATH    3205
#define IDS_CHK_DEF_CASE    3206
#define IDS_EDIT_DEBOUNCE   3207

/* Tab 2: Indexing & Virtual Drives */
#define IDS_CHK_IDX_VIRT    3301
#define IDS_CHK_WATCHER     3302
#define IDS_CMB_WORKERS     3303
#define IDS_EDIT_EXCLUDES   3304
#define IDS_BTN_EXCL_DEF    3305

typedef struct SettingsDlgState {
    HWND            hwndParent;
    HWND            hwndDlg;
    HINSTANCE       hInst;
    UINT            dpi;
    HFONT           fontReg;
    HFONT           fontBold;
    HFONT           fontSmall;
    HBRUSH          brBg;

    AppSettings     orig;
    AppSettings     draft;
    SettingsApplyFn apply_cb;
    void           *userdata;
    bool            applied_any;
    bool            closed;

    HWND            hwndTab;
    int             activeTab;

    /* Tab 0 Controls */
    HWND            tab0[16];
    int             tab0_cnt;
    HWND            chkHkEnable;
    HWND            hkBox;
    HWND            btnHkDef;
    HWND            btnHkClear;
    HWND            chkAutostart;
    HWND            chkStartMin;
    HWND            chkMinTray;
    HWND            chkTopmost;

    /* Tab 1 Controls */
    HWND            tab1[16];
    int             tab1_cnt;
    HWND            chkHidden;
    HWND            chkHighlight;
    HWND            chkSingleClick;
    HWND            chkDefVirt;
    HWND            chkDefPath;
    HWND            chkDefCase;
    HWND            editDebounce;

    /* Tab 2 Controls */
    HWND            tab2[16];
    int             tab2_cnt;
    HWND            chkIdxVirt;
    HWND            chkWatcher;
    HWND            cmbWorkers;
    HWND            editExcludes;
} SettingsDlgState;

static SettingsDlgState *g_sdlg = NULL;

static inline int sdpi(const SettingsDlgState *st, int px) {
    return MulDiv(px, (int)(st->dpi ? st->dpi : 96), 96);
}

/* =========================================================================
 * Custom Interactive Hotkey Capture Box (SuperFindHotkeyBox)
 * ========================================================================= */

static LRESULT CALLBACK hotkey_box_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsDlgState *st = g_sdlg;
    switch (msg) {
        case WM_GETDLGCODE:
            return DLGC_WANTALLKEYS;

        case WM_LBUTTONDOWN:
            SetFocus(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            if (!st) return 0;
            UINT vk = (UINT)wParam;

            if (vk == VK_BACK || vk == VK_DELETE) {
                st->draft.hotkey_mods = 0;
                st->draft.hotkey_vk   = 0;
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            if (vk == VK_ESCAPE) {
                SetFocus(st->hwndDlg);
                return 0;
            }
            if (!settings_is_valid_hotkey_vk(vk)) {
                /* Wait for trigger key after Ctrl/Shift/Alt */
                return 0;
            }

            UINT mods = 0;
            if (((GetKeyState(VK_CONTROL)  | GetAsyncKeyState(VK_CONTROL))  & 0x8000) ||
                ((GetKeyState(VK_LCONTROL) | GetAsyncKeyState(VK_LCONTROL)) & 0x8000) ||
                ((GetKeyState(VK_RCONTROL) | GetAsyncKeyState(VK_RCONTROL)) & 0x8000)) mods |= MOD_CONTROL;
            if (((GetKeyState(VK_SHIFT)    | GetAsyncKeyState(VK_SHIFT))    & 0x8000) ||
                ((GetKeyState(VK_LSHIFT)   | GetAsyncKeyState(VK_LSHIFT))   & 0x8000) ||
                ((GetKeyState(VK_RSHIFT)   | GetAsyncKeyState(VK_RSHIFT))   & 0x8000)) mods |= MOD_SHIFT;
            if (((GetKeyState(VK_MENU)     | GetAsyncKeyState(VK_MENU))     & 0x8000) ||
                ((GetKeyState(VK_LMENU)    | GetAsyncKeyState(VK_LMENU))    & 0x8000) ||
                ((GetKeyState(VK_RMENU)    | GetAsyncKeyState(VK_RMENU))    & 0x8000)) mods |= MOD_ALT;
            if (((GetKeyState(VK_LWIN)     | GetAsyncKeyState(VK_LWIN))     & 0x8000) ||
                ((GetKeyState(VK_RWIN)     | GetAsyncKeyState(VK_RWIN))     & 0x8000)) mods |= MOD_WIN;

            /* Require a modifier for standard typing keys (F1..F12 & Pause allowed bare) */
            bool is_fn_key = (vk >= VK_F1 && vk <= VK_F12) || (vk == VK_PAUSE);
            if (mods == 0 && !is_fn_key) {
                MessageBeep(MB_OK);
                return 0;
            }

            st->draft.hotkey_mods = mods;
            st->draft.hotkey_vk   = vk;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_CHAR:
        case WM_SYSCHAR:
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);

            bool focused = (GetFocus() == hwnd);
            bool enabled = IsWindowEnabled(hwnd) != FALSE;

            COLORREF bg     = !enabled ? RGB(240, 242, 246) : (focused ? RGB(236, 245, 255) : RGB(255, 255, 255));
            COLORREF border = focused ? RGB(15, 108, 214) : RGB(192, 200, 212);
            COLORREF txtcol = !enabled ? RGB(145, 152, 164) : (focused ? RGB(10, 88, 185) : RGB(24, 28, 36));

            HBRUSH hBr = CreateSolidBrush(bg);
            HPEN hPen  = CreatePen(PS_SOLID, focused ? 2 : 1, border);
            HGDIOBJ oldBr  = SelectObject(hdc, hBr);
            HGDIOBJ oldPen = SelectObject(hdc, hPen);
            Rectangle(hdc, rc.left, rc.top, rc.right, rc.bottom);
            SelectObject(hdc, oldBr);
            SelectObject(hdc, oldPen);
            DeleteObject(hBr);
            DeleteObject(hPen);

            wchar_t label[128] = L"사용 안 함";
            if (st) {
                if (st->draft.hotkey_vk != 0) {
                    settings_format_hotkey(st->draft.hotkey_mods, st->draft.hotkey_vk, label, SW_ARRAY_LEN(label));
                } else if (focused) {
                    wcscpy(label, L"원하는 단축키 조합을 누르세요...");
                }
            }

            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, txtcol);
            HGDIOBJ oldF = SelectObject(hdc, st ? st->fontBold : GetStockObject(DEFAULT_GUI_FONT));
            RECT trc = rc;
            trc.left  += 8;
            trc.right -= 8;
            DrawTextW(hdc, label, -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(hdc, oldF);

            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* =========================================================================
 * Helper Utilities for Settings Controls
 * ========================================================================= */

static HWND add_ctrl(
    SettingsDlgState *st,
    int tab_idx,
    DWORD ex_style,
    const wchar_t *cls,
    const wchar_t *text,
    DWORD style,
    int x, int y, int w, int h,
    UINT id,
    HFONT font
) {
    HWND ctrl = CreateWindowExW(
        ex_style, cls, text, WS_CHILD | style,
        sdpi(st, x), sdpi(st, y), sdpi(st, w), sdpi(st, h),
        st->hwndDlg, (HMENU)(UINT_PTR)id, st->hInst, NULL
    );
    if (ctrl && font) {
        SendMessageW(ctrl, WM_SETFONT, (WPARAM)font, TRUE);
    }
    if (ctrl) {
        if (tab_idx == 0 && st->tab0_cnt < 16) st->tab0[st->tab0_cnt++] = ctrl;
        else if (tab_idx == 1 && st->tab1_cnt < 16) st->tab1[st->tab1_cnt++] = ctrl;
        else if (tab_idx == 2 && st->tab2_cnt < 16) st->tab2[st->tab2_cnt++] = ctrl;
    }
    return ctrl;
}

static void show_active_tab(SettingsDlgState *st, int tab) {
    st->activeTab = tab;
    for (int i = 0; i < st->tab0_cnt; i++) ShowWindow(st->tab0[i], (tab == 0) ? SW_SHOW : SW_HIDE);
    for (int i = 0; i < st->tab1_cnt; i++) ShowWindow(st->tab1[i], (tab == 1) ? SW_SHOW : SW_HIDE);
    for (int i = 0; i < st->tab2_cnt; i++) ShowWindow(st->tab2[i], (tab == 2) ? SW_SHOW : SW_HIDE);
    InvalidateRect(st->hwndDlg, NULL, TRUE);
}

static void sync_controls_from_draft(SettingsDlgState *st) {
    const AppSettings *d = &st->draft;

    SendMessageW(st->chkHkEnable,  BM_SETCHECK, d->hotkey_enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    EnableWindow(st->hkBox, d->hotkey_enabled);
    EnableWindow(st->btnHkDef, d->hotkey_enabled);
    EnableWindow(st->btnHkClear, d->hotkey_enabled);
    InvalidateRect(st->hkBox, NULL, FALSE);

    SendMessageW(st->chkAutostart, BM_SETCHECK, d->start_with_windows ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(st->chkStartMin,  BM_SETCHECK, d->start_minimized    ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(st->chkMinTray,   BM_SETCHECK, d->minimize_to_tray   ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(st->chkTopmost,   BM_SETCHECK, d->always_on_top      ? BST_CHECKED : BST_UNCHECKED, 0);

    SendMessageW(st->chkHidden,      BM_SETCHECK, d->show_hidden_files    ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(st->chkHighlight,   BM_SETCHECK, d->highlight_matches    ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(st->chkSingleClick, BM_SETCHECK, d->single_click_open    ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(st->chkDefVirt,     BM_SETCHECK, d->default_virtual_only ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(st->chkDefPath,     BM_SETCHECK, d->default_match_path   ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(st->chkDefCase,     BM_SETCHECK, d->default_match_case   ? BST_CHECKED : BST_UNCHECKED, 0);

    wchar_t num[32];
    _snwprintf(num, SW_ARRAY_LEN(num), L"%u", d->search_debounce_ms);
    SetWindowTextW(st->editDebounce, num);

    SendMessageW(st->chkIdxVirt, BM_SETCHECK, d->index_virtual_drives ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(st->chkWatcher, BM_SETCHECK, d->watch_realtime       ? BST_CHECKED : BST_UNCHECKED, 0);

    int widx = (int)d->workers_per_drive - 1;
    if (widx < 0) widx = 0;
    if (widx > 7) widx = 7;
    SendMessageW(st->cmbWorkers, CB_SETCURSEL, (WPARAM)widx, 0);
    SetWindowTextW(st->editExcludes, d->exclude_dirs);
}

static void read_controls_into_draft(SettingsDlgState *st) {
    AppSettings *d = &st->draft;

    d->hotkey_enabled     = (SendMessageW(st->chkHkEnable,  BM_GETCHECK, 0, 0) == BST_CHECKED);
    d->start_with_windows = (SendMessageW(st->chkAutostart, BM_GETCHECK, 0, 0) == BST_CHECKED);
    d->start_minimized    = (SendMessageW(st->chkStartMin,  BM_GETCHECK, 0, 0) == BST_CHECKED);
    d->minimize_to_tray   = (SendMessageW(st->chkMinTray,   BM_GETCHECK, 0, 0) == BST_CHECKED);
    d->always_on_top      = (SendMessageW(st->chkTopmost,   BM_GETCHECK, 0, 0) == BST_CHECKED);

    d->show_hidden_files    = (SendMessageW(st->chkHidden,      BM_GETCHECK, 0, 0) == BST_CHECKED);
    d->highlight_matches    = (SendMessageW(st->chkHighlight,   BM_GETCHECK, 0, 0) == BST_CHECKED);
    d->single_click_open    = (SendMessageW(st->chkSingleClick, BM_GETCHECK, 0, 0) == BST_CHECKED);
    d->default_virtual_only = (SendMessageW(st->chkDefVirt,     BM_GETCHECK, 0, 0) == BST_CHECKED);
    d->default_match_path   = (SendMessageW(st->chkDefPath,     BM_GETCHECK, 0, 0) == BST_CHECKED);
    d->default_match_case   = (SendMessageW(st->chkDefCase,     BM_GETCHECK, 0, 0) == BST_CHECKED);

    wchar_t num[32] = {0};
    GetWindowTextW(st->editDebounce, num, SW_ARRAY_LEN(num));
    int db = _wtoi(num);
    if (db < 0) db = 0;
    if (db > 300) db = 300;
    d->search_debounce_ms = (uint32_t)db;

    d->index_virtual_drives = (SendMessageW(st->chkIdxVirt, BM_GETCHECK, 0, 0) == BST_CHECKED);
    d->watch_realtime       = (SendMessageW(st->chkWatcher, BM_GETCHECK, 0, 0) == BST_CHECKED);

    LRESULT sel = SendMessageW(st->cmbWorkers, CB_GETCURSEL, 0, 0);
    d->workers_per_drive = (sel >= 0 && sel < 8) ? (uint32_t)(sel + 1) : 3u;

    GetWindowTextW(st->editExcludes, d->exclude_dirs, SW_ARRAY_LEN(d->exclude_dirs));
}

static bool commit_settings(SettingsDlgState *st) {
    read_controls_into_draft(st);

    bool index_changed =
        (st->draft.index_virtual_drives != st->orig.index_virtual_drives) ||
        (_wcsicmp(st->draft.exclude_dirs, st->orig.exclude_dirs) != 0);

    if (st->apply_cb) {
        if (!st->apply_cb(&st->draft, index_changed, st->userdata)) {
            return false;
        }
    }
    st->orig = st->draft;
    st->applied_any = true;
    return true;
}

/* =========================================================================
 * Settings Window Procedure
 * ========================================================================= */

static LRESULT CALLBACK settings_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsDlgState *st = g_sdlg;

    switch (msg) {
        case WM_CREATE: {
            st->hwndDlg = hwnd;
            DWORD cornerPref = 2;
            DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

            st->hwndTab = CreateWindowExW(
                0, WC_TABCONTROLW, L"",
                WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                sdpi(st, 14), sdpi(st, 12), sdpi(st, 516), sdpi(st, 366),
                hwnd, (HMENU)IDS_TAB_CTRL, st->hInst, NULL
            );
            SendMessageW(st->hwndTab, WM_SETFONT, (WPARAM)st->fontReg, TRUE);

            TCITEMW tie;
            ZeroMemory(&tie, sizeof(tie));
            tie.mask = TCIF_TEXT;
            tie.pszText = L"일반 / 단축키";        TabCtrl_InsertItem(st->hwndTab, 0, &tie);
            tie.pszText = L"검색 동작";            TabCtrl_InsertItem(st->hwndTab, 1, &tie);
            tie.pszText = L"인덱싱 / 가상드라이브"; TabCtrl_InsertItem(st->hwndTab, 2, &tie);

            /* ---- TAB 0: General & Global Hotkey ---- */
            add_ctrl(st, 0, 0, L"BUTTON", L"전역 호출 단축키", BS_GROUPBOX, 28, 48, 488, 122, 0, st->fontBold);
            st->chkHkEnable = add_ctrl(st, 0, 0, L"BUTTON", L"다른 프로그램 사용 중에도 전역 단축키로 SuperFind 호출",
                                       BS_AUTOCHECKBOX | WS_TABSTOP, 44, 72, 440, 22, IDS_CHK_HK_ENABLE, st->fontReg);
            add_ctrl(st, 0, 0, L"STATIC", L"호출 단축키:", SS_LEFT, 44, 106, 86, 22, 0, st->fontReg);
            st->hkBox = add_ctrl(st, 0, 0, L"SuperFindHotkeyBox", L"", WS_TABSTOP, 134, 101, 186, 28, IDS_HK_CAPTURE, st->fontBold);
            st->btnHkDef = add_ctrl(st, 0, 0, L"BUTTON", L"기본값", BS_PUSHBUTTON | WS_TABSTOP,
                                    328, 101, 88, 28, IDS_BTN_HK_DEFAULT, st->fontSmall);
            st->btnHkClear = add_ctrl(st, 0, 0, L"BUTTON", L"지우기", BS_PUSHBUTTON | WS_TABSTOP,
                                      422, 101, 76, 28, IDS_BTN_HK_CLEAR, st->fontSmall);
            add_ctrl(st, 0, 0, L"STATIC", L"※ 입력 상자를 클릭한 뒤 원하는 키 조합(예: Ctrl+Shift+F, Alt+Space 등)을 누르세요.",
                     SS_LEFT, 44, 140, 456, 20, 0, st->fontSmall);

            add_ctrl(st, 0, 0, L"BUTTON", L"시작 및 창 동작", BS_GROUPBOX, 28, 182, 488, 178, 0, st->fontBold);
            st->chkAutostart = add_ctrl(st, 0, 0, L"BUTTON", L"Windows 시작 시 SuperFind 자동 실행",
                                        BS_AUTOCHECKBOX | WS_TABSTOP, 44, 210, 440, 24, IDS_CHK_AUTOSTART, st->fontReg);
            st->chkStartMin  = add_ctrl(st, 0, 0, L"BUTTON", L"시작 시 시스템 트레이로 최소화하여 백그라운드 실행",
                                        BS_AUTOCHECKBOX | WS_TABSTOP, 44, 242, 440, 24, IDS_CHK_START_MIN, st->fontReg);
            st->chkMinTray   = add_ctrl(st, 0, 0, L"BUTTON", L"창 닫기(X) 버튼 클릭 시 종료 대신 시스템 트레이로 최소화",
                                        BS_AUTOCHECKBOX | WS_TABSTOP, 44, 274, 440, 24, IDS_CHK_MIN_TRAY, st->fontReg);
            st->chkTopmost   = add_ctrl(st, 0, 0, L"BUTTON", L"SuperFind 창을 항상 다른 창 맨 위에 고정 (Always on Top)",
                                        BS_AUTOCHECKBOX | WS_TABSTOP, 44, 306, 440, 24, IDS_CHK_TOPMOST, st->fontReg);

            /* ---- TAB 1: Search Behavior ---- */
            add_ctrl(st, 1, 0, L"BUTTON", L"검색 결과 표시 및 열기", BS_GROUPBOX, 28, 48, 488, 146, 0, st->fontBold);
            st->chkHidden      = add_ctrl(st, 1, 0, L"BUTTON", L"숨김 파일 및 폴더 검색 결과에 표시",
                                          BS_AUTOCHECKBOX | WS_TABSTOP, 44, 76, 440, 24, IDS_CHK_HIDDEN, st->fontReg);
            st->chkHighlight   = add_ctrl(st, 1, 0, L"BUTTON", L"검색 결과 파일명에서 일치하는 검색어 강조(하이라이트) 표시",
                                          BS_AUTOCHECKBOX | WS_TABSTOP, 44, 108, 440, 24, IDS_CHK_HIGHLIGHT, st->fontReg);
            st->chkSingleClick = add_ctrl(st, 1, 0, L"BUTTON", L"마우스 한 번 클릭으로 파일/폴더 열기 (해제 시 더블클릭)",
                                          BS_AUTOCHECKBOX | WS_TABSTOP, 44, 140, 440, 24, IDS_CHK_SINGLE_CLK, st->fontReg);

            add_ctrl(st, 1, 0, L"BUTTON", L"검색 기본 옵션 및 반응 속도", BS_GROUPBOX, 28, 206, 488, 154, 0, st->fontBold);
            st->chkDefVirt = add_ctrl(st, 1, 0, L"BUTTON", L"프로그램 시작 시 기본으로 '★ 가상드라이브만' 활성화",
                                      BS_AUTOCHECKBOX | WS_TABSTOP, 44, 232, 440, 22, IDS_CHK_DEF_VIRT, st->fontReg);
            st->chkDefPath = add_ctrl(st, 1, 0, L"BUTTON", L"프로그램 시작 시 기본으로 '전체 경로 검색' 활성화",
                                      BS_AUTOCHECKBOX | WS_TABSTOP, 44, 260, 440, 22, IDS_CHK_DEF_PATH, st->fontReg);
            st->chkDefCase = add_ctrl(st, 1, 0, L"BUTTON", L"프로그램 시작 시 기본으로 '대소문자 구분 (Aa)' 활성화",
                                      BS_AUTOCHECKBOX | WS_TABSTOP, 44, 288, 440, 22, IDS_CHK_DEF_CASE, st->fontReg);
            add_ctrl(st, 1, 0, L"STATIC", L"실시간 검색 입력 디바운스 지연 (ms, 0~300):", SS_LEFT, 44, 322, 265, 22, 0, st->fontReg);
            st->editDebounce = add_ctrl(st, 1, WS_EX_CLIENTEDGE, L"EDIT", L"20", ES_NUMBER | WS_TABSTOP,
                                        318, 318, 72, 24, IDS_EDIT_DEBOUNCE, st->fontReg);

            /* ---- TAB 2: Indexing & Virtual Drives ---- */
            add_ctrl(st, 2, 0, L"BUTTON", L"백그라운드 분산 인덱싱 및 가상 드라이브", BS_GROUPBOX, 28, 48, 488, 150, 0, st->fontBold);
            st->chkIdxVirt = add_ctrl(st, 2, 0, L"BUTTON", L"가상 드라이브 자동 감지 및 인덱싱 (Google Drive, NAVER WORKS, SUBST 등)",
                                      BS_AUTOCHECKBOX | WS_TABSTOP, 44, 76, 460, 24, IDS_CHK_IDX_VIRT, st->fontReg);
            st->chkWatcher = add_ctrl(st, 2, 0, L"BUTTON", L"실시간 파일 변경 감시 활성화 (새 파일 생성/삭제 즉시 반영)",
                                      BS_AUTOCHECKBOX | WS_TABSTOP, 44, 108, 460, 24, IDS_CHK_WATCHER, st->fontReg);
            add_ctrl(st, 2, 0, L"STATIC", L"드라이브당 백그라운드 워커 스레드:", SS_LEFT, 44, 148, 220, 22, 0, st->fontReg);
            st->cmbWorkers = add_ctrl(st, 2, 0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                      270, 144, 226, 180, IDS_CMB_WORKERS, st->fontReg);
            static const wchar_t *worker_labels[8] = {
                L"1 스레드 (최소 부하)",
                L"2 스레드 (저부하)",
                L"3 스레드 (권장 - 안정/속도 균형)",
                L"4 스레드 (표준)",
                L"5 스레드 (빠름)",
                L"6 스레드 (고속)",
                L"7 스레드 (초고속)",
                L"8 스레드 (최대 속도)"
            };
            for (int i = 0; i < 8; i++) {
                SendMessageW(st->cmbWorkers, CB_ADDSTRING, 0, (LPARAM)worker_labels[i]);
            }

            add_ctrl(st, 2, 0, L"BUTTON", L"인덱싱 제외 폴더 목록 (세미콜론 ; 으로 구분)", BS_GROUPBOX, 28, 210, 488, 150, 0, st->fontBold);
            st->editExcludes = add_ctrl(st, 2, WS_EX_CLIENTEDGE, L"EDIT", L"",
                                        ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP,
                                        44, 238, 456, 62, IDS_EDIT_EXCLUDES, st->fontReg);
            add_ctrl(st, 2, 0, L"BUTTON", L"제외 목록 기본값", BS_PUSHBUTTON | WS_TABSTOP,
                     44, 312, 128, 28, IDS_BTN_EXCL_DEF, st->fontSmall);
            add_ctrl(st, 2, 0, L"STATIC", L"※ 예: node_modules;.git;Temp 추가 시 재색인부터 제외됩니다.",
                     SS_LEFT, 182, 318, 320, 22, 0, st->fontSmall);

            /* ---- Bottom Action Buttons (Visible on All Tabs) ---- */
            HWND btnReset  = CreateWindowExW(0, L"BUTTON", L"기본값 복원", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                                             sdpi(st, 14), sdpi(st, 392), sdpi(st, 108), sdpi(st, 32), hwnd, (HMENU)IDS_BTN_RESET_ALL, st->hInst, NULL);
            HWND btnOk     = CreateWindowExW(0, L"BUTTON", L"확인", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP,
                                             sdpi(st, 260), sdpi(st, 392), sdpi(st, 86), sdpi(st, 32), hwnd, (HMENU)IDS_BTN_OK, st->hInst, NULL);
            HWND btnCancel = CreateWindowExW(0, L"BUTTON", L"취소", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                                             sdpi(st, 352), sdpi(st, 392), sdpi(st, 86), sdpi(st, 32), hwnd, (HMENU)IDS_BTN_CANCEL, st->hInst, NULL);
            HWND btnApply  = CreateWindowExW(0, L"BUTTON", L"적용", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                                             sdpi(st, 444), sdpi(st, 392), sdpi(st, 86), sdpi(st, 32), hwnd, (HMENU)IDS_BTN_APPLY, st->hInst, NULL);

            SendMessageW(btnReset,  WM_SETFONT, (WPARAM)st->fontReg, TRUE);
            SendMessageW(btnOk,     WM_SETFONT, (WPARAM)st->fontBold, TRUE);
            SendMessageW(btnCancel, WM_SETFONT, (WPARAM)st->fontReg, TRUE);
            SendMessageW(btnApply,  WM_SETFONT, (WPARAM)st->fontReg, TRUE);

            sync_controls_from_draft(st);
            show_active_tab(st, 0);
            return 0;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = (HDC)wParam;
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(24, 28, 36));
            return (LRESULT)st->brBg;
        }

        case WM_ERASEBKGND: {
            HDC hdc = (HDC)wParam;
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, st->brBg);
            return 1;
        }

        case WM_NOTIFY: {
            NMHDR *nm = (NMHDR *)lParam;
            if (nm && nm->idFrom == IDS_TAB_CTRL && nm->code == TCN_SELCHANGE) {
                int sel = TabCtrl_GetCurSel(st->hwndTab);
                if (sel >= 0 && sel <= 2) show_active_tab(st, sel);
                return 0;
            }
            break;
        }

        case WM_COMMAND: {
            UINT id = LOWORD(wParam);
            switch (id) {
                case IDS_CHK_HK_ENABLE: {
                    bool en = (SendMessageW(st->chkHkEnable, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    st->draft.hotkey_enabled = en;
                    EnableWindow(st->hkBox, en);
                    EnableWindow(st->btnHkDef, en);
                    EnableWindow(st->btnHkClear, en);
                    InvalidateRect(st->hkBox, NULL, FALSE);
                    return 0;
                }
                case IDS_BTN_HK_DEFAULT:
                    st->draft.hotkey_enabled = true;
                    st->draft.hotkey_mods    = MOD_CONTROL | MOD_SHIFT;
                    st->draft.hotkey_vk      = 'F';
                    sync_controls_from_draft(st);
                    return 0;

                case IDS_BTN_HK_CLEAR:
                    st->draft.hotkey_mods = 0;
                    st->draft.hotkey_vk   = 0;
                    InvalidateRect(st->hkBox, NULL, FALSE);
                    return 0;

                case IDS_BTN_EXCL_DEF:
                    wcsncpy(st->draft.exclude_dirs,
                            L"$Recycle.Bin;System Volume Information;$WinREAgent;Config.Msi;$SysReset",
                            SW_ARRAY_LEN(st->draft.exclude_dirs) - 1);
                    SetWindowTextW(st->editExcludes, st->draft.exclude_dirs);
                    return 0;

                case IDS_BTN_RESET_ALL:
                    if (MessageBoxW(hwnd, L"모든 환경설정을 기본값(단축키 Ctrl+Shift+F 포함)으로 복원하시겠습니까?",
                                    L"기본값 복원", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                        settings_set_defaults(&st->draft);
                        sync_controls_from_draft(st);
                    }
                    return 0;

                case IDS_BTN_APPLY:
                    commit_settings(st);
                    return 0;

                case IDS_BTN_OK:
                    if (commit_settings(st)) {
                        DestroyWindow(hwnd);
                    }
                    return 0;

                case IDS_BTN_CANCEL:
                    DestroyWindow(hwnd);
                    return 0;
            }
            break;
        }

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            st->closed = true;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool settings_ui_show(
    HWND               hwndParent,
    HINSTANCE          hInst,
    UINT               dpi,
    const AppSettings *current,
    SettingsApplyFn    apply_cb,
    void              *userdata
) {
    if (!current || g_sdlg != NULL) return false;

    static bool classes_reg = false;
    if (!classes_reg) {
        WNDCLASSEXW hkc;
        ZeroMemory(&hkc, sizeof(hkc));
        hkc.cbSize = sizeof(hkc);
        hkc.style = CS_HREDRAW | CS_VREDRAW;
        hkc.lpfnWndProc = hotkey_box_proc;
        hkc.hInstance = hInst;
        hkc.hCursor = LoadCursorW(NULL, IDC_IBEAM);
        hkc.lpszClassName = L"SuperFindHotkeyBox";
        RegisterClassExW(&hkc);

        WNDCLASSEXW wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = settings_wnd_proc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = L"SuperFindSettingsWndClass";
        RegisterClassExW(&wc);
        classes_reg = true;
    }

    SettingsDlgState st;
    ZeroMemory(&st, sizeof(st));
    st.hwndParent = hwndParent;
    st.hInst = hInst;
    st.dpi = dpi ? dpi : 96;
    st.orig = *current;
    st.draft = *current;
    st.apply_cb = apply_cb;
    st.userdata = userdata;
    st.brBg = CreateSolidBrush(RGB(246, 248, 252));

    st.fontReg   = CreateFontW(-sdpi(&st, 13), 0, 0, 0, FW_NORMAL,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    st.fontBold  = CreateFontW(-sdpi(&st, 13), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    st.fontSmall = CreateFontW(-sdpi(&st, 11), 0, 0, 0, FW_NORMAL,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");

    g_sdlg = &st;

    int dlg_w = sdpi(&st, 560);
    int dlg_h = sdpi(&st, 476);

    RECT rcP = { 200, 150, 1200, 850 };
    if (hwndParent) GetWindowRect(hwndParent, &rcP);
    int px = rcP.left + ((rcP.right - rcP.left) - dlg_w) / 2;
    int py = rcP.top  + ((rcP.bottom - rcP.top) - dlg_h) / 2;
    if (px < 20) px = 20;
    if (py < 20) py = 20;

    if (hwndParent) EnableWindow(hwndParent, FALSE);

    DWORD dlg_ex_style = WS_EX_DLGMODALFRAME;
    if (hwndParent && (GetWindowLongPtrW(hwndParent, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
        dlg_ex_style |= WS_EX_TOPMOST;
    }

    HWND hwndDlg = CreateWindowExW(
        dlg_ex_style,
        L"SuperFindSettingsWndClass",
        L"SuperFind 환경설정",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
        px, py, dlg_w, dlg_h,
        hwndParent, NULL, hInst, NULL
    );

    if (hwndDlg) {
        ShowWindow(hwndDlg, SW_SHOW);
        UpdateWindow(hwndDlg);

        MSG msg;
        while (!st.closed && GetMessageW(&msg, NULL, 0, 0) > 0) {
            /* Let SuperFindHotkeyBox capture raw keys when focused; otherwise handle Esc/Dialog nav */
            if (GetFocus() == st.hkBox) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                continue;
            }
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
                DestroyWindow(hwndDlg);
                continue;
            }
            if (!IsDialogMessageW(hwndDlg, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }

    if (hwndParent) {
        EnableWindow(hwndParent, TRUE);
        SetForegroundWindow(hwndParent);
    }

    DeleteObject(st.fontReg);
    DeleteObject(st.fontBold);
    DeleteObject(st.fontSmall);
    DeleteObject(st.brBg);
    g_sdlg = NULL;

    return st.applied_any;
}

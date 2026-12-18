#include "setup_common.h"
#include "payload_fmt.h"
#include <stdio.h>

#define IDC_EDIT_DIR        5001
#define IDC_BTN_BROWSE      5002
#define IDC_CHK_STARTMENU   5003
#define IDC_CHK_DESKTOP     5004
#define IDC_CHK_ADDPATH     5005
#define IDC_CHK_AUTOSTART   5006
#define IDC_CHK_LAUNCH      5007
#define IDC_PROGRESS        5008
#define IDC_LBL_STATUS      5009
#define IDC_BTN_INSTALL     5010
#define IDC_BTN_CANCEL      5011

typedef struct InstallOpts {
    wchar_t install_dir[MAX_PATH];
    bool    create_start_menu;
    bool    create_desktop;
    bool    add_to_path;
    bool    enable_autostart;
    bool    launch_after;
    bool    launch_in_tray;
    bool    silent;
} InstallOpts;

typedef struct SetupUi {
    HWND        hwnd;
    HINSTANCE   hInst;
    UINT        dpi;
    HFONT       fontTitle;
    HFONT       fontSub;
    HFONT       fontBold;
    HFONT       fontReg;
    HFONT       fontSmall;
    HBRUSH      brBg;
    HICON       hIcon;

    HWND        editDir;
    HWND        btnBrowse;
    HWND        chkStartMenu;
    HWND        chkDesktop;
    HWND        chkAddPath;
    HWND        chkAutostart;
    HWND        chkLaunch;
    HWND        progress;
    HWND        lblStatus;
    HWND        btnInstall;
    HWND        btnCancel;

    InstallOpts opts;
    bool        installed;
    wchar_t     installedExe[MAX_PATH];
} SetupUi;

static SetupUi g_su;

static inline int sdpi(int px) {
    return MulDiv(px, (int)(g_su.dpi ? g_su.dpi : 96), 96);
}

static void ui_set_progress(int pct, const wchar_t *text) {
    if (g_su.progress) SendMessageW(g_su.progress, PBM_SETPOS, (WPARAM)pct, 0);
    if (g_su.lblStatus && text) SetWindowTextW(g_su.lblStatus, text);
    if (g_su.hwnd) UpdateWindow(g_su.hwnd);
}

static bool write_reg_sz(HKEY hKey, const wchar_t *name, const wchar_t *val) {
    DWORD bytes = (DWORD)((wcslen(val) + 1) * sizeof(wchar_t));
    return RegSetValueExW(hKey, name, 0, REG_SZ, (const BYTE *)val, bytes) == ERROR_SUCCESS;
}

static bool write_reg_dw(HKEY hKey, const wchar_t *name, DWORD val) {
    return RegSetValueExW(hKey, name, 0, REG_DWORD, (const BYTE *)&val, sizeof(val)) == ERROR_SUCCESS;
}

static bool register_uninstall_entry(const wchar_t *install_dir, uint32_t total_raw_bytes) {
    HKEY hKey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, SW_UNINSTALL_REG_KEY, 0, NULL, 0,
                        KEY_SET_VALUE, NULL, &hKey, NULL) != ERROR_SUCCESS) {
        return false;
    }

    wchar_t exe_icon[MAX_PATH + 32];
    wchar_t uninst_cmd[MAX_PATH + 32];
    wchar_t quiet_cmd[MAX_PATH + 48];
    _snwprintf(exe_icon, SW_ARRAY_LEN(exe_icon), L"%s\\SearchWin.exe,0", install_dir);
    _snwprintf(uninst_cmd, SW_ARRAY_LEN(uninst_cmd), L"\"%s\\Uninstall.exe\"", install_dir);
    _snwprintf(quiet_cmd, SW_ARRAY_LEN(quiet_cmd), L"\"%s\\Uninstall.exe\" /S", install_dir);

    DWORD est_kb = (total_raw_bytes + 1023u) / 1024u;
    if (est_kb == 0) est_kb = 1;

    write_reg_sz(hKey, L"DisplayName",          SW_APP_DISPLAY_W);
    write_reg_sz(hKey, L"DisplayVersion",       SW_APP_VERSION_W);
    write_reg_sz(hKey, L"Publisher",            SW_APP_PUBLISHER_W);
    write_reg_sz(hKey, L"DisplayIcon",          exe_icon);
    write_reg_sz(hKey, L"InstallLocation",      install_dir);
    write_reg_sz(hKey, L"UninstallString",      uninst_cmd);
    write_reg_sz(hKey, L"QuietUninstallString", quiet_cmd);
    write_reg_dw(hKey, L"EstimatedSize",        est_kb);
    write_reg_dw(hKey, L"NoModify",             1);
    write_reg_dw(hKey, L"NoRepair",             1);

    RegCloseKey(hKey);
    return true;
}

static bool perform_install(const InstallOpts *opts, wchar_t *err_msg, size_t err_cap) {
    err_msg[0] = L'\0';

    if (!opts->install_dir[0]) {
        wcsncpy(err_msg, L"설치 경로가 비어 있습니다.", err_cap - 1);
        return false;
    }

    wchar_t dir[MAX_PATH];
    wcsncpy(dir, opts->install_dir, SW_ARRAY_LEN(dir) - 1);
    dir[SW_ARRAY_LEN(dir) - 1] = L'\0';
    sw_trim_trailing_slash(dir);

    /* 1. Load embedded compressed payload from RCDATA resource */
    ui_set_progress(10, L"설치 패키지 무결성 확인 중...");
    HRSRC hRes = FindResourceW(NULL, MAKEINTRESOURCEW(IDR_SETUP_PAYLOAD), RT_RCDATA);
    if (!hRes) {
        wcsncpy(err_msg, L"설치 패키지 리소스를 찾을 수 없습니다.", err_cap - 1);
        return false;
    }
    DWORD res_size = SizeofResource(NULL, hRes);
    HGLOBAL hMem = LoadResource(NULL, hRes);
    const uint8_t *res_data = hMem ? (const uint8_t *)LockResource(hMem) : NULL;
    if (!res_data || res_size < sizeof(SwPkgHeader)) {
        wcsncpy(err_msg, L"설치 패키지 데이터가 손상되었습니다.", err_cap - 1);
        return false;
    }

    const SwPkgHeader *hdr = (const SwPkgHeader *)res_data;
    if (hdr->magic != SWPKG_MAGIC || hdr->version != SWPKG_VERSION ||
        hdr->file_count == 0 || hdr->file_count > SWPKG_MAX_FILES ||
        sizeof(SwPkgHeader) + hdr->compressed_size > res_size) {
        wcsncpy(err_msg, L"설치 패키지 헤더 형식이 올바르지 않습니다.", err_cap - 1);
        return false;
    }

    const uint8_t *comp_ptr = res_data + sizeof(SwPkgHeader);
    if (swpkg_crc32(comp_ptr, hdr->compressed_size) != hdr->compressed_crc32) {
        wcsncpy(err_msg, L"설치 파일 무결성 검사(CRC32)에 실패했습니다.", err_cap - 1);
        return false;
    }

    /* 2. Stop any previously running SearchWin instance cleanly */
    ui_set_progress(25, L"실행 중인 SearchWin 종료 확인 중...");
    sw_stop_running_searchwin();

    /* 3. Create target installation directory */
    ui_set_progress(35, L"설치 폴더 생성 중...");
    int dir_rc = SHCreateDirectoryExW(NULL, dir, NULL);
    if (dir_rc != ERROR_SUCCESS && dir_rc != ERROR_ALREADY_EXISTS && dir_rc != ERROR_FILE_EXISTS) {
        _snwprintf(err_msg, err_cap,
                   L"설치 폴더를 생성할 수 없습니다:\n%s\n\n권한이 필요한 경로(예: Program Files)라면 사용자 폴더를 선택하거나 관리자 권한으로 실행하세요.",
                   dir);
        return false;
    }

    /* 4. Decompress LZMS payload in memory */
    ui_set_progress(50, L"압축 파일 해제 중 (LZMS)...");
    DECOMPRESSOR_HANDLE hDec = NULL;
    if (!CreateDecompressor(hdr->algorithm, NULL, &hDec)) {
        wcsncpy(err_msg, L"Windows 압축 해제 엔진(LZMS)을 초기화할 수 없습니다.", err_cap - 1);
        return false;
    }

    uint8_t *raw_buf = (uint8_t *)malloc((size_t)hdr->total_raw_size + 1u);
    if (!raw_buf) {
        CloseDecompressor(hDec);
        wcsncpy(err_msg, L"메모리가 부족합니다.", err_cap - 1);
        return false;
    }

    SIZE_T raw_actual = 0;
    BOOL dec_ok = Decompress(hDec, comp_ptr, hdr->compressed_size, raw_buf, hdr->total_raw_size, &raw_actual);
    CloseDecompressor(hDec);
    if (!dec_ok || raw_actual != hdr->total_raw_size) {
        free(raw_buf);
        wcsncpy(err_msg, L"설치 파일 압축 해제 중 오류가 발생했습니다.", err_cap - 1);
        return false;
    }

    /* 5. Extract all files with per-file CRC32 verification */
    for (uint32_t i = 0; i < hdr->file_count; i++) {
        const SwPkgFileEntry *fe = &hdr->files[i];
        if ((uint64_t)fe->raw_offset + (uint64_t)fe->raw_size > hdr->total_raw_size) {
            free(raw_buf);
            wcsncpy(err_msg, L"패키지 오프셋이 유효하지 않습니다.", err_cap - 1);
            return false;
        }
        const uint8_t *fdata = raw_buf + fe->raw_offset;
        if (swpkg_crc32(fdata, fe->raw_size) != fe->crc32) {
            free(raw_buf);
            _snwprintf(err_msg, err_cap, L"파일 무결성 오류: %s", fe->rel_path);
            return false;
        }

        wchar_t dst_path[MAX_PATH + 64];
        _snwprintf(dst_path, SW_ARRAY_LEN(dst_path), L"%s\\%s", dir, fe->rel_path);

        wchar_t st_msg[256];
        _snwprintf(st_msg, SW_ARRAY_LEN(st_msg), L"파일 복사 중: %s", fe->rel_path);
        ui_set_progress(55 + (int)((i + 1) * 25 / hdr->file_count), st_msg);

        FILE *fp = _wfopen(dst_path, L"wb");
        if (!fp) {
            free(raw_buf);
            _snwprintf(err_msg, err_cap,
                       L"파일을 쓸 수 없습니다:\n%s\n\n파일이 사용 중이거나 쓰기 권한이 없습니다.",
                       dst_path);
            return false;
        }
        bool w_ok = (fe->raw_size == 0) || (fwrite(fdata, 1, fe->raw_size, fp) == fe->raw_size);
        fclose(fp);
        if (!w_ok) {
            free(raw_buf);
            _snwprintf(err_msg, err_cap, L"디스크 쓰기 실패: %s", dst_path);
            return false;
        }
    }
    free(raw_buf);

    wchar_t exe_path[MAX_PATH + 32];
    wchar_t uninst_path[MAX_PATH + 32];
    _snwprintf(exe_path, SW_ARRAY_LEN(exe_path), L"%s\\SearchWin.exe", dir);
    _snwprintf(uninst_path, SW_ARRAY_LEN(uninst_path), L"%s\\Uninstall.exe", dir);

    /* 6. Shortcuts, PATH, Auto-start, Add/Remove Programs */
    ui_set_progress(86, L"바로가기 및 시스템 설정 등록 중...");

    if (opts->create_start_menu) {
        wchar_t sm_dir[MAX_PATH] = {0};
        if (sw_get_start_menu_dir(sm_dir, SW_ARRAY_LEN(sm_dir))) {
            SHCreateDirectoryExW(NULL, sm_dir, NULL);
            wchar_t lnk_app[MAX_PATH + 32];
            wchar_t lnk_un[MAX_PATH + 32];
            _snwprintf(lnk_app, SW_ARRAY_LEN(lnk_app), L"%s\\SearchWin.lnk", sm_dir);
            _snwprintf(lnk_un,  SW_ARRAY_LEN(lnk_un),  L"%s\\SearchWin 제거.lnk", sm_dir);
            sw_create_shortcut(exe_path, L"--show", dir, lnk_app,
                               L"SearchWin — 초고속 파일 & 가상드라이브 검색", exe_path);
            sw_create_shortcut(uninst_path, NULL, dir, lnk_un,
                               L"SearchWin 제거", uninst_path);
        }
    }

    if (opts->create_desktop) {
        wchar_t desk_lnk[MAX_PATH] = {0};
        if (sw_get_desktop_shortcut_path(desk_lnk, SW_ARRAY_LEN(desk_lnk))) {
            sw_create_shortcut(exe_path, L"--show", dir, desk_lnk,
                               L"SearchWin — 초고속 파일 & 가상드라이브 검색", exe_path);
        }
    }

    if (opts->add_to_path) {
        sw_modify_user_path(dir, true);
    }

    if (opts->enable_autostart) {
        sw_set_autostart_reg(exe_path, true);
    }

    register_uninstall_entry(dir, hdr->total_raw_size);

    ui_set_progress(100, L"설치가 완료되었습니다! 언제 어디서나 Ctrl+Shift+F 로 바로 검색할 수 있습니다.");
    wcsncpy(g_su.installedExe, exe_path, SW_ARRAY_LEN(g_su.installedExe) - 1);
    g_su.installed = true;
    return true;
}

static void launch_installed_searchwin(const wchar_t *exe_path, bool in_tray) {
    if (!exe_path || !exe_path[0]) return;
    wchar_t dir[MAX_PATH];
    wcsncpy(dir, exe_path, SW_ARRAY_LEN(dir) - 1);
    dir[SW_ARRAY_LEN(dir) - 1] = L'\0';
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (slash) *slash = L'\0';

    ShellExecuteW(NULL, L"open", exe_path, in_tray ? L"--tray" : L"--show", dir, SW_SHOWNORMAL);
}

static void parse_cmdline(const wchar_t *cmd, InstallOpts *opts) {
    ZeroMemory(opts, sizeof(*opts));
    sw_get_default_install_dir(opts->install_dir, SW_ARRAY_LEN(opts->install_dir));
    opts->create_start_menu = true;
    opts->create_desktop    = true;
    opts->add_to_path       = true;
    opts->enable_autostart  = true;
    opts->launch_after      = true;
    opts->launch_in_tray    = false;
    opts->silent            = false;

    if (!cmd || !cmd[0]) return;

    if (sw_wcs_has_flag(cmd, L"/S") || sw_wcs_has_flag(cmd, L"/SILENT")) opts->silent = true;
    if (sw_wcs_has_flag(cmd, L"/NOSTART"))   opts->launch_after   = false;
    if (sw_wcs_has_flag(cmd, L"/NODESKTOP")) opts->create_desktop = false;
    if (sw_wcs_has_flag(cmd, L"/NOPATH"))    opts->add_to_path    = false;
    if (sw_wcs_has_flag(cmd, L"/TRAY"))      opts->launch_in_tray = true;

    /* Parse /D=<path> or /D="<path with spaces>" */
    for (const wchar_t *p = cmd; *p; p++) {
        if ((p == cmd || p[-1] == L' ' || p[-1] == L'\t') &&
            (p[0] == L'/' && (p[1] == L'D' || p[1] == L'd') && p[2] == L'=')) {
            const wchar_t *val = p + 3;
            wchar_t tmp[MAX_PATH] = {0};
            size_t len = 0;
            if (*val == L'"') {
                val++;
                while (*val && *val != L'"' && len < MAX_PATH - 1) tmp[len++] = *val++;
            } else {
                while (*val && *val != L' ' && *val != L'\t' && len < MAX_PATH - 1) tmp[len++] = *val++;
            }
            if (len > 0) {
                tmp[len] = L'\0';
                sw_trim_trailing_slash(tmp);
                wcsncpy(opts->install_dir, tmp, SW_ARRAY_LEN(opts->install_dir) - 1);
            }
            break;
        }
    }
}

static LRESULT CALLBACK setup_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_su.hwnd = hwnd;
            DWORD pref = 2;
            DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref));

            HWND grpPath = CreateWindowExW(0, L"BUTTON", L"설치 경로", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                                           sdpi(20), sdpi(90), sdpi(504), sdpi(66), hwnd, NULL, g_su.hInst, NULL);
            SendMessageW(grpPath, WM_SETFONT, (WPARAM)g_su.fontBold, TRUE);

            g_su.editDir = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", g_su.opts.install_dir,
                                           WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP,
                                           sdpi(34), sdpi(114), sdpi(382), sdpi(28), hwnd, (HMENU)IDC_EDIT_DIR, g_su.hInst, NULL);
            SendMessageW(g_su.editDir, WM_SETFONT, (WPARAM)g_su.fontReg, TRUE);

            g_su.btnBrowse = CreateWindowExW(0, L"BUTTON", L"찾아보기...", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                                             sdpi(424), sdpi(114), sdpi(86), sdpi(28), hwnd, (HMENU)IDC_BTN_BROWSE, g_su.hInst, NULL);
            SendMessageW(g_su.btnBrowse, WM_SETFONT, (WPARAM)g_su.fontSmall, TRUE);

            HWND grpOpt = CreateWindowExW(0, L"BUTTON", L"설치 옵션", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                                          sdpi(20), sdpi(166), sdpi(504), sdpi(164), hwnd, NULL, g_su.hInst, NULL);
            SendMessageW(grpOpt, WM_SETFONT, (WPARAM)g_su.fontBold, TRUE);

            g_su.chkStartMenu = CreateWindowExW(0, L"BUTTON", L"시작 메뉴에 SearchWin 바로가기 만들기",
                                                WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP,
                                                sdpi(36), sdpi(190), sdpi(470), sdpi(24), hwnd, (HMENU)IDC_CHK_STARTMENU, g_su.hInst, NULL);
            g_su.chkDesktop   = CreateWindowExW(0, L"BUTTON", L"바탕화면에 SearchWin 바로가기 만들기",
                                                WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP,
                                                sdpi(36), sdpi(216), sdpi(470), sdpi(24), hwnd, (HMENU)IDC_CHK_DESKTOP, g_su.hInst, NULL);
            g_su.chkAddPath   = CreateWindowExW(0, L"BUTTON", L"CLI 검색 도구(sw.exe)를 사용자 PATH 환경변수에 추가",
                                                WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP,
                                                sdpi(36), sdpi(242), sdpi(470), sdpi(24), hwnd, (HMENU)IDC_CHK_ADDPATH, g_su.hInst, NULL);
            g_su.chkAutostart = CreateWindowExW(0, L"BUTTON", L"Windows 시작 시 자동 실행 (트레이 최소화 · 호출 키: Ctrl+Shift+F)",
                                                WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP,
                                                sdpi(36), sdpi(268), sdpi(470), sdpi(24), hwnd, (HMENU)IDC_CHK_AUTOSTART, g_su.hInst, NULL);
            g_su.chkLaunch    = CreateWindowExW(0, L"BUTTON", L"설치 완료 후 SearchWin 바로 실행",
                                                WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP,
                                                sdpi(36), sdpi(294), sdpi(470), sdpi(24), hwnd, (HMENU)IDC_CHK_LAUNCH, g_su.hInst, NULL);

            SendMessageW(g_su.chkStartMenu, WM_SETFONT, (WPARAM)g_su.fontReg, TRUE);
            SendMessageW(g_su.chkDesktop,   WM_SETFONT, (WPARAM)g_su.fontReg, TRUE);
            SendMessageW(g_su.chkAddPath,   WM_SETFONT, (WPARAM)g_su.fontReg, TRUE);
            SendMessageW(g_su.chkAutostart, WM_SETFONT, (WPARAM)g_su.fontReg, TRUE);
            SendMessageW(g_su.chkLaunch,    WM_SETFONT, (WPARAM)g_su.fontReg, TRUE);

            SendMessageW(g_su.chkStartMenu, BM_SETCHECK, g_su.opts.create_start_menu ? BST_CHECKED : BST_UNCHECKED, 0);
            SendMessageW(g_su.chkDesktop,   BM_SETCHECK, g_su.opts.create_desktop    ? BST_CHECKED : BST_UNCHECKED, 0);
            SendMessageW(g_su.chkAddPath,   BM_SETCHECK, g_su.opts.add_to_path       ? BST_CHECKED : BST_UNCHECKED, 0);
            SendMessageW(g_su.chkAutostart, BM_SETCHECK, g_su.opts.enable_autostart  ? BST_CHECKED : BST_UNCHECKED, 0);
            SendMessageW(g_su.chkLaunch,    BM_SETCHECK, g_su.opts.launch_after      ? BST_CHECKED : BST_UNCHECKED, 0);

            g_su.progress = CreateWindowExW(0, PROGRESS_CLASSW, NULL, WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                                            sdpi(20), sdpi(342), sdpi(504), sdpi(16), hwnd, (HMENU)IDC_PROGRESS, g_su.hInst, NULL);
            SendMessageW(g_su.progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

            g_su.lblStatus = CreateWindowExW(0, L"STATIC",
                                             L"설치 준비 완료 — Pure C 네이티브 바이너리 (설치 용량 약 700 KB, 별도 런타임 불필요)",
                                             WS_CHILD | WS_VISIBLE | SS_LEFT,
                                             sdpi(20), sdpi(364), sdpi(504), sdpi(20), hwnd, (HMENU)IDC_LBL_STATUS, g_su.hInst, NULL);
            SendMessageW(g_su.lblStatus, WM_SETFONT, (WPARAM)g_su.fontSmall, TRUE);

            g_su.btnInstall = CreateWindowExW(0, L"BUTTON", L"지금 설치", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP,
                                              sdpi(316), sdpi(396), sdpi(112), sdpi(34), hwnd, (HMENU)IDC_BTN_INSTALL, g_su.hInst, NULL);
            g_su.btnCancel  = CreateWindowExW(0, L"BUTTON", L"취소", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                                              sdpi(436), sdpi(396), sdpi(88), sdpi(34), hwnd, (HMENU)IDC_BTN_CANCEL, g_su.hInst, NULL);
            SendMessageW(g_su.btnInstall, WM_SETFONT, (WPARAM)g_su.fontBold, TRUE);
            SendMessageW(g_su.btnCancel,  WM_SETFONT, (WPARAM)g_su.fontReg, TRUE);
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);

            RECT rcHead = { 0, 0, rc.right, sdpi(76) };
            HBRUSH brHead = CreateSolidBrush(RGB(255, 255, 255));
            FillRect(hdc, &rcHead, brHead);
            DeleteObject(brHead);

            HPEN pen = CreatePen(PS_SOLID, 1, RGB(222, 227, 236));
            HGDIOBJ oldP = SelectObject(hdc, pen);
            MoveToEx(hdc, 0, sdpi(76), NULL);
            LineTo(hdc, rc.right, sdpi(76));
            SelectObject(hdc, oldP);
            DeleteObject(pen);

            if (g_su.hIcon) {
                DrawIconEx(hdc, sdpi(22), sdpi(18), g_su.hIcon, sdpi(40), sdpi(40), 0, NULL, DI_NORMAL);
            }

            SetBkMode(hdc, TRANSPARENT);
            HGDIOBJ oldF = SelectObject(hdc, g_su.fontTitle);
            SetTextColor(hdc, RGB(15, 92, 192));
            RECT rt = { sdpi(74), sdpi(14), rc.right - sdpi(20), sdpi(44) };
            DrawTextW(hdc, L"SearchWin v" SW_APP_VERSION_W L" 설치 (x64)", -1, &rt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            SelectObject(hdc, g_su.fontSub);
            SetTextColor(hdc, RGB(88, 96, 112));
            RECT rs = { sdpi(74), sdpi(44), rc.right - sdpi(20), sdpi(64) };
            DrawTextW(hdc, L"로컬 NTFS + 가상드라이브(Google Drive, NAVER WORKS 등) 초고속 파일 검색", -1, &rs, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            SelectObject(hdc, oldF);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_ERASEBKGND: {
            HDC hdc = (HDC)wParam;
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, g_su.brBg);
            return 1;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = (HDC)wParam;
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(24, 28, 36));
            return (LRESULT)g_su.brBg;
        }

        case WM_COMMAND: {
            UINT id = LOWORD(wParam);
            if (id == IDC_BTN_BROWSE) {
                BROWSEINFOW bi;
                ZeroMemory(&bi, sizeof(bi));
                bi.hwndOwner = hwnd;
                bi.lpszTitle = L"SearchWin을 설치할 폴더를 선택하세요:";
                bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;
                PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
                if (pidl) {
                    wchar_t picked[MAX_PATH] = {0};
                    if (SHGetPathFromIDListW(pidl, picked) && picked[0]) {
                        sw_trim_trailing_slash(picked);
                        /* Append \SearchWin if user picked a parent folder like C:\Tools */
                        const wchar_t *tail = wcsrchr(picked, L'\\');
                        if (!tail || _wcsicmp(tail + 1, L"SearchWin") != 0) {
                            wchar_t with_sub[MAX_PATH];
                            _snwprintf(with_sub, SW_ARRAY_LEN(with_sub), L"%s\\SearchWin", picked);
                            SetWindowTextW(g_su.editDir, with_sub);
                        } else {
                            SetWindowTextW(g_su.editDir, picked);
                        }
                    }
                    CoTaskMemFree(pidl);
                }
                return 0;
            }

            if (id == IDC_BTN_INSTALL) {
                if (g_su.installed) {
                    DestroyWindow(hwnd);
                    return 0;
                }

                GetWindowTextW(g_su.editDir, g_su.opts.install_dir, SW_ARRAY_LEN(g_su.opts.install_dir));
                g_su.opts.create_start_menu = (SendMessageW(g_su.chkStartMenu, BM_GETCHECK, 0, 0) == BST_CHECKED);
                g_su.opts.create_desktop    = (SendMessageW(g_su.chkDesktop,   BM_GETCHECK, 0, 0) == BST_CHECKED);
                g_su.opts.add_to_path       = (SendMessageW(g_su.chkAddPath,   BM_GETCHECK, 0, 0) == BST_CHECKED);
                g_su.opts.enable_autostart  = (SendMessageW(g_su.chkAutostart, BM_GETCHECK, 0, 0) == BST_CHECKED);
                g_su.opts.launch_after      = (SendMessageW(g_su.chkLaunch,    BM_GETCHECK, 0, 0) == BST_CHECKED);

                EnableWindow(g_su.btnInstall, FALSE);
                EnableWindow(g_su.btnCancel,  FALSE);
                EnableWindow(g_su.editDir,    FALSE);
                EnableWindow(g_su.btnBrowse,  FALSE);

                wchar_t err[512] = {0};
                if (perform_install(&g_su.opts, err, SW_ARRAY_LEN(err))) {
                    SetWindowTextW(g_su.btnInstall, L"완료");
                    EnableWindow(g_su.btnInstall, TRUE);
                    ShowWindow(g_su.btnCancel, SW_HIDE);
                    SetFocus(g_su.btnInstall);
                } else {
                    ui_set_progress(0, L"설치에 실패했습니다. 오류 내용을 확인해 주세요.");
                    MessageBoxW(hwnd, err[0] ? err : L"설치 중 알 수 없는 오류가 발생했습니다.",
                                L"SearchWin 설치 오류", MB_ICONERROR);
                    EnableWindow(g_su.btnInstall, TRUE);
                    EnableWindow(g_su.btnCancel,  TRUE);
                    EnableWindow(g_su.editDir,    TRUE);
                    EnableWindow(g_su.btnBrowse,  TRUE);
                }
                return 0;
            }

            if (id == IDC_BTN_CANCEL) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;
    (void)nCmdShow;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    ZeroMemory(&g_su, sizeof(g_su));
    g_su.hInst = hInstance;
    parse_cmdline(lpCmdLine, &g_su.opts);

    if (g_su.opts.silent) {
        wchar_t err[512] = {0};
        bool ok = perform_install(&g_su.opts, err, SW_ARRAY_LEN(err));
        if (ok && g_su.opts.launch_after) {
            launch_installed_searchwin(g_su.installedExe, g_su.opts.launch_in_tray);
        }
        CoUninitialize();
        return ok ? 0 : 1;
    }

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    HDC hdc = GetDC(NULL);
    g_su.dpi = (UINT)GetDeviceCaps(hdc, LOGPIXELSX);
    ReleaseDC(NULL, hdc);

    g_su.hIcon     = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_SETUP_ICON));
    g_su.brBg      = CreateSolidBrush(RGB(246, 248, 252));
    g_su.fontTitle = CreateFontW(-sdpi(19), 0, 0, 0, FW_BOLD,     FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    g_su.fontSub   = CreateFontW(-sdpi(12), 0, 0, 0, FW_NORMAL,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    g_su.fontBold  = CreateFontW(-sdpi(13), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    g_su.fontReg   = CreateFontW(-sdpi(13), 0, 0, 0, FW_NORMAL,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    g_su.fontSmall = CreateFontW(-sdpi(11), 0, 0, 0, FW_NORMAL,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = setup_wnd_proc;
    wc.hInstance = hInstance;
    wc.hIcon = g_su.hIcon;
    wc.hIconSm = g_su.hIcon;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = L"SearchWinSetupWnd";
    RegisterClassExW(&wc);

    int w = sdpi(560);
    int h = sdpi(482);
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;

    HWND hwnd = CreateWindowExW(
        0, L"SearchWinSetupWnd", L"SearchWin v" SW_APP_VERSION_W L" 설치",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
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

    if (g_su.installed && g_su.opts.launch_after) {
        launch_installed_searchwin(g_su.installedExe, g_su.opts.launch_in_tray);
    }

    DeleteObject(g_su.fontTitle);
    DeleteObject(g_su.fontSub);
    DeleteObject(g_su.fontBold);
    DeleteObject(g_su.fontReg);
    DeleteObject(g_su.fontSmall);
    DeleteObject(g_su.brBg);
    CoUninitialize();
    return 0;
}

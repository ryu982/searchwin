#ifndef SUPERFIND_SETUP_COMMON_H
#define SUPERFIND_SETUP_COMMON_H

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <wchar.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>

#define SW_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define SW_IDM_TRAY_EXIT 2104

#define SW_RUN_REG_KEY       L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define SW_RUN_REG_VAL       L"SuperFind"
#define SW_UNINSTALL_REG_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\SuperFind"
#define SW_ENV_REG_KEY       L"Environment"

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

static inline void sw_trim_trailing_slash(wchar_t *path) {
    size_t len = wcslen(path);
    while (len > 3 && (path[len - 1] == L'\\' || path[len - 1] == L'/')) {
        path[--len] = L'\0';
    }
}

static inline bool sw_get_default_install_dir(wchar_t *out, size_t cap) {
    wchar_t local_app[MAX_PATH] = {0};
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, local_app)) && local_app[0]) {
        _snwprintf(out, cap, L"%s\\Programs\\SuperFind", local_app);
        out[cap - 1] = L'\0';
        return true;
    }
    wcsncpy(out, L"C:\\SuperFind", cap - 1);
    out[cap - 1] = L'\0';
    return true;
}

static inline bool sw_get_start_menu_dir(wchar_t *out, size_t cap) {
    wchar_t programs[MAX_PATH] = {0};
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, programs)) && programs[0]) {
        _snwprintf(out, cap, L"%s\\SuperFind", programs);
        out[cap - 1] = L'\0';
        return true;
    }
    return false;
}

static inline bool sw_get_desktop_shortcut_path(wchar_t *out, size_t cap) {
    wchar_t desk[MAX_PATH] = {0};
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desk)) && desk[0]) {
        _snwprintf(out, cap, L"%s\\SuperFind.lnk", desk);
        out[cap - 1] = L'\0';
        return true;
    }
    return false;
}

static inline bool sw_stop_running_superfind(void) {
    static const wchar_t *const classes[] = { L"SuperFindMainWndClass", L"SearchWinMainWndClass" };
    for (int attempt = 0; attempt < 3; attempt++) {
        HWND hwnd = NULL;
        for (size_t c = 0; c < SW_ARRAY_LEN(classes); c++) {
            hwnd = FindWindowW(classes[c], NULL);
            if (hwnd) break;
        }
        if (!hwnd) return true;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        HANDLE hProc = pid ? OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid) : NULL;

        PostMessageW(hwnd, WM_COMMAND, MAKEWPARAM(SW_IDM_TRAY_EXIT, 0), 0);
        if (hProc) {
            if (WaitForSingleObject(hProc, 2500) == WAIT_TIMEOUT) {
                TerminateProcess(hProc, 0);
                WaitForSingleObject(hProc, 1500);
            }
            CloseHandle(hProc);
        } else {
            Sleep(350);
        }
        Sleep(80);
    }
    return FindWindowW(L"SuperFindMainWndClass", NULL) == NULL;
}

static inline bool sw_create_shortcut(
    const wchar_t *target_exe,
    const wchar_t *args,
    const wchar_t *work_dir,
    const wchar_t *lnk_path,
    const wchar_t *desc,
    const wchar_t *icon_path
) {
    IShellLinkW *psl = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IShellLinkW, (void **)&psl);
    if (FAILED(hr) || !psl) return false;

    psl->lpVtbl->SetPath(psl, target_exe);
    if (args && args[0])     psl->lpVtbl->SetArguments(psl, args);
    if (work_dir && work_dir[0]) psl->lpVtbl->SetWorkingDirectory(psl, work_dir);
    if (desc && desc[0])     psl->lpVtbl->SetDescription(psl, desc);
    if (icon_path && icon_path[0]) psl->lpVtbl->SetIconLocation(psl, icon_path, 0);

    IPersistFile *ppf = NULL;
    hr = psl->lpVtbl->QueryInterface(psl, &IID_IPersistFile, (void **)&ppf);
    bool ok = false;
    if (SUCCEEDED(hr) && ppf) {
        hr = ppf->lpVtbl->Save(ppf, lnk_path, TRUE);
        ok = SUCCEEDED(hr);
        ppf->lpVtbl->Release(ppf);
    }
    psl->lpVtbl->Release(psl);
    return ok;
}

static inline bool sw_set_autostart_reg(const wchar_t *exe_path, bool enable) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, SW_RUN_REG_KEY, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS st;
    if (enable && exe_path && exe_path[0]) {
        wchar_t cmd[MAX_PATH + 32];
        _snwprintf(cmd, SW_ARRAY_LEN(cmd), L"\"%s\" --tray", exe_path);
        DWORD bytes = (DWORD)((wcslen(cmd) + 1) * sizeof(wchar_t));
        st = RegSetValueExW(hKey, SW_RUN_REG_VAL, 0, REG_SZ, (const BYTE *)cmd, bytes);
    } else {
        st = RegDeleteValueW(hKey, SW_RUN_REG_VAL);
        if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    }
    RegCloseKey(hKey);
    return st == ERROR_SUCCESS;
}

static inline bool sw_modify_user_path(const wchar_t *dir_in, bool add) {
    if (!dir_in || !dir_in[0]) return false;

    wchar_t norm_dir[MAX_PATH];
    wcsncpy(norm_dir, dir_in, SW_ARRAY_LEN(norm_dir) - 1);
    norm_dir[SW_ARRAY_LEN(norm_dir) - 1] = L'\0';
    sw_trim_trailing_slash(norm_dir);

    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, SW_ENV_REG_KEY, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }

    DWORD type = REG_EXPAND_SZ;
    DWORD cb = 0;
    LSTATUS st = RegQueryValueExW(hKey, L"Path", NULL, &type, NULL, &cb);
    if (st != ERROR_SUCCESS && st != ERROR_FILE_NOT_FOUND) {
        RegCloseKey(hKey);
        return false;
    }

    size_t old_chars = (st == ERROR_SUCCESS && cb > 0) ? (cb / sizeof(wchar_t) + 2u) : 2u;
    wchar_t *old_val = (wchar_t *)calloc(old_chars, sizeof(wchar_t));
    if (!old_val) {
        RegCloseKey(hKey);
        return false;
    }
    if (st == ERROR_SUCCESS && cb > 0) {
        RegQueryValueExW(hKey, L"Path", NULL, &type, (LPBYTE)old_val, &cb);
    }
    if (type != REG_SZ && type != REG_EXPAND_SZ) type = REG_EXPAND_SZ;

    size_t new_cap = old_chars + MAX_PATH + 16u;
    wchar_t *new_val = (wchar_t *)calloc(new_cap, sizeof(wchar_t));
    if (!new_val) {
        free(old_val);
        RegCloseKey(hKey);
        return false;
    }

    bool found = false;
    bool changed = false;
    wchar_t *ctx = NULL;
    for (wchar_t *tok = wcstok_s(old_val, L";", &ctx); tok; tok = wcstok_s(NULL, L";", &ctx)) {
        while (*tok == L' ') tok++;
        size_t tlen = wcslen(tok);
        while (tlen > 0 && tok[tlen - 1] == L' ') tok[--tlen] = L'\0';
        if (tlen == 0) continue;

        wchar_t cmp[MAX_PATH];
        wcsncpy(cmp, tok, SW_ARRAY_LEN(cmp) - 1);
        cmp[SW_ARRAY_LEN(cmp) - 1] = L'\0';
        sw_trim_trailing_slash(cmp);

        if (_wcsicmp(cmp, norm_dir) == 0) {
            found = true;
            if (!add) {
                changed = true;
                continue;
            }
        }
        if (new_val[0] != L'\0') wcscat_s(new_val, new_cap, L";");
        wcscat_s(new_val, new_cap, tok);
    }

    if (add && !found) {
        if (new_val[0] != L'\0') wcscat_s(new_val, new_cap, L";");
        wcscat_s(new_val, new_cap, norm_dir);
        changed = true;
    }

    bool ok = true;
    if (changed) {
        DWORD new_bytes = (DWORD)((wcslen(new_val) + 1) * sizeof(wchar_t));
        ok = (RegSetValueExW(hKey, L"Path", 0, type, (const BYTE *)new_val, new_bytes) == ERROR_SUCCESS);
    }

    RegCloseKey(hKey);
    free(old_val);
    free(new_val);

    if (ok && changed) {
        DWORD_PTR res = 0;
        HWND hProgman = FindWindowW(L"Shell_TrayWnd", NULL);
        if (hProgman) {
            SendMessageTimeoutW(hProgman, WM_SETTINGCHANGE, 0, (LPARAM)L"Environment",
                                SMTO_ABORTIFHUNG, 150, &res);
        }
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Environment",
                            SMTO_ABORTIFHUNG, 100, &res);
    }
    return ok;
}

static inline void sw_delete_dir_recursive(const wchar_t *dir) {
    if (!dir || !dir[0]) return;
    wchar_t pattern[MAX_PATH + 8];
    _snwprintf(pattern, SW_ARRAY_LEN(pattern), L"%s\\*", dir);

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.cFileName[0] == L'.' && (fd.cFileName[1] == L'\0' || (fd.cFileName[1] == L'.' && fd.cFileName[2] == L'\0'))) {
                continue;
            }
            wchar_t child[MAX_PATH + 16];
            _snwprintf(child, SW_ARRAY_LEN(child), L"%s\\%s", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                sw_delete_dir_recursive(child);
            } else {
                SetFileAttributesW(child, FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(child);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    SetFileAttributesW(dir, FILE_ATTRIBUTE_NORMAL);
    RemoveDirectoryW(dir);
}

static inline bool sw_wcs_has_flag(const wchar_t *cmd, const wchar_t *flag) {
    if (!cmd || !flag) return false;
    size_t flen = wcslen(flag);
    for (const wchar_t *p = cmd; *p; p++) {
        if (_wcsnicmp(p, flag, flen) == 0) {
            wchar_t next = p[flen];
            bool prev_ok = (p == cmd || p[-1] == L' ' || p[-1] == L'\t');
            bool next_ok = (next == L'\0' || next == L' ' || next == L'\t');
            if (prev_ok && next_ok) return true;
        }
    }
    return false;
}

#endif /* SUPERFIND_SETUP_COMMON_H */

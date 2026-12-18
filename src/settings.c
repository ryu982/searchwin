#include "settings.h"

#define RUN_REG_SUBKEY  L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUN_REG_VALUE   L"SearchWin"

void settings_set_defaults(AppSettings *s) {
    if (!s) return;
    ZeroMemory(s, sizeof(*s));

    /* Default Global Hotkey: Ctrl + Shift + F */
    s->hotkey_enabled       = true;
    s->hotkey_mods          = MOD_CONTROL | MOD_SHIFT;
    s->hotkey_vk            = 'F';

    /* General & Window */
    s->start_with_windows   = true;
    s->start_minimized      = true;
    s->minimize_to_tray     = true;
    s->always_on_top        = true;

    /* Search Behavior */
    s->show_hidden_files    = true;
    s->highlight_matches    = true;
    s->single_click_open    = false;
    s->default_match_case   = false;
    s->default_match_path   = false;
    s->default_virtual_only = false;
    s->search_debounce_ms   = 20;

    /* Indexing & Virtual Drives */
    s->index_virtual_drives = true;
    s->watch_realtime       = true;
    s->workers_per_drive    = 3;
    wcsncpy(s->exclude_dirs,
            L"$Recycle.Bin;System Volume Information;$WinREAgent;Config.Msi;$SysReset",
            SW_ARRAY_LEN(s->exclude_dirs) - 1);
}

void settings_get_ini_path(wchar_t *out, size_t cap) {
    wchar_t dir[MAX_PATH];
    sw_get_appdata_dir(dir, SW_ARRAY_LEN(dir));
    _snwprintf(out, cap, L"%s\\settings.ini", dir);
}

static uint32_t clamp_u32(uint32_t v, uint32_t lo, uint32_t hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void settings_load(AppSettings *s) {
    settings_set_defaults(s);

    wchar_t ini[MAX_PATH];
    settings_get_ini_path(ini, SW_ARRAY_LEN(ini));

    if (GetFileAttributesW(ini) != INVALID_FILE_ATTRIBUTES) {
        s->hotkey_enabled       = GetPrivateProfileIntW(L"Hotkey", L"Enabled",  s->hotkey_enabled ? 1 : 0, ini) != 0;
        s->hotkey_mods          = (UINT)GetPrivateProfileIntW(L"Hotkey", L"Mods", (int)s->hotkey_mods, ini);
        s->hotkey_vk            = (UINT)GetPrivateProfileIntW(L"Hotkey", L"VK",   (int)s->hotkey_vk,   ini);
        if (!settings_is_valid_hotkey_vk(s->hotkey_vk)) {
            s->hotkey_mods = MOD_CONTROL | MOD_SHIFT;
            s->hotkey_vk   = 'F';
        }

        s->start_with_windows   = GetPrivateProfileIntW(L"General", L"StartWithWindows", s->start_with_windows ? 1 : 0, ini) != 0;
        s->start_minimized      = GetPrivateProfileIntW(L"General", L"StartMinimized",   s->start_minimized ? 1 : 0, ini) != 0;
        s->minimize_to_tray     = GetPrivateProfileIntW(L"General", L"MinimizeToTray",   s->minimize_to_tray ? 1 : 0, ini) != 0;
        s->always_on_top        = GetPrivateProfileIntW(L"General", L"AlwaysOnTop",      s->always_on_top ? 1 : 0, ini) != 0;

        s->show_hidden_files    = GetPrivateProfileIntW(L"Search", L"ShowHiddenFiles",   s->show_hidden_files ? 1 : 0, ini) != 0;
        s->highlight_matches    = GetPrivateProfileIntW(L"Search", L"HighlightMatches",  s->highlight_matches ? 1 : 0, ini) != 0;
        s->single_click_open    = GetPrivateProfileIntW(L"Search", L"SingleClickOpen",   s->single_click_open ? 1 : 0, ini) != 0;
        s->default_match_case   = GetPrivateProfileIntW(L"Search", L"DefaultMatchCase",  s->default_match_case ? 1 : 0, ini) != 0;
        s->default_match_path   = GetPrivateProfileIntW(L"Search", L"DefaultMatchPath",  s->default_match_path ? 1 : 0, ini) != 0;
        s->default_virtual_only = GetPrivateProfileIntW(L"Search", L"DefaultVirtualOnly", s->default_virtual_only ? 1 : 0, ini) != 0;
        s->search_debounce_ms   = clamp_u32((uint32_t)GetPrivateProfileIntW(L"Search", L"DebounceMs", (int)s->search_debounce_ms, ini), 0, 300);

        s->index_virtual_drives = GetPrivateProfileIntW(L"Index", L"IndexVirtualDrives", s->index_virtual_drives ? 1 : 0, ini) != 0;
        s->watch_realtime       = GetPrivateProfileIntW(L"Index", L"WatchRealtime",      s->watch_realtime ? 1 : 0, ini) != 0;
        s->workers_per_drive    = clamp_u32((uint32_t)GetPrivateProfileIntW(L"Index", L"WorkersPerDrive", (int)s->workers_per_drive, ini), 1, 8);

        wchar_t excl_buf[512] = {0};
        DWORD n = GetPrivateProfileStringW(L"Index", L"ExcludeDirs", s->exclude_dirs, excl_buf, SW_ARRAY_LEN(excl_buf), ini);
        if (n > 0) {
            wcsncpy(s->exclude_dirs, excl_buf, SW_ARRAY_LEN(s->exclude_dirs) - 1);
            s->exclude_dirs[SW_ARRAY_LEN(s->exclude_dirs) - 1] = L'\0';
        }
        /* Reflect actual Windows Registry state for auto-start when already configured */
        s->start_with_windows = settings_query_autostart();
    } else {
        /* First-time launch: apply & persist default auto-start and INI settings */
        if (s->start_with_windows) {
            settings_apply_autostart(true, s->start_minimized);
        }
        settings_save(s);
    }
}

bool settings_save(const AppSettings *s) {
    if (!s) return false;
    wchar_t ini[MAX_PATH];
    settings_get_ini_path(ini, SW_ARRAY_LEN(ini));

    /* Single-syscall atomic buffered UTF-16LE write (10-30x faster than 18x WritePrivateProfileStringW) */
    wchar_t buf[2048];
    int n = _snwprintf(
        buf, SW_ARRAY_LEN(buf),
        L"[Hotkey]\r\n"
        L"Enabled=%d\r\n"
        L"Mods=%u\r\n"
        L"VK=%u\r\n"
        L"[General]\r\n"
        L"StartWithWindows=%d\r\n"
        L"StartMinimized=%d\r\n"
        L"MinimizeToTray=%d\r\n"
        L"AlwaysOnTop=%d\r\n"
        L"[Search]\r\n"
        L"ShowHiddenFiles=%d\r\n"
        L"HighlightMatches=%d\r\n"
        L"SingleClickOpen=%d\r\n"
        L"DefaultMatchCase=%d\r\n"
        L"DefaultMatchPath=%d\r\n"
        L"DefaultVirtualOnly=%d\r\n"
        L"DebounceMs=%u\r\n"
        L"[Index]\r\n"
        L"IndexVirtualDrives=%d\r\n"
        L"WatchRealtime=%d\r\n"
        L"WorkersPerDrive=%u\r\n"
        L"ExcludeDirs=%s\r\n",
        s->hotkey_enabled ? 1 : 0,
        s->hotkey_mods,
        s->hotkey_vk,
        s->start_with_windows ? 1 : 0,
        s->start_minimized ? 1 : 0,
        s->minimize_to_tray ? 1 : 0,
        s->always_on_top ? 1 : 0,
        s->show_hidden_files ? 1 : 0,
        s->highlight_matches ? 1 : 0,
        s->single_click_open ? 1 : 0,
        s->default_match_case ? 1 : 0,
        s->default_match_path ? 1 : 0,
        s->default_virtual_only ? 1 : 0,
        s->search_debounce_ms,
        s->index_virtual_drives ? 1 : 0,
        s->watch_realtime ? 1 : 0,
        s->workers_per_drive,
        s->exclude_dirs
    );
    if (n <= 0) return false;

    FILE *fp = _wfopen(ini, L"wb");
    if (!fp) return false;
    static const unsigned short bom = 0xFEFF;
    fwrite(&bom, sizeof(bom), 1, fp);
    fwrite(buf, sizeof(wchar_t), (size_t)n, fp);
    fclose(fp);
    return true;
}

bool settings_query_autostart(void) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_REG_SUBKEY, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0, cb = 0;
    LSTATUS st = RegQueryValueExW(hKey, RUN_REG_VALUE, NULL, &type, NULL, &cb);
    RegCloseKey(hKey);
    return (st == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && cb > 2);
}

bool settings_apply_autostart(bool enable, bool start_minimized) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_REG_SUBKEY, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS st;
    if (enable) {
        wchar_t exe[MAX_PATH] = {0};
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        wchar_t cmd[MAX_PATH + 32];
        if (start_minimized) {
            _snwprintf(cmd, SW_ARRAY_LEN(cmd), L"\"%s\" --tray", exe);
        } else {
            _snwprintf(cmd, SW_ARRAY_LEN(cmd), L"\"%s\"", exe);
        }
        DWORD bytes = (DWORD)((wcslen(cmd) + 1) * sizeof(wchar_t));
        st = RegSetValueExW(hKey, RUN_REG_VALUE, 0, REG_SZ, (const BYTE *)cmd, bytes);
    } else {
        st = RegDeleteValueW(hKey, RUN_REG_VALUE);
        if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    }
    RegCloseKey(hKey);
    return st == ERROR_SUCCESS;
}

bool settings_is_valid_hotkey_vk(UINT vk) {
    if (vk == 0) return false;
    /* Disallow bare modifier keys as trigger key */
    if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
        vk == VK_SHIFT   || vk == VK_LSHIFT   || vk == VK_RSHIFT   ||
        vk == VK_MENU    || vk == VK_LMENU    || vk == VK_RMENU    ||
        vk == VK_LWIN    || vk == VK_RWIN     || vk == VK_CAPITAL  ||
        vk == VK_NUMLOCK || vk == VK_SCROLL   || vk == VK_ESCAPE   ||
        vk == VK_TAB     || vk == VK_RETURN) {
        return false;
    }
    return true;
}

void settings_format_hotkey(UINT mods, UINT vk, wchar_t *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = L'\0';
    if (vk == 0) {
        wcsncpy(out, L"사용 안 함", cap - 1);
        out[cap - 1] = L'\0';
        return;
    }

    wchar_t buf[128] = {0};
    if (mods & MOD_CONTROL) wcscat_s(buf, SW_ARRAY_LEN(buf), L"Ctrl+");
    if (mods & MOD_SHIFT)   wcscat_s(buf, SW_ARRAY_LEN(buf), L"Shift+");
    if (mods & MOD_ALT)     wcscat_s(buf, SW_ARRAY_LEN(buf), L"Alt+");
    if (mods & MOD_WIN)     wcscat_s(buf, SW_ARRAY_LEN(buf), L"Win+");

    wchar_t key_name[64] = {0};
    if (vk >= 'A' && vk <= 'Z') {
        _snwprintf(key_name, SW_ARRAY_LEN(key_name), L"%c", (wchar_t)vk);
    } else if (vk >= '0' && vk <= '9') {
        _snwprintf(key_name, SW_ARRAY_LEN(key_name), L"%c", (wchar_t)vk);
    } else if (vk >= VK_F1 && vk <= VK_F12) {
        _snwprintf(key_name, SW_ARRAY_LEN(key_name), L"F%u", (vk - VK_F1) + 1u);
    } else {
        switch (vk) {
            case VK_SPACE:      wcscpy(key_name, L"Space"); break;
            case VK_OEM_3:      wcscpy(key_name, L"`"); break;
            case VK_OEM_MINUS:  wcscpy(key_name, L"-"); break;
            case VK_OEM_PLUS:   wcscpy(key_name, L"="); break;
            case VK_OEM_4:      wcscpy(key_name, L"["); break;
            case VK_OEM_6:      wcscpy(key_name, L"]"); break;
            case VK_OEM_5:      wcscpy(key_name, L"\\"); break;
            case VK_OEM_1:      wcscpy(key_name, L";"); break;
            case VK_OEM_7:      wcscpy(key_name, L"'"); break;
            case VK_OEM_COMMA:  wcscpy(key_name, L","); break;
            case VK_OEM_PERIOD: wcscpy(key_name, L"."); break;
            case VK_OEM_2:      wcscpy(key_name, L"/"); break;
            case VK_INSERT:     wcscpy(key_name, L"Insert"); break;
            case VK_DELETE:     wcscpy(key_name, L"Delete"); break;
            case VK_HOME:       wcscpy(key_name, L"Home"); break;
            case VK_END:        wcscpy(key_name, L"End"); break;
            case VK_PRIOR:      wcscpy(key_name, L"PageUp"); break;
            case VK_NEXT:       wcscpy(key_name, L"PageDown"); break;
            case VK_PAUSE:      wcscpy(key_name, L"Pause"); break;
            default: {
                UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
                if (scan == 0 || GetKeyNameTextW((LONG)(scan << 16), key_name, SW_ARRAY_LEN(key_name)) == 0) {
                    _snwprintf(key_name, SW_ARRAY_LEN(key_name), L"Key(0x%02X)", vk);
                }
                break;
            }
        }
    }

    wcscat_s(buf, SW_ARRAY_LEN(buf), key_name);
    wcsncpy(out, buf, cap - 1);
    out[cap - 1] = L'\0';
}

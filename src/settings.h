#ifndef SUPERFIND_SETTINGS_H
#define SUPERFIND_SETTINGS_H

#include "common.h"

typedef struct AppSettings {
    /* Global Hotkey (Default: Ctrl + Shift + F) */
    bool     hotkey_enabled;
    UINT     hotkey_mods;          /* MOD_CONTROL | MOD_SHIFT | MOD_ALT | MOD_WIN */
    UINT     hotkey_vk;            /* Virtual-Key code e.g. 'F' */

    /* General & Window */
    bool     start_with_windows;
    bool     start_minimized;
    bool     minimize_to_tray;
    bool     always_on_top;

    /* Search Behavior */
    bool     show_hidden_files;
    bool     highlight_matches;
    bool     single_click_open;
    bool     default_match_case;
    bool     default_match_path;
    bool     default_virtual_only;
    uint32_t search_debounce_ms;   /* 0 .. 300 ms */

    /* Indexing & Virtual Drives */
    bool     index_virtual_drives;
    bool     watch_realtime;
    uint32_t workers_per_drive;    /* 1 .. 8 */
    wchar_t  exclude_dirs[512];    /* Semicolon-separated folder names to exclude */
} AppSettings;

/* Initialize AppSettings with defaults (Ctrl+Shift+F global hotkey, etc.) */
void settings_set_defaults(AppSettings *s);

/* Load/Save from %LOCALAPPDATA%\SuperFind\settings.ini */
void settings_get_ini_path(wchar_t *out, size_t cap);
void settings_load(AppSettings *s);
bool settings_save(const AppSettings *s);

/* Sync HKCU\Software\Microsoft\Windows\CurrentVersion\Run\SuperFind */
bool settings_apply_autostart(bool enable, bool start_minimized);
bool settings_query_autostart(void);

/* Format (mods, vk) into human-readable shortcut text e.g. "Ctrl+Shift+F" */
void settings_format_hotkey(UINT mods, UINT vk, wchar_t *out, size_t cap);

/* Validate whether a virtual key is acceptable as a global hotkey trigger */
bool settings_is_valid_hotkey_vk(UINT vk);

#endif /* SUPERFIND_SETTINGS_H */

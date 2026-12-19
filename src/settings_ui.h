#ifndef SUPERFIND_SETTINGS_UI_H
#define SUPERFIND_SETTINGS_UI_H

#include "common.h"
#include "settings.h"

typedef bool (*SettingsApplyFn)(const AppSettings *new_settings, bool index_changed, void *userdata);

/*
 * Display the modal DPI-aware Preferences/Settings window centered over hwndParent.
 * Returns true if settings were applied at least once.
 */
bool settings_ui_show(
    HWND               hwndParent,
    HINSTANCE          hInst,
    UINT               dpi,
    const AppSettings *current,
    SettingsApplyFn    apply_cb,
    void              *userdata
);

#endif /* SUPERFIND_SETTINGS_UI_H */

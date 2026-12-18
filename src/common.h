#ifndef SEARCHWIN_COMMON_H
#define SEARCHWIN_COMMON_H

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <windows.h>
#include <winioctl.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <dbt.h>

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Custom Application Window Messages */
#define WM_APP_INDEX_PROGRESS   (WM_APP + 10)
#define WM_APP_INDEX_ATTACH     (WM_APP + 11)
#define WM_APP_INDEX_DONE       (WM_APP + 12)
#define WM_APP_SEARCH_DONE      (WM_APP + 13)
#define WM_APP_WATCHER_DIRTY    (WM_APP + 14)
#define WM_APP_TRAY_ICON        (WM_APP + 15)
#define WM_APP_DRIVES_READY     (WM_APP + 16)

#define SW_ARRAY_LEN(a)         (sizeof(a) / sizeof((a)[0]))
#define INDEX_NONE              0xFFFFFFFFu

/* Branchless UTF-8-safe ASCII lowercase helper (bytes >= 0x80 untouched) */
static inline unsigned char sw_ascii_lower(unsigned char c) {
    return ((unsigned char)(c - 'A') <= ('Z' - 'A')) ? (unsigned char)(c + 32) : c;
}

static inline void sw_common_init(void) {
    /* Reserved for future global init */
}

static inline double sw_time_ms(void) {
    static LARGE_INTEGER freq = {0};
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart * 1000.0 / (double)freq.QuadPart;
}

static inline int sw_utf16_to_utf8(const wchar_t *wstr, int wlen, char *out, int out_cap) {
    if (!wstr || out_cap <= 0) return 0;
    int n = WideCharToMultiByte(CP_UTF8, 0, wstr, wlen, out, out_cap - 1, NULL, NULL);
    if (n <= 0) {
        out[0] = '\0';
        return 0;
    }
    if (wlen < 0) {
        /* WideCharToMultiByte wrote null terminator and counted it */
        out[n - 1] = '\0';
        return n - 1;
    }
    out[n] = '\0';
    return n;
}

static inline int sw_utf8_to_utf16(const char *str, int slen, wchar_t *out, int out_cap) {
    if (!str || out_cap <= 0) return 0;
    int n = MultiByteToWideChar(CP_UTF8, 0, str, slen, out, out_cap - 1);
    if (n <= 0) {
        out[0] = L'\0';
        return 0;
    }
    if (slen < 0) {
        out[n - 1] = L'\0';
        return n - 1;
    }
    out[n] = L'\0';
    return n;
}

static inline bool sw_ascii_icontains(const char *hay, const char *needle) {
    if (!hay || !needle) return false;
    size_t nlen = strlen(needle);
    if (nlen == 0) return true;
    size_t hlen = strlen(hay);
    if (hlen < nlen) return false;
    for (size_t i = 0; i + nlen <= hlen; i++) {
        size_t j = 0;
        while (j < nlen) {
            unsigned char a = (unsigned char)hay[i + j];
            unsigned char b = (unsigned char)needle[j];
            if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + 32);
            if (a != b) break;
            j++;
        }
        if (j == nlen) return true;
    }
    return false;
}

static inline bool sw_wcs_icontains(const wchar_t *hay, const wchar_t *needle) {
    if (!hay || !needle) return false;
    if (!needle[0]) return true;
    return StrStrIW(hay, needle) != NULL;
}

static inline bool sw_is_elevated(void) {
    BOOL elevated = FALSE;
    HANDLE token = NULL;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        TOKEN_ELEVATION elev = {0};
        DWORD cb = sizeof(elev);
        if (GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &cb)) {
            elevated = elev.TokenIsElevated;
        }
        CloseHandle(token);
    }
    return elevated != FALSE;
}

static inline void sw_get_appdata_dir(wchar_t *out, size_t cap) {
    wchar_t base[MAX_PATH] = {0};
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, base)) && base[0]) {
        _snwprintf(out, cap, L"%s\\SearchWin", base);
        CreateDirectoryW(out, NULL);
        return;
    }
    GetModuleFileNameW(NULL, base, MAX_PATH);
    wchar_t *slash = wcsrchr(base, L'\\');
    if (slash) *slash = L'\0';
    _snwprintf(out, cap, L"%s", base);
}

static inline void sw_format_size(uint64_t bytes, bool is_dir, bool has_meta, wchar_t *out, size_t cap) {
    if (is_dir) {
        out[0] = L'\0';
        return;
    }
    if (!has_meta) {
        _snwprintf(out, cap, L"-");
        return;
    }
    if (bytes < 1024ULL) {
        _snwprintf(out, cap, L"%llu B", (unsigned long long)bytes);
    } else if (bytes < 1024ULL * 1024ULL) {
        _snwprintf(out, cap, L"%.1f KB", (double)bytes / 1024.0);
    } else if (bytes < 1024ULL * 1024ULL * 1024ULL) {
        _snwprintf(out, cap, L"%.2f MB", (double)bytes / (1024.0 * 1024.0));
    } else {
        _snwprintf(out, cap, L"%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    }
}

static inline void sw_format_filetime(uint64_t ft_u64, wchar_t *out, size_t cap) {
    if (ft_u64 == 0) {
        out[0] = L'\0';
        return;
    }
    FILETIME ft, lft;
    ft.dwLowDateTime = (DWORD)(ft_u64 & 0xFFFFFFFFULL);
    ft.dwHighDateTime = (DWORD)(ft_u64 >> 32);
    SYSTEMTIME st;
    if (FileTimeToLocalFileTime(&ft, &lft) && FileTimeToSystemTime(&lft, &st)) {
        _snwprintf(out, cap, L"%04u-%02u-%02u %02u:%02u",
                   st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    } else {
        out[0] = L'\0';
    }
}

#endif /* SEARCHWIN_COMMON_H */

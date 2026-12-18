#include "watcher.h"

#define WATCH_BUF_BYTES 65536
#define MAX_WATCH_SLOTS 63

typedef struct WatchSlot {
    uint8_t     drive_id;
    wchar_t     root_path[MAX_PATH];
    HANDLE      hDir;
    HANDLE      hEvent;
    OVERLAPPED  ovl;
    BYTE       *buffer;
    bool        active;
} WatchSlot;

struct LiveWatcher {
    FileIndex     *idx;
    HWND           notify_hwnd;
    HANDLE         stop_event;
    HANDLE         thread;
    volatile LONG  stop_requested;
    volatile LONG  ref_count;
    WatchSlot      slots[MAX_WATCH_SLOTS];
    uint32_t       slot_count;
};

static bool arm_watch_slot(WatchSlot *s) {
    if (!s->active || s->hDir == INVALID_HANDLE_VALUE) return false;
    ResetEvent(s->hEvent);
    ZeroMemory(&s->ovl, sizeof(s->ovl));
    s->ovl.hEvent = s->hEvent;

    BOOL ok = ReadDirectoryChangesW(
        s->hDir,
        s->buffer,
        WATCH_BUF_BYTES,
        TRUE,
        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
        FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE,
        NULL,
        &s->ovl,
        NULL
    );
    if (!ok && GetLastError() != ERROR_IO_PENDING) {
        s->active = false;
        return false;
    }
    return true;
}

static void watcher_cleanup_internal(LiveWatcher *w) {
    for (uint32_t i = 0; i < w->slot_count; i++) {
        if (w->slots[i].hDir && w->slots[i].hDir != INVALID_HANDLE_VALUE) {
            CancelIoEx(w->slots[i].hDir, NULL);
            CloseHandle(w->slots[i].hDir);
        }
        if (w->slots[i].hEvent) CloseHandle(w->slots[i].hEvent);
        free(w->slots[i].buffer);
    }
    if (w->stop_event) CloseHandle(w->stop_event);
    if (w->idx) index_release(w->idx);
    free(w);
}

static DWORD WINAPI watcher_thread_proc(LPVOID param) {
    LiveWatcher *w = (LiveWatcher *)param;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

    /* Build O(1) lookup hash map lazily off the UI thread */
    if (InterlockedCompareExchange(&w->stop_requested, 0, 0) == 0) {
        index_ensure_lookup_map(w->idx);
    }

    /* Open watch handles asynchronously off the UI thread */
    uint32_t dcount = w->idx->drive_count;
    if (dcount > MAX_WATCH_SLOTS) dcount = MAX_WATCH_SLOTS;

    for (uint32_t i = 0; i < dcount; i++) {
        if (InterlockedCompareExchange(&w->stop_requested, 0, 0) != 0) break;

        WatchSlot *s = &w->slots[w->slot_count];
        ZeroMemory(s, sizeof(*s));
        s->drive_id = (uint8_t)i;
        wcsncpy(s->root_path, w->idx->drives[i].root_path, MAX_PATH - 1);

        s->hDir = CreateFileW(
            s->root_path,
            FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            NULL,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
            NULL
        );
        if (s->hDir == INVALID_HANDLE_VALUE) continue;

        s->hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        s->buffer = (BYTE *)malloc(WATCH_BUF_BYTES);
        s->active = true;
        if (!s->hEvent || !s->buffer || !arm_watch_slot(s)) {
            CloseHandle(s->hDir);
            if (s->hEvent) CloseHandle(s->hEvent);
            free(s->buffer);
            ZeroMemory(s, sizeof(*s));
            continue;
        }
        w->slot_count++;
    }

    HANDLE wait_handles[64];
    int wait_map[64];
    ULONGLONG last_dirty_post = 0;

    while (InterlockedCompareExchange(&w->stop_requested, 0, 0) == 0) {
        DWORD nwait = 0;
        wait_handles[nwait] = w->stop_event;
        wait_map[nwait] = -1;
        nwait++;

        for (uint32_t i = 0; i < w->slot_count && nwait < 64; i++) {
            if (w->slots[i].active) {
                wait_handles[nwait] = w->slots[i].hEvent;
                wait_map[nwait] = (int)i;
                nwait++;
            }
        }

        if (nwait == 1) {
            WaitForSingleObject(w->stop_event, INFINITE);
            break;
        }

        DWORD rc = WaitForMultipleObjects(nwait, wait_handles, FALSE, INFINITE);
        if (rc == WAIT_OBJECT_0 || rc == WAIT_FAILED ||
            InterlockedCompareExchange(&w->stop_requested, 0, 0) != 0) {
            break;
        }

        if (rc < WAIT_OBJECT_0 + nwait) {
            int slot_idx = wait_map[rc - WAIT_OBJECT_0];
            if (slot_idx < 0) break;

            WatchSlot *s = &w->slots[slot_idx];
            DWORD bytes_transferred = 0;
            BOOL ok = GetOverlappedResult(s->hDir, &s->ovl, &bytes_transferred, FALSE);

            if (ok && bytes_transferred >= sizeof(FILE_NOTIFY_INFORMATION)) {
                bool mutated = false;
                const BYTE *ptr = s->buffer;
                uint32_t events_handled = 0;

                for (;;) {
                    if (InterlockedCompareExchange(&w->stop_requested, 0, 0) != 0) break;

                    const FILE_NOTIFY_INFORMATION *fni = (const FILE_NOTIFY_INFORMATION *)ptr;
                    int wlen = (int)(fni->FileNameLength / sizeof(wchar_t));
                    if (wlen > 0 && wlen < 1020) {
                        wchar_t rel[1024];
                        memcpy(rel, fni->FileName, (size_t)wlen * sizeof(wchar_t));
                        rel[wlen] = L'\0';

                        /* Skip SearchWin's own DB files */
                        if (!sw_wcs_icontains(rel, L"SearchWin.db")) {
                            switch (fni->Action) {
                                case FILE_ACTION_ADDED:
                                case FILE_ACTION_RENAMED_NEW_NAME:
                                case FILE_ACTION_MODIFIED: {
                                    /* Fetch attributes completely outside ANY lock! */
                                    wchar_t full_w[2048];
                                    _snwprintf(full_w, SW_ARRAY_LEN(full_w), L"%s%s", s->root_path, rel);
                                    WIN32_FILE_ATTRIBUTE_DATA fad;
                                    if (GetFileAttributesExW(full_w, GetFileExInfoStandard, &fad)) {
                                        bool is_dir = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                                        bool is_hid = (fad.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0;
                                        uint64_t sz = is_dir ? 0ULL : (((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow);
                                        uint64_t mt = ((uint64_t)fad.ftLastWriteTime.dwHighDateTime << 32) | (uint64_t)fad.ftLastWriteTime.dwLowDateTime;
                                        if (index_upsert_live_path_meta(w->idx, s->drive_id, rel, is_dir, is_hid, sz, mt) != INDEX_NONE) {
                                            mutated = true;
                                        }
                                    }
                                    break;
                                }
                                case FILE_ACTION_REMOVED:
                                case FILE_ACTION_RENAMED_OLD_NAME:
                                    index_remove_live_path(w->idx, s->drive_id, rel);
                                    mutated = true;
                                    break;
                            }
                        }
                    }

                    events_handled++;
                    if (events_handled >= 64 || fni->NextEntryOffset == 0) break;
                    ptr += fni->NextEntryOffset;
                }

                if (mutated && w->notify_hwnd && InterlockedCompareExchange(&w->stop_requested, 0, 0) == 0) {
                    ULONGLONG now_t = GetTickCount64();
                    if (now_t - last_dirty_post >= 500) {
                        last_dirty_post = now_t;
                        PostMessageW(w->notify_hwnd, WM_APP_WATCHER_DIRTY, 0, 0);
                    }
                }
            }

            arm_watch_slot(s);
        }
    }

    if (InterlockedDecrement(&w->ref_count) == 0) {
        watcher_cleanup_internal(w);
    }
    return 0;
}

LiveWatcher *watcher_start(FileIndex *idx, HWND notify_hwnd) {
    if (!idx) return NULL;

    LiveWatcher *w = (LiveWatcher *)calloc(1, sizeof(LiveWatcher));
    if (!w) return NULL;

    w->idx = index_retain(idx);
    w->notify_hwnd = notify_hwnd;
    w->ref_count = 2; /* 1 for caller, 1 for worker thread */
    w->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!w->stop_event) {
        index_release(w->idx);
        free(w);
        return NULL;
    }

    w->thread = CreateThread(NULL, 0, watcher_thread_proc, w, 0, NULL);
    if (!w->thread) {
        CloseHandle(w->stop_event);
        index_release(w->idx);
        free(w);
        return NULL;
    }
    return w;
}

void watcher_stop(LiveWatcher *w, DWORD wait_ms) {
    if (!w) return;
    InterlockedExchange(&w->stop_requested, 1);
    if (w->stop_event) SetEvent(w->stop_event);

    HANDLE hThread = w->thread;
    w->thread = NULL;
    if (hThread) {
        if (wait_ms > 0) {
            WaitForSingleObject(hThread, wait_ms);
        }
        CloseHandle(hThread);
    }

    if (InterlockedDecrement(&w->ref_count) == 0) {
        watcher_cleanup_internal(w);
    }
}

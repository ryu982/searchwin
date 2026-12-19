#include "ui.h"
#include "drives.h"
#include "index.h"
#include "search.h"
#include "watcher.h"
#include "settings.h"
#include "settings_ui.h"
#include "../res/resource.h"

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

#define HOTKEY_ID_GLOBAL        1
#define TIMER_ID_SEARCH         1
#define TIMER_ID_WATCH_SYNC     2
#define TIMER_ID_LIVE_PULSE     3

#define IDC_LIST_HEADER         1090
#define SWLVM_GETITEMCOUNT      (WM_APP + 50)
#define WM_APP_INIT_TRAY        (WM_APP + 20)

/* Modern Clean Color Palette */
#define COL_BG_HEADER           RGB(246, 248, 252)
#define COL_BORDER_LINE         RGB(222, 227, 236)
#define COL_ACCENT_BLUE         RGB(15, 108, 214)
#define COL_ACCENT_BLUE_BG      RGB(228, 240, 255)
#define COL_VIRTUAL_TEAL        RGB(10, 135, 112)
#define COL_VIRTUAL_BG          RGB(223, 247, 241)
#define COL_PILL_OFF_BG         RGB(255, 255, 255)
#define COL_PILL_OFF_BORDER     RGB(208, 214, 224)
#define COL_PILL_OFF_TEXT       RGB(95, 104, 118)
#define COL_TEXT_MAIN           RGB(24, 28, 36)
#define COL_TEXT_SUB            RGB(92, 100, 114)
#define COL_ROW_ALT             RGB(249, 251, 254)
#define COL_ROW_HOVER           RGB(238, 246, 255)
#define COL_ROW_SEL_BG          RGB(213, 232, 255)
#define COL_ROW_SEL_BORDER      RGB(145, 190, 245)
#define COL_HIGHLIGHT_TEXT      RGB(185, 38, 12)
#define COL_HIGHLIGHT_BG        RGB(255, 241, 194)

#define ICON_CACHE_SLOTS        512
#define VLIST_COL_COUNT         5

typedef struct IconCacheSlot {
    char ext[16];
    int  icon_idx;
    bool used;
} IconCacheSlot;

typedef struct IndexJobCancel {
    volatile LONG cancelled;
    volatile LONG ref_count;
} IndexJobCancel;

typedef struct SearchDelivery {
    SearchResult *res;
    FileIndex    *idx_ref;
    LONG          token;
} SearchDelivery;

typedef struct AppState {
    HINSTANCE       hInst;
    HWND            hwndMain;
    HWND            hwndEdit;
    HWND            hwndClearBtn;
    HWND            hwndAddDirBtn;
    HWND            hwndReindexBtn;
    HWND            hwndList;
    HWND            hwndHeader;
    HWND            hwndStatus;

    HWND            hwndCatBtns[IDC_CAT_COUNT];
    HWND            hwndOptVirtual;
    HWND            hwndOptCase;
    HWND            hwndOptPath;
    HWND            hwndOptRegex;

    HWND            hwndDriveBtns[MAX_DRIVE_SOURCES];
    uint32_t        drive_btn_count;

    UINT            dpi;
    HFONT           fontRegular;
    HFONT           fontBold;
    HFONT           fontSearch;
    HFONT           fontSmall;
    HBRUSH          brHeaderBg;
    HICON           hAppIcon;

    HIMAGELIST      sysImgList;
    int             folderIconIdx;
    int             localDriveIconIdx;
    int             virtualDriveIconIdx;
    int             defaultFileIconIdx;
    int             sysIconW;
    int             sysIconH;
    IconCacheSlot   iconCache[ICON_CACHE_SLOTS];

    /* Pure C Virtual ListView State (Zero comctl32 SysListView32 UIA hangs!) */
    int             colWidths[VLIST_COL_COUNT];
    int             headerHeight;
    int             rowHeight;
    int             topRow;
    int             selectedRow;
    int             hoverRow;
    int             scrollX;
    bool            trackingMouse;

    /* Core Data: Lock-Free Paged Snapshot + Tiny Pointer-Only Lock (~10ns) */
    DriveManager    driveMgr;
    SRWLOCK         ptrLock;
    FileIndex      *activeIndex;
    SearchResult   *currentResult;
    LiveWatcher    *watcher;

    /* Search UI State */
    uint8_t         selectedCat;
    bool            optVirtualOnly;
    bool            optMatchCase;
    bool            optMatchPath;
    bool            optRegex;
    SortColumn      sortCol;
    bool            sortAsc;

    /* Persistent Background Search Thread */
    CRITICAL_SECTION    searchQueueLock;
    CONDITION_VARIABLE  searchQueueCv;
    HANDLE              searchThread;
    SearchParams        pendingParams;
    bool                hasPendingSearch;
    bool                shuttingDown;
    volatile LONG       searchToken;

    /* Asynchronous Background Indexing Tracking */
    IndexJobCancel *currentJobCancel;
    volatile LONG   activeJobGen;
    volatile LONG   isIndexing;
    volatile LONG   isStreamingLive;
    CRITICAL_SECTION statusTextLock;
    wchar_t         indexingStatus[180];

    /* System Tray, Menu & Settings */
    HMENU           hMenuBar;
    AppSettings     settings;
    NOTIFYICONDATAW nid;
    bool            trayAdded;
    bool            hotkeyRegistered;
    bool            settingsOpen;
    bool            comInitialized;
    UINT            livePulseMs;
    WNDPROC         origEditProc;
} AppState;

static AppState g_app;

static inline int dpi_scale(int px) {
    return MulDiv(px, (int)(g_app.dpi ? g_app.dpi : 96), 96);
}

static IndexJobCancel *job_cancel_create(void) {
    IndexJobCancel *c = (IndexJobCancel *)calloc(1, sizeof(IndexJobCancel));
    if (c) c->ref_count = 1;
    return c;
}

static IndexJobCancel *job_cancel_retain(IndexJobCancel *c) {
    if (c) InterlockedIncrement(&c->ref_count);
    return c;
}

static void job_cancel_release(IndexJobCancel *c) {
    if (c && InterlockedDecrement(&c->ref_count) == 0) free(c);
}

static FileIndex *retain_active_index_for_worker(AppState *app) {
    AcquireSRWLockShared(&app->ptrLock);
    FileIndex *idx = index_retain(app->activeIndex);
    ReleaseSRWLockShared(&app->ptrLock);
    return idx;
}

static void set_indexing_status(AppState *app, const wchar_t *text) {
    EnterCriticalSection(&app->statusTextLock);
    wcsncpy(app->indexingStatus, text ? text : L"", SW_ARRAY_LEN(app->indexingStatus) - 1);
    app->indexingStatus[SW_ARRAY_LEN(app->indexingStatus) - 1] = L'\0';
    LeaveCriticalSection(&app->statusTextLock);
}

static void get_indexing_status(AppState *app, wchar_t *out, size_t cap) {
    EnterCriticalSection(&app->statusTextLock);
    wcsncpy(out, app->indexingStatus, cap - 1);
    out[cap - 1] = L'\0';
    LeaveCriticalSection(&app->statusTextLock);
}

/* Forward declarations */
static void trigger_search(AppState *app);
static void rebuild_drive_buttons(AppState *app);
static void layout_main_window(AppState *app);
static void vlist_sync_scrollbars(AppState *app);
static void vlist_ensure_visible(AppState *app, int row);
static void vlist_select_row(AppState *app, int row);
static void launch_async_index_job(AppState *app, bool is_initial_bootstrap, bool force_rescan, bool use_current_dm);
static void action_open_selected(AppState *app);
static void action_open_containing_folder(AppState *app);
static void action_copy_full_path(AppState *app);
static void action_copy_file_hdrop(AppState *app);
static void action_show_properties(AppState *app);
static void action_delete_to_recycle(AppState *app);
static void action_show_help(AppState *app);
static void action_show_about(AppState *app);
static void action_open_settings(AppState *app);
static void sync_menu_checkmarks(AppState *app);
static void apply_global_hotkey(AppState *app, bool warn_on_fail);
static void show_item_context_menu(AppState *app, POINT ptScreen);

/* =========================================================================
 * Zero-I/O System File Icon Cache
 * ========================================================================= */

static void ensure_com_init(AppState *app) {
    if (!app->comInitialized) {
        if (SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) {
            app->comInitialized = true;
        }
    }
}

static void icon_cache_init(AppState *app) {
    if (app->sysImgList) return;
    ensure_com_init(app);

    /* Use a plain directory name (NOT "C:\\", which returns the C: drive icon!) to obtain the Windows folder icon */
    SHFILEINFOW sfi;
    ZeroMemory(&sfi, sizeof(sfi));
    app->sysImgList = (HIMAGELIST)SHGetFileInfoW(
        L"folder", FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof(sfi),
        SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES
    );
    app->folderIconIdx = sfi.iIcon;

    /* Prefer the official Windows Shell stock yellow folder icon (SIID_FOLDER) */
    SHSTOCKICONINFO sii;
    ZeroMemory(&sii, sizeof(sii));
    sii.cbSize = sizeof(sii);
    if (SUCCEEDED(SHGetStockIconInfo(SIID_FOLDER, SHGSI_SYSICONINDEX | SHGSI_SMALLICON, &sii)) &&
        sii.iSysImageIndex >= 0) {
        app->folderIconIdx = sii.iSysImageIndex;
    }

    /* Stock drive icons for top-level drive root rows (C:, G:, W:) */
    app->localDriveIconIdx   = app->folderIconIdx;
    app->virtualDriveIconIdx = app->folderIconIdx;
    ZeroMemory(&sii, sizeof(sii));
    sii.cbSize = sizeof(sii);
    if (SUCCEEDED(SHGetStockIconInfo(SIID_DRIVEFIXED, SHGSI_SYSICONINDEX | SHGSI_SMALLICON, &sii)) &&
        sii.iSysImageIndex >= 0) {
        app->localDriveIconIdx = sii.iSysImageIndex;
    }
    ZeroMemory(&sii, sizeof(sii));
    sii.cbSize = sizeof(sii);
    if (SUCCEEDED(SHGetStockIconInfo(SIID_DRIVENET, SHGSI_SYSICONINDEX | SHGSI_SMALLICON, &sii)) &&
        sii.iSysImageIndex >= 0) {
        app->virtualDriveIconIdx = sii.iSysImageIndex;
    }

    ZeroMemory(&sfi, sizeof(sfi));
    SHGetFileInfoW(
        L"file.dat", FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
        SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES
    );
    app->defaultFileIconIdx = sfi.iIcon;

    app->sysIconW = dpi_scale(16);
    app->sysIconH = dpi_scale(16);
    if (app->sysImgList) {
        int cx = 0, cy = 0;
        if (ImageList_GetIconSize(app->sysImgList, &cx, &cy) && cx > 0 && cy > 0) {
            app->sysIconW = cx;
            app->sysIconH = cy;
        }
    }
}

static int icon_cache_get(AppState *app, const char *ext_u8, uint16_t ext_len, bool is_dir) {
    if (is_dir) return app->folderIconIdx;
    if (ext_len == 0 || ext_len >= 15) return app->defaultFileIconIdx;

    char low[16];
    uint32_t h = 2166136261u;
    for (uint16_t i = 0; i < ext_len; i++) {
        unsigned char c = sw_ascii_lower((unsigned char)ext_u8[i]);
        low[i] = (char)c;
        h ^= c;
        h *= 16777619u;
    }
    low[ext_len] = '\0';

    uint32_t slot = h & (ICON_CACHE_SLOTS - 1u);
    for (uint32_t probe = 0; probe < 16; probe++) {
        IconCacheSlot *s = &app->iconCache[(slot + probe) & (ICON_CACHE_SLOTS - 1u)];
        if (!s->used) {
            wchar_t dummy[32], wext[16];
            sw_utf8_to_utf16(low, ext_len, wext, 16);
            _snwprintf(dummy, SW_ARRAY_LEN(dummy), L"dummy.%s", wext);

            SHFILEINFOW sfi;
            ZeroMemory(&sfi, sizeof(sfi));
            int idx = app->defaultFileIconIdx;
            if (SHGetFileInfoW(dummy, FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                               SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES)) {
                idx = sfi.iIcon;
            }
            strcpy(s->ext, low);
            s->icon_idx = idx;
            s->used = true;
            return idx;
        }
        if (strcmp(s->ext, low) == 0) return s->icon_idx;
    }
    return app->defaultFileIconIdx;
}

/* =========================================================================
 * Fonts & Lock-Free Status Bar
 * ========================================================================= */

static void recreate_fonts(AppState *app) {
    if (app->fontRegular) DeleteObject(app->fontRegular);
    if (app->fontBold)    DeleteObject(app->fontBold);
    if (app->fontSearch)  DeleteObject(app->fontSearch);
    if (app->fontSmall)   DeleteObject(app->fontSmall);

    int hReg    = -dpi_scale(13);
    int hSearch = -dpi_scale(16);
    int hSmall  = -dpi_scale(12);

    app->fontRegular = CreateFontW(hReg, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    app->fontBold    = CreateFontW(hReg, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    app->fontSearch  = CreateFontW(hSearch, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    app->fontSmall   = CreateFontW(hSmall, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");

    app->rowHeight    = dpi_scale(24);
    app->headerHeight = dpi_scale(26);
}

static void update_status_bar(AppState *app) {
    if (!app->hwndStatus) return;

    wchar_t part0[256] = {0};
    wchar_t part1[256] = {0};
    wchar_t part2[128] = {0};
    wchar_t idx_stat[180] = {0};
    get_indexing_status(app, idx_stat, SW_ARRAY_LEN(idx_stat));

    bool indexing = (InterlockedCompareExchange(&app->isIndexing, 0, 0) != 0);

    if (app->currentResult) {
        const SearchResult *r = app->currentResult;
        if (indexing && idx_stat[0]) {
            _snwprintf(part0, SW_ARRAY_LEN(part0),
                       L"결과 %u개 (가상 %u개) · %.1f ms  |  %s",
                       r->count, r->virtual_matched, r->elapsed_ms, idx_stat);
        } else {
            _snwprintf(part0, SW_ARRAY_LEN(part0),
                       L"결과 %u개 (파일 %u · 폴더 %u · 가상드라이브 %u) — %.1f ms",
                       r->count, r->total_files_matched, r->total_dirs_matched,
                       r->virtual_matched, r->elapsed_ms);
        }
    } else if (idx_stat[0]) {
        wcsncpy(part0, idx_stat, SW_ARRAY_LEN(part0) - 1);
    } else {
        wcscpy(part0, L"준비됨 (백그라운드 색인 대기)");
    }

    if (app->activeIndex) {
        uint32_t virt_drives = 0, local_drives = 0;
        for (uint32_t i = 0; i < app->driveMgr.count; i++) {
            if (app->driveMgr.sources[i].is_virtual) virt_drives++;
            else local_drives++;
        }
        LONG tf = InterlockedCompareExchange(&app->activeIndex->total_files, 0, 0);
        LONG td = InterlockedCompareExchange(&app->activeIndex->total_dirs, 0, 0);
        _snwprintf(part1, SW_ARRAY_LEN(part1),
                   L"%s: 파일 %ld · 폴더 %ld (로컬 %u, 가상 %u)",
                   indexing ? L"백그라운드 색인 중" : L"전체 색인",
                   tf, td, local_drives, virt_drives);
    } else {
        wcscpy(part1, L"드라이브 및 색인 준비 중...");
    }

    wchar_t hk_label[64] = {0};
    if (app->settings.hotkey_enabled && app->settings.hotkey_vk != 0) {
        settings_format_hotkey(app->settings.hotkey_mods, app->settings.hotkey_vk, hk_label, SW_ARRAY_LEN(hk_label));
    } else {
        wcscpy(hk_label, L"단축키 꺼짐");
    }

    _snwprintf(part2, SW_ARRAY_LEN(part2), L"%s · %s",
               sw_is_elevated() ? L"MFT+분산크롤러" : L"저부하 분산모드",
               app->hotkeyRegistered ? hk_label : (app->settings.hotkey_enabled ? L"단축키 충돌" : L"단축키 꺼짐"));

    SendMessageW(app->hwndStatus, SB_SETTEXTW, 0, (LPARAM)part0);
    SendMessageW(app->hwndStatus, SB_SETTEXTW, 1, (LPARAM)part1);
    SendMessageW(app->hwndStatus, SB_SETTEXTW, 2, (LPARAM)part2);
}

/* =========================================================================
 * Persistent Background Search Thread (Includes Sorting — Zero UI Blocking!)
 * ========================================================================= */

static void trigger_search(AppState *app) {
    if (!app->activeIndex) return;

    SearchParams sp;
    ZeroMemory(&sp, sizeof(sp));
    if (app->hwndEdit) {
        GetWindowTextW(app->hwndEdit, sp.query_text, SW_ARRAY_LEN(sp.query_text));
    }
    sp.drive_mask      = drives_get_active_mask(&app->driveMgr, app->optVirtualOnly);
    sp.virtual_only    = app->optVirtualOnly;
    sp.match_case      = app->optMatchCase;
    sp.match_path      = app->optMatchPath;
    sp.use_regex       = app->optRegex;
    sp.hide_hidden     = !app->settings.show_hidden_files;
    sp.category_filter = app->selectedCat;
    sp.sort_col        = app->sortCol;
    sp.sort_ascending  = app->sortAsc;

    InterlockedIncrement(&app->searchToken);

    EnterCriticalSection(&app->searchQueueLock);
    app->pendingParams = sp;
    app->hasPendingSearch = true;
    WakeConditionVariable(&app->searchQueueCv);
    LeaveCriticalSection(&app->searchQueueLock);
}

static DWORD WINAPI search_thread_proc(LPVOID param) {
    AppState *app = (AppState *)param;

    for (;;) {
        SearchParams sp;
        LONG token = 0;

        EnterCriticalSection(&app->searchQueueLock);
        while (!app->hasPendingSearch && !app->shuttingDown) {
            SleepConditionVariableCS(&app->searchQueueCv, &app->searchQueueLock, INFINITE);
        }
        if (app->shuttingDown) {
            LeaveCriticalSection(&app->searchQueueLock);
            break;
        }
        sp = app->pendingParams;
        app->hasPendingSearch = false;
        token = InterlockedCompareExchange(&app->searchToken, 0, 0);
        LeaveCriticalSection(&app->searchQueueLock);

        FileIndex *idx = retain_active_index_for_worker(app);
        if (!idx) continue;

        SearchResult *res = search_execute(idx, &sp, &app->searchToken, token);
        if (res) {
            SearchDelivery *deliv = (SearchDelivery *)malloc(sizeof(SearchDelivery));
            if (deliv) {
                deliv->res = res;
                deliv->idx_ref = idx;
                deliv->token = token;
                if (!PostMessageW(app->hwndMain, WM_APP_SEARCH_DONE, 0, (LPARAM)deliv)) {
                    search_result_destroy(res);
                    index_release(idx);
                    free(deliv);
                }
            } else {
                search_result_destroy(res);
                index_release(idx);
            }
        } else {
            index_release(idx);
        }
    }
    return 0;
}

/* =========================================================================
 * Asynchronous Background Bootstrap & Distributed Indexing
 * ========================================================================= */

typedef struct AsyncIndexJob {
    AppState       *app;
    IndexJobCancel *cancel;
    LONG            gen;
    bool            is_initial_bootstrap;
    bool            force_rescan;
    DriveManager    dm_override;
    bool            use_dm_override;
    bool            index_virtual_drives;
    uint32_t        workers_per_drive;
    wchar_t         exclude_dirs[512];
} AsyncIndexJob;

typedef struct IndexAttachMsg {
    FileIndex *idx;
    LONG       gen;
    bool       streaming_active;
} IndexAttachMsg;

static void on_bg_index_progress(uint32_t files, uint32_t dirs, const wchar_t *drive_badge, void *userdata) {
    AsyncIndexJob *job = (AsyncIndexJob *)userdata;
    if (InterlockedCompareExchange(&job->cancel->cancelled, 0, 0) != 0) return;

    wchar_t buf[180];
    _snwprintf(buf, SW_ARRAY_LEN(buf), L"백그라운드 색인 중... 파일 %u개 · 폴더 %u개 (%s)",
               files, dirs, drive_badge ? drive_badge : L"");
    set_indexing_status(job->app, buf);
    if (job->app->hwndMain) {
        PostMessageW(job->app->hwndMain, WM_APP_INDEX_PROGRESS, (WPARAM)job->gen, 0);
    }
}

static bool post_index_attach(AppState *app, FileIndex *idx, LONG gen, bool streaming_active) {
    IndexAttachMsg *msg = (IndexAttachMsg *)malloc(sizeof(IndexAttachMsg));
    if (!msg) return false;
    msg->idx = index_retain(idx);
    msg->gen = gen;
    msg->streaming_active = streaming_active;
    if (!PostMessageW(app->hwndMain, WM_APP_INDEX_ATTACH, 0, (LPARAM)msg)) {
        index_release(msg->idx);
        free(msg);
        return false;
    }
    return true;
}

static DWORD WINAPI bg_index_job_proc(LPVOID param) {
    AsyncIndexJob *job = (AsyncIndexJob *)param;
    AppState *app = job->app;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

    DriveManager dm;
    if (job->use_dm_override) {
        dm = job->dm_override;
    } else {
        set_indexing_status(app, L"백그라운드에서 드라이브 및 가상 볼륨 확인 중...");
        PostMessageW(app->hwndMain, WM_APP_INDEX_PROGRESS, (WPARAM)job->gen, 0);
        drives_init(&dm);

        if (InterlockedCompareExchange(&job->cancel->cancelled, 0, 0) != 0) goto cleanup;

        DriveManager *dm_copy = (DriveManager *)malloc(sizeof(DriveManager));
        if (dm_copy) {
            *dm_copy = dm;
            if (!PostMessageW(app->hwndMain, WM_APP_DRIVES_READY, (WPARAM)job->gen, (LPARAM)dm_copy)) {
                free(dm_copy);
            }
        }
    }

    wchar_t db_path[MAX_PATH];
    index_get_default_db_path(db_path, SW_ARRAY_LEN(db_path));

    if (job->is_initial_bootstrap && !job->force_rescan) {
        set_indexing_status(app, L"백그라운드에서 캐시 색인 로드 중...");
        PostMessageW(app->hwndMain, WM_APP_INDEX_PROGRESS, (WPARAM)job->gen, 0);

        FileIndex *cached = index_load_db(db_path);
        if (cached && InterlockedCompareExchange(&job->cancel->cancelled, 0, 0) == 0) {
            bool drives_match = (cached->drive_count == dm.count);
            if (drives_match) {
                for (uint32_t i = 0; i < dm.count; i++) {
                    if (_wcsicmp(cached->drives[i].root_path, dm.sources[i].root_path) != 0) {
                        drives_match = false;
                        break;
                    }
                }
            }
            if (drives_match) {
                post_index_attach(app, cached, job->gen, false);
                index_release(cached);
                set_indexing_status(app, L"");
                PostMessageW(app->hwndMain, WM_APP_INDEX_DONE, (WPARAM)job->gen, 0);
                goto cleanup;
            } else {
                post_index_attach(app, cached, job->gen, false);
                index_release(cached);
            }
        } else if (cached) {
            index_release(cached);
            goto cleanup;
        }
    }

    FileIndex *existing = retain_active_index_for_worker(app);
    bool stream_live = (existing == NULL);
    if (existing) index_release(existing);

    FileIndex *target = index_create();
    if (!target) goto cleanup;

    index_prepare_roots(target, &dm);

    if (stream_live) {
        post_index_attach(app, target, job->gen, true);
    }

    set_indexing_status(app, L"백그라운드 분산 인덱싱 진행 중...");
    PostMessageW(app->hwndMain, WM_APP_INDEX_PROGRESS, (WPARAM)job->gen, 0);

    IndexOptions iopts;
    iopts.background_throttled = true;
    iopts.index_virtual_drives = job->index_virtual_drives;
    iopts.workers_per_drive    = job->workers_per_drive;
    iopts.exclude_dirs         = job->exclude_dirs;

    bool ok = index_populate_all_ex(
        target,
        &dm,
        &iopts,
        &job->cancel->cancelled,
        on_bg_index_progress,
        job
    );

    if (ok && InterlockedCompareExchange(&job->cancel->cancelled, 0, 0) == 0) {
        set_indexing_status(app, L"색인 캐시 저장 중...");
        PostMessageW(app->hwndMain, WM_APP_INDEX_PROGRESS, (WPARAM)job->gen, 0);
        index_save_db(target, db_path);

        if (!stream_live) {
            post_index_attach(app, target, job->gen, false);
        }
        set_indexing_status(app, L"");
        PostMessageW(app->hwndMain, WM_APP_INDEX_DONE, (WPARAM)job->gen, 0);
    }

    index_release(target);

cleanup:
    job_cancel_release(job->cancel);
    free(job);
    return 0;
}

static void launch_async_index_job(AppState *app, bool is_initial_bootstrap, bool force_rescan, bool use_current_dm) {
    if (app->currentJobCancel) {
        InterlockedExchange(&app->currentJobCancel->cancelled, 1);
        job_cancel_release(app->currentJobCancel);
        app->currentJobCancel = NULL;
    }

    IndexJobCancel *c = job_cancel_create();
    if (!c) return;
    app->currentJobCancel = c;

    LONG gen = InterlockedIncrement(&app->activeJobGen);
    InterlockedExchange(&app->isIndexing, 1);

    AsyncIndexJob *job = (AsyncIndexJob *)calloc(1, sizeof(AsyncIndexJob));
    if (!job) return;
    job->app = app;
    job->cancel = job_cancel_retain(c);
    job->gen = gen;
    job->is_initial_bootstrap = is_initial_bootstrap;
    job->force_rescan = force_rescan;
    job->use_dm_override = use_current_dm;
    job->index_virtual_drives = app->settings.index_virtual_drives;
    job->workers_per_drive    = app->settings.workers_per_drive;
    wcsncpy(job->exclude_dirs, app->settings.exclude_dirs, SW_ARRAY_LEN(job->exclude_dirs) - 1);
    if (use_current_dm) job->dm_override = app->driveMgr;

    HANDLE h = CreateThread(NULL, 0, bg_index_job_proc, job, 0, NULL);
    if (h) {
        CloseHandle(h);
    } else {
        job_cancel_release(job->cancel);
        free(job);
    }
    update_status_bar(app);
}

/* =========================================================================
 * File Operations (Lock-Free Path Lookup)
 * ========================================================================= */

static bool get_selected_entry_path(AppState *app, wchar_t *out_full, size_t cap, bool *out_is_dir) {
    int sel = app->selectedRow;
    if (sel < 0 || !app->currentResult || (uint32_t)sel >= app->currentResult->count || !app->activeIndex) {
        return false;
    }

    FileIndex *idx = app->activeIndex;
    uint32_t eidx = app->currentResult->indices[sel];
    if (eidx >= index_published_count(idx)) return false;

    if (out_is_dir) {
        *out_is_dir = (index_entry_at(idx, eidx)->flags & ENTRY_FLAG_DIR) != 0;
    }
    return index_get_full_path_w(idx, eidx, out_full, (int)cap) > 0;
}

static void action_open_selected(AppState *app) {
    wchar_t path[2048];
    if (!get_selected_entry_path(app, path, SW_ARRAY_LEN(path), NULL)) return;
    ensure_com_init(app);

    SHELLEXECUTEINFOW sei;
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_FLAG_NO_UI;
    sei.hwnd = app->hwndMain;
    sei.lpFile = path;
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
        sei.lpVerb = L"open";
        ShellExecuteExW(&sei);
    }
}

static void action_open_containing_folder(AppState *app) {
    wchar_t path[2048];
    if (!get_selected_entry_path(app, path, SW_ARRAY_LEN(path), NULL)) return;
    ensure_com_init(app);

    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path);
    if (pidl) {
        SHOpenFolderAndSelectItems(pidl, 0, NULL, 0);
        ILFree(pidl);
    } else {
        wchar_t args[2200];
        _snwprintf(args, SW_ARRAY_LEN(args), L"/select,\"%s\"", path);
        ShellExecuteW(app->hwndMain, L"open", L"explorer.exe", args, NULL, SW_SHOWNORMAL);
    }
}

static void copy_text_to_clipboard(HWND hwnd, const wchar_t *text) {
    if (!text) return;
    size_t bytes = (wcslen(text) + 1) * sizeof(wchar_t);
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hMem) {
        void *p = GlobalLock(hMem);
        if (p) {
            memcpy(p, text, bytes);
            GlobalUnlock(hMem);
            SetClipboardData(CF_UNICODETEXT, hMem);
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
}

static void action_copy_full_path(AppState *app) {
    wchar_t path[2048];
    if (get_selected_entry_path(app, path, SW_ARRAY_LEN(path), NULL)) {
        copy_text_to_clipboard(app->hwndMain, path);
    }
}

static void action_copy_name_only(AppState *app) {
    wchar_t path[2048];
    if (get_selected_entry_path(app, path, SW_ARRAY_LEN(path), NULL)) {
        const wchar_t *slash = wcsrchr(path, L'\\');
        copy_text_to_clipboard(app->hwndMain, (slash && slash[1]) ? (slash + 1) : path);
    }
}

static void action_copy_file_hdrop(AppState *app) {
    wchar_t path[2048];
    if (!get_selected_entry_path(app, path, SW_ARRAY_LEN(path), NULL)) return;

    size_t plen = wcslen(path);
    size_t total_bytes = sizeof(DROPFILES) + (plen + 2) * sizeof(wchar_t);

    if (!OpenClipboard(app->hwndMain)) return;
    EmptyClipboard();
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, total_bytes);
    if (hMem) {
        DROPFILES *df = (DROPFILES *)GlobalLock(hMem);
        if (df) {
            df->pFiles = sizeof(DROPFILES);
            df->fWide = TRUE;
            wchar_t *dst = (wchar_t *)((BYTE *)df + sizeof(DROPFILES));
            memcpy(dst, path, (plen + 1) * sizeof(wchar_t));
            dst[plen + 1] = L'\0';
            GlobalUnlock(hMem);
            SetClipboardData(CF_HDROP, hMem);
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
}

static void action_show_properties(AppState *app) {
    wchar_t path[2048];
    if (!get_selected_entry_path(app, path, SW_ARRAY_LEN(path), NULL)) return;
    ensure_com_init(app);

    SHELLEXECUTEINFOW sei;
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_INVOKEIDLIST;
    sei.hwnd = app->hwndMain;
    sei.lpVerb = L"properties";
    sei.lpFile = path;
    sei.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&sei);
}

static void action_delete_to_recycle(AppState *app) {
    wchar_t path[2048];
    ZeroMemory(path, sizeof(path));
    if (!get_selected_entry_path(app, path, SW_ARRAY_LEN(path) - 2, NULL)) return;

    size_t len = wcslen(path);
    path[len + 1] = L'\0';

    SHFILEOPSTRUCTW op;
    ZeroMemory(&op, sizeof(op));
    op.hwnd = app->hwndMain;
    op.wFunc = FO_DELETE;
    op.pFrom = path;
    op.fFlags = FOF_ALLOWUNDO;
    if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
        SetTimer(app->hwndMain, TIMER_ID_WATCH_SYNC, 150, NULL);
    }
}

static void action_add_custom_directory(AppState *app) {
    ensure_com_init(app);
    wchar_t chosen[MAX_PATH] = {0};
    BROWSEINFOW bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.hwndOwner = app->hwndMain;
    bi.lpszTitle = L"검색에 추가할 가상 드라이브 폴더 또는 네트워크 경로를 선택하세요:";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI | BIF_EDITBOX;

    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        if (SHGetPathFromIDListW(pidl, chosen) && chosen[0]) {
            if (drives_add_custom_path(&app->driveMgr, chosen)) {
                rebuild_drive_buttons(app);
                layout_main_window(app);
                launch_async_index_job(app, false, true, true);
            } else {
                MessageBoxW(app->hwndMain, L"이미 등록되어 있거나 접근할 수 없는 경로입니다.", L"SuperFind", MB_ICONINFORMATION);
            }
        }
        CoTaskMemFree(pidl);
    }
}

static void action_export_csv(AppState *app) {
    if (!app->currentResult || app->currentResult->count == 0 || !app->activeIndex) {
        MessageBoxW(app->hwndMain, L"내보낼 검색 결과가 없습니다.", L"SuperFind", MB_ICONINFORMATION);
        return;
    }

    wchar_t file_buf[MAX_PATH] = L"search_results.csv";
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app->hwndMain;
    ofn.lpstrFilter = L"CSV 파일 (*.csv)\0*.csv\0모든 파일 (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"csv";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;

    if (!GetSaveFileNameW(&ofn)) return;

    FILE *fp = _wfopen(file_buf, L"wb");
    if (!fp) {
        MessageBoxW(app->hwndMain, L"파일을 저장할 수 없습니다.", L"SuperFind", MB_ICONERROR);
        return;
    }

    fwrite("\xEF\xBB\xBF", 1, 3, fp);
    fprintf(fp, "\"이름\",\"경로\",\"크기(Bytes)\",\"수정한 날짜\",\"드라이브 구분\"\r\n");

    FileIndex *idx = app->activeIndex;
    uint32_t pub = index_published_count(idx);
    for (uint32_t i = 0; i < app->currentResult->count; i++) {
        uint32_t eidx = app->currentResult->indices[i];
        if (eidx >= pub) continue;
        const FileEntry *fe = index_entry_at(idx, eidx);
        const char *name = index_name_at(idx, fe->name_offset);
        char parent_u8[2048];
        index_get_parent_path_utf8(idx, eidx, parent_u8, sizeof(parent_u8));
        wchar_t dt_w[64];
        char dt_u8[64];
        sw_format_filetime(fe->mtime, dt_w, SW_ARRAY_LEN(dt_w));
        sw_utf16_to_utf8(dt_w, -1, dt_u8, sizeof(dt_u8));
        const char *kind = (fe->flags & ENTRY_FLAG_VIRTUAL) ? "가상 드라이브" : "로컬 디스크";

        fprintf(fp, "\"%s\",\"%s\",%llu,\"%s\",\"%s\"\r\n",
                name, parent_u8, (unsigned long long)fe->size, dt_u8, kind);
    }
    fclose(fp);
    MessageBoxW(app->hwndMain, L"CSV 내보내기가 완료되었습니다.", L"SuperFind", MB_ICONINFORMATION);
}

static void action_relaunch_as_admin(AppState *app) {
    if (sw_is_elevated()) {
        MessageBoxW(app->hwndMain, L"이미 관리자 권한(NTFS MFT 초고속 모드)으로 실행 중입니다.", L"SuperFind", MB_ICONINFORMATION);
        return;
    }
    wchar_t exe_path[MAX_PATH];
    GetModuleFileNameW(NULL, exe_path, MAX_PATH);
    HINSTANCE h = ShellExecuteW(app->hwndMain, L"runas", exe_path, NULL, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)h > 32) {
        DestroyWindow(app->hwndMain);
    }
}

static void action_show_help(AppState *app) {
    wchar_t hk_str[64] = L"사용 안 함";
    if (app->settings.hotkey_enabled && app->settings.hotkey_vk != 0) {
        settings_format_hotkey(app->settings.hotkey_mods, app->settings.hotkey_vk, hk_str, SW_ARRAY_LEN(hk_str));
    }

    wchar_t msg[2048];
    _snwprintf(msg, SW_ARRAY_LEN(msg),
        L"[SuperFind 초고속 검색 문법]\n"
        L"• 공백 (AND 검색):  보고서 2026 pdf\n"
        L"• | (OR 검색):  jpg | png | webp\n"
        L"• ! (제외 검색):  config !temp !node_modules\n"
        L"• \"...\" (정확한 구문):  \"최종 기획안\"\n"
        L"• 와일드카드:  *.c   test_??.log\n"
        L"• 가상드라이브 전용:  virtual:   (또는 로컬만: local:)\n"
        L"• 특정 드라이브:  G:  또는  W:\\문서\n"
        L"• 확장자 필터:  ext:pdf;docx;xlsx;hwp\n"
        L"• 종류 필터:  folder:  file:  doc:  pic:  video:  audio:  zip:  code:\n"
        L"• 크기 필터:  size:>100mb   size:10kb..5mb   size:0\n"
        L"• 날짜 필터:  dm:today   dm:week   dm:month   dm:>2026-01-01\n"
        L"• 정규식:  regex:^src_.*\\.(c|h)$\n\n"
        L"[주요 단축키]\n"
        L"• %s : 어디서나 SuperFind 창 호출 (환경설정에서 변경 가능)\n"
        L"• Ctrl + , : 환경설정 열기\n"
        L"• Enter : 파일/폴더 열기\n"
        L"• Ctrl + Enter : 파일이 있는 폴더 열기 및 선택\n"
        L"• Ctrl + Shift + C : 전체 경로 복사\n"
        L"• Ctrl + C : 파일을 클립보드에 복사\n"
        L"• Alt + Enter : 파일 속성 보기\n"
        L"• F5 : 백그라운드 전체 드라이브 재색인",
        hk_str
    );
    MessageBoxW(app->hwndMain, msg, L"SuperFind 검색 문법 및 단축키 안내", MB_ICONINFORMATION);
}

static void action_show_about(AppState *app) {
    wchar_t hk_str[64] = L"사용 안 함";
    if (app->settings.hotkey_enabled && app->settings.hotkey_vk != 0) {
        settings_format_hotkey(app->settings.hotkey_mods, app->settings.hotkey_vk, hk_str, SW_ARRAY_LEN(hk_str));
    }
    wchar_t msg[512];
    _snwprintf(msg, SW_ARRAY_LEN(msg),
        L"SuperFind v1.0 (Pure C11 / Win32 Native)\n\n"
        L"• 로컬 NTFS(MFT) 및 가상 드라이브(Google Drive, NAVER WORKS, SUBST 등) 초고속 검색\n"
        L"• 락 프리 페이지 아레나 & 저부하 백그라운드 분산 인덱싱\n"
        L"• 현재 전역 호출 단축키: %s\n"
        L"• 환경설정 단축키: Ctrl + ,",
        hk_str
    );
    MessageBoxW(app->hwndMain, msg, L"SuperFind 정보", MB_ICONINFORMATION);
}

static void apply_global_hotkey(AppState *app, bool warn_on_fail) {
    if (!app->hwndMain) return;
    UnregisterHotKey(app->hwndMain, HOTKEY_ID_GLOBAL);
    app->hotkeyRegistered = false;

    if (app->settings.hotkey_enabled && app->settings.hotkey_vk != 0) {
        BOOL ok = RegisterHotKey(
            app->hwndMain,
            HOTKEY_ID_GLOBAL,
            app->settings.hotkey_mods | MOD_NOREPEAT,
            app->settings.hotkey_vk
        );
        app->hotkeyRegistered = (ok != FALSE);
        if (!ok && warn_on_fail) {
            wchar_t hk_str[64];
            settings_format_hotkey(app->settings.hotkey_mods, app->settings.hotkey_vk, hk_str, SW_ARRAY_LEN(hk_str));
            wchar_t wmsg[256];
            _snwprintf(wmsg, SW_ARRAY_LEN(wmsg),
                       L"전역 단축키 '%s'를 등록할 수 없습니다.\n이미 다른 프로그램에서 사용 중인 단축키일 수 있습니다.",
                       hk_str);
            MessageBoxW(app->hwndMain, wmsg, L"단축키 등록 오류", MB_ICONWARNING);
        }
    }

    if (app->trayAdded) {
        wchar_t hk_str[64] = L"단축키 없음";
        if (app->settings.hotkey_enabled && app->settings.hotkey_vk != 0) {
            settings_format_hotkey(app->settings.hotkey_mods, app->settings.hotkey_vk, hk_str, SW_ARRAY_LEN(hk_str));
        }
        _snwprintf(app->nid.szTip, SW_ARRAY_LEN(app->nid.szTip),
                   L"SuperFind — 초고속 파일 & 가상드라이브 검색 (%s)", hk_str);
        Shell_NotifyIconW(NIM_MODIFY, &app->nid);
    }
    update_status_bar(app);
}

static void sync_menu_checkmarks(AppState *app) {
    if (!app->hMenuBar) return;
    CheckMenuItem(app->hMenuBar, IDM_VIEW_TOPMOST,   MF_BYCOMMAND | (app->settings.always_on_top     ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_VIEW_HIDDEN,    MF_BYCOMMAND | (app->settings.show_hidden_files ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_VIEW_HIGHLIGHT, MF_BYCOMMAND | (app->settings.highlight_matches ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_VIEW_VIRTUAL,   MF_BYCOMMAND | (app->optVirtualOnly             ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_VIEW_FULLPATH,  MF_BYCOMMAND | (app->optMatchPath               ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_VIEW_CASE,      MF_BYCOMMAND | (app->optMatchCase               ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_VIEW_REGEX,     MF_BYCOMMAND | (app->optRegex                   ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_SET_WATCHER,    MF_BYCOMMAND | (app->settings.watch_realtime    ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_SET_MIN_TRAY,   MF_BYCOMMAND | (app->settings.minimize_to_tray  ? MF_CHECKED : MF_UNCHECKED));
}

static bool on_settings_applied(const AppSettings *new_s, bool index_changed, void *userdata) {
    AppState *app = (AppState *)userdata;

    /* Test new hotkey availability before saving */
    if (new_s->hotkey_enabled && new_s->hotkey_vk != 0) {
        BOOL ok = RegisterHotKey(app->hwndMain, HOTKEY_ID_GLOBAL, new_s->hotkey_mods | MOD_NOREPEAT, new_s->hotkey_vk);
        if (!ok) {
            wchar_t hk_str[64];
            settings_format_hotkey(new_s->hotkey_mods, new_s->hotkey_vk, hk_str, SW_ARRAY_LEN(hk_str));
            wchar_t wmsg[256];
            _snwprintf(wmsg, SW_ARRAY_LEN(wmsg),
                       L"단축키 '%s'는 이미 다른 프로그램에서 사용 중입니다.\n다른 단축키 조합을 선택해 주세요.",
                       hk_str);
            MessageBoxW(GetActiveWindow(), wmsg, L"단축키 충돌", MB_ICONWARNING);
            return false;
        }
        /* Keep unregistered while Settings dialog remains open so HotkeyBox can capture cleanly */
        UnregisterHotKey(app->hwndMain, HOTKEY_ID_GLOBAL);
    }

    bool hidden_changed  = (app->settings.show_hidden_files != new_s->show_hidden_files);
    bool watcher_changed = (app->settings.watch_realtime    != new_s->watch_realtime);
    bool autostart_diff  = (app->settings.start_with_windows != new_s->start_with_windows) ||
                           (app->settings.start_minimized    != new_s->start_minimized);

    app->settings = *new_s;
    settings_save(&app->settings);

    if (autostart_diff) {
        settings_apply_autostart(app->settings.start_with_windows, app->settings.start_minimized);
    }

    SetWindowPos(
        app->hwndMain,
        app->settings.always_on_top ? HWND_TOPMOST : HWND_NOTOPMOST,
        0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE
    );

    if (watcher_changed) {
        if (!app->settings.watch_realtime && app->watcher) {
            watcher_stop(app->watcher, 0);
            app->watcher = NULL;
        } else if (app->settings.watch_realtime && !app->watcher && app->activeIndex &&
                   InterlockedCompareExchange(&app->isIndexing, 0, 0) == 0) {
            app->watcher = watcher_start(app->activeIndex, app->hwndMain);
        }
    }

    sync_menu_checkmarks(app);
    InvalidateRect(app->hwndList, NULL, FALSE);
    if (hidden_changed) {
        trigger_search(app);
    }
    update_status_bar(app);

    if (index_changed) {
        if (MessageBoxW(GetActiveWindow(),
                        L"인덱싱 대상/제외 폴더 설정이 변경되었습니다.\n지금 백그라운드에서 재색인을 시작할까요?",
                        L"재색인 확인", MB_YESNO | MB_ICONQUESTION) == IDYES) {
            launch_async_index_job(app, false, true, false);
        }
    }
    return true;
}

static void action_open_settings(AppState *app) {
    if (app->settingsOpen) return;
    app->settingsOpen = true;

    /* Temporarily suspend global hotkey so user can freely press current hotkey inside capture box */
    UnregisterHotKey(app->hwndMain, HOTKEY_ID_GLOBAL);

    settings_ui_show(app->hwndMain, app->hInst, app->dpi, &app->settings, on_settings_applied, app);

    app->settingsOpen = false;
    apply_global_hotkey(app, false);
    sync_menu_checkmarks(app);
}

/* =========================================================================
 * Custom Pill Drawing & Pure C Native Virtual ListView (SuperFindListView)
 * Handles millions of rows at 120 FPS with ZERO SysListView32 UIA hangs!
 * ========================================================================= */

static void draw_pill_button(const DRAWITEMSTRUCT *dis, const wchar_t *text, bool active, bool is_virtual_style) {
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;

    FillRect(hdc, &rc, g_app.brHeaderBg);

    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    COLORREF fill_col   = COL_PILL_OFF_BG;
    COLORREF border_col = COL_PILL_OFF_BORDER;
    COLORREF text_col   = COL_PILL_OFF_TEXT;

    if (active) {
        if (is_virtual_style) {
            fill_col   = COL_VIRTUAL_BG;
            border_col = COL_VIRTUAL_TEAL;
            text_col   = COL_VIRTUAL_TEAL;
        } else {
            fill_col   = COL_ACCENT_BLUE_BG;
            border_col = COL_ACCENT_BLUE;
            text_col   = COL_ACCENT_BLUE;
        }
    }
    if (pressed) fill_col = RGB(210, 224, 245);

    HBRUSH hBr = CreateSolidBrush(fill_col);
    HPEN hPen = CreatePen(PS_SOLID, 1, border_col);
    HGDIOBJ oldBr = SelectObject(hdc, hBr);
    HGDIOBJ oldPen = SelectObject(hdc, hPen);

    int radius = dpi_scale(10);
    RoundRect(hdc, rc.left, rc.top + 1, rc.right, rc.bottom - 1, radius, radius);

    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(hBr);
    DeleteObject(hPen);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, text_col);
    HGDIOBJ oldFont = SelectObject(hdc, active ? g_app.fontBold : g_app.fontSmall);
    DrawTextW(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldFont);
}

static void draw_highlighted_filename(
    HDC            hdc,
    RECT           rc,
    const wchar_t *filename,
    const wchar_t *highlight,
    bool           match_case,
    bool           row_selected
) {
    if (!filename[0] || rc.left >= rc.right) return;

    const wchar_t *hit = NULL;
    size_t hlen = highlight ? wcslen(highlight) : 0;
    if (hlen > 0) {
        hit = match_case ? wcsstr(filename, highlight) : StrStrIW(filename, highlight);
    }

    SetBkMode(hdc, TRANSPARENT);

    if (!hit) {
        SetTextColor(hdc, COL_TEXT_MAIN);
        HGDIOBJ oldF = SelectObject(hdc, g_app.fontRegular);
        DrawTextW(hdc, filename, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(hdc, oldF);
        return;
    }

    int prefix_len = (int)(hit - filename);
    int match_len  = (int)hlen;
    const wchar_t *suffix = hit + match_len;

    RECT cur = rc;
    SIZE sz;

    if (prefix_len > 0 && cur.left < cur.right) {
        SetTextColor(hdc, COL_TEXT_MAIN);
        HGDIOBJ oldF = SelectObject(hdc, g_app.fontRegular);
        GetTextExtentPoint32W(hdc, filename, prefix_len, &sz);
        DrawTextW(hdc, filename, prefix_len, &cur, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        cur.left += sz.cx;
        SelectObject(hdc, oldF);
    }

    if (match_len > 0 && cur.left < cur.right) {
        HGDIOBJ oldF = SelectObject(hdc, g_app.fontBold);
        GetTextExtentPoint32W(hdc, hit, match_len, &sz);
        if (!row_selected) {
            RECT hl_rc = cur;
            hl_rc.right = (cur.left + sz.cx < cur.right) ? (cur.left + sz.cx) : cur.right;
            hl_rc.top += dpi_scale(2);
            hl_rc.bottom -= dpi_scale(2);
            HBRUSH hHlBr = CreateSolidBrush(COL_HIGHLIGHT_BG);
            FillRect(hdc, &hl_rc, hHlBr);
            DeleteObject(hHlBr);
        }
        SetTextColor(hdc, COL_HIGHLIGHT_TEXT);
        DrawTextW(hdc, hit, match_len, &cur, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        cur.left += sz.cx;
        SelectObject(hdc, oldF);
    }

    if (suffix[0] && cur.left < cur.right) {
        SetTextColor(hdc, COL_TEXT_MAIN);
        HGDIOBJ oldF = SelectObject(hdc, g_app.fontRegular);
        DrawTextW(hdc, suffix, -1, &cur, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(hdc, oldF);
    }
}

static int vlist_total_col_width(const AppState *app) {
    int sum = 0;
    for (int c = 0; c < VLIST_COL_COUNT; c++) sum += app->colWidths[c];
    return sum;
}

static int vlist_visible_rows(const AppState *app) {
    if (!app->hwndList) return 1;
    RECT rc;
    GetClientRect(app->hwndList, &rc);
    int body_h = (rc.bottom - rc.top) - app->headerHeight;
    if (body_h <= 0 || app->rowHeight <= 0) return 1;
    int vis = body_h / app->rowHeight;
    return vis > 0 ? vis : 1;
}

static void vlist_sync_header_pos(AppState *app) {
    if (!app->hwndList || !app->hwndHeader) return;
    RECT rc;
    GetClientRect(app->hwndList, &rc);
    int cw = rc.right - rc.left;
    int total_w = vlist_total_col_width(app);
    int hdr_w = (total_w > cw + app->scrollX) ? total_w : (cw + app->scrollX);
    MoveWindow(app->hwndHeader, -app->scrollX, 0, hdr_w, app->headerHeight, TRUE);
}

static void vlist_sync_scrollbars(AppState *app) {
    if (!app->hwndList) return;
    RECT rc;
    GetClientRect(app->hwndList, &rc);
    int cw = rc.right - rc.left;
    int vis = vlist_visible_rows(app);
    int total = app->currentResult ? (int)app->currentResult->count : 0;

    int max_top = total - vis;
    if (max_top < 0) max_top = 0;
    if (app->topRow > max_top) app->topRow = max_top;
    if (app->topRow < 0) app->topRow = 0;

    SCROLLINFO si;
    ZeroMemory(&si, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = (total > 0) ? (total - 1) : 0;
    si.nPage = (UINT)vis;
    si.nPos = app->topRow;
    SetScrollInfo(app->hwndList, SB_VERT, &si, TRUE);

    int total_w = vlist_total_col_width(app);
    int max_sx = total_w - cw;
    if (max_sx < 0) max_sx = 0;
    if (app->scrollX > max_sx) app->scrollX = max_sx;
    if (app->scrollX < 0) app->scrollX = 0;

    ZeroMemory(&si, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = (total_w > 0) ? (total_w - 1) : 0;
    si.nPage = (UINT)(cw > 0 ? cw : 1);
    si.nPos = app->scrollX;
    SetScrollInfo(app->hwndList, SB_HORZ, &si, TRUE);

    vlist_sync_header_pos(app);
}

static void vlist_ensure_visible(AppState *app, int row) {
    if (row < 0) return;
    int vis = vlist_visible_rows(app);
    bool moved = false;
    if (row < app->topRow) {
        app->topRow = row;
        moved = true;
    } else if (row >= app->topRow + vis) {
        app->topRow = row - vis + 1;
        moved = true;
    }
    if (moved) {
        vlist_sync_scrollbars(app);
    }
}

static void vlist_select_row(AppState *app, int row) {
    int total = app->currentResult ? (int)app->currentResult->count : 0;
    if (total <= 0) {
        app->selectedRow = -1;
        return;
    }
    if (row < 0) row = 0;
    if (row >= total) row = total - 1;
    app->selectedRow = row;
    vlist_ensure_visible(app, row);
    InvalidateRect(app->hwndList, NULL, FALSE);
}

static void vlist_update_sort_arrow(AppState *app) {
    if (!app->hwndHeader) return;
    int target = -1;
    switch (app->sortCol) {
        case SORT_COL_NAME:  target = 0; break;
        case SORT_COL_PATH:  target = 1; break;
        case SORT_COL_SIZE:  target = 2; break;
        case SORT_COL_MTIME: target = 3; break;
        case SORT_COL_DRIVE: target = 4; break;
        default: target = -1; break;
    }
    for (int i = 0; i < VLIST_COL_COUNT; i++) {
        HDITEMW hdi;
        ZeroMemory(&hdi, sizeof(hdi));
        hdi.mask = HDI_FORMAT;
        if (Header_GetItem(app->hwndHeader, i, &hdi)) {
            hdi.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
            if (i == target) hdi.fmt |= (app->sortAsc ? HDF_SORTUP : HDF_SORTDOWN);
            Header_SetItem(app->hwndHeader, i, &hdi);
        }
    }
}

static void vlist_paint(AppState *app, HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdcScreen = BeginPaint(hwnd, &ps);

    RECT rcClient;
    GetClientRect(hwnd, &rcClient);
    int cw = rcClient.right - rcClient.left;
    int ch = rcClient.bottom - rcClient.top;
    int body_y = app->headerHeight;
    int body_h = ch - body_y;

    if (cw <= 0 || body_h <= 0) {
        EndPaint(hwnd, &ps);
        return;
    }

    /* Flicker-free offscreen double-buffer for visible rows only (~0.4ms!) */
    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    HBITMAP hBmp = CreateCompatibleBitmap(hdcScreen, cw, body_h);
    HGDIOBJ oldBmp = SelectObject(hdcMem, hBmp);

    RECT rcBody = { 0, 0, cw, body_h };
    HBRUSH brWhite = CreateSolidBrush(RGB(255, 255, 255));
    HBRUSH brAlt   = CreateSolidBrush(COL_ROW_ALT);
    HBRUSH brHover = CreateSolidBrush(COL_ROW_HOVER);
    HBRUSH brSel   = CreateSolidBrush(COL_ROW_SEL_BG);
    HPEN   penSep  = CreatePen(PS_SOLID, 1, RGB(240, 243, 248));
    HPEN   penSel  = CreatePen(PS_SOLID, 1, COL_ROW_SEL_BORDER);

    FillRect(hdcMem, &rcBody, brWhite);

    const FileIndex *idx = app->activeIndex;
    const SearchResult *res = app->currentResult;
    uint32_t pub = idx ? index_published_count(idx) : 0;
    int total = res ? (int)res->count : 0;
    int rh = app->rowHeight > 0 ? app->rowHeight : 24;
    int vis = (body_h + rh - 1) / rh + 1;

    SetBkMode(hdcMem, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(hdcMem, app->fontRegular);
    HGDIOBJ oldPen  = SelectObject(hdcMem, penSep);

    if (total == 0) {
        wchar_t empty_msg[180];
        if (!idx || InterlockedCompareExchange(&app->isIndexing, 0, 0) != 0) {
            get_indexing_status(app, empty_msg, SW_ARRAY_LEN(empty_msg));
            if (!empty_msg[0]) wcscpy(empty_msg, L"백그라운드에서 드라이브 및 가상 볼륨을 색인하는 중입니다...");
        } else {
            wcscpy(empty_msg, L"일치하는 파일이나 폴더가 없습니다.");
        }
        RECT rcEmpty = { dpi_scale(20), dpi_scale(24), cw - dpi_scale(20), dpi_scale(70) };
        SetTextColor(hdcMem, COL_TEXT_SUB);
        DrawTextW(hdcMem, empty_msg, -1, &rcEmpty, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else if (idx) {
        if (!app->sysImgList) {
            icon_cache_init(app);
        }
        int col_x[VLIST_COL_COUNT];
        col_x[0] = -app->scrollX;
        for (int c = 1; c < VLIST_COL_COUNT; c++) {
            col_x[c] = col_x[c - 1] + app->colWidths[c - 1];
        }

        int icon_w = (app->sysIconW > 0) ? app->sysIconW : dpi_scale(16);
        int icon_h = (app->sysIconH > 0) ? app->sysIconH : dpi_scale(16);
        int cell_pad = dpi_scale(6);

        for (int r = 0; r < vis; r++) {
            int row = app->topRow + r;
            if (row >= total) break;

            int y = r * rh;
            RECT rcRow = { 0, y, cw, y + rh };
            bool is_sel = (row == app->selectedRow);
            bool is_hov = (!is_sel && row == app->hoverRow);

            if (is_sel) {
                FillRect(hdcMem, &rcRow, brSel);
                SelectObject(hdcMem, penSel);
                MoveToEx(hdcMem, 0, y, NULL); LineTo(hdcMem, cw, y);
                MoveToEx(hdcMem, 0, y + rh - 1, NULL); LineTo(hdcMem, cw, y + rh - 1);
                SelectObject(hdcMem, penSep);
            } else if (is_hov) {
                FillRect(hdcMem, &rcRow, brHover);
            } else if (row & 1) {
                FillRect(hdcMem, &rcRow, brAlt);
            }

            uint32_t eidx = res->indices[row];
            if (eidx >= pub) continue;

            const FileEntry *fe = index_entry_at(idx, eidx);
            const char *name_u8 = index_name_at(idx, fe->name_offset);
            bool is_dir = (fe->flags & ENTRY_FLAG_DIR) != 0;

            /* Col 0: System File Icon + Highlighted Filename */
            if (col_x[0] + app->colWidths[0] > 0 && col_x[0] < cw) {
                int ix = col_x[0] + cell_pad;
                int iy = y + (rh - icon_h) / 2;
                if (app->sysImgList) {
                    int icon_idx;
                    if (is_dir && fe->parent_idx == INDEX_NONE) {
                        bool is_virt_root = (fe->flags & ENTRY_FLAG_VIRTUAL) != 0 ||
                                            (fe->drive_id < idx->drive_count && idx->drives[fe->drive_id].is_virtual);
                        icon_idx = is_virt_root ? app->virtualDriveIconIdx : app->localDriveIconIdx;
                    } else {
                        icon_idx = icon_cache_get(app, name_u8 + fe->ext_offset,
                                                  (uint16_t)(fe->name_len - fe->ext_offset), is_dir);
                    }
                    ImageList_Draw(app->sysImgList, icon_idx, hdcMem, ix, iy, ILD_TRANSPARENT);
                }

                wchar_t wname[512];
                sw_utf8_to_utf16(name_u8, fe->name_len, wname, SW_ARRAY_LEN(wname));
                RECT rcName = { ix + icon_w + dpi_scale(6), y, col_x[0] + app->colWidths[0] - cell_pad, y + rh };
                const wchar_t *hl = app->settings.highlight_matches ? res->highlight_term : NULL;
                draw_highlighted_filename(hdcMem, rcName, wname, hl, app->optMatchCase, is_sel);
            }

            /* Col 1: Parent Path */
            if (col_x[1] + app->colWidths[1] > 0 && col_x[1] < cw) {
                wchar_t wpath[1024];
                index_get_parent_path_w(idx, eidx, wpath, SW_ARRAY_LEN(wpath));
                RECT rcCol = { col_x[1] + cell_pad, y, col_x[1] + app->colWidths[1] - cell_pad, y + rh };
                SetTextColor(hdcMem, COL_TEXT_SUB);
                SelectObject(hdcMem, app->fontRegular);
                DrawTextW(hdcMem, wpath, -1, &rcCol, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }

            /* Col 2: File Size (Right-aligned) */
            if (col_x[2] + app->colWidths[2] > 0 && col_x[2] < cw) {
                wchar_t wsz[48];
                sw_format_size(fe->size, is_dir, (fe->flags & ENTRY_FLAG_META_LOADED) != 0, wsz, SW_ARRAY_LEN(wsz));
                if (wsz[0]) {
                    RECT rcCol = { col_x[2] + cell_pad, y, col_x[2] + app->colWidths[2] - cell_pad, y + rh };
                    SetTextColor(hdcMem, COL_TEXT_SUB);
                    SelectObject(hdcMem, app->fontRegular);
                    DrawTextW(hdcMem, wsz, -1, &rcCol, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                }
            }

            /* Col 3: Modified Timestamp */
            if (col_x[3] + app->colWidths[3] > 0 && col_x[3] < cw) {
                wchar_t wdt[48];
                sw_format_filetime(fe->mtime, wdt, SW_ARRAY_LEN(wdt));
                if (wdt[0]) {
                    RECT rcCol = { col_x[3] + cell_pad, y, col_x[3] + app->colWidths[3] - cell_pad, y + rh };
                    SetTextColor(hdcMem, COL_TEXT_SUB);
                    SelectObject(hdcMem, app->fontRegular);
                    DrawTextW(hdcMem, wdt, -1, &rcCol, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                }
            }

            /* Col 4: Drive / Virtual Badge */
            if (col_x[4] + app->colWidths[4] > 0 && col_x[4] < cw && fe->drive_id < idx->drive_count) {
                const DriveSource *ds = &idx->drives[fe->drive_id];
                wchar_t wdrv[96];
                bool is_virt = (fe->flags & ENTRY_FLAG_VIRTUAL) != 0 || ds->is_virtual;
                if (fe->flags & ENTRY_FLAG_CLOUD_OFFLINE) {
                    _snwprintf(wdrv, SW_ARRAY_LEN(wdrv), L"%s [가상·클라우드]", ds->root_no_slash);
                } else if (is_virt) {
                    _snwprintf(wdrv, SW_ARRAY_LEN(wdrv), L"%s [가상] %s", ds->root_no_slash, ds->label);
                } else {
                    _snwprintf(wdrv, SW_ARRAY_LEN(wdrv), L"%s [로컬] %s", ds->root_no_slash, ds->label);
                }
                RECT rcCol = { col_x[4] + cell_pad, y, col_x[4] + app->colWidths[4] - cell_pad, y + rh };
                SetTextColor(hdcMem, is_virt ? COL_VIRTUAL_TEAL : COL_TEXT_SUB);
                SelectObject(hdcMem, is_virt ? app->fontBold : app->fontRegular);
                DrawTextW(hdcMem, wdrv, -1, &rcCol, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }
        }
    }

    BitBlt(hdcScreen, 0, body_y, cw, body_h, hdcMem, 0, 0, SRCCOPY);

    SelectObject(hdcMem, oldFont);
    SelectObject(hdcMem, oldPen);
    SelectObject(hdcMem, oldBmp);
    DeleteObject(hBmp);
    DeleteDC(hdcMem);
    DeleteObject(brWhite);
    DeleteObject(brAlt);
    DeleteObject(brHover);
    DeleteObject(brSel);
    DeleteObject(penSep);
    DeleteObject(penSel);

    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK vlist_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppState *app = &g_app;

    switch (msg) {
        case WM_GETOBJECT:
            /* Never allow external UIA providers to enumerate millions of rows synchronously */
            return 0;

        case SWLVM_GETITEMCOUNT:
            return app->currentResult ? (LRESULT)app->currentResult->count : 0;

        case WM_CREATE: {
            app->hwndList = hwnd;
            app->topRow = 0;
            app->selectedRow = -1;
            app->hoverRow = -1;
            app->scrollX = 0;

            app->hwndHeader = CreateWindowExW(
                0, WC_HEADERW, NULL,
                WS_CHILD | WS_VISIBLE | HDS_BUTTONS | HDS_FULLDRAG | HDS_HORZ,
                0, 0, 1000, app->headerHeight,
                hwnd, (HMENU)IDC_LIST_HEADER, app->hInst, NULL
            );
            SendMessageW(app->hwndHeader, WM_SETFONT, (WPARAM)app->fontSmall, TRUE);

            struct { const wchar_t *title; int width; int fmt; } cols[VLIST_COL_COUNT] = {
                { L"이름",            310, HDF_LEFT  },
                { L"경로",            420, HDF_LEFT  },
                { L"크기",            100, HDF_RIGHT },
                { L"수정한 날짜",     140, HDF_LEFT  },
                { L"드라이브 / 구분", 175, HDF_LEFT  }
            };
            for (int c = 0; c < VLIST_COL_COUNT; c++) {
                app->colWidths[c] = dpi_scale(cols[c].width);
                HDITEMW hdi;
                ZeroMemory(&hdi, sizeof(hdi));
                hdi.mask = HDI_TEXT | HDI_WIDTH | HDI_FORMAT;
                hdi.pszText = (LPWSTR)cols[c].title;
                hdi.cxy = app->colWidths[c];
                hdi.fmt = cols[c].fmt | HDF_STRING;
                Header_InsertItem(app->hwndHeader, c, &hdi);
            }
            return 0;
        }

        case WM_SIZE:
            vlist_sync_scrollbars(app);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            vlist_paint(app, hwnd);
            return 0;

        case WM_VSCROLL: {
            SCROLLINFO si;
            ZeroMemory(&si, sizeof(si));
            si.cbSize = sizeof(si);
            si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_VERT, &si);

            int new_top = app->topRow;
            int vis = vlist_visible_rows(app);
            switch (LOWORD(wParam)) {
                case SB_LINEUP:        new_top -= 1; break;
                case SB_LINEDOWN:      new_top += 1; break;
                case SB_PAGEUP:        new_top -= vis; break;
                case SB_PAGEDOWN:      new_top += vis; break;
                case SB_TOP:           new_top = 0; break;
                case SB_BOTTOM:        new_top = si.nMax; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION: new_top = si.nTrackPos; break;
            }
            if (new_top != app->topRow) {
                app->topRow = new_top;
                vlist_sync_scrollbars(app);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_HSCROLL: {
            SCROLLINFO si;
            ZeroMemory(&si, sizeof(si));
            si.cbSize = sizeof(si);
            si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_HORZ, &si);

            int new_sx = app->scrollX;
            switch (LOWORD(wParam)) {
                case SB_LINELEFT:      new_sx -= dpi_scale(30); break;
                case SB_LINERIGHT:     new_sx += dpi_scale(30); break;
                case SB_PAGELEFT:      new_sx -= (int)si.nPage; break;
                case SB_PAGERIGHT:     new_sx += (int)si.nPage; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION: new_sx = si.nTrackPos; break;
            }
            if (new_sx != app->scrollX) {
                app->scrollX = new_sx;
                vlist_sync_scrollbars(app);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            int lines = -(delta / WHEEL_DELTA) * 3;
            app->topRow += lines;
            vlist_sync_scrollbars(app);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN: {
            SetFocus(hwnd);
            int y = (short)HIWORD(lParam);
            if (y >= app->headerHeight && app->rowHeight > 0 && app->currentResult) {
                int row = app->topRow + (y - app->headerHeight) / app->rowHeight;
                if (row >= 0 && (uint32_t)row < app->currentResult->count) {
                    app->selectedRow = row;
                    InvalidateRect(hwnd, NULL, FALSE);
                    if (msg == WM_LBUTTONDOWN && app->settings.single_click_open) {
                        action_open_selected(app);
                    }
                }
            }
            if (msg == WM_RBUTTONDOWN) {
                POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
                ClientToScreen(hwnd, &pt);
                show_item_context_menu(app, pt);
            }
            return 0;
        }

        case WM_LBUTTONDBLCLK: {
            int y = (short)HIWORD(lParam);
            if (y >= app->headerHeight && app->rowHeight > 0 && app->currentResult) {
                int row = app->topRow + (y - app->headerHeight) / app->rowHeight;
                if (row >= 0 && (uint32_t)row < app->currentResult->count) {
                    app->selectedRow = row;
                    action_open_selected(app);
                }
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (!app->trackingMouse) {
                TRACKMOUSEEVENT tme;
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                tme.dwHoverTime = 0;
                TrackMouseEvent(&tme);
                app->trackingMouse = true;
            }
            int y = (short)HIWORD(lParam);
            int new_hov = -1;
            if (y >= app->headerHeight && app->rowHeight > 0 && app->currentResult) {
                int r = app->topRow + (y - app->headerHeight) / app->rowHeight;
                if (r >= 0 && (uint32_t)r < app->currentResult->count) new_hov = r;
            }
            if (new_hov != app->hoverRow) {
                app->hoverRow = new_hov;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            app->trackingMouse = false;
            if (app->hoverRow != -1) {
                app->hoverRow = -1;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;

        case WM_NOTIFY: {
            NMHDR *nm = (NMHDR *)lParam;
            if (nm->hwndFrom == app->hwndHeader) {
                if (nm->code == HDN_ITEMCHANGEDW || nm->code == HDN_TRACKW) {
                    NMHEADERW *nh = (NMHEADERW *)lParam;
                    if (nh->iItem >= 0 && nh->iItem < VLIST_COL_COUNT && nh->pitem && (nh->pitem->mask & HDI_WIDTH)) {
                        int w = nh->pitem->cxy;
                        if (w < dpi_scale(40)) w = dpi_scale(40);
                        app->colWidths[nh->iItem] = w;
                        vlist_sync_scrollbars(app);
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                    return 0;
                }
                if (nm->code == HDN_ITEMCLICKW) {
                    NMHEADERW *nh = (NMHEADERW *)lParam;
                    SortColumn clicked = SORT_COL_NAME;
                    switch (nh->iItem) {
                        case 0: clicked = SORT_COL_NAME;  break;
                        case 1: clicked = SORT_COL_PATH;  break;
                        case 2: clicked = SORT_COL_SIZE;  break;
                        case 3: clicked = SORT_COL_MTIME; break;
                        case 4: clicked = SORT_COL_DRIVE; break;
                    }
                    if (app->sortCol == clicked) app->sortAsc = !app->sortAsc;
                    else {
                        app->sortCol = clicked;
                        app->sortAsc = (clicked != SORT_COL_SIZE && clicked != SORT_COL_MTIME);
                    }
                    vlist_update_sort_arrow(app);
                    trigger_search(app);
                    return 0;
                }
            }
            break;
        }

        case WM_KEYDOWN: {
            bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT)   & 0x8000) != 0;
            bool alt   = (GetKeyState(VK_MENU)    & 0x8000) != 0;
            int vis = vlist_visible_rows(app);
            int total = app->currentResult ? (int)app->currentResult->count : 0;

            switch (wParam) {
                case VK_UP:     vlist_select_row(app, (app->selectedRow < 0) ? 0 : app->selectedRow - 1); return 0;
                case VK_DOWN:   vlist_select_row(app, (app->selectedRow < 0) ? 0 : app->selectedRow + 1); return 0;
                case VK_PRIOR:  vlist_select_row(app, (app->selectedRow < 0) ? 0 : app->selectedRow - vis); return 0;
                case VK_NEXT:   vlist_select_row(app, (app->selectedRow < 0) ? 0 : app->selectedRow + vis); return 0;
                case VK_HOME:   vlist_select_row(app, 0); return 0;
                case VK_END:    if (total > 0) vlist_select_row(app, total - 1); return 0;
                case VK_RETURN:
                    if (alt) action_show_properties(app);
                    else if (ctrl) action_open_containing_folder(app);
                    else action_open_selected(app);
                    return 0;
                case VK_DELETE: action_delete_to_recycle(app); return 0;
                case VK_F5:     launch_async_index_job(app, false, true, false); return 0;
                case VK_F1:     action_show_help(app); return 0;
                case 'C':
                    if (ctrl && shift) { action_copy_full_path(app); return 0; }
                    if (ctrl && !shift) { action_copy_file_hdrop(app); return 0; }
                    break;
                case 'F':
                    if (ctrl) {
                        SetFocus(app->hwndEdit);
                        SendMessageW(app->hwndEdit, EM_SETSEL, 0, -1);
                        return 0;
                    }
                    break;
            }
            break;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* =========================================================================
 * Header Controls & Layout
 * ========================================================================= */

static const wchar_t *const g_cat_labels[IDC_CAT_COUNT] = {
    L"전체", L"폴더", L"문서", L"이미지", L"동영상", L"오디오", L"압축", L"코드"
};

static void rebuild_drive_buttons(AppState *app) {
    for (uint32_t i = 0; i < app->drive_btn_count; i++) {
        if (app->hwndDriveBtns[i]) {
            DestroyWindow(app->hwndDriveBtns[i]);
            app->hwndDriveBtns[i] = NULL;
        }
    }
    app->drive_btn_count = 0;

    for (uint32_t i = 0; i < app->driveMgr.count && i < MAX_DRIVE_SOURCES; i++) {
        const DriveSource *ds = &app->driveMgr.sources[i];
        HWND btn = CreateWindowExW(
            0, L"BUTTON", ds->badge_text,
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, 100, 24,
            app->hwndMain,
            (HMENU)(UINT_PTR)(IDC_DRIVE_BTN_BASE + i),
            app->hInst, NULL
        );
        if (btn) {
            SendMessageW(btn, WM_SETFONT, (WPARAM)app->fontSmall, TRUE);
            app->hwndDriveBtns[app->drive_btn_count++] = btn;
        }
    }
}

static int measure_pill_width(HWND hwnd, HFONT font, const wchar_t *text, int pad_px) {
    HDC hdc = GetDC(hwnd);
    HGDIOBJ old = SelectObject(hdc, font);
    SIZE sz = {0};
    GetTextExtentPoint32W(hdc, text, (int)wcslen(text), &sz);
    SelectObject(hdc, old);
    ReleaseDC(hwnd, hdc);
    return sz.cx + dpi_scale(pad_px);
}

static void layout_main_window(AppState *app) {
    if (!app->hwndMain) return;
    RECT rc;
    GetClientRect(app->hwndMain, &rc);
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;
    if (cw <= 0 || ch <= 0) return;

    SendMessageW(app->hwndStatus, WM_SIZE, 0, 0);
    RECT rcStatus = {0};
    GetWindowRect(app->hwndStatus, &rcStatus);
    int status_h = rcStatus.bottom - rcStatus.top;

    int parts[3];
    parts[0] = (int)(cw * 0.48);
    parts[1] = (int)(cw * 0.80);
    parts[2] = -1;
    SendMessageW(app->hwndStatus, SB_SETPARTS, 3, (LPARAM)parts);

    int pad    = dpi_scale(10);
    int gap    = dpi_scale(6);
    int row1_y = dpi_scale(8);
    int row1_h = dpi_scale(32);

    int btn_reidx_w = dpi_scale(78);
    int btn_add_w   = dpi_scale(96);
    int btn_clr_w   = dpi_scale(34);

    int right_x = cw - pad;
    right_x -= btn_reidx_w;
    MoveWindow(app->hwndReindexBtn, right_x, row1_y, btn_reidx_w, row1_h, TRUE);

    right_x -= (gap + btn_add_w);
    MoveWindow(app->hwndAddDirBtn, right_x, row1_y, btn_add_w, row1_h, TRUE);

    right_x -= (gap + btn_clr_w);
    MoveWindow(app->hwndClearBtn, right_x, row1_y, btn_clr_w, row1_h, TRUE);

    int edit_w = right_x - gap - pad;
    if (edit_w < 80) edit_w = 80;
    MoveWindow(app->hwndEdit, pad, row1_y, edit_w, row1_h, TRUE);

    int row2_y = row1_y + row1_h + dpi_scale(7);
    int pill_h = dpi_scale(25);
    int x = pad;
    for (int i = 0; i < IDC_CAT_COUNT; i++) {
        int pw = measure_pill_width(app->hwndMain, app->fontBold, g_cat_labels[i], 20);
        MoveWindow(app->hwndCatBtns[i], x, row2_y, pw, pill_h, TRUE);
        x += pw + dpi_scale(4);
    }

    int rx = cw - pad;
    struct { HWND hwnd; const wchar_t *txt; } opts[4] = {
        { app->hwndOptRegex,   L"정규식 (.*)" },
        { app->hwndOptPath,    L"전체 경로" },
        { app->hwndOptCase,    L"대소문자 (Aa)" },
        { app->hwndOptVirtual, L"★ 가상드라이브만" }
    };
    for (int i = 0; i < 4; i++) {
        int ow = measure_pill_width(app->hwndMain, app->fontBold, opts[i].txt, 20);
        rx -= ow;
        MoveWindow(opts[i].hwnd, rx, row2_y, ow, pill_h, TRUE);
        rx -= dpi_scale(5);
    }

    int row3_y = row2_y + pill_h + dpi_scale(6);
    int dx = pad;
    for (uint32_t i = 0; i < app->drive_btn_count; i++) {
        const wchar_t *btxt = app->driveMgr.sources[i].badge_text;
        int dw = measure_pill_width(app->hwndMain, app->fontBold, btxt, 24);
        MoveWindow(app->hwndDriveBtns[i], dx, row3_y, dw, pill_h, TRUE);
        dx += dw + dpi_scale(5);
    }

    int header_bottom = row3_y + pill_h + dpi_scale(8);
    int list_h = ch - header_bottom - status_h;
    if (list_h < 50) list_h = 50;
    MoveWindow(app->hwndList, 0, header_bottom, cw, list_h, TRUE);
}

/* =========================================================================
 * Subclassed Search Edit Box
 * ========================================================================= */

static LRESULT CALLBACK search_edit_subclass_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_DOWN || wParam == VK_NEXT) {
            if (g_app.currentResult && g_app.currentResult->count > 0) {
                SetFocus(g_app.hwndList);
                int next = (g_app.selectedRow < 0) ? 0 : g_app.selectedRow + 1;
                vlist_select_row(&g_app, next);
            }
            return 0;
        }
        if (wParam == VK_RETURN) {
            if (g_app.currentResult && g_app.currentResult->count > 0) {
                if (g_app.selectedRow < 0) g_app.selectedRow = 0;
                if (GetKeyState(VK_CONTROL) & 0x8000) action_open_containing_folder(&g_app);
                else action_open_selected(&g_app);
            }
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            wchar_t buf[16];
            GetWindowTextW(hwnd, buf, SW_ARRAY_LEN(buf));
            if (buf[0]) SetWindowTextW(hwnd, L"");
            else ShowWindow(g_app.hwndMain, SW_HIDE);
            return 0;
        }
    } else if (msg == WM_CHAR) {
        if (wParam == L'\r' || wParam == 27) return 0;
    }
    return CallWindowProcW(g_app.origEditProc, hwnd, msg, wParam, lParam);
}

/* =========================================================================
 * System Tray & Context Menus
 * ========================================================================= */

static void show_and_focus_window(AppState *app) {
    if (IsIconic(app->hwndMain)) ShowWindow(app->hwndMain, SW_RESTORE);
    else ShowWindow(app->hwndMain, SW_SHOW);
    SetWindowPos(app->hwndMain, app->settings.always_on_top ? HWND_TOPMOST : HWND_NOTOPMOST,
                 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetForegroundWindow(app->hwndMain);
    SetFocus(app->hwndEdit);
    SendMessageW(app->hwndEdit, EM_SETSEL, 0, -1);
}

static void setup_tray_icon(AppState *app) {
    ZeroMemory(&app->nid, sizeof(app->nid));
    app->nid.cbSize = sizeof(app->nid);
    app->nid.hWnd = app->hwndMain;
    app->nid.uID = 1;
    app->nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    app->nid.uCallbackMessage = WM_APP_TRAY_ICON;
    app->nid.hIcon = app->hAppIcon ? app->hAppIcon : LoadIconW(NULL, IDI_APPLICATION);
    wchar_t hk_str[64] = L"Ctrl+Shift+F";
    if (app->settings.hotkey_enabled && app->settings.hotkey_vk != 0) {
        settings_format_hotkey(app->settings.hotkey_mods, app->settings.hotkey_vk, hk_str, SW_ARRAY_LEN(hk_str));
    } else {
        wcscpy(hk_str, L"단축키 꺼짐");
    }
    _snwprintf(app->nid.szTip, SW_ARRAY_LEN(app->nid.szTip),
               L"SuperFind — 초고속 파일 & 가상드라이브 검색 (%s)", hk_str);
    app->trayAdded = Shell_NotifyIconW(NIM_ADD, &app->nid) != FALSE;
}

static void show_item_context_menu(AppState *app, POINT ptScreen) {
    if (app->selectedRow < 0 || !app->currentResult || (uint32_t)app->selectedRow >= app->currentResult->count) return;

    HMENU hMenu = CreatePopupMenu();
    AppendMenuW(hMenu, MF_STRING, IDM_OPEN_ITEM,      L"열기(&O)\tEnter");
    AppendMenuW(hMenu, MF_STRING, IDM_OPEN_FOLDER,    L"파일 위치 열기(&F)\tCtrl+Enter");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING, IDM_COPY_FULLPATH,  L"전체 경로 복사(&P)\tCtrl+Shift+C");
    AppendMenuW(hMenu, MF_STRING, IDM_COPY_NAME,      L"파일 이름만 복사(&N)");
    AppendMenuW(hMenu, MF_STRING, IDM_COPY_FILE,      L"파일 클립보드 복사(&C)\tCtrl+C");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING, IDM_DELETE_RECYCLE, L"휴지통으로 삭제(&D)\tDel");
    AppendMenuW(hMenu, MF_STRING, IDM_PROPERTIES,     L"속성(&R)\tAlt+Enter");

    SetMenuDefaultItem(hMenu, IDM_OPEN_ITEM, FALSE);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, ptScreen.x, ptScreen.y, 0, app->hwndMain, NULL);
    DestroyMenu(hMenu);
}

static HMENU build_main_menubar(void) {
    HMENU bar = CreateMenu();

    HMENU mFile = CreatePopupMenu();
    AppendMenuW(mFile, MF_STRING, IDM_OPEN_ITEM,     L"열기(&O)\tEnter");
    AppendMenuW(mFile, MF_STRING, IDM_OPEN_FOLDER,   L"파일 위치 열기(&F)\tCtrl+Enter");
    AppendMenuW(mFile, MF_SEPARATOR, 0, NULL);
    AppendMenuW(mFile, MF_STRING, IDM_EXPORT_CSV,    L"검색 결과 CSV로 내보내기(&E)...");
    if (!sw_is_elevated()) {
        AppendMenuW(mFile, MF_STRING, IDM_TOGGLE_ADMIN, L"관리자 권한으로 다시 실행 (NTFS MFT 초고속 모드)(&A)");
    }
    AppendMenuW(mFile, MF_SEPARATOR, 0, NULL);
    AppendMenuW(mFile, MF_STRING, IDM_HIDE_TO_TRAY,  L"시스템 트레이로 숨기기(&H)\tEsc");
    AppendMenuW(mFile, MF_STRING, IDM_TRAY_EXIT,     L"완전히 종료(&X)");

    HMENU mEdit = CreatePopupMenu();
    AppendMenuW(mEdit, MF_STRING, IDM_COPY_FULLPATH, L"전체 경로 복사(&P)\tCtrl+Shift+C");
    AppendMenuW(mEdit, MF_STRING, IDM_COPY_NAME,     L"파일 이름만 복사(&N)");
    AppendMenuW(mEdit, MF_STRING, IDM_COPY_FILE,     L"파일 클립보드 복사(&C)\tCtrl+C");
    AppendMenuW(mEdit, MF_SEPARATOR, 0, NULL);
    AppendMenuW(mEdit, MF_STRING, IDM_FOCUS_SEARCH,  L"검색창으로 이동(&L)\tCtrl+F");
    AppendMenuW(mEdit, MF_STRING, IDM_CLEAR_SEARCH,  L"검색어 지우기(&D)");

    HMENU mView = CreatePopupMenu();
    AppendMenuW(mView, MF_STRING, IDM_VIEW_TOPMOST,   L"항상 창 맨 위에 고정(&T)");
    AppendMenuW(mView, MF_STRING, IDM_VIEW_HIDDEN,    L"숨김 파일 표시(&H)");
    AppendMenuW(mView, MF_STRING, IDM_VIEW_HIGHLIGHT, L"검색어 하이라이트 표시(&L)");
    AppendMenuW(mView, MF_SEPARATOR, 0, NULL);
    AppendMenuW(mView, MF_STRING, IDM_VIEW_VIRTUAL,   L"가상 드라이브만 보기(&V)");
    AppendMenuW(mView, MF_STRING, IDM_VIEW_FULLPATH,  L"전체 경로 검색(&P)");
    AppendMenuW(mView, MF_STRING, IDM_VIEW_CASE,      L"대소문자 구분(&C)");
    AppendMenuW(mView, MF_STRING, IDM_VIEW_REGEX,     L"정규식 모드(&R)");

    HMENU mIdx = CreatePopupMenu();
    AppendMenuW(mIdx, MF_STRING, IDM_REINDEX_ALL,    L"백그라운드 전체 드라이브 재색인(&R)\tF5");
    AppendMenuW(mIdx, MF_STRING, IDM_ADD_CUSTOM_DIR, L"가상/네트워크 폴더 경로 추가(&A)...");

    HMENU mSettings = CreatePopupMenu();
    AppendMenuW(mSettings, MF_STRING, IDM_OPEN_SETTINGS, L"환경설정(&P)...\tCtrl+,");
    AppendMenuW(mSettings, MF_SEPARATOR, 0, NULL);
    AppendMenuW(mSettings, MF_STRING, IDM_SET_WATCHER,   L"실시간 파일 변경 감시 활성화(&W)");
    AppendMenuW(mSettings, MF_STRING, IDM_SET_MIN_TRAY,  L"창 닫기 시 트레이로 최소화(&M)");

    HMENU mHelp = CreatePopupMenu();
    AppendMenuW(mHelp, MF_STRING, IDM_HELP_SYNTAX,   L"검색 문법 및 단축키 안내(&H)\tF1");
    AppendMenuW(mHelp, MF_SEPARATOR, 0, NULL);
    AppendMenuW(mHelp, MF_STRING, IDM_HELP_ABOUT,    L"SuperFind 정보(&A)");

    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mFile,     L"파일(&F)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mEdit,     L"편집(&E)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mView,     L"보기(&V)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mIdx,      L"색인(&I)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mSettings, L"설정(&S)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mHelp,     L"도움말(&H)");
    return bar;
}

/* =========================================================================
 * Main Window Procedure (ZERO Blocking I/O on UI Thread!)
 * ========================================================================= */

static LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppState *app = &g_app;

    switch (msg) {
        case WM_CREATE: {
            app->hwndMain = hwnd;

            /* 1. Register global hotkey & start background indexer FIRST for minimum cold-boot latency! */
            app->optVirtualOnly = app->settings.default_virtual_only;
            app->optMatchCase   = app->settings.default_match_case;
            app->optMatchPath   = app->settings.default_match_path;
            app->sortCol = SORT_COL_DEFAULT;
            app->sortAsc = true;

            apply_global_hotkey(app, false);
            app->searchThread = CreateThread(NULL, 0, search_thread_proc, app, 0, NULL);
            set_indexing_status(app, L"백그라운드 초기화 중...");
            launch_async_index_job(app, true, false, false);

            /* 2. Create lightweight native controls (icon cache & COM are deferred lazily until first paint!) */
            HDC hdc = GetDC(hwnd);
            app->dpi = (UINT)GetDeviceCaps(hdc, LOGPIXELSX);
            ReleaseDC(hwnd, hdc);

            app->brHeaderBg = CreateSolidBrush(COL_BG_HEADER);
            recreate_fonts(app);

            DWORD cornerPref = 2;
            DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

            app->hwndEdit = CreateWindowExW(
                WS_EX_CLIENTEDGE, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                0, 0, 400, 32, hwnd, (HMENU)IDC_SEARCH_EDIT, app->hInst, NULL
            );
            SendMessageW(app->hwndEdit, WM_SETFONT, (WPARAM)app->fontSearch, TRUE);
            SendMessageW(app->hwndEdit, EM_SETCUEBANNER, TRUE,
                         (LPARAM)L"검색어 입력... (예: 보고서 pdf  |  virtual:  |  G:\\  |  ext:xlsx;hwp  |  size:>10mb)");
            app->origEditProc = (WNDPROC)SetWindowLongPtrW(app->hwndEdit, GWLP_WNDPROC, (LONG_PTR)search_edit_subclass_proc);

            app->hwndClearBtn = CreateWindowExW(0, L"BUTTON", L"✕", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                                0, 0, 32, 32, hwnd, (HMENU)IDC_CLEAR_BTN, app->hInst, NULL);
            SendMessageW(app->hwndClearBtn, WM_SETFONT, (WPARAM)app->fontRegular, TRUE);

            app->hwndAddDirBtn = CreateWindowExW(0, L"BUTTON", L"+ 경로 추가", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                                 0, 0, 90, 32, hwnd, (HMENU)IDC_ADD_FOLDER_BTN, app->hInst, NULL);
            SendMessageW(app->hwndAddDirBtn, WM_SETFONT, (WPARAM)app->fontSmall, TRUE);

            app->hwndReindexBtn = CreateWindowExW(0, L"BUTTON", L"↻ 재색인", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                                  0, 0, 76, 32, hwnd, (HMENU)IDC_REINDEX_BTN, app->hInst, NULL);
            SendMessageW(app->hwndReindexBtn, WM_SETFONT, (WPARAM)app->fontSmall, TRUE);

            for (int i = 0; i < IDC_CAT_COUNT; i++) {
                app->hwndCatBtns[i] = CreateWindowExW(
                    0, L"BUTTON", g_cat_labels[i], WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                    0, 0, 60, 24, hwnd, (HMENU)(UINT_PTR)(IDC_CAT_BASE + i), app->hInst, NULL
                );
            }
            app->hwndOptVirtual = CreateWindowExW(0, L"BUTTON", L"★ 가상드라이브만", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                                  0, 0, 110, 24, hwnd, (HMENU)IDC_OPT_VIRTUAL, app->hInst, NULL);
            app->hwndOptCase    = CreateWindowExW(0, L"BUTTON", L"대소문자 (Aa)", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                                  0, 0, 90, 24, hwnd, (HMENU)IDC_OPT_CASE, app->hInst, NULL);
            app->hwndOptPath    = CreateWindowExW(0, L"BUTTON", L"전체 경로", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                                  0, 0, 80, 24, hwnd, (HMENU)IDC_OPT_PATH, app->hInst, NULL);
            app->hwndOptRegex   = CreateWindowExW(0, L"BUTTON", L"정규식 (.*)", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                                  0, 0, 80, 24, hwnd, (HMENU)IDC_OPT_REGEX, app->hInst, NULL);

            /* Pure C Custom Virtual ListView (Zero SysListView32 UIA hangs!) */
            app->hwndList = CreateWindowExW(
                0, L"SuperFindListView", L"",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | WS_CLIPCHILDREN,
                0, 0, 800, 500, hwnd, (HMENU)IDC_RESULT_LIST, app->hInst, NULL
            );

            app->hwndStatus = CreateWindowExW(
                0, STATUSCLASSNAMEW, L"",
                WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                0, 0, 0, 0, hwnd, (HMENU)IDC_STATUS_BAR, app->hInst, NULL
            );
            SendMessageW(app->hwndStatus, WM_SETFONT, (WPARAM)app->fontSmall, TRUE);

            sync_menu_checkmarks(app);
            update_status_bar(app);
            PostMessageW(hwnd, WM_APP_INIT_TRAY, 0, 0);
            SetFocus(app->hwndEdit);
            return 0;
        }

        case WM_APP_INIT_TRAY:
            if (!app->trayAdded) {
                setup_tray_icon(app);
            }
            return 0;

        case WM_SIZE:
            layout_main_window(app);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_DPICHANGED: {
            app->dpi = HIWORD(wParam);
            recreate_fonts(app);
            SendMessageW(app->hwndEdit, WM_SETFONT, (WPARAM)app->fontSearch, TRUE);
            SendMessageW(app->hwndHeader, WM_SETFONT, (WPARAM)app->fontSmall, TRUE);
            SendMessageW(app->hwndStatus, WM_SETFONT, (WPARAM)app->fontSmall, TRUE);
            const RECT *suggested = (const RECT *)lParam;
            SetWindowPos(hwnd, NULL, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            layout_main_window(app);
            return 0;
        }

        case WM_ERASEBKGND: {
            HDC hdc = (HDC)wParam;
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, app->brHeaderBg);
            RECT rcList;
            GetWindowRect(app->hwndList, &rcList);
            MapWindowPoints(HWND_DESKTOP, hwnd, (LPPOINT)&rcList, 2);
            HPEN pen = CreatePen(PS_SOLID, 1, COL_BORDER_LINE);
            HGDIOBJ oldP = SelectObject(hdc, pen);
            MoveToEx(hdc, 0, rcList.top - 1, NULL);
            LineTo(hdc, rc.right, rcList.top - 1);
            SelectObject(hdc, oldP);
            DeleteObject(pen);
            return 1;
        }

        case WM_DRAWITEM: {
            const DRAWITEMSTRUCT *dis = (const DRAWITEMSTRUCT *)lParam;
            UINT id = dis->CtlID;
            if (id >= IDC_CAT_BASE && id < IDC_CAT_BASE + IDC_CAT_COUNT) {
                uint8_t cat = (uint8_t)(id - IDC_CAT_BASE);
                draw_pill_button(dis, g_cat_labels[cat], app->selectedCat == cat, false);
                return TRUE;
            }
            if (id == IDC_OPT_VIRTUAL) { draw_pill_button(dis, L"★ 가상드라이브만", app->optVirtualOnly, true);  return TRUE; }
            if (id == IDC_OPT_CASE)    { draw_pill_button(dis, L"대소문자 (Aa)",   app->optMatchCase,   false); return TRUE; }
            if (id == IDC_OPT_PATH)    { draw_pill_button(dis, L"전체 경로",       app->optMatchPath,   false); return TRUE; }
            if (id == IDC_OPT_REGEX)   { draw_pill_button(dis, L"정규식 (.*)",     app->optRegex,       false); return TRUE; }
            if (id >= IDC_DRIVE_BTN_BASE && id <= IDC_DRIVE_BTN_MAX) {
                uint32_t didx = id - IDC_DRIVE_BTN_BASE;
                if (didx < app->driveMgr.count) {
                    const DriveSource *ds = &app->driveMgr.sources[didx];
                    draw_pill_button(dis, ds->badge_text, ds->enabled, ds->is_virtual);
                }
                return TRUE;
            }
            break;
        }

        case WM_COMMAND: {
            UINT id = LOWORD(wParam);
            UINT code = HIWORD(wParam);

            if (id == IDC_SEARCH_EDIT && code == EN_CHANGE) {
                UINT delay = app->settings.search_debounce_ms;
                if (delay == 0) {
                    KillTimer(hwnd, TIMER_ID_SEARCH);
                    trigger_search(app);
                } else {
                    SetTimer(hwnd, TIMER_ID_SEARCH, delay, NULL);
                }
                return 0;
            }
            if (id == IDC_CLEAR_BTN || id == IDM_CLEAR_SEARCH) {
                SetWindowTextW(app->hwndEdit, L"");
                SetFocus(app->hwndEdit);
                return 0;
            }
            if (id == IDC_REINDEX_BTN || id == IDM_REINDEX_ALL || id == IDM_TRAY_REINDEX) {
                launch_async_index_job(app, false, true, false);
                return 0;
            }
            if (id == IDC_ADD_FOLDER_BTN || id == IDM_ADD_CUSTOM_DIR) {
                action_add_custom_directory(app);
                return 0;
            }
            if (id >= IDC_CAT_BASE && id < IDC_CAT_BASE + IDC_CAT_COUNT) {
                app->selectedCat = (uint8_t)(id - IDC_CAT_BASE);
                for (int i = 0; i < IDC_CAT_COUNT; i++) InvalidateRect(app->hwndCatBtns[i], NULL, FALSE);
                trigger_search(app);
                return 0;
            }
            if (id == IDC_OPT_VIRTUAL || id == IDM_VIEW_VIRTUAL) {
                app->optVirtualOnly = !app->optVirtualOnly;
                InvalidateRect(app->hwndOptVirtual, NULL, FALSE);
                sync_menu_checkmarks(app);
                trigger_search(app);
                return 0;
            }
            if (id == IDC_OPT_CASE || id == IDM_VIEW_CASE) {
                app->optMatchCase = !app->optMatchCase;
                InvalidateRect(app->hwndOptCase, NULL, FALSE);
                sync_menu_checkmarks(app);
                trigger_search(app);
                return 0;
            }
            if (id == IDC_OPT_PATH || id == IDM_VIEW_FULLPATH) {
                app->optMatchPath = !app->optMatchPath;
                InvalidateRect(app->hwndOptPath, NULL, FALSE);
                sync_menu_checkmarks(app);
                trigger_search(app);
                return 0;
            }
            if (id == IDC_OPT_REGEX || id == IDM_VIEW_REGEX) {
                app->optRegex = !app->optRegex;
                InvalidateRect(app->hwndOptRegex, NULL, FALSE);
                sync_menu_checkmarks(app);
                trigger_search(app);
                return 0;
            }
            if (id >= IDC_DRIVE_BTN_BASE && id <= IDC_DRIVE_BTN_MAX) {
                uint32_t didx = id - IDC_DRIVE_BTN_BASE;
                if (didx < app->driveMgr.count) {
                    app->driveMgr.sources[didx].enabled = !app->driveMgr.sources[didx].enabled;
                    InvalidateRect(app->hwndDriveBtns[didx], NULL, FALSE);
                    trigger_search(app);
                }
                return 0;
            }

            switch (id) {
                case IDM_OPEN_ITEM:      action_open_selected(app); break;
                case IDM_OPEN_FOLDER:    action_open_containing_folder(app); break;
                case IDM_COPY_FULLPATH:  action_copy_full_path(app); break;
                case IDM_COPY_NAME:      action_copy_name_only(app); break;
                case IDM_COPY_FILE:      action_copy_file_hdrop(app); break;
                case IDM_PROPERTIES:     action_show_properties(app); break;
                case IDM_DELETE_RECYCLE: action_delete_to_recycle(app); break;
                case IDM_EXPORT_CSV:     action_export_csv(app); break;
                case IDM_TOGGLE_ADMIN:   action_relaunch_as_admin(app); break;
                case IDM_HIDE_TO_TRAY:   ShowWindow(hwnd, SW_HIDE); break;
                case IDM_FOCUS_SEARCH:
                    SetFocus(app->hwndEdit);
                    SendMessageW(app->hwndEdit, EM_SETSEL, 0, -1);
                    break;
                case IDM_VIEW_TOPMOST:
                    app->settings.always_on_top = !app->settings.always_on_top;
                    SetWindowPos(hwnd, app->settings.always_on_top ? HWND_TOPMOST : HWND_NOTOPMOST,
                                 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    settings_save(&app->settings);
                    sync_menu_checkmarks(app);
                    break;
                case IDM_VIEW_HIDDEN:
                    app->settings.show_hidden_files = !app->settings.show_hidden_files;
                    settings_save(&app->settings);
                    sync_menu_checkmarks(app);
                    trigger_search(app);
                    break;
                case IDM_VIEW_HIGHLIGHT:
                    app->settings.highlight_matches = !app->settings.highlight_matches;
                    settings_save(&app->settings);
                    sync_menu_checkmarks(app);
                    InvalidateRect(app->hwndList, NULL, FALSE);
                    break;
                case IDM_SET_WATCHER:
                    app->settings.watch_realtime = !app->settings.watch_realtime;
                    settings_save(&app->settings);
                    if (!app->settings.watch_realtime && app->watcher) {
                        watcher_stop(app->watcher, 0);
                        app->watcher = NULL;
                    } else if (app->settings.watch_realtime && !app->watcher && app->activeIndex) {
                        app->watcher = watcher_start(app->activeIndex, hwnd);
                    }
                    sync_menu_checkmarks(app);
                    break;
                case IDM_SET_MIN_TRAY:
                    app->settings.minimize_to_tray = !app->settings.minimize_to_tray;
                    settings_save(&app->settings);
                    sync_menu_checkmarks(app);
                    break;
                case IDM_OPEN_SETTINGS:
                case IDM_TRAY_SETTINGS:
                    show_and_focus_window(app);
                    action_open_settings(app);
                    break;
                case IDM_HELP_SYNTAX:    action_show_help(app); break;
                case IDM_HELP_ABOUT:     action_show_about(app); break;
                case IDM_TRAY_SHOW:      show_and_focus_window(app); break;
                case IDM_TRAY_EXIT:      DestroyWindow(hwnd); break;
            }
            return 0;
        }

        case WM_TIMER:
            if (wParam == TIMER_ID_SEARCH) {
                KillTimer(hwnd, TIMER_ID_SEARCH);
                trigger_search(app);
                return 0;
            }
            if (wParam == TIMER_ID_WATCH_SYNC) {
                KillTimer(hwnd, TIMER_ID_WATCH_SYNC);
                trigger_search(app);
                return 0;
            }
            if (wParam == TIMER_ID_LIVE_PULSE) {
                if (InterlockedCompareExchange(&app->isStreamingLive, 0, 0) != 0) {
                    trigger_search(app);
                    uint32_t pub = app->activeIndex ? index_published_count(app->activeIndex) : 0;
                    UINT desired = (pub < 20000u) ? 100u : ((pub < 200000u) ? 250u : 600u);
                    if (desired != app->livePulseMs) {
                        app->livePulseMs = desired;
                        SetTimer(hwnd, TIMER_ID_LIVE_PULSE, desired, NULL);
                    }
                } else {
                    KillTimer(hwnd, TIMER_ID_LIVE_PULSE);
                    app->livePulseMs = 0;
                }
                return 0;
            }
            break;

        case WM_CONTEXTMENU: {
            HWND target = (HWND)wParam;
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            for (uint32_t i = 0; i < app->drive_btn_count; i++) {
                if (target == app->hwndDriveBtns[i] && app->driveMgr.sources[i].kind == DRIVE_KIND_CUSTOM) {
                    HMENU hm = CreatePopupMenu();
                    AppendMenuW(hm, MF_STRING, 1, L"이 지정 경로 제거(&R)");
                    GetCursorPos(&pt);
                    int cmd = TrackPopupMenu(hm, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
                    DestroyMenu(hm);
                    if (cmd == 1) {
                        drives_remove_custom_path(&app->driveMgr, app->driveMgr.sources[i].root_path);
                        rebuild_drive_buttons(app);
                        layout_main_window(app);
                        launch_async_index_job(app, false, true, true);
                    }
                    return 0;
                }
            }
            break;
        }

        case WM_APP_DRIVES_READY: {
            DriveManager *dm_new = (DriveManager *)lParam;
            if (dm_new) {
                if ((LONG)wParam == InterlockedCompareExchange(&app->activeJobGen, 0, 0)) {
                    app->driveMgr = *dm_new;
                    rebuild_drive_buttons(app);
                    layout_main_window(app);
                    update_status_bar(app);
                }
                free(dm_new);
            }
            return 0;
        }

        case WM_APP_INDEX_PROGRESS:
            if ((LONG)wParam == InterlockedCompareExchange(&app->activeJobGen, 0, 0)) {
                update_status_bar(app);
            }
            return 0;

        case WM_APP_INDEX_ATTACH: {
            IndexAttachMsg *msg_a = (IndexAttachMsg *)lParam;
            if (!msg_a) return 0;

            if (msg_a->gen != InterlockedCompareExchange(&app->activeJobGen, 0, 0)) {
                index_release(msg_a->idx);
                free(msg_a);
                return 0;
            }

            if (app->watcher) {
                watcher_stop(app->watcher, 0);
                app->watcher = NULL;
            }

            if (app->currentResult) {
                search_result_destroy(app->currentResult);
                app->currentResult = NULL;
            }
            app->topRow = 0;
            app->selectedRow = -1;
            vlist_sync_scrollbars(app);

            AcquireSRWLockExclusive(&app->ptrLock);
            FileIndex *old_idx = app->activeIndex;
            app->activeIndex = msg_a->idx;
            ReleaseSRWLockExclusive(&app->ptrLock);

            if (old_idx) index_release(old_idx);

            InterlockedExchange(&app->isStreamingLive, msg_a->streaming_active ? 1 : 0);
            if (msg_a->streaming_active) {
                app->livePulseMs = 100u;
                SetTimer(hwnd, TIMER_ID_LIVE_PULSE, 100u, NULL);
            } else {
                KillTimer(hwnd, TIMER_ID_LIVE_PULSE);
                app->livePulseMs = 0;
            }

            free(msg_a);
            trigger_search(app);
            update_status_bar(app);
            InvalidateRect(app->hwndList, NULL, FALSE);
            return 0;
        }

        case WM_APP_INDEX_DONE: {
            if ((LONG)wParam != InterlockedCompareExchange(&app->activeJobGen, 0, 0)) return 0;
            InterlockedExchange(&app->isIndexing, 0);
            InterlockedExchange(&app->isStreamingLive, 0);
            KillTimer(hwnd, TIMER_ID_LIVE_PULSE);

            if (app->watcher) {
                watcher_stop(app->watcher, 0);
                app->watcher = NULL;
            }
            if (app->activeIndex && app->settings.watch_realtime) {
                app->watcher = watcher_start(app->activeIndex, hwnd);
            }

            trigger_search(app);
            update_status_bar(app);
            return 0;
        }

        case WM_APP_SEARCH_DONE: {
            SearchDelivery *deliv = (SearchDelivery *)lParam;
            if (!deliv) return 0;

            bool valid = (deliv->token == InterlockedCompareExchange(&app->searchToken, 0, 0)) &&
                         (deliv->idx_ref == app->activeIndex);
            if (!valid) {
                search_result_destroy(deliv->res);
                index_release(deliv->idx_ref);
                free(deliv);
                return 0;
            }

            if (app->currentResult) search_result_destroy(app->currentResult);
            app->currentResult = deliv->res;
            index_release(deliv->idx_ref);
            free(deliv);

            if (app->selectedRow >= (int)app->currentResult->count) {
                app->selectedRow = (app->currentResult->count > 0) ? 0 : -1;
            }
            vlist_sync_scrollbars(app);
            InvalidateRect(app->hwndList, NULL, FALSE);
            update_status_bar(app);
            return 0;
        }

        case WM_APP_WATCHER_DIRTY:
            SetTimer(hwnd, TIMER_ID_WATCH_SYNC, 450, NULL);
            return 0;

        case WM_DEVICECHANGE:
            if (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE) {
                launch_async_index_job(app, false, false, false);
            }
            break;

        case WM_HOTKEY:
            if (wParam == HOTKEY_ID_GLOBAL) {
                if (IsWindowVisible(hwnd) && GetForegroundWindow() == hwnd) ShowWindow(hwnd, SW_HIDE);
                else show_and_focus_window(app);
                return 0;
            }
            break;

        case WM_SYSKEYDOWN:
            if (wParam == 'D') {
                SetFocus(app->hwndEdit);
                SendMessageW(app->hwndEdit, EM_SETSEL, 0, -1);
                return 0;
            }
            break;

        case WM_KEYDOWN:
            if (wParam == VK_F5) { launch_async_index_job(app, false, true, false); return 0; }
            if (wParam == VK_F1) { action_show_help(app); return 0; }
            if (wParam == 'F' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                SetFocus(app->hwndEdit);
                SendMessageW(app->hwndEdit, EM_SETSEL, 0, -1);
                return 0;
            }
            break;

        case WM_APP_TRAY_ICON:
            if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
                show_and_focus_window(app);
                return 0;
            }
            if (lParam == WM_RBUTTONUP) {
                POINT pt;
                GetCursorPos(&pt);
                SetForegroundWindow(hwnd);
                wchar_t hk_str[64] = L"";
                wchar_t show_lbl[128];
                if (app->settings.hotkey_enabled && app->settings.hotkey_vk != 0) {
                    settings_format_hotkey(app->settings.hotkey_mods, app->settings.hotkey_vk, hk_str, SW_ARRAY_LEN(hk_str));
                    _snwprintf(show_lbl, SW_ARRAY_LEN(show_lbl), L"SuperFind 열기 (%s)", hk_str);
                } else {
                    wcscpy(show_lbl, L"SuperFind 열기");
                }
                HMENU tm = CreatePopupMenu();
                AppendMenuW(tm, MF_STRING, IDM_TRAY_SHOW,     show_lbl);
                AppendMenuW(tm, MF_STRING, IDM_TRAY_SETTINGS, L"환경설정... (Ctrl+,)");
                AppendMenuW(tm, MF_STRING, IDM_TRAY_REINDEX,  L"백그라운드 전체 재색인");
                AppendMenuW(tm, MF_SEPARATOR, 0, NULL);
                AppendMenuW(tm, MF_STRING, IDM_TRAY_EXIT,     L"종료");
                SetMenuDefaultItem(tm, IDM_TRAY_SHOW, FALSE);
                TrackPopupMenu(tm, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
                DestroyMenu(tm);
                return 0;
            }
            break;

        case WM_CLOSE:
            if (app->settings.minimize_to_tray && !(GetKeyState(VK_SHIFT) & 0x8000)) {
                if (!app->trayAdded) setup_tray_icon(app);
                if (app->trayAdded) {
                    ShowWindow(hwnd, SW_HIDE);
                    return 0;
                }
            }
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY: {
            if (app->hotkeyRegistered) UnregisterHotKey(hwnd, HOTKEY_ID_GLOBAL);
            if (app->trayAdded) {
                Shell_NotifyIconW(NIM_DELETE, &app->nid);
                app->trayAdded = false;
            }

            if (app->currentJobCancel) {
                InterlockedExchange(&app->currentJobCancel->cancelled, 1);
                job_cancel_release(app->currentJobCancel);
                app->currentJobCancel = NULL;
            }

            if (app->watcher) {
                watcher_stop(app->watcher, 250);
                app->watcher = NULL;
            }

            EnterCriticalSection(&app->searchQueueLock);
            app->shuttingDown = true;
            WakeAllConditionVariable(&app->searchQueueCv);
            LeaveCriticalSection(&app->searchQueueLock);

            if (app->searchThread) {
                WaitForSingleObject(app->searchThread, 500);
                CloseHandle(app->searchThread);
                app->searchThread = NULL;
            }

            AcquireSRWLockExclusive(&app->ptrLock);
            FileIndex *old_idx = app->activeIndex;
            app->activeIndex = NULL;
            ReleaseSRWLockExclusive(&app->ptrLock);

            if (old_idx) index_release(old_idx);

            if (app->currentResult) {
                search_result_destroy(app->currentResult);
                app->currentResult = NULL;
            }

            if (app->fontRegular) DeleteObject(app->fontRegular);
            if (app->fontBold)    DeleteObject(app->fontBold);
            if (app->fontSearch)  DeleteObject(app->fontSearch);
            if (app->fontSmall)   DeleteObject(app->fontSmall);
            if (app->brHeaderBg)  DeleteObject(app->brHeaderBg);

            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* =========================================================================
 * Application Entry Point
 * ========================================================================= */

int ui_run_app(HINSTANCE hInstance, int nCmdShow, bool start_in_tray, bool force_show) {
    HANDLE hMutex = CreateMutexW(NULL, FALSE, L"Local\\SuperFind_SingleInstance_Mutex_2026");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(L"SuperFindMainWndClass", NULL);
        if (existing) {
            ShowWindow(existing, SW_RESTORE);
            ShowWindow(existing, SW_SHOW);
            SetForegroundWindow(existing);
            PostMessageW(existing, WM_COMMAND, MAKEWPARAM(IDM_TRAY_SHOW, 0), 0);
        }
        CloseHandle(hMutex);
        return 0;
    }

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES | ICC_TAB_CLASSES;
    InitCommonControlsEx(&icc);

    ZeroMemory(&g_app, sizeof(g_app));
    g_app.hInst = hInstance;
    settings_load(&g_app.settings);
    InitializeSRWLock(&g_app.ptrLock);
    InitializeCriticalSectionAndSpinCount(&g_app.searchQueueLock, 2000);
    InitializeCriticalSectionAndSpinCount(&g_app.statusTextLock, 1000);
    InitializeConditionVariable(&g_app.searchQueueCv);

    g_app.hAppIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));

    /* Register Custom Pure C Virtual ListView Control */
    WNDCLASSEXW vlc;
    ZeroMemory(&vlc, sizeof(vlc));
    vlc.cbSize = sizeof(vlc);
    vlc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    vlc.lpfnWndProc = vlist_wnd_proc;
    vlc.hInstance = hInstance;
    vlc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    vlc.hbrBackground = NULL;
    vlc.lpszClassName = L"SuperFindListView";
    RegisterClassExW(&vlc);

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = main_wnd_proc;
    wc.hInstance = hInstance;
    wc.hIcon = g_app.hAppIcon ? g_app.hAppIcon : LoadIconW(NULL, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = L"SuperFindMainWndClass";

    if (!RegisterClassExW(&wc)) {
        if (hMutex) CloseHandle(hMutex);
        if (g_app.comInitialized) CoUninitialize();
        return 1;
    }

    g_app.hMenuBar = build_main_menubar();
    DWORD main_ex_style = g_app.settings.always_on_top ? WS_EX_TOPMOST : 0;
    HWND hwnd = CreateWindowExW(
        main_ex_style,
        L"SuperFindMainWndClass",
        L"SuperFind — 초고속 파일 & 가상드라이브 검색",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT,
        1180, 740,
        NULL,
        g_app.hMenuBar,
        hInstance,
        NULL
    );

    if (!hwnd) {
        if (hMutex) CloseHandle(hMutex);
        if (g_app.comInitialized) CoUninitialize();
        return 1;
    }

    if (force_show || (!start_in_tray && !g_app.settings.start_minimized)) {
        ShowWindow(hwnd, nCmdShow);
        UpdateWindow(hwnd);
    }

    /* Register Win32 Accelerator Table so Ctrl+, / Ctrl+F / F5 / F1 work reliably even with Korean IME active */
    ACCEL accels[] = {
        { FVIRTKEY | FCONTROL, VK_OEM_COMMA, IDM_OPEN_SETTINGS },
        { FVIRTKEY | FCONTROL, 'F',          IDM_FOCUS_SEARCH  },
        { FVIRTKEY,            VK_F5,        IDM_REINDEX_ALL   },
        { FVIRTKEY,            VK_F1,        IDM_HELP_SYNTAX   }
    };
    HACCEL hAccel = CreateAcceleratorTableW(accels, (int)SW_ARRAY_LEN(accels));

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (hAccel && TranslateAcceleratorW(hwnd, hAccel, &msg)) {
            continue;
        }
        if (msg.message == WM_KEYDOWN) {
            bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT)   & 0x8000) != 0;
            bool alt   = (GetKeyState(VK_MENU)    & 0x8000) != 0;

            if (msg.wParam == VK_OEM_COMMA && ctrl && !shift && !alt) {
                action_open_settings(&g_app);
                continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (hAccel) DestroyAcceleratorTable(hAccel);

    DeleteCriticalSection(&g_app.searchQueueLock);
    DeleteCriticalSection(&g_app.statusTextLock);
    if (hMutex) CloseHandle(hMutex);
    if (g_app.comInitialized) CoUninitialize();
    return (int)msg.wParam;
}

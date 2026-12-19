#include "index.h"

#ifndef IO_REPARSE_TAG_MOUNT_POINT
#define IO_REPARSE_TAG_MOUNT_POINT (0xA0000003L)
#endif
#ifndef IO_REPARSE_TAG_SYMLINK
#define IO_REPARSE_TAG_SYMLINK     (0xA000000CL)
#endif
#ifndef FILE_ATTRIBUTE_RECALL_ON_OPEN
#define FILE_ATTRIBUTE_RECALL_ON_OPEN        0x00040000
#endif
#ifndef FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS
#define FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS 0x00400000
#endif

#define FRN_MASK        0x0000FFFFFFFFFFFFULL
#define NTFS_ROOT_FRN   0x0000000000000005ULL
#define MAX_CRAWL_DEPTH 80

#define SWDB_MAGIC      0x363242445753ULL /* "SWDB26" */
#define SWDB_VERSION    3u

#define MAX_CUSTOM_EXCLUDES 64

typedef struct ExcludeList {
    wchar_t wnames[MAX_CUSTOM_EXCLUDES][64];
    char    u8names[MAX_CUSTOM_EXCLUDES][128];
    uint32_t count;
} ExcludeList;

static void exclude_list_parse(ExcludeList *el, const wchar_t *semicolon_list) {
    ZeroMemory(el, sizeof(*el));
    if (!semicolon_list || !semicolon_list[0]) return;
    wchar_t buf[512];
    wcsncpy(buf, semicolon_list, SW_ARRAY_LEN(buf) - 1);
    buf[SW_ARRAY_LEN(buf) - 1] = L'\0';

    wchar_t *ctx = NULL;
    for (wchar_t *tok = wcstok_s(buf, L";,\r\n", &ctx); tok && el->count < MAX_CUSTOM_EXCLUDES; tok = wcstok_s(NULL, L";,\r\n", &ctx)) {
        while (*tok == L' ' || *tok == L'\t') tok++;
        size_t len = wcslen(tok);
        while (len > 0 && (tok[len - 1] == L' ' || tok[len - 1] == L'\t')) tok[--len] = L'\0';
        if (len == 0) continue;
        wcsncpy(el->wnames[el->count], tok, 63);
        el->wnames[el->count][63] = L'\0';
        sw_utf16_to_utf8(el->wnames[el->count], -1, el->u8names[el->count], 128);
        el->count++;
    }
}

static bool is_excluded_dir_w(const wchar_t *name, const ExcludeList *el) {
    if (_wcsicmp(name, L"$Recycle.Bin") == 0) return true;
    if (_wcsicmp(name, L"System Volume Information") == 0) return true;
    if (_wcsicmp(name, L"$WinREAgent") == 0) return true;
    if (_wcsicmp(name, L"Config.Msi") == 0) return true;
    if (_wcsicmp(name, L"$SysReset") == 0) return true;
    if (el) {
        for (uint32_t i = 0; i < el->count; i++) {
            if (_wcsicmp(name, el->wnames[i]) == 0) return true;
        }
    }
    return false;
}

static bool is_excluded_dir_u8(const char *name, const ExcludeList *el) {
    if (_stricmp(name, "$Recycle.Bin") == 0) return true;
    if (_stricmp(name, "System Volume Information") == 0) return true;
    if (_stricmp(name, "$WinREAgent") == 0) return true;
    if (_stricmp(name, "Config.Msi") == 0) return true;
    if (_stricmp(name, "$SysReset") == 0) return true;
    if (el) {
        for (uint32_t i = 0; i < el->count; i++) {
            if (_stricmp(name, el->u8names[i]) == 0) return true;
        }
    }
    return false;
}

static bool is_excluded_dir_name_w(const wchar_t *name) {
    return is_excluded_dir_w(name, NULL);
}

static bool is_deferred_heavy_dir_w(const wchar_t *name) {
    if (_wcsicmp(name, L"WinSxS") == 0) return true;
    if (_wcsicmp(name, L"servicing") == 0) return true;
    if (_wcsicmp(name, L"Package Cache") == 0) return true;
    if (_wcsicmp(name, L"Installer") == 0) return true;
    if (_wcsicmp(name, L"node_modules") == 0) return true;
    if (_wcsicmp(name, L".git") == 0) return true;
    return false;
}

static uint16_t find_ext_offset(const char *name, uint16_t len, bool is_dir) {
    if (is_dir || len == 0) return len;
    for (int i = (int)len - 1; i > 0; i--) {
        if (name[i] == '.') {
            return (uint16_t)(i + 1);
        }
        if (name[i] == '\\' || name[i] == '/') break;
    }
    return len;
}

static bool ext_in_list(const char *ext_lower, const char *const *list, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (strcmp(ext_lower, list[i]) == 0) return true;
    }
    return false;
}

uint8_t index_classify_ext(const char *ext_utf8, uint16_t ext_len, bool is_dir) {
    if (is_dir) return FILE_CAT_FOLDER;
    if (ext_len == 0 || ext_len > 15) return FILE_CAT_OTHER;

    char low[16];
    for (uint16_t i = 0; i < ext_len; i++) {
        low[i] = (char)sw_ascii_lower((unsigned char)ext_utf8[i]);
    }
    low[ext_len] = '\0';

    static const char *const docs[] = {
        "pdf", "doc", "docx", "xls", "xlsx", "csv", "ppt", "pptx",
        "hwp", "hwpx", "txt", "md", "rtf", "odt", "ods", "odp", "epub"
    };
    static const char *const imgs[] = {
        "jpg", "jpeg", "png", "gif", "webp", "bmp", "svg", "ico",
        "tif", "tiff", "heic", "avif", "psd", "ai", "raw"
    };
    static const char *const vids[] = {
        "mp4", "mkv", "avi", "mov", "wmv", "webm", "flv", "m4v", "mpeg", "mpg", "ts"
    };
    static const char *const auds[] = {
        "mp3", "wav", "flac", "aac", "ogg", "m4a", "wma", "opus", "mid"
    };
    static const char *const arcs[] = {
        "zip", "7z", "rar", "tar", "gz", "bz2", "xz", "zst", "iso", "cab", "egg", "alz"
    };
    static const char *const codes[] = {
        "c", "h", "cpp", "hpp", "cc", "cs", "go", "rs", "py", "js", "ts",
        "tsx", "jsx", "java", "kt", "swift", "html", "css", "json", "xml",
        "yaml", "yml", "toml", "ini", "sql", "sh", "bat", "ps1", "exe", "dll", "sln"
    };

    if (ext_in_list(low, docs, SW_ARRAY_LEN(docs)))   return FILE_CAT_DOC;
    if (ext_in_list(low, imgs, SW_ARRAY_LEN(imgs)))   return FILE_CAT_IMAGE;
    if (ext_in_list(low, vids, SW_ARRAY_LEN(vids)))   return FILE_CAT_VIDEO;
    if (ext_in_list(low, auds, SW_ARRAY_LEN(auds)))   return FILE_CAT_AUDIO;
    if (ext_in_list(low, arcs, SW_ARRAY_LEN(arcs)))   return FILE_CAT_ARCHIVE;
    if (ext_in_list(low, codes, SW_ARRAY_LEN(codes))) return FILE_CAT_CODE;
    return FILE_CAT_OTHER;
}

/* =========================================================================
 * O(1) Parent+Name Hash Table (Writer-Side Only for Watcher)
 * ========================================================================= */

static inline uint32_t hash_parent_name_u8(uint32_t parent_idx, const char *name_u8) {
    uint32_t h = 2166136261u ^ (parent_idx * 2654435761u);
    for (const unsigned char *p = (const unsigned char *)name_u8; *p; p++) {
        h ^= sw_ascii_lower(*p);
        h *= 16777619u;
    }
    h ^= h >> 16;
    return h;
}

static bool lookup_map_grow(FileIndex *idx, uint32_t min_cap) {
    ChildHashTable *ht = &idx->lookup_map;
    uint32_t new_cap = ht->capacity ? (ht->capacity * 2u) : 65536u;
    while (new_cap < min_cap) new_cap *= 2u;

    uint32_t *new_slots = (uint32_t *)calloc(new_cap, sizeof(uint32_t));
    if (!new_slots) return false;

    uint32_t mask = new_cap - 1u;
    if (ht->slots) {
        for (uint32_t i = 0; i < ht->capacity; i++) {
            uint32_t v = ht->slots[i];
            if (v == 0) continue;
            uint32_t eidx = v - 1u;
            const FileEntry *fe = index_entry_at(idx, eidx);
            if (fe->flags & ENTRY_FLAG_DELETED) continue;
            uint32_t slot = hash_parent_name_u8(fe->parent_idx, index_name_at(idx, fe->name_offset)) & mask;
            while (new_slots[slot] != 0) slot = (slot + 1u) & mask;
            new_slots[slot] = v;
        }
        free(ht->slots);
    }

    ht->slots = new_slots;
    ht->capacity = new_cap;
    return true;
}

static void lookup_map_insert_locked(FileIndex *idx, uint32_t eidx) {
    ChildHashTable *ht = &idx->lookup_map;
    if (!ht->slots) return; /* Only maintained once watcher initializes lookup_map */

    if ((uint64_t)(ht->used + 1u) * 10ULL >= (uint64_t)ht->capacity * 6ULL) {
        if (!lookup_map_grow(idx, ht->capacity * 2u)) return;
    }

    const FileEntry *fe = index_entry_at(idx, eidx);
    const char *name = index_name_at(idx, fe->name_offset);
    uint32_t mask = ht->capacity - 1u;
    uint32_t slot = hash_parent_name_u8(fe->parent_idx, name) & mask;

    while (ht->slots[slot] != 0) {
        uint32_t existing = ht->slots[slot] - 1u;
        const FileEntry *efe = index_entry_at(idx, existing);
        if (efe->parent_idx == fe->parent_idx && _stricmp(index_name_at(idx, efe->name_offset), name) == 0) {
            ht->slots[slot] = eidx + 1u;
            return;
        }
        slot = (slot + 1u) & mask;
    }
    ht->slots[slot] = eidx + 1u;
    ht->used++;
}

static uint32_t lookup_map_find_locked(const FileIndex *idx, uint32_t parent_idx, const char *name_u8) {
    const ChildHashTable *ht = &idx->lookup_map;
    if (!ht->slots || ht->capacity == 0) return INDEX_NONE;

    uint32_t mask = ht->capacity - 1u;
    uint32_t slot = hash_parent_name_u8(parent_idx, name_u8) & mask;

    for (uint32_t probe = 0; probe < ht->capacity; probe++) {
        uint32_t v = ht->slots[slot];
        if (v == 0) return INDEX_NONE;
        uint32_t eidx = v - 1u;
        const FileEntry *fe = index_entry_at(idx, eidx);
        if (!(fe->flags & ENTRY_FLAG_DELETED) &&
            fe->parent_idx == parent_idx &&
            _stricmp(index_name_at(idx, fe->name_offset), name_u8) == 0) {
            return eidx;
        }
        slot = (slot + 1u) & mask;
    }
    return INDEX_NONE;
}

void index_ensure_lookup_map(FileIndex *idx) {
    if (!idx) return;
    EnterCriticalSection(&idx->write_lock);
    if (!idx->lookup_map.slots) {
        uint32_t n = idx->writer_count;
        uint32_t cap = 65536u;
        while (cap < n * 2u && cap < (1u << 24)) cap *= 2u;
        if (lookup_map_grow(idx, cap)) {
            uint32_t mask = idx->lookup_map.capacity - 1u;
            uint32_t used = 0;
            for (uint32_t i = 0; i < n; i++) {
                const FileEntry *fe = index_entry_at(idx, i);
                if (fe->flags & (ENTRY_FLAG_DELETED | ENTRY_FLAG_ROOT)) continue;
                uint32_t slot = hash_parent_name_u8(fe->parent_idx, index_name_at(idx, fe->name_offset)) & mask;
                while (idx->lookup_map.slots[slot] != 0) slot = (slot + 1u) & mask;
                idx->lookup_map.slots[slot] = i + 1u;
                used++;
            }
            idx->lookup_map.used = used;
        }
    }
    LeaveCriticalSection(&idx->write_lock);
}

/* =========================================================================
 * Paged Arena Allocation & Lifecycle (Reference Counted)
 * ========================================================================= */

static bool ensure_entry_page_locked(FileIndex *idx, uint32_t page_idx) {
    if (page_idx >= MAX_ENTRY_PAGES) return false;
    if (idx->entry_pages[page_idx]) return true;
    FileEntry *pg = (FileEntry *)calloc(ENTRY_PAGE_SIZE, sizeof(FileEntry));
    if (!pg) return false;
    MemoryBarrier();
    idx->entry_pages[page_idx] = pg;
    if (page_idx + 1u > idx->entry_page_count) {
        idx->entry_page_count = page_idx + 1u;
    }
    return true;
}

static uint32_t alloc_string_locked(FileIndex *idx, const char *utf8, uint16_t len) {
    uint32_t need = (uint32_t)len + 1u;
    if (need > STR_PAGE_SIZE) return UINT32_MAX;

    if (idx->str_page_count == 0) {
        char *pg = (char *)malloc(STR_PAGE_SIZE);
        if (!pg) return UINT32_MAX;
        idx->str_pages[0] = pg;
        idx->str_page_count = 1;
        idx->cur_str_page = 0;
        idx->cur_str_used = 0;
    }

    if (idx->cur_str_used + need > STR_PAGE_SIZE) {
        uint32_t next_pg = idx->cur_str_page + 1u;
        if (next_pg >= MAX_STR_PAGES) return UINT32_MAX;
        char *pg = (char *)malloc(STR_PAGE_SIZE);
        if (!pg) return UINT32_MAX;
        MemoryBarrier();
        idx->str_pages[next_pg] = pg;
        idx->str_page_count = next_pg + 1u;
        idx->cur_str_page = next_pg;
        idx->cur_str_used = 0;
    }

    uint32_t off = idx->cur_str_used;
    char *dst = idx->str_pages[idx->cur_str_page] + off;
    memcpy(dst, utf8, len);
    dst[len] = '\0';
    idx->cur_str_used += need;
    InterlockedAdd64(&idx->total_str_bytes, (LONGLONG)need);

    return (idx->cur_str_page << STR_PAGE_SHIFT) | off;
}

FileIndex *index_create(void) {
    sw_common_init();
    FileIndex *idx = (FileIndex *)calloc(1, sizeof(FileIndex));
    if (!idx) return NULL;

    idx->ref_count = 1;
    for (uint32_t i = 0; i < MAX_DRIVE_SOURCES; i++) {
        idx->drive_root_idx[i] = INDEX_NONE;
    }
    InitializeCriticalSectionAndSpinCount(&idx->write_lock, 2000);
    return idx;
}

FileIndex *index_retain(FileIndex *idx) {
    if (idx) InterlockedIncrement(&idx->ref_count);
    return idx;
}

void index_release(FileIndex *idx) {
    if (!idx) return;
    if (InterlockedDecrement(&idx->ref_count) == 0) {
        DeleteCriticalSection(&idx->write_lock);
        for (uint32_t i = 0; i < idx->entry_page_count; i++) {
            free(idx->entry_pages[i]);
        }
        for (uint32_t i = 0; i < idx->str_page_count; i++) {
            free(idx->str_pages[i]);
        }
        free(idx->lookup_map.slots);
        free(idx);
    }
}

void index_prepare_roots(FileIndex *idx, const DriveManager *dm) {
    if (!idx || !dm) return;
    EnterCriticalSection(&idx->write_lock);
    if (idx->drive_count == 0) {
        idx->drive_count = dm->count;
        for (uint32_t i = 0; i < dm->count; i++) {
            idx->drives[i] = dm->sources[i];
            idx->drives[i].file_count = 0;
            idx->drives[i].dir_count = 0;

            char root_u8[1024];
            int rlen = sw_utf16_to_utf8(dm->sources[i].root_no_slash, -1, root_u8, sizeof(root_u8));
            uint8_t rflags = ENTRY_FLAG_DIR | ENTRY_FLAG_ROOT | ENTRY_FLAG_META_LOADED;
            if (dm->sources[i].is_virtual) rflags |= ENTRY_FLAG_VIRTUAL;

            idx->drive_root_idx[i] = index_add_entry(
                idx, INDEX_NONE, root_u8, (uint16_t)rlen, 0, 0, (uint8_t)i, rflags, false
            );
        }
    }
    LeaveCriticalSection(&idx->write_lock);
}

uint32_t index_add_entry(
    FileIndex  *idx,
    uint32_t    parent_idx,
    const char *name_utf8,
    uint16_t    name_len,
    uint64_t    size,
    uint64_t    mtime,
    uint8_t     drive_id,
    uint8_t     flags,
    bool        acquire_write_lock
) {
    if (acquire_write_lock) EnterCriticalSection(&idx->write_lock);

    uint32_t eidx = idx->writer_count;
    uint32_t pg = eidx >> ENTRY_PAGE_SHIFT;
    if (!ensure_entry_page_locked(idx, pg)) {
        if (acquire_write_lock) LeaveCriticalSection(&idx->write_lock);
        return INDEX_NONE;
    }

    uint32_t str_off = alloc_string_locked(idx, name_utf8, name_len);
    if (str_off == UINT32_MAX) {
        if (acquire_write_lock) LeaveCriticalSection(&idx->write_lock);
        return INDEX_NONE;
    }

    bool is_dir = (flags & ENTRY_FLAG_DIR) != 0;
    uint16_t ext_off = find_ext_offset(name_utf8, name_len, is_dir);
    uint8_t cat = index_classify_ext(name_utf8 + ext_off, (uint16_t)(name_len - ext_off), is_dir);

    FileEntry *fe = index_entry_mut(idx, eidx);
    fe->parent_idx  = parent_idx;
    fe->name_offset = str_off;
    fe->size        = size;
    fe->mtime       = mtime;
    fe->name_len    = name_len;
    fe->ext_offset  = ext_off;
    fe->drive_id    = drive_id;
    fe->flags       = flags;
    fe->category    = cat;
    fe->reserved    = 0;

    idx->writer_count = eidx + 1u;

    if (idx->lookup_map.slots && !(flags & (ENTRY_FLAG_ROOT | ENTRY_FLAG_DELETED))) {
        lookup_map_insert_locked(idx, eidx);
    }

    /* Release fence: ensure entry + string page writes are globally visible BEFORE publishing count! */
    MemoryBarrier();
    InterlockedExchange(&idx->published_count, (LONG)(eidx + 1u));

    if (!(flags & (ENTRY_FLAG_ROOT | ENTRY_FLAG_DELETED))) {
        if (is_dir) {
            InterlockedIncrement(&idx->total_dirs);
            if (drive_id < idx->drive_count) idx->drives[drive_id].dir_count++;
        } else {
            InterlockedIncrement(&idx->total_files);
            if (drive_id < idx->drive_count) idx->drives[drive_id].file_count++;
            if (flags & ENTRY_FLAG_VIRTUAL) InterlockedIncrement(&idx->virtual_files);
        }
    }

    if (acquire_write_lock) LeaveCriticalSection(&idx->write_lock);
    return eidx;
}

/* =========================================================================
 * Backend 1: Direct NTFS MFT / USN Enumeration (Admin Mode)
 * ========================================================================= */

typedef struct MftDirHashSlot {
    uint64_t frn;
    uint32_t entry_idx;
    uint64_t parent_frn;
    uint8_t  excl_state;
} MftDirHashSlot;

typedef struct MftPendingLink {
    uint32_t entry_idx;
    uint64_t parent_frn;
} MftPendingLink;

static uint32_t mft_hash_next_pow2(uint32_t n) {
    uint32_t p = 4096;
    while (p < n) p <<= 1;
    return p;
}

static inline uint64_t hash_frn64(uint64_t x) {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

static MftDirHashSlot *mft_dir_lookup(MftDirHashSlot *tab, uint32_t mask, uint64_t frn) {
    uint32_t slot = (uint32_t)(hash_frn64(frn) & mask);
    while (tab[slot].frn != 0) {
        if (tab[slot].frn == frn) return &tab[slot];
        slot = (slot + 1u) & mask;
    }
    return NULL;
}

static void mft_dir_insert(MftDirHashSlot *tab, uint32_t mask, uint64_t frn, uint32_t entry_idx, uint64_t parent_frn, uint8_t excl) {
    uint32_t slot = (uint32_t)(hash_frn64(frn) & mask);
    while (tab[slot].frn != 0 && tab[slot].frn != frn) {
        slot = (slot + 1u) & mask;
    }
    tab[slot].frn = frn;
    tab[slot].entry_idx = entry_idx;
    tab[slot].parent_frn = parent_frn;
    tab[slot].excl_state = excl;
}

static uint8_t mft_check_dir_excluded(MftDirHashSlot *tab, uint32_t mask, MftDirHashSlot *node, int depth) {
    if (!node) return 2;
    if (node->excl_state != 0) return node->excl_state;
    if (depth > 96) {
        node->excl_state = 2;
        return 2;
    }
    MftDirHashSlot *parent = mft_dir_lookup(tab, mask, node->parent_frn);
    uint8_t st = mft_check_dir_excluded(tab, mask, parent, depth + 1);
    node->excl_state = st;
    return st;
}

static bool index_drive_ntfs_mft(
    FileIndex         *idx,
    uint8_t            drive_id,
    uint32_t           root_entry_idx,
    const ExcludeList *excludes,
    volatile LONG     *cancel_flag,
    IndexProgressFn    progress_cb,
    void              *userdata
) {
    const DriveSource *ds = &idx->drives[drive_id];
    if (!ds->can_try_mft || ds->letter == 0) return false;

    wchar_t vol_dev[16];
    _snwprintf(vol_dev, SW_ARRAY_LEN(vol_dev), L"\\\\.\\%c:", ds->letter);

    HANDLE hVol = CreateFileW(
        vol_dev, GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, 0, NULL
    );
    if (hVol == INVALID_HANDLE_VALUE) return false;

    USN_JOURNAL_DATA_V0 journal;
    ZeroMemory(&journal, sizeof(journal));
    DWORD cb = 0;
    if (!DeviceIoControl(hVol, FSCTL_QUERY_USN_JOURNAL, NULL, 0, &journal, sizeof(journal), &cb, NULL)) {
        CloseHandle(hVol);
        return false;
    }

    const DWORD BUF_SZ = 256 * 1024;
    BYTE *buf = (BYTE *)malloc(BUF_SZ);
    uint32_t pend_cap = 131072, pend_cnt = 0;
    MftPendingLink *pending = (MftPendingLink *)malloc((size_t)pend_cap * sizeof(MftPendingLink));
    uint32_t dir_cap = 32768, dir_cnt = 0;
    MftDirHashSlot *raw_dirs = (MftDirHashSlot *)malloc((size_t)dir_cap * sizeof(MftDirHashSlot));

    if (!buf || !pending || !raw_dirs) {
        free(buf); free(pending); free(raw_dirs);
        CloseHandle(hVol);
        return false;
    }

    MFT_ENUM_DATA_V0 med = { 0, 0, journal.NextUsn };
    double last_prog = sw_time_ms();
    bool enum_failed = false;

    for (;;) {
        if (cancel_flag && InterlockedCompareExchange((volatile LONG *)cancel_flag, 0, 0) != 0) {
            enum_failed = true;
            break;
        }

        DWORD bytes_ret = 0;
        BOOL ok = DeviceIoControl(hVol, FSCTL_ENUM_USN_DATA, &med, sizeof(med), buf, BUF_SZ, &bytes_ret, NULL);
        if (!ok) {
            if (GetLastError() == ERROR_HANDLE_EOF) break;
            enum_failed = true;
            break;
        }
        if (bytes_ret <= sizeof(USN)) break;

        med.StartFileReferenceNumber = *(DWORDLONG *)buf;
        DWORD offset = sizeof(DWORDLONG);

        EnterCriticalSection(&idx->write_lock);
        while (offset + sizeof(USN_RECORD_V2) <= bytes_ret) {
            const USN_RECORD_V2 *rec = (const USN_RECORD_V2 *)(buf + offset);
            if (rec->RecordLength == 0) break;

            uint64_t frn = rec->FileReferenceNumber & FRN_MASK;
            uint64_t pfrn = rec->ParentFileReferenceNumber & FRN_MASK;
            const wchar_t *wname = (const wchar_t *)((const BYTE *)rec + rec->FileNameOffset);
            int wlen = rec->FileNameLength / sizeof(wchar_t);

            if (wlen > 0 && frn != NTFS_ROOT_FRN && !(wname[0] == L'$' && pfrn == NTFS_ROOT_FRN && wcsncmp(wname, L"$Recycle", 8) != 0)) {
                char u8[1024];
                int u8_len = sw_utf16_to_utf8(wname, wlen, u8, sizeof(u8));
                if (u8_len > 0 && u8_len < 1000) {
                    bool is_dir = (rec->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                    uint8_t flags = ENTRY_FLAG_DELETED | (is_dir ? ENTRY_FLAG_DIR : 0);
                    if (rec->FileAttributes & FILE_ATTRIBUTE_HIDDEN) flags |= ENTRY_FLAG_HIDDEN;

                    uint32_t eidx = index_add_entry(idx, root_entry_idx, u8, (uint16_t)u8_len, 0, 0, drive_id, flags, false);
                    if (eidx != INDEX_NONE) {
                        if (pend_cnt >= pend_cap) {
                            pend_cap *= 2;
                            MftPendingLink *np = (MftPendingLink *)realloc(pending, (size_t)pend_cap * sizeof(MftPendingLink));
                            if (!np) { enum_failed = true; break; }
                            pending = np;
                        }
                        pending[pend_cnt].entry_idx = eidx;
                        pending[pend_cnt].parent_frn = pfrn;
                        pend_cnt++;

                        if (is_dir) {
                            if (dir_cnt >= dir_cap) {
                                dir_cap *= 2;
                                MftDirHashSlot *nd = (MftDirHashSlot *)realloc(raw_dirs, (size_t)dir_cap * sizeof(MftDirHashSlot));
                                if (!nd) { enum_failed = true; break; }
                                raw_dirs = nd;
                            }
                            raw_dirs[dir_cnt].frn = frn;
                            raw_dirs[dir_cnt].entry_idx = eidx;
                            raw_dirs[dir_cnt].parent_frn = pfrn;
                            raw_dirs[dir_cnt].excl_state = is_excluded_dir_u8(u8, excludes) ? 2 : 0;
                            dir_cnt++;
                        }
                    }
                }
            }
            offset += rec->RecordLength;
        }
        LeaveCriticalSection(&idx->write_lock);

        if (enum_failed) break;
        if (progress_cb) {
            double now = sw_time_ms();
            if (now - last_prog >= 150.0) {
                last_prog = now;
                progress_cb(pend_cnt, dir_cnt, ds->badge_text, userdata);
            }
        }
    }

    CloseHandle(hVol);
    free(buf);

    if (enum_failed || pend_cnt == 0) {
        free(pending); free(raw_dirs);
        return false;
    }

    uint32_t hash_sz = mft_hash_next_pow2((dir_cnt + 4u) * 2u);
    uint32_t hash_mask = hash_sz - 1u;
    MftDirHashSlot *htab = (MftDirHashSlot *)calloc(hash_sz, sizeof(MftDirHashSlot));
    if (!htab) {
        free(pending); free(raw_dirs);
        return false;
    }

    mft_dir_insert(htab, hash_mask, NTFS_ROOT_FRN, root_entry_idx, NTFS_ROOT_FRN, 1);
    for (uint32_t i = 0; i < dir_cnt; i++) {
        mft_dir_insert(htab, hash_mask, raw_dirs[i].frn, raw_dirs[i].entry_idx, raw_dirs[i].parent_frn, raw_dirs[i].excl_state);
    }
    free(raw_dirs);

    uint32_t linked_ok = 0;
    EnterCriticalSection(&idx->write_lock);
    for (uint32_t i = 0; i < pend_cnt; i++) {
        uint32_t eidx = pending[i].entry_idx;
        FileEntry *fe = index_entry_mut(idx, eidx);
        MftDirHashSlot *pnode = mft_dir_lookup(htab, hash_mask, pending[i].parent_frn);

        bool excluded = (!pnode || mft_check_dir_excluded(htab, hash_mask, pnode, 0) == 2) ||
                        ((fe->flags & ENTRY_FLAG_DIR) && is_excluded_dir_u8(index_name_at(idx, fe->name_offset), excludes));

        if (!excluded) {
            fe->parent_idx = pnode->entry_idx;
            MemoryBarrier();
            fe->flags &= ~ENTRY_FLAG_DELETED;
            if (fe->flags & ENTRY_FLAG_DIR) {
                InterlockedIncrement(&idx->total_dirs);
                idx->drives[drive_id].dir_count++;
            } else {
                InterlockedIncrement(&idx->total_files);
                idx->drives[drive_id].file_count++;
            }
            linked_ok++;
        }
    }
    if (linked_ok > 0) idx->used_mft_any = true;
    LeaveCriticalSection(&idx->write_lock);

    free(htab);
    free(pending);
    return linked_ok > 0;
}

/* =========================================================================
 * Backend 2: Throttled Distributed Multi-Threaded Per-Drive Priority Crawler
 * Runs at THREAD_PRIORITY_BELOW_NORMAL with balanced worker count so the OS
 * and GUI remain 100% responsive while indexing local + virtual drives!
 * ========================================================================= */

typedef struct CrawlDirTask {
    wchar_t *dir_path;
    uint32_t dir_entry_idx;
    uint8_t  drive_id;
    uint8_t  depth;
    bool     is_virtual;
    bool     low_prio;
} CrawlDirTask;

typedef struct TaskDeque {
    CrawlDirTask *items;
    uint32_t      head;
    uint32_t      count;
    uint32_t      cap;
} TaskDeque;

typedef struct DriveCrawlPool {
    FileIndex          *idx;
    uint8_t             drive_id;
    bool                throttled;
    const ExcludeList  *excludes;
    TaskDeque           shallow_q;  /* Depth <= 2 breadth-first for instant top-level visibility */
    TaskDeque           hi_q;       /* User folders, projects, virtual drives */
    TaskDeque           lo_q;       /* WinSxS, servicing, Package Cache, node_modules, .git */
    LONG                active_workers;
    CRITICAL_SECTION    q_lock;
    CONDITION_VARIABLE  q_cv;
    volatile LONG      *cancel_flag;
    IndexProgressFn     progress_cb;
    void               *userdata;
    volatile LONGLONG  *shared_last_prog_tick;
} DriveCrawlPool;

static void deque_push(TaskDeque *dq, const wchar_t *path, uint32_t entry_idx, uint8_t drive_id, uint8_t depth, bool is_virt, bool low_prio) {
    size_t len = wcslen(path);
    wchar_t *copy = (wchar_t *)malloc((len + 2) * sizeof(wchar_t));
    if (!copy) return;
    memcpy(copy, path, (len + 1) * sizeof(wchar_t));

    if (dq->count >= dq->cap) {
        uint32_t new_cap = dq->cap ? (dq->cap * 2u) : 1024u;
        CrawlDirTask *nq = (CrawlDirTask *)malloc((size_t)new_cap * sizeof(CrawlDirTask));
        if (!nq) { free(copy); return; }
        for (uint32_t i = 0; i < dq->count; i++) {
            nq[i] = dq->items[(dq->head + i) % dq->cap];
        }
        free(dq->items);
        dq->items = nq;
        dq->head = 0;
        dq->cap = new_cap;
    }

    uint32_t tail = (dq->head + dq->count) % dq->cap;
    dq->items[tail].dir_path = copy;
    dq->items[tail].dir_entry_idx = entry_idx;
    dq->items[tail].drive_id = drive_id;
    dq->items[tail].depth = depth;
    dq->items[tail].is_virtual = is_virt;
    dq->items[tail].low_prio = low_prio;
    dq->count++;
}

static bool deque_pop(TaskDeque *dq, bool force_fifo, CrawlDirTask *out) {
    if (dq->count == 0) return false;
    if (force_fifo || dq->count < 48) {
        *out = dq->items[dq->head];
        dq->head = (dq->head + 1u) % dq->cap;
    } else {
        uint32_t tail = (dq->head + dq->count - 1u) % dq->cap;
        *out = dq->items[tail];
    }
    dq->count--;
    return true;
}

static void deque_free_all(TaskDeque *dq) {
    for (uint32_t i = 0; i < dq->count; i++) {
        free(dq->items[(dq->head + i) % dq->cap].dir_path);
    }
    free(dq->items);
    ZeroMemory(dq, sizeof(*dq));
}

#define LOCAL_BATCH_MAX 128

typedef struct LocalPendingItem {
    uint16_t name_buf_off;
    uint16_t name_len;
    uint64_t size;
    uint64_t mtime;
    uint8_t  flags;
    bool     enqueue_subdir;
    bool     subdir_low_prio;
    wchar_t *subdir_full_path;
} LocalPendingItem;

static void flush_drive_batch(
    DriveCrawlPool     *pool,
    const CrawlDirTask *task,
    LocalPendingItem   *items,
    uint32_t            item_count,
    const char         *name_buf
) {
    if (item_count == 0) return;
    FileIndex *idx = pool->idx;
    uint32_t created_indices[LOCAL_BATCH_MAX];
    uint32_t subdirs_added = 0;

    EnterCriticalSection(&idx->write_lock);
    for (uint32_t i = 0; i < item_count; i++) {
        created_indices[i] = index_add_entry(
            idx,
            task->dir_entry_idx,
            name_buf + items[i].name_buf_off,
            items[i].name_len,
            items[i].size,
            items[i].mtime,
            task->drive_id,
            items[i].flags,
            false
        );
        if (items[i].enqueue_subdir && created_indices[i] != INDEX_NONE) {
            subdirs_added++;
        }
    }
    uint32_t cur_files = (uint32_t)InterlockedCompareExchange(&idx->total_files, 0, 0);
    uint32_t cur_dirs = (uint32_t)InterlockedCompareExchange(&idx->total_dirs, 0, 0);
    LeaveCriticalSection(&idx->write_lock);

    if (subdirs_added > 0) {
        EnterCriticalSection(&pool->q_lock);
        for (uint32_t i = 0; i < item_count; i++) {
            if (items[i].enqueue_subdir && created_indices[i] != INDEX_NONE && items[i].subdir_full_path) {
                uint8_t next_depth = (uint8_t)(task->depth + 1);
                TaskDeque *target_q;
                if (items[i].subdir_low_prio) target_q = &pool->lo_q;
                else if (next_depth <= 2)     target_q = &pool->shallow_q;
                else                          target_q = &pool->hi_q;

                deque_push(target_q, items[i].subdir_full_path, created_indices[i],
                           task->drive_id, next_depth, task->is_virtual, items[i].subdir_low_prio);
            }
            if (items[i].subdir_full_path) {
                free(items[i].subdir_full_path);
                items[i].subdir_full_path = NULL;
            }
        }
        WakeAllConditionVariable(&pool->q_cv);
        LeaveCriticalSection(&pool->q_lock);
    } else {
        for (uint32_t i = 0; i < item_count; i++) {
            if (items[i].subdir_full_path) {
                free(items[i].subdir_full_path);
                items[i].subdir_full_path = NULL;
            }
        }
    }

    if (pool->progress_cb && pool->shared_last_prog_tick) {
        LONGLONG now_tick = (LONGLONG)GetTickCount64();
        LONGLONG prev = InterlockedCompareExchange64(pool->shared_last_prog_tick, 0, 0);
        if (now_tick - prev >= 200) {
            if (InterlockedCompareExchange64(pool->shared_last_prog_tick, now_tick, prev) == prev) {
                pool->progress_cb(cur_files, cur_dirs, idx->drives[task->drive_id].badge_text, pool->userdata);
            }
        }
    }
}

static void build_find_pattern(const wchar_t *dir_path, wchar_t *pattern, size_t cap) {
    size_t len = wcslen(dir_path);
    if (len < 236) {
        _snwprintf(pattern, cap, L"%s*", dir_path);
    } else if (dir_path[0] == L'\\' && dir_path[1] == L'\\') {
        if (dir_path[2] == L'?') _snwprintf(pattern, cap, L"%s*", dir_path);
        else _snwprintf(pattern, cap, L"\\\\?\\UNC\\%s*", dir_path + 2);
    } else {
        _snwprintf(pattern, cap, L"\\\\?\\%s*", dir_path);
    }
}

static DWORD WINAPI drive_crawl_worker_proc(LPVOID param) {
    DriveCrawlPool *pool = (DriveCrawlPool *)param;
    if (pool->throttled) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    }

    LocalPendingItem *batch = (LocalPendingItem *)malloc(LOCAL_BATCH_MAX * sizeof(LocalPendingItem));
    const uint32_t NAME_BUF_CAP = 32768;
    char *name_buf = (char *)malloc(NAME_BUF_CAP);
    wchar_t *pattern = (wchar_t *)malloc(4096 * sizeof(wchar_t));

    if (!batch || !name_buf || !pattern) {
        free(batch); free(name_buf); free(pattern);
        return 0;
    }

    uint32_t dirs_processed = 0;

    for (;;) {
        CrawlDirTask task;
        ZeroMemory(&task, sizeof(task));

        EnterCriticalSection(&pool->q_lock);
        while (pool->shallow_q.count == 0 && pool->hi_q.count == 0 && pool->lo_q.count == 0 && pool->active_workers > 0) {
            if (pool->cancel_flag && InterlockedCompareExchange((volatile LONG *)pool->cancel_flag, 0, 0) != 0) {
                break;
            }
            SleepConditionVariableCS(&pool->q_cv, &pool->q_lock, INFINITE);
        }

        bool cancelled = (pool->cancel_flag && InterlockedCompareExchange((volatile LONG *)pool->cancel_flag, 0, 0) != 0);
        if (cancelled || (pool->shallow_q.count == 0 && pool->hi_q.count == 0 && pool->lo_q.count == 0 && pool->active_workers == 0)) {
            LeaveCriticalSection(&pool->q_lock);
            break;
        }

        bool popped = deque_pop(&pool->shallow_q, true, &task) ||
                      deque_pop(&pool->hi_q, false, &task) ||
                      deque_pop(&pool->lo_q, false, &task);
        if (!popped) {
            LeaveCriticalSection(&pool->q_lock);
            continue;
        }
        pool->active_workers++;
        LeaveCriticalSection(&pool->q_lock);

        build_find_pattern(task.dir_path, pattern, 4096);
        WIN32_FIND_DATAW fd;
        HANDLE hFind = FindFirstFileExW(
            pattern, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH
        );

        if (hFind != INVALID_HANDLE_VALUE) {
            uint32_t b_cnt = 0;
            uint32_t nb_used = 0;
            size_t parent_wlen = wcslen(task.dir_path);

            do {
                if (pool->cancel_flag && InterlockedCompareExchange((volatile LONG *)pool->cancel_flag, 0, 0) != 0) {
                    break;
                }

                const wchar_t *fn = fd.cFileName;
                if (fn[0] == L'.' && (fn[1] == L'\0' || (fn[1] == L'.' && fn[2] == L'\0'))) {
                    continue;
                }

                bool is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                if (is_dir && is_excluded_dir_w(fn, pool->excludes)) {
                    continue;
                }

                char u8[1024];
                int u8_len = sw_utf16_to_utf8(fn, -1, u8, sizeof(u8));
                if (u8_len <= 0 || u8_len >= 1000) continue;

                if (b_cnt >= LOCAL_BATCH_MAX || nb_used + (uint32_t)u8_len + 2u > NAME_BUF_CAP) {
                    flush_drive_batch(pool, &task, batch, b_cnt, name_buf);
                    b_cnt = 0;
                    nb_used = 0;
                }

                uint8_t flags = ENTRY_FLAG_META_LOADED;
                if (is_dir) flags |= ENTRY_FLAG_DIR;
                if (task.is_virtual) flags |= ENTRY_FLAG_VIRTUAL;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) flags |= ENTRY_FLAG_HIDDEN;
                if (fd.dwFileAttributes & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) {
                    flags |= ENTRY_FLAG_CLOUD_OFFLINE;
                }

                uint64_t fsize = is_dir ? 0ULL : (((uint64_t)fd.nFileSizeHigh << 32) | (uint64_t)fd.nFileSizeLow);
                uint64_t fmtime = ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | (uint64_t)fd.ftLastWriteTime.dwLowDateTime;

                LocalPendingItem *it = &batch[b_cnt++];
                it->name_buf_off = (uint16_t)nb_used;
                it->name_len = (uint16_t)u8_len;
                it->size = fsize;
                it->mtime = fmtime;
                it->flags = flags;
                it->enqueue_subdir = false;
                it->subdir_low_prio = task.low_prio;
                it->subdir_full_path = NULL;

                memcpy(name_buf + nb_used, u8, (size_t)u8_len + 1u);
                nb_used += (uint32_t)u8_len + 1u;

                if (is_dir && task.depth < MAX_CRAWL_DEPTH) {
                    bool is_junction_or_symlink = false;
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
                        if (fd.dwReserved0 == (DWORD)IO_REPARSE_TAG_MOUNT_POINT ||
                            fd.dwReserved0 == (DWORD)IO_REPARSE_TAG_SYMLINK) {
                            is_junction_or_symlink = true;
                        }
                    }

                    if (!is_junction_or_symlink) {
                        size_t fn_len = wcslen(fn);
                        if (parent_wlen + fn_len + 2 < 4000) {
                            wchar_t *sub = (wchar_t *)malloc((parent_wlen + fn_len + 3) * sizeof(wchar_t));
                            if (sub) {
                                memcpy(sub, task.dir_path, parent_wlen * sizeof(wchar_t));
                                memcpy(sub + parent_wlen, fn, fn_len * sizeof(wchar_t));
                                sub[parent_wlen + fn_len] = L'\\';
                                sub[parent_wlen + fn_len + 1] = L'\0';
                                it->enqueue_subdir = true;
                                it->subdir_low_prio = task.low_prio || (!task.is_virtual && is_deferred_heavy_dir_w(fn));
                                it->subdir_full_path = sub;
                            }
                        }
                    }
                }
            } while (FindNextFileW(hFind, &fd));

            FindClose(hFind);

            if (b_cnt > 0) {
                flush_drive_batch(pool, &task, batch, b_cnt, name_buf);
            }
        }

        free(task.dir_path);

        /* Gentle cooperative yield in background throttled mode so Windows UI never stutters */
        dirs_processed++;
        if (pool->throttled && (dirs_processed & 31u) == 0) {
            Sleep(1);
        }

        EnterCriticalSection(&pool->q_lock);
        pool->active_workers--;
        if (pool->shallow_q.count == 0 && pool->hi_q.count == 0 && pool->lo_q.count == 0 && pool->active_workers == 0) {
            WakeAllConditionVariable(&pool->q_cv);
        }
        LeaveCriticalSection(&pool->q_lock);
    }

    free(batch);
    free(name_buf);
    free(pattern);
    return 0;
}

typedef struct DriveCoordinatorJob {
    FileIndex          *idx;
    uint8_t             drive_id;
    bool                elevated;
    bool                throttled;
    uint32_t            workers_per_drive;
    const ExcludeList  *excludes;
    volatile LONG      *cancel_flag;
    IndexProgressFn     progress_cb;
    void               *userdata;
    volatile LONGLONG  *shared_last_prog_tick;
} DriveCoordinatorJob;

static DWORD WINAPI drive_coordinator_proc(LPVOID param) {
    DriveCoordinatorJob *job = (DriveCoordinatorJob *)param;
    if (job->throttled) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    }

    FileIndex *idx = job->idx;
    uint8_t did = job->drive_id;

    if (job->elevated && idx->drives[did].can_try_mft) {
        if (index_drive_ntfs_mft(idx, did, idx->drive_root_idx[did], job->excludes,
                                 job->cancel_flag, job->progress_cb, job->userdata)) {
            return 0;
        }
    }

    DriveCrawlPool pool;
    ZeroMemory(&pool, sizeof(pool));
    pool.idx = idx;
    pool.drive_id = did;
    pool.throttled = job->throttled;
    pool.excludes = job->excludes;
    pool.cancel_flag = job->cancel_flag;
    pool.progress_cb = job->progress_cb;
    pool.userdata = job->userdata;
    pool.shared_last_prog_tick = job->shared_last_prog_tick;
    InitializeCriticalSectionAndSpinCount(&pool.q_lock, 2000);
    InitializeConditionVariable(&pool.q_cv);

    deque_push(&pool.shallow_q, idx->drives[did].root_path, idx->drive_root_idx[did],
               did, 0, idx->drives[did].is_virtual, false);

    uint32_t nworkers = job->workers_per_drive;
    if (nworkers == 0) nworkers = job->throttled ? 3u : 6u;
    if (nworkers > 8u) nworkers = 8u;
    HANDLE workers[8] = {0};
    uint32_t started = 0;
    for (uint32_t w = 0; w < nworkers; w++) {
        workers[w] = CreateThread(NULL, 0, drive_crawl_worker_proc, &pool, 0, NULL);
        if (workers[w]) started++;
    }

    if (started == 0) {
        drive_crawl_worker_proc(&pool);
    } else {
        WaitForMultipleObjects(started, workers, TRUE, INFINITE);
        for (uint32_t w = 0; w < nworkers; w++) {
            if (workers[w]) CloseHandle(workers[w]);
        }
    }

    deque_free_all(&pool.shallow_q);
    deque_free_all(&pool.hi_q);
    deque_free_all(&pool.lo_q);
    DeleteCriticalSection(&pool.q_lock);
    return 0;
}

bool index_populate_all_ex(
    FileIndex          *idx,
    const DriveManager *dm,
    const IndexOptions *opts,
    volatile LONG      *cancel_flag,
    IndexProgressFn     progress_cb,
    void               *userdata
) {
    if (!idx || !dm) return false;
    double t0 = sw_time_ms();

    bool throttled       = opts ? opts->background_throttled : false;
    bool idx_virtual     = opts ? opts->index_virtual_drives : true;
    uint32_t wpd         = opts ? opts->workers_per_drive    : 0u;

    ExcludeList excludes;
    exclude_list_parse(&excludes, opts ? opts->exclude_dirs : NULL);

    index_prepare_roots(idx, dm);

    if (dm->count == 0) {
        idx->build_time_ms = sw_time_ms() - t0;
        return true;
    }

    bool elevated = sw_is_elevated();
    volatile LONGLONG shared_tick = (LONGLONG)GetTickCount64();

    DriveCoordinatorJob jobs[MAX_DRIVE_SOURCES];
    HANDLE wait_list[MAX_DRIVE_SOURCES];
    ZeroMemory(jobs, sizeof(jobs));
    uint32_t started = 0;

    for (uint32_t i = 0; i < dm->count; i++) {
        if (!idx_virtual && dm->sources[i].is_virtual && dm->sources[i].kind != DRIVE_KIND_CUSTOM) {
            continue;
        }
        jobs[i].idx = idx;
        jobs[i].drive_id = (uint8_t)i;
        jobs[i].elevated = elevated;
        jobs[i].throttled = throttled;
        jobs[i].workers_per_drive = wpd;
        jobs[i].excludes = &excludes;
        jobs[i].cancel_flag = cancel_flag;
        jobs[i].progress_cb = progress_cb;
        jobs[i].userdata = userdata;
        jobs[i].shared_last_prog_tick = &shared_tick;

        HANDLE h = CreateThread(NULL, 0, drive_coordinator_proc, &jobs[i], 0, NULL);
        if (h) wait_list[started++] = h;
        else drive_coordinator_proc(&jobs[i]);
    }

    if (started > 0) {
        wchar_t ckpt_path[MAX_PATH];
        index_get_default_db_path(ckpt_path, SW_ARRAY_LEN(ckpt_path));
        uint32_t last_saved_cnt = 0;

        bool first_ckpt_done = false;
        for (;;) {
            DWORD wait_ms = throttled ? (first_ckpt_done ? 12000u : 4000u) : INFINITE;
            DWORD wrc = WaitForMultipleObjects(started, wait_list, TRUE, wait_ms);
            if (wrc == WAIT_TIMEOUT) {
                if (cancel_flag && InterlockedCompareExchange((volatile LONG *)cancel_flag, 0, 0) != 0) {
                    continue;
                }
                uint32_t cur_cnt = index_published_count(idx);
                if (cur_cnt > last_saved_cnt + 25000u) {
                    index_save_db(idx, ckpt_path);
                    last_saved_cnt = cur_cnt;
                    first_ckpt_done = true;
                }
                continue;
            }
            break;
        }
        for (uint32_t i = 0; i < started; i++) CloseHandle(wait_list[i]);
    }

    if (cancel_flag && InterlockedCompareExchange((volatile LONG *)cancel_flag, 0, 0) != 0) {
        return false;
    }

    idx->build_time_ms = sw_time_ms() - t0;
    return true;
}

bool index_populate_all(
    FileIndex          *idx,
    const DriveManager *dm,
    bool                background_throttled,
    volatile LONG      *cancel_flag,
    IndexProgressFn     progress_cb,
    void               *userdata
) {
    IndexOptions opts;
    opts.background_throttled = background_throttled;
    opts.index_virtual_drives = true;
    opts.workers_per_drive    = background_throttled ? 3u : 6u;
    opts.exclude_dirs         = NULL;
    return index_populate_all_ex(idx, dm, &opts, cancel_flag, progress_cb, userdata);
}

FileIndex *index_build_all(
    const DriveManager *dm,
    volatile LONG      *cancel_flag,
    IndexProgressFn     progress_cb,
    void               *userdata
) {
    FileIndex *idx = index_create();
    if (!idx) return NULL;
    if (!index_populate_all(idx, dm, false, cancel_flag, progress_cb, userdata)) {
        index_release(idx);
        return NULL;
    }
    return idx;
}

/* =========================================================================
 * Lock-Free Path Reconstruction
 * ========================================================================= */

int index_get_parent_path_utf8(const FileIndex *idx, uint32_t entry_idx, char *out, int out_cap) {
    uint32_t pub = index_published_count(idx);
    if (!idx || entry_idx >= pub || out_cap <= 0) {
        if (out_cap > 0) out[0] = '\0';
        return 0;
    }

    uint32_t chain[128];
    int depth = 0;
    uint32_t cur = index_entry_at(idx, entry_idx)->parent_idx;
    while (cur != INDEX_NONE && cur < pub && depth < 128) {
        chain[depth++] = cur;
        cur = index_entry_at(idx, cur)->parent_idx;
    }

    if (depth == 0) {
        out[0] = '\0';
        return 0;
    }

    int pos = 0;
    for (int i = depth - 1; i >= 0; i--) {
        const FileEntry *fe = index_entry_at(idx, chain[i]);
        const char *seg = index_name_at(idx, fe->name_offset);
        int slen = (int)fe->name_len;
        if (pos + slen + 2 >= out_cap) break;
        if (pos > 0) out[pos++] = '\\';
        memcpy(out + pos, seg, (size_t)slen);
        pos += slen;
    }
    if (depth == 1 && pos == 2 && out[1] == ':') {
        out[pos++] = '\\';
    }
    out[pos] = '\0';
    return pos;
}

int index_get_full_path_utf8(const FileIndex *idx, uint32_t entry_idx, char *out, int out_cap) {
    uint32_t pub = index_published_count(idx);
    if (!idx || entry_idx >= pub || out_cap <= 0) {
        if (out_cap > 0) out[0] = '\0';
        return 0;
    }

    uint32_t chain[128];
    int depth = 0;
    uint32_t cur = entry_idx;
    while (cur != INDEX_NONE && cur < pub && depth < 128) {
        chain[depth++] = cur;
        cur = index_entry_at(idx, cur)->parent_idx;
    }

    int pos = 0;
    for (int i = depth - 1; i >= 0; i--) {
        const FileEntry *fe = index_entry_at(idx, chain[i]);
        const char *seg = index_name_at(idx, fe->name_offset);
        int slen = (int)fe->name_len;
        if (pos + slen + 2 >= out_cap) break;
        if (pos > 0) out[pos++] = '\\';
        memcpy(out + pos, seg, (size_t)slen);
        pos += slen;
    }
    if (depth == 1 && pos == 2 && out[1] == ':') {
        out[pos++] = '\\';
    }
    out[pos] = '\0';
    return pos;
}

int index_get_parent_path_w(const FileIndex *idx, uint32_t entry_idx, wchar_t *out, int out_cap) {
    char u8[4096];
    int n = index_get_parent_path_utf8(idx, entry_idx, u8, sizeof(u8));
    if (n <= 0) {
        if (out_cap > 0) out[0] = L'\0';
        return 0;
    }
    return sw_utf8_to_utf16(u8, n, out, out_cap);
}

int index_get_full_path_w(const FileIndex *idx, uint32_t entry_idx, wchar_t *out, int out_cap) {
    char u8[4096];
    int n = index_get_full_path_utf8(idx, entry_idx, u8, sizeof(u8));
    if (n <= 0) {
        if (out_cap > 0) out[0] = L'\0';
        return 0;
    }
    return sw_utf8_to_utf16(u8, n, out, out_cap);
}

/* =========================================================================
 * O(1) Real-Time Watcher Mutations (Microsecond Execution, ZERO UI Blocking)
 * ========================================================================= */

uint32_t index_upsert_live_path_meta(
    FileIndex *idx,
    uint8_t    drive_id,
    const wchar_t *rel_path,
    bool       is_dir,
    bool       is_hidden,
    uint64_t   file_size,
    uint64_t   mtime
) {
    if (!idx || drive_id >= idx->drive_count || !rel_path || !rel_path[0]) return INDEX_NONE;

    wchar_t copy[2048];
    wcsncpy(copy, rel_path, SW_ARRAY_LEN(copy) - 1);
    copy[SW_ARRAY_LEN(copy) - 1] = L'\0';

    wchar_t *segs[128];
    int nsegs = 0;
    wchar_t *ctx = NULL;
    for (wchar_t *tok = wcstok_s(copy, L"\\/", &ctx); tok && nsegs < 128; tok = wcstok_s(NULL, L"\\/", &ctx)) {
        if (is_excluded_dir_name_w(tok)) return INDEX_NONE;
        segs[nsegs++] = tok;
    }
    if (nsegs == 0) return INDEX_NONE;

    EnterCriticalSection(&idx->write_lock);
    uint32_t cur = idx->drive_root_idx[drive_id];
    if (cur == INDEX_NONE) {
        LeaveCriticalSection(&idx->write_lock);
        return INDEX_NONE;
    }

    bool is_virt = idx->drives[drive_id].is_virtual;

    for (int s = 0; s < nsegs; s++) {
        char seg_u8[512];
        int u8_len = sw_utf16_to_utf8(segs[s], -1, seg_u8, sizeof(seg_u8));
        if (u8_len <= 0) {
            cur = INDEX_NONE;
            break;
        }

        bool is_leaf = (s == nsegs - 1);
        uint32_t found = lookup_map_find_locked(idx, cur, seg_u8);

        if (found != INDEX_NONE) {
            if (is_leaf) {
                FileEntry *fe = index_entry_mut(idx, found);
                fe->size = is_dir ? 0ULL : file_size;
                fe->mtime = mtime;
                fe->flags |= ENTRY_FLAG_META_LOADED;
            }
            cur = found;
        } else {
            bool entry_dir = is_leaf ? is_dir : true;
            uint8_t flags = ENTRY_FLAG_META_LOADED | (entry_dir ? ENTRY_FLAG_DIR : 0) | (is_virt ? ENTRY_FLAG_VIRTUAL : 0);
            if (is_leaf && is_hidden) flags |= ENTRY_FLAG_HIDDEN;
            uint64_t sz = (is_leaf && !entry_dir) ? file_size : 0ULL;
            uint64_t mt = is_leaf ? mtime : 0ULL;

            cur = index_add_entry(idx, cur, seg_u8, (uint16_t)u8_len, sz, mt, drive_id, flags, false);
            if (cur == INDEX_NONE) break;
        }
    }

    LeaveCriticalSection(&idx->write_lock);
    return cur;
}

void index_remove_live_path(FileIndex *idx, uint8_t drive_id, const wchar_t *rel_path) {
    if (!idx || drive_id >= idx->drive_count || !rel_path || !rel_path[0]) return;

    wchar_t copy[2048];
    wcsncpy(copy, rel_path, SW_ARRAY_LEN(copy) - 1);
    copy[SW_ARRAY_LEN(copy) - 1] = L'\0';

    EnterCriticalSection(&idx->write_lock);
    uint32_t cur = idx->drive_root_idx[drive_id];
    if (cur != INDEX_NONE) {
        wchar_t *ctx = NULL;
        for (wchar_t *tok = wcstok_s(copy, L"\\/", &ctx); tok; tok = wcstok_s(NULL, L"\\/", &ctx)) {
            if (is_excluded_dir_name_w(tok)) { cur = INDEX_NONE; break; }
            char seg_u8[512];
            sw_utf16_to_utf8(tok, -1, seg_u8, sizeof(seg_u8));
            cur = lookup_map_find_locked(idx, cur, seg_u8);
            if (cur == INDEX_NONE) break;
        }
        if (cur != INDEX_NONE) {
            FileEntry *fe = index_entry_mut(idx, cur);
            if (!(fe->flags & (ENTRY_FLAG_ROOT | ENTRY_FLAG_DELETED))) {
                fe->flags |= ENTRY_FLAG_DELETED;
                if (fe->flags & ENTRY_FLAG_DIR) {
                    InterlockedDecrement(&idx->total_dirs);
                } else {
                    InterlockedDecrement(&idx->total_files);
                    if (fe->flags & ENTRY_FLAG_VIRTUAL) InterlockedDecrement(&idx->virtual_files);
                }
            }
        }
    }
    LeaveCriticalSection(&idx->write_lock);
}

/* =========================================================================
 * Persistent Binary Cache DB (SuperFind.db v3 - Paged Direct I/O)
 * ========================================================================= */

typedef struct SwDbHeaderV3 {
    uint64_t magic;
    uint32_t version;
    uint32_t entry_count;
    uint32_t str_page_count;
    uint32_t last_str_used;
    uint32_t drive_count;
    uint32_t total_files;
    uint32_t total_dirs;
    uint32_t virtual_files;
    uint32_t reserved;
    double   build_time_ms;
    uint32_t drive_root_idx[MAX_DRIVE_SOURCES];
} SwDbHeaderV3;

void index_get_default_db_path(wchar_t *out, size_t cap) {
    wchar_t dir[MAX_PATH];
    sw_get_appdata_dir(dir, SW_ARRAY_LEN(dir));
    _snwprintf(out, cap, L"%s\\SuperFind.db", dir);
}

static bool write_all_bytes(HANDLE h, const void *data, uint64_t total_bytes) {
    const BYTE *p = (const BYTE *)data;
    uint64_t rem = total_bytes;
    while (rem > 0) {
        DWORD chunk = (rem > 16 * 1024 * 1024) ? (16 * 1024 * 1024) : (DWORD)rem;
        DWORD written = 0;
        if (!WriteFile(h, p, chunk, &written, NULL) || written != chunk) return false;
        p += written;
        rem -= written;
    }
    return true;
}

static bool read_all_bytes(HANDLE h, void *data, uint64_t total_bytes) {
    BYTE *p = (BYTE *)data;
    uint64_t rem = total_bytes;
    while (rem > 0) {
        DWORD chunk = (rem > 16 * 1024 * 1024) ? (16 * 1024 * 1024) : (DWORD)rem;
        DWORD got = 0;
        if (!ReadFile(h, p, chunk, &got, NULL) || got != chunk) return false;
        p += got;
        rem -= got;
    }
    return true;
}

bool index_save_db(const FileIndex *idx, const wchar_t *db_path) {
    if (!idx || !db_path) return false;

    /* Snapshot consistent entry count & string page count */
    FileIndex *mut = (FileIndex *)idx;
    EnterCriticalSection(&mut->write_lock);
    uint32_t entry_count = mut->writer_count;
    uint32_t spg_count   = mut->str_page_count;
    uint32_t last_sused  = mut->cur_str_used;
    uint32_t dcount      = mut->drive_count;
    if (entry_count == 0 || spg_count == 0) {
        LeaveCriticalSection(&mut->write_lock);
        return false;
    }

    SwDbHeaderV3 hdr;
    ZeroMemory(&hdr, sizeof(hdr));
    hdr.magic          = SWDB_MAGIC;
    hdr.version        = SWDB_VERSION;
    hdr.entry_count    = entry_count;
    hdr.str_page_count = spg_count;
    hdr.last_str_used  = last_sused;
    hdr.drive_count    = dcount;
    hdr.total_files    = (uint32_t)InterlockedCompareExchange(&mut->total_files, 0, 0);
    hdr.total_dirs     = (uint32_t)InterlockedCompareExchange(&mut->total_dirs, 0, 0);
    hdr.virtual_files  = (uint32_t)InterlockedCompareExchange(&mut->virtual_files, 0, 0);
    hdr.build_time_ms  = mut->build_time_ms;
    memcpy(hdr.drive_root_idx, mut->drive_root_idx, sizeof(hdr.drive_root_idx));

    DriveSource drives_copy[MAX_DRIVE_SOURCES];
    memcpy(drives_copy, mut->drives, (size_t)dcount * sizeof(DriveSource));
    LeaveCriticalSection(&mut->write_lock);

    /* Write outside write_lock — pages [0 .. entry_count-1] and str_pages [0 .. spg_count-1] are NEVER moved! */
    wchar_t tmp_path[MAX_PATH];
    _snwprintf(tmp_path, SW_ARRAY_LEN(tmp_path), L"%s.tmp", db_path);

    HANDLE h = CreateFileW(tmp_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;

    bool ok = write_all_bytes(h, &hdr, sizeof(hdr)) &&
              write_all_bytes(h, drives_copy, (uint64_t)dcount * sizeof(DriveSource));

    uint32_t full_epgs = entry_count >> ENTRY_PAGE_SHIFT;
    uint32_t rem_ents  = entry_count & ENTRY_PAGE_MASK;
    for (uint32_t p = 0; ok && p < full_epgs; p++) {
        ok = write_all_bytes(h, idx->entry_pages[p], (uint64_t)ENTRY_PAGE_SIZE * sizeof(FileEntry));
    }
    if (ok && rem_ents > 0) {
        ok = write_all_bytes(h, idx->entry_pages[full_epgs], (uint64_t)rem_ents * sizeof(FileEntry));
    }

    for (uint32_t p = 0; ok && p < spg_count; p++) {
        uint64_t bytes = (p + 1u == spg_count) ? (uint64_t)last_sused : (uint64_t)STR_PAGE_SIZE;
        ok = write_all_bytes(h, idx->str_pages[p], bytes);
    }

    CloseHandle(h);
    if (!ok) {
        DeleteFileW(tmp_path);
        return false;
    }
    if (!MoveFileExW(tmp_path, db_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp_path);
        return false;
    }
    return true;
}

FileIndex *index_load_db(const wchar_t *db_path) {
    if (!db_path) return NULL;

    HANDLE h = CreateFileW(db_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;

    SwDbHeaderV3 hdr;
    if (!read_all_bytes(h, &hdr, sizeof(hdr)) ||
        hdr.magic != SWDB_MAGIC ||
        hdr.version != SWDB_VERSION ||
        hdr.drive_count > MAX_DRIVE_SOURCES ||
        hdr.entry_count == 0 ||
        hdr.entry_count > (MAX_ENTRY_PAGES * ENTRY_PAGE_SIZE) ||
        hdr.str_page_count == 0 ||
        hdr.str_page_count > MAX_STR_PAGES ||
        hdr.last_str_used > STR_PAGE_SIZE) {
        CloseHandle(h);
        return NULL;
    }

    FileIndex *idx = index_create();
    if (!idx) {
        CloseHandle(h);
        return NULL;
    }

    bool ok = read_all_bytes(h, idx->drives, (uint64_t)hdr.drive_count * sizeof(DriveSource));

    uint32_t need_epgs = (hdr.entry_count + ENTRY_PAGE_SIZE - 1u) >> ENTRY_PAGE_SHIFT;
    for (uint32_t p = 0; ok && p < need_epgs; p++) {
        if (!ensure_entry_page_locked(idx, p)) { ok = false; break; }
        uint32_t cnt = (p + 1u == need_epgs && (hdr.entry_count & ENTRY_PAGE_MASK) != 0)
                       ? (hdr.entry_count & ENTRY_PAGE_MASK)
                       : ENTRY_PAGE_SIZE;
        ok = read_all_bytes(h, idx->entry_pages[p], (uint64_t)cnt * sizeof(FileEntry));
    }

    for (uint32_t p = 0; ok && p < hdr.str_page_count; p++) {
        char *pg = (char *)malloc(STR_PAGE_SIZE);
        if (!pg) { ok = false; break; }
        idx->str_pages[p] = pg;
        idx->str_page_count = p + 1u;
        uint64_t bytes = (p + 1u == hdr.str_page_count) ? (uint64_t)hdr.last_str_used : (uint64_t)STR_PAGE_SIZE;
        ok = read_all_bytes(h, pg, bytes);
    }

    CloseHandle(h);

    if (!ok) {
        index_release(idx);
        return NULL;
    }

    idx->writer_count    = hdr.entry_count;
    idx->published_count = (LONG)hdr.entry_count;
    idx->cur_str_page    = hdr.str_page_count - 1u;
    idx->cur_str_used    = hdr.last_str_used;
    idx->total_str_bytes = (LONGLONG)(hdr.str_page_count - 1u) * STR_PAGE_SIZE + hdr.last_str_used;
    idx->drive_count     = hdr.drive_count;
    idx->total_files     = (LONG)hdr.total_files;
    idx->total_dirs      = (LONG)hdr.total_dirs;
    idx->virtual_files   = (LONG)hdr.virtual_files;
    idx->build_time_ms   = hdr.build_time_ms;
    memcpy(idx->drive_root_idx, hdr.drive_root_idx, sizeof(hdr.drive_root_idx));

    return idx;
}

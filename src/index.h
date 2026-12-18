#ifndef SEARCHWIN_INDEX_H
#define SEARCHWIN_INDEX_H

#include "common.h"
#include "drives.h"

/* File Entry Flags */
#define ENTRY_FLAG_DIR              0x01u
#define ENTRY_FLAG_VIRTUAL          0x02u
#define ENTRY_FLAG_CLOUD_OFFLINE    0x04u
#define ENTRY_FLAG_HIDDEN           0x08u
#define ENTRY_FLAG_META_LOADED      0x10u
#define ENTRY_FLAG_DELETED          0x20u
#define ENTRY_FLAG_ROOT             0x40u

/*
 * Lock-Free Paged Arena Geometry (ZERO realloc -> pointers NEVER move!)
 *  - Entry pages : 16,384 entries (512 KB) per page, up to 2,048 pages = 33.5M entries
 *  - String pages: 262,144 bytes  (256 KB) per page, up to 4,096 pages = 1 GB strings
 */
#define ENTRY_PAGE_SHIFT    14u
#define ENTRY_PAGE_SIZE     (1u << ENTRY_PAGE_SHIFT)
#define ENTRY_PAGE_MASK     (ENTRY_PAGE_SIZE - 1u)
#define MAX_ENTRY_PAGES     2048u

#define STR_PAGE_SHIFT      18u
#define STR_PAGE_SIZE       (1u << STR_PAGE_SHIFT)
#define STR_PAGE_MASK       (STR_PAGE_SIZE - 1u)
#define MAX_STR_PAGES       4096u

/* Pre-classified File Categories for O(1) category filtering */
typedef enum FileCategory {
    FILE_CAT_OTHER   = 0,
    FILE_CAT_FOLDER  = 1,
    FILE_CAT_DOC     = 2,
    FILE_CAT_IMAGE   = 3,
    FILE_CAT_VIDEO   = 4,
    FILE_CAT_AUDIO   = 5,
    FILE_CAT_ARCHIVE = 6,
    FILE_CAT_CODE    = 7
} FileCategory;

/* Compact 32-byte cache-aligned file record */
typedef struct FileEntry {
    uint32_t parent_idx;    /* Index of parent directory entry, or INDEX_NONE for root */
    uint32_t name_offset;   /* Packed: (str_page << STR_PAGE_SHIFT) | byte_offset_in_page */
    uint64_t size;          /* File size in bytes */
    uint64_t mtime;         /* Last write FILETIME (64-bit) */
    uint16_t name_len;      /* UTF-8 byte length of filename */
    uint16_t ext_offset;    /* Offset within name to extension (after '.'), or name_len if none */
    uint8_t  drive_id;      /* Index into FileIndex.drives[] */
    uint8_t  flags;         /* ENTRY_FLAG_* bitmask */
    uint8_t  category;      /* FileCategory enum */
    uint8_t  reserved;
} FileEntry;

typedef char sw_assert_file_entry_32bytes[(sizeof(FileEntry) == 32) ? 1 : -1];

/* O(1) Open-Addressing Hash Map for Watcher (owned exclusively under write_lock) */
typedef struct ChildHashTable {
    uint32_t *slots;        /* Stores (entry_idx + 1), 0 = empty */
    uint32_t  capacity;     /* Power of 2 */
    uint32_t  used;
} ChildHashTable;

typedef struct FileIndex {
    volatile LONG    ref_count;

    /* Lock-free readable paged entry storage */
    FileEntry       *entry_pages[MAX_ENTRY_PAGES];
    uint32_t         entry_page_count;
    volatile LONG    published_count;   /* Readers read strictly [0 .. published_count) with ZERO locks! */
    uint32_t         writer_count;      /* Owned by write_lock */

    /* Lock-free readable paged UTF-8 string pool */
    char            *str_pages[MAX_STR_PAGES];
    uint32_t         str_page_count;
    uint32_t         cur_str_page;
    uint32_t         cur_str_used;
    volatile LONGLONG total_str_bytes;

    DriveSource      drives[MAX_DRIVE_SOURCES];
    uint32_t         drive_count;
    uint32_t         drive_root_idx[MAX_DRIVE_SOURCES];

    volatile LONG    total_files;
    volatile LONG    total_dirs;
    volatile LONG    virtual_files;
    double           build_time_ms;
    bool             used_mft_any;

    /* Writer-only serialization (NEVER acquired by UI thread or search workers!) */
    CRITICAL_SECTION write_lock;
    ChildHashTable   lookup_map;
} FileIndex;

/* Lock-free inline accessors for readers (UI thread & parallel search workers) */
static inline uint32_t index_published_count(const FileIndex *idx) {
    if (!idx) return 0;
    return (uint32_t)InterlockedCompareExchange((volatile LONG *)&idx->published_count, 0, 0);
}

static inline const FileEntry *index_entry_at(const FileIndex *idx, uint32_t i) {
    return &idx->entry_pages[i >> ENTRY_PAGE_SHIFT][i & ENTRY_PAGE_MASK];
}

static inline FileEntry *index_entry_mut(FileIndex *idx, uint32_t i) {
    return &idx->entry_pages[i >> ENTRY_PAGE_SHIFT][i & ENTRY_PAGE_MASK];
}

static inline const char *index_name_at(const FileIndex *idx, uint32_t name_offset) {
    uint32_t pg = name_offset >> STR_PAGE_SHIFT;
    uint32_t off = name_offset & STR_PAGE_MASK;
    return idx->str_pages[pg] + off;
}

/* Progress callback invoked periodically during background indexing */
typedef void (*IndexProgressFn)(uint32_t files_found, uint32_t dirs_found, const wchar_t *current_drive, void *userdata);

/* Reference-counted lifecycle */
FileIndex *index_create(void);
FileIndex *index_retain(FileIndex *idx);
void       index_release(FileIndex *idx);
void       index_prepare_roots(FileIndex *idx, const DriveManager *dm);

/* Classify extension (UTF-8) into FileCategory */
uint8_t    index_classify_ext(const char *ext_utf8, uint16_t ext_len, bool is_dir);

/* Append an entry (thread-safe among writers via write_lock; lock-free visible to readers!) */
uint32_t   index_add_entry(
    FileIndex  *idx,
    uint32_t    parent_idx,
    const char *name_utf8,
    uint16_t    name_len,
    uint64_t    size,
    uint64_t    mtime,
    uint8_t     drive_id,
    uint8_t     flags,
    bool        acquire_write_lock
);

/* Tunable indexing options (populated from AppSettings) */
typedef struct IndexOptions {
    bool           background_throttled;
    bool           index_virtual_drives;
    uint32_t       workers_per_drive; /* 1..8 (0 = default) */
    const wchar_t *exclude_dirs;      /* Semicolon-separated folder names, or NULL for defaults */
} IndexOptions;

/* Distributed low-priority background indexing into an already-live FileIndex */
bool       index_populate_all_ex(
    FileIndex          *idx,
    const DriveManager *dm,
    const IndexOptions *opts,
    volatile LONG      *cancel_flag,
    IndexProgressFn     progress_cb,
    void               *userdata
);

bool       index_populate_all(
    FileIndex          *idx,
    const DriveManager *dm,
    bool                background_throttled,
    volatile LONG      *cancel_flag,
    IndexProgressFn     progress_cb,
    void               *userdata
);

/* Convenience standalone full build (used by CLI sw.exe) */
FileIndex *index_build_all(
    const DriveManager *dm,
    volatile LONG      *cancel_flag,
    IndexProgressFn     progress_cb,
    void               *userdata
);

/* Lock-free path reconstruction into UTF-8 or UTF-16 buffers */
int  index_get_parent_path_utf8(const FileIndex *idx, uint32_t entry_idx, char *out, int out_cap);
int  index_get_full_path_utf8(const FileIndex *idx, uint32_t entry_idx, char *out, int out_cap);
int  index_get_parent_path_w(const FileIndex *idx, uint32_t entry_idx, wchar_t *out, int out_cap);
int  index_get_full_path_w(const FileIndex *idx, uint32_t entry_idx, wchar_t *out, int out_cap);

/* Build O(1) watcher lookup map lazily in background thread */
void     index_ensure_lookup_map(FileIndex *idx);

/* O(1) Incremental live mutations used by Real-Time Watcher (metadata fetched BEFORE calling!) */
uint32_t index_upsert_live_path_meta(
    FileIndex *idx,
    uint8_t    drive_id,
    const wchar_t *rel_path,
    bool       is_dir,
    bool       is_hidden,
    uint64_t   file_size,
    uint64_t   mtime
);
void     index_remove_live_path(FileIndex *idx, uint8_t drive_id, const wchar_t *rel_path);

/* Binary persistent cache DB (SearchWin.db) */
void       index_get_default_db_path(wchar_t *out, size_t cap);
bool       index_save_db(const FileIndex *idx, const wchar_t *db_path);
FileIndex *index_load_db(const wchar_t *db_path);

#endif /* SEARCHWIN_INDEX_H */

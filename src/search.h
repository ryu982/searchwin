#ifndef SUPERFIND_SEARCH_H
#define SUPERFIND_SEARCH_H

#include "common.h"
#include "index.h"

typedef enum SortColumn {
    SORT_COL_DEFAULT = 0, /* Folders first, fast index order for huge sets or name order */
    SORT_COL_NAME    = 1,
    SORT_COL_PATH    = 2,
    SORT_COL_SIZE    = 3,
    SORT_COL_MTIME   = 4,
    SORT_COL_DRIVE   = 5
} SortColumn;

typedef struct SearchParams {
    wchar_t     query_text[512];
    uint64_t    drive_mask;         /* Bitmask of enabled drive_ids */
    bool        virtual_only;       /* Toolbar "가상드라이브만" toggle */
    bool        match_case;         /* Toolbar "Aa" toggle */
    bool        match_path;         /* Toolbar "전체 경로" toggle */
    bool        use_regex;          /* Toolbar "정규식" toggle */
    bool        hide_hidden;        /* Hide FILE_ATTRIBUTE_HIDDEN entries when true */
    uint8_t     category_filter;    /* 0 = All, or FileCategory (FILE_CAT_FOLDER..FILE_CAT_CODE) */
    SortColumn  sort_col;
    bool        sort_ascending;
} SearchParams;

typedef struct SearchResult {
    uint32_t   *indices;            /* Array of matching entry_idx values into FileIndex.entries */
    uint32_t    count;
    uint32_t    total_files_matched;
    uint32_t    total_dirs_matched;
    uint32_t    virtual_matched;
    double      elapsed_ms;
    wchar_t     highlight_term[128];/* Primary literal token for bold UI highlighting */
} SearchResult;

/* Execute parallel multi-core search + sort against FileIndex snapshot.
 * If cancel_token != NULL and *cancel_token != expected_token, aborts immediately and returns NULL. */
SearchResult *search_execute(
    FileIndex          *idx,
    const SearchParams *params,
    volatile LONG      *cancel_token,
    LONG                expected_token
);

/* Re-sort an existing SearchResult in place when user clicks a column header */
void search_sort_results(
    FileIndex    *idx,
    SearchResult *res,
    SortColumn    col,
    bool          ascending
);

void search_result_destroy(SearchResult *res);

#endif /* SUPERFIND_SEARCH_H */

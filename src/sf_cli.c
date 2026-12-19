/*
 * sf.exe — SuperFind CLI Companion Tool (like Everything's es.exe)
 * Supports instant command-line searching across local & virtual drives,
 * index building (--reindex), drive inspection (--drives), and benchmarks (--bench).
 */
#include "common.h"
#include "drives.h"
#include "index.h"
#include "search.h"

static void print_u8(const char *s) {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(hOut, &mode)) {
        wchar_t wbuf[4096];
        int wlen = sw_utf8_to_utf16(s, -1, wbuf, SW_ARRAY_LEN(wbuf));
        DWORD written = 0;
        WriteConsoleW(hOut, wbuf, (DWORD)wlen, &written, NULL);
    } else {
        fputs(s, stdout);
        fflush(stdout);
    }
}

static void cli_progress_cb(uint32_t files, uint32_t dirs, const wchar_t *drive_badge, void *userdata) {
    double *last_t = (double *)userdata;
    double now = sw_time_ms();
    if (now - *last_t >= 1000.0) {
        *last_t = now;
        wchar_t line[256];
        _snwprintf(line, SW_ARRAY_LEN(line), L"  [진행 중] 파일 %u개, 폴더 %u개 발견 (최근: %s)\n",
                   files, dirs, drive_badge ? drive_badge : L"");
        char u8[512];
        sw_utf16_to_utf8(line, -1, u8, sizeof(u8));
        print_u8(u8);
    }
}

static void print_w(const wchar_t *ws) {
    char u8[4096];
    sw_utf16_to_utf8(ws, -1, u8, sizeof(u8));
    print_u8(u8);
}

static void print_usage(void) {
    print_w(
        L"SuperFind CLI (sf.exe) — 초고속 로컬 & 가상드라이브 파일 검색 도구\n"
        L"사용법:\n"
        L"  sf <검색어>               즉시 파일/폴더 검색 (Everything 문법 호환)\n"
        L"  sf --virtual <검색어>     가상 드라이브(Google Drive, NAVER WORKS 등)에서만 검색\n"
        L"  sf --limit <N> <검색어>   최대 N개 결과 출력 (기본값: 50)\n"
        L"  sf --drives               감지된 로컬 및 가상 드라이브 목록 확인\n"
        L"  sf --reindex              전체 드라이브 색인 새로 생성 및 캐시 저장\n"
        L"  sf --bench                인덱싱/캐시 로드/검색 속도 벤치마크 실행\n"
    );
}

int wmain(int argc, wchar_t **argv) {
    SetConsoleOutputCP(CP_UTF8);
    sw_common_init();

    DriveManager dm;
    drives_init(&dm);

    if (argc < 2 || _wcsicmp(argv[1], L"--help") == 0 || _wcsicmp(argv[1], L"-h") == 0) {
        print_usage();
        return 0;
    }

    if (_wcsicmp(argv[1], L"--drives") == 0) {
        wchar_t line[512];
        _snwprintf(line, SW_ARRAY_LEN(line), L"감지된 드라이브/볼륨 총 %u개:\n", dm.count);
        print_w(line);
        for (uint32_t i = 0; i < dm.count; i++) {
            const DriveSource *ds = &dm.sources[i];
            _snwprintf(line, SW_ARRAY_LEN(line),
                       L"  [%u] %-4s | %-28s | 구분: %-12s | FS: %-6s | MFT가능: %s | 상세: %s\n",
                       i, ds->root_path, ds->badge_text, drives_kind_label(ds),
                       ds->fs_name, ds->can_try_mft ? L"Yes" : L"No", ds->detail_desc);
            print_w(line);
        }
        return 0;
    }

    wchar_t db_path[MAX_PATH];
    index_get_default_db_path(db_path, SW_ARRAY_LEN(db_path));

    if (_wcsicmp(argv[1], L"--reindex") == 0) {
        print_w(L"전체 드라이브(로컬 + 가상드라이브) 병렬 색인 생성 중...\n");
        double last_t = sw_time_ms();
        FileIndex *idx = index_build_all(&dm, NULL, cli_progress_cb, &last_t);
        if (!idx) {
            print_w(L"색인 생성 실패!\n");
            return 1;
        }
        index_save_db(idx, db_path);

        wchar_t msg[512];
        _snwprintf(msg, SW_ARRAY_LEN(msg),
                   L"색인 완료! (소요 시간: %.1f ms)\n"
                   L"  - 총 파일: %u개 (가상 드라이브 파일: %u개)\n"
                   L"  - 총 폴더: %u개\n",
                   idx->build_time_ms, idx->total_files, idx->virtual_files, idx->total_dirs);
        print_w(msg);
        for (uint32_t i = 0; i < idx->drive_count; i++) {
            _snwprintf(msg, SW_ARRAY_LEN(msg),
                       L"    * %-28s : 파일 %8u개, 폴더 %7u개\n",
                       idx->drives[i].badge_text, idx->drives[i].file_count, idx->drives[i].dir_count);
            print_w(msg);
        }
        index_release(idx);
        return 0;
    }

    if (_wcsicmp(argv[1], L"--bench") == 0) {
        double t_load0 = sw_time_ms();
        FileIndex *idx = index_load_db(db_path);
        double load_ms = sw_time_ms() - t_load0;
        if (!idx) {
            print_w(L"캐시 DB가 없어 최초 색인을 생성합니다...\n");
            idx = index_build_all(&dm, NULL, NULL, NULL);
            if (!idx) return 1;
            index_save_db(idx, db_path);
            t_load0 = sw_time_ms();
            FileIndex *reloaded = index_load_db(db_path);
            load_ms = sw_time_ms() - t_load0;
            if (reloaded) {
                index_release(idx);
                idx = reloaded;
            }
        }

        uint32_t cnt = index_published_count(idx);
        double ram_mb = ((double)cnt * sizeof(FileEntry) + (double)idx->total_str_bytes) / (1024.0 * 1024.0);
        wchar_t msg[512];
        _snwprintf(msg, SW_ARRAY_LEN(msg),
                   L"[SuperFind 벤치마크]\n"
                   L"  - DB 즉시 로드 시간 : %.2f ms\n"
                   L"  - 색인 엔트리 수    : %u개 (파일 %ld, 폴더 %ld, 가상드라이브 파일 %ld)\n"
                   L"  - 인메모리 사용량   : %.2f MB (락 프리 페이지 아레나)\n",
                   load_ms, cnt, idx->total_files, idx->total_dirs, idx->virtual_files, ram_mb);
        print_w(msg);

        const wchar_t *queries[] = { L"*.exe", L"virtual:", L"ext:pdf;docx;xlsx", L"superfind" };
        for (size_t q = 0; q < SW_ARRAY_LEN(queries); q++) {
            SearchParams sp;
            ZeroMemory(&sp, sizeof(sp));
            wcscpy(sp.query_text, queries[q]);
            sp.drive_mask = UINT64_MAX;
            sp.sort_col = SORT_COL_NAME;
            sp.sort_ascending = true;

            SearchResult *res = search_execute(idx, &sp, NULL, 0);
            if (res) {
                _snwprintf(msg, SW_ARRAY_LEN(msg),
                           L"  - 쿼리 '%-18s' -> %7u개 일치 (%.2f ms)\n",
                           queries[q], res->count, res->elapsed_ms);
                print_w(msg);
                search_result_destroy(res);
            }
        }

        index_release(idx);
        return 0;
    }

    /* Standard CLI Search */
    bool virt_only = false;
    uint32_t limit = 50;
    wchar_t query_buf[512] = {0};

    for (int i = 1; i < argc; i++) {
        if (_wcsicmp(argv[i], L"--virtual") == 0 || _wcsicmp(argv[i], L"-v") == 0) {
            virt_only = true;
        } else if ((_wcsicmp(argv[i], L"--limit") == 0 || _wcsicmp(argv[i], L"-n") == 0) && i + 1 < argc) {
            limit = (uint32_t)_wtoi(argv[++i]);
            if (limit == 0) limit = 50;
        } else {
            if (query_buf[0]) wcscat_s(query_buf, SW_ARRAY_LEN(query_buf), L" ");
            wcscat_s(query_buf, SW_ARRAY_LEN(query_buf), argv[i]);
        }
    }

    FileIndex *idx = index_load_db(db_path);
    if (!idx) {
        idx = index_build_all(&dm, NULL, NULL, NULL);
        if (!idx) return 1;
        index_save_db(idx, db_path);
    }

    SearchParams sp;
    ZeroMemory(&sp, sizeof(sp));
    wcsncpy(sp.query_text, query_buf, SW_ARRAY_LEN(sp.query_text) - 1);
    sp.drive_mask = drives_get_active_mask(&dm, virt_only);
    sp.virtual_only = virt_only;
    sp.sort_col = SORT_COL_NAME;
    sp.sort_ascending = true;

    SearchResult *res = search_execute(idx, &sp, NULL, 0);
    if (res) {
        uint32_t show_n = (res->count < limit) ? res->count : limit;
        for (uint32_t i = 0; i < show_n; i++) {
            char full_u8[2048];
            index_get_full_path_utf8(idx, res->indices[i], full_u8, sizeof(full_u8));
            print_u8(full_u8);
            print_u8("\n");
        }
        wchar_t summary[256];
        _snwprintf(summary, SW_ARRAY_LEN(summary),
                   L"\n[총 %u개 일치 (가상드라이브 %u개) — %.2f ms%s]\n",
                   res->count, res->virtual_matched, res->elapsed_ms,
                   (res->count > show_n) ? L", 상위 결과만 표시됨" : L"");
        print_w(summary);
        search_result_destroy(res);
    }

    index_release(idx);
    return 0;
}

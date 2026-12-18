#define _CRT_SECURE_NO_WARNINGS
#include "payload_fmt.h"
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static uint8_t *read_entire_file(const wchar_t *path, uint32_t *out_size) {
    *out_size = 0;
    FILE *fp = _wfopen(path, L"rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    long sz = ftell(fp);
    if (sz < 0 || sz > 256 * 1024 * 1024) { fclose(fp); return NULL; }
    rewind(fp);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1u);
    if (!buf) { fclose(fp); return NULL; }
    if (sz > 0 && fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *out_size = (uint32_t)sz;
    return buf;
}

int wmain(int argc, wchar_t **argv) {
    if (argc < 3) {
        fwprintf(stderr, L"Usage: pack_payload.exe <out.bin> <dest_name=src_path> [...]\n");
        return 1;
    }

    const wchar_t *out_path = argv[1];
    uint32_t nfiles = (uint32_t)(argc - 2);
    if (nfiles > SWPKG_MAX_FILES) {
        fwprintf(stderr, L"[ERROR] Too many files (max %u)\n", SWPKG_MAX_FILES);
        return 1;
    }

    SwPkgHeader hdr;
    ZeroMemory(&hdr, sizeof(hdr));
    hdr.magic     = SWPKG_MAGIC;
    hdr.version   = SWPKG_VERSION;
    hdr.algorithm = COMPRESS_ALGORITHM_LZMS;

    uint8_t *file_bufs[SWPKG_MAX_FILES] = {0};
    uint32_t total_raw = 0;

    for (uint32_t i = 0; i < nfiles; i++) {
        wchar_t *arg = argv[2 + i];
        wchar_t *eq = wcschr(arg, L'=');
        if (!eq || eq == arg || eq[1] == L'\0') {
            fwprintf(stderr, L"[ERROR] Invalid file spec: %s\n", arg);
            return 1;
        }
        size_t dest_len = (size_t)(eq - arg);
        if (dest_len >= 127) {
            fwprintf(stderr, L"[ERROR] Destination name too long: %s\n", arg);
            return 1;
        }
        const wchar_t *src_path = eq + 1;

        uint32_t fsz = 0;
        uint8_t *fbuf = read_entire_file(src_path, &fsz);
        if (!fbuf) {
            fwprintf(stderr, L"[ERROR] Failed to read: %s\n", src_path);
            return 1;
        }

        wcsncpy(hdr.files[i].rel_path, arg, dest_len);
        hdr.files[i].rel_path[dest_len] = L'\0';
        hdr.files[i].raw_size   = fsz;
        hdr.files[i].raw_offset = total_raw;
        hdr.files[i].crc32      = swpkg_crc32(fbuf, fsz);
        file_bufs[i] = fbuf;
        total_raw += fsz;
        hdr.file_count++;
    }

    hdr.total_raw_size = total_raw;
    uint8_t *raw_all = (uint8_t *)malloc((size_t)total_raw + 1u);
    if (!raw_all) {
        fwprintf(stderr, L"[ERROR] Out of memory\n");
        return 1;
    }
    for (uint32_t i = 0; i < hdr.file_count; i++) {
        if (hdr.files[i].raw_size > 0) {
            memcpy(raw_all + hdr.files[i].raw_offset, file_bufs[i], hdr.files[i].raw_size);
        }
        free(file_bufs[i]);
    }

    COMPRESSOR_HANDLE hComp = NULL;
    if (!CreateCompressor(hdr.algorithm, NULL, &hComp)) {
        fwprintf(stderr, L"[ERROR] CreateCompressor failed (err=%lu)\n", GetLastError());
        free(raw_all);
        return 1;
    }

    SIZE_T comp_cap = 0;
    Compress(hComp, raw_all, total_raw, NULL, 0, &comp_cap);
    if (comp_cap == 0) comp_cap = (SIZE_T)total_raw + 65536u;

    uint8_t *comp_buf = (uint8_t *)malloc(comp_cap);
    if (!comp_buf) {
        CloseCompressor(hComp);
        free(raw_all);
        return 1;
    }

    SIZE_T comp_actual = 0;
    if (!Compress(hComp, raw_all, total_raw, comp_buf, comp_cap, &comp_actual)) {
        fwprintf(stderr, L"[ERROR] Compress failed (err=%lu)\n", GetLastError());
        free(comp_buf);
        CloseCompressor(hComp);
        free(raw_all);
        return 1;
    }
    CloseCompressor(hComp);
    free(raw_all);

    hdr.compressed_size  = (uint32_t)comp_actual;
    hdr.compressed_crc32 = swpkg_crc32(comp_buf, comp_actual);

    FILE *out = _wfopen(out_path, L"wb");
    if (!out) {
        fwprintf(stderr, L"[ERROR] Cannot write output: %s\n", out_path);
        free(comp_buf);
        return 1;
    }

    bool write_ok = (fwrite(&hdr, sizeof(hdr), 1, out) == 1) &&
                    (fwrite(comp_buf, 1, comp_actual, out) == comp_actual);
    fclose(out);
    free(comp_buf);

    if (!write_ok) {
        fwprintf(stderr, L"[ERROR] Write failed for %s\n", out_path);
        return 1;
    }

    double ratio = (total_raw > 0) ? (100.0 * (double)comp_actual / (double)total_raw) : 100.0;
    wprintf(L"  Packed %u files: %u bytes -> %u bytes LZMS (%.1f%%)\n",
            hdr.file_count, total_raw, (uint32_t)comp_actual, ratio);
    return 0;
}

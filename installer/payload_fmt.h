#ifndef SEARCHWIN_PAYLOAD_FMT_H
#define SEARCHWIN_PAYLOAD_FMT_H

#define SWPKG_MAGIC         0x504B5753u /* 'SWKP' */
#define SWPKG_VERSION       1u
#define SWPKG_MAX_FILES     16u
#define IDR_SETUP_PAYLOAD   501
#define IDI_SETUP_ICON      101

#define SW_APP_VERSION_W    L"1.0.0"
#define SW_APP_NAME_W       L"SearchWin"
#define SW_APP_DISPLAY_W    L"SearchWin (파일 & 가상드라이브 초고속 검색)"
#define SW_APP_PUBLISHER_W  L"SearchWin Project"

#ifndef RC_INVOKED
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <compressapi.h>
#include <stdint.h>
#include <stdbool.h>

#pragma pack(push, 1)
typedef struct SwPkgFileEntry {
    wchar_t  rel_path[128];
    uint32_t raw_size;
    uint32_t raw_offset;
    uint32_t crc32;
} SwPkgFileEntry;

typedef struct SwPkgHeader {
    uint32_t       magic;
    uint32_t       version;
    uint32_t       file_count;
    uint32_t       total_raw_size;
    uint32_t       compressed_size;
    uint32_t       compressed_crc32;
    uint32_t       algorithm;
    SwPkgFileEntry files[SWPKG_MAX_FILES];
} SwPkgHeader;
#pragma pack(pop)

static inline uint32_t swpkg_crc32(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)p[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1u));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}
#endif /* RC_INVOKED */

#endif /* SEARCHWIN_PAYLOAD_FMT_H */

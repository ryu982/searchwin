#ifndef SUPERFIND_DRIVES_H
#define SUPERFIND_DRIVES_H

#include "common.h"

#define MAX_DRIVE_SOURCES   64

typedef enum DriveKind {
    DRIVE_KIND_LOCAL   = 0,  /* Physical HDD / SSD / NVMe / USB */
    DRIVE_KIND_VIRTUAL = 1,  /* Cloud Virtual Drive (Google Drive, NAVER WORKS, OneDrive), subst, Dokan, WinFsp, CBFS, RAMDisk, VHD */
    DRIVE_KIND_NETWORK = 2,  /* SMB / WebDAV / Mapped Network Drive */
    DRIVE_KIND_CUSTOM  = 3   /* User-added folder or UNC share */
} DriveKind;

typedef struct DriveSource {
    uint8_t     id;                     /* 0 .. MAX_DRIVE_SOURCES-1 */
    wchar_t     letter;                 /* 'C', 'G', 'W', or 0 for custom path */
    wchar_t     root_path[MAX_PATH];    /* Normalized trailing backslash e.g. "G:\\" or "C:\\Custom\\" */
    wchar_t     root_no_slash[MAX_PATH];/* Without trailing backslash e.g. "G:" or "C:\\Custom" */
    wchar_t     label[96];              /* Volume label or folder basename */
    wchar_t     fs_name[32];            /* "NTFS", "FAT32", "exFAT", "SMB", etc. */
    wchar_t     badge_text[64];         /* Short UI label e.g. "G: Google Drive [가상]" */
    wchar_t     detail_desc[128];       /* Detailed type description */
    DriveKind   kind;
    bool        is_virtual;             /* True for virtual, cloud, subst, Dokan/WinFsp/CBFS, network, RAMDisk */
    bool        can_try_mft;            /* True ONLY for real local NTFS volumes (not virtual CBFS/Dokan) */
    bool        enabled;                /* Active in search filter */
    uint32_t    volume_serial;
    uint32_t    file_count;
    uint32_t    dir_count;
} DriveSource;

typedef struct DriveManager {
    DriveSource sources[MAX_DRIVE_SOURCES];
    uint32_t    count;
    wchar_t     custom_paths[32][MAX_PATH];
    uint32_t    custom_count;
} DriveManager;

/* Initialize and probe all mounted logical drives + saved custom paths */
void drives_init(DriveManager *dm);

/* Refresh logical drives (preserves enabled flags & custom folders; detects newly mounted virtual drives) */
bool drives_refresh(DriveManager *dm);

/* Add or remove a custom directory / UNC network path (persisted to custom_paths.txt) */
bool drives_add_custom_path(DriveManager *dm, const wchar_t *path);
bool drives_remove_custom_path(DriveManager *dm, const wchar_t *path);

/* Compute 64-bit bitmask of currently enabled drives (optionally filtered to virtual drives only) */
uint64_t drives_get_active_mask(const DriveManager *dm, bool virtual_only);

/* Human-readable Korean drive type string */
const wchar_t *drives_kind_label(const DriveSource *ds);

#endif /* SUPERFIND_DRIVES_H */

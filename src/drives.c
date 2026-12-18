#include "drives.h"

static void get_custom_config_path(wchar_t *out, size_t cap) {
    wchar_t dir[MAX_PATH];
    sw_get_appdata_dir(dir, SW_ARRAY_LEN(dir));
    _snwprintf(out, cap, L"%s\\custom_paths.txt", dir);
}

static void normalize_dir_path(const wchar_t *in, wchar_t *with_slash, wchar_t *no_slash) {
    wchar_t tmp[MAX_PATH] = {0};
    wcsncpy(tmp, in, MAX_PATH - 2);
    /* Convert forward slashes to backslashes */
    for (wchar_t *p = tmp; *p; p++) {
        if (*p == L'/') *p = L'\\';
    }
    size_t len = wcslen(tmp);
    while (len > 0 && tmp[len - 1] == L'\\') {
        tmp[--len] = L'\0';
    }
    wcsncpy(no_slash, tmp, MAX_PATH - 1);
    _snwprintf(with_slash, MAX_PATH, L"%s\\", tmp);
}

static void load_custom_paths(DriveManager *dm) {
    dm->custom_count = 0;
    wchar_t cfg[MAX_PATH];
    get_custom_config_path(cfg, SW_ARRAY_LEN(cfg));

    FILE *fp = _wfopen(cfg, L"rb");
    if (!fp) return;

    char line[1024];
    while (fgets(line, sizeof(line), fp) && dm->custom_count < 32) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\r' || line[l - 1] == '\n' || line[l - 1] == ' ')) {
            line[--l] = '\0';
        }
        if (l == 0 || line[0] == '#') continue;

        wchar_t wpath[MAX_PATH] = {0};
        sw_utf8_to_utf16(line, -1, wpath, MAX_PATH);
        if (wpath[0]) {
            wchar_t ws[MAX_PATH], ns[MAX_PATH];
            normalize_dir_path(wpath, ws, ns);
            wcsncpy(dm->custom_paths[dm->custom_count++], ws, MAX_PATH - 1);
        }
    }
    fclose(fp);
}

static void save_custom_paths(const DriveManager *dm) {
    wchar_t cfg[MAX_PATH];
    get_custom_config_path(cfg, SW_ARRAY_LEN(cfg));

    FILE *fp = _wfopen(cfg, L"wb");
    if (!fp) return;

    for (uint32_t i = 0; i < dm->custom_count; i++) {
        char u8[1024];
        sw_utf16_to_utf8(dm->custom_paths[i], -1, u8, sizeof(u8));
        if (u8[0]) {
            fprintf(fp, "%s\r\n", u8);
        }
    }
    fclose(fp);
}

/*
 * Probe storage device descriptor via IOCTL_STORAGE_QUERY_PROPERTY (requires 0 access rights,
 * so it succeeds without Admin rights!). Detects virtual storage drivers like EldoS CallbackFS
 * (NAVER WORKS Drive), virtual Volume GUIDs (Google Drive), Microsoft VHD, Dokan, WinFsp, etc.
 */
static bool probe_virtual_storage_device(wchar_t letter, wchar_t *out_vendor_info, size_t info_cap, bool *out_storage_prop_ok) {
    out_vendor_info[0] = L'\0';
    *out_storage_prop_ok = false;

    wchar_t dev_path[16];
    _snwprintf(dev_path, SW_ARRAY_LEN(dev_path), L"\\\\.\\%c:", letter);

    HANDLE h = CreateFileW(dev_path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }

    STORAGE_PROPERTY_QUERY query;
    ZeroMemory(&query, sizeof(query));
    query.PropertyId = StorageDeviceProperty;
    query.QueryType = PropertyStandardQuery;

    BYTE buf[512];
    ZeroMemory(buf, sizeof(buf));
    DWORD bytes_ret = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY,
                              &query, sizeof(query),
                              buf, sizeof(buf),
                              &bytes_ret, NULL);
    CloseHandle(h);

    if (!ok || bytes_ret < sizeof(STORAGE_DEVICE_DESCRIPTOR)) {
        /* Virtual filesystem volume without physical storage adapter (e.g. Google Drive FS, Dokan, WinFsp) */
        *out_storage_prop_ok = false;
        return true;
    }

    *out_storage_prop_ok = true;
    const STORAGE_DEVICE_DESCRIPTOR *desc = (const STORAGE_DEVICE_DESCRIPTOR *)buf;

    /* Virtual or file-backed virtual bus types (VHD / VHDX / Virtual Disk) */
    bool is_virt = (desc->BusType == BusTypeVirtual || desc->BusType == BusTypeFileBackedVirtual);

    char combined[256] = {0};
    if (desc->VendorIdOffset > 0 && desc->VendorIdOffset < bytes_ret) {
        strncat(combined, (const char *)(buf + desc->VendorIdOffset), sizeof(combined) - strlen(combined) - 1);
        strncat(combined, " ", sizeof(combined) - strlen(combined) - 1);
    }
    if (desc->ProductIdOffset > 0 && desc->ProductIdOffset < bytes_ret) {
        strncat(combined, (const char *)(buf + desc->ProductIdOffset), sizeof(combined) - strlen(combined) - 1);
    }

    /* Trim leading/trailing spaces */
    char *start = combined;
    while (*start == ' ') start++;
    size_t clen = strlen(start);
    while (clen > 0 && start[clen - 1] == ' ') start[--clen] = '\0';

    if (start[0]) {
        sw_utf8_to_utf16(start, -1, out_vendor_info, (int)info_cap);
    }

    static const char *virt_keywords[] = {
        "virtual", "callback", "cbfs", "eldos", "dokan", "winfsp",
        "rclone", "veracrypt", "imdisk", "ramdisk", "google", "cloud",
        "msft virtual", "vbox", "vmware", "qemu"
    };
    for (size_t i = 0; i < SW_ARRAY_LEN(virt_keywords); i++) {
        if (sw_ascii_icontains(start, virt_keywords[i])) {
            is_virt = true;
            break;
        }
    }

    return is_virt;
}

static bool detect_virtual_by_label_or_dosdev(
    UINT drive_type,
    const wchar_t *label,
    const wchar_t *fs_name,
    const wchar_t *dos_dev,
    wchar_t *out_reason,
    size_t reason_cap
) {
    out_reason[0] = L'\0';

    if (drive_type == DRIVE_REMOTE) {
        _snwprintf(out_reason, reason_cap, L"네트워크/클라우드 드라이브");
        return true;
    }
    if (drive_type == DRIVE_RAMDISK) {
        _snwprintf(out_reason, reason_cap, L"RAM 디스크");
        return true;
    }

    /* subst drive maps to \??\C:\path */
    if (wcsncmp(dos_dev, L"\\??\\", 4) == 0) {
        _snwprintf(out_reason, reason_cap, L"SUBST 가상 드라이브 (%s)", dos_dev + 4);
        return true;
    }

    /* Volume GUID device path instead of HarddiskVolumeN (e.g. Google Drive virtual mount) */
    if (sw_wcs_icontains(dos_dev, L"\\Device\\Volume{") ||
        sw_wcs_icontains(dos_dev, L"WinFsp") ||
        sw_wcs_icontains(dos_dev, L"Dokan") ||
        sw_wcs_icontains(dos_dev, L"CBFS") ||
        sw_wcs_icontains(dos_dev, L"VeraCrypt") ||
        sw_wcs_icontains(dos_dev, L"ImDisk") ||
        sw_wcs_icontains(dos_dev, L"Redirector") ||
        sw_wcs_icontains(dos_dev, L"WebDav")) {
        _snwprintf(out_reason, reason_cap, L"가상 볼륨 드라이버");
        return true;
    }

    static const wchar_t *cloud_names[] = {
        L"Google Drive", L"NAVER WORKS", L"OneDrive", L"Dropbox",
        L"iCloud", L"Box", L"Nextcloud", L"OwnCloud", L"pCloud",
        L"MEGA", L"rclone", L"Raidrive", L"Mountain Duck", L"NetDrive",
        L"WinFsp", L"Dokan", L"FUSE", L"CBFS", L"WebDAV"
    };
    for (size_t i = 0; i < SW_ARRAY_LEN(cloud_names); i++) {
        if (sw_wcs_icontains(label, cloud_names[i]) || sw_wcs_icontains(fs_name, cloud_names[i])) {
            _snwprintf(out_reason, reason_cap, L"가상/클라우드 드라이브 (%s)", cloud_names[i]);
            return true;
        }
    }

    return false;
}

bool drives_refresh(DriveManager *dm) {
    /* Snapshot previous enabled states so user toggles are preserved */
    bool prev_letter_enabled[26];
    bool prev_letter_seen[26] = {0};
    for (int i = 0; i < 26; i++) prev_letter_enabled[i] = true;

    wchar_t prev_custom_paths[MAX_DRIVE_SOURCES][MAX_PATH];
    bool prev_custom_enabled[MAX_DRIVE_SOURCES];
    uint32_t prev_custom_n = 0;
    uint32_t old_count = dm->count;
    wchar_t old_roots[MAX_DRIVE_SOURCES][MAX_PATH];
    for (uint32_t i = 0; i < dm->count; i++) {
        wcsncpy(old_roots[i], dm->sources[i].root_path, MAX_PATH);
        if (dm->sources[i].letter >= L'A' && dm->sources[i].letter <= L'Z') {
            int idx = dm->sources[i].letter - L'A';
            prev_letter_seen[idx] = true;
            prev_letter_enabled[idx] = dm->sources[i].enabled;
        } else if (prev_custom_n < MAX_DRIVE_SOURCES) {
            wcsncpy(prev_custom_paths[prev_custom_n], dm->sources[i].root_path, MAX_PATH);
            prev_custom_enabled[prev_custom_n] = dm->sources[i].enabled;
            prev_custom_n++;
        }
    }

    /* Prevent "Insert disk into drive D:" system dialog on empty card readers */
    UINT old_err_mode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);

    uint32_t new_count = 0;
    DWORD mask = GetLogicalDrives();

    for (int i = 0; i < 26 && new_count < MAX_DRIVE_SOURCES; i++) {
        if (!(mask & (1u << i))) continue;

        wchar_t letter = (wchar_t)(L'A' + i);
        wchar_t root[8] = { letter, L':', L'\\', L'\0' };
        wchar_t dev_name[4] = { letter, L':', L'\0' };

        UINT dtype = GetDriveTypeW(root);
        if (dtype == DRIVE_UNKNOWN || dtype == DRIVE_NO_ROOT_DIR) continue;

        wchar_t vol_label[MAX_PATH] = {0};
        wchar_t fs_name[64] = {0};
        DWORD serial = 0, max_comp = 0, fs_flags = 0;

        BOOL vol_ok = GetVolumeInformationW(
            root, vol_label, MAX_PATH, &serial, &max_comp, &fs_flags, fs_name, 64
        );

        if (!vol_ok) {
            /* For DRIVE_REMOTE (mapped network/WebDAV drives), check root attributes as fallback */
            if (dtype == DRIVE_REMOTE) {
                DWORD attr = GetFileAttributesW(root);
                if (attr == INVALID_FILE_ATTRIBUTES) continue;
                wcscpy(fs_name, L"REMOTE");
            } else {
                /* Empty removable card slot or offline unmounted drive -> skip cleanly */
                continue;
            }
        }

        wchar_t dos_dev[512] = {0};
        QueryDosDeviceW(dev_name, dos_dev, SW_ARRAY_LEN(dos_dev));

        wchar_t vendor_info[96] = {0};
        bool storage_prop_ok = false;
        bool storage_is_virt = false;
        if (dtype != DRIVE_REMOTE && wcsncmp(dos_dev, L"\\??\\", 4) != 0) {
            storage_is_virt = probe_virtual_storage_device(letter, vendor_info, SW_ARRAY_LEN(vendor_info), &storage_prop_ok);
        }

        wchar_t virt_reason[128] = {0};
        bool label_is_virt = detect_virtual_by_label_or_dosdev(dtype, vol_label, fs_name, dos_dev, virt_reason, SW_ARRAY_LEN(virt_reason));
        bool is_virtual = (dtype == DRIVE_REMOTE) || (dtype == DRIVE_RAMDISK) || storage_is_virt || label_is_virt;

        DriveSource *ds = &dm->sources[new_count];
        ZeroMemory(ds, sizeof(*ds));
        ds->id = (uint8_t)new_count;
        ds->letter = letter;
        wcscpy(ds->root_path, root);
        wcscpy(ds->root_no_slash, dev_name);
        wcsncpy(ds->label, vol_label, SW_ARRAY_LEN(ds->label) - 1);
        wcsncpy(ds->fs_name, fs_name[0] ? fs_name : L"FS", SW_ARRAY_LEN(ds->fs_name) - 1);
        ds->volume_serial = serial;
        ds->is_virtual = is_virtual;

        if (dtype == DRIVE_REMOTE) {
            ds->kind = DRIVE_KIND_NETWORK;
        } else if (is_virtual) {
            ds->kind = DRIVE_KIND_VIRTUAL;
        } else {
            ds->kind = DRIVE_KIND_LOCAL;
        }

        /*
         * Only attempt raw NTFS MFT/USN IOCTL on genuine physical NTFS drives.
         * Virtual NTFS drives (like NAVER WORKS Drive / CallbackFS / Dokan / WinFsp)
         * go straight to the multi-threaded FindFirstFileExW engine without wasted IOCTLs!
         */
        ds->can_try_mft = (!is_virtual &&
                           ds->kind == DRIVE_KIND_LOCAL &&
                           _wcsicmp(ds->fs_name, L"NTFS") == 0 &&
                           storage_prop_ok);

        ds->enabled = prev_letter_seen[i] ? prev_letter_enabled[i] : true;

        /* Build concise UI pill text and detailed description */
        if (ds->label[0]) {
            if (ds->is_virtual) {
                _snwprintf(ds->badge_text, SW_ARRAY_LEN(ds->badge_text), L"%c: %.22s [가상]", letter, ds->label);
            } else {
                _snwprintf(ds->badge_text, SW_ARRAY_LEN(ds->badge_text), L"%c: %.22s", letter, ds->label);
            }
        } else {
            if (ds->is_virtual) {
                _snwprintf(ds->badge_text, SW_ARRAY_LEN(ds->badge_text), L"%c: 가상드라이브 [가상]", letter);
            } else {
                _snwprintf(ds->badge_text, SW_ARRAY_LEN(ds->badge_text), L"%c: 로컬디스크", letter);
            }
        }

        if (virt_reason[0]) {
            _snwprintf(ds->detail_desc, SW_ARRAY_LEN(ds->detail_desc), L"%s (%s)", virt_reason, ds->fs_name);
        } else if (ds->is_virtual) {
            _snwprintf(ds->detail_desc, SW_ARRAY_LEN(ds->detail_desc), L"가상 드라이브 (%s%s%s)",
                       ds->fs_name, vendor_info[0] ? L", " : L"", vendor_info);
        } else {
            _snwprintf(ds->detail_desc, SW_ARRAY_LEN(ds->detail_desc), L"로컬 디스크 (%s%s%s)",
                       ds->fs_name, vendor_info[0] ? L", " : L"", vendor_info);
        }

        new_count++;
    }

    /* Append user-configured custom folders / UNC network paths */
    for (uint32_t c = 0; c < dm->custom_count && new_count < MAX_DRIVE_SOURCES; c++) {
        wchar_t ws[MAX_PATH], ns[MAX_PATH];
        normalize_dir_path(dm->custom_paths[c], ws, ns);

        DWORD attr = GetFileAttributesW(ws);
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            continue;
        }

        DriveSource *ds = &dm->sources[new_count];
        ZeroMemory(ds, sizeof(*ds));
        ds->id = (uint8_t)new_count;
        ds->letter = 0;
        wcsncpy(ds->root_path, ws, MAX_PATH - 1);
        wcsncpy(ds->root_no_slash, ns, MAX_PATH - 1);
        ds->kind = DRIVE_KIND_CUSTOM;
        ds->is_virtual = true; /* Treat custom/UNC mounts as virtual-capable targets */
        ds->can_try_mft = false;
        wcscpy(ds->fs_name, (ns[0] == L'\\' && ns[1] == L'\\') ? L"UNC" : L"FOLDER");

        const wchar_t *leaf = wcsrchr(ns, L'\\');
        leaf = (leaf && leaf[1]) ? (leaf + 1) : ns;
        wcsncpy(ds->label, leaf, SW_ARRAY_LEN(ds->label) - 1);
        _snwprintf(ds->badge_text, SW_ARRAY_LEN(ds->badge_text), L"[폴더] %.20s", ds->label);
        _snwprintf(ds->detail_desc, SW_ARRAY_LEN(ds->detail_desc), L"사용자 지정 경로 (%s)", ns);

        ds->enabled = true;
        for (uint32_t p = 0; p < prev_custom_n; p++) {
            if (_wcsicmp(prev_custom_paths[p], ws) == 0) {
                ds->enabled = prev_custom_enabled[p];
                break;
            }
        }
        new_count++;
    }

    SetErrorMode(old_err_mode);

    bool changed = (new_count != old_count);
    if (!changed) {
        for (uint32_t i = 0; i < new_count; i++) {
            if (_wcsicmp(dm->sources[i].root_path, old_roots[i]) != 0) {
                changed = true;
                break;
            }
        }
    }
    dm->count = new_count;
    return changed;
}

void drives_init(DriveManager *dm) {
    ZeroMemory(dm, sizeof(*dm));
    load_custom_paths(dm);
    drives_refresh(dm);
}

bool drives_add_custom_path(DriveManager *dm, const wchar_t *path) {
    if (!path || !path[0] || dm->custom_count >= 32) return false;
    wchar_t ws[MAX_PATH], ns[MAX_PATH];
    normalize_dir_path(path, ws, ns);

    DWORD attr = GetFileAttributesW(ws);
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        return false;
    }

    /* Avoid duplicates against existing drives or custom paths */
    for (uint32_t i = 0; i < dm->count; i++) {
        if (_wcsicmp(dm->sources[i].root_path, ws) == 0) return false;
    }
    for (uint32_t i = 0; i < dm->custom_count; i++) {
        if (_wcsicmp(dm->custom_paths[i], ws) == 0) return false;
    }

    wcsncpy(dm->custom_paths[dm->custom_count++], ws, MAX_PATH - 1);
    save_custom_paths(dm);
    drives_refresh(dm);
    return true;
}

bool drives_remove_custom_path(DriveManager *dm, const wchar_t *path) {
    wchar_t ws[MAX_PATH], ns[MAX_PATH];
    normalize_dir_path(path, ws, ns);
    for (uint32_t i = 0; i < dm->custom_count; i++) {
        if (_wcsicmp(dm->custom_paths[i], ws) == 0) {
            for (uint32_t j = i + 1; j < dm->custom_count; j++) {
                wcscpy(dm->custom_paths[j - 1], dm->custom_paths[j]);
            }
            dm->custom_count--;
            save_custom_paths(dm);
            drives_refresh(dm);
            return true;
        }
    }
    return false;
}

uint64_t drives_get_active_mask(const DriveManager *dm, bool virtual_only) {
    uint64_t mask = 0;
    for (uint32_t i = 0; i < dm->count && i < 64; i++) {
        if (!dm->sources[i].enabled) continue;
        if (virtual_only && !dm->sources[i].is_virtual) continue;
        mask |= (1ULL << i);
    }
    return mask;
}

const wchar_t *drives_kind_label(const DriveSource *ds) {
    if (!ds) return L"";
    switch (ds->kind) {
        case DRIVE_KIND_VIRTUAL: return L"가상 드라이브";
        case DRIVE_KIND_NETWORK: return L"네트워크 드라이브";
        case DRIVE_KIND_CUSTOM:  return L"지정 폴더";
        default:                 return L"로컬 디스크";
    }
}

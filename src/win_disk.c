#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <winioctl.h>
#include <stdlib.h>
#include <wchar.h>
#include <caml/memory.h>
#include <caml/alloc.h>
#include <caml/fail.h>
#include <caml/osdeps.h>
#include <caml/unixsupport.h>
#include "win_read_job.h"
#include "win_io_watchdog.h"
#include "win_storage.h"

/* Enumerate only mounted local volumes. A SUBST directory can report its
   backing drive's label but isn't itself a volume mount point. */
typedef struct {
    win_read_job read;
    DWORD err;
    WCHAR labels[26][MAX_PATH + 1];
    DWORD serials[26];
} drive_query;

static void read_drives(win_read_job *job) {
    drive_query *q = (drive_query *)job;
    DWORD mode;
    BOOL restore = SetThreadErrorMode(SEM_FAILCRITICALERRORS, &mode);
    DWORD drives = GetLogicalDrives();
    if (!drives) q->err = GetLastError();
    for (int i = 0; i < 26 && drives; ++i, drives >>= 1) {
        if (!(drives & 1)) continue;
        if (!win_read_progress(job)) break;
        WCHAR root[] = L"A:\\", volume[MAX_PATH + 1];
        root[0] += i;
        UINT type = GetDriveTypeW(root);
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE) continue;
        if (!GetVolumeNameForVolumeMountPointW(root, volume, MAX_PATH + 1)) continue;
        if (!GetVolumeInformationW(root, q->labels[i], MAX_PATH + 1,
                                   &q->serials[i], NULL, NULL, NULL, 0))
            q->labels[i][0] = 0; /* e.g. an empty card reader */
    }
    if (restore) SetThreadErrorMode(mode, NULL);
}

static void destroy_drives(win_read_job *job) { free(job); }

CAMLprim value win_drive_labels(value poll) {
    CAMLparam1(poll);
    CAMLlocal5(result, cell, drive, label, serial);
    drive_query *q = calloc(1, sizeof *q);
    if (!q) caml_raise_out_of_memory();
    q->read.run = read_drives;
    q->read.destroy = destroy_drives;
    DWORD err = win_read_wait(&q->read, win_io_watchdog_get_timeout_ms(), poll);
    if (!err) err = q->err;
    if (err) {
        win_read_release(&q->read);
        win_storage_error(err, "reading Windows drive labels", Nothing);
    }
    result = Val_emptylist;
    for (int i = 25; i >= 0; --i) {
        if (!q->labels[i][0]) continue;
        label = caml_copy_string_of_utf16(q->labels[i]);
        serial = caml_copy_int32(q->serials[i]);
        drive = caml_alloc_tuple(3);
        Field(drive, 0) = Val_int('A' + i);
        Field(drive, 1) = label;
        Field(drive, 2) = serial;
        cell = caml_alloc_small(2, 0);
        Field(cell, 0) = drive;
        Field(cell, 1) = result;
        result = cell;
    }
    win_read_release(&q->read);
    CAMLreturn(result);
}

/* Optional scheduling hint. Never use disk numbers as replica identity. */
typedef struct {
    win_read_job read;
    wchar_t *path;
    DWORD number;
} disk_query;

static void destroy_query(win_read_job *job) {
    free(((disk_query *)job)->path);
    free(job);
}

static DWORD physical_disk(HANDLE volume) {
    VOLUME_DISK_EXTENTS ext;
    STORAGE_DEVICE_NUMBER device;
    STORAGE_PROPERTY_QUERY query = {StorageDeviceProperty, PropertyStandardQuery, {0}};
    union { STORAGE_DEVICE_DESCRIPTOR desc; BYTE bytes[4096]; } data;
    DWORD n;
    if (!DeviceIoControl(volume, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0,
                         &ext, sizeof ext, &n, NULL) || n < sizeof ext ||
        ext.NumberOfDiskExtents != 1 || ext.Extents[0].ExtentLength.QuadPart <= 0 ||
        !DeviceIoControl(volume, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0,
                         &device, sizeof device, &n, NULL) || n < sizeof device ||
        device.DeviceType != FILE_DEVICE_DISK ||
        device.DeviceNumber != ext.Extents[0].DiskNumber)
        return MAXDWORD;

    /* A virtual, pooled or RAID volume can expose a single logical disk.
       Accept only direct storage buses known to this implementation. */
    if (!DeviceIoControl(volume, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof query,
                         &data, sizeof data, &n, NULL) || n < sizeof data.desc ||
        data.desc.Size < sizeof data.desc || data.desc.Size > n ||
        data.desc.DeviceType != 0)
        return MAXDWORD;
    switch ((int)data.desc.BusType) {
    case BusTypeAta:
    case BusTypeSata:
    case BusTypeUsb:
    case 17: /* BusTypeNvme, absent in older MinGW headers */
        return device.DeviceNumber;
    default:
        return MAXDWORD;
    }
}

static void query_disk(win_read_job *job) {
    disk_query *q = (disk_query *)job;
    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE root = CreateFileW(q->path, FILE_READ_ATTRIBUTES, share, NULL,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (root == INVALID_HANDLE_VALUE) return;
    /* Resolve the actual open directory, including mount points in its
       ancestors. A drive letter or a volume serial alone isn't a disk. */
    WCHAR name[32768];
    DWORD len = GetFinalPathNameByHandleW(root, name, 32768, VOLUME_NAME_GUID);
    CloseHandle(root);
    if (len < 49 || len >= 32768 || wcsncmp(name, L"\\\\?\\Volume{", 11) != 0 ||
        name[47] != L'}' || name[48] != L'\\') return;
    name[48] = 0;
    HANDLE volume = CreateFileW(name, 0, share, NULL, OPEN_EXISTING, 0, NULL);
    if (volume == INVALID_HANDLE_VALUE) return;
    q->number = physical_disk(volume);
    CloseHandle(volume);
}

CAMLprim value win_physical_disk(value path, value poll) {
    CAMLparam2(path, poll);
    wchar_t *wide = caml_stat_strdup_to_utf16(String_val(path));
    disk_query *q = calloc(1, sizeof *q);
    if (q) q->path = _wcsdup(wide);
    caml_stat_free(wide);
    if (!q || !q->path) {
        free(q);
        caml_raise_out_of_memory();
    }
    q->number = MAXDWORD;
    q->read.run = query_disk;
    q->read.destroy = destroy_query;
    q->read.optional = TRUE;
    uint64_t timeout = win_io_watchdog_get_timeout_ms();
    DWORD err = win_read_wait(&q->read, timeout > 1000 ? 1000 : timeout, poll);
    DWORD disk = err == ERROR_SUCCESS ? q->number : MAXDWORD;
    win_read_release(&q->read);
    if (disk == MAXDWORD) CAMLreturn(Val_none);
    CAMLreturn(caml_alloc_some(Val_long(disk)));
}
#endif

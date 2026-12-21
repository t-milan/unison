/* Optional scheduling hint. Never use disk numbers as replica identity. */
#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#include <stdlib.h>
#include <wchar.h>
#include <caml/memory.h>
#include <caml/alloc.h>
#include <caml/fail.h>
#include <caml/osdeps.h>
#include "win_read_job.h"
#include "win_io_watchdog.h"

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

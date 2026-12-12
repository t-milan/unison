/* Benchmark-only helpers (test/bench.ml): OS cache control and storage
   device identification. Not linked into the production binary. */

#if !defined(_WIN32)
#define _GNU_SOURCE
#endif
#define CAML_NAME_SPACE
#include <caml/alloc.h>
#include <caml/memory.h>
#include <caml/mlvalues.h>
#include <caml/threads.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>

static wchar_t *bench_to_wide(const char *s)
{
  int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
  if (n <= 0) return NULL;
  wchar_t *w = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)n);
  if (w == NULL) return NULL;
  MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
  return w;
}

/* Monotonic high-resolution clock, in seconds. */
CAMLprim value bench_now(value unit)
{
  static LARGE_INTEGER freq;
  LARGE_INTEGER c;
  if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
  QueryPerformanceCounter(&c);
  return caml_copy_double((double)c.QuadPart / (double)freq.QuadPart);
}

/* Write any dirty cached pages of a file to the device. */
CAMLprim value bench_flush_file(value v_path)
{
  CAMLparam1(v_path);
  wchar_t *w = bench_to_wide(String_val(v_path));
  BOOL ok = FALSE;
  if (w != NULL) {
    caml_release_runtime_system();
    HANDLE h = CreateFileW(w, GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h != INVALID_HANDLE_VALUE) {
      ok = FlushFileBuffers(h);
      CloseHandle(h);
    }
    caml_acquire_runtime_system();
    free(w);
  }
  CAMLreturn(Val_bool(ok));
}

/* Opening a file for non-cached I/O makes NTFS flush and purge the file's
   pages from the system cache. Works without elevation; does not drop
   NTFS metadata (MFT records, directory indexes). */
CAMLprim value bench_purge_file(value v_path)
{
  CAMLparam1(v_path);
  wchar_t *w = bench_to_wide(String_val(v_path));
  BOOL ok = FALSE;
  if (w != NULL) {
    caml_release_runtime_system();
    HANDLE h = CreateFileW(w, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING,
                           FILE_FLAG_NO_BUFFERING | FILE_FLAG_BACKUP_SEMANTICS,
                           NULL);
    if (h != INVALID_HANDLE_VALUE) {
      ok = TRUE;
      CloseHandle(h);
    }
    caml_acquire_runtime_system();
    free(w);
  }
  CAMLreturn(Val_bool(ok));
}

static BOOL bench_enable_privilege(const wchar_t *name)
{
  HANDLE tok;
  if (!OpenProcessToken(GetCurrentProcess(),
                        TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok))
    return FALSE;
  TOKEN_PRIVILEGES tp;
  tp.PrivilegeCount = 1;
  tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
  BOOL ok = LookupPrivilegeValueW(NULL, name, &tp.Privileges[0].Luid)
            && AdjustTokenPrivileges(tok, FALSE, &tp, 0, NULL, NULL)
            && GetLastError() == ERROR_SUCCESS;
  CloseHandle(tok);
  return ok;
}

typedef LONG(WINAPI *bench_nt_set_system_information)(INT, PVOID, ULONG);

/* Drop the whole system file cache, including NTFS metadata, the way
   RAMMap's "Empty System Working Set" + "Empty Standby List" does.
   Requires an elevated process; returns false otherwise. */
CAMLprim value bench_purge_system(value unit)
{
  CAMLparam1(unit);
  BOOL ok = FALSE;
  if (bench_enable_privilege(L"SeIncreaseQuotaPrivilege")
      && bench_enable_privilege(L"SeProfileSingleProcessPrivilege")) {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    bench_nt_set_system_information nt_set =
      ntdll == NULL ? NULL
      : (bench_nt_set_system_information)(void (*)(void))
          GetProcAddress(ntdll, "NtSetSystemInformation");
    if (nt_set != NULL) {
      caml_release_runtime_system();
      const INT SystemMemoryListInformation = 80;
      INT flush_modified = 3, purge_standby = 4;
      ok = SetSystemFileCacheSize((SIZE_T)-1, (SIZE_T)-1, 0)
           && nt_set(SystemMemoryListInformation, &flush_modified,
                     sizeof(flush_modified)) >= 0
           && nt_set(SystemMemoryListInformation, &purge_standby,
                     sizeof(purge_standby)) >= 0;
      caml_acquire_runtime_system();
    }
  }
  CAMLreturn(Val_bool(ok));
}

static const char *bench_bus_name(STORAGE_BUS_TYPE t)
{
  switch ((int)t) {
  case 1: return "SCSI";
  case 3: return "ATA";
  case 7: return "USB";
  case 8: return "RAID";
  case 9: return "iSCSI";
  case 10: return "SAS";
  case 11: return "SATA";
  case 12: return "SD";
  case 13: return "MMC";
  case 14: return "Virtual";
  case 15: return "VHD";
  case 16: return "Spaces";
  case 17: return "NVMe";
  default: return "Other";
  }
}

static void bench_trim(char *s)
{
  size_t n = strlen(s);
  while (n > 0 && s[n - 1] == ' ') s[--n] = '\0';
}

/* Describe the storage behind [path]: "<SSD|HDD|?> <bus> <model> <fs>". */
CAMLprim value bench_volume_info(value v_path)
{
  CAMLparam1(v_path);
  char out[512] = "? ? ? ?";
  wchar_t *w = bench_to_wide(String_val(v_path));
  wchar_t mount[MAX_PATH], volname[MAX_PATH], fsname[64] = L"?";
  if (w != NULL && GetVolumePathNameW(w, mount, MAX_PATH)) {
    GetVolumeInformationW(mount, NULL, 0, NULL, NULL, NULL, fsname, 64);
    char fs[64];
    WideCharToMultiByte(CP_UTF8, 0, fsname, -1, fs, sizeof(fs), NULL, NULL);
    const char *media = "?", *bus = "?";
    char model[256] = "?";
    if (GetVolumeNameForVolumeMountPointW(mount, volname, MAX_PATH)) {
      size_t n = wcslen(volname);
      if (n > 0 && volname[n - 1] == L'\\') volname[n - 1] = L'\0';
      HANDLE h = CreateFileW(volname, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             NULL, OPEN_EXISTING, 0, NULL);
      if (h != INVALID_HANDLE_VALUE) {
        DWORD ret;
        STORAGE_PROPERTY_QUERY q;
        memset(&q, 0, sizeof(q));
        q.PropertyId = StorageDeviceSeekPenaltyProperty;
        q.QueryType = PropertyStandardQuery;
        DEVICE_SEEK_PENALTY_DESCRIPTOR sp;
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q),
                            &sp, sizeof(sp), &ret, NULL))
          media = sp.IncursSeekPenalty ? "HDD" : "SSD";
        q.PropertyId = StorageDeviceProperty;
        BYTE buf[1024];
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q),
                            buf, sizeof(buf), &ret, NULL)) {
          STORAGE_DEVICE_DESCRIPTOR *d = (STORAGE_DEVICE_DESCRIPTOR *)buf;
          bus = bench_bus_name(d->BusType);
          if (d->ProductIdOffset != 0 && d->ProductIdOffset < ret) {
            snprintf(model, sizeof(model), "%s",
                     (const char *)buf + d->ProductIdOffset);
            bench_trim(model);
          }
        }
        CloseHandle(h);
      }
    }
    for (char *p = model; *p; p++) if (*p == ' ') *p = '_';
    snprintf(out, sizeof(out), "%s %s %s %s", media, bus, model, fs);
  }
  free(w);
  CAMLreturn(caml_copy_string(out));
}

#else /* POSIX */

#include <stdlib.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>

CAMLprim value bench_now(value unit)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return caml_copy_double((double)ts.tv_sec + (double)ts.tv_nsec * 1e-9);
}

CAMLprim value bench_flush_file(value v_path)
{
  CAMLparam1(v_path);
  int fd = open(String_val(v_path), O_RDONLY);
  int ok = 0;
  if (fd >= 0) { ok = fsync(fd) == 0; close(fd); }
  CAMLreturn(Val_bool(ok));
}

CAMLprim value bench_purge_file(value v_path)
{
  CAMLparam1(v_path);
  int ok = 0;
#ifdef POSIX_FADV_DONTNEED
  int fd = open(String_val(v_path), O_RDONLY);
  if (fd >= 0) {
    fdatasync(fd);
    ok = posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED) == 0;
    close(fd);
  }
#endif
  CAMLreturn(Val_bool(ok));
}

CAMLprim value bench_purge_system(value unit)
{
  CAMLparam1(unit);
  int ok = 0;
  sync();
  FILE *f = fopen("/proc/sys/vm/drop_caches", "w");
  if (f != NULL) { ok = fputs("3\n", f) >= 0; ok = (fclose(f) == 0) && ok; }
  CAMLreturn(Val_bool(ok));
}

CAMLprim value bench_volume_info(value v_path)
{
  CAMLparam1(v_path);
  CAMLreturn(caml_copy_string("? ? ? ?"));
}

#endif

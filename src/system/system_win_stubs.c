#ifdef _WIN32
#define WINVER 0x0500

#include <winsock2.h>
#include <windows.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <math.h>

#include <caml/mlvalues.h>
#include <caml/alloc.h>
#include <caml/memory.h>
#include <caml/fail.h>
#include <caml/threads.h>
#include <caml/unixsupport.h>
#include <caml/version.h>
#if OCAML_VERSION < 41300
#define CAML_INTERNALS /* was needed from OCaml 4.06 to 4.12 */
#endif
#include <caml/osdeps.h>
#include "../win_storage.h"
#include "../win_io_watchdog.h"
#include "../win_read_job.h"

#if OCAML_VERSION_MAJOR < 5
#define caml_uerror uerror
#define caml_win32_maperr win32_maperr
#define caml_win32_alloc_handle win_alloc_handle
#endif


/* Parts of code in the following section are originally copied from libuv.
 *
 * libuv
 * Copyright Joyent, Inc. and other Node contributors. All rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to
 * deal in the Software without restriction, including without limitation the
 * rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
 * sell copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
 * IN THE SOFTWARE.
 */
/* BEGIN section originally copied from libuv win/winapi.h */

typedef struct _IO_STATUS_BLOCK {
  union {
    NTSTATUS Status;
    PVOID Pointer;
  };
  ULONG_PTR Information;
} IO_STATUS_BLOCK, *PIO_STATUS_BLOCK;

typedef struct _FILE_BASIC_INFORMATION {
  LARGE_INTEGER CreationTime;
  LARGE_INTEGER LastAccessTime;
  LARGE_INTEGER LastWriteTime;
  LARGE_INTEGER ChangeTime;
  DWORD FileAttributes;
} FILE_BASIC_INFORMATION, *PFILE_BASIC_INFORMATION;

typedef struct _FILE_STANDARD_INFORMATION {
  LARGE_INTEGER AllocationSize;
  LARGE_INTEGER EndOfFile;
  ULONG         NumberOfLinks;
  BOOLEAN       DeletePending;
  BOOLEAN       Directory;
} FILE_STANDARD_INFORMATION, *PFILE_STANDARD_INFORMATION;

typedef struct _FILE_INTERNAL_INFORMATION {
  LARGE_INTEGER IndexNumber;
} FILE_INTERNAL_INFORMATION, *PFILE_INTERNAL_INFORMATION;

typedef struct _FILE_EA_INFORMATION {
  ULONG EaSize;
} FILE_EA_INFORMATION, *PFILE_EA_INFORMATION;

typedef struct _FILE_ACCESS_INFORMATION {
  ACCESS_MASK AccessFlags;
} FILE_ACCESS_INFORMATION, *PFILE_ACCESS_INFORMATION;

typedef struct _FILE_POSITION_INFORMATION {
  LARGE_INTEGER CurrentByteOffset;
} FILE_POSITION_INFORMATION, *PFILE_POSITION_INFORMATION;

typedef struct _FILE_MODE_INFORMATION {
  ULONG Mode;
} FILE_MODE_INFORMATION, *PFILE_MODE_INFORMATION;

typedef struct _FILE_ALIGNMENT_INFORMATION {
  ULONG AlignmentRequirement;
} FILE_ALIGNMENT_INFORMATION, *PFILE_ALIGNMENT_INFORMATION;

typedef struct _FILE_NAME_INFORMATION {
  ULONG FileNameLength;
  WCHAR FileName[1];
} FILE_NAME_INFORMATION, *PFILE_NAME_INFORMATION;

typedef struct _FILE_ALL_INFORMATION {
  FILE_BASIC_INFORMATION     BasicInformation;
  FILE_STANDARD_INFORMATION  StandardInformation;
  FILE_INTERNAL_INFORMATION  InternalInformation;
  FILE_EA_INFORMATION        EaInformation;
  FILE_ACCESS_INFORMATION    AccessInformation;
  FILE_POSITION_INFORMATION  PositionInformation;
  FILE_MODE_INFORMATION      ModeInformation;
  FILE_ALIGNMENT_INFORMATION AlignmentInformation;
  FILE_NAME_INFORMATION      NameInformation;
} FILE_ALL_INFORMATION, *PFILE_ALL_INFORMATION;

typedef enum _FILE_INFORMATION_CLASS {
  FileDirectoryInformation = 1,
  FileFullDirectoryInformation,
  FileBothDirectoryInformation,
  FileBasicInformation,
  FileStandardInformation,
  FileInternalInformation,
  FileEaInformation,
  FileAccessInformation,
  FileNameInformation,
  FileRenameInformation,
  FileLinkInformation,
  FileNamesInformation,
  FileDispositionInformation,
  FilePositionInformation,
  FileFullEaInformation,
  FileModeInformation,
  FileAlignmentInformation,
  FileAllInformation,
  FileAllocationInformation,
  FileEndOfFileInformation,
  FileAlternateNameInformation,
  FileStreamInformation,
  FilePipeInformation,
  FilePipeLocalInformation,
  FilePipeRemoteInformation,
  FileMailslotQueryInformation,
  FileMailslotSetInformation,
  FileCompressionInformation,
  FileObjectIdInformation,
  FileCompletionInformation,
  FileMoveClusterInformation,
  FileQuotaInformation,
  FileReparsePointInformation,
  FileNetworkOpenInformation,
  FileAttributeTagInformation,
  FileTrackingInformation,
  FileIdBothDirectoryInformation,
  FileIdFullDirectoryInformation,
  FileValidDataLengthInformation,
  FileShortNameInformation,
  FileIoCompletionNotificationInformation,
  FileIoStatusBlockRangeInformation,
  FileIoPriorityHintInformation,
  FileSfioReserveInformation,
  FileSfioVolumeInformation,
  FileHardLinkInformation,
  FileProcessIdsUsingFileInformation,
  FileNormalizedNameInformation,
  FileNetworkPhysicalNameInformation,
  FileIdGlobalTxDirectoryInformation,
  FileIsRemoteDeviceInformation,
  FileAttributeCacheInformation,
  FileNumaNodeInformation,
  FileStandardLinkInformation,
  FileRemoteProtocolInformation,
  FileMaximumInformation
} FILE_INFORMATION_CLASS, *PFILE_INFORMATION_CLASS;

#if !defined(OCAML_VERSION) || OCAML_VERSION < 40300 || OCAML_VERSION >= 41400

typedef struct _REPARSE_DATA_BUFFER {
  ULONG  ReparseTag;
  USHORT ReparseDataLength;
  USHORT Reserved;
  union {
    struct {
      USHORT SubstituteNameOffset;
      USHORT SubstituteNameLength;
      USHORT PrintNameOffset;
      USHORT PrintNameLength;
      ULONG Flags;
      WCHAR PathBuffer[1];
    } SymbolicLinkReparseBuffer;
    struct {
      USHORT SubstituteNameOffset;
      USHORT SubstituteNameLength;
      USHORT PrintNameOffset;
      USHORT PrintNameLength;
      WCHAR PathBuffer[1];
    } MountPointReparseBuffer;
    struct {
      UCHAR  DataBuffer[1];
    } GenericReparseBuffer;
    struct {
      ULONG StringCount;
      WCHAR StringList[1];
    } AppExecLinkReparseBuffer;
  };
} REPARSE_DATA_BUFFER, *PREPARSE_DATA_BUFFER;

#endif /* !OCAML_VERSION */

typedef NTSTATUS (NTAPI *sNtQueryInformationFile)
                 (HANDLE FileHandle,
                  PIO_STATUS_BLOCK IoStatusBlock,
                  PVOID FileInformation,
                  ULONG Length,
                  FILE_INFORMATION_CLASS FileInformationClass);

typedef ULONG (NTAPI *sRtlNtStatusToDosError)
              (NTSTATUS Status);

sNtQueryInformationFile pNtQueryInformationFile;

sRtlNtStatusToDosError pRtlNtStatusToDosError;

#ifndef NT_ERROR
#define NT_ERROR(status) ((((ULONG) (status)) >> 30) == 3)
#endif

/* END section originally copied from libuv win/winapi.h */

static int nt_init_done = 0;
static int nt_api_available = 0;

/* BEGIN section originally copied from libuv win/winapi.c */

void win_init()
{
  HMODULE ntdll_module;

  if (nt_init_done) return;

  nt_init_done = 1;

  ntdll_module = GetModuleHandleA("ntdll.dll");
  if (ntdll_module == NULL) {
    nt_api_available = 0;
    return;
  }

  pNtQueryInformationFile = (sNtQueryInformationFile)(void *) GetProcAddress(
      ntdll_module, "NtQueryInformationFile");
  if (pNtQueryInformationFile == NULL) {
    nt_api_available = 0;
    return;
  }

  pRtlNtStatusToDosError = (sRtlNtStatusToDosError)(void *) GetProcAddress(
      ntdll_module, "RtlNtStatusToDosError");
  if (pRtlNtStatusToDosError == NULL) {
    nt_api_available = 0;
    return;
  }

  nt_api_available = 1;
}

/* END section originally copied from libuv win/winapi.c */

CAMLprim value win_has_correct_ctime(value unit)
{
  CAMLparam0();

  win_init();

  CAMLreturn (nt_api_available ? Val_true : Val_false);
}

#define MAKEDWORDLONG(a,b) ((DWORDLONG)(((DWORD)(a))|(((DWORDLONG)((DWORD)(b)))<<32)))
#define WINTIME_TO_TIME(t) ((((LONGLONG)(t)) - 116444736000000000LL) / 10000000LL)
#define FILETIME_TO_TIME(ft) WINTIME_TO_TIME((((ULONGLONG) ft.dwHighDateTime) << 32) + ft.dwLowDateTime)
#define FILETIME_NT_TO_TIME(ft) WINTIME_TO_TIME(ft.QuadPart)

/* Fill stat fields from FILE_ALL_INFORMATION. Shared by [win_stat] and
   [win_set_times_perm] so both report identical inode, mode and times. */
static void win_stat_fields_of_all_info(const FILE_ALL_INFORMATION *fi,
                                        uintnat *ino, uintnat *kind,
                                        uintnat *mode, uintnat *nlink,
                                        uint64_t *size, double *atime,
                                        double *mtime, double *ctime)
{
  /* Use the same hashing formula as the original code */
  *ino = ((DWORDLONG)fi->InternalInformation.IndexNumber.QuadPart) +
    155825701*((DWORDLONG)fi->InternalInformation.IndexNumber.HighPart);

  *kind = fi->BasicInformation.FileAttributes & FILE_ATTRIBUTE_DIRECTORY ? 1: 0;

  *mode = 0000444;
  if (!(fi->BasicInformation.FileAttributes & FILE_ATTRIBUTE_READONLY))
    *mode |= 0000222;
  if (fi->BasicInformation.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)
    *mode |= 0000111;

  *nlink = fi->StandardInformation.NumberOfLinks;
  *size = fi->StandardInformation.EndOfFile.QuadPart;
  *atime = (double) FILETIME_NT_TO_TIME(fi->BasicInformation.LastAccessTime);
  *mtime = (double) FILETIME_NT_TO_TIME(fi->BasicInformation.LastWriteTime);
  if (fi->BasicInformation.ChangeTime.QuadPart != 0) {
    *ctime = (double) FILETIME_NT_TO_TIME(fi->BasicInformation.ChangeTime);
  } else {
    *ctime = (double) FILETIME_NT_TO_TIME(fi->BasicInformation.CreationTime);
  }
}

static value win_alloc_stats(uintnat dev, uintnat ino, uintnat kind,
                             uintnat mode, uintnat nlink, uint64_t size,
                             double atime, double mtime, double ctime)
{
  CAMLparam0();
  CAMLlocal5 (v, v_size, v_atime, v_mtime, v_ctime);

  v_size = caml_copy_int64(size);
  v_atime = caml_copy_double(atime);
  v_mtime = caml_copy_double(mtime);
  v_ctime = caml_copy_double(ctime);

  v = caml_alloc_small (12, 0);
  Field(v, 0) = Val_int(dev);
  Field(v, 1) = Val_int(ino);
  Field(v, 2) = Val_int(kind);
  Field(v, 3) = Val_int(mode);
  Field(v, 4) = Val_int(nlink);
  Field(v, 5) = Val_int(0);
  Field(v, 6) = Val_int(0);
  Field(v, 7) = Val_int(0);
  Field(v, 8) = v_size;
  Field(v, 9) = v_atime;
  Field(v, 10) = v_mtime;
  Field(v, 11) = v_ctime;

  CAMLreturn (v);
}

/* Directory enumeration and volume queries may not respond to
   CancelSynchronousIo. Give the worker its own path and handles. Only
   the waiting thread converts a complete result to OCaml values. */
#define VELO_DIRECTORY_BUFFER (64 * 1024)
typedef struct listing_block {
  struct listing_block *next;
  size_t used;
  BYTE data[VELO_DIRECTORY_BUFFER];
} listing_block;

typedef struct {
  win_read_job read;
  wchar_t *path;
  DWORD err;
  BOOL fast;
  DWORD flags;
  BY_HANDLE_FILE_INFORMATION info;
  listing_block *first, *last;
} path_job;

static void destroy_path_job(win_read_job *read)
{
  path_job *job = (path_job *)read;
  while (job->first) {
    listing_block *next = job->first->next;
    free(job->first);
    job->first = next;
  }
  free(job->path);
  free(job);
}

/* Only optional performance probes omit the operation name. */
static path_job *run_path_job(value path, value poll, void (*run)(win_read_job *),
                              const char *operation)
{
  CAMLparam2(path, poll);
  wchar_t *wpath = caml_stat_strdup_to_utf16(String_val(path));
  path_job *job = calloc(1, sizeof(*job));
  if (job) job->path = _wcsdup(wpath);
  caml_stat_free(wpath);
  if (!job || !job->path) {
    free(job);
    caml_raise_out_of_memory();
  }
  job->read.run = run;
  job->read.destroy = destroy_path_job;
  job->read.optional = operation == NULL;
  uint64_t timeout = win_io_watchdog_get_timeout_ms();
  if (!operation && timeout > 1000) timeout = 1000;
  DWORD err = win_read_wait(&job->read, timeout, poll);
  if (err != ERROR_SUCCESS) {
    win_read_release(&job->read);
    if (operation) win_storage_error(err, operation, path);
    CAMLreturnT(path_job *, NULL);
  }
  CAMLreturnT(path_job *, job);
}

static void query_directory(win_read_job *read, BOOL case_flag)
{
  path_job *job = (path_job *)read;
  HANDLE h = CreateFileW(job->path, FILE_READ_ATTRIBUTES,
                         FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE,
                         NULL, OPEN_EXISTING,
                         FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                         NULL);
  if (h == INVALID_HANDLE_VALUE) {
    job->err = GetLastError();
    return;
  }
  if (win_read_progress(read)) {
    BOOL ok = case_flag
      ? GetFileInformationByHandleEx(h, (FILE_INFO_BY_HANDLE_CLASS)23,
                                     &job->flags, sizeof job->flags)
      : GetFileInformationByHandle(h, &job->info);
    if (!ok) job->err = GetLastError();
  }
  if (!CloseHandle(h) && !job->err) job->err = GetLastError();
}

static void read_id(win_read_job *read) { query_directory(read, FALSE); }
static void read_case(win_read_job *read) { query_directory(read, TRUE); }

/* Read type and full ID together. Never treat a reparse point as an
   ordinary directory before the caller has applied lstat's tag policy. */
CAMLprim value win_directory_id(value path, value poll)
{
  CAMLparam2(path, poll);
  CAMLlocal2(result, identity);
  char id[27];
  path_job *job = run_path_job(path, poll, read_id, "reading replica directory ID");
  BY_HANDLE_FILE_INFORMATION info = job->info;
  DWORD err = job->err;
  win_read_release(&job->read);
  if (err != ERROR_SUCCESS) {
    win_storage_error(err, "reading replica directory ID", path);
  }
  identity = Val_none;
  if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
    if (!info.nFileIndexLow && !info.nFileIndexHigh)
      win_storage_error(ERROR_NOT_SUPPORTED, "reading replica directory ID", path);
    snprintf(id, sizeof id, "%08lx-%08lx%08lx", info.dwVolumeSerialNumber,
             info.nFileIndexHigh, info.nFileIndexLow);
    identity = caml_copy_string(id);
    identity = caml_alloc_some(identity);
  }
  result = caml_alloc_small(2, 0);
  Field(result, 0) = Val_bool((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
  Field(result, 1) = identity;
  CAMLreturn(result);
}

/* FileCaseSensitiveInfo (23) and FILE_CS_FLAG_CASE_SENSITIVE_DIR (1)
   are missing from older MinGW headers. An unsupported query must not
   silently authorize exact-name synchronization. */
CAMLprim value win_case_sensitive(value path, value poll)
{
  CAMLparam2(path, poll);
  path_job *job = run_path_job(path, poll, read_case, "reading directory case sensitivity");
  DWORD flags = job->flags;
  DWORD err = job->err;
  win_read_release(&job->read);
  if (err != ERROR_SUCCESS) {
    win_storage_error(err, "reading directory case sensitivity", path);
  }
  CAMLreturn(Val_bool(flags & 1));
}

/* True only if the storage driver says the local volume holding [path]
   has no seek penalty, the media type Optimize Drives shows as a solid
   state drive. Network, removable and unidentified devices and any failure
   give false, so callers treat them as hard disks.
   IOCTL_STORAGE_QUERY_PROPERTY with StorageDeviceSeekPenaltyProperty (7)
   is defined here because older MinGW headers lack it. A volume handle
   opened without access rights answers it without elevation. */
typedef struct {
  DWORD PropertyId;
  DWORD QueryType;
  BYTE AdditionalParameters[1];
} win_storage_property_query;

typedef struct {
  DWORD Version;
  DWORD Size;
  BOOLEAN IncursSeekPenalty;
} win_seek_penalty_descriptor;

static void query_seek_penalty(win_read_job *read)
{
  path_job *job = (path_job *)read;
  wchar_t mount[MAX_PATH + 1], volume[MAX_PATH + 1];
  if (GetVolumePathNameW(job->path, mount, MAX_PATH + 1) &&
      GetDriveTypeW(mount) == DRIVE_FIXED &&
      GetVolumeNameForVolumeMountPointW(mount, volume, MAX_PATH + 1)) {
    size_t len = wcslen(volume);
    if (len > 0 && volume[len - 1] == L'\\') volume[len - 1] = 0;
    HANDLE h = CreateFileW(volume, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
      win_storage_property_query query = {7, 0, {0}};
      win_seek_penalty_descriptor desc = {0, 0, TRUE};
      DWORD returned = 0;
      job->fast = DeviceIoControl(h, 0x002D1400 /* IOCTL_STORAGE_QUERY_PROPERTY */,
                                  &query, sizeof query, &desc, sizeof desc,
                                  &returned, NULL) &&
                  returned >= sizeof desc && !desc.IncursSeekPenalty;
      CloseHandle(h);
    }
  }
}

CAMLprim value win_no_seek_penalty(value path, value poll)
{
  CAMLparam2(path, poll);
  /* This is only a performance hint. Give the entire probe one second. */
  path_job *job = run_path_job(path, poll, query_seek_penalty, NULL);
  if (!job) CAMLreturn(Val_false);
  BOOL fast = job->fast;
  win_read_release(&job->read);
  CAMLreturn(Val_bool(fast));
}

/* GetFileAttributesW reports the link's own DIRECTORY bit, including
   for a dangling link. Never infer this from the target. */
CAMLprim value win_link_is_directory(value path)
{
  CAMLparam1(path);
  wchar_t *wpath = caml_stat_strdup_to_utf16(String_val(path));
  caml_release_runtime_system();
  win_io_watch_ctx watch;
  win_io_watch_begin(&watch);
  DWORD attrs = GetFileAttributesW(wpath);
  DWORD err = win_io_watch_result(&watch, GetLastError());
  caml_stat_free(wpath);
  caml_acquire_runtime_system();
  if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
    win_storage_error(attrs == INVALID_FILE_ATTRIBUTES ? err : ERROR_INVALID_DATA,
                      "reading symbolic link kind", path);
  }
  CAMLreturn(Val_bool((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0));
}

#ifndef FIND_FIRST_EX_LARGE_FETCH
#define FIND_FIRST_EX_LARGE_FETCH 2
#endif

/* Read every name in a directory, in enumeration order. FindExInfoBasic
   skips the 8.3 short names that FindFirstFileW looks up for each entry;
   on NTFS that was most of the cost of listing a directory. Errors use the
   same operation names as OCaml's Unix.opendir and Unix.readdir, so a
   failure after the first entry can still be reported by readdir. */
static listing_block *add_block(path_job *job)
{
  listing_block *block = malloc(sizeof(*block));
  if (!block) {
    job->err = ERROR_NOT_ENOUGH_MEMORY;
    return NULL;
  }
  block->next = NULL;
  block->used = 0;
  if (job->last) job->last->next = block;
  else job->first = block;
  job->last = block;
  return block;
}

static void list_names(win_read_job *read)
{
  path_job *job = (path_job *)read;
  WIN32_FIND_DATAW data;
  HANDLE h = FindFirstFileExW(job->path, (FINDEX_INFO_LEVELS)1 /* FindExInfoBasic */,
                              &data, FindExSearchNameMatch, NULL,
                              FIND_FIRST_EX_LARGE_FETCH);
  if (h == INVALID_HANDLE_VALUE) {
    job->err = GetLastError();
    return;
  }
  while (win_read_progress(read)) {
    size_t bytes = (wcslen(data.cFileName) + 1) * sizeof(WCHAR);
    listing_block *block = job->last;
    if (!block || block->used + bytes > VELO_DIRECTORY_BUFFER)
      block = add_block(job);
    if (!block) break;
    memcpy(block->data + block->used, data.cFileName, bytes);
    block->used += bytes;
    if (!FindNextFileW(h, &data)) {
      job->err = GetLastError();
      break;
    }
  }
  FindClose(h);
}

CAMLprim value win_list_directory(value dir, value pattern, value poll)
{
  CAMLparam3(dir, pattern, poll);
  CAMLlocal3(list, cell, name);
  path_job *job = run_path_job(pattern, poll, list_names, "listing directory");
  DWORD err = job->err;
  if (err != ERROR_NO_MORE_FILES) {
    BOOL opened = job->first != NULL;
    win_read_release(&job->read);
    if (!opened && err == ERROR_FILE_NOT_FOUND)
      win_storage_error(err, "empty wildcard match", dir);
    win_storage_error(err, opened ? "readdir" : "opendir", dir);
  }
  list = Val_emptylist;
  for (listing_block *block = job->first; block; block = block->next) {
    for (size_t pos = 0; pos < block->used;) {
      const WCHAR *entry = (const WCHAR *)(block->data + pos);
      name = caml_copy_string_of_utf16(entry);
      cell = caml_alloc_small(2, Tag_cons);
      Field(cell, 0) = name;
      Field(cell, 1) = list;
      list = cell;
      pos += (wcslen(entry) + 1) * sizeof(WCHAR);
    }
  }
  win_read_release(&job->read);
  CAMLreturn(list);
}

/* FILE_ID_EXTD_DIR_INFO, declared here because older MinGW headers lack it. */
typedef struct {
  ULONG NextEntryOffset;
  ULONG FileIndex;
  LARGE_INTEGER CreationTime;
  LARGE_INTEGER LastAccessTime;
  LARGE_INTEGER LastWriteTime;
  LARGE_INTEGER ChangeTime;
  LARGE_INTEGER EndOfFile;
  LARGE_INTEGER AllocationSize;
  ULONG FileAttributes;
  ULONG FileNameLength;
  ULONG EaSize;
  ULONG ReparsePointTag;
  BYTE FileId[16];
  WCHAR FileName[1];
} velo_id_extd_dir_info;

#define VELO_FILE_ID_EXTD_DIRECTORY_INFO 0x13
#define VELO_FILE_ID_EXTD_DIRECTORY_RESTART_INFO 0x14
#define VELO_FILE_REMOTE_PROTOCOL_INFO 13

/* Stats for one directory entry, computed exactly as [win_stat] computes
   them from FILE_ALL_INFORMATION, or None when only opening the file gives
   the same answer: reparse points (lstat applies its tag policy) and file
   IDs wider than the 64-bit index lstat reads. The entry has no link
   count; nlink is reported as 1 and no caller reads it. */
static value win_entry_stats(const velo_id_extd_dir_info *e)
{
  CAMLparam0();
  CAMLlocal1(stats);
  ULONGLONG id_low, id_high;
  LARGE_INTEGER index;
  uintnat ino, kind, mode;
  double atime, mtime, ctime;

  memcpy(&id_low, e->FileId, 8);
  memcpy(&id_high, e->FileId + 8, 8);
  if ((e->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || id_high != 0 || id_low == 0)
    CAMLreturn(Val_none);
  index.QuadPart = (LONGLONG)id_low;
  ino = ((DWORDLONG)index.QuadPart) + 155825701*((DWORDLONG)index.HighPart);
  kind = e->FileAttributes & FILE_ATTRIBUTE_DIRECTORY ? 1 : 0;
  mode = 0000444;
  if (!(e->FileAttributes & FILE_ATTRIBUTE_READONLY))
    mode |= 0000222;
  if (e->FileAttributes & FILE_ATTRIBUTE_DIRECTORY)
    mode |= 0000111;
  atime = (double) FILETIME_NT_TO_TIME(e->LastAccessTime);
  mtime = (double) FILETIME_NT_TO_TIME(e->LastWriteTime);
  ctime = e->ChangeTime.QuadPart != 0
    ? (double) FILETIME_NT_TO_TIME(e->ChangeTime)
    : (double) FILETIME_NT_TO_TIME(e->CreationTime);
  stats = win_alloc_stats(0, ino, kind, mode, 1, e->EndOfFile.QuadPart,
                          atime, mtime, ctime);
  CAMLreturn(caml_alloc_some(stats));
}

/* Read every entry of a local directory with its metadata through one
   directory handle, instead of opening each file. Returns None when this
   is unavailable, so the caller lists names and queries each file: NT API
   missing, the folder cannot be opened this way, a network share (whose
   client may cache directory entries) or a file system without
   FileIdExtdDirectoryInfo. Errors after the first batch are reported like
   [win_list_directory]'s readdir errors. */
static void list_stats(win_read_job *read)
{
  path_job *job = (path_job *)read;
  BYTE remote[256];
  /* Follow a link to a directory, as FindFirstFileExW does. */
  HANDLE h = CreateFileW(job->path, FILE_LIST_DIRECTORY,
                         FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE,
                         NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
  if (h == INVALID_HANDLE_VALUE) {
    job->err = GetLastError();
    return;
  }
  if (!win_read_progress(read) ||
      GetFileInformationByHandleEx(h, (FILE_INFO_BY_HANDLE_CLASS)VELO_FILE_REMOTE_PROTOCOL_INFO,
                                   remote, sizeof remote)) {
    CloseHandle(h);
    return;
  }
  DWORD probe = GetLastError();
  if (probe == ERROR_SEM_TIMEOUT || probe == ERROR_TIMEOUT) {
    job->err = probe;
    CloseHandle(h);
    return;
  }
  while (win_read_progress(read)) {
    BOOL first = !job->first;
    listing_block *block = add_block(job);
    if (!block) break;
    if (!GetFileInformationByHandleEx(h, (FILE_INFO_BY_HANDLE_CLASS)
                                      (first ? VELO_FILE_ID_EXTD_DIRECTORY_RESTART_INFO
                                             : VELO_FILE_ID_EXTD_DIRECTORY_INFO),
                                      block->data, VELO_DIRECTORY_BUFFER)) {
      job->err = GetLastError();
      break;
    }
    block->used = VELO_DIRECTORY_BUFFER;
  }
  CloseHandle(h);
}

CAMLprim value win_directory_stats(value dir, value poll)
{
  CAMLparam2(dir, poll);
  CAMLlocal5(list, cell, name, stats, pair);
  wchar_t namebuf[512 + 1];
  win_init();
  if (!nt_api_available) CAMLreturn(Val_none);
  path_job *job = run_path_job(dir, poll, list_stats, "listing directory metadata");
  DWORD err = job->err;
  BOOL first = !job->first || !job->first->used;
  if (first || err != ERROR_NO_MORE_FILES) {
    win_read_release(&job->read);
    /* Unsupported metadata queries can use FindFirstFileExW. Do not retry
       a timeout, a storage failure or an incomplete listing that way. */
    if (first && (!err || err == ERROR_INVALID_PARAMETER || err == ERROR_NOT_SUPPORTED ||
                  err == ERROR_INVALID_FUNCTION || err == ERROR_ACCESS_DENIED ||
                  err == ERROR_NO_MORE_FILES || err == ERROR_FILE_NOT_FOUND ||
                  err == ERROR_PATH_NOT_FOUND || err == ERROR_DIRECTORY ||
                  err == ERROR_SHARING_VIOLATION || err == ERROR_CALL_NOT_IMPLEMENTED))
      CAMLreturn(Val_none);
    win_storage_error(err, "readdir", dir);
  }
  list = Val_emptylist;
  for (listing_block *block = job->first; block && block->used; block = block->next) {
    for (DWORD offset = 0;;) {
      const size_t header = offsetof(velo_id_extd_dir_info, FileName);
      const velo_id_extd_dir_info *e = (const velo_id_extd_dir_info *)(block->data + offset);
      size_t len = e->FileNameLength / sizeof(WCHAR);
      size_t remaining = block->used - offset;
      if (!len || len > 512 || e->FileNameLength % sizeof(WCHAR) ||
          header + e->FileNameLength > remaining ||
          (e->NextEntryOffset && (e->NextEntryOffset % 8 ||
           e->NextEntryOffset < header + e->FileNameLength ||
           e->NextEntryOffset > remaining - header))) {
        win_read_release(&job->read);
        win_storage_error(ERROR_INVALID_DATA, "readdir", dir);
      }
      memcpy(namebuf, e->FileName, e->FileNameLength);
      namebuf[len] = 0;
      if (!(len == 1 && namebuf[0] == L'.') &&
          !(len == 2 && namebuf[0] == L'.' && namebuf[1] == L'.')) {
        name = caml_copy_string_of_utf16(namebuf);
        stats = win_entry_stats(e);
        pair = caml_alloc_small(2, 0);
        Field(pair, 0) = name;
        Field(pair, 1) = stats;
        cell = caml_alloc_small(2, Tag_cons);
        Field(cell, 0) = pair;
        Field(cell, 1) = list;
        list = cell;
      }
      if (e->NextEntryOffset == 0) break;
      offset += e->NextEntryOffset;
    }
  }
  win_read_release(&job->read);
  CAMLreturn(caml_alloc_some(list));
}

CAMLprim value win_stat(value path, value lstat)
{
  uintnat dev = 0;
  uintnat ino;
  uintnat kind;
  uintnat mode;
  uintnat nlink;
  uint64_t size = 0;
  double atime;
  double mtime;
  double ctime;
  int syml = 0;
  const char *unsafe_reparse = NULL;

  int res;
  int do_lstat = Bool_val(lstat);
  DWORD err = 0;
  DWORD attrs = 0;
  NTSTATUS nt_status = 0;
  HANDLE h;
  BY_HANDLE_FILE_INFORMATION info;
  IO_STATUS_BLOCK io_status;
  FILE_ALL_INFORMATION file_info;
  CAMLparam2(path, lstat);
  char *fname = do_lstat ? "lstat" : "stat";

  win_init();

  wchar_t *wpath = caml_stat_strdup_to_utf16(String_val(path));

  caml_release_runtime_system();

  win_io_watch_ctx watch;
  win_io_watch_begin(&watch);
  h = CreateFileW (wpath, FILE_READ_ATTRIBUTES,
                   FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE,
                   NULL, OPEN_EXISTING,
                   FILE_FLAG_BACKUP_SEMANTICS | FILE_ATTRIBUTE_READONLY |
                   (do_lstat ? FILE_FLAG_OPEN_REPARSE_POINT : 0), NULL);
  if (h == INVALID_HANDLE_VALUE) {
    err = GetLastError();
    goto stat_done;
  }

  win_io_watch_heartbeat(&watch);
  if (nt_api_available) {
    nt_status = pNtQueryInformationFile(h, &io_status, &file_info,
                                        sizeof file_info, FileAllInformation);

    /* Buffer overflow (a warning status code) is expected here. */
    if (NT_ERROR(nt_status)) {
      err = pRtlNtStatusToDosError(nt_status);
      goto stat_done;
    }
    attrs = file_info.BasicInformation.FileAttributes;
    dev = 0;
  } else {
    res = GetFileInformationByHandle (h, &info);
    if (res == 0) {
      err = GetLastError();
      goto stat_done;
    }
    attrs = info.dwFileAttributes;
    dev = info.dwVolumeSerialNumber;
  }

  if (do_lstat && (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
    /* The following code is partially copied from OCaml sources,
     * LGPL 2.1,
     * Copyright David Allsopp, MetaStack Solutions Ltd. */
    char buffer[16384];
    DWORD read;

    /* A name surrogate may redirect the entire subtree. Never retry lstat
       as a following stat for junctions, unknown redirects or unreadable
       tags. Ordinary symlinks retain the engine's explicit follow policy. */
    win_io_watch_heartbeat(&watch);
    BOOL inspected = DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, NULL, 0, buffer, sizeof(buffer), &read, NULL);
    if (!inspected || read < offsetof(REPARSE_DATA_BUFFER, GenericReparseBuffer.DataBuffer)) {
      if (!inspected) {
        DWORD failure = GetLastError();
        if (failure == ERROR_OPERATION_ABORTED || failure == ERROR_TIMEOUT ||
            failure == ERROR_SEM_TIMEOUT) err = failure;
      }
      unsafe_reparse = "cannot inspect Windows reparse point";
    } else {
      const REPARSE_DATA_BUFFER *data = (const REPARSE_DATA_BUFFER *)buffer;
      if (data->ReparseTag == IO_REPARSE_TAG_SYMLINK &&
          read >= offsetof(REPARSE_DATA_BUFFER, SymbolicLinkReparseBuffer.PathBuffer)) {
        syml = 1;
        size = data->SymbolicLinkReparseBuffer.SubstituteNameLength / 2;
      } else if (data->ReparseTag == IO_REPARSE_TAG_MOUNT_POINT) {
        unsafe_reparse = "refusing to follow Windows junction or volume mount point";
      } else if (IsReparseTagNameSurrogate(data->ReparseTag)) {
        unsafe_reparse = "refusing to follow unsupported Windows reparse point";
      }
    }
  }

stat_done:
  if (h != INVALID_HANDLE_VALUE && !CloseHandle(h) && !err) err = GetLastError();
  err = win_io_watch_result(&watch, err);
  caml_stat_free(wpath);
  caml_acquire_runtime_system();
  if (err) win_storage_error(err, fname, path);

  if (unsafe_reparse) {
    caml_win32_maperr(ERROR_ACCESS_DENIED);
    caml_uerror(unsafe_reparse, path);
  }

  if (do_lstat && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) && !syml) {
    CAMLreturn(win_stat(path, Val_false));
  }

  if (nt_api_available) {
    uint64_t file_size;
    win_stat_fields_of_all_info(&file_info, &ino, &kind, &mode, &nlink,
                                &file_size, &atime, &mtime, &ctime);
    if (!syml) {
      size = file_size;
    }
  } else {
    // Apparently, we cannot trust the inode number to be stable when
    // nFileIndexHigh is 0.
    if (info.nFileIndexHigh == 0) info.nFileIndexLow = 0;
    /* The ocaml code truncates inode numbers to 31 bits.  We hash the
       low and high parts in order to lose as little information as
       possible. */
    ino = MAKEDWORDLONG(info.nFileIndexLow,info.nFileIndexHigh)+155825701*((DWORDLONG)info.nFileIndexHigh);

    kind = info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? 1: 0;

    mode = 0000444;
    if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
      mode |= 0000111;
    if (!(info.dwFileAttributes & FILE_ATTRIBUTE_READONLY))
      mode |= 0000222;

    nlink = info.nNumberOfLinks;
    if (!syml) {
      size = MAKEDWORDLONG(info.nFileSizeLow,info.nFileSizeHigh);
    }
    atime = (double) FILETIME_TO_TIME(info.ftLastAccessTime);
    mtime = (double) FILETIME_TO_TIME(info.ftLastWriteTime);
    ctime = (double) FILETIME_TO_TIME(info.ftCreationTime);
  }

  if (syml) {
    kind = 4;
    mode |= 0000111 | 0000444;
  }

  CAMLreturn (win_alloc_stats(dev, ino, kind, mode, nlink, size,
                              atime, mtime, ctime));
}

/* What lstat would report for the regular file open as [fd]. None when
   that is unknown, or for a reparse point or directory. The caller then
   has to look at the path. A timeout stops the scan as in win_stat. */
CAMLprim value win_file_stats(value fd)
{
  CAMLparam1(fd);
  CAMLlocal1(stats);
  HANDLE h = Handle_val(fd);
  IO_STATUS_BLOCK io_status;
  FILE_ALL_INFORMATION info;
  DWORD err = 0;

  win_init();
  if (!nt_api_available) CAMLreturn(Val_none);

  caml_release_runtime_system();
  win_io_watch_ctx watch;
  win_io_watch_begin(&watch);
  NTSTATUS status = pNtQueryInformationFile(h, &io_status, &info, sizeof info,
                                            FileAllInformation);
  /* Only the name is cut off by a buffer overflow warning. */
  if (NT_ERROR(status)) err = pRtlNtStatusToDosError(status);
  err = win_io_watch_result(&watch, err);
  caml_acquire_runtime_system();

  if (err == ERROR_SEM_TIMEOUT) win_storage_error(err, "fstat", Nothing);
  if (err || (info.BasicInformation.FileAttributes &
              (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
    CAMLreturn(Val_none);

  uintnat ino, kind, mode, nlink;
  uint64_t size;
  double atime, mtime, ctime;
  win_stat_fields_of_all_info(&info, &ino, &kind, &mode, &nlink, &size,
                              &atime, &mtime, &ctime);
  stats = win_alloc_stats(0, ino, kind, mode, nlink, size, atime, mtime, ctime);
  CAMLreturn(caml_alloc_some(stats));
}

/* Convert Unix time to FILETIME exactly as OCaml's Windows [Unix.utimes]
   does (signed, so pre-1970 times convert correctly). */
static void win_unix_time_to_filetime(double t, LARGE_INTEGER *ft)
{
  ft->QuadPart = (LONGLONG)(t * 10000000.0) + 116444736000000000LL;
}

/* Set the modification/access times and the read-only bit of a regular file
   through one handle, then return its stats read through the same handle.
   This replaces [Unix.utimes] + [Unix.chmod] + [lstat], which open the file
   by path three times. [atime]/[mtime] are NaN to leave times unchanged;
   [perm] < 0 leaves the read-only bit unchanged. Returns [None] whenever
   the fast path does not apply (reparse point, times on a directory, NT API
   missing) or fails, except that timeouts stop the job instead of retrying
   the same operation through the portable calls. */
CAMLprim value win_set_times_perm(value path, value v_atime, value v_mtime,
                                  value v_perm)
{
  CAMLparam4(path, v_atime, v_mtime, v_perm);
  CAMLlocal2(res, st);
  double at = Double_val(v_atime), mt = Double_val(v_mtime);
  intnat perm = Long_val(v_perm);
  int set_times = !isnan(at) && !isnan(mt);
  FILE_ALL_INFORMATION file_info;
  IO_STATUS_BLOCK io_status;
  FILE_BASIC_INFO basic;
  NTSTATUS nt_status;
  BOOL ok = FALSE;
  HANDLE h;

  win_init();
  if (!nt_api_available || (!set_times && perm < 0)) CAMLreturn(Val_none);

  wchar_t *wpath = caml_stat_strdup_to_utf16(String_val(path));
  caml_release_runtime_system();

  win_io_watch_ctx watch;
  win_io_watch_begin(&watch);
  DWORD err = ERROR_SUCCESS;
  /* Do not follow reparse points: callers compare against [lstat]. Plain
     files are the same either way; anything else takes the fallback. */
  h = CreateFileW(wpath, FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
                  FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE,
                  NULL, OPEN_EXISTING,
                  FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                  NULL);
  if (h == INVALID_HANDLE_VALUE) {
    err = GetLastError();
  } else {
    win_io_watch_heartbeat(&watch);
    /* Directories only for permission changes: [Unix.utimes] does not open
       directories, so times on them keep the portable path. */
    if (!GetFileInformationByHandleEx(h, FileBasicInfo, &basic, sizeof(basic))) {
      err = GetLastError();
    } else if (!(basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
               && !(set_times && (basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY))) {
      /* Zero fields in FILE_BASIC_INFO mean "leave unchanged". */
      basic.CreationTime.QuadPart = 0;
      basic.ChangeTime.QuadPart = 0;
      if (set_times) {
        if (at == 0.0 && mt == 0.0) {
          /* Same special case as [Unix.utimes]: both zero means now. */
          FILETIME now;
          GetSystemTimeAsFileTime(&now);
          basic.LastWriteTime.LowPart = now.dwLowDateTime;
          basic.LastWriteTime.HighPart = now.dwHighDateTime;
          basic.LastAccessTime = basic.LastWriteTime;
        } else {
          win_unix_time_to_filetime(at, &basic.LastAccessTime);
          win_unix_time_to_filetime(mt, &basic.LastWriteTime);
        }
      } else {
        basic.LastAccessTime.QuadPart = 0;
        basic.LastWriteTime.QuadPart = 0;
      }
      if (perm >= 0) {
        /* Same rule as the CRT [_wchmod] behind [Unix.chmod]: only the
           owner-write bit matters, mapped to FILE_ATTRIBUTE_READONLY. */
        if (perm & 0200)
          basic.FileAttributes &= ~FILE_ATTRIBUTE_READONLY;
        else
          basic.FileAttributes |= FILE_ATTRIBUTE_READONLY;
        if (basic.FileAttributes == 0)
          basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
      } else {
        basic.FileAttributes = 0;
      }
      win_io_watch_heartbeat(&watch);
      if (SetFileInformationByHandle(h, FileBasicInfo, &basic, sizeof(basic))) {
        win_io_watch_heartbeat(&watch);
        nt_status = pNtQueryInformationFile(h, &io_status, &file_info,
                                            sizeof file_info,
                                            FileAllInformation);
        /* Buffer overflow (a warning status code) is expected here. */
        ok = !NT_ERROR(nt_status);
        if (!ok) err = pRtlNtStatusToDosError(nt_status);
      } else err = GetLastError();
    }
    if (!CloseHandle(h) && !err) err = GetLastError();
  }

  err = win_io_watch_result(&watch, err);
  caml_stat_free(wpath);
  caml_acquire_runtime_system();

  if (err == ERROR_SEM_TIMEOUT || err == ERROR_TIMEOUT)
    win_storage_error(err, "setting file metadata", path);
  if (!ok) CAMLreturn(Val_none);

  uintnat ino, kind, mode, nlink;
  uint64_t size;
  double atime, mtime, ctime;
  win_stat_fields_of_all_info(&file_info, &ino, &kind, &mode, &nlink, &size,
                              &atime, &mtime, &ctime);
  st = win_alloc_stats(0, ino, kind, mode, nlink, size, atime, mtime, ctime);
  res = caml_alloc_some(st);
  CAMLreturn(res);
}

/****/

static value win_hasconsole_gui_msg(DWORD h, const char *s)
{
  const char *u = "This is a GUI-only executable. Text console output "
                  "is not supported. To get text output, use the "
                  "executable intended for it (usually called unison.exe "
                  "or unison-text.exe) or redirect the output.";

  if (!GetFileType((HANDLE) GetStdHandle(h))) {
    MessageBoxA(NULL, strcmp(s, "") != 0 ? s : u, "Information", MB_OK);
    return Val_false;
  } else {
    return Val_true;
  }
}

CAMLprim value win_hasconsole_gui_stdout(value s)
{
  CAMLparam1(s);
  CAMLreturn(win_hasconsole_gui_msg(STD_OUTPUT_HANDLE, String_val(s)));
}

CAMLprim value win_hasconsole_gui_stderr(value s)
{
  CAMLparam1(s);
  CAMLreturn(win_hasconsole_gui_msg(STD_ERROR_HANDLE, String_val(s)));
}

CAMLprim value win_init_console(value unit)
{
  CAMLparam0();
  CAMLlocal2(ret, tmp);
  HANDLE in, out, err, in_orig, out_orig, err_orig;
  FILE *ign;

  ret = caml_alloc_tuple(3);
  Store_field(ret, 0, Val_int(0));
  Store_field(ret, 1, Val_int(0));
  Store_field(ret, 2, Val_int(0));

  in_orig = (HANDLE) GetStdHandle(STD_INPUT_HANDLE);
  out_orig = (HANDLE) GetStdHandle(STD_OUTPUT_HANDLE);
  err_orig = (HANDLE) GetStdHandle(STD_ERROR_HANDLE);

  /* What is going on here... Due to what is arguably a bug in Windows, when
   * stdout and stderr share the same fd/handle inherited by the process, only
   * stdout is closed and cleared for GUI applications without console at
   * process startup. This situation is not something that usually happens in
   * Windows. It seems to happen only when an application is started by a
   * Cygwin/MSYS2 shell (maybe further depending on in which context the shell
   * itself is running). It may also happen when the parent process has marked
   * the handle as not inheritable and then still instructs the child process
   * to use this handle, which is clearly a bug in the parent.
   *
   * This is what happens when stdout and stderr share the same handle.
   *
   * For GUI applications without console (and without redirections) Windows
   * closes and clears stdin, stdout and stderr handles at startup. Since
   * stdout is closed first, stderr has become invalid and since it's invalid,
   * Windows does not close and clear stderr. The handle still set as stderr
   * value (remember, it is now actually closed and free for kernel to reuse)
   * is then later given by kernel to whatever happens to require a new handle.
   *
   * The application has now started and has no idea that something's wrong.
   * AllocConsole() sees that stderr already has a handle set and does not set
   * a new handle for stderr (as it should for a newly allocated console).
   *
   * Now, when trying to use stderr in any way (writing to it, or doing
   * dup/dup2), it may fail in unexpected ways or even cause corruption because
   * the handle is invalid or it could have been reused for anything. In any
   * case, it will likely lead to a crash.
   *
   * It's not possible to detect this situation completely reliably because by
   * the time the application code runs, stdout has already been cleared and
   * the stderr handle could have been reused for anything and our checks could
   * be returning valid values (so it becomes indistinguishable from a
   * redirected stderr). The only way we can detect if something like this is
   * happening, is to check if stdout is cleared but stderr is not and stderr
   * is invalid. Interestingly, at least newer versions of CRT (don't know
   * about UCRT) get this right and correctly report both stdout and stderr as
   * not set. We can leverage this to make the check that much more reliable.
   *
   * We only do this check for stderr because we don't otherwise expect to have
   * invalid std handles which are not NULL. */
  if (err_orig && !out_orig
      && ((!GetFileType(err_orig) && (ERROR_INVALID_HANDLE == GetLastError()))
          || (_fileno(stderr) == -2))) {
    SetStdHandle(STD_ERROR_HANDLE, NULL);
    err_orig = NULL;
  }

  if (!GetFileType(out_orig) || !GetFileType(err_orig)) {
    AllocConsole();
    /* There's nothing we can do about an error, so we're not going to check.
     * Already having a console returns an error, which we want to ignore. */
    if (GetStdHandle(STD_ERROR_HANDLE) == NULL) {
      MessageBoxW(NULL, L"Unable to open a console where debugging output "
                         "will be sent. The program will most likely crash "
                         "when trying to produce debugging output.\n\n"
                         "If the problem persists then remove any \"debug\" "
                         "preferences from the profile, use the text UI or "
                         "redirect standard output and error.",
                  L"Error", MB_OK | MB_ICONWARNING);
    }

    /* Windows C runtime fds for stdin, stdout, stderr are not restored
     * automatically. */
    if (_fileno(stdin) < 0) freopen_s(&ign, "CONIN$", "r", stdin);
    if (_fileno(stdout) < 0) freopen_s(&ign, "CONOUT$", "w", stdout);
    if (_fileno(stderr) < 0) freopen_s(&ign, "CONOUT$", "w", stderr);

    /* AllocConsole() is supposed to init these handles. */
    in = (HANDLE) GetStdHandle(STD_INPUT_HANDLE);
    out = (HANDLE) GetStdHandle(STD_OUTPUT_HANDLE);
    err = (HANDLE) GetStdHandle(STD_ERROR_HANDLE);

    /* Return only handles that are not already redirected by user. */
    if (!GetFileType(in_orig) && (in != in_orig)) {
      CAMLlocal1(hval);
      hval = caml_win32_alloc_handle(in);
      tmp = caml_alloc_small(1, 0);
      Field(tmp, 0) = hval;
      Store_field(ret, 0, tmp);
    }
    if (!GetFileType(out_orig) && (out != out_orig)) {
      CAMLlocal1(hval);
      hval = caml_win32_alloc_handle(out);
      tmp = caml_alloc_small(1, 0);
      Field(tmp, 0) = hval;
      Store_field(ret, 1, tmp);
    }
    if (!GetFileType(err_orig) && (err != err_orig)) {
      CAMLlocal1(hval);
      hval = caml_win32_alloc_handle(err);
      tmp = caml_alloc_small(1, 0);
      Field(tmp, 0) = hval;
      Store_field(ret, 2, tmp);
    }
  }

  CAMLreturn(ret);
}

static HANDLE conin = INVALID_HANDLE_VALUE;

static void init_conin ()
{
  if (conin == INVALID_HANDLE_VALUE) {
    conin = CreateFile ("CONIN$", GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                        OPEN_EXISTING, 0, 0);
    if (conin == INVALID_HANDLE_VALUE) {
      caml_win32_maperr(GetLastError());
      caml_uerror("init_conin", Nothing);
    }
  }
}

CAMLprim value win_get_console_mode (value unit)
{
  CAMLparam0();
  DWORD mode;
  BOOL res;

  init_conin ();

  res = GetConsoleMode (conin, &mode);
  if (res == 0) {
    caml_win32_maperr(GetLastError());
    caml_uerror("get_console_mode", Nothing);
  }

  CAMLreturn(Val_int(mode));
}

CAMLprim value win_set_console_mode (value mode)
{
  CAMLparam1(mode);
  BOOL res;

  init_conin ();

  res = SetConsoleMode (conin, Int_val(mode));
  if (res == 0) {
    caml_win32_maperr(GetLastError());
    caml_uerror("set_console_mode", Nothing);
  }
  CAMLreturn(Val_unit);
}

CAMLprim value win_get_console_output_cp (value unit) {
  CAMLparam0();
  CAMLreturn(Val_int(GetConsoleOutputCP()));
}

CAMLprim value win_set_console_output_cp (value cp) {
  CAMLparam1(cp);
  BOOL res;
  res = SetConsoleOutputCP (Int_val (cp));
  if (res == 0) {
    caml_win32_maperr(GetLastError());
    caml_uerror("set_console_cp", Nothing);
  }
  CAMLreturn(Val_unit);
}

CAMLprim value win_vt_capable(value fd)
{
  CAMLparam1(fd);
  DWORD mode;

  if (Handle_val(fd) == INVALID_HANDLE_VALUE) {
    CAMLreturn(Val_false);
  }

  if (!GetConsoleMode(Handle_val(fd), &mode)) {
    CAMLreturn(Val_false);
  }

  CAMLreturn(Val_bool((mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0));
}

CAMLprim value win_long_path_name(value path)
{
  CAMLparam1(path);
  wchar_t *wpath = caml_stat_strdup_to_utf16(String_val(path));
  wchar_t *lbuf = (wchar_t *)malloc(32768 * sizeof(wchar_t));
  if (lbuf == NULL) {
    caml_stat_free(wpath);
    caml_raise_out_of_memory();
  }
  lbuf[0] = L'\0';
  caml_release_runtime_system();
  win_io_watch_ctx watch;
  win_io_watch_begin(&watch);
  DWORD res = GetLongPathNameW(wpath, lbuf, 32768);
  DWORD err = win_io_watch_result(&watch, res ? ERROR_SUCCESS : GetLastError());
  caml_stat_free(wpath);
  caml_acquire_runtime_system();
  if (err == ERROR_SEM_TIMEOUT || err == ERROR_TIMEOUT) {
    free(lbuf);
    win_storage_error(err, "reading long path", path);
  }

  value ret = (res == 0 || res > 32767) ? path : caml_copy_string_of_utf16(lbuf);
  free(lbuf);
  CAMLreturn(ret);
}
#endif /* _WIN32 */

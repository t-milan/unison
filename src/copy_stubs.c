/* Unison file synchronizer: src/copy_stubs.c */
/* Copyright 2021-2025, Tõivo Leedjärv

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifdef _WIN32

/* Minimum Windows API needed for getting the definition of
 * struct DUPLICATE_EXTENTS_DATA with MinGW headers under MSYS2.
 * As of 2025-11, MSYS2 by default targets Windows 7, which is
 * not sufficient in this case. */
#define WINVER 0x0603
#define _WIN32_WINNT 0x0603  /* Windows 8.1 */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#endif /* _WIN32 */


#include <caml/custom.h>
#include <caml/memory.h>
#include <caml/threads.h>
#include <caml/unixsupport.h>
#include <caml/version.h>

#include "vendor/blake3/blake3.h"
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#if OCAML_VERSION_MAJOR < 5
#define caml_unix_error unix_error
#define caml_uerror uerror
#define caml_win32_maperr win32_maperr
#endif


#include <errno.h>


/* ----------------------------------------------- */
/* Clone a file given source and destination paths */
/* It must fully complete or fully fail.

   The function must not raise any exceptions.

   Return true for success and false for failure
   or if the operation is not supported.           */

#if defined(__APPLE__)


#include <AvailabilityMacros.h>

#if defined(MAC_OS_X_VERSION_10_12)
#include <string.h>
#include <sys/attr.h>
#include <sys/clonefile.h>

CAMLprim value unison_clone_path(value src, value dst)
{
  CAMLparam2(src, dst);
  char *srcn, *dstn;
  int status;

  srcn = strdup(String_val(src));
  dstn = strdup(String_val(dst));
  if (srcn == NULL || dstn == NULL) {
    free(srcn);
    free(dstn);
    CAMLreturn(Val_false);
  }
  caml_release_runtime_system();
  status = clonefile(srcn, dstn, CLONE_NOFOLLOW | CLONE_NOOWNERCOPY);
  free(srcn);
  free(dstn);
  caml_acquire_runtime_system();

  /* Don't raise an exception, just return false in case of errors */
  CAMLreturn(Val_bool(status == 0));
}
#else /* MAC_OS_X_VERSION_10_12 */
CAMLprim value unison_clone_path(value src, value dst)
{
  CAMLparam2(src, dst);
  CAMLreturn(Val_false);
}
#endif /* MAC_OS_X_VERSION_10_12 */


#else /* defined(__APPLE__) */


CAMLprim value unison_clone_path(value src, value dst)
{
  CAMLparam2(src, dst);
  CAMLreturn(Val_false);
}

/* Regarding Windows API: The CopyFile function in Windows API can do file
 * clones under right conditions. Nevertheless, we can't use that function
 * since it is not possible to explicitly request cloning (it is possible to
 * check whether block cloning is supported (see [unison_copy_file]) but it is
 * not a guarantee that the CopyFile function will actually result in a
 * cloning operation) and the function will fall back to a normal copy, which
 * we do not want in this case (even though performance-wise it would be more
 * like sendfile). */

#endif /* defined(__APPLE__) */


/* ----------------------------------------------- */
/* Clone a file given input and output fd          */
/* It must fully complete or fully fail.

   The function must not raise any exceptions.

   Return true for success and false for failure
   or if the operation is not supported.           */

#if defined(__linux__) || defined(__linux)


#include <sys/ioctl.h>

#if !defined(FICLONE) && defined(_IOW)
#define FICLONE _IOW(0x94, 9, int)
#endif

CAMLprim value unison_clone_file(value vin_fd, value vout_fd)
{
  CAMLparam2(vin_fd, vout_fd);
  int in_fd = Int_val(vin_fd);
  int out_fd = Int_val(vout_fd);

#ifdef FICLONE
  caml_release_runtime_system();
  int status = ioctl(out_fd, FICLONE, in_fd);
  caml_acquire_runtime_system();

  /* Don't raise an exception, just return false in case of errors */
  CAMLreturn(Val_bool(status == 0));
#else /* defined(FICLONE) */
  CAMLreturn(Val_false);
#endif
}


#else /* defined(__linux__) */


CAMLprim value unison_clone_file(value in_fd, value out_fd)
{
  CAMLparam2(in_fd, out_fd);
  CAMLreturn(Val_false);
}


#endif /* defined(__linux__) */


/* --------------------------------------------------------- */
/* Copy, or possibly clone, a file given input and output fd */
/* If operation is not supported by the OS or the filesystem
   then file offsets must not have been changed at failure.
   Output file offset must be changed on success.

   The function must return the number of bytes copied.

   On any error, raise a Unix exception based on errno.
   Raise ENOSYS if the operation is not supported.           */

#if defined(__linux__) || defined(__linux)


#include <unistd.h>
#include <sys/syscall.h>
#include <sys/sendfile.h>

CAMLprim value unison_copy_file(value vin_fd, value vout_fd, value vin_offs, value vlen)
{
  CAMLparam4(vin_fd, vout_fd, vin_offs, vlen);
  int in_fd = Int_val(vin_fd);
  int out_fd = Int_val(vout_fd);
  off_t off_i = Int64_val(vin_offs);
  size_t len = Long_val(vlen);
  ssize_t ret;

  caml_release_runtime_system();
#ifdef __NR_copy_file_range
  /* First, try copy_file_range() */
  /* Using off_i prevents changing in_fd file offset */
  ret = syscall(__NR_copy_file_range, in_fd, &off_i, out_fd, NULL, len, 0);
  if (ret == -1 && (errno == ENOSYS || errno == EBADF || errno == EXDEV))
#endif /* defined(__NR_copy_file_range) */
  {
    /* Second, try sendfile(); this one changes out_fd file offset */
    ret = sendfile(out_fd, in_fd, &off_i, len);
  }
  caml_acquire_runtime_system();
  if (ret == -1) caml_uerror("copy_file", Nothing);

  CAMLreturn(Val_long(ret));
}


#elif defined(__FreeBSD__)

#include <sys/param.h>
#include <sys/types.h>
#include <unistd.h>

CAMLprim value unison_copy_file(value vin_fd, value vout_fd, value vin_offs, value vlen)
{
  CAMLparam4(vin_fd, vout_fd, vin_offs, vlen);
#if __FreeBSD_version >= 1300037
  int in_fd = Int_val(vin_fd);
  int out_fd = Int_val(vout_fd);
  off_t off_i = Int64_val(vin_offs);
  size_t len = Long_val(vlen);
  ssize_t ret;

  caml_release_runtime_system();
  /* Using off_i prevents changing in_fd file offset */
  ret = copy_file_range(in_fd, &off_i, out_fd, NULL, len, 0);
  caml_acquire_runtime_system();
  if (ret == -1) caml_uerror("copy_file", Nothing);

  CAMLreturn(Val_long(ret));
#else /* __FreeBSD_version >= 1300037 */
  caml_unix_error(ENOSYS, "copy_file", Nothing);
  CAMLreturn(Val_long(0));
#endif /* __FreeBSD_version >= 1300037 */
}


#elif defined(__sun) || defined(sun)


#include <sys/sendfile.h>

CAMLprim value unison_copy_file(value vin_fd, value vout_fd, value vin_offs, value vlen)
{
  CAMLparam4(vin_fd, vout_fd, vin_offs, vlen);
  int in_fd = Int_val(vin_fd);
  int out_fd = Int_val(vout_fd);
  off_t off_orig;
  off_t off = off_orig = Int64_val(vin_offs);
  size_t len = Long_val(vlen);
  ssize_t ret;

  caml_release_runtime_system();
  /* This one changes out_fd file offset */
  ret = sendfile(out_fd, in_fd, &off, len);
  caml_acquire_runtime_system();
  if (ret == -1) {
    if (off > off_orig) {
      ret = off - off_orig;
    } else {
      caml_uerror("copy_file", Nothing);
    }
  }

  CAMLreturn(Val_long(ret));
}


#elif defined(_WIN32)


#include <windows.h>
#include <winioctl.h>
#include "win_storage.h"
#include "win_io_watchdog.h"

#if defined(__MINGW32__)

/* FIXME: As of January 2025, mingw has does not include type definitions for
 * FSCTL_GET_INTEGRITY_INFORMATION_BUFFER and DUPLICATE_EXTENTS_DATA (but does
 * include the definitions of FSCTL constants). If you get a compilation error
 * about "type redefinition" or similar, just remove the typedefs below. */

#ifndef FILE_SUPPORTS_BLOCK_REFCOUNTING
#define FILE_SUPPORTS_BLOCK_REFCOUNTING 0x08000000
#endif

#ifndef FSCTL_GET_INTEGRITY_INFORMATION
#define FSCTL_GET_INTEGRITY_INFORMATION 0x9027c
#endif

typedef struct _FSCTL_GET_INTEGRITY_INFORMATION_BUFFER {
  WORD  ChecksumAlgorithm;
  WORD  Reserved;
  DWORD Flags;
  DWORD ChecksumChunkSizeInBytes;
  DWORD ClusterSizeInBytes;
} FSCTL_GET_INTEGRITY_INFORMATION_BUFFER;

#ifndef FSCTL_DUPLICATE_EXTENTS_TO_FILE
#define FSCTL_DUPLICATE_EXTENTS_TO_FILE 0x98344
#endif

#if !defined(__MINGW64_VERSION_MAJOR) || __MINGW64_VERSION_MAJOR < 13

/* This typedef is included in mingw since version 13.0.0 */
typedef struct _DUPLICATE_EXTENTS_DATA {
  HANDLE        FileHandle;
  LARGE_INTEGER SourceFileOffset;
  LARGE_INTEGER TargetFileOffset;
  LARGE_INTEGER ByteCount;
} DUPLICATE_EXTENTS_DATA;

#endif /* __MINGW64_VERSION_MAJOR < 13 */

#endif /* defined(__MINGW32__) */

/* Keep this operation synchronous with respect to the staging handle.
   A timed-out clone must finish unwinding before anything can reuse it. */
static DWORD copy_extents(HANDLE hin, HANDLE hout, LONGLONG offset, LONGLONG req_len,
                          win_io_watch_ctx *watch)
{
  HANDLE handles[] = {hout, hin};
  for (int i = 0; i < 2; ++i) {
    DWORD flags = 0;
    if (!GetVolumeInformationByHandleW(handles[i], NULL, 0, NULL, NULL, &flags, NULL, 0)) {
      DWORD err = GetLastError();
      if (err == ERROR_OPERATION_ABORTED || err == ERROR_SEM_TIMEOUT || err == ERROR_TIMEOUT)
        return err;
      return ERROR_NOT_SUPPORTED;
    }
    if (!(flags & FILE_SUPPORTS_BLOCK_REFCOUNTING)) return ERROR_NOT_SUPPORTED;
    win_io_watch_heartbeat(watch);
  }

  /* INTEGRITY_INFORMATION contains information about fs cluster size. We make
   * the assumption that both the source and destination have the same cluster
   * size (From MSDN: The source and destination files must be on the same ReFS
   * volume.). */
  FSCTL_GET_INTEGRITY_INFORMATION_BUFFER intgrty;
  if (!DeviceIoControl(hin, FSCTL_GET_INTEGRITY_INFORMATION,
        NULL, 0, &intgrty, sizeof(intgrty), NULL, NULL)) {
    return GetLastError();
  }

  DUPLICATE_EXTENTS_DATA dupl;
  dupl.FileHandle = hin;
  dupl.SourceFileOffset.QuadPart = offset;
  if (!SetFilePointerEx(hout, (LARGE_INTEGER){0}, &dupl.TargetFileOffset,
        FILE_CURRENT)) {
    return GetLastError();
  }

  /* From MSDN: The source and destination regions must begin and end at
   * a cluster boundary. */
  DWORD cs = intgrty.ClusterSizeInBytes;
  if (cs == 0 || req_len <= 0
      || (dupl.SourceFileOffset.QuadPart % cs != 0)
      || (dupl.TargetFileOffset.QuadPart % cs != 0)) {
    /* FSCTL_DUPLICATE_EXTENTS_TO_FILE would fail anyway if this didn't hold,
     * but this way we can bail out earlier. */
    return ERROR_INVALID_PARAMETER;
  }
  dupl.ByteCount.QuadPart = ((req_len + cs - 1) / cs) * cs;

  /* From MSDN: If the source file is sparse, the destination file must also be
   * sparse. */
  FILE_BASIC_INFO src, dst;
  if (!GetFileInformationByHandleEx(hin, FileBasicInfo, &src, sizeof(src)) ||
      !GetFileInformationByHandleEx(hout, FileBasicInfo, &dst, sizeof(dst)))
    return GetLastError();
  BOOL in_is_sparse = (src.FileAttributes & FILE_ATTRIBUTE_SPARSE_FILE) != 0;
  BOOL out_is_sparse = (dst.FileAttributes & FILE_ATTRIBUTE_SPARSE_FILE) != 0;
  win_io_watch_heartbeat(watch);
  /* Based on the wording in MSDN, it is ok if the destination file is sparse
   * and the source is not, the opposite is not. */
  if (in_is_sparse && !out_is_sparse) {
    FILE_SET_SPARSE_BUFFER sparse = {TRUE};
    if (!DeviceIoControl(hout, FSCTL_SET_SPARSE, &sparse, sizeof(sparse), NULL, 0, NULL, NULL))
      return GetLastError();
  }

  /* From MSDN: The destination region must not extend past the end of file. */
  LARGE_INTEGER newTargetLen;
  newTargetLen.QuadPart = dupl.TargetFileOffset.QuadPart + req_len;
  FILE_STANDARD_INFO fi;
  if (!GetFileInformationByHandleEx(hout, FileStandardInfo, &fi, sizeof(fi))) {
    return GetLastError();
  }
  if (fi.EndOfFile.QuadPart < newTargetLen.QuadPart) {
    /* We want to avoid allocating on disk when extending the file. Make the
     * destination file temporarily sparse, if it's not already. */
    if (!out_is_sparse && !in_is_sparse) {
      FILE_SET_SPARSE_BUFFER sparse = {TRUE};
      if (!DeviceIoControl(hout, FSCTL_SET_SPARSE, &sparse, sizeof(sparse), NULL, 0, NULL, NULL))
        return GetLastError();
    }
    FILE_END_OF_FILE_INFO eofi;
    eofi.EndOfFile = newTargetLen;
    if (!SetFileInformationByHandle(hout, FileEndOfFileInfo, &eofi, sizeof(eofi))) {
      return GetLastError();
    }
    /* The destination file was set to sparse when extending it; revert the
     * sparse status. */
    if (!out_is_sparse && !in_is_sparse) {
      FILE_SET_SPARSE_BUFFER sparse = {FALSE};
      if (!DeviceIoControl(hout, FSCTL_SET_SPARSE, &sparse, sizeof(sparse), NULL, 0, NULL, NULL))
        return GetLastError();
    }
  }

  win_io_watch_heartbeat(watch);
  if (!DeviceIoControl(hout, FSCTL_DUPLICATE_EXTENTS_TO_FILE,
                       &dupl, sizeof(dupl), NULL, 0, NULL, NULL))
    return GetLastError();
  /* The clone does not advance the destination file offset. */
  LARGE_INTEGER copied;
  copied.QuadPart = req_len;
  if (!SetFilePointerEx(hout, copied, NULL, FILE_CURRENT)) return GetLastError();
  return ERROR_SUCCESS;
}

CAMLprim value unison_copy_file(value in_fd, value out_fd, value in_offs, value len)
{
  CAMLparam4(in_fd, out_fd, in_offs, len);
  HANDLE hin = Handle_val(in_fd), hout = Handle_val(out_fd);
  LONGLONG offset = Int64_val(in_offs), requested = Long_val(len);
  caml_release_runtime_system();
  win_io_watch_ctx watch;
  win_io_watch_begin(&watch);
  DWORD err = copy_extents(hin, hout, offset, requested, &watch);
  err = win_io_watch_result(&watch, err);
  caml_acquire_runtime_system();
  if (err == ERROR_NOT_SUPPORTED) caml_unix_error(ENOSYS, "copy_file", Nothing);
  if (err) win_storage_error(err, "copy_file", Nothing);
  CAMLreturn(len);
}

#else /* defined(__linux__) || defined(__FreeBSD__) || defined(__sun) || defined(_WIN32) */


CAMLprim value unison_copy_file(value in_fd, value out_fd, value in_offs, value len)
{
  CAMLparam4(in_fd, out_fd, in_offs, len);
  caml_unix_error(ENOSYS, "copy_file", Nothing);
  CAMLreturn(Val_long(0));
}


#endif /* defined(__linux__) || defined(__FreeBSD__) || defined (__sun) || defined(_WIN32) */

/* ------------------------------------------------------------------------- */
/* Single-pass C file copy + BLAKE3 hashing (Phase 4.2)                      */
/* ------------------------------------------------------------------------- */

CAMLprim value unison_preallocate_fd(value v_fd, value v_len)
{
  CAMLparam2(v_fd, v_len);
#ifdef _WIN32
  int64_t len = Int64_val(v_len);
  if (len >= 65536) {
    HANDLE hout = Handle_val(v_fd);
    FILE_ALLOCATION_INFO fai;
    fai.AllocationSize.QuadPart = len;
    caml_release_runtime_system();
    /* Unsupported preallocation is fine. A timeout is a storage failure. */
    win_io_watch_ctx watch;
    win_io_watch_begin(&watch);
    BOOL ok = SetFileInformationByHandle(hout, FileAllocationInfo, &fai, sizeof(fai));
    DWORD err = win_io_watch_result(&watch, ok ? ERROR_SUCCESS : GetLastError());
    caml_acquire_runtime_system();
    if (err == ERROR_SEM_TIMEOUT || err == ERROR_TIMEOUT)
      win_storage_error(err, "preallocating file", Nothing);
  }
#endif
  CAMLreturn(Val_unit);
}

/* Copy up to [v_len] bytes from [v_in_fd] to [v_out_fd] while feeding every
 * byte into BLAKE3 hasher [v_b3_state], releasing the OCaml runtime lock.
 * Returns the actual number of bytes copied (< v_len only on EOF). */
CAMLprim value unison_copy_and_hash_chunk(value v_in_fd, value v_out_fd,
                                          value v_b3_state, value v_len)
{
  CAMLparam4(v_in_fd, v_out_fd, v_b3_state, v_len);
  intnat req_len = Long_val(v_len);
  if (req_len <= 0) {
    CAMLreturn(Val_long(0));
  }

  /* Copy hasher state off the OCaml heap before releasing the runtime lock
     so OCaml 5 multicore GC can move the custom block safely. */
  blake3_hasher h = *(blake3_hasher *)Data_custom_val(v_b3_state);

#ifdef _WIN32
  HANDLE hin = Handle_val(v_in_fd);
  HANDLE hout = Handle_val(v_out_fd);
  DWORD io_err = 0;
#else
  int in_fd = Int_val(v_in_fd);
  int out_fd = Int_val(v_out_fd);
  int io_err = 0;
#endif

  uint8_t stack_buf[65536];
  uint8_t *heap_buf = NULL;
  uint8_t *buf = stack_buf;
  size_t buf_sz = sizeof(stack_buf);

  if ((size_t)req_len > sizeof(stack_buf)) {
    heap_buf = (uint8_t *)malloc(262144);
    if (heap_buf != NULL) {
      buf = heap_buf;
      buf_sz = 262144;
    }
  }

  size_t rem = (size_t)req_len;
  size_t total = 0;

  caml_release_runtime_system();

#ifdef _WIN32
  win_io_watch_ctx watch;
  win_io_watch_begin(&watch);
#endif
  while (rem > 0) {
    size_t want = rem < buf_sz ? rem : buf_sz;
#ifdef _WIN32
    DWORD nread = 0;
    if (!ReadFile(hin, buf, (DWORD)want, &nread, NULL)) {
      DWORD e = GetLastError();
      if (e == ERROR_BROKEN_PIPE) {
        nread = 0;
      } else {
        io_err = e;
        break;
      }
    }
    if (nread == 0) break;
    win_io_watch_heartbeat(&watch);

    blake3_hasher_update(&h, buf, (size_t)nread);

    DWORD off = 0;
    while (off < nread) {
      DWORD nwritten = 0;
      if (!WriteFile(hout, buf + off, nread - off, &nwritten, NULL)) {
        io_err = GetLastError();
        break;
      }
      if (nwritten == 0) {
        io_err = ERROR_WRITE_FAULT;
        break;
      }
      off += nwritten;
      win_io_watch_heartbeat(&watch);
    }
    if (io_err != 0) break;
    total += (size_t)nread;
    rem -= (size_t)nread;
#else
    ssize_t nread;
    do {
      nread = read(in_fd, buf, want);
    } while (nread < 0 && errno == EINTR);
    if (nread < 0) {
      io_err = errno;
      break;
    }
    if (nread == 0) break;

    blake3_hasher_update(&h, buf, (size_t)nread);

    size_t off = 0;
    while (off < (size_t)nread) {
      ssize_t nwritten;
      do {
        nwritten = write(out_fd, buf + off, (size_t)nread - off);
      } while (nwritten < 0 && errno == EINTR);
      if (nwritten < 0) {
        io_err = errno;
        break;
      }
      if (nwritten == 0) {
        io_err = EIO;
        break;
      }
      off += (size_t)nwritten;
    }
    if (io_err != 0) break;
    total += (size_t)nread;
    rem -= (size_t)nread;
#endif
  }

#ifdef _WIN32
  int timed_out = win_io_watch_end(&watch);
#endif
  caml_acquire_runtime_system();

  if (heap_buf != NULL) {
    free(heap_buf);
  }

  if (io_err != 0) {
#ifdef _WIN32
    /* Preserve the storage timeout so a failed staged copy cannot be
       followed by an install or a pending deletion. */
    if (timed_out && io_err == ERROR_OPERATION_ABORTED)
      caml_unix_error(-ERROR_SEM_TIMEOUT, "copy_and_hash_chunk", Nothing);
    win_storage_error(io_err, "copy_and_hash_chunk", Nothing);
#else
    caml_unix_error(io_err, "copy_and_hash_chunk", Nothing);
#endif
  }

  *(blake3_hasher *)Data_custom_val(v_b3_state) = h;
  CAMLreturn(Val_long((intnat)total));
}

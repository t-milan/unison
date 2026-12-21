/* Unison file synchronizer: src/os_durability_stubs.c
   Cross-platform fsync (file & directory) and non-blocking advisory file locks. */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include <caml/mlvalues.h>
#include <caml/memory.h>
#include <caml/fail.h>
#include <caml/unixsupport.h>
#include <caml/signals.h>
#include <caml/threads.h>
#include <caml/version.h>
#if OCAML_VERSION < 41300
#define CAML_INTERNALS
#endif
#include <caml/osdeps.h>
#include "win_storage.h"
#include "win_io_watchdog.h"

#if OCAML_VERSION_MAJOR < 5
#define caml_uerror uerror
#define caml_win32_maperr win32_maperr
#endif

CAMLprim value unison_fsync_fd(value fd_val)
{
  CAMLparam1(fd_val);
#ifdef _WIN32
  HANDLE h = Handle_val(fd_val);
  BOOL ok;
  DWORD err = 0;

  caml_release_runtime_system();
  win_io_watch_ctx watch;
  win_io_watch_begin(&watch);
  ok = FlushFileBuffers(h);
  if (!ok) err = GetLastError();
  err = win_io_watch_result(&watch, err);
  caml_acquire_runtime_system();

  if (!ok && err != ERROR_INVALID_FUNCTION && err != ERROR_ACCESS_DENIED) {
    win_storage_error(err, "FlushFileBuffers", Nothing);
  }
#else
  int fd = Int_val(fd_val);
  int rc;
  int err = 0;

  caml_release_runtime_system();
  do {
    rc = fsync(fd);
  } while (rc == -1 && errno == EINTR);
  if (rc == -1) err = errno;
  caml_acquire_runtime_system();

  if (rc == -1 && err != EINVAL && err != EROFS && err != ENOTSUP) {
    errno = err;
    caml_uerror("fsync", Nothing);
  }
#endif
  CAMLreturn(Val_unit);
}

CAMLprim value unison_fsync_dir(value path_val)
{
  CAMLparam1(path_val);
#ifdef _WIN32
  /* On Windows/NTFS, FlushFileBuffers on a directory handle requires elevated
     backup/write privileges; file-level FlushFileBuffers + MoveFileExW
     provides journaled durability for normal users. */
  (void)path_val;
#else
  char *path = caml_stat_strdup(String_val(path_val));
  int fd;

  caml_release_runtime_system();
  fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd >= 0) {
    int rc;
    do {
      rc = fsync(fd);
    } while (rc == -1 && errno == EINTR);
    (void)rc;
    close(fd);
  }
  caml_acquire_runtime_system();
  caml_stat_free(path);
#endif
  CAMLreturn(Val_unit);
}

/* Acquire a non-blocking exclusive advisory lock on an open file descriptor.
   Returns Val_true if acquired, Val_false if already locked by another handle/process.
   The OS kernel automatically releases the lock if the process crashes or exits. */
CAMLprim value unison_try_lock_fd(value fd_val)
{
  CAMLparam1(fd_val);
#ifdef _WIN32
  HANDLE h = Handle_val(fd_val);
  OVERLAPPED ov;
  BOOL ok;
  DWORD err = 0;

  ZeroMemory(&ov, sizeof(ov));
  ok = LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                  0, MAXDWORD, MAXDWORD, &ov);
  if (ok) {
    CAMLreturn(Val_true);
  }
  err = GetLastError();
  if (err == ERROR_LOCK_VIOLATION || err == ERROR_IO_PENDING) {
    CAMLreturn(Val_false);
  }
  caml_win32_maperr(err);
  caml_uerror("LockFileEx", Nothing);
#else
  int fd = Int_val(fd_val);
  int rc;

  do {
    rc = flock(fd, LOCK_EX | LOCK_NB);
  } while (rc == -1 && errno == EINTR);
  if (rc == 0) {
    CAMLreturn(Val_true);
  }
  if (errno == EWOULDBLOCK || errno == EAGAIN) {
    CAMLreturn(Val_false);
  }
  caml_uerror("flock", Nothing);
#endif
}

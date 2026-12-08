/* Unison file synchronizer: src/ipc_stubs.c */
/* Non-blocking stdin readiness check for cooperative IPC abort polling. */

#define CAML_NAME_SPACE
#include <caml/mlvalues.h>
#include <caml/memory.h>
#include <caml/unixsupport.h>

#ifdef _WIN32
#include <windows.h>

CAMLprim value unison_fd_has_data(value v_fd)
{
  CAMLparam1(v_fd);
  HANDLE h = Handle_val(v_fd);
  DWORD type = GetFileType(h);
  if (type == FILE_TYPE_PIPE) {
    DWORD avail = 0;
    if (PeekNamedPipe(h, NULL, 0, NULL, &avail, NULL)) {
      CAMLreturn(Val_bool(avail > 0));
    }
    DWORD err = GetLastError();
    if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED) {
      CAMLreturn(Val_bool(1));
    }
    CAMLreturn(Val_bool(0));
  } else if (type == FILE_TYPE_DISK) {
    CAMLreturn(Val_bool(1));
  } else {
    DWORD wait = WaitForSingleObject(h, 0);
    CAMLreturn(Val_bool(wait == WAIT_OBJECT_0));
  }
}
#else
#include <sys/select.h>
#include <unistd.h>

CAMLprim value unison_fd_has_data(value v_fd)
{
  CAMLparam1(v_fd);
  int fd = Int_val(v_fd);
  if (fd < 0 || fd >= FD_SETSIZE) {
    CAMLreturn(Val_bool(0));
  }
  fd_set rfds;
  FD_ZERO(&rfds);
  FD_SET(fd, &rfds);
  struct timeval tv;
  tv.tv_sec = 0;
  tv.tv_usec = 0;
  int r = select(fd + 1, &rfds, NULL, NULL, &tv);
  CAMLreturn(Val_bool(r > 0 && FD_ISSET(fd, &rfds)));
}
#endif

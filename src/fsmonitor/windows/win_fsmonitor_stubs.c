/* Unison file synchronizer: src/fsmonitor/windows/win_fsmonitor_stubs.c
 * Dedicated Win32 directory-watching stubs for unison-fsmonitor.
 */

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif

#include <winsock2.h>
#include <windows.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#define CAML_NAME_SPACE
#include <caml/mlvalues.h>
#include <caml/memory.h>
#include <caml/alloc.h>
#include <caml/fail.h>
#include <caml/unixsupport.h>
#include <caml/threads.h>
#include <caml/osdeps.h>

static const int notify_filter_flags[8] = {
  FILE_NOTIFY_CHANGE_FILE_NAME,
  FILE_NOTIFY_CHANGE_DIR_NAME,
  FILE_NOTIFY_CHANGE_ATTRIBUTES,
  FILE_NOTIFY_CHANGE_SIZE,
  FILE_NOTIFY_CHANGE_LAST_WRITE,
  FILE_NOTIFY_CHANGE_LAST_ACCESS,
  FILE_NOTIFY_CHANGE_CREATION,
  FILE_NOTIFY_CHANGE_SECURITY
};

#define READDIR_BUF_SIZE 65536

CAMLprim value win_open_directory(value path) {
  CAMLparam1(path);
  HANDLE h;
  wchar_t *wpath = caml_stat_strdup_to_utf16(String_val(path));

  h = CreateFileW(wpath,
                  FILE_LIST_DIRECTORY,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                  NULL,
                  OPEN_EXISTING,
                  FILE_FLAG_BACKUP_SEMANTICS,
                  NULL);
  caml_stat_free(wpath);
  if (h == INVALID_HANDLE_VALUE) {
    caml_win32_maperr(GetLastError());
    caml_uerror("open", path);
  }
  CAMLreturn(caml_win32_alloc_handle(h));
}

CAMLprim value win_cancel_directory(value fd_val) {
  CAMLparam1(fd_val);
  HANDLE h = Handle_val(fd_val);
  CancelIoEx(h, NULL);
  CAMLreturn(Val_unit);
}

CAMLprim value win_readdirectorychanges_blocking(
    value fd_val, value recursive_val, value flags_val) {
  CAMLparam3(fd_val, recursive_val, flags_val);
  CAMLlocal4(lst, tmp, elt, filename);

  HANDLE h = Handle_val(fd_val);
  BOOL recursive = Bool_val(recursive_val) ? TRUE : FALSE;
  DWORD notify_filter = (DWORD)caml_convert_flag_list(flags_val, notify_filter_flags);
  char *buf = (char *)malloc(READDIR_BUF_SIZE);
  if (buf == NULL) {
    caml_raise_out_of_memory();
  }

  DWORD bytes_returned = 0;
  caml_enter_blocking_section();
  BOOL ok = ReadDirectoryChangesW(
      h, buf, READDIR_BUF_SIZE, recursive, notify_filter,
      &bytes_returned, NULL, NULL);
  DWORD err = ok ? 0 : GetLastError();
  caml_leave_blocking_section();

  if (!ok) {
    free(buf);
    caml_win32_maperr(err);
    caml_uerror("ReadDirectoryChangesW", Nothing);
  }

  size_t limit = (bytes_returned <= READDIR_BUF_SIZE) ? (size_t)bytes_returned : 0;
  size_t offset = 0;
  size_t min_entry = offsetof(FILE_NOTIFY_INFORMATION, FileName);

  lst = Val_emptylist;
  while (offset + min_entry <= limit) {
    FILE_NOTIFY_INFORMATION *entry = (FILE_NOTIFY_INFORMATION *)(buf + offset);
    if (entry->FileNameLength > limit - offset - min_entry) {
      break;
    }
    if (entry->Action >= 1 && entry->Action <= 5) {
      size_t nbytes = (size_t)entry->FileNameLength;
      wchar_t *namebuf = (wchar_t *)calloc(nbytes + sizeof(wchar_t), 1);
      if (namebuf == NULL) {
        free(buf);
        caml_raise_out_of_memory();
      }
      if (nbytes > 0) {
        memcpy(namebuf, entry->FileName, nbytes);
      }
      filename = caml_copy_string_of_utf16(namebuf);
      free(namebuf);
      elt = caml_alloc_small(2, 0);
      Field(elt, 0) = filename;
      Field(elt, 1) = Val_long(entry->Action - 1);
      tmp = caml_alloc_small(2, Tag_cons);
      Field(tmp, 0) = elt;
      Field(tmp, 1) = lst;
      lst = tmp;
    }
    if (entry->NextEntryOffset == 0) break;
    if (entry->NextEntryOffset > limit - offset) break;
    offset += entry->NextEntryOffset;
  }

  free(buf);
  CAMLreturn(lst);
}

#endif /* _WIN32 */

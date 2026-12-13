#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <winternl.h>
#include <caml/mlvalues.h>
#include <caml/alloc.h>
#include <caml/memory.h>
#include <caml/threads.h>
#include <caml/unixsupport.h>
#include <caml/osdeps.h>
#include "win_storage.h"

/* Create and pin a NEW directory in one request. CreateDirectory followed
   by CreateFile leaves a gap for a substituted directory or junction.
   The handle denies writes and delete/rename of the directory itself. */
typedef NTSTATUS (NTAPI *create_fn)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES,
    PIO_STATUS_BLOCK, PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
typedef ULONG (NTAPI *error_fn)(NTSTATUS);

CAMLprim value win_create_stage(value path)
{
  CAMLparam1(path);
  CAMLlocal1(fd);
  HMODULE dll = GetModuleHandleW(L"ntdll.dll");
  if (!dll) CAMLreturn(Val_none);
  create_fn create = (create_fn)(void *)GetProcAddress(dll, "NtCreateFile");
  error_fn error = (error_fn)(void *)GetProcAddress(dll, "RtlNtStatusToDosError");
  if (!create || !error) CAMLreturn(Val_none);

  WCHAR *p = caml_stat_strdup_to_utf16(String_val(path));
  size_t len = wcslen(p);
  if (len > 32766 || _wcsnicmp(p, L"\\\\?\\UNC\\", 8) != 0) {
    caml_stat_free(p);
    CAMLreturn(Val_none);
  }
  p[1] = L'?'; /* Win32 extended UNC to native \??\UNC\ */
  UNICODE_STRING name = {(USHORT)(2 * len), (USHORT)(2 * len + 2), p};
  OBJECT_ATTRIBUTES attrs;
  InitializeObjectAttributes(&attrs, &name, OBJ_CASE_INSENSITIVE, NULL, NULL);
  IO_STATUS_BLOCK io;
  HANDLE h;
  caml_release_runtime_system();
  NTSTATUS status = create(&h, DELETE | SYNCHRONIZE | FILE_LIST_DIRECTORY,
      &attrs, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_CREATE,
      FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT,
      NULL, 0);
  caml_stat_free(p);
  caml_acquire_runtime_system();
  if (status < 0) {
    DWORD code = error(status);
    /* Prior staging entries and servers that disallow creating folders
       take the ordinary file staging path. Preserve storage failures. */
    switch (code) {
      case ERROR_ALREADY_EXISTS: case ERROR_FILE_EXISTS: case ERROR_ACCESS_DENIED:
      case ERROR_NOT_SUPPORTED: case ERROR_INVALID_PARAMETER:
        CAMLreturn(Val_none);
      default: win_storage_error(code, "creating staging directory", path);
    }
  }
  fd = caml_win32_alloc_handle(h);
  CAMLreturn(caml_alloc_some(fd));
}

/* Only remove the empty directory we created, never a path replacement. */
CAMLprim value win_remove_stage(value fd)
{
  CAMLparam1(fd);
  HANDLE h = Handle_val(fd);
  FILE_DISPOSITION_INFO info = {TRUE};
  caml_release_runtime_system();
  DWORD err = SetFileInformationByHandle(h, FileDispositionInfo, &info, sizeof(info))
              ? ERROR_SUCCESS : GetLastError();
  caml_acquire_runtime_system();
  if (err != ERROR_SUCCESS)
    win_storage_error(err, "removing staging directory", Nothing);
  CAMLreturn(Val_unit);
}
#endif

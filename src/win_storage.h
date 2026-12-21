#ifndef UNISON_WIN_STORAGE_H
#define UNISON_WIN_STORAGE_H
#ifdef _WIN32
/* OCaml may map a lost share or drive to ENOENT and media errors to
   EACCES. Preserve those codes for Util.fatalStorageError. Actual missing
   files and ordinary permission errors retain the standard mapping. */
static inline void win_storage_error(DWORD err, const char *operation, value path)
{
  switch (err) {
    case ERROR_TIMEOUT:
    case ERROR_SEM_TIMEOUT:
      caml_unix_error(-(int)ERROR_SEM_TIMEOUT, operation, path);
    case ERROR_INVALID_DRIVE:
    case ERROR_BAD_UNIT:
    case ERROR_NOT_READY:
    case ERROR_CRC:
    case ERROR_WRITE_FAULT:
    case ERROR_READ_FAULT:
    case ERROR_BAD_NETPATH:
    case ERROR_BAD_NET_NAME:
      caml_unix_error(-(int)err, operation, path);
    default:
      caml_win32_maperr(err);
      caml_uerror(operation, path);
  }
}
#endif
#endif

/* OCaml bindings and file I/O for the vendored BLAKE3 C library. */

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#else
#include <unistd.h>
#include <errno.h>
#endif

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include <caml/mlvalues.h>
#include <caml/memory.h>
#include <caml/alloc.h>
#include <caml/custom.h>
#include <caml/fail.h>
#include <caml/callback.h>
#include <caml/osdeps.h>
#include <caml/threads.h>
#include <caml/unixsupport.h>

#include "vendor/blake3/blake3.h"
#include "win_storage.h"
#include "win_io_watchdog.h"

#ifdef _WIN32
static void raise_io_timeout(void) {
    const value *exn = caml_named_value("unison_blake3_io_timeout");
    if (exn != NULL) {
        caml_raise_constant(*exn);
    }
    caml_failwith("I/O timed out");
}
#endif

/* ---------------- OCaml C Stubs ---------------- */

static struct custom_operations b3_hasher_ops = {
    "unison.blake3.hasher",
    custom_finalize_default,
    custom_compare_default,
    custom_hash_default,
    custom_serialize_default,
    custom_deserialize_default,
    custom_compare_ext_default,
    custom_fixed_length_default
};

#define B3_hasher_val(v) ((blake3_hasher *)Data_custom_val(v))

static void check_bounds(value v_buf, intnat ofs, intnat len) {
    intnat total = (intnat)caml_string_length(v_buf);
    if (ofs < 0 || len < 0 || ofs > total || len > total - ofs) {
        caml_invalid_argument("Blake3: index out of bounds");
    }
}

CAMLprim value unison_blake3_create(value v_unit) {
    CAMLparam1(v_unit);
    CAMLlocal1(v_st);
    v_st = caml_alloc_custom(&b3_hasher_ops, sizeof(blake3_hasher), 0, 1);
    blake3_hasher_init(B3_hasher_val(v_st));
    CAMLreturn(v_st);
}

CAMLprim value unison_blake3_update(value v_st, value v_buf, value v_ofs, value v_len) {
    CAMLparam4(v_st, v_buf, v_ofs, v_len);
    intnat ofs = Long_val(v_ofs);
    intnat len = Long_val(v_len);
    check_bounds(v_buf, ofs, len);
    if (len > 0) {
        blake3_hasher_update(B3_hasher_val(v_st),
                                (const uint8_t *)Bytes_val(v_buf) + ofs,
                                (size_t)len);
    }
    CAMLreturn(Val_unit);
}

CAMLprim value unison_blake3_update_int64(value v_st, value v_val) {
    CAMLparam2(v_st, v_val);
    uint64_t x = (uint64_t)Int64_val(v_val);
    uint8_t buf[8];
    buf[0] = (uint8_t)(x & 0xFFu);
    buf[1] = (uint8_t)((x >> 8) & 0xFFu);
    buf[2] = (uint8_t)((x >> 16) & 0xFFu);
    buf[3] = (uint8_t)((x >> 24) & 0xFFu);
    buf[4] = (uint8_t)((x >> 32) & 0xFFu);
    buf[5] = (uint8_t)((x >> 40) & 0xFFu);
    buf[6] = (uint8_t)((x >> 48) & 0xFFu);
    buf[7] = (uint8_t)((x >> 56) & 0xFFu);
    blake3_hasher_update(B3_hasher_val(v_st), buf, 8);
    CAMLreturn(Val_unit);
}

CAMLprim value unison_blake3_finalize(value v_st) {
    CAMLparam1(v_st);
    CAMLlocal1(v_out);
    uint8_t digest[BLAKE3_OUT_LEN];
    blake3_hasher_finalize(B3_hasher_val(v_st), digest, BLAKE3_OUT_LEN);
    v_out = caml_alloc_string(BLAKE3_OUT_LEN);
    memcpy(Bytes_val(v_out), digest, BLAKE3_OUT_LEN);
    CAMLreturn(v_out);
}

CAMLprim value unison_blake3_hash(value v_buf, value v_ofs, value v_len) {
    CAMLparam3(v_buf, v_ofs, v_len);
    CAMLlocal1(v_out);
    intnat ofs = Long_val(v_ofs);
    intnat len = Long_val(v_len);
    check_bounds(v_buf, ofs, len);
    blake3_hasher h;
    blake3_hasher_init(&h);
    if (len > 0) {
        blake3_hasher_update(&h, (const uint8_t *)Bytes_val(v_buf) + ofs, (size_t)len);
    }
    uint8_t digest[BLAKE3_OUT_LEN];
    blake3_hasher_finalize(&h, digest, BLAKE3_OUT_LEN);
    v_out = caml_alloc_string(BLAKE3_OUT_LEN);
    memcpy(Bytes_val(v_out), digest, BLAKE3_OUT_LEN);
    CAMLreturn(v_out);
}

/* Hash [v_len] bytes directly from OS file descriptor [v_fd] (or until EOF
 * when [v_len < 0]) into a C stack buffer while releasing the OCaml runtime
 * lock. Raises End_of_file on premature EOF when [v_len >= 0], or Unix_error
 * on I/O failure. */
CAMLprim value unison_blake3_fd(value v_fd, value v_len) {
    CAMLparam2(v_fd, v_len);
    CAMLlocal1(v_out);
    int64_t max_len = Int64_val(v_len);
    int bounded = (max_len >= 0);
    int64_t rem = max_len;
    int hit_eof = 0;

#ifdef _WIN32
    HANDLE fh = Handle_val(v_fd);
    DWORD io_err = 0;
#else
    int fd = Int_val(v_fd);
    int io_err = 0;
#endif

    blake3_hasher h;
    blake3_hasher_init(&h);

    /* Read in 64 KiB blocks without a heap allocation. */
    uint8_t buf[65536];

    caml_release_runtime_system();

#ifdef _WIN32
    win_io_watch_ctx watch;
    win_io_watch_begin(&watch);
#endif
    while (!bounded || rem > 0) {
        size_t want = sizeof(buf);
        if (bounded && (int64_t)want > rem) {
            want = (size_t)rem;
        }
#ifdef _WIN32
        DWORD nread = 0;
        BOOL ok = ReadFile(fh, buf, (DWORD)want, &nread, NULL);
        if (!ok) {
            DWORD e = GetLastError();
            if (e == ERROR_BROKEN_PIPE) {
                nread = 0;
            } else {
                io_err = e;
                break;
            }
        }
        if (nread == 0) {
            if (bounded && rem > 0) hit_eof = 1;
            break;
        }
        win_io_watch_heartbeat(&watch);
        blake3_hasher_update(&h, buf, (size_t)nread);
        if (bounded) rem -= (int64_t)nread;
#else
        ssize_t nread;
        do {
            nread = read(fd, buf, want);
        } while (nread < 0 && errno == EINTR);
        if (nread < 0) {
            io_err = errno;
            break;
        }
        if (nread == 0) {
            if (bounded && rem > 0) hit_eof = 1;
            break;
        }
        blake3_hasher_update(&h, buf, (size_t)nread);
        if (bounded) rem -= (int64_t)nread;
#endif
    }

    uint8_t digest[BLAKE3_OUT_LEN];
    if (io_err == 0 && !hit_eof) {
        blake3_hasher_finalize(&h, digest, BLAKE3_OUT_LEN);
    }

#ifdef _WIN32
    int timed_out = win_io_watch_end(&watch);
#endif
    caml_acquire_runtime_system();

#ifdef _WIN32
    if (io_err != 0) {
        if (timed_out && io_err == ERROR_OPERATION_ABORTED) {
            raise_io_timeout();
        }
        win_storage_error(io_err, "blake3_fd", Nothing);
    }
#else
    if (io_err != 0) {
        caml_unix_error(io_err, "blake3_fd", Nothing);
    }
#endif
    if (hit_eof) {
        caml_raise_end_of_file();
    }

    v_out = caml_alloc_string(BLAKE3_OUT_LEN);
    memcpy(Bytes_val(v_out), digest, BLAKE3_OUT_LEN);
    CAMLreturn(v_out);
}

/* Feed up to [v_max_len] bytes from OS file descriptor [v_fd] into hasher
 * [v_st] using a C stack buffer while releasing the OCaml runtime lock.
 * Returns the number of bytes read (< v_max_len implies EOF). */
CAMLprim value unison_blake3_update_fd(value v_st, value v_fd, value v_max_len) {
    CAMLparam3(v_st, v_fd, v_max_len);
    int64_t rem = Int64_val(v_max_len);
    if (rem <= 0) {
        CAMLreturn(caml_copy_int64(0));
    }

#ifdef _WIN32
    HANDLE fh = Handle_val(v_fd);
    DWORD io_err = 0;
#else
    int fd = Int_val(v_fd);
    int io_err = 0;
#endif

    blake3_hasher h = *B3_hasher_val(v_st);
    uint8_t buf[65536];
    int64_t total = 0;

    caml_release_runtime_system();

#ifdef _WIN32
    win_io_watch_ctx watch;
    win_io_watch_begin(&watch);
#endif
    while (rem > 0) {
        size_t want = sizeof(buf);
        if ((int64_t)want > rem) {
            want = (size_t)rem;
        }
#ifdef _WIN32
        DWORD nread = 0;
        BOOL ok = ReadFile(fh, buf, (DWORD)want, &nread, NULL);
        if (!ok) {
            DWORD e = GetLastError();
            if (e == ERROR_BROKEN_PIPE) {
                nread = 0;
            } else {
                io_err = e;
                break;
            }
        }
        if (nread == 0) {
            break;
        }
        win_io_watch_heartbeat(&watch);
        blake3_hasher_update(&h, buf, (size_t)nread);
        total += (int64_t)nread;
        rem -= (int64_t)nread;
#else
        ssize_t nread;
        do {
            nread = read(fd, buf, want);
        } while (nread < 0 && errno == EINTR);
        if (nread < 0) {
            io_err = errno;
            break;
        }
        if (nread == 0) {
            break;
        }
        blake3_hasher_update(&h, buf, (size_t)nread);
        total += (int64_t)nread;
        rem -= (int64_t)nread;
#endif
    }

#ifdef _WIN32
    int timed_out = win_io_watch_end(&watch);
#endif
    caml_acquire_runtime_system();

#ifdef _WIN32
    if (io_err != 0) {
        if (timed_out && io_err == ERROR_OPERATION_ABORTED) {
            raise_io_timeout();
        }
        win_storage_error(io_err, "blake3_update_fd", Nothing);
    }
#else
    if (io_err != 0) {
        caml_unix_error(io_err, "blake3_update_fd", Nothing);
    }
#endif

    *B3_hasher_val(v_st) = h;
    CAMLreturn(caml_copy_int64(total));
}

CAMLprim value unison_blake3_open_readonly(value v_path) {
    CAMLparam1(v_path);
#ifdef _WIN32
    wchar_t *wpath = caml_stat_strdup_to_utf16(String_val(v_path));
    DWORD io_err = 0;
    caml_release_runtime_system();
    win_io_watch_ctx watch;
    win_io_watch_begin(&watch);
    HANDLE h = CreateFileW(wpath, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        io_err = GetLastError();
    }
    int timed_out = win_io_watch_end(&watch);
    caml_stat_free(wpath);
    caml_acquire_runtime_system();

    if (h == INVALID_HANDLE_VALUE) {
        if (timed_out && io_err == ERROR_OPERATION_ABORTED) {
            raise_io_timeout();
        }
        win_storage_error(io_err, "open_readonly", v_path);
    }
    CAMLreturn(caml_win32_alloc_handle(h));
#else
    caml_failwith("unison_blake3_open_readonly is Windows-only");
#endif
}

CAMLprim value unison_blake3_set_io_timeout_ms(value v_ms) {
    CAMLparam1(v_ms);
#ifdef _WIN32
    intnat ms = Long_val(v_ms);
    win_io_watchdog_set_timeout_ms(ms > 0 ? (uint64_t)ms : 0ULL);
#endif
    CAMLreturn(Val_unit);
}

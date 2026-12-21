/* Unison file synchronizer: src/win_io_watchdog.h */
/* Lightweight per-call CancelSynchronousIo stall watchdog for Windows file I/O. */

#ifndef UNISON_WIN_IO_WATCHDOG_H
#define UNISON_WIN_IO_WATCHDOG_H

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>

typedef struct win_io_watch_ctx {
    struct win_io_watch_ctx *prev;
    struct win_io_watch_ctx *next;
    HANDLE thread;
    volatile LONG64 deadline;
    ULONGLONG timeout_ms;
    int active;
    int timed_out;
} win_io_watch_ctx;

/* Default no-progress stall timeout in milliseconds (30 seconds).
   Set to 0 to disable. */
void win_io_watchdog_set_timeout_ms(uint64_t ms);
uint64_t win_io_watchdog_get_timeout_ms(void);

/* Register the current thread's upcoming synchronous I/O call. */
void win_io_watch_begin(win_io_watch_ctx *ctx);

/* Advance the deadline after making forward I/O progress (lock-free). */
static inline void win_io_watch_heartbeat(win_io_watch_ctx *ctx) {
    if (ctx->active) {
        InterlockedExchange64(&ctx->deadline, (LONG64)(GetTickCount64() + ctx->timeout_ms));
    }
}

/* Unregister the current thread's I/O call. Guarantees CancelSynchronousIo
   will not fire after this returns. Returns non-zero if the watchdog fired. */
int win_io_watch_end(win_io_watch_ctx *ctx);

/* Capture GetLastError before calling this. Never mistake a cancelled
   query for missing data or an unsupported optimization. */
static inline DWORD win_io_watch_result(win_io_watch_ctx *ctx, DWORD err) {
    return win_io_watch_end(ctx) && err == ERROR_OPERATION_ABORTED
        ? ERROR_SEM_TIMEOUT : err;
}

#endif /* _WIN32 */
#endif /* UNISON_WIN_IO_WATCHDOG_H */

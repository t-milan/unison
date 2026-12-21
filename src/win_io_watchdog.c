/* Unison file synchronizer: src/win_io_watchdog.c */
/* Lightweight per-call CancelSynchronousIo stall watchdog for Windows file I/O. */

#include "win_io_watchdog.h"

#ifdef _WIN32

#include <stdlib.h>

#define WIN_IO_DEFAULT_TIMEOUT_MS 30000ULL
#define WIN_IO_POLL_INTERVAL_MS   250U

static SRWLOCK g_list_lock = SRWLOCK_INIT;
static win_io_watch_ctx *g_head = NULL;
static INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;
static volatile LONG64 g_timeout_ms = (LONG64)WIN_IO_DEFAULT_TIMEOUT_MS;

static DWORD WINAPI watchdog_thread_proc(LPVOID param) {
    (void)param;
    for (;;) {
        Sleep(WIN_IO_POLL_INTERVAL_MS);
        ULONGLONG now = GetTickCount64();
        AcquireSRWLockExclusive(&g_list_lock);
        for (win_io_watch_ctx *c = g_head; c != NULL; c = c->next) {
            /* A deadline can fall between two syscalls. ERROR_NOT_FOUND
               must not disarm the watch for the next blocking call. */
            ULONGLONG dl = (ULONGLONG)InterlockedCompareExchange64(&c->deadline, 0, 0);
            if (now >= dl && CancelSynchronousIo(c->thread)) {
                c->timed_out = 1;
            }
        }
        ReleaseSRWLockExclusive(&g_list_lock);
    }
    return 0;
}

static BOOL CALLBACK init_watchdog_once(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    const char *env = getenv("UNISON_IO_TIMEOUT_MS");
    if (env && env[0] >= '0' && env[0] <= '9') {
        char *end = NULL;
        unsigned long long v = strtoull(env, &end, 10);
        if (*end == '\0' && v <= INT64_MAX) {
            InterlockedExchange64(&g_timeout_ms, (LONG64)v);
        }
    }
    HANDLE h = CreateThread(NULL, 0, watchdog_thread_proc, NULL, 0, NULL);
    if (h != NULL) {
        CloseHandle(h);
    }
    return TRUE;
}

void win_io_watchdog_set_timeout_ms(uint64_t ms) {
    InitOnceExecuteOnce(&g_init_once, init_watchdog_once, NULL, NULL);
    InterlockedExchange64(&g_timeout_ms, (LONG64)ms);
}

uint64_t win_io_watchdog_get_timeout_ms(void) {
    InitOnceExecuteOnce(&g_init_once, init_watchdog_once, NULL, NULL);
    LONG64 v = InterlockedCompareExchange64(&g_timeout_ms, 0, 0);
    return v > 0 ? (uint64_t)v : 0ULL;
}

void win_io_watch_begin(win_io_watch_ctx *ctx) {
    ctx->prev = NULL;
    ctx->next = NULL;
    ctx->thread = NULL;
    ctx->active = 0;
    ctx->timed_out = 0;
    ctx->timeout_ms = 0;
    ctx->deadline = 0;

    uint64_t t = win_io_watchdog_get_timeout_ms();
    if (t == 0) {
        return;
    }

    HANDLE real_thread = NULL;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(),
                         GetCurrentProcess(), &real_thread,
                         THREAD_TERMINATE, FALSE, 0)) {
        return;
    }

    ctx->thread = real_thread;
    ctx->timeout_ms = (ULONGLONG)t;
    ctx->deadline = (LONG64)(GetTickCount64() + ctx->timeout_ms);
    ctx->active = 1;

    AcquireSRWLockExclusive(&g_list_lock);
    ctx->next = g_head;
    if (g_head != NULL) {
        g_head->prev = ctx;
    }
    g_head = ctx;
    ReleaseSRWLockExclusive(&g_list_lock);
}

int win_io_watch_end(win_io_watch_ctx *ctx) {
    if (!ctx->active) {
        return 0;
    }
    AcquireSRWLockExclusive(&g_list_lock);
    if (ctx->prev != NULL) {
        ctx->prev->next = ctx->next;
    } else if (g_head == ctx) {
        g_head = ctx->next;
    }
    if (ctx->next != NULL) {
        ctx->next->prev = ctx->prev;
    }
    ctx->prev = NULL;
    ctx->next = NULL;
    int timed_out = ctx->timed_out;
    ctx->active = 0;
    ReleaseSRWLockExclusive(&g_list_lock);

    if (ctx->thread != NULL) {
        CloseHandle(ctx->thread);
        ctx->thread = NULL;
    }
    return timed_out;
}

#else
/* Non-Windows platforms: empty translation unit. */
typedef int unison_win_io_watchdog_unused;
#endif

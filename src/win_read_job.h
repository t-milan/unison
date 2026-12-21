#ifndef UNISON_WIN_READ_JOB_H
#define UNISON_WIN_READ_JOB_H
#ifdef _WIN32
#include <windows.h>
#include <stdint.h>
#include <caml/mlvalues.h>

/* Only for read-only calls. No pointers into the caller's stack, OCaml
   heap or session: a blocked driver may outlive the caller. */
typedef struct win_read_job {
    volatile LONG refs;
    volatile LONG abandoned;
    volatile LONG64 last_progress;
    HANDLE done;
    BOOL optional;
    void (*run)(struct win_read_job *);
    void (*destroy)(struct win_read_job *);
} win_read_job;

/* The caller supplies a zeroed, heap-allocated job and owns one reference
   after return. An exception from poll releases that reference too. */
DWORD win_read_wait(win_read_job *job, uint64_t timeout_ms, value poll);
void win_read_release(win_read_job *job);

static inline BOOL win_read_progress(win_read_job *job) {
    InterlockedExchange64(&job->last_progress, (LONG64)GetTickCount64());
    return !InterlockedCompareExchange(&job->abandoned, 0, 0);
}
#endif
#endif

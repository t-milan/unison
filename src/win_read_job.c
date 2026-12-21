#ifdef _WIN32
#include "win_read_job.h"
#include <caml/memory.h>
#include <caml/callback.h>
#include <caml/fail.h>
#include <caml/threads.h>

/* Retrying an unplugged device must not queue unlimited blocked work. */
static volatile LONG outstanding;
static volatile LONG probing;
#define MAX_READ_JOBS 8

void win_read_release(win_read_job *job) {
    if (InterlockedDecrement(&job->refs) == 0) {
        if (job->done) CloseHandle(job->done);
        job->destroy(job);
    }
}

static void release_slot(win_read_job *job) {
    InterlockedDecrement(&outstanding);
    if (job->optional) InterlockedExchange(&probing, 0);
}

static DWORD WINAPI run_job(void *arg) {
    win_read_job *job = arg;
    if (!InterlockedCompareExchange(&job->abandoned, 0, 0))
        job->run(job);
    release_slot(job);
    SetEvent(job->done);
    win_read_release(job);
    return 0;
}

DWORD win_read_wait(win_read_job *job, uint64_t timeout_ms, value poll) {
    CAMLparam1(poll);
    job->refs = 1;
    job->done = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!job->done) CAMLreturnT(DWORD, GetLastError());
    /* A stuck performance hint must not take another slot on every scan. */
    if (job->optional && InterlockedCompareExchange(&probing, 1, 0))
        CAMLreturnT(DWORD, ERROR_BUSY);
    if (InterlockedIncrement(&outstanding) > MAX_READ_JOBS) {
        release_slot(job);
        CAMLreturnT(DWORD, ERROR_SEM_TIMEOUT);
    }
    job->refs++;
    win_read_progress(job);
    if (!QueueUserWorkItem(run_job, job, WT_EXECUTELONGFUNCTION)) {
        DWORD err = GetLastError();
        release_slot(job);
        win_read_release(job);
        CAMLreturnT(DWORD, err);
    }
    for (;;) {
        DWORD interval = 100;
        if (timeout_ms) {
            ULONGLONG last = InterlockedCompareExchange64(&job->last_progress, 0, 0);
            ULONGLONG elapsed = GetTickCount64() - last;
            if (elapsed >= timeout_ms) {
                if (WaitForSingleObject(job->done, 0) == WAIT_OBJECT_0)
                    CAMLreturnT(DWORD, ERROR_SUCCESS);
                if ((ULONGLONG)InterlockedCompareExchange64(&job->last_progress, 0, 0) != last)
                    continue;
                InterlockedExchange(&job->abandoned, 1);
                CAMLreturnT(DWORD, ERROR_SEM_TIMEOUT);
            }
            if (timeout_ms - elapsed < interval) interval = (DWORD)(timeout_ms - elapsed);
        }
        caml_release_runtime_system();
        DWORD result = WaitForSingleObject(job->done, interval);
        DWORD err = result == WAIT_FAILED ? GetLastError() : ERROR_SUCCESS;
        caml_acquire_runtime_system();
        if (result == WAIT_OBJECT_0) CAMLreturnT(DWORD, ERROR_SUCCESS);
        if (result != WAIT_TIMEOUT) {
            InterlockedExchange(&job->abandoned, 1);
            CAMLreturnT(DWORD, err);
        }
        value reply = caml_callback_exn(poll, Val_unit);
        if (Is_exception_result(reply)) {
            InterlockedExchange(&job->abandoned, 1);
            win_read_release(job);
            caml_raise(Extract_exception(reply));
        }
    }
}
#endif

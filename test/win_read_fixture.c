/* Only linked into the Windows read test. Simulate a driver that takes
   time to unwind after cancellation, or reports progress between batches. */
#include "win_read_job.h"
#include <caml/memory.h>
#include <caml/fail.h>
#include <stdlib.h>

static volatile LONG held = 1;

static void stall(win_read_job *job) {
    for (int i = 0; i < 500 && InterlockedCompareExchange(&held, 0, 0); i++)
        Sleep(10);
}

static void slow_query(win_read_job *job) {
    for (int i = 0; i < 12; i++) {
        Sleep(50);
        if (!win_read_progress(job)) return;
    }
}

static void dispose(win_read_job *job) { free(job); }

CAMLprim value test_read_job(value slow, value optional, value timeout, value poll) {
    CAMLparam4(slow, optional, timeout, poll);
    win_read_job *job = calloc(1, sizeof(*job));
    if (!job) caml_raise_out_of_memory();
    job->run = Bool_val(slow) ? slow_query : stall;
    job->optional = Bool_val(optional);
    job->destroy = dispose;
    DWORD err = win_read_wait(job, Long_val(timeout), poll);
    win_read_release(job);
    CAMLreturn(Val_int(err));
}

CAMLprim value hold_test_jobs(value hold) {
    InterlockedExchange(&held, Bool_val(hold));
    return Val_unit;
}

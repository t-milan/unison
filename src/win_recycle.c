/* Move files to the Windows Recycle Bin. See docs/adr/0015-recycle-bin.md */
#define CAML_NAME_SPACE
#include <caml/mlvalues.h>
#include <caml/memory.h>
#include <caml/alloc.h>
#include <caml/fail.h>

#ifdef _WIN32
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <stdlib.h>
#include <wchar.h>
#include <caml/osdeps.h>
#include <caml/signals.h>
#include <caml/threads.h>
#include <caml/unixsupport.h>
#include "win_read_job.h"
#include "win_io_watchdog.h"
#include "win_storage.h"

#ifndef FOFX_RECYCLEONDELETE
#define FOFX_RECYCLEONDELETE 0x00080000
#endif
#ifndef FOFX_EARLYFAILURE
#define FOFX_EARLYFAILURE 0x00100000
#endif

/* ---- What a volume's Recycle Bin accepts ---- */

typedef struct {
    win_read_job read;
    wchar_t *path;
    LONG64 limit; /* bytes, or -1 without a usable bin */
} limit_query;

static void destroy_limit(win_read_job *job) {
    free(((limit_query *)job)->path);
    free(job);
}

static BOOL reg_dword(HKEY hive, const wchar_t *key, const wchar_t *name, DWORD *out) {
    DWORD size = sizeof *out;
    return RegGetValueW(hive, key, name, RRF_RT_REG_DWORD, NULL, out, &size) == ERROR_SUCCESS;
}

static void read_limit(win_read_job *job) {
    static const wchar_t policies[] =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer";
    limit_query *q = (limit_query *)job;
    WCHAR mount[MAX_PATH + 1], volume[MAX_PATH + 1], key[2 * MAX_PATH];
    ULARGE_INTEGER total;
    DWORD v;
    /* Windows has no bin on network and removable drives. A SUBST drive
       isn't a volume mount point and fails the last check. */
    if (!GetVolumePathNameW(q->path, mount, MAX_PATH + 1) ||
        GetDriveTypeW(mount) != DRIVE_FIXED ||
        !GetVolumeNameForVolumeMountPointW(mount, volume, MAX_PATH + 1) ||
        !GetDiskFreeSpaceExW(mount, NULL, &total, NULL))
        return;
    if ((reg_dword(HKEY_CURRENT_USER, policies, L"NoRecycleFiles", &v) && v) ||
        (reg_dword(HKEY_LOCAL_MACHINE, policies, L"NoRecycleFiles", &v) && v))
        return;
    /* \\?\Volume{guid}\ */
    wchar_t *open = wcschr(volume, L'{'), *close = open ? wcschr(open, L'}') : NULL;
    if (!close) return;
    close[1] = 0;
    swprintf(key, 2 * MAX_PATH,
             L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\BitBucket\\Volume\\%ls", open);
    if (reg_dword(HKEY_CURRENT_USER, key, L"NukeOnDelete", &v) && v) return;
    const LONG64 gb = 1LL << 30, size = (LONG64)total.QuadPart;
    if (reg_dword(HKEY_CURRENT_USER, policies, L"RecycleBinSize", &v) ||
        reg_dword(HKEY_LOCAL_MACHINE, policies, L"RecycleBinSize", &v))
        q->limit = size / 100 * (v > 100 ? 100 : v);
    else if (reg_dword(HKEY_CURRENT_USER, key, L"MaxCapacity", &v))
        q->limit = (LONG64)v << 20;
    else
        /* Not used yet. Windows then starts with 10% of the first 40 GB
           and 5% of the rest. */
        q->limit = size < 40 * gb ? size / 10 : 4 * gb + (size - 40 * gb) / 20;
}

CAMLprim value win_recycle_limit(value path, value poll) {
    CAMLparam2(path, poll);
    limit_query *q = calloc(1, sizeof *q);
    if (!q) caml_raise_out_of_memory();
    q->read.run = read_limit;
    q->read.destroy = destroy_limit;
    q->limit = -1;
    /* The job may outlive this call, so it can't use the OCaml allocator. */
    wchar_t *w = caml_stat_strdup_to_utf16(String_val(path));
    q->path = _wcsdup(w);
    caml_stat_free(w);
    if (!q->path) { free(q); caml_raise_out_of_memory(); }
    DWORD err = win_read_wait(&q->read, win_io_watchdog_get_timeout_ms(), poll);
    LONG64 limit = err ? -1 : q->limit;
    win_read_release(&q->read);
    CAMLreturn(caml_copy_int64(limit));
}

/* ---- Recycling ---- */

#define RECYCLE_PERMANENT 1  /* Windows would have deleted it for good */
#define RECYCLE_WRONG_ITEM 2 /* The shell resolved the name to something else */
#define RECYCLE_UNKNOWN 3    /* It is gone, but Windows didn't say where */

typedef struct {
    IFileOperationProgressSink sink;
    const wchar_t *path;     /* as the shell reads it */
    const wchar_t *extended; /* literal, with the \\?\ prefix */
    BOOL permanent, wrong;
    HRESULT result;
    wchar_t *recycled;
} recycle_request;

static HRESULT STDMETHODCALLTYPE sink_query(IFileOperationProgressSink *s, REFIID iid, void **out) {
    if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IFileOperationProgressSink)) {
        *out = s;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
/* The request outlives the operation, which is the only holder. */
static ULONG STDMETHODCALLTYPE sink_ref(IFileOperationProgressSink *s) { (void)s; return 1; }

#define UNUSED_CALLBACK(name, ...) \
    static HRESULT STDMETHODCALLTYPE name(__VA_ARGS__) { return S_OK; }
#define SINK IFileOperationProgressSink *s
UNUSED_CALLBACK(sink_none, SINK)
UNUSED_CALLBACK(sink_finish, SINK, HRESULT r)
UNUSED_CALLBACK(sink_pre_rename, SINK, DWORD f, IShellItem *i, LPCWSTR n)
UNUSED_CALLBACK(sink_post_rename, SINK, DWORD f, IShellItem *i, LPCWSTR n, HRESULT r, IShellItem *c)
UNUSED_CALLBACK(sink_pre_move, SINK, DWORD f, IShellItem *i, IShellItem *d, LPCWSTR n)
UNUSED_CALLBACK(sink_post_move, SINK, DWORD f, IShellItem *i, IShellItem *d, LPCWSTR n, HRESULT r, IShellItem *c)
UNUSED_CALLBACK(sink_pre_new, SINK, DWORD f, IShellItem *d, LPCWSTR n)
UNUSED_CALLBACK(sink_post_new, SINK, DWORD f, IShellItem *d, LPCWSTR n, LPCWSTR t, DWORD a, HRESULT r, IShellItem *c)
UNUSED_CALLBACK(sink_progress, SINK, UINT total, UINT done)

static HANDLE open_item(const wchar_t *path) {
    return CreateFileW(path, FILE_READ_ATTRIBUTES,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
}

/* The shell drops a trailing dot or space and would recycle a neighbour. */
static BOOL same_item(const wchar_t *a, const wchar_t *b) {
    BY_HANDLE_FILE_INFORMATION x, y;
    HANDLE ha = open_item(a), hb = open_item(b);
    BOOL same = ha != INVALID_HANDLE_VALUE && hb != INVALID_HANDLE_VALUE &&
                GetFileInformationByHandle(ha, &x) && GetFileInformationByHandle(hb, &y) &&
                x.dwVolumeSerialNumber == y.dwVolumeSerialNumber &&
                x.nFileIndexHigh == y.nFileIndexHigh && x.nFileIndexLow == y.nFileIndexLow;
    if (ha != INVALID_HANDLE_VALUE) CloseHandle(ha);
    if (hb != INVALID_HANDLE_VALUE) CloseHandle(hb);
    return same;
}

static HRESULT STDMETHODCALLTYPE sink_pre_delete(IFileOperationProgressSink *s, DWORD flags, IShellItem *item) {
    recycle_request *q = (recycle_request *)s;
    PWSTR name = NULL;
    if (!(flags & TSF_DELETE_RECYCLE_IF_POSSIBLE)) {
        q->permanent = TRUE;
        return E_ABORT;
    }
    if (FAILED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &name)) || !same_item(name, q->extended))
        q->wrong = TRUE;
    CoTaskMemFree(name);
    return q->wrong ? E_ABORT : S_OK;
}

static HRESULT STDMETHODCALLTYPE sink_post_delete(IFileOperationProgressSink *s, DWORD flags, IShellItem *item,
                                                  HRESULT result, IShellItem *created) {
    recycle_request *q = (recycle_request *)s;
    PWSTR name = NULL;
    q->result = result;
    if (SUCCEEDED(result) && created && !q->recycled &&
        SUCCEEDED(IShellItem_GetDisplayName(created, SIGDN_FILESYSPATH, &name)))
        q->recycled = _wcsdup(name);
    CoTaskMemFree(name);
    return S_OK;
}

static IFileOperationProgressSinkVtbl sink_vtbl = {
    sink_query, sink_ref, sink_ref, sink_none, sink_finish,
    sink_pre_rename, sink_post_rename, sink_pre_move, sink_post_move,
    sink_pre_move, sink_post_move, sink_pre_delete, sink_post_delete,
    sink_pre_new, sink_post_new, sink_progress, sink_none, sink_none, sink_none
};

static HRESULT recycle(recycle_request *q) {
    IFileOperation *op = NULL;
    IShellItem *item = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_FileOperation, NULL, CLSCTX_ALL, &IID_IFileOperation, (void **)&op);
    if (FAILED(hr)) return hr;
    /* FOF_NO_CONNECTED_ELEMENTS: page.htm mustn't take page_files along. */
    hr = IFileOperation_SetOperationFlags(op, FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOERRORUI |
             FOF_NOCONFIRMMKDIR | FOF_ALLOWUNDO | FOF_NO_CONNECTED_ELEMENTS |
             FOFX_RECYCLEONDELETE | FOFX_EARLYFAILURE);
    if (SUCCEEDED(hr))
        hr = SHCreateItemFromParsingName(q->path, NULL, &IID_IShellItem, (void **)&item);
    if (SUCCEEDED(hr)) hr = IFileOperation_DeleteItem(op, item, &q->sink);
    if (SUCCEEDED(hr)) hr = IFileOperation_PerformOperations(op);
    if (SUCCEEDED(hr) && FAILED(q->result)) hr = q->result;
    if (item) IShellItem_Release(item);
    IFileOperation_Release(op);
    if (q->wrong) return RECYCLE_WRONG_ITEM;
    if (q->permanent) return RECYCLE_PERMANENT;
    if (FAILED(hr)) return hr;
    return q->recycled ? S_OK : RECYCLE_UNKNOWN;
}

/* The shell needs an apartment with a message loop. Keep one thread for the
   process, since starting it costs more than a small file. Unlike a read, a
   recycle operation can't be abandoned: the caller waits for its outcome. */
static INIT_ONCE worker_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION worker_lock;
static HANDLE worker_thread, worker_request, worker_done;
static recycle_request *worker_current;
static HRESULT worker_result;

static DWORD WINAPI worker_main(LPVOID unused) {
    HRESULT com = OleInitialize(NULL);
    for (;;) {
        DWORD wait = MsgWaitForMultipleObjects(1, &worker_request, FALSE, INFINITE, QS_ALLINPUT);
        if (wait == WAIT_OBJECT_0) {
            worker_result = FAILED(com) ? com : recycle(worker_current);
            SetEvent(worker_done);
        } else if (wait == WAIT_OBJECT_0 + 1) {
            MSG msg;
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        } else
            return 1;
    }
}

static BOOL CALLBACK start_worker(PINIT_ONCE once, PVOID param, PVOID *context) {
    InitializeCriticalSection(&worker_lock);
    worker_request = CreateEventW(NULL, FALSE, FALSE, NULL);
    worker_done = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (worker_request && worker_done)
        worker_thread = CreateThread(NULL, 0, worker_main, NULL, 0, NULL);
    return TRUE;
}

/* (0, path in the bin), or (code, "") with a RECYCLE_ code or an HRESULT */
CAMLprim value win_recycle(value path, value extended) {
    CAMLparam2(path, extended);
    CAMLlocal2(result, name);
    recycle_request q = {{&sink_vtbl}, NULL, NULL, FALSE, FALSE, S_OK, NULL};
    wchar_t *wpath = caml_stat_strdup_to_utf16(String_val(path));
    wchar_t *wext = caml_stat_strdup_to_utf16(String_val(extended));
    q.path = wpath;
    q.extended = wext;
    HRESULT hr = E_FAIL;
    caml_release_runtime_system();
    InitOnceExecuteOnce(&worker_once, start_worker, NULL, NULL);
    if (worker_thread) {
        EnterCriticalSection(&worker_lock);
        worker_current = &q;
        HANDLE outcome[2] = {worker_done, worker_thread};
        SetEvent(worker_request);
        if (WaitForMultipleObjects(2, outcome, FALSE, INFINITE) == WAIT_OBJECT_0) hr = worker_result;
        LeaveCriticalSection(&worker_lock);
    }
    caml_acquire_runtime_system();
    caml_stat_free(wpath);
    caml_stat_free(wext);
    name = hr == S_OK ? caml_copy_string_of_utf16(q.recycled) : caml_copy_string("");
    free(q.recycled);
    result = caml_alloc_tuple(2);
    Store_field(result, 0, caml_copy_int32(hr));
    Store_field(result, 1, name);
    CAMLreturn(result);
}
#else
CAMLprim value win_recycle_limit(value path, value poll) { return caml_copy_int64(-1); }
CAMLprim value win_recycle(value path, value extended) {
    caml_failwith("The Recycle Bin needs Windows");
}
#endif

# ADR-0009: Replace Vendored 2005 Lwt with Upstream `lwt` + `lwt.unix` and `poll(2)` Engine

- **Status:** Accepted
- **Date:** 2026-12-10
- **Phase:** Phase 3.4a — Core Architectural Modernization (Async I/O)

## Context

Unison carried a ~2005 fork of `Lwt` under `src/lwt/` (~2,000 lines of OCaml + 751 lines of custom Win32 overlapped-I/O C stubs in `lwt_unix_stubs.c`):

- **Windows 64-handle ceiling**: `lwt_unix_stubs.c` waited on sockets using `WaitForMultipleObjectsEx`, hard-capping concurrent waits at `MAXIMUM_WAIT_OBJECTS` (64), and maintained custom named-pipe overlapped I/O + thread-kill hacks.
- **POSIX 1024-FD ceiling**: `src/lwt/generic/lwt_unix_impl.ml` used `Unix.select`, failing with `FD_SETSIZE` errors on high file descriptor numbers.
- **Nested event loops**: Unison relied on re-entrant `Lwt_unix.run` calls from inside Lwt threads (`Remote` server warning/status forwarding, `ClientConn` health checks, `Fswatch` IPC, dead GTK/macOS preconnection helpers, and Linux `watcher.ml`), making it incompatible with modern non-re-entrant event loops.
- **Coupled fsmonitor stubs**: Windows `unison-fsmonitor` directory watching (`ReadDirectoryChangesW`) was entangled with `unison_lib`'s custom overlapped-I/O event loop.

## Decision

Retire the entire vendored `src/lwt/` directory and adopt upstream **`lwt` + `lwt.unix`**:

1. **Upstream `lwt` + `lwt.unix` runtime**:
   - Add `"lwt" {>= "5.7"}` to `unison.opam` and `lwt lwt.unix threads` to `src/dune`.
   - On **Windows**, upstream `lwt.unix` executes blocking pipe/file/stdio operations on its worker thread pool and uses Winsock for sockets, removing the 64-handle `WaitForMultipleObjects` ceiling and eliminating all 751 lines of `lwt_unix_stubs.c`.
   - On **POSIX**, when `libev` (`epoll`/`kqueue`) is not compiled into `lwt`, `src/lwt_util.ml` installs a lightweight `poll(2)`-backed `Lwt_engine.poll_based` engine (`src/lwt_poll_stubs.c`), eliminating `select(2)`'s 1024-FD ceiling with zero extra native dependencies.
   - Keep Unison's small variable-cost concurrency-limiter module (`src/lwt_util.ml/.mli`) updated for upstream `Lwt.wait ()` promise/resolver tuples and `Lwt_util.safe_close_fd`.

2. **Eliminate all nested `Lwt_main.run` calls**:
   - **`Remote`**: Remove dead preconnection API (`openConnectionStart`/`Prompt`/`Reply`/`End`/`Cancel`) and `Terminal.termInput`; make `checkConnection`, `ClientConn.withConncheck`, and `isRootConnected` return `Lwt.t`; dispatch server-to-client `showWarningOnClient` / `forwardMsgToClient` asynchronously via `Lwt.dont_wait` (preserving FIFO wire ordering before RPC responses); fail all pending `receivers` cleanly if `receive` exits; replace polymorphic `=` on `Lwt_unix.file_descr` with physical identity `==`.
   - **`Fswatch`**: Replace nested `Lwt_unix.run` calls with blocking `Unix.write_substring` + a background reader `Thread` + `Mutex`/`Condition`, bridging `Fswatch.wait` to the Lwt loop via `Lwt_unix.make_notification` / `Lwt_unix.send_notification`.
   - **`External`**: Remove dead `readChannelTillEof_lwt`; replace `Lwt_unix.intern_in_channel` / `input_line` with `Lwt_io.of_unix_fd ~close:(fun () -> Lwt.return_unit)` + `Lwt_io.read_line`.
   - **`fsmonitor/inotify`**: Drop nested `Lwt_unix.run (Lwt_unix.yield ())` inside `release_watch`.

3. **Decouple Windows `unison-fsmonitor` into a dedicated stub**:
   - Create `src/fsmonitor/windows/win_fsmonitor_stubs.c` (~135 lines) implementing synchronous `ReadDirectoryChangesW` (releasing the OCaml runtime lock), `CancelIoEx`-based cancellation on `close_dir`, `CreateFileW(FILE_FLAG_BACKUP_SEMANTICS)`, and `GetLongPathNameW`.
   - `src/fsmonitor/windows/lwt_win.ml` runs `readdirectorychanges` on a dedicated `Thread` and wakes Lwt via `Lwt_unix.make_notification ~once:true`.

## Consequences

- **Net deletion of ~1,600+ lines** of 2005 vendored Lwt OCaml + Win32 overlapped-I/O C code (`src/lwt/` completely removed).
- **Zero 64-handle Windows limit and zero 1024-FD POSIX `select` limit**.
- **Clean, non-re-entrant `Lwt_main.run` discipline** across client, server, and filesystem watcher, unblocking Phase 3.4b (eliminating global mutable singletons) and OCaml 5 multicore `Domain` parallelism.

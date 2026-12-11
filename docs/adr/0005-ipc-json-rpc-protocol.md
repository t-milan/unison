# ADR-0005: Line-Delimited JSON-RPC Engine Control Protocol (`unison -ui ipc`)

- **Status**: Accepted
- **Date**: 2026-12-09

## Context

Per [ADR-0003](0003-decoupled-ui-and-veloui.md), the desktop GUI (VeloUI, C++17/SDL3) must run out-of-process and drive the OCaml Unison sync engine over a clean IPC boundary instead of embedding a GUI toolkit into the OCaml runtime.

Requirements for the control protocol:
1. **Zero external OCaml dependencies**: Avoid pulling in third-party opam packages so the OCaml 5.5.2 toolchain stays self-contained.
2. **Framed stdout isolation**: Stray `Printf.printf`, `Util.msg`, or child-process output must never corrupt the protocol stream.
3. **Interactive lifecycle support**: Profile listing/creation, root connection, update detection with live scan progress, reconciliation tree inspection, direction overrides, ignore rules, diffs, big-delete and merge confirmation prompts, live transfer progress, and mid-sync cancellation (`abort`).
4. **Simple C++17 client parsing**: Every message is one UTF-8 JSON object terminated by `\n` (NDJSON).

## Decision

Introduce a new UI mode `unison -ui ipc` (implemented in `src/uiipc.ml` using a strict, zero-dependency RFC 8259 codec in `src/json.ml` and shared `Uicommon.Session` controller).

### Transport & Stream Isolation
- **Framing**: Line-delimited JSON (NDJSON) over binary-mode `stdin` (client → engine) and `stdout` (engine → client), one JSON object per `\n`-terminated line.
- **Stdout isolation**: At startup, `Uiipc` duplicates the original `stdout` descriptor for JSON emission and redirects FD 1 (`stdout`) to `stderr` (`Unix.dup2 Unix.stderr Unix.stdout`). Diagnostic/trace output therefore goes to `stderr` and cannot corrupt JSON frames.

### Message Types
1. **Request** (client → engine):
   ```json
   {"id": 1, "method": "scan", "params": {}}
   ```
2. **Success Response** (engine → client):
   ```json
   {"id": 1, "result": { ... }}
   ```
3. **Error Response** (engine → client):
   ```json
   {"id": 1, "error": {"code": "invalid_params", "message": "..."}}
   ```
   Error codes: `parse_error`, `invalid_request`, `unknown_method`, `invalid_params`, `invalid_state`, `not_found`, `busy`, `transient`, `fatal`.
4. **Event Notification** (engine → client, no `id`):
   ```json
   {"event": "transfer_progress", "data": { ... }}
   ```

### Protocol Version 1 Surface

**Startup event**:
- `ready`: `{protocol_version: 1, unison_version, unison_dir}`

**Methods**:
- `ping` → `{protocol_version, unison_version, unison_dir, state}`
- `list_profiles` → `{profiles: [{name, label, key, roots, pairs, ignore, confirm_big_deletes, confirm_merge, auto}]}`
- `create_profile` `{name, root1, root2, label?}` → `{name, label, key, roots}`
- `save_profile` `{name, pairs: [{left, right}], label?, ignore?, confirm_big_deletes?, confirm_merge?, auto?, overwrite?}` → saved profile metadata
- `delete_profile` `{name}` → `{deleted: true}`
- `open_profile` `{name}` or `{root1, root2}` → `{profile, root1, root2, root1_label, root2_label, is_remote}`
- `open_profile` also accepts an integer `session` (0–7). The first open replaces all previous sessions. Pass `keep_sessions: true` on subsequent opens with unused slots to retain earlier scans and their archive locks.
- `select_session` `{session}` activates a retained scan. Item indices, direction edits, and sync refer to that scan until another session is selected. Empty scans have no pending work.
- `close_profile` closes all sessions → `{closed: true}` (unlocks archives and disconnects remote root if any)
- `scan` `{paths?: string[]}` → locks archives, scans & reconciles; returns `{items, summary, any_equal_updates, dangerous_paths, found_archives}`
- `set_direction` `{indices: int[], direction: "left_to_right" | "right_to_left" | "merge" | "skip" | "revert" | "newer" | "older" | "changed" | "invert"}` → `{items, summary, changed}`
- `ignore` `{index: int, mode: "path" | "name" | "ext"}` → `{pattern, items, summary}`
- `diff` `{index: int}` → `{title, text}`
- `sync` `{confirm_big_deletes?: bool}` → runs two-phase propagation, handles interactive `confirm_big_deletes` and `confirm_merge` via `prompt` events + `prompt_reply` requests, commits & unlocks archives; returns `{transferred, skipped, failed, partial, not_started, aborted, exit_code}`
- `prompt_reply` `{prompt_id: int, accept: bool}` → answers an active `prompt` event
- `abort` → requests cooperative cancellation (`Abort.all ()`); checked via non-blocking stdin poll (`PeekNamedPipe` on Windows, `select` on POSIX) during `sync`
- `quit` → unlocks archives and exits cleanly

**Events**:
- `ready`, `status`, `warning`, `scan_progress`, `transfer_progress`, `item_done`, `prompt`

## Consequences

- **Positive**: Any GUI (VeloUI) or test harness can drive Unison cleanly over pipes with full progress/prompt/abort fidelity and zero OCaml↔C++ FFI coupling.
- **Negative**: Protocol schemas must remain synchronized between `src/uiipc.ml` and the C++ client (mitigated by versioning `protocol_version` and automated integration tests in `test/ipc_tests.ml`).

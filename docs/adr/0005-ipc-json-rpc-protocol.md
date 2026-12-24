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
   Error codes: `parse_error`, `invalid_request`, `unknown_method`, `invalid_params`, `invalid_state`, `not_found`, `busy`, `transient`, `fatal`, `profile_exists`.
4. **Event Notification** (engine → client, no `id`):
   ```json
   {"event": "transfer_progress", "data": { ... }}
   ```

### Protocol Version 2 Surface

**Startup event**:
- `ready`: `{protocol_version: 2, unison_version, unison_dir}`

**Methods**:
- `ping` → `{protocol_version, unison_version, unison_dir, state}`
- `list_profiles` returns profile summaries, including `gui_compatible`. A false or missing flag prevents desktop selection. A true flag with empty `roots` and `pairs` for `default` represents the blank starter profile. The desktop waits for folder selection before comparing. Other compatible profiles have two primary roots. Named CLI profile loading remains available. See [Profiles](../MIGRATION.md#profiles).
- Later version 2 engines add `gui_problems` to each summary, an array of `{reason, line?, setting?}` that is empty for a compatible profile. `reason` is `setting` (unsupported preference), `value` (unsupported value), `line` (anything else on that line, such as `include`), `pair` (incomplete extra pair), `pairs` (more than eight), `roots` (not exactly two) or `file` (unreadable). `line` counts from 1 and is null for the whole file. A client must accept its absence and unknown reasons, and rely on `gui_compatible` for the decision.
- `create_profile` `{name, root1, root2, label?}` → `{name, label, key, roots}`
- `save_profile` accepts a name, one to eight pairs, label, ignore and ignorenot rules, confirmations, auto, sync_times, ignore_archives, open_each_file, parallel_hash, sync_mode, size and time filters, and overwrite. `parallel_hash` is the string `default`, `true` or `false`, matching the `parallelhash` preference. Other values save as `default`, which writes nothing. `list_profiles` and the `save_profile` response report it. A profile with any other `parallelhash` value is not GUI-compatible. Both write methods check existing files for unsupported directives even with overwrite enabled. Without overwrite, a name in use fails with `profile_exists` (`invalid_params` from earlier engines). They then replace via a flushed temporary file.
- Later version 2 engines also save and report `compare_by` and `time_shift`. `compare_by` is `automatic`, `time_size` (written as `matchbytime = true`) or `content` (`fastcheck = false`). `time_shift` is empty or a list such as `1, 4:30` (`timeshift`). Unlike `parallel_hash`, other values are refused with `invalid_params`. If a member is absent, use `automatic` and the empty string. Comparisons receive these settings as preferences in `open_profile`.
- Later version 2 engines also save and report `detect_moves`, a boolean for `moves-experimental`. If it is absent, use false.
- Later version 2 engines also save and report `recycle_bin` and `recycle_folder`, for `recyclebin` and `recyclefolder`. `recycle_bin` is null if the profile doesn't say. The desktop then turns it on. If `recycle_folder` is absent, use the empty string. See [ADR-0015](0015-recycle-bin.md).
- `delete_profile` `{name}` → `{deleted: true}`
- `open_profile` `{name}` or `{root1, root2}` → `{profile, root1, root2, root1_label, root2_label, is_remote}`
- `open_profile` also accepts an integer `session` (0–7). The first open replaces all previous sessions. Pass `keep_sessions: true` on subsequent opens with unused slots to retain earlier scans and their archive locks.
- `select_session` `{session}` activates a retained scan. Item indices, direction edits, and sync refer to that scan until another session is selected. Empty scans have no pending work.
- `close_profile` closes all sessions → `{closed: true}` (unlocks archives and disconnects remote root if any)
- `scan` accepts optional `paths`, `min_size_bytes`, `max_size_bytes` and `min_mtime`. It returns differences, summary, equal items and totals, dangerous paths, archive and abort status. A pending scan retains its archive locks and filters. Empty scans unlock immediately.
- `set_direction` `{indices: int[], direction: "left_to_right" | "right_to_left" | "merge" | "skip" | "revert" | "newer" | "older" | "changed" | "invert"}` → `{items, summary, changed}`
- Later version 2 engines also accept `changed_only: true` in `set_direction`. `items` then holds just the items named in `indices`, each once and in ascending order, including those whose direction stayed the same. `summary` still covers the whole scan. Replace the listed items by `index` and keep the others. That also works with earlier engines, which ignore the parameter and return every item. An index out of range now changes nothing.
- `ignore` accepts an item index or path and a mode (`path`, `name` or `ext`). It returns the pattern, persistence flag, remaining items, summary and equal items. Excluding the last difference releases the locks.
- Later version 2 engines accept `list_folder` `{index, side: "root1" | "root2", path?, offset?, limit?}` → `{entries, total}`. It lists one level of a folder in an item, in the engine's name order. `path` is inside the item, and empty or absent for the item itself. `limit` is 1–10,000 and defaults to 1,000. `total` counts the entries of that level. An entry has `name`, `type`, `size_bytes`, `item_count`, `mtime` and `status` (`created`, `modified` or `props_changed`), without empty members. `item_count` includes the entry and everything below it. The answer comes from the retained scan and not from the disk, and directions make no difference to it. Anything that isn't a folder on that side fails with `invalid_params`, and without a scan the method fails with `invalid_state`. Earlier engines answer `unknown_method`. See [ADR-0016](0016-large-deletion-review.md).
- Later version 2 engines accept `count_excluded` `{folders: [{index, side}], timeout_ms?}` → `{folders: [{count, complete}]}`, in the same order. `count` is how many files and folders are on disk in that side of the item, but left out of its `item_count` because the profile excludes them. The time limit covers all folders, 0–30,000 ms with a default of 2,000. If it runs out, a folder can't be read or the side is remote, `complete` is false. Requests that arrive meanwhile wait. It changes nothing on disk. Errors are as for `list_folder`.
- `diff` `{index: int}` → `{title, text}`
- `sync` `{confirm_big_deletes?: bool}` → runs two-phase propagation, handles interactive `confirm_big_deletes` and `confirm_merge` via `prompt` events + `prompt_reply` requests, commits & unlocks archives; returns `{transferred, skipped, failed, partial, not_started, aborted, exit_code}`
- `prompt_reply` `{prompt_id: int, accept: bool}` → answers an active `prompt` event
- `abort` requests cooperative cancellation by polling stdin. On Windows the engine polls while waiting for directory listings, directory identity, case sensitivity or SSD detection during `open_profile`, `scan` and `sync`. During Sync this sets a flag for the next safe stopping point. Sync also polls before transfers, during transfer progress and large fingerprint rechecks, and before deletions. Rechecks can emit the existing `status` event without adding to byte counts. Other blocking system calls can delay polling.
- `pause` and `resume` → `{paused: bool}`. Accepted only while `sync` runs; otherwise `unknown_method`, and `busy` while a prompt awaits its reply. The reply confirms the request. The engine stops at the next progress report or before the next action, with no file I/O outstanding, and then sends `sync_paused`. While paused it keeps the archive locks, answers `abort`, `pause` and `resume`, and refuses other requests with `busy`. The checks before a file is installed run after its copy, so they see changes made during the pause. A closed stdin aborts. Each `sync` starts unpaused.
- `quit` → unlocks archives and exits cleanly

**Events**:
- `ready`, `status`, `warning`, `scan_progress`, `transfer_progress`, `item_done`, `prompt`, `sync_paused`

`scan_progress` retains the relative `path` string. Three optional fields extended version 1. A path-only sender remains supported.

| Field | Meaning |
|---|---|
| `phase` | `loading` before archive lookup, `scanning` for each local root, `reconciling` before matching changes, `saving` before a final scan checkpoint when needed, `preparing` before filtering and encoding results. |
| `root` | Local replica path while scanning, otherwise empty. The relative path can be empty at a root or phase boundary. |
| `examined` | Non-ignored path visits, excluding the roots themselves. Starts at zero per scan and accumulates across local roots. Includes directories and checks against archived entries. A path visited on both sides counts twice. |

Phase boundaries are sent even for quick scans. Intermediate path reports use the scanner's existing roughly 50 ms throttle. The event provides no denominator or promise of regular updates while a filesystem call blocks. The desktop measures elapsed time locally and prefers these events over generic scan status text.

`transfer_progress` continues to describe one active session. The desktop weights its `percent` by planned bytes plus one unit per active action to estimate overall progress across retained pairs. This gives zero-byte actions weight. The path, action and byte counters, rate and ETA refer to the current pair. Only the final `sync` response reports the outcome.

Later version 2 engines add three members. A client must accept their absence.

| Field | Meaning |
|---|---|
| `entry_path` | The file, link or folder being processed, perhaps inside the folder at `path`. |
| `entries_done`, `entries_total` | Files, links and folders, unlike `items_done` and `items_total`, which count actions. Copying, replacing or deleting a folder counts everything in it. A merge or a change of properties counts as one. A finished action counts in full, even if it failed. |

`sync_paused` `{paused: bool}` reports that work has stopped, or goes on again after `resume` or `abort`.

### Items

`scan`, `set_direction` and `ignore` return `items`, one object per difference. Since version 2 an item and its `root1` and `root2` objects leave out every member whose value is null, false, zero, an empty string or an empty array. A client must read a missing member as that empty value, with these exceptions:

| Missing member | Meaning |
|---|---|
| `path2` | Same as `path` |
| `kind` | `different` |
| `default_direction` | Same as `direction` |

A renamed or moved item is one item, normally at its old path. The side that changed has the status `moved_out` and the new path in `moved_path`. If the new path conflicts, the item is at the new path instead, with the status `moved_in` and the old path in `moved_path`. Later version 2 engines add `renames`, an array of the directions (`left_to_right`, `right_to_left`) in which synchronizing the item only renames on the other side. `size_bytes` is then zero and `is_deletion` false. In any other direction it is copied and the old one deleted.

With `recyclebin`, later version 2 engines add `discards`: for each direction (`left_to_right`, `right_to_left`) that deletes or replaces something, how many files and folders go to the Recycle Bin (`bin`), to `recyclefolder` (`folder`) or nowhere (`permanent`). Zero counts and empty directions are left out. The `scan` result has `recycle_bins`, with the largest item in bytes that the bin of `root1` and `root2` takes, or null without one. The `sync` result has the counts `recycled` and `kept_in_folder`.

If a renamed folder also changed, still later version 2 engines add these members. The folder is then renamed first, and `size_bytes` counts what the changes copy.

| Member | Meaning |
|---|---|
| `changes` | What else changed in the folder. At most 5,000 per result |
| `changes_truncated` | Number of changes left out |
| `bytes_to_right`, `bytes_to_left` | `size_bytes` for each direction |
| `entries` | Files, links and folders covered by the action, as counted during `sync` |

A change has `path`, `status`, `type`, `size_bytes`, `item_count` and `mtime`. The path is inside the folder, with the new names of any folders renamed in it. `old_path` is present if the other side has it at another path in the folder. `old_size_bytes` and `old_mtime` describe the other side unless the item was deleted. A status of `moved_out` adds `moved_path`, and changes inside that folder follow as entries of their own. Changes have no direction. They follow that of the item. Excluding a change with `ignore` uses its new path.

`index`, `path`, `direction` and `file_type` are always present. So are `type` and `status` in `root1` and `root2`. Both are missing when `kind` is `problem`.

```json
{"index":0,"path":"a.txt","direction":"left_to_right","size_bytes":2000,"file_type":"file",
 "root1":{"type":"file","status":"modified","size_bytes":2000,"item_count":1,"mtime":1797899235.0,"attributes":"read-write"},
 "root2":{"type":"file","status":"unchanged","size_bytes":1000,"item_count":1,"mtime":1700000000.0,"attributes":"read-write"}}
```

Version 2 also removed `display_path`, `root1_short` and `root2_short`, which no client used, and replaced `details` with `attributes`. The old text repeated the time and size, which the client can format when needed. `attributes` holds only permissions and other synchronized properties. The other methods, events and result members did not change.

The desktop still reads version 1 items, so benchmarks can run it with older engines. Only the tooltip attributes are missing. A version 1 desktop must not be used with a version 2 engine.

Version 1 spent about 810 bytes on each changed file. [Smaller items and faster encoding and parsing](../BENCHMARKING.md#smaller-comparison-results) removed about three quarters of the time spent on them. A binary format was not needed for this. It would have made logs and test clients harder to read.

## Consequences

- **Positive**: Any GUI (VeloUI) or test harness can drive Unison cleanly over pipes with full progress/prompt/abort fidelity and zero OCaml↔C++ FFI coupling.
- **Negative**: Protocol schemas must remain synchronized between `src/uiipc.ml` and the C++ client (mitigated by versioning `protocol_version` and automated integration tests in `test/ipc_tests.ml`).

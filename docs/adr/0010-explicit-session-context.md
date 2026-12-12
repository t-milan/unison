# ADR-0010: Explicit Session `Context.t` and `Prefs.Config.t` via OCaml 5 `Domain.DLS`

- **Status:** Accepted
- **Date:** 2026-12-10
- **Phase:** Phase 3.4b — Core Architectural Modernization (Session & State Isolation)

## Context

Historically, Unison assumed a single CLI sync per OS process and stored all session state in process-global mutable singletons:

- **`Prefs`**: Each `'a Prefs.t` cell stored its `mutable value` and `mutable setInProfile` directly, alongside global `profileName` and `profileFiles` refs.
- **`Pred`**: Compiled regex caches (`compiled`, `last_pref`, `last_mode`, `associated_strings`) lived directly as mutable fields on global `Pred.t` definitions.
- **`Update`**: 9 top-level mutable refs/hashtables (`foundArchives`, `archiveInfoCache`, `archiveCache`, `archivePropCache`, `heldLocks`, `locked`, `fileLength`, `t0`, `previousFindOptions`).
- **`Xferhint` / `Fpcache` / `Globals` / `Abort` / `Recon` / `Moves` / `Copy`**: Top-level hashtables and refs (some never cleared between sessions, such as `Xferhint.fingerprint2pathMap` leaking stale paths across folder pairs in `unison -ui ipc`).
- **`Remote`**: 11 top-level mutable variables (`ClientConn.connections`, `ioCleanups`, `receivedBytes`, `emittedBytes`, `connectionCheck`, `atConnCloseHandlers`, `streamAbortedSrc`, `streamAbortedDst`, `streamError`, `ids`, `receivers`).

This caused state leakage across sequential folder-pair sessions in the long-lived `unison -ui ipc` daemon, risked client-to-client state bleed on `-socket` servers, and made OCaml 5 multicore `Domain` parallelism impossible.

## Decision

Encapsulate all per-session mutable state into first-class `Prefs.Config.t`, subsystem `State.t` records, and an aggregate **`Context.t`**, using OCaml 5 **`Domain.DLS`** and **`Atomic`** for O(1) scoped access and true multicore isolation:

1. **`Prefs.Config.t` (`src/ubase/prefs.ml/.mli`)**:
   - Assign each registered preference a monotonic integer slot ID (`id : int`) while keeping the preference definition immutable (`defaultValue`, `names`).
   - Store per-session values, `set_in_profile` flags, `profile_name`, and `profile_files` inside an explicit `Prefs.Config.t` backed by `Domain.DLS.new_key ~split_from_parent:clone`.
   - Expose `Prefs.Config.{create, clone, current, get, set, override_default, reset, with_config}` and replace `Prefs.profileName : string option ref` with `Prefs.getProfileName` / `Prefs.setProfileName`.
   - `Prefs.read` remains $O(1)$ (one DLS read + one array slot load + sentinel check, zero allocation).

2. **Domain-local `Pred` cache (`src/pred.ml`)**:
   - Move compiled regex cache fields off `Pred.t` into a per-Domain `Domain.DLS` table keyed by `pred.id`, eliminating data races when multiple OCaml 5 Domains evaluate predicates concurrently under different configs/case modes.

3. **Subsystem `State.t` records**:
   - Introduce `State.{t, create, current, with_state, reset}` backed by `Domain.DLS` in `Abort` (using `bool Atomic.t` for `abortAll` and `Mutex.t` for per-file error counts so cross-Domain cancellation is race-free), `Xferhint`, `Fpcache`, `Globals`, `Remote`, `Update` (replacing `foundArchives : bool ref` with `foundArchives : unit -> bool`), `Recon`, `Moves`, and `Copy`.

4. **Aggregate `Context.t` (`src/context.ml/.mli`)**:
   - Bundle `config : Prefs.Config.t` and subsystem state into `Context.t` with `Context.{create, current, with_context, reset, init}`.
   - **`Uiipc` (`src/uiipc.ml`)**: Each `open_profile` / `open_roots` allocates a fresh `Context.t`, runs all session RPCs inside `Context.with_context ctx`, and resets/discards it on `close_profile` or `quit`.
   - **`Remote` server (`src/remote.ml` + `src/main.ml`)**: `Context.init ()` registers a server-session wrapper so every incoming `-socket` or `-server` client connection executes inside a fresh, isolated `Context.t` (reset on disconnect).

## Phase 4.4 follow-up

Alternating contexts exposed shared negotiation results, property data and temporary filename suffixes. Closing one pair also ran cleanup on another pair's registered resources.

- Keep feature definitions and their slot numbers process-wide. Each context stores the enabled flags resulting from negotiation. The existing feature names and archive encoding are unchanged.
- Use [Session_state.Make](../../src/session_state.ml) to scope these flags, both property stores including pending and retained entries, and the archive-derived suffix used for staging and cleanup.
- Store each resource tracker's table or Lwt region in `Remote.State` on first use. Disconnect purges only the active session's queues and closes outstanding handles. Reset provides the same cleanup for resources left over when a context is discarded.
- Keep user and group name lookups in separate session caches. Scope transfer and scan callbacks to the operation and restore the prior callbacks on exceptions. Keep the status heading, message forwarding and warning forwarding with the session. The frontend supplies the default display functions for the whole process.
- Protect the process-wide advisory lock registry with a mutex. Only a comparison's own held-lock set permits it to treat an archive as already locked by that comparison. The fallback copy buffer is private to each domain.

## Consequences

- IPC can park up to eight pending comparisons and restore one at a time. Scan filters live with the retained items. Archive lock cleanup uses the owning context.
- Concurrent unit tests exercise selected preferences, predicates, case handling, transfer hints and cancellation. Alternating contexts exercise negotiation, property data, staging names and connection cleanup. Lwt callbacks on one domain still share its current context. Full parallel synchronization remains unverified.
- Domain-local access keeps preference slot lookup constant-time. Measure changes on representative workloads using [Benchmarking](../BENCHMARKING.md).

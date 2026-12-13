# Architecture

The [decision index](adr/README.md) records design choices. This page maps current behavior to code. Read the [roadmap](ROADMAP.md) for remaining risks.

```text
Windows desktop                              CLI / TUI
VeloSyncView ↔ SyncPresenter                  uitext.ml
                    ↕                             │
              EngineProcess                       │
                    ↕ JSON lines over pipes       │
                 uiipc.ml ───────┬────────────────┘
                           Uicommon.Session
                     scan → reconcile → propagate
                    Update    Recon    Transport
                      │                Files / Copy / Transfer
                      └──── local filesystem or Remote RPC ──── server
```

## Follow a comparison

1. [SyncPresenter](../gui/src/SyncPresenter.cpp) turns folder pairs and settings into requests. [EngineProcess](../gui/src/EngineProcess.cpp) launches the sibling engine with `-ui ipc`, reads JSON off the UI thread and dispatches callbacks. [VeloSyncView](../gui/src/VeloSyncView.cpp) renders the model. Keep protocol changes synchronized with [ADR-0005](adr/0005-ipc-json-rpc-protocol.md) and both live integration suites.
2. [Uiipc](../src/uiipc.ml) manages profiles, per-scan filters, item indices, prompts and cancellation. Opening a named profile loads its full CLI preferences. The desktop reconstructs a supported subset from the listing and opens explicit roots. Both paths enter [Uicommon.Session](../src/uicommon.ml). The [text UI](../src/uitext.ml) also uses the shared scan and propagation controller.
3. [Update](../src/update.ml) acquires archive locks, recovers or loads archives and scans the filesystem. [Recon](../src/recon.ml) records equal changes and proposes directions for differences. Initial and equal-update checkpoints with remaining work keep the locks. A comparison can change archive state before propagation.
4. The desktop can retain eight scans and select them sequentially. Each pending scan owns a [Context](../src/context.ml), filters, decisions and locks. A pair with no pending items releases its locks. A retained scan avoids re-comparing but still needs source and destination checks during propagation.
5. [Transport](../src/transport.ml) coordinates changes through [Files](../src/files.ml), [Copy](../src/copy.ml) and [Transfer](../src/transfer.ml). The engine records results and commits archives. A completed pair is independent of later pairs. Close, cancellation and error paths must release locks in the owning context.

## Invariants to preserve

- [Update.getChildren](../src/update.ml) groups siblings using [Name.compare](../src/name.ml) and keeps two spellings to explain a collision. Check both replicas for Windows restrictions when either host runs Windows. For these pairs, [Session.scan](../src/uicommon.ml) disallows partial directory actions on scan errors.
- Keep one comparison mode per pair. For explicit `ignorecase = false`, [Fileinfo](../src/fileinfo.ml) queries the [Windows directory case flag](../src/system/system_win_stubs.c) during scanning and parent checks. Recheck roots, source parents before deletion, and new and reused staging directories. An unverifiable flag is fatal in this mode. Default Windows matching incurs no case flag queries.
- [Files](../src/files.ml) compares staged entries and successful children in ascending `Name.compare` order. A reversed list can discard copied files before installation. Abort on missing or ambiguous successful children during cleanup. See the [map migration note](adr/0008-retire-ubase-stdlib-forks.md#directory-retry-ordering).
- [Files.performRename](../src/files.ml) preserves configured root names and the reviewed spelling of replacements. New children may use NFC, so check the actual target as well as the archived path. Windows also probes the fully decomposed spelling when it fits the NTFS component limit. This cannot detect every equivalent spelling created since review or prevent races after the check.
- [Update](../src/update.ml) records the identity of each Windows replica directory at session open and in its archive. Check both roots before and after scanning, before propagation and before the deletion pass. Recheck the local root when translating each transfer path and before the final destination check. The Windows ID query also verifies directory type. Reuse that result only for the root component of the same parent walk. Validate each root again when preparing its archive and before accepting staged recovery. See [ADR-0014](adr/0014-windows-root-identity.md) for first-copy and upgrade behavior.
- For an individual Windows file copy to a UNC path, [Files.withFileStage](../src/files.ml) can put `payload.dat` inside the usual archive-specific `.unison.tmp` name. [The Windows helper](../src/win_stage.c) creates the directory exclusively and holds the same handle through installation to block renames. [Copy](../src/copy.ml) creates the payload exclusively without deleting anything inside that fresh directory. Only the empty directory is removed by handle after success. A failed copy leaves the existing retry and 30-day cleanup rules in charge. Names ending in `.unison.dat` remain ordinary user data.
- Existing staging entries, unsupported directory creation, exact case mode, ACL, extended attribute or resource fork synchronization, local drive paths and RPC transfers retain the original file staging path. Directory transfers already stage children by their own names. No archive or wire change is needed.
- Windows [lstat](../src/system/system_win_stubs.c) refuses junctions and volume mount points. It inspects only the final component. [Fileinfo.checkWindowsParents](../src/fileinfo.ml) checks the existing parent chain when translating a transfer path and during the final destination check. [Files.copy](../src/files.ml) checks reviewed Windows source trees locally and on peers before staging. [Fileinfo.Links](../src/fileinfo.ml) records the text and resolved destination of explicitly followed Windows links per session and root during Compare. Only a scan can authorize a redirect. Preserved links carry their Windows kind on Windows pairs since [protocol 6](adr/0013-remote-compatibility.md). These checks catch changes since Compare. Concurrent changes between a check and the following system call can still race.
- [Remote](../src/remote.ml) checks both peers' RPC and synchronization versions, archive format, fingerprint and Unicode rules before dispatching commands. [Sync_format](../src/sync_format.ml) supplies the shared format constants. Keep optional feature negotiation separate. See [ADR-0013](adr/0013-remote-compatibility.md) for version changes.
- Keep archive locks from scan through review and propagation. Use `Update.commitUpdates ~keepLocks:true` only for intermediate checkpoints. Reuse the stable advisory lock file, since unlinking it after release can race a new owner.
- Recognized disk exhaustion, I/O errors and [storage disconnects](TESTING.md#drive-and-share-disconnects) must stop propagation. [Native storage errors](../src/win_storage.h) preserve drive and share failures that would otherwise be mistaken for missing files or permission errors. A per-file error can allow installation of an incomplete tree and a subsequent deletion pass. Never reuse a dirty archive as committed history on rescan. See [storage failure tests](TESTING.md#disk-space-failures).
- Recovery installs a complete set of staged `tm*` archives only after validating each archive and comparing its structural digest and commit marker with the other replica's. With only a partial set, keep the coherent `ar*` generation. A damaged header at a current archive path stops the scan. [ADR-0004](adr/0004-durability-and-advisory-locking.md) covers the protocol.
- Inline hashing verifies bytes passed through the copy loop. It cannot independently detect all changes to the destination after writing. Clones, kernel range copies, resumed and rsync transfers retain destination verification. Archive integrity and durable storage of copied file data are separate concerns.
- `Context.with_context` scopes preferences, negotiated features, xattr and ACL data, staging suffixes and engine caches using domain-local storage. [Session_state.Make](../src/session_state.ml) provides the common scope and reset operations. Connection cleanup tracks open resources and transfer queues in `Remote.State`. Close a pair inside its own context.
- The process-wide [lock table](../src/lock.ml) serializes access to advisory lock handles across domains. Each `Update.State` tracks which handles the comparison owns. A second comparison using the same archives must fail without releasing the first pair's locks.
- User/group name caches, status headings, progress callbacks and RPC forwarders belong to the comparison. The CLI or IPC frontend installs process-wide display defaults. Shared log channels, signal handling and formatter state still require review before adding workers.
- Keep comparison sessions sequential. Lwt callbacks running on the same domain see whichever context is installed at execution time. A scoped callback must finish before leaving its context.
- UI IPC is distinct from [remote RPC](../src/remote.ml). A protocol change on one boundary does not update the other. Keep test RPCs confined to `linktest.exe`.

See [Testing](TESTING.md) for regression coverage and [History](HISTORY.md) for implementation milestones.

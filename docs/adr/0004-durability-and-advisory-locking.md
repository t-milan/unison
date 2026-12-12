# ADR-0004: Archive Durability (`fsync`) and OS Advisory Replica Locking

- **Status**: Accepted
- **Date**: 2026-12-08

## Context

The first-principles code review identified three durability and concurrency defects in Unison's persistence and locking layer:

1. **Zero `fsync` in 2PC archive commits & `DANGER` commit logs**: `storeArchiveLocal`, `commitArchiveLocal`, `postCommitArchiveLocal`, and `writeCommitLog` relied solely on OS page cache. Worse, `postCommitArchiveLocal` unlinked `MainArch` (`ar*`) *before* linking/copying `NewArch` (`tm*`), creating a window where power loss could leave `MainArch` missing or zero-byte.
2. **In-place truncation of `Fpcache`**: `Fpcache.init` opened the existing fingerprint cache with `Open_trunc`, losing all previously cached entries if a scan crashed mid-way.
3. **Flawed lock-file implementation & unlocked scan/transport window**:
   - `Lock.acquire` used `System.link` + `st_nlink = 2` on Unix (permanently failing on hardlink-less filesystems like FAT/exFAT/FUSE/CIFS) and `O_EXCL` create on Windows, with no PID/liveness tracking — leaving permanent stale locks after crashes.
   - `Update.findUpdatesOnPaths` dropped archive locks immediately after loading archives, allowing concurrent Unison runs on the same roots to race on deterministic `.unison.<hash>.tmp` names and clobber each other's archive commits.

## Decision

1. **Crash-consistent archive 2PC & `Fpcache`**:
   - Add `System.fsync_fd`, `System.fsync_out_channel`, and `System.fsync_dir` (`FlushFileBuffers` on Windows; `fsync` on file + parent directory on POSIX) in `src/os_durability_stubs.c`.
   - `fsync` every `ScratchArch` (`sc*`) and `DANGER.<hash>.README` before closing, and `fsync_dir` after every archive rename/unlink.
   - Replace `postCommitArchiveLocal`'s `unlink(MainArch)` + `link` with staging into `MainArch.install` (hardlink or `fsync`'d copy while keeping `NewArch` intact) followed by atomic `System.rename` over `MainArch`.
   - Write `Fpcache` to `<cache>.tmp`, `fsync`, and atomically `System.rename` over the cache file on `Fpcache.finish ()`.
2. **Kernel-managed OS advisory locks (`LockFileEx` / `flock`)**:
   - Replace link/create lock files in `src/lock.ml` with non-blocking exclusive advisory locks (`LockFileEx(LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY)` on Windows; `flock(LOCK_EX | LOCK_NB)` on POSIX) held on open file descriptors for the duration of the lock, writing `pid=<pid> host=<host>` for diagnostics.
   - The OS releases the lock when the owning handle closes. Keep the file in place so another process cannot lock a different inode during handover. Check lock behavior independently on network and removable filesystems.
   - Hold archive locks across scan, reconciliation, user review and propagation. Intermediate checkpoints retain locks. Final commit, empty scan or session cleanup releases them. Each context cleans up only its own locks.

## Phase 4.4 recovery checks

The current archive filename incorporates the format number and roots. Only a missing file can represent absent history. Validate the BLAKE3 trailer before reading the headers. Stop on a format or root mismatch at a current path. The existing explicit `ignorearchives` preference remains a separate choice.

If both `tm*` files exist on restart, each engine reads and validates its own staged archive. The read-only `stagedArchiveSummary` root command returns the stored structural digest and commit marker. The client compares both results before issuing any install command. Missing support, a read failure or inconsistent results stop recovery with both sets of files available for investigation. A partial set still follows the existing cleanup rule.

The extra read and command availability check apply only to recovery of a complete staged set. Normal commits already compare structural digests during preparation. Archive format 25 and desktop IPC remain unchanged. Use matching engines on both ends because an older client does not perform this check.

### Disk exhaustion

Treat a recognized full disk as fatal to the current sync. The transfer layer otherwise permits partial directory installation and subsequent deletions. Earlier completed operations may remain on disk.

Wait for both lock acquisition results. If opening one fails, release the lock acquired on the other root. Remove an incomplete recovery log only when this operation created it exclusively and no rename has started.

On a failed archive commit, attempt scratch cleanup under the locks. A failed main replacement can discard its `.install` file. Preserve the staged `tm*` generation for recovery. Never trust a dirty in-memory tree on a new comparison just because the file metadata still matches. The tree may include changes that never reached the main archives. See [failure and retry tests](../TESTING.md#disk-space-failures).

## Consequences

- File flushes and staged replacement reduce the interval of uncertainty after an interruption. Directory flushes run on POSIX. The Windows directory flush stub is a no-op. These mechanisms do not guarantee persistence of every copied file after power loss.
- See [restart tests](../TESTING.md#recovery-fixture) for simulated archive states and remaining verification.

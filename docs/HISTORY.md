# Engineering history

This is the implementation record since upstream Unison 2.54.0. For priorities and remaining work, use the [roadmap](ROADMAP.md). The [decision records](adr/README.md) explain the trade-offs. Test counts and file names below describe the time of each change.

## Phase 0 — Foundations, Build Consolidation & Critical Fixes *(Completed)*

Goal: Establish a single clean build system (Dune), prune unmaintained legacy targets, and eliminate all critical security, memory-safety, crash, and core data-safety defects identified in the first-principles code review.

### Build & Repo Cleanup
- [x] Record fork direction, build system, and UI Architecture Decision Records (`docs/adr/0001`–`0003`)
- [x] Consolidate OCaml build onto **Dune** (`dune build` / `dune test`) with native Windows + Linux/POSIX support
- [x] Remove legacy Makefiles (`Makefile`, `src/Makefile*`, `src/make_tools.ml`, `src/.depend`, sub-Makefiles)
- [x] Retire unmaintained UIs and dead targets (`uigtk3`, `uimac`, `unison-gui.opam`, `src/ui.mli`, `src/fsmonitor.py`, `src/fswatchold.ml`, `src/fsmonitor/solaris/`, `src/TODO.txt`, `src/ROADMAP.txt`)
- [x] Separate `test.ml` out of the production binary into a dedicated test executable so production servers never register destructive test RPCs
- [x] Update `unison.opam` and `.github/workflows/CI.yml` to build and test via Dune

### C FFI, OCaml GC & Runtime Safety
- [x] Fix all OCaml GC rooting violations (allocating inside `Store_field` on uninitialized blocks in `props_xattr.c`, `pty.c`, `lwt_unix_stubs.c`, `system_win_stubs.c`, `inotify_stubs.c`)
- [x] Fix `win_vt_capable` returning `Val_int(4)` instead of `Val_bool(...)` (`system_win_stubs.c`)
- [x] Fix `win_stat` double-stat recursion on non-symlinks, `WINTIME_TO_TIME` pre-1970 underflow, and `FSCTL_GET_REPARSE_POINT` size validation (`system_win_stubs.c`)
- [x] Fix `win_wait` unsigned timeout dead code, ignored `t2` completion short-circuit, `events` bounds check, `complQueue` leak, `win_kill_threads` handle guards, and `overlapped_action` / `win_readdirtorychanges` `GlobalAlloc` leaks (`lwt_unix_stubs.c`)
- [x] Fix Windows `ReadDirectoryChangesW` buffer use-after-release race (`lwt/win/lwt_unix_impl.ml`) and unchecked C parsing (`lwt_unix_stubs.c`)
- [x] Fix Windows named pipe squatting (`FILE_FLAG_FIRST_PIPE_INSTANCE`) and `win_socket` OCaml 5 compatibility (`lwt_unix_stubs.c`)
- [x] Fix generic Lwt `wait_write` typo passing `inputs` instead of `outputs` (`lwt/generic/lwt_unix_impl.ml`)
- [x] Fix Windows ReFS cluster-alignment off-by-one-cluster rounding bug and `ClusterSizeInBytes == 0` guard (`copy_stubs.c`)
- [x] Fix remaining C stub defects (`props_xattr.c` glibc `strerror_r` / unchecked `malloc` / `ssize_t` truncation, `props_acl.c` `size_t` underflow / NULL deref / `acl_free`, `osxsupport.c` `fInfo` length check, `pty.c` `SearchPathW` / `HRESULT` / stub arity, `inotify_stubs.c` `IN_CLOEXEC` / length check)

### Security & Wire Protocol Hardening
- [x] Fix shell command injection in `Files.diff` and `Files.formatMergeCmd` via single-pass placeholder substitution + hardened Windows quoting
- [x] Fix SSH option injection (`--` before `host`, stop splitting `user`/`port`/`host` on spaces, validate port format in `clroot.ml`)
- [x] Harden wire framing & deserialization: cap packet allocation size in `receivePacket`, verify remaining bytes before allocation in `Umarshal`, cap handshake line length in `receiveUntilSep`, catch `Invalid_argument`/`Not_found` cleanly, add server handshake timeout, and default `-socket` bind to loopback

### Core Sync Engine Data-Safety & Performance
- [x] Fix `Update.doArchiveCrashRecovery` checking stale `oldnamesExist` after recovering `NewArch`
- [x] Fix `Files.moveLocal` / `performRename` converting `EXDEV` from `Transient` to `Fatal` and stranding target directories
- [x] Scope `DANGER.README` per archive hash instead of process-global
- [x] Fix `Os.safeFingerprint` / `Fileinfo.unchanged` race detection (`Unix.gettimeofday ()` + `Props.length` check)
- [x] Fix `Transfer.Rsync.memoryFootprint` returning bytes instead of KiB (1024x rsync concurrency throttling bug)
- [x] Fix `Fingerprint.ispseudo` false-positive collision on 16-byte raw MD5s starting with `"LEN"`
- [x] Fix `Unicode.encode_char` 3-byte and 4-byte bounds checks before `Bytes.unsafe_set`
- [x] Fix `Update.findUpdates` overlapping-path deduplication when ASCII `< '/'` sorts between prefix and child
- [x] Fix Windows watcher error/overflow recovery (64 KiB buffer, trigger `signal_overflow` and restart instead of silently stopping)
- [x] Fix `Rx` global cache key poisoning (`pos`/`nl`) + trailing backslash crash, and `Trace.getLogch` reopen-on-every-line bug

---

## Phase 1 — Durability, Locking & Automated Test Suite *(Completed)*

Goal: Make on-disk state crash-consistent under power loss and build a comprehensive, fast, out-of-binary test suite.

- [x] Add `fsync` (file + parent directory) and atomic `rename` to the 2PC archive commit protocol ([ADR-0004](adr/0004-durability-and-advisory-locking.md))
- [x] Add atomic temp-file + rename persistence to `Fpcache` (replacing in-place `Open_trunc`) and fix `fastercheckUNSAFE` followed-symlink metadata
- [x] Redesign replica locking: hold locks across the full scan/propagate/commit lifecycle with OS-level advisory locks (`LockFileEx` / `flock`) + PID/host metadata ([ADR-0004](adr/0004-durability-and-advisory-locking.md))
- [x] Fix `Files.setProp` missing `Update.checkNoUpdates` check and `Recon.shouldCancel` directory size / `Moves` handling (plus `Rx` DFA `pos`-keyed state table bug)
- [x] Build a real unit + property + integration test suite under `test/` (82 unit/property checks covering `Umarshal` fuzzing, `Path`/`Rx`/`Unicode`/`Case`, `Clroot` SSH injection, `Fingerprint`, `Rsync` delta transfer, OS advisory `Lock` & `fsync`, `Fpcache`, plus live `unison-fsmonitor` integration tests)
- [x] Tighten C compiler warnings (`-Wall -Wextra -Wno-unused-parameter`, zero warnings) in Dune and run all tests via `dune runtest`

---

## Phase 2 — Engine Decoupling & VeloUI Windows Desktop Frontend *(Completed)*

Goal: Separate the sync engine cleanly from UI presentation and ship a modern, instant, Windows 11 native-feeling GUI built on VeloUI.

- [x] Extract a single unified sync-session controller into `Uicommon` so `uitext` becomes a thin CLI/TUI view
- [x] Design and implement a versioned, line-delimited JSON-RPC control protocol (`unison -ui ipc`, [ADR-0005](adr/0005-ipc-json-rpc-protocol.md)) over stdin/stdout pipes (profiles, scan progress, recon item tree, direction overrides, diffs, conflict/merge prompts, live transfer progress, abort/cancel) with automated live integration tests (`test/ipc_tests.ml`)
- [x] Build the Windows desktop GUI under `gui/` using VeloUI (`gui/external/veloUI` git submodule, C++17 + SDL3, Model–View–Presenter architecture, FreeFileSync-inspired dual-pane synchronized spreadsheet with central checkbox/directional-arrow column, Configuration + Overview sidebar, multi-pair folder selector with native Browse & drag-and-drop, Settings/Filter dialogs, bottom view-filter/stats toolbar, Windows 11 light/dark themes, high DPI)
- [x] Add automated Presenter unit tests (`unison_presenter_tests`), C++ JSON tests (`unison_json_tests`), headless SDL offscreen UI tests (`unison_view_tests`), and live C++ ↔ OCaml IPC integration tests (`unison_engine_ipc_tests`) in CTest and CI

---

## Phase 3 — Core Architectural Modernization (Protocol & Archive vNext)

Goal: Replace legacy 1999–2008 internals with modern cryptography, I/O, and modular session architecture.

- [x] Upgrade file fingerprints, xattr/ACL dedup, rsync strong checksums, fpcache, and archive integrity checksums from MD5 + 30-bit `hash_compat` to **BLAKE3** (archive format v24 with 256-bit structural tree digest + whole-archive BLAKE3 integrity trailer verified on load; retired `src/hash_compat.c`, [ADR-0006](adr/0006-blake3-and-archive-integrity.md))
- [x] Upgrade Unicode engine and tables to **Unicode 16.0.0** with full non-BMP (`U+0000..U+10FFFF`) support, UAX #15 NFC/NFD canonical composition & reordering, 1-to-1 NTFS/APFS-aligned simple case folding, reproducible generator (`tools/gen_unicode_tables.py`), archive format v25, and retirement of legacy `unicode_utils/` ([ADR-0007](adr/0007-modern-unicode-16.md))
- [x] Replace vendored ~2005 `lwt` with upstream `lwt` + `lwt.unix` + POSIX `poll(2)` engine and dedicated Windows `ReadDirectoryChangesW` watcher stub, dropping `select()` 1024-FD and 64-handle `WaitForMultipleObjects` limits ([ADR-0009](adr/0009-modern-lwt-and-poll-io.md))
- [x] Replace obsolete `ubase` stdlib forks (`Safelist`, `MyMap`, `Rx`, `Uarg`) with modern OCaml 5 stdlib (`List`, `Map.Make`) + `re` ([ADR-0008](adr/0008-retire-ubase-stdlib-forks.md))
- [x] Move key mutable session state (`Prefs`, `Update`, `Xferhint`, `Fpcache`, `Remote`, `Globals`, `Abort`, `Recon`, `Moves`, `Copy`, `Pred` cache) in favor of explicit `Context.t` / `Prefs.Config.t` contexts backed by OCaml 5 `Domain.DLS` + `Atomic`, wired into `Uiipc` and `Remote` server sessions ([ADR-0010](adr/0010-explicit-session-context.md))

---

## Phase 4 — Comparison, Sync & UI Performance Optimization

Goal: Eliminate syscall amplification, redundant hashing/I/O, algorithmic UI/IPC bottlenecks, and unlock OCaml 5 multicore parallelism built on Phase 3's `Context.t` / `Domain.DLS` isolation.

### Phase 4.1 — Quick Wins (Syscalls, CPU Churn, IPC & UI Scaling) *(Completed)*
- [x] Drop redundant `GetFileInformationByHandle` call in `win_stat` when `NtQueryInformationFile` succeeds (`system_win_stubs.c`) and skip redundant second directory `lstat` in `directoryCheckContentUnchanged` when `dirFastCheck` is disabled (`update.ml`)
- [x] Cache per-root-pair `copy_file` `ENOSYS` fallback in `Copy.State` (`copy.ml`) so NTFS copies avoid two `GetVolumeInformationByHandleW` syscalls per file
- [x] Short-circuit empty `Pred.test` before `Unicode.normalize` allocation (`pred.ml`), avoid regexes on Windows path hot paths (`fspath.ml`, `system_win.ml`), and precompute sort keys in `Sortri.sortReconItems` (`sortri.ml`)
- [x] Add a read cursor to `Remote.grabRec` / `sendOutput` (`remote.ml`) to eliminate per-field `Bytes.blit` shifts and increase I/O buffer size to 64 KiB
- [x] Track per-root `archiveDirty` state and skip unnecessary `commitUpdates` full-archive rewrites on clean 0-change runs when archives are unmodified (`update.ml`)
- [x] Fix `Uiipc` sync progress throttle bypass, buffer `item_done` flushes, fix `stdin_buf` scanning, and remove `collect_equal_items` / `collect_archive_children` redundant sorts & subtree re-walks (`uiipc.ml`)
- [x] Fix `EngineProcess::readerLoop` $O(L^2)$ newline scan, increase pipe/read buffer to 64 KiB, move parsed JSON instead of deep-copying, and parse `ScanResult` / `DirectionResult` off the UI thread (`gui/src/EngineProcess.cpp`, `gui/src/Json.h`)
- [x] Fix `SyncPresenter::onItemDone` $O(N^2 \log N)$ `rebuildVisibleRows()` loop to update rows in place via `VeloSyncView::updateRow`, fix $O(G \cdot N)$ folder-header aggregation, and eliminate comparator string allocations (`gui/src/SyncPresenter.cpp`, `gui/src/SyncPresenter.h`)

### Phase 4.2 — Medium Lifts (SIMD BLAKE3, Single-Pass Copy, Umarshal, Multi-Session IPC)
- [x] Upgrade `src/blake3_stubs.c` with multi-chunk SSE4.1/AVX2 SIMD + runtime CPUID dispatch and fd-level hashing with `caml_release_runtime_system()` (zero external deps, per ADR-0006)
- [x] Hash full buffered copies and generic remote receives inline (`copy.ml`, `transfer.ml`)
  - Full data-fork copies through the read/write loop and generic remote receives now hash inline. Clones, kernel range copies, resumed transfers and rsync receives still use destination verification.
- [x] Add C copy and hash chunks, best-effort Windows preallocation and runtime lock release (`copy_stubs.c`, `copy.ml`).
- [x] Cache recursive `Umarshal` combinators, serialize into a growable buffer in one pass, process `int32bigarray` in batches and reuse a binary buffer for `checkArchive`.
- [x] Avoid `NameMap.mapii` full-tree rebuild-and-discard on unchanged directories (`update.ml`)
  - Both directory scan paths start with the archived child map and replace entries as changes are found. A case-only rename replaces the stored key so the archive retains the filesystem spelling.
  - The Windows SSD benchmark on 2026-12-11 compared the intermediate patch-list implementation with direct updates. Both already reused unchanged maps. Warm comparison of 2,008 files took 251.4 ms with patch lists and 293.8 ms with direct updates. Comparison after 104 changes took 235.5 ms and 240.5 ms respectively. Both runs found the expected item counts and finished with zero transfer failures. One run per version leaves the timing difference unresolved.
- [x] Retain up to eight scans in `Uiipc` so multi-pair GUI syncs reuse already-scanned sessions instead of double-scanning (`uiipc.ml`, `gui/src/SyncPresenter.cpp`)

  - On the Windows SSD, two local pairs with 256 new 4 KiB files each took a median 2.658 s with four scans and 2.480 s with two scans across three runs per sequence. Timing covers IPC Compare through Sync and excludes fixture setup.

- [x] Measure per-file overhead in local copies. The 2026-12-11 baseline put it at about 1 ms per small file on NVMe, 2.7 ms on a USB HDD and 6.5 ms on a SATA HDD once flushed (`copy.ml`, `fileinfo.ml`, `props.ml`, `system_win_stubs.c`).
  - [x] Set time and read-only bit through one handle and reuse its stats for the property and paranoid checks (`Fs.set_times_perm`). Small-file initial sync: −12% warm / −16% cold on NVMe, −9% warm on USB HDD, about −2% cold on SATA HDD in a paired run. Details in [BENCHMARKING.md](BENCHMARKING.md#results-log).
  - Remaining per-file cost on NVMe: creating the temp file (~290 µs), the 4 KiB copy (~120 µs), the temp-file existence check and source re-check (`lstat`, ~45 µs each), and directory renames that hit sharing-violation retries (~3.6 ms per directory).

Benchmarks run on SSD, SATA HDD and USB HDD with warm and cold caches; see [BENCHMARKING.md](BENCHMARKING.md) for methodology, the baseline and the results log. Use paired runs over one fixture (`--keep-fixtures`) for HDD verdicts.

## December 12, 2026 — Stabilization

- Kept locks during initial and equal-update archive checkpoints. Lock cleanup follows the owning session. Released advisory lock files stay in place to keep a stable lock target across processes.
- Stored each comparison's size and date filter with its pending items. Excluding the last pending item releases the archive locks.
- Added GUI compatibility checks to profile listing and both profile write methods. The GUI declines profiles containing unsupported directives. IPC writes use a flushed temporary file and same-directory replacement.
- Refreshed the engine bundle during incremental desktop builds. The live C++ integration test now requires the engine produced by Dune.
- Added regression coverage for competing processes, retained sessions, profile protection, desktop behavior and five interrupted archive commit states. See [Testing](TESTING.md).
- Reproduced cancellation during the last copy progress callback installing a replacement and reporting success. Added an abort check in [Copy.file](../src/copy.ml) before handing off the staged file.
- Added [subprocess tests](../test/resilience_tests.ml) for interrupted transfers, stale comparisons and termination between the two main archive replacements. The test executable can act as both ends of an RPC transfer over pipes.
- Moved negotiated feature flags, xattr and ACL data, staging suffixes, resource trackers and transfer queues into session state after alternating contexts exposed cross-pair interference. See [ADR-0010](adr/0010-explicit-session-context.md#phase-44-follow-up).
- Compared interrupted rsync uploads and downloads with intact and damaged partial files. On Windows the original file descriptor seek could put the read past EOF, so valid prefixes were discarded. [Fingerprint.subfile](../src/fingerprint.ml) now uses a binary channel for positioning and keeps bounded BLAKE3 hashing. See [the delta tests](TESTING.md#rsync-retries).
- Reproduced progress and status callback leakage after switching sessions. Scoped operation callbacks, peer forwarding, status headings and identity caches. Added concurrent advisory lock tests and a duplicate IPC comparison that must leave the parked owner locked.
- Reproduced damaged or swapped archive headers turning a deletion into a proposed copy and rewriting history during Compare. Verified headers now have to match the selected roots and format. Recovery checks the staged pair before replacing either main archive. [ADR-0004](adr/0004-durability-and-advisory-locking.md#phase-44-recovery-checks) records the new remote check.
- Replaced upstream RPC version negotiation with a [two-sided compatibility check](adr/0013-remote-compatibility.md). The earlier server could send a rejection and still start processing commands. The new exchange ends rejected sessions before flow control. Production CLI tests also exposed a second wait on a closed Windows process handle after connection failure. Cleanup now marks reaped children so the exit handler skips them.
- Reproduced Compare listing files outside a Windows replica and Sync writing through a junction substituted after review. Windows metadata checks now refuse junctions, volume mount points, unreadable tags and unsupported reparse points that redirect paths. Added parent checks and validation of local source directories before staging. [Production IPC regressions](TESTING.md#windows-filesystem-tests) cover these changes and verify case matching, long paths and locked replacement retries.
- Reproduced a missing root proposing deletion of the surviving replica, Sync writing into an unrelated replacement and a reviewed deletion proceeding after its source disappeared. Added [per-replica Windows directory IDs](adr/0014-windows-root-identity.md), checks on both hosts and sync protocol 2. The internal test fixture now changes directory contents in place. Regression tests separately swap entire directories before and during Compare, after review and before recovery.
- Injected disk exhaustion during copies, recovery log creation and archive commits. Reproduced an incomplete directory replacing a file, an unrelated deletion after a failed copy and a reversed retry direction after a failed archive write. Protocol 3 requires both peers to stop on disk exhaustion. Failed commits preserve staged recovery data and the next comparison reloads dirty archive state. Added [eight storage failure cases](TESTING.md#disk-space-failures), including lock cleanup and live retry.
- Reproduced Sync successfully overwriting a newly created composed filename after checking only the decomposed spelling. Also reproduced a folder containing a Unicode collision being copied as an incomplete tree. Protocol 4 checks the installation target, preserves spelling on replacement, expands reserved device detection and blocks Windows directory actions with scan errors. [Filename tests](TESTING.md#windows-filesystem-tests) cover both normalization and case folding.
- With `ignorecase = false`, a folder containing `A.txt` and `a.txt` copied from case-sensitive NTFS to an ordinary folder lost one file. Compare then proposed deleting its original. Protocol 5 verifies the Windows directory flag during comparison and propagation. Tested both modes on NTFS and a production peer over pipes.
- A staging retry with three ordinary names kept only the last file and proposed deleting the other two originals. Traced the reversed cleanup list to the [Phase 3.3 map replacement](adr/0008-retire-ubase-stdlib-forks.md#directory-retry-ordering). Restored ascending order, checked for missing or ambiguous staged children and verified [live retries](TESTING.md#live-interruptions) locally and over pipes.
- Windows pairs could report a clean scan after copying a dangling directory symlink as a file link. A link substituted after Compare under a matching `follow` rule could also redirect a write or deletion to identical bytes outside the replica. [Protocol 6](adr/0013-remote-compatibility.md) carries the link kind and requires source and destination rechecks. Added 15 [Windows link cases](TESTING.md#windows-filesystem-tests) including a changed link chain and peer transfers.
- Adapted the upstream `unicode_utils/unicode_test.ml` sweeps to the Unicode 16 runtime. [Dune checks](TESTING.md#unicode-reference) now cover all 17 planes, including non-BMP folding, combining mark order and all Hangul syllables.
- Enabled the two [inherited link tests](TESTING.md#inherited-self-tests) when both hosts support link creation. Verified backups and dangling targets locally and over a private Windows socket. Added a [stock CLI comparison](TESTING.md#comparing-with-stock-unison) against the pinned 2.54.0 release. Stock reproduced the dangling directory link kind loss. Both engines matched the 11 common expectations.
- Reproduced a deletion on a replacement directory between two actions and an unrelated deletion after a failed tree copy. [Protocol 7](adr/0013-remote-compatibility.md) checks Windows directory identity between operations and stops on recognized storage failures. Verified [drive-letter changes, localhost SMB and injected transfer errors](TESTING.md#drive-and-share-disconnects). Physical remounts and independent server outages remain open.
- Added a [production IPC benchmark](BENCHMARKING.md#individual-file-updates) for updates under existing folders. `82dc703` reads Windows directory type and identity together and avoids reopening the root during the same parent check. With 300 reviewed files, [median Sync time](BENCHMARKING.md#existing-file-updates-on-windows) fell 10.2% on loopback SMB and 10.1% in a seven-round NVMe repeat. Compare results varied. Added root junction and single-file regression cases.

## December 13, 2026 — Windows performance

- [Profiled file staging](BENCHMARKING.md#staging-and-installation-costs) across 1,800 verified updates, new files and directory installs. Added Windows CI checks for all three workloads and [read-only replacement tests](TESTING.md#windows-filesystem-tests). Two metadata prototypes showed overlapping Sync times with the production build.
- [Tested staging suffixes](BENCHMARKING.md#testing-suffixes-in-the-engine) on disposable replicas. With 4 KiB `.dat` files on localhost SMB, using `.unison.dat` reduced median Sync time by 22% for updates and 27% for new files. The direct suffix switch could hide existing files, so it remained an experiment.
- Implemented [protected UNC staging](BENCHMARKING.md#unc-file-staging) in `4576235`. The original temporary name now holds a directory with one `payload.dat` for eligible file copies. A Windows handle prevents renaming the folder during installation. This keeps user filenames visible and leaves previous interrupted transfers on the existing retry path. Added [UNC crash, cancellation, collision and cleanup tests](TESTING.md#unc-file-staging).
- [Split the destination recheck](BENCHMARKING.md#splitting-the-destination-recheck) in a diagnostic build. On NVMe, hashing the existing destination explained 0.124 ms of the 0.139 ms extra cost per update. Added a [same-size edit case](TESTING.md#live-interruptions) that restores the modification time after Compare. It fails if the recheck trusts size and modification time, so the hash stays.

## Phase 4.4 verification checklist through December 13, 2026

- [x] Reproduce and fix early unlock on first comparison and on equal-update checkpoints. Test a competing engine during review, including a parked scan.
- [x] Prevent GUI execution and replacement of CLI-only profiles. Stage profile writes atomically and report automatic save errors.
- [x] Keep filters and lock cleanup scoped to the selected IPC comparison.
- [x] Simulate five interrupted archive commit states in [IPC tests](../test/ipc_tests.ml). Each restarts twice and checks proposed direction, cleanup and unchanged replicas.
- [x] Document [desktop profile compatibility](adr/0011-desktop-profile-compatibility.md) and [the limits of inline verification](adr/0012-copy-verification.md).
- [x] Interrupt local and pipe-based RPC copies in both directions. Check cancellation, partial files, edits after comparison, conflict detection and retry in [live tests](TESTING.md#live-interruptions).
- [x] Terminate a live process between main archive installations and verify recovery twice. Fault injection stays in the [test executable](../test/resilience_tests.ml).
- [x] Isolate negotiated features, xattr and ACL stores, staging names, tracked handles and Lwt transfer queues. Alternate two live RPC pairs with different options and capabilities. See [ADR-0010](adr/0010-explicit-session-context.md).
- [x] Interrupt rsync uploads and downloads over pipes. Verify block reuse, intact prefix resume and rejection of damaged partial files in [four retry cases](TESTING.md#rsync-retries).
- [x] Scope UID/GID caches, transfer and scan callbacks, status headings and RPC forwarding to each session. Synchronize the shared archive lock table and check duplicate pairs in one engine.
- [x] Check versioned archive names and header integrity. Reject misplaced or inconsistent archives. Validate staged generations across both roots before recovery replaces either main. See [recovery tests](TESTING.md#recovery-fixture).
- [x] Require matching [remote compatibility declarations](adr/0013-remote-compatibility.md) before any RPC. Verify client and server rejection, optional feature differences and a production CLI transfer [over pipes](TESTING.md#remote-compatibility).
- [x] Exercise default Windows case matching, long Unicode paths and locked replacements. Block junction traversal during comparison and recheck reviewed paths before propagation. See [Windows filesystem tests](TESTING.md#windows-filesystem-tests).
- [x] Detect missing and replaced Windows directory roots before and during Compare, after review and during staged recovery. Verify [restoration and retry](TESTING.md#windows-filesystem-tests) with disposable local directories and a peer over pipes.
- [x] Simulate [disk exhaustion](TESTING.md#disk-space-failures) during transfers and archive commits. Protect the original destination, stop pending deletions and verify the next comparison in the same engine and after restart.
- [x] Reject [reserved Windows filenames and Unicode collisions](TESTING.md#windows-filesystem-tests). Block incomplete directory replacements and protect a newly occupied Unicode destination after review.
- [x] Verify [case-sensitive NTFS directories](TESTING.md#windows-filesystem-tests) with default matching and explicit `ignorecase = false`. Reject incompatible directories before distinct names can collapse into one file.
- [x] Verify [interrupted directory retries](TESTING.md#live-interruptions) locally and over pipes. Preserve successful children during staging cleanup.
- [x] Test Windows symbolic links with default, disabled, preserved and explicitly followed links. Recheck reviewed paths locally and on a peer over pipes.
- [x] Run [Unicode 16 regression checks](TESTING.md#unicode-reference) across every scalar value, adapting the upstream table tests.
- [x] Compare [independent CLI pairs against stock Unison 2.54.0](TESTING.md#comparing-with-stock-unison) and pin intentional differences. Run inherited link tests when both hosts support creation.
- [x] Verify [drive-letter reattachment and localhost SMB](TESTING.md#drive-and-share-disconnects). Refuse a changed root between operations and stop on recognized device or network failures before pending deletions.
- [x] Measure individual file updates on Windows NVMe and localhost SMB. Read the [benchmark results](BENCHMARKING.md#existing-file-updates-on-windows) and preserve fresh identity checks between actions.

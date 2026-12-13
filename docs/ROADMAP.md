# Roadmap

**December 13, 2026 · Development build · Working toward a Windows preview candidate**

The Windows desktop application and shared OCaml engine work end to end. **Windows performance is the current priority.** Next, [measure the destination recheck before replacement](TESTING.md#next-regression) on local storage and SMB. Keep the filesystem reliability checks in place. The Windows-to-Linux SSH run is deferred. Parallel scanning and copying come after the correctness work.

Start with [Architecture](ARCHITECTURE.md) for code ownership, [Testing](TESTING.md) for commands and [History](HISTORY.md) for completed work. The [changelog](../CHANGELOG.md) describes user-visible changes.

## Status at a glance

| Phase | State | Result or remaining decision |
|---|---|---|
| 0 · Foundations | Implemented | Dune, target cleanup, C and RPC hardening, separate test executable |
| 1 · Durability | Implemented, validation continues | Checkpoints retain locks through review. Recovery validates staged archives together before installation. |
| 2 · Desktop | Implemented | C++17 VeloUI, two-pane comparison, up to eight retained pairs processed sequentially |
| 3 · Engine | Mostly implemented | BLAKE3, Unicode 16, archive v25, modern Lwt and explicit session contexts. Socket policy and state isolation remain open. |
| 4.1 · Performance | Implemented | Fewer redundant operations in comparison, IPC and view updates |
| 4.2 · Performance | **Current priority** | Copy and hash, serialization, map reuse and retained scans landed in stages. Validate remaining work across storage classes. |
| 4.4 · Correctness and resilience | Validation continues | Prove recovery, isolation and compatibility before parallel execution |
| 4.3 · Parallelism and remote transfers | Deferred | Run experiments after the relevant safety and measurement criteria below |
| 5 · Windows preview | Planned | Reproducible package, migration guidance and cross-platform verification |

Phase numbers preserve earlier references. Phases 4.2 and 4.4 proceed together before selected 4.3 experiments. A preview does not depend on shipping every optimization.

This is a new application. Prioritize reliable synchronization and recovery with matching builds. Supporting upgrades from every development revision is a low priority. Keep incompatible peers and unreadable archives from silently changing user data.

## 4.4 · Correctness and resilience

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
- [ ] Verify directory IDs across physical remounts and independent SMB server disconnects. Exercise cloud file placeholders and volume mount points on real storage.
- [ ] Verify real disk exhaustion on a size-limited disposable volume. Include filesystem-specific error reporting and failures during directory replacement.
- [ ] Deferred until preview validation · [Windows-to-Linux SSH and interrupted transfers](TESTING.md#deferred-ssh-verification).
- [ ] Decide whether to retire network `-socket` or require authentication, encryption and server root restrictions. Use SSH with matching builds meanwhile.
- [ ] Before adding workers, verify POSIX owner/group mapping on Linux and address shared log channels and Lwt callback scheduling. See [Architecture](ARCHITECTURE.md#invariants-to-preserve).

## 4.2 · Finish measured improvements

The [December 12 workload](BENCHMARKING.md#existing-file-updates-on-windows) records executable hashes and times individual updates through desktop IPC. Reading the root type and identity together cut median Sync time by 10.2% on localhost SMB and 10.1% in the seven-round NVMe repeat. Verify with an independent server before generalising.

[Benchmarking](BENCHMARKING.md) also records the December 11 results. The Windows one-handle metadata change reduced warm small-file sync time by 12% on NVMe and 9% on USB HDD in those runs. The records identify dirty trees, so repeat with pinned builds before using them as release evidence.

- [ ] Repeat the December 11 file property measurements on pinned builds across NVMe and both HDDs. Keep the harness, [C stubs](../test/bench_stubs.c), measurements and build instructions together. Verify expected file counts and contents alongside timings.
- [x] [Profile temporary-file creation, existence checks, source rechecks and rename retries](BENCHMARKING.md#staging-and-installation-costs) on NVMe and localhost SMB. Keep exclusive creation and stale-file checks.
- [x] [Stage individual UNC copies inside the existing temporary name](BENCHMARKING.md#unc-file-staging). The implementation keeps `.unison.dat` user files visible and passed [retry, collision, expiry and interruption checks](TESTING.md#unc-file-staging). Median Sync time fell 16–23% across four localhost SMB workloads.
- [ ] Repeat staging measurements on an independent SMB server. Verify permission inheritance, file-only write access and recovery after an actual connection outage.
- [ ] Break down `Update.checkNoUpdates` before rename. The [staging profile](BENCHMARKING.md#staging-and-installation-costs) measured 5.52 ms per existing file on loopback SMB. Check for repeated metadata reads while retaining full detection of edits after Compare.
- [ ] Measure remaining primitive allocations in `Umarshal`, sorted `NameMap` loading, sequential read hints and buffer sizes. Keep changes only when end-to-end measurements justify them.
- [ ] Collect cold **metadata** measurements on a dedicated test machine. Existing `cold-file` runs leave NTFS metadata cached. Alternate binaries over one fixture on spinning disks.

## 4.3 · Experiments after stabilization

1. Prototype batched Windows enumeration if cold metadata costs warrant it. Compare results with per-file stat, including file IDs and reparse points.
2. Try bounded parallel hashing, then independent root scans and local copies. Test cancellation and per-device limits on SSD and HDD before changing defaults.
3. Measure remote round trips over SSH before implementing a single-round-trip transfer for small files (≤64 KiB) or changing rsync thresholds.

## 5 · Windows preview acceptance criteria

- [ ] Choose a release identifier and compatibility policy distinct from the inherited engine version.
- [ ] Build a portable Windows bundle from a clean checkout in CI. Launch it on a machine without developer tools and verify the matching engine, watcher, icons and runtime DLLs.
- [ ] Pass the recovery and profile tests above, Windows and Linux engine suites, live GUI integration and an SSH round trip. Publish tested filesystems and known limitations.
- [ ] Walk through the [user guide](USER_GUIDE.md) and [migration guide](MIGRATION.md) on disposable data. Check large-tree responsiveness, cancellation, conflict and deletion prompts, failure reporting and recovery.

## Continuing the work

Check `git status --short --branch`, `git diff` and recent commits before assuming a change is committed or published. Update this page when priorities change, move completed detail to [History](HISTORY.md) and record user-facing changes in the [changelog](../CHANGELOG.md). Record verification and outstanding risks in [Testing](TESTING.md).

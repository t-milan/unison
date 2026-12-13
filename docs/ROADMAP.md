# Roadmap

**December 13, 2026 · Local Windows desktop preview**

Focus on one Windows PC and directly attached SSDs and hard drives, including USB disks. The first priority is the time from **Compare** to an interactive review, especially when most files already match. Keep the application responsive during a long scan and make it clear what will change before Sync.

Start with [Architecture](ARCHITECTURE.md), [Testing](TESTING.md) and [Benchmarking](BENCHMARKING.md). [History](HISTORY.md) preserves the earlier phases and completed checks. The [changelog](../CHANGELOG.md) covers user-visible changes.

## 1. Measure the wait

- [x] Build a repeatable [desktop comparison benchmark](BENCHMARKING.md#desktop-comparison) using the production engine, C++ IPC client and presenter. Verify matching totals, changed paths, directions and review order.
- [ ] Establish local baselines at 10,000 and 100,000 files per side, then stress-test one million. Include first comparison, unchanged, 1% changed and a separate large result list. Distinguish fresh writes, warm rereads and cold NTFS metadata.
- [ ] Cover NVMe, SATA HDD and USB HDD, same-drive and cross-drive pairs. Alternate pinned builds over the same disposable trees. Keep Defender and ordinary drive policies enabled. Record hashes, memory, medians and spread.
- [ ] Time archive load, enumeration, file queries, reconciliation, JSON generation, pipe transfer and parsing separately. Measure first paint, scrolling, input latency and cancellation in the actual window.

## 2. Speed up repeat comparisons

- [ ] Follow the [next regression](TESTING.md#next-regression) before changing more filesystem calls. Preserve file identity, timestamps, attributes, link handling, Windows name rules and the detection of changes after review.
- [ ] An unchanged 10,000-file NVMe comparison takes about 1.2 s, almost all before the desktop receives the result. A [faster per-file metadata lookup](BENCHMARKING.md#rejected-metadata-lookup) made no difference. Investigate batched Windows enumeration if metadata dominates. Check stale directory entries, hard links, open writers, reparse points, case-sensitive directories and disconnects against per-file queries before trusting an enumeration result.
- [ ] Profile archive loading, sorted name maps, allocations and matching-file summaries. Keep changes that improve the full comparison and verify each affected drive class.

## 3. Keep review responsive

- [ ] Make filtering, sorting and scrolling responsive with 100,000 differences. Rows are now [formatted on demand](BENCHMARKING.md#review-rows-on-demand). The headless view shows 100,000 results in about 160 ms and sorts them in about 90 ms. Next, measure painting, scrolling and input latency in the actual window. Include grouped paths, subfolders, matching files, conflicts, multiple pairs and decisions made while filters are active.
- [ ] Show the current comparison phase, folder, elapsed time and work examined. Show overall and per-pair transfer progress alongside the existing rate and ETA. Test cancellation throughout and confirm locks are released on exit.
- [ ] Decide how to expose matching files beyond the current 5,000-entry IPC sample. Keep totals accurate. Any wire change needs both clients, live tests and [ADR-0005](adr/0005-ipc-json-rpc-protocol.md).

## 4. Make the plan and outcome clear

- [ ] Summarize new files, replacements, deletions, conflicts, skipped work and bytes by direction across all pairs. Flag operations hidden by filters and provide a way to review them.
- [ ] Warn about overlapping pairs. Estimate space for staging and state files per volume. Space estimates must never replace error handling during writes.
- [ ] Keep a completion report with completed, failed and unstarted work per pair, actionable errors and a safe path to compare again. Show recent configurations and their last outcome.

## 5. Improve local transfers

- [ ] Repeat the [file property measurements](BENCHMARKING.md#fewer-path-lookups-when-setting-file-properties-2026-12-11) on pinned builds. Profile local rename and destination rechecks. Include same-size edits with restored modification times. Preserve exclusive staging and fresh identity checks.
- [ ] Measure locality, buffers, sequential reads and unnecessary rereads. Include device flush time. Compare same-spindle work, two independent HDDs, both SSD/HDD directions, SSD pairs and USB devices.
- [ ] Resolve shared logging and callback scheduling before adding workers. Test bounded hashing, then independent root scans and copies. Keep comparison sessions sequential. Decide how to identify shared physical storage and handle unknown devices. Change defaults only with repeatable gains and no material regression on slower drives.

## 6. Prove local-drive resilience

- [ ] Test physical USB unplug and reattachment during Compare and Sync, including a different drive assigned the original letter. Exercise volume mount points, sleep, hibernation, abrupt exit and locked files.
- [ ] Run real exhaustion tests on a size-limited disposable volume, including directory replacement and archive commit. Check retry, preservation of originals and suppression of pending deletions.
- [ ] Publish verified NTFS and exFAT behavior, including timestamp precision and directory identity across remounts. Decide whether to offer independent read-back verification given the [limits of inline hashing](adr/0012-copy-verification.md).

Keep review-time locks, profile restrictions, root checks, stale destination checks and coherent archive recovery throughout. Use disposable replicas and isolated state for every experiment.

## 7. Windows preview acceptance criteria

- [ ] Choose a release identifier distinct from the inherited engine version. Produce a portable bundle from a clean checkout in CI. Verify engine, watcher, icons and runtime DLLs on a PC without developer tools.
- [ ] Pass Windows engine, recovery, profile, filesystem, desktop and live IPC tests. Publish tested storage, performance results and remaining limitations.
- [ ] Walk through the [user guide](USER_GUIDE.md) and [migration guide](MIGRATION.md) on disposable data. Verify large-tree responsiveness, direction changes, filtered and hidden actions, conflict and deletion prompts, cancellation, partial completion and retry.

## 8. Later options

Consider recoverable file versions, history, drive-arrival triggers, Task Scheduler, watcher-assisted comparisons and the NTFS USN Journal. Any incremental scan needs a full-scan fallback when history is incomplete or identity changes. Decide how unattended jobs would handle conflicts and deletions before enabling automation.

## Deferred beyond the local preview

Maintain existing compatibility checks and CI coverage. Independent SMB server measurements and outages, SSH validation, socket policy, remote protocol and rsync changes, Linux-specific work, cloud placeholders and expanded upstream compatibility are outside this milestone. See [deferred verification](TESTING.md#deferred-ssh-verification) and [previous staging measurements](BENCHMARKING.md#staging-and-installation-costs).

Check the working tree and recent commits before assuming a change is published. Keep next steps here, completed work in [History](HISTORY.md), evidence in [Testing](TESTING.md) and user-visible changes in the [changelog](../CHANGELOG.md).

# Roadmap

**December 24, 2026 · Local Windows desktop preview**

Focus on one Windows PC and directly attached SSDs and hard drives, including USB disks. The preview is for people who are not Unison experts. They need to install it without developer tools, see what Sync will do before it runs, recover from mistakes and understand errors without editing profiles. The time from **Compare** to an interactive review matters most when most files already match, especially on USB hard drives.

The desktop app is also an early showcase for [VeloUI](https://github.com/t-milan/veloUI). Make improvements that any VeloUI app could use, such as faster list painting, accessibility, display scaling or a [shell icon cache](../gui/src/ShellIconCache.h), in VeloUI first, with an API that suits any app. Then update the pinned submodule. Code specific to synchronization stays in `gui/src`.

Start with [Architecture](ARCHITECTURE.md), [Testing](TESTING.md) and [Benchmarking](BENCHMARKING.md). [History](HISTORY.md) preserves the earlier phases and completed checks. The [changelog](../CHANGELOG.md) covers user-visible changes. The sections below are in priority order.

## 1. Finish the current measurements

- [x] Build a repeatable [desktop comparison benchmark](BENCHMARKING.md#desktop-comparison) using the production engine, C++ IPC client and presenter. Verify matching totals, changed paths, directions and review order.
- [x] Follow the [next regression](TESTING.md#next-regression) before changing more filesystem calls. On NVMe, hashing the existing destination explains most of the extra recheck cost for updates. The new same-size edit case shows the hash is required. Preserve file identity, timestamps, attributes, link handling, Windows name rules and the detection of changes after review.
- [x] Add a [quick check](BENCHMARKING.md#quick-check) that compares two builds in under a minute, and replace the [verdict rule](BENCHMARKING.md#comparing) that reported false regressions.
- [x] Benchmark the CPU stages of Compare and the client on [generated data](BENCHMARKING.md#generated-data) with 100,000 entries. Count the engine's I/O calls as a check that does not depend on timing. Remove the 15.6 ms steps in desktop comparison times, which came from the benchmark client.
- [x] [Shrink comparison results and speed up JSON](BENCHMARKING.md#smaller-comparison-results). For 100,000 changes the engine and client now need 1.0 s instead of 4.0 s for them.
- [x] [Shorten reconciliation](BENCHMARKING.md#faster-reconciliation). For 100,000 files it takes 0.19 s instead of 0.59 s when all changed, and 0.70 s instead of 1.28 s for a first comparison including saving archives.
- [x] [Reduce the file system calls of a first comparison](BENCHMARKING.md#fewer-calls-per-hashed-file) from seven to four per file. It takes 0.98 s instead of 1.62 s for 10,000 files per side. The extra calls of automatic parallel reads are the fixed cost of the SSD query.
- [x] Profile an unchanged comparison and [load the fingerprint cache on demand](BENCHMARKING.md#loading-the-fingerprint-cache-on-demand). For 10,000 files per side it takes 0.17 s instead of 0.23 s.
- [x] [Load archives faster](BENCHMARKING.md#decoding-archives-in-place). Decoding one of 100,000 files takes 132 ms instead of 225 ms, and an unchanged comparison of 20,000 files per side 13% less time.
- [ ] Decide whether building an archive's sorted folders [without comparing names again](BENCHMARKING.md#decoding-archives-in-place) is worth a map of our own. It would take about another 40 ms off each 100,000 files.
- [ ] Measure the [new file check](BENCHMARKING.md#fewer-calls-per-hashed-file) on the USB hard drive, over SMB and with cold metadata. The SATA drive showed no slowdown when warm. The USB drive's volume was repaired on December 22, 2026.
- [ ] Establish local baselines at 10,000 and 100,000 files per side. Include first comparison, unchanged, 1% changed and a separate large result list. Distinguish fresh writes, warm rereads and cold NTFS metadata. Keep Defender and ordinary drive policies enabled. Record hashes, memory, medians and spread. The [NVMe baseline](BENCHMARKING.md#desktop-comparison-baseline-at-10000-and-100000-files) covers fresh and warm runs at both sizes. [Paired runs](BENCHMARKING.md#listing-directories-without-short-names) cover fresh and warm runs at 10,000 files on the USB and SATA HDDs. Next, run `bench_compare.py --cache both` from an elevated prompt for cold metadata on all three drives. Warm runs cannot show what the hard drives cost. At 100,000 files with every file changed, engine and client together peak at about 1.5 GB. An earlier run with the same phase was stopped because the computer was low on memory. Close other applications or omit `--dense` at that size.

## 2. Distribute a preview build

- [x] Give releases a version of their own, in [gui/VERSION](../gui/VERSION). The window title, copied reports and the program's properties show it. Reports add the engine's version and, from CI, the Git revision.
- [x] Produce a [portable zip](../INSTALL.md#portable-zip) from a clean checkout in CI, and [start it on a second machine](TESTING.md#ci-and-the-portable-zip--december-24-2026) that built nothing.
- [x] Try that zip on another PC. It worked well on December 24, 2026. The Windows version wasn't noted.
- [x] Publish [0.1.0-preview.1](https://github.com/t-milan/unison/releases/tag/v0.1.0-preview.1) as a GitHub pre-release on December 24, 2026, built by CI from `8718d2c3`. It is unsigned, and the [acceptance criteria](#9-windows-preview-acceptance-criteria) below are still open.
- [ ] Sign the executables so that Windows identifies the publisher instead of showing an unrecognized app warning. Decide who holds the certificate and how CI signs without exposing it. Record the SmartScreen behavior of a fresh download.
- [ ] Decide whether the preview needs an installer, Start menu entry or winget package, or whether a portable folder is enough. Settings and state must survive replacing the folder with a newer build.

## 3. Make the plan clear before Sync

- [x] Show the [sync plan](USER_GUIDE.md#review-changes) across all pairs, with counts and transfer estimates per destination. Flag hidden actions and deletions, offer **Show all changes** and require an explicit choice before including hidden actions.
- [ ] Walk through a mixed multi-pair plan with a new user. Check whether the distinction between one folder action and its children is clear, especially when the engine limits the listing. Decide how to inspect the remaining children before accepting a large folder deletion.
- [x] [Count everything](TESTING.md#remaining-items-of-a-folder--december-24-2026) that the review doesn't list in a folder.
- [x] [Ask once](USER_GUIDE.md#large-deletions) before a Sync that deletes at least 100 files and folders. See the [checks](TESTING.md#question-before-large-deletions--december-24-2026).
- [x] [List everything in a folder](USER_GUIDE.md#list-the-rest-of-a-folder) on request. See the [checks](TESTING.md#listing-the-rest-of-a-folder--december-24-2026).
- [x] [Count excluded files](USER_GUIDE.md#large-deletions) that are deleted with their folder. See the [checks](TESTING.md#excluded-files-in-deleted-folders--december-24-2026).
- [ ] Try the question before large deletions on real folders, including a USB hard drive, where two seconds may be too short to count excluded files. Then settle the [open questions](adr/0016-large-deletion-review.md#open-questions), such as whether search should cover files that aren't listed.
- [ ] Warn about overlapping pairs. Estimate space for staging and state files per volume. Space estimates must never replace error handling during writes.
- [x] Show [comparison and transfer progress](USER_GUIDE.md#follow-progress), including elapsed time, phase, path, entries checked, active pair and overall transfer progress. [Cancellation and lock checks](TESTING.md#comparison-and-transfer-progress) cover live scan and transfer interruptions.
- [x] Show a [sync progress window](USER_GUIDE.md#the-progress-window) with a time estimate, item counts, speed charts and **Pause**. The charts are VeloUI's `TimeChart`. [Checks](TESTING.md#sync-progress-window) cover the tracker, the window and a live sync.
- [x] Publish VeloUI's `TimeChart` on its `master` branch, so that other clones can fetch the submodule commit.
- [ ] Try the progress window on screen with real jobs: a USB hard drive, thousands of small files, several pairs and displays at different scales. How often is the estimated range right, and are the slowdown explanations?
- [x] [Test stalled reads, writes and desktop IPC](TESTING.md#stalled-comparisons-and-transfers) with disposable data. Keep Sync cancellation cooperative and allow Compare to restart an unresponsive engine.
- [x] [Bound Windows directory and device queries](TESTING.md#stalled-comparisons-and-transfers). Discard incomplete listings and fall back to serial reads if the optional SSD query stalls.
- [ ] Profile the [extra 63 ms on 1,000 unchanged folders per side](TESTING.md#stalled-comparisons-and-transfers). Check whether reusing worker resources can lower the cost while keeping cancellation and the outstanding request limit.
- [ ] Measure how long Windows takes to finish archive writes and renames during a device stall. Check recovery after a failed commit before changing cancellation during installation.
- [ ] Walk through a slow USB HDD comparison and sync in the desktop window. Check cancellation while opening folders, listing directories, flushing state or preparing a large result, and lock release on window close. Measure the longest gap between updates on healthy drives. Is 30 seconds an appropriate default for stalled file I/O on removable media?

- [x] [Repeat renames and moves](USER_GUIDE.md#repeat-renames-and-moves) on the other side without copying or reading, as an option that is off by default. See the [checks](TESTING.md#renames-and-moves).
- [x] Repeat the rename of a [folder that also changed](TESTING.md#renamed-folders-that-also-changed), then sync only the differences inside. After a failure in between, the next Compare finds the rest at the new name.
- [ ] Next for renames: recognize a folder that was moved into a folder that is itself new. The new folder has to be created first, and a deleted parent must stay until the move is done.
- [ ] Excluding a renamed folder saves a rule for its old name, so the next Compare offers to copy it under the new one. Should the rule cover both names?
- [x] Make a rename [easier to tell from a copy](USER_GUIDE.md#repeat-renames-and-moves) in the review: its own label and colour, and one row for a folder.
- [ ] After some use, decide whether renames need their own button under **Show**, and whether copied and deleted folders should be collapsible too.
- [ ] Try more renames on real folders. A [first one](TESTING.md#renames-and-moves) worked on a USB hard drive. When is the option reliable enough to be on by default?

## 4. Make mistakes recoverable

- [x] Support [Windows volume labels](USER_GUIDE.md#use-a-drive-name) in local roots. Keep history across letter changes, reject ambiguous names and preserve review locks. See [drive label tests](TESTING.md#windows-drive-labels).
- [ ] Verify a labeled job after a physical USB remount with another letter. Check that a deletion still propagates in the intended direction and a replacement with the same label fails the directory identity check. Should Browse offer to save a label automatically?
- [x] Keep files that Sync [deletes or replaces](USER_GUIDE.md#deleted-and-replaced-files) in the Recycle Bin, on by default in the desktop. See [ADR-0015](adr/0015-recycle-bin.md) and the [checks](TESTING.md#recycle-bin).
- [ ] Should each side of a pair have its own folder for files that the Recycle Bin can't take? With one folder, two network drives mean copying between them. The Recycle Bin setting itself stays one per job, because Windows already has a size and an off switch for each drive. Check that turning a drive's bin off there shows up in the plan.
- [x] Try the Recycle Bin on a hard drive and on a USB stick. It [worked on both](TESTING.md#recycle-bin).
- [ ] Try the Recycle Bin with a sync that replaces thousands of files. Can it take less than 30 ms per file? What does Windows remove when a large item fits the bin only without the older ones?
- [ ] Check how the inherited `backup` preferences interact with [desktop profile support](adr/0011-desktop-profile-compatibility.md). Keeping a copy must not weaken staging, identity checks or archive commit.
- [ ] Test physical USB unplug and reattachment during Compare and Sync, including a different drive assigned the original letter. Exercise volume mount points, sleep, hibernation, abrupt exit and locked files.
- [x] Keep a [completion report](USER_GUIDE.md#after-a-sync) across comparisons, with completed, failed and unstarted work per pair and actionable errors. [Checks](TESTING.md#completion-report-and-errors) include a live sync with failures.
- [x] Mark a job with [unsaved changes](USER_GUIDE.md#save-changes-to-a-job) and ask before losing them. See the [checks](TESTING.md#unsaved-changes).
- [x] Ask before **Save As** replaces another job and before the window closes during a sync. See the [checks](TESTING.md#replacing-a-job-and-closing-during-a-sync).
- [ ] Keep the last outcome of each saved configuration across restarts and show it in the list. Decide where to store it and for how long, since reports contain file names.

## 5. Explain errors without jargon

- [x] Open the [blank default profile](MIGRATION.md#profiles) as a new folder pair. Keep real profile restrictions in place.
- [x] For other profiles the desktop cannot open, identify the unsupported setting or incomplete folder pair in the warning. Keep the [profile compatibility checks](adr/0011-desktop-profile-compatibility.md) on load and save.
- [x] Rewrite [common desktop errors](TESTING.md#completion-report-and-errors) to say what happened, whether anything changed and what to do next. Cover locks, identity changes, disconnected drives, full disks, locked files, Windows name problems, collisions and archive checks. Keep the technical detail available for bug reports.
- [ ] Read the new messages with a first-time user. The engine's prompts for large deletions, its warnings, and errors from saving a configuration, changing a direction or showing a diff still use the original text. Windows reports an open file and a missing permission alike, so one message covers both. Can the app tell them apart?
- [x] Offer [comparison methods](USER_GUIDE.md#choose-how-files-are-compared) and an ignored time shift in the desktop. [Checks](TESTING.md#comparison-methods) cover trusted files that differ and edits after Compare.
- [ ] Try the comparison methods on real folders: a full first comparison and sync of existing copies on a USB hard drive (the [first attempt](TESTING.md#comparison-methods) read files that only one side had), and a FAT32 drive across a daylight saving change. Should a file trusted by time and size be marked as unread in the review, and should the app suggest a full check after some time?
- [ ] List the settings a desktop user needs that are currently [CLI-only](MIGRATION.md#profiles), such as case sensitivity, links and `follow`. Decide which belong in the desktop and how each applies to multiple pairs. Update [ADR-0011](adr/0011-desktop-profile-compatibility.md) for any change.
- [ ] Walk through the [user guide](USER_GUIDE.md) as a first-time user and remove steps that require knowing Unison terms such as archives or `lk*` files.

## 6. Speed up comparison and review

- [x] [Compare the existing and official BLAKE3 implementations](BENCHMARKING.md#first-comparison-with-official-blake3). The official library roughly doubled in-memory throughput for large inputs and reduced warm first comparison times for multi-MiB files by 19–38% on the test PC.
- [x] [Overlap independent Windows disk reads and ship official BLAKE3](TESTING.md#independent-drives-and-official-blake3). Check disk extents and bus type, keep ambiguous pairs sequential, and preserve review locks, rechecks and cancellation.
- [ ] Measure elapsed time on idle, cold SATA and USB HDDs with disposable, photo- and video-sized files. Compare automatic and disabled parallel reads on the same build, recording how much data is present on each side. Check mixed SSD/HDD pairs and drive removal during an overlapping scan.

- [ ] An unchanged 100,000-file NVMe comparison took 11.8 s. [Listing directories without short names](BENCHMARKING.md#listing-directories-without-short-names) saved about 18% on NVMe and 20% on the USB HDD. It saved nothing on the SATA HDD, whose volume creates no 8.3 names. Compare now [reads metadata from directory entries](BENCHMARKING.md#reading-metadata-from-directory-entries), which cut the same comparison to 1.9 s and unchanged 10,000-file runs by 71–77% on all three drives. The `openeachfile` preference, also a desktop setting, opens each file as before for folders with hard links changed through another name. Sync's checks always open each file. Next, measure cold metadata on the hard drives from an elevated prompt, and test exFAT and ReFS volumes, which should fall back. Decide whether the desktop should also offer an occasional full check. A folder copy in which every file is refused [no longer leaves an empty destination folder](TESTING.md#completion-report-and-errors).
- [ ] Cover NVMe, SATA HDD and USB HDD, same-drive and cross-drive pairs. Alternate pinned builds over the same disposable trees. Stress-test one million files per side.
- [ ] The [compare-stage patch](BENCHMARKING.md#timing-compare-stages) times each engine stage. [At 100,000 files](BENCHMARKING.md#where-compare-spends-its-time), archive and fingerprint cache loading take about 1 s of an unchanged scan. With every file changed, JSON generation and sending take 2.2 s, and the client needs another 1.8 s. Each side holds about 7 KiB per difference. Profile archive loading, sorted name maps, allocations and matching-file summaries. A first comparison hashes each 32-byte file in 103 µs, mostly opening and closing it. Keep changes that improve the full comparison and verify each affected drive class.
- [x] Show **Overview** as a [tree of folders](USER_GUIDE.md#overview) that expand and collapse. See the [checks](TESTING.md#overview-as-a-tree--december-24-2026).
- [ ] Make filtering, sorting and scrolling responsive with 100,000 differences. Rows are now [formatted on demand](BENCHMARKING.md#review-rows-on-demand). The headless view shows 100,000 results in about 160 ms and sorts them in about 90 ms. Next, measure first paint, painting, scrolling, input latency and cancellation in the actual window. Include grouped paths, subfolders, matching files, conflicts, multiple pairs and decisions made while filters are active.
- [x] [Return only the edited items](BENCHMARKING.md#changing-one-direction) from `set_direction`. With 20,000 differences, changing one takes 28 ms instead of 281 ms. Nearly all of the rest is the presenter rebuilding its totals, folder tree and rows. Update those in place if larger lists feel slow.
- [ ] Decide how to expose matching files beyond the current 5,000-entry IPC sample. Keep totals accurate. Any wire change needs both clients, live tests and [ADR-0005](adr/0005-ipc-json-rpc-protocol.md).

## 7. Improve local transfers and storage coverage

- [ ] Repeat the [file property measurements](BENCHMARKING.md#fewer-path-lookups-when-setting-file-properties-2026-12-11) on pinned builds. Profile local rename and destination rechecks. Include same-size edits with restored modification times. Preserve exclusive staging and fresh identity checks.
- [ ] Measure locality, buffers, sequential reads and unnecessary rereads. Include device flush time. Compare same-spindle work, two independent HDDs, both SSD/HDD directions, SSD pairs and USB devices.
- [x] [Measure isolated hashing](BENCHMARKING.md#parallel-file-fingerprinting) with one, two and four workers. Four workers processed warm 32-byte files 2.65–2.77 times as fast on NVMe.
- [x] Add [parallel reads during Compare](USER_GUIDE.md#windows-folders) (`parallelhash`), first as an opt-in. Up to four workers read small new files while the scan thread keeps cache updates, logging, errors and callbacks. A warm first comparison of 10,000 files on NVMe took [1.9 s instead of 2.8 s](BENCHMARKING.md#parallel-reads-during-compare). Unchanged comparisons are unaffected.
- [x] [Measure `parallelhash` on a cold USB HDD](BENCHMARKING.md#parallel-reads-during-compare). With 256 KiB files a first comparison took 40.0 s instead of 24.0 s. With 32-byte files stored in the MFT it was 47% faster. Keep small-file read-ahead off by default within each HDD.
- [x] [Enable parallel reads per root](USER_GUIDE.md#windows-folders) when Windows reports no seek penalty. Remote, removable and unidentified volumes stay serial. `parallelhash = false` or the desktop checkbox turns it off, and `true` forces it. Freshly written files on NVMe compared in [22 s instead of 89 s](BENCHMARKING.md#parallel-reads-during-compare).
- [ ] Check what USB SSDs, SD card readers, Storage Spaces and BitLocker volumes report for seek penalty and physical drive identity. Test cancellation during a blocking read on a slow device. Keep sessions and Sync checks sequential.
- [ ] Run real exhaustion tests on a size-limited disposable volume, including directory replacement and archive commit. Check retry, preservation of originals and suppression of pending deletions.
- [ ] Decide when to remove the [staged copy left by a refused install](TESTING.md#next-regression). Scans skip it, and it stays until the same path is transferred again. That may never happen if the user keeps the destination's version of a conflict. Removal must not touch a staging entry that a running or interrupted transfer still needs.
- [ ] Publish verified NTFS and exFAT behavior, including timestamp precision and directory identity across remounts. Decide whether to offer independent read-back verification given the [limits of inline hashing](adr/0012-copy-verification.md).

Keep review-time locks, profile restrictions, root checks, stale destination checks and coherent archive recovery throughout. Use disposable replicas and isolated state for every experiment.

## 8. Accessibility and display

Most of this work belongs in VeloUI, because its controls are shared by every app built on it. Test the fixes here as their first real-world use.

- [ ] Check whether Narrator and NVDA can read the window. The desktop draws its controls through SDL and VeloUI, and no UI Automation provider has been found. Decide whether the preview requires screen reader support or documents it as a limitation.
- [ ] Verify keyboard-only use of every command, including folder selection, review, filters, conflicts and confirmation prompts. Check visible focus.
- [ ] Verify 100–200% display scaling, moving between monitors with different scaling, Windows contrast themes and text size settings.

## 9. Windows preview acceptance criteria

- [ ] Pass Windows engine, recovery, profile, filesystem, desktop and live IPC tests. Publish tested storage, performance results and remaining limitations.
- [ ] Install the signed portable bundle on a clean PC. Walk through the [user guide](USER_GUIDE.md) and [migration guide](MIGRATION.md) on disposable data. Verify large-tree responsiveness, direction changes, filtered and hidden actions, conflict and deletion prompts, restoring a deleted file, cancellation, partial completion and retry.

## 10. Later options

Consider history, drive-arrival triggers, Task Scheduler, watcher-assisted comparisons and the NTFS USN Journal. Any incremental scan needs a full-scan fallback when history is incomplete or identity changes. Decide how unattended jobs would handle conflicts and deletions before enabling automation. Recoverable deletions from section 4 are a prerequisite.

## Deferred beyond the local preview

Maintain existing compatibility checks and CI coverage. Independent SMB server measurements and outages, SSH validation, socket policy, remote protocol and rsync changes, Linux-specific work, cloud placeholders and expanded upstream compatibility are outside this milestone. See [deferred verification](TESTING.md#deferred-ssh-verification) and [previous staging measurements](BENCHMARKING.md#staging-and-installation-costs).

Check the working tree and recent commits before assuming a change is published. Keep next steps here, completed work in [History](HISTORY.md), evidence in [Testing](TESTING.md) and user-visible changes in the [changelog](../CHANGELOG.md).

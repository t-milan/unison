# veloUnison changelog

## Unreleased

- Sync now [asks before it deletes 100 or more files and folders](docs/USER_GUIDE.md#large-deletions), once for all folder pairs. It names the largest folders and says whether they go to the Recycle Bin. Files that your rules exclude are deleted with their folder, so they are counted and mentioned too. **Review deletions** shows just those, and cancelling keeps the comparison. Before, it asked only if a whole folder had been emptied, and cancelling meant comparing again. The setting is still **Confirm before large deletions** (F8).
- The review can now list [everything in a folder](docs/USER_GUIDE.md#list-the-rest-of-a-folder) that is to be copied or deleted. Open the last row, such as **... 1,001 more items**, or a subfolder. In a folder to be deleted, files that were added or changed there are marked.
- The review now says correctly how much of a folder it doesn't list. Before, 300 files in three subfolders could appear as "3 more items", and a deleted folder that had also changed showed only the changed files. **Overview** and the totals of each side count these files too.

## 0.1.0-preview.1 · December 24, 2026

The [first public preview](https://github.com/t-milan/unison/releases/tag/v0.1.0-preview.1), with all changes since the fork from upstream Unison 2.54.0. The engine's version string `2.54.0-fork` covers multiple development revisions. Record the Git revision when comparing builds.

### Compatibility

- Remote synchronization now requires sync protocol 7 for drive and share failure handling. Both ends must support Windows link kinds and recheck reviewed paths. New archives carry a symlink feature marker that older builds refuse. Windows directory archives gain a [directory identity](docs/MIGRATION.md#windows-directory-identity) on the next commit. Earlier builds refuse these archives. Back up the state directory before upgrading.
- Remote sync now requires a matching veloUnison handshake before comparison. [Upgrade both ends together](docs/MIGRATION.md#upgrading-a-remote-pair), including earlier builds of this fork. Existing format 25 archives remain usable.
- Archive format 25 incorporates BLAKE3 and Unicode 16. Older archives do not provide a common synchronization history for this format. Read [Migration](docs/MIGRATION.md) before switching.
- The Windows desktop app replaces the GTK and macOS frontends. The engine requires OCaml 5.2+ and Dune. Linux remains a CLI and server target.

### Desktop and engine

- **Overview** is now a [tree of folders](docs/USER_GUIDE.md#overview) that expand and collapse, still with the share, items and size of each. It starts with the top folders instead of listing every folder, and open folders stay open when you change a direction or compare again. The panel is a little wider.
- veloUnison now has a version of its own, starting with **0.1.0-preview.1**. The window title and copied reports show it. The window is now named veloUnison instead of Unison.
- Files and folders that Sync deletes, and the old versions of files it replaces, now go to the [**Recycle Bin**](docs/USER_GUIDE.md#deleted-and-replaced-files) of their drive. This is on by default in the desktop app, also for existing jobs, and can be turned off per job (F8). The plan says how many go there and how many can't, for example on a network drive. Those are deleted permanently as before, unless you choose a folder for them. **Last sync** says how many files were kept and opens the bin. The command line has the same as `recyclebin` and `recyclefolder`, off by default.
- [**Repeat renames and moves**](docs/USER_GUIDE.md#repeat-renames-and-moves) (F8, off by default, experimental) renames a file or folder on the other side instead of copying it again and deleting the old one. It recognizes a renamed file without reading it, also with **Time and size**. The review shows both names in one purple **Rename** row, with a folder's contents hidden until you open it. If something in the folder was also changed, added, removed or renamed, only that is synchronized after the rename and listed below the row. This is Unison's `moves-experimental` preference, which profiles for the desktop can now contain.
- [**Comparison settings**](docs/USER_GUIDE.md#choose-how-files-are-compared) (F6) choose how Compare decides that files are equal. **Automatic** works as before. **Time and size** skips reading new files that have the same time and size on both sides or exist on one side only, which makes the first comparison of existing copies much faster. **File content** reads every file every time.
- A job with [unsaved changes](docs/USER_GUIDE.md#save-changes-to-a-job) is now marked, and the app asks whether to save before you open another job, start a new one or close the window. Double-clicking the open job compares it with your changes. Before, it went back to the saved settings without saying so.
- **Save As** asks before replacing another saved job. Closing the window during a sync asks first, then waits for a safe stopping point. Before, the engine was ended after half a second.
- Excluding an item saves only that rule. Other unsaved changes to the job are no longer saved along with it.
- Fixed a use of freed memory while the app exits.
- **Ignore time shift** treats modification times that differ by exactly one hour, or other amounts you list, as equal.
- Excluding a folder from the comparison results now removes everything below it. If the folder existed on both sides, its contents stayed in the list and were still synchronized until the next Compare.
- The time remaining is no longer hours too long when a sync starts with a few large files and many small ones follow. Checking a large file is no longer reported as a stall.
- After a sync, [**Last sync**](docs/USER_GUIDE.md#after-a-sync) shows what was completed, failed, skipped or not done for each folder pair. It opens by itself after a failure and stays available when you compare again. **Copy report** includes the technical details.
- Common errors now say what happened, whether your files changed and what to do next. The engine's message is shown underneath.
- Choosing a configuration that only works from the command line names the settings and lines the desktop can't use.
- A folder copy in which no file could be copied no longer leaves an empty folder on the other side.
- Synchronize opens a [progress window](docs/USER_GUIDE.md#the-progress-window) with the overall percentage, estimated time remaining, data and item counts, the current file, and live charts of transfer and processing speed. It says why a sync is slow when it can tell. **Pause** holds a sync and **Resume** continues it.
- Windows jobs can [find a drive by volume label](docs/USER_GUIDE.md#use-a-drive-name) with `[Storage]:\test` or `[Storage]\:\test`. Labeled jobs keep their own history across drive-letter changes. A missing or ambiguous label stops the comparison.
- Changing the direction of an item or leaving it out is [much faster](docs/BENCHMARKING.md#changing-one-direction) in a long list. With 20,000 differences it took 28 ms instead of 281 ms.
- Comparing folders with few or no changes is [faster again](docs/BENCHMARKING.md#decoding-archives-in-place). With 20,000 files per side on an NVMe drive, an unchanged Compare took 259 ms instead of 298 ms.
- [Comparing folders with few or no changes is faster](docs/BENCHMARKING.md#loading-the-fingerprint-cache-on-demand). With 10,000 files per side on an NVMe drive, an unchanged Compare took 174 ms instead of 226 ms.
- [A first comparison is about 40% faster](docs/BENCHMARKING.md#fewer-calls-per-hashed-file) on an NVMe drive with 10,000 small files per side, because each new or changed file is opened once instead of twice.
- [Reconciling many files is faster](docs/BENCHMARKING.md#faster-reconciliation). With 10,000 changed files per side on an NVMe drive, Compare took 352 ms instead of 392 ms.
- Comparisons with many differences appear sooner and use less memory. With 10,000 changed files per side on an NVMe drive, Compare took [403 ms instead of 691 ms](docs/BENCHMARKING.md#smaller-comparison-results). The row tooltip now shows dates and sizes in the same style as the list. The desktop and engine must come from the same build.
- The desktop shows the last update after five quiet seconds during Compare or Sync. Large requests to a busy Windows engine no longer block the window while waiting for pipe space. [Cancel](docs/USER_GUIDE.md#follow-progress) can restart a stuck comparison. Sync checks for cancellation before transfers, during large file rechecks and again before deletions.
- On Windows, folder listings and checks of folder identity and case sensitivity time out after 30 seconds without progress. The engine discards incomplete listings and stops the job. If drive detection takes more than a second, Compare reads files one at a time.
- Windows also tries to interrupt stalled file reads, copies, metadata changes and disk flushes. A storage timeout stops the job so pending deletions stay pending.
- The Windows [progress display](docs/USER_GUIDE.md#follow-progress) shows elapsed time, comparison phases, paths and entries checked. Sync shows the current path and pair progress alongside an overall bar for multi-pair jobs. Cancelling between pairs prevents the next transfer from starting.
- Windows Compare can read both folders at once when Windows confirms they use different physical disks. Shared and unidentified disks keep sequential folder scans. Turn off **Read separate drives and small SSD files in parallel** to disable both optimizations.
- On SSDs, Windows Compare reads up to four new files of up to 1 MiB at once. A first comparison of 10,000 fresh files on NVMe took [22 s instead of 89 s](docs/BENCHMARKING.md#parallel-reads-during-compare). See [Windows folders](docs/USER_GUIDE.md#windows-folders) for details.
- Switched to the official BLAKE3 C library for file and archive hashing. Existing 32-byte fingerprints and archives remain compatible. [Warm first comparisons](docs/BENCHMARKING.md#first-comparison-with-official-blake3) with files of 4–64 MiB were faster on the test PC.
- Selecting the empty `default` profile now opens the folder chooser without a CLI-only warning. It stays empty on disk until you save a pair.
- The Windows desktop guides folder selection and shows a [plan for each destination](docs/USER_GUIDE.md#review-changes). Search with Ctrl+F and reveal all changes with Ctrl+Shift+F. Synchronize warns about actions hidden by search, Overview or view filters. Enter in the search box no longer starts a transfer.
- Changing folders or comparison settings clears obsolete results. Saving a configuration keeps review decisions. Launching with `--profile` waits for saved configurations to load before comparing. After Sync the center column shows outcomes and F5 compares again.

- On Windows, Compare reads file sizes, times and attributes from folder listings instead of opening each file. An unchanged comparison of 100,000 files per side on an NVMe drive took [1.9 s instead of 9.7 s](docs/BENCHMARKING.md#reading-metadata-from-directory-entries). Windows can leave a listing out of date for a hard-linked file changed through another name, and for a file a program is still writing. Set the new `openeachfile` preference, or **Check each file directly when comparing** in the desktop settings, to open each file as before. Files are still checked again before Sync replaces them. Network shares, links and file systems without this listing always open each file.
- Compare lists Windows folders without reading legacy 8.3 short names. An unchanged comparison of 100,000 files per side took [18% less time](docs/BENCHMARKING.md#listing-directories-without-short-names) on an NVMe drive. A drive or share lost while Compare reads a folder now stops the comparison with a storage error.

- Windows can stage individual files in a protected temporary folder when copying to UNC shares. Sync took [16–23% less time](docs/BENCHMARKING.md#unc-file-staging) in four localhost SMB tests.
- Windows Sync opens an ordinary replica root once for its type and identity during each transfer path check. This reduces repeated metadata requests when updating many files.
- Sync rechecks Windows replica identity between operations. A drive letter reassigned during Sync could previously redirect a deletion into an unrelated folder. Recognized device and network I/O failures stop pending work. Reconnect the original storage and compare again.
- Windows pairs preserve file and directory symlinks even with missing targets. Sync rejects substituted links and changed destinations under explicit `follow` rules.
- Large comparison results appear, filter and sort several times faster. With 10,000 differences, the [first page of results](docs/BENCHMARKING.md#review-rows-on-demand) is ready in about 13 ms instead of 66 ms.
- Review two-way, mirror and update operations in a dual-pane desktop view. Compare up to eight folder pairs and reuse their scans during synchronization.
- Filter by path, size and time, inspect changes, override directions and cancel operations.
- Added integrity checks for saved archives and OS advisory locks. Buffered file transfers can hash data as it is copied.

### Stabilization

- Fixed [directory retries](docs/MIGRATION.md#interrupted-directory-copies) that could discard copied files during cleanup and report success. This affected ordinary filenames as well as case variants.
- Windows now requires verified case-sensitive directories for `ignorecase = false`. Earlier builds could silently lose one of two files differing only in capitalization during a directory copy. [Check existing pairs](docs/MIGRATION.md#windows-case-sensitivity) before resuming.
- Compare identifies [reserved Windows names and Unicode collisions](docs/USER_GUIDE.md#windows-folders). A scan error blocks a folder being transferred as one item on a Windows pair. Sync preserves configured root names and existing spellings during type changes and refuses to overwrite a newly occupied normalized destination.
- A full disk during copying now stops synchronization before a partial directory can replace the destination or pending deletions can run. A new comparison after a failed archive write uses committed history, even in the same process.
- Windows Compare and Sync stop if a tracked replica folder disappears or another folder takes its place. Restore the original folder and compare again. Emptying the original folder still produces deletions for review.
- Windows comparisons report junctions and volume mount points instead of walking into their targets. The engine rechecks directories before applying reviewed changes. Locked replacements now include guidance for retrying.
- Compare stops if a current archive has a damaged header or belongs to different roots. After an interruption, the engine checks that both staged archives belong to the same commit before replacing either main archive. Use matching builds at both ends.
- Windows remote transfers can resume from a verified partial file again. A damaged prefix is discarded before retrying.
- Cancelling a copy during its final progress update now stops the engine before it replaces the destination.
- First comparisons and scans with identical changes retain locks while other changes await review. An idle lock file may remain after the comparison closes.
- The three review panes stay aligned at the end of a long list. The right pane previously stopped 12 px lower than the others.
- Switching folder pairs preserves scan filters and lock ownership. Removing the last difference through an exclusion releases the comparison locks.
- Retained comparisons now keep their own peer capabilities, extended attributes, ACLs and temporary filenames. Closing a pair leaves other pairs' file handles and transfer queues alone.
- Switching comparisons preserves scan and transfer progress handlers. Peer warnings and status messages follow the active connection.
- Profiles with unsupported directives are CLI-only. Desktop saves use a temporary file and atomic replacement. Errors saving an exclusion are visible.
- The default Windows GUI build refreshes the bundled engine after engine-only changes.

See [engineering history](docs/HISTORY.md) for implementation details and [the roadmap](docs/ROADMAP.md) for work in progress.

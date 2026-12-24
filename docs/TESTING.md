# Testing veloUnison

See [Build](../INSTALL.md) for dependencies and [CI](../.github/workflows/CI.yml) for the Windows and Linux jobs. Use temporary replicas and a separate `UNISON` directory for manual tests. The dedicated self-test binary can perform destructive operations on its test roots.

## Repeatable checks

Run from the repository root with an initialized opam switch.

```sh
opam exec -- dune build @all
opam exec -- dune runtest --force
```

Use `opam exec -- dune runtest test --force` for the unit, Unicode, watcher, resilience and IPC suites without the internal engine self-test. Dune can cache successful tests unless forced.

On Windows, build the GUI in the same checkout after the engine. CMake refuses a build directory configured from another path. If the checkout moved, delete `gui/build` and configure again. Put builds of other revisions for comparison outside `gui/build`, for example under the system temporary directory.

```powershell
$build = 'gui/build'
cmake -S gui -B $build -G "MinGW Makefiles" -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Release
cmake --build $build -j 6
ctest --test-dir $build --output-on-failure -V
Get-FileHash "$build/bin/unison.exe", '_build/default/src/linktext.exe'
Get-FileHash "$build/bin/unison-fsmonitor.exe", '_build/default/src/fsmonitor/windows/watcher.exe'
```

Each pair of hashes should match. Check that the live engine test actually transferred files. CTest passes the Dune engine explicitly. Running the C++ test executable by itself without an engine can produce a skip.

## Where to add tests

| Area | Entry point | Coverage |
|---|---|---|
| Engine primitives | [unit_tests.ml](../test/unit_tests.ml) | Serialization, Unicode, checksums, locks, properties, session and domain isolation |
| Unicode 16 | [unicode_tests.ml](../test/unicode_tests.ml) | Every scalar, UTF-16LE, normalization, case folding and combining marks |
| Synchronization semantics | [test.ml](../src/test.ml) | Propagation, backups, renames, conflicts, atomic directories |
| Upstream comparison | [differential.py](../test/differential.py) | Separate CLI pairs, exit codes and exact trees against stock 2.54.0 |
| Process boundary | [ipc_tests.ml](../test/ipc_tests.ml) | Production engine, temporary state, JSON, prompts, competing processes, recovery |
| Interrupted operations | [resilience_tests.ml](../test/resilience_tests.ml) | Cancellation, abrupt exit, edits after comparison, retry and archive installation |
| Windows directory and drive queries | [win_read_tests.ml](../test/win_read_tests.ml) | Idle deadlines, cancellation, saturation, fallback and retry |
| Remote compatibility | [resilience_tests.ml](../test/resilience_tests.ml) | Client and server greetings, rejection before RPC, production CLI over pipes |
| Filesystem notifications | [fsmonitor_tests.ml](../test/fsmonitor_tests.ml) | Native watcher integration |
| Desktop | [GUI tests](../gui/tests/) | JSON, presenter, progress tracker, error texts and sync report, headless SDL view, progress window and dialogs, live engine client |
| Storage and performance | [Benchmarking](BENCHMARKING.md) | Workload setup, correctness checks, timing and raw measurements |

### Inherited self-tests

The upstream [self-tests](../src/test.ml) run locally under `dune runtest`. For just these tests run `opam exec -- dune runtest src --force`. After `dune build @all`, run `python test/socket_tests.py` to exercise the inherited suite over a local socket. The [runner](../test/socket_tests.py) isolates both peers' state, test roots and backup directories, limits runtime and checks both exits. It uses the dedicated `linktest.exe` at both ends. Never expose that test server on a network or use real replicas.

### Comparing with stock Unison

[CI](../.github/workflows/CI.yml) builds the CLI at the commit tagged `v2.54.0` (`b1a49141e7eb5334e31efcf4d08073c192d6c1ae`). To reproduce on Windows after `dune build @all`, use a fresh ignored build directory and PowerShell 7 with the local tag and MinGW make available.

```powershell
$dir = '_build/upstream-254'
New-Item -ItemType Directory -Path $dir -ErrorAction Stop
git archive --format=zip -o "$dir/stock.zip" v2.54.0
Expand-Archive -LiteralPath "$dir/stock.zip" -DestinationPath $dir
opam exec -- mingw32-make -C "$dir/src" tui
python test/differential.py --require-symlinks
```

For existing binaries use `python test/differential.py --stock PATH --fork PATH`. Use Python 3.10 or newer. [The harness](../test/differential.py) checks version strings, runs each step in a fresh CLI process with `fastcheck = false` and isolates replicas, home, state and backups per engine. It compares both exit codes and complete trees against explicit expectations, including file bytes and empty directories. It does not compare archive bytes, metadata, performance or UI output.

The 11 common steps cover two-way propagation, restarts, an equal-length binary edit, rename, deletion, file and directory replacements, two kinds of conflicts, manual resolution, restricted paths and ignored files. The separate Windows case requires a specific difference. Stock copies a dangling directory link as a file link. The fork must preserve both text and kind through restart. Without `--require-symlinks` this case can skip when the Windows account lacks creation privileges.

### Unicode reference

Dune runs [unicode_tests.ml](../test/unicode_tests.ml) over all 1,112,064 Unicode scalars, excluding surrogate code points. It checks round trips including all 11,172 Hangul syllables, comparisons and normalization stability. Each plane must also match a [reference digest](../test/unicode_reference.txt) covering NFD, NFC, folding, combining mark order and terminated UTF-16LE. U+0000 encodes the terminator and decodes to an empty string.

The [reference generator](../tools/unicode_reference.py) uses Python's Unicode 16 database and the [table generator](../tools/gen_unicode_tables.py) folding policy. The Python reference tests the OCaml implementation of that policy. It does not independently validate the policy itself. To reproduce with Python 3.14 run `python -B tools/unicode_reference.py` and inspect `git diff -- test/unicode_reference.txt`. Normal tests need no Python installation.

### Recovery fixture

`test_archive_recovery` snapshots two real archive generations. The old pair tracks empty roots. The new pair tracks a shared marker that now remains only on the left. The proposed direction distinguishes a new file from a deletion without applying either action.

| State on restart | Expected generation |
|---|---|
| Old mains, one staged archive | Old |
| Old mains, both staged | New |
| One new main, both staged | New |
| Both new mains, one staged file left during cleanup | New |
| No mains, both staged | New |

Each case scans twice in fresh processes, checks direction and cleanup, and verifies both replicas are unchanged. These tests model restart states. They do not simulate power loss, device write caching or a process killed during a system call.

Additional IPC cases damage the format line, supply a different format with a valid checksum, exchange the roots' archive files, remove one main and mix archives from separate commits. A complete staged set containing corruption or different commits must leave all main and staged bytes intact. The version transition case derives filenames using the current hash scheme with format numbers 24 and 25. It verifies first-scan direction and preservation of the other files. It does not run an older binary or decode a historical archive.

Run `opam exec -- dune exec test/resilience_tests.exe -- --recovery` for live local interruption and remote recovery. The pipe fixture first rejects a mixed pair, then restores a matching staged pair. After one replica's marker is removed, the recovered history must propose a deletion twice. The previous generation would give a conflict. Neither scan applies the proposal.

### Live interruptions

Run `opam exec -- dune exec test/resilience_tests.exe`. Each fixture uses disposable replicas and a private `UNISON` directory. Most retries start a new engine. The disk tests also exercise retries in the same process.

- Start from a shared file and replace it on the left. Interrupt the client after at least 1 MiB of progress by requesting cancellation or exiting without cleanup. Check the previous destination, inspect the staging file after abrupt exit, retry, compare bytes and scan again. A local filesystem clone may stage the entire file in one operation.
- Run those cases locally and in both directions through the shell transport. The test executable supplies the peer over pipes with rsync disabled for whole-file transfers. A server lock lets the parent wait for the peer to exit before retrying. Real SSH and network faults need separate coverage.
- Cancel at the final local progress callback. Separately edit the source or destination after scanning. A stale transfer must fail, with a conflict on restart if both replicas have changed.
- The `same-metadata` case rewrites the destination in place after scanning with bytes of the same length, then restores its whole-second modification time. Sync must refuse and keep the edited bytes. The next scan uses `fastcheck = true`, like the desktop, and must still report a conflict. Run `opam exec -- dune exec test/resilience_tests.exe -- --edits` for the three local edit cases only.
- Run `opam exec -- dune exec test/resilience_tests.exe -- --tree` to interrupt a three-file directory copy locally and over pipes. Add a stale file to the staging directory before retry. Check the destination names and bytes and require a clean restart. This catches [reversed cleanup order](adr/0008-retire-ubase-stdlib-forks.md#directory-retry-ordering).
- Exit at the first `archive-install` trace after rename and directory flush. Require both staged archives and exactly one updated main. Restart twice, checking recovery, cleanup and file contents. Only the test worker overrides the trace sink.
- Park a comparison with one RPC peer. Compare, sync and close another pair using a different `xferbycopying` value and a peer missing a test-only feature. Resume the first pair, check its feature and preference and verify both destinations.

### Disk space failures

Run `opam exec -- dune exec test/resilience_tests.exe -- --disk` for eight cases. The [test worker](../test/resilience_tests.ml) raises `ENOSPC` or its buffered-channel equivalent from progress and trace callbacks. The files, transfers, archive operations and restarts are real. The fixture never fills the host drive.

| Failure point | Required outcome |
|---|---|
| Second archive lock cannot open | Use a directory at the lock path to force an open error. Release the first lock and successfully rescan in the same process. |
| Local copy or download over pipes | Stop with recovery guidance. Preserve the previous file and defer an unrelated deletion until retry. |
| Child copy while replacing a file with a directory | Keep the file in place. A partial tree must never replace it on disk exhaustion. |
| Recovery log flush before a directory replacement | Remove the incomplete log created by this operation. Keep the destination intact and allow restart. |
| Second scratch archive before checksum | Preserve both main archives and completed file changes. Clean up scratch files and reconcile on restart. |
| Failed prepare followed by a live retry | Restore the destination's previous bytes. The next scan must copy the edited source to the destination. Reusing unsaved history reverses this direction. |
| Second main archive replacement | Keep both staged archives and one installed main. Recover the complete pair and clean up the install files. |

After retry, check final bytes, staging cleanup and another clean comparison with history. Actual volume exhaustion, delayed device errors and filesystem quotas still need separate testing.

### Rsync retries

Run `opam exec -- dune exec test/resilience_tests.exe -- --delta` for four cases. The full suite includes them. Each uses the built-in rsync algorithm over pipes with local transfer shortcuts disabled.

1. Start from a shared file just over 12 MiB. Replace two ranges totalling 2.5 MiB and exit the client at 4.5 MiB of logical progress. Require less than 2 MiB of RPC traffic to demonstrate block reuse.
2. Check the previous destination and the 4–5 MiB staged prefix. Leave it intact for the resume case. For the rebuild case, flip one bit near its end without changing its length.
3. Retry in a fresh process. Check the old destination during transfer. A valid prefix must reduce total RPC traffic below 2 MiB. A damaged prefix requires retransmitting all 2.5 MiB of changed data while keeping traffic under 4 MiB. These bounds apply to this fixture only.
4. Compare both files byte for byte, require staging cleanup and scan again in a new process. Repeat with the other end acting as sender.

The direct range tests in [unit_tests.ml](../test/unit_tests.ml) check zero and nonzero offsets, exact EOF and truncated input. A final byte comparison alone would miss a retry that silently discarded a valid prefix.

### Remote compatibility

After building the engine, run both focused checks from the repository root. Dune also runs both under `runtest`.

```sh
opam exec -- dune exec test/resilience_tests.exe -- --compatibility
opam exec -- dune exec test/resilience_tests.exe -- --cli _build/default/src/linktext.exe
```

- Seed real archives, edit one replica and exercise both roles against simulated upstream RPC v1, mismatched RPC, sync, archive, fingerprint and Unicode fields, and an overlong line without LF. The test pins the [expected wire format](adr/0013-remote-compatibility.md) independently of the engine.
- Require upgrade advice, byte-for-byte preservation of files and state, no client requests and a server rejection followed by EOF while the input pipe stays open. Also reject a server that advertises a matching contract but denies the client. Retry with matching engines and verify a clean rescan. The retained-pair case checks different optional feature sets.
- Run the production CLI against a simulated upstream peer. Expect exit code 3 and unchanged folders and profile with logging disabled. Then transfer the pending file between two production processes. The test executable substitutes for `sshcmd` and passes pipes to the server. The normal CLI can create its default profile and write logs at startup.

These checks exercise the synchronization protocol on one host. They do not run an upstream binary, establish an SSH session or simulate network loss.

### Windows filesystem tests

After building the engine, use PowerShell 7.3 or newer on Windows with a local NTFS temporary directory that supports junctions and distinct composed and decomposed filenames. Windows CI runs this separately from Dune.

```powershell
./test/windows_filesystem_tests.ps1
./test/windows_filesystem_tests.ps1 -Case 'junction*'
./test/windows_filesystem_tests.ps1 -Case 'symlink-*' -RequireSymlinks
./test/windows_filesystem_tests.ps1 -Case 'root-*'
./test/windows_filesystem_tests.ps1 -Case 'name-*'
./test/windows_filesystem_tests.ps1 -Case 'sensitivity-*' -RequireCaseSensitivity
opam exec -- dune exec test/resilience_tests.exe -- --roots
```

The [script](../test/windows_filesystem_tests.ps1) launches the production engine over IPC for each pair with its own temporary state. All junction targets are inside the test fixture and outside both replicas.

The symbolic link fixtures probe creation in the temporary directory. They report a skip if unavailable unless `-RequireSymlinks` is set. All external targets stay inside the fixture. The [inherited self-tests](#inherited-self-tests) check link creation support on both hosts before running the backup and dangling-link scenarios.

The case-sensitive fixtures use `fsutil.exe` on empty disposable folders only. If enabling the [directory flag](https://learn.microsoft.com/en-us/windows/wsl/case-sensitivity) fails, these fixtures report a skip unless `-RequireCaseSensitivity` is set. Ordinary Windows cases run without this capability. The remote case uses the `resilience_tests.exe` shell shim from `dune build @all` to run the production server on pipes.

- Change only the spelling of a directory and file. With default Windows matching, require no pending operations. Edit each side in turn and verify both local spellings and the new contents.
- On NTFS, check default collision handling and use `ignorecase = false` to copy, edit, delete and rename case variants independently. Refuse an ordinary destination locally and over pipes. Check a missing destination and a nested flag change before Compare and after reviewing a copy or deletion. Verify archive bytes and retry after restoring the flag.
- Reuse a staging directory with stale children interleaved among three ordinary names. Require the exact contents and a clean comparison. Separately refuse an incompatible staging flag or ambiguous staged siblings and retry after resolving the problem.
- Use extended paths for names ending in a dot or space. Check that errors quote the offending path and that renaming allows a clean retry. Keep device names synthetic in [unit tests](../test/unit_tests.ml), including extensions, spaces before extensions, superscript port numbers, console handles and legal lookalikes.
- Create both spellings of `café.txt` (NFC and NFD) or a pair of Deseret letters that fold together. Require both names and distinguishing Unicode values in Compare. Check that Sync skips the collision, still copies independent siblings and preserves previous history for a retry in both directions. Cover restricted paths, atomic directories and replacing a file with a directory.
- After Compare, create the alternate spelling at the destination. Check both directions, the original bytes and retry. Verify first-copy root spelling, a type change on a decomposed name and an NFC filename whose decomposed spelling exceeds the [usual component length limit](https://learn.microsoft.com/en-us/windows/win32/fileio/maximum-file-path-limitation).
- Copy, update and delete a Unicode filename under a path longer than 260 characters. Check the actual results and a clean scan after each operation.
- Update a writable file from a read-only source and then clear the bit on the next update. With `perms = 0`, preserve the destination’s read-only bit across content replacement.
- Hold a read handle denying replacement after Compare. Require a failed item, retry guidance and the original bytes. Release the handle, retry and check contents and staging cleanup.
- Check link text and file versus directory kind with default settings, disabled links, forced preservation and a Windows peer. Change just the kind of a dangling link. Verify explicit `follow` on files, directories and missing targets. Substitute a link before a copy or deletion, change a followed destination, and verify refusal, untouched targets and retry after restoration.
- Reject a junction at Compare, including one that replaces a file already in the archive. Substitute a junction after Compare for a destination parent during a copy or deletion, or a nested source directory during a tree copy. Verify the target stays unchanged, no partial tree is installed and the original operation succeeds after restoring the directory.
- Move a replica aside before the first scan, after a baseline, across a profile reopen and after reviewing a copy or a deletion. Repeat with another directory at the same path. Check both sides of a deletion, the error path and recovery instructions, unchanged main archive hashes, original data and successful retry. Keep complete staged archives until the original directory returns.
- Verify that an initially absent destination can receive its first copy, and that emptying the original directory still offers deletion review. Substitute a junction to the original root, then require rejection, unchanged history and successful retry. Check both update directions on single-file replicas.

The Windows-only `--roots` resilience cases move or replace a directory from a scan progress callback and substitute a peer directory after reviewing a deletion over pipes. They check untouched archive bytes and restart after restoration. These three cases also run under Dune on Windows.

### Windows drive labels

December 22, 2026. `dune runtest --force` passed, including 440 unit checks and 334 IPC checks with an unlabeled temporary drive. [Unit tests](../test/unit_tests.ml) use simulated drives to cover missing and duplicate labels, Unicode, both colon spellings, drive-letter changes and serial changes. All five CTest suites passed, including the live C++ transfer. The bundled engine and watcher hashes matched Dune.

To exercise the [live label transfer](../test/ipc_tests.ml), set `TEMP` in a test shell to an existing scratch directory on a uniquely labeled local drive and run the IPC suite after building. The test machine used these commands.

```powershell
$env:TEMP = 'D:\test'
.\_build\default\test\ipc_tests.exe .\_build\default\src\linktext.exe
```

The run on **Storage** passed 350 checks. It saved a label, resolved it to the test directory, rejected a same-folder pair, blocked a competing letter-based comparison during review, transferred a file and reopened with history. Separately, the bundled CLI copied in both directions between disposable folders on C: and D: with isolated state. After deleting one test file on C:, switching from `[Storage]\:\…` to `[STORAGE]:\…` propagated the deletion to D:. No physical drive was remounted or relabeled.

### Drive and share disconnects

After `dune build @all`, run the following from PowerShell on Windows.

```powershell
opam exec -- dune exec test/resilience_tests.exe -- --storage
./test/windows_filesystem_tests.ps1 -Case 'storage-*' -DriveTests
./test/windows_filesystem_tests.ps1 -Case 'storage-*' -LoopbackSmb
```

The [drive fixture](../test/windows_storage.ps1) temporarily assigns an unused letter to a disposable folder in the current logon session. It removes only the exact mapping it created. Windows CI requests `-DriveTests`. The optional `-LoopbackSmb` suite requires existing access to the temporary drive’s administrative share, such as `\\localhost\C$`. It leaves shares, permissions and network sessions alone.

| Fixture | What changes | Expected result |
|---|---|---|
| Local drive and localhost SMB, five cases each | After reviewing a copy or deletion, remove the mapping or point it at a different directory with identical files. Separately reconnect the original before Sync. | Refuse an absent or substituted root, preserve both main archive hashes and leave both directories intact. Accept the original ID, complete the change and reopen cleanly. |
| Two more localhost SMB cases | Point the test letter at a nonexistent share. Separately transfer in both directions using a UNC path. | Report an unverifiable root on the unavailable share and recover after restoration. Preserve history across a UNC profile reopen. |
| Three Windows [resilience cases](../test/resilience_tests.ml) | Swap the source or destination between two deletions, or the peer destination between two copies over pipes. | Keep the first completed action, stop before the second, leave the replacement and main archives untouched and retry after restoring the original. |
| Five transfer failures | Inject an I/O error during directory replacement, a timeout or a buffered network error during copying. On Windows also inject a lost share and a disconnected device, the latter during a receive over pipes. | Preserve the original destination, skip a pending deletion, give recovery advice and retry successfully after restart. |

Dune includes the mid-sync cases. The fault callbacks run in the test worker only. On this machine, the volume serial and directory index stayed stable across reattachment through both local and SMB mappings. The substitute directory had a different ID. These tests leave the disk mounted and the SMB server running. A change between a check and the following filesystem call can still race.

For hardware validation, use a dedicated removable volume and a separate test server with disposable replicas. Record filesystem, IDs and archive hashes. Repeat the copy and deletion scenarios across a safe eject and remount or a server disconnect. Test loss of the dedicated SMB connection with a transfer in progress. Check the surviving files, staging, locks, retry and next comparison. Record ID stability before changing [identity policy](adr/0014-windows-root-identity.md).

### UNC file staging

Run these opt-in checks with the same localhost share access as the drive tests.

```powershell
./test/windows_filesystem_tests.ps1 -Case 'storage-smb-staging-*' -LoopbackSmb
opam exec -- dune exec test/resilience_tests.exe -- --loopback-smb
```

- Check that matching and foreign archive hashes, case variants, aged files, a tracked file and a directory resembling the [experimental suffix](BENCHMARKING.md#testing-suffixes-in-the-engine) stay visible and intact. Only expired staging under the current archive hash may be removed. Check long read-only names.
- Lock the destination and inspect the pending payload inside the reserved folder. Retry after releasing the lock, then seed a partial file at the original staging path and retry again. Verify both replicas and a clean rescan.
- Crash during a file or directory transfer, cancel during copying and on the last chunk, and change the destination after Compare. Try to rename the live staging folder through the server's local path during cancellation. Require refusal, preservation of the old destination, and successful recovery or a conflict for the concurrent edit.
- Before generalising the loopback results, repeat on an independent SMB server. Check permissions and inheritance, including a share where file creation is allowed but directory creation is denied. Repeat the [production workloads](BENCHMARKING.md#unc-file-staging) and compare both phases.

## Excluded files in deleted folders · December 24, 2026

- `test_count_excluded` in [ipc_tests.ml](../test/ipc_tests.ml) counts excluded files, excluded folders with contents and an old temporary file, and checks that counting removes none of them. Together with the item's own count this equals what is on disk. A file excluded only after it was synchronized isn't counted twice. Run it with `folders` after the engine's path. `dune runtest --force` passed, including 511 unit and 5,281 IPC checks.
- The [presenter tests](../gui/tests/SyncPresenter_test.cpp) cover a count that is cut short, fails, arrives late or finds the plan changed, two pairs and an earlier engine. All 279 checks and all nine CTest suites passed.
- A throwaway program ran the real view, presenter and engine offscreen. Of 476 deletions, 403 were excluded files. The question appeared within 80 ms and accepting deleted all of them. 23 of 24 runs passed. One failed at its first copy, before any of this is used, while the engine suite was running. It had reached the program's own limit of 5 seconds. Its cause was not confirmed, and it didn't happen again with eight copies running at once.
- Not run: a slow or disconnected drive, a remote replica and the window on screen.

## Listing the rest of a folder · December 24, 2026

- `test_list_folder` in [ipc_tests.ml](../test/ipc_tests.ml) compares the listing with the files on disk for new, deleted, changed and renamed folders, a few entries at a time. It also covers name order, two sessions, a changed direction, a file added after Compare and refused requests. Run it alone by adding `folders` after the engine's path. `dune runtest --force` passed, including 511 unit and 5,260 IPC checks.
- The [presenter tests](../gui/tests/SyncPresenter_test.cpp) cover pages, partly listed subfolders, closing and searching, late and failed answers, an earlier engine and two pairs. The live C++ client test lists part of a folder. All nine CTest suites passed, and the bundled engine matched the Dune build.
- A throwaway program ran the real view, presenter and engine offscreen with 6,000, 300 and 50 files in deleted folders. All three could be listed and were then deleted. Pictures were checked in the light theme at 100% scale.
- Not run: the window on screen, folders with size or date filters, a remote replica, and folders with more than 6,000 entries in one level.

## Question before large deletions · December 24, 2026

- The [presenter tests](../gui/tests/SyncPresenter_test.cpp) cover 99 and more deletions, each answer, a late answer, two pairs, skipped and reversed actions, single files, renamed folders, long paths, an emptied folder and the setting turned off. The [view tests](../gui/tests/VeloSyncView_test.cpp) click each button. All 240 and 84 checks and all nine CTest suites passed.
- A throwaway program ran the real view, presenter and engine offscreen on disposable folders. Reviewing deleted nothing, accepting deleted 355 files and folders, and after emptying a folder the engine didn't ask a second time. The Recycle Bin was off for the deletions. Pictures of the question were checked in the light theme at 100% scale.
- Not run: the window on screen, the dark theme, other scales, and network drives. The engine did not change and its suite was not repeated.

## Remaining items of a folder · December 24, 2026

- A probe ran the bundled engine (SHA-256 prefix `f27d5942`) on disposable folders. The [proposal](adr/0016-large-deletion-review.md#context) lists what the review got and what Sync deleted.
- The [presenter tests](../gui/tests/SyncPresenter_test.cpp) use the engine's numbers from the first three cases. They also cover singular counts, complete and empty folders, a change of a folder's own properties and a renamed folder. All 220 checks and all nine CTest suites passed.
- Not run: the real window, and folders with size or date filters. The engine did not change and its suite was not repeated.

## CI and the portable zip · December 24, 2026

[Run 51513437718](https://github.com/t-milan/unison/actions/runs/51513437718) at `f7255edd` is the first one in this repository that passed. It used OCaml 5.5 on Windows Server 2022 with GCC 14, and on Ubuntu 24.04. Earlier results in this guide come from one PC.

- [portable_check.py](../test/portable_check.py) unpacked the zip on Windows Server 2025 with only Windows on PATH. The engine synchronized a file, the watcher answered, and the app opened its window, reached the engine and closed. The first zip failed there because the app needed `libwinpthread-1.dll`.
- Server 2022 rejected every folder chosen for old versions, since `Sys.file_exists` finds no `\\?\` path there. It does on Windows 11 build 26300. `test_recycle_bin` covers it. Use the functions in `System` or `Fs` for such paths.
- On Linux, `recyclebin` with a chosen folder crashed on a Windows-only call. The unit tests cover it.
- Tom tried the zip on another PC, and it worked well. The Windows version and any SmartScreen warning weren't noted, so Windows 10 and older versions of Windows 11 remain open.

## Overview as a tree · December 24, 2026

- All nine CTest suites passed. New view checks click chevrons, folders and keys in an offscreen window: open folders and the selection survive a rebuilt tree, collapsing over the selected folder selects the collapsed one, a folder selected from elsewhere is opened up to, and nothing expands while busy.
- VeloUI `75c187f` adds the levels and chevrons to its list view. Its own 844 tests passed, including the new ones.
- Tom tried the tree in the real window, and it worked very well. An offscreen picture was checked in the light theme at 100% scale.
- VeloUI's benchmark, run three times on each version, showed at most about 2% difference in the details view for lists that aren't trees.
- Not noted or not run: the dark theme, other scales, and a comparison with thousands of folders.

## Direction changes return only the edited items · December 24, 2026

- `dune runtest --force` passed, including 511 unit and 1,526 IPC checks. All nine CTest suites, `socket_tests.py` and `differential.py` passed. The bundled engine (SHA-256 prefix `8321b1bb`) matched the Dune build.
- New IPC checks compare the short reply with the same items of the whole list, for unordered and repeated indices, and reject bad ones. The C++ client is checked against the real engine, and the presenter also with an earlier engine's whole list.
- `bench_compare.py` now changes a direction after each comparison with differences and checks the row and totals.
- Not run: clicking in the real window, and jobs with several pairs beyond the automated tests.

## Archive decoding and Recycle Bin counts · December 24, 2026

- `dune runtest --force` passed, including 511 unit and 1,518 IPC checks. All nine CTest suites, `socket_tests.py`, `differential.py` and `paired_compare.py --expect serial` passed. The bundled engine (SHA-256 prefix `139d85dc`) matched the Dune build.
- New unit checks cover values cut off at every length, a value inside a larger buffer and strings around 64 KiB.
- **Last sync** left out the Recycle Bin when a job had one folder pair, and counted a pair's files again when everything in the next pair was skipped. Presenter and IPC checks now cover both.
- Not run: hard drives, SMB shares, cold metadata, and the report in the real window.

## Drive labels and faster comparisons merged · December 22, 2026

- With the performance work and [drive labels](#windows-drive-labels) together, `dune runtest --force` passed, including 507 unit and 337 IPC checks. All five CTest suites, `socket_tests.py`, `differential.py` and `paired_compare.py --expect serial` passed. The bundled engine matched the Dune build.
- Not repeated on the merged code: the live label transfer on a labeled drive and the timing runs.

## Loading the fingerprint cache on demand · December 22, 2026

- `dune runtest --force` passed, including 488 unit and 332 IPC checks. All five CTest suites, `socket_tests.py`, `differential.py` and `paired_compare.py --expect serial` passed. The bundled engine matched the Dune build.
- New unit checks cover a cache read at the first lookup, after a save and never, one kept through a scan without changes, and damaged and missing cache files.
- For the open-handle check below, `paired_compare.py --expect paired` passed with the SATA hard drive and the NVMe drive.
- Not run: the USB hard drive, because its volume needed repair at the time, SMB shares and cold metadata.

## Checking files through the open handle · December 22, 2026

- `dune runtest --force` passed, including 480 unit and 332 IPC checks. All five CTest suites passed, and the bundled engine matched the Dune build.
- New unit checks cover digests at read-size boundaries, metadata equal to `lstat`, and files that grew, shrank, got a new time or were replaced between the listing and the read. They also cover very recent changes and metadata from a different file.
- `socket_tests.py`, `differential.py` and `paired_compare.py --expect serial` passed.
- Not run: the hard drives, `paired_compare.py --expect paired`, SMB shares, cold metadata, and a link swapped in during a read.

## Faster reconciliation · December 22, 2026

- `dune runtest --force` passed, including 462 unit and 332 IPC checks. All five CTest suites passed, and the bundled engine matched the Dune build.
- New archive checks run in a child process with its own `UNISON` directory. They compare the archive with one updated a path at a time, for fixed cases and 2,000 random trees, and check the backup order, the spelling kept in the archive and update sizes.
- Integers encode to the same bytes as before at every size boundary.
- One difference was found and accepted. If one folder listed two spellings of a name as matching files, the archive could keep the other spelling. A scan reports such names as errors, so they never get this far.
- Not run: a real 100,000-file tree, the hard drives and a remote root.

## Compact comparison results · December 22, 2026

[Protocol version 2](adr/0005-ipc-json-rpc-protocol.md#items) changed the item format and both JSON codecs.

- `dune runtest --force` passed, including 444 unit and 332 IPC checks. New checks cover members left out of items, index 0, integer and whole-number encoding, and arrays encoded one element at a time.
- All five CTest suites passed: 31 JSON, 110 presenter, 47 view and 24 live engine checks, and the large review. The bundled engine matched the Dune build.
- `bench_compare.py` checked every row's path, order, selection and direction for 10,000 real and 100,000 generated changes. It also ran the new client with the previous engine.
- `paired_compare.py --expect serial` and `bench_updates.py` passed with the new format.
- Not run: a real 100,000-file tree, the hard drives, and the new tooltip in the actual window.

## Benchmark harness · December 22, 2026

Checks of the [quick preset and new verdict rule](BENCHMARKING.md#quick-check) and [generated data](BENCHMARKING.md#generated-data) on NVMe, not elevated. The only engine source change exports two result functions for the benchmarks.

- The Python rank test matched brute-force enumeration on 200 random cases, including ties. `bench.exe --compare` matched Python on the same cases with each sample set split over two lines.
- With 4,000 simulated pairs of identical builds, the old rule gave a false verdict in 9.9% of comparisons at three samples each. The new test gave 0.9% at ten samples each.
- `--quick` with the same engine as both builds took 43 s and reported `within noise` for all three phases. Medians differed by less than 1%.
- A 1,500-file `--fresh --dense` run reported automatic parallel reads as 30% faster than disabled ones on first comparison, and no difference in the other phases.
- The `engine` suite checks its own counts: matching files, archived files, cached fingerprints and changed files. `--client-only` checks every row in the client.
- With one engine, the client that polled for results took 10% longer than the new one on unchanged and 12% on 1% changed comparisons. I/O calls were the same in all ten unchanged runs, and varied by at most ten (of 71,540) in ten first comparisons. The first 1% changed run after rewriting files made 356 more calls than the other nine.
- `dune runtest --force` passed, including 421 unit and 329 IPC checks. All five CTest suites passed, and the bundled engine matched the Dune build.
- Not run: elevated `--cache cold` and the hard drives.

## Last local verification · December 21, 2026

### Independent drives and official BLAKE3

Windows working tree based on `485766ec`. The separate Release build
under `gui/build/paired` kept an earlier running desktop session undisturbed.
After that session closed, the standard Release build in `gui/build/bin`
replaced the temporary bundle. All five CTest targets passed from `gui/build/tests`.
Its bundled engine and watcher matched Dune (SHA-256 prefixes `070256b0`
and `8ed8c516`). All five CTest targets passed, including 109 presenter,
47 view and 24 live C++ IPC checks. The engine suite passed 421 unit and
property checks, 329 IPC checks and 15 Windows query checks.

- [Unit tests](../test/unit_tests.ml) require two readers to enter before
  either returns. They check root order, per-root cache state, progress on
  the caller, cancellation cleanup, error attribution and fallback for
  missing, invalid or identical disk numbers. The [Windows read tests](../test/win_read_tests.ml)
  also check fallback when the optional probe cannot run.
- [Live fixture](../test/paired_compare.py) uses private folders and an
  isolated state directory. It checks that scan progress returns to the
  first root during overlapping reads, cancels, retries, syncs in both
  directions, verifies a clean rescan and checks a conflict with matching
  names, sizes and times. The harness checks serial mode separately.
  Automatic mode paired the internal SATA and external USB HDDs and a
  mixed NVMe/HDD pair. The reversed HDD order also passed. Two folders
  on the same NVMe disk scanned in sequence.
  Disabling parallel reads kept every pair sequential.
- Reopened an archive created by the earlier `feeb1a39` engine using the
  updated engine. Changed a 6,275,000-byte file, synced it, verified the
  exact bytes, then reopened the pair with the earlier engine and checked
  for zero differences. The [benchmark helper](bench/2026-12-21-blake3.py)
  also checked all 24 digest lengths against the previous implementation.
  Across six runs, hashing 64 MiB in 64 KiB updates took a median of 46.1 ms
  with the previous code and 23.1 ms with the official library.
- The Windows filesystem suite passed all 69 standard cases. The
  workstation tests did not exercise Linux, actual drive removal or a
  cold disk speed comparison.

For a scheduling check, substitute writable parent directories on two
independent physical disks for the first pair. Each invocation creates
and removes only its own test directories.

```powershell
python -B test/paired_compare.py --pair D:\ E:\ --expect paired
python -B test/paired_compare.py --pair _build _build --expect serial
```

### Diagnostic BLAKE3 comparison

Both [isolated builds](BENCHMARKING.md#first-comparison-with-official-blake3)
passed 415 unit and property checks each. Windows long-path fixtures ran
outside the sandbox. The [probe](bench/2026-12-21-blake3.ml) compared
24 input lengths from empty to 64 MiB, including chunk and read boundaries.
One-shot and streaming digests with 1,009-byte and 65,536-byte updates matched
within each build and across builds. The headless desktop harness completed
[180 scans](bench/2026-12-21-blake3-compare.jsonl) with isolated state and
disposable replicas. The shipped engine and desktop bundle were unchanged.

## December 20, 2026

### Stalled comparisons and transfers

Windows working tree based on `485766ec`, including the comparison watchdog, restart and directory query changes. The Release desktop bundle matched the Dune engine and watcher (SHA-256 prefixes `feeb1a39` and `04ab8f2f`). Full forced Dune tests passed, including 415 unit checks, 329 IPC checks, 14 Windows query checks and the storage failure and recovery cases. All five CTest targets passed, including 109 presenter, 47 view and 24 live C++ client checks.

- [Engine tests](../test/unit_tests.ml) use a 250 ms watchdog and real Windows pipes to block serial and worker reads and both directions of the copy loop. A separate thread closes the peer if cancellation fails. The [storage test](../test/resilience_tests.ml) injects a timeout during a replacement, checks the original destination, pending deletion and archives, then retries. The [IPC test](../test/ipc_tests.ml) sends Sync and Abort together and checks that the first file stays unstarted and a competing engine can scan.
- The standard [Windows filesystem suite](#windows-filesystem-tests) passed 69 checks against the production engine without drive or loopback SMB flags. It ran outside the sandbox because the sandbox denied fixture hard link creation.
- The [desktop client test](../gui/tests/EngineProcess_test.cpp) queues a 256 KiB request and Abort against a child that never reads stdin. It checks UI return, shutdown, stale callbacks, restart and a malformed response. The [presenter tests](../gui/tests/SyncPresenter_test.cpp) advance the clock during Compare, Sync, confirmation, cancellation and engine restart.
- Live check with the earlier bundle (`a4e84365`), isolated `UNISON` and disposable folders. Start with identical 192 MiB files and a second matching file. Abort on a scan path event, rescan, replace the large file on the left with a short file and remove the second file on the left. Compare, sync and send Abort on the first `Checking` status. Zero transfers completed and one action was unstarted. The right file retained its original size and the second file retained its contents. Retry transferred both actions and a final scan was clean.
- The Windows-only [read fixture](../test/win_read_fixture.c) simulates a blocked driver and a slow query with regular progress. Run `opam exec -- dune exec test/win_read_tests.exe` to check cancellation, a 250 ms idle timeout, renewal on progress and the single outstanding SSD probe limit. The test holds all eight slots to exercise the real listing, identity and case query failure paths. Both listing paths stop the scan, SSD detection selects serial reads, and retry finds the original file. An empty directory and a missing directory have separate checks.

The [directory workload](../test/bench_updates.py) used 200 new folders with one 4 KiB file each on the local workspace drive, six repetitions per build in alternating order. Median Compare went from 148.0 ms (`a4e84365`) to 174.5 ms (`feeb1a39`). Median Sync went from 1,342.3 to 1,420.5 ms. The runs overlapped other tests and timings varied. Every plan, transferred file and clean rescan was verified.

After the suites finished, a separate local IPC check used 1,000 directories per replica with one identical four-byte file in each. Alternate the two engines over four rounds with separate state per build. Open a fresh process, warm up with one scan, then time two scans and require existing archives and zero differences. Over eight warm scans per build, median Compare rose from 291.8 to 354.9 ms (about 63 ms or 22%). This workload emphasizes directory overhead.

The [Windows watchdog](../src/win_io_watchdog.c) defaults to 30,000 ms of inactivity and checks every 250 ms. [Directory and device waits](../src/win_read_job.c) poll every 100 ms and abandon late results. The optional SSD probe uses at most 1,000 ms overall. Set `UNISON_IO_TIMEOUT_MS` before launch to override the idle limit (`0` disables both deadlines). The five-second desktop message runs independently.

Synchronous calls still depend on driver support for cancellation. These include per-file metadata, preallocation, cloning and flushes. Buffered archive I/O and renames can still block. Physical USB stalls, unplugging a drive and the interactive slow-drive walkthrough remain untested.

## December 14, 2026

### Automatic parallel reads on SSDs

Same working tree, with `parallelhash` changed to true/false/default and per-root SSD detection. Built with Dune and Release CMake. The bundled engine and watcher matched their Dune builds (SHA-256 prefixes `4be50404` and `63c3d48c`). Full forced Dune tests passed, including 408 unit checks and 322 [IPC checks](../test/ipc_tests.ml). All five CTest targets passed, including 93 presenter, 47 view and 15 live C++ engine checks.

- A standalone probe queried `StorageDeviceSeekPenaltyProperty` without elevation on each volume and on the physical disk behind it. Both agreed: no seek penalty for the C: NVMe drive (bus type NVMe), a seek penalty for the D: SATA HDD and the E: USB HDD (WD Elements, bus type USB). An extended `\\?\C:\` path resolved to the same volume. A UNC path reported a remote drive and no volume name.
- Unit checks cover a missing drive and a missing network share, which must give false without raising, and a query on the working directory. The IPC test compares the mixed fixture with `parallelhash = false`, `true` and `default` and requires identical results. It saves `parallel_hash = "false"`, checks that the profile file contains `parallelhash = false` and that `list_profiles` reports it.
- The presenter test checks that the automatic default sends no `parallelhash` preference and that turning it off sends `parallelhash = false` and survives auto-save. The view test checks that the checkbox starts checked, keeps an unchecked choice while **Check each file directly** disables it, and that Apply saves Off. The live C++ client saves and reloads a profile with parallel reads off.
- [Benchmarks](BENCHMARKING.md#automatic-detection) confirmed the decision on real drives. Automatic timed like forced reads on NVMe and like serial reads on both HDDs.
- USB SSDs, SD card readers, Storage Spaces, BitLocker volumes and a desktop walkthrough remain unverified for this change.

### Parallel reads during Compare

Windows working tree based on `de3f9a7`, with the progress changes below. Built with Dune and Release CMake. The bundled engine and watcher matched their Dune builds (SHA-256 prefixes `42610186` and `284bc8ad`). Full forced Dune tests passed, including 405 unit checks and 318 [IPC checks](../test/ipc_tests.ml). All five CTest targets passed, including 92 presenter, 47 view and 15 live C++ engine checks.

- The [unit test](../test/unit_tests.ml) `test_parallel_hash` checks that a worker read failure reaches the caller as a file error, that worker digests match serial ones, that a change after the read forces a new hash even with a restored modification time, and that an exception with 16 outstanding reads still joins the pool.
- The IPC test compares the same mixed fixture serially and in parallel: 70 names with equal, different and one-sided files, a nested folder and an ignored file. The scan results, order and summaries were identical.
- The live C++ client saves and reloads `parallelhash = true` and compares with it. The presenter and view tests cover the default, saving, the profile preference, the checkbox and its disabled state when **Check each file directly** is on. The view test checked the disabled state before processing the clicks. It now processes them first.
- [Benchmarks](BENCHMARKING.md#parallel-reads-during-compare) cover warm NVMe, SATA HDD and USB HDD replicas. Cold HDD reads, network or removable media with a slow first read, cancellation during a blocking read and a desktop walkthrough with the setting on remain unverified.
- The first elevated `bench_compare.py --cache cold` run failed before purging the cache. It passed the privilege structure where a LUID was expected, with 8-byte instead of 4-byte packing. After the fix the structures match `winnt.h` (12 and 16 bytes, privileges at offset 4). A non-elevated call now reports that elevation is needed. An elevated USB HDD run then purged before every repetition without error. Cold runs were slower than warm ones (686 against 499 ms first, 110 against 63 ms unchanged), which shows the purge took effect. It does not clear the drive's own cache.

### Comparison and transfer progress

Windows working tree based on `de3f9a7`. Built with Dune and Release CMake. The bundled engine and watcher matched their Dune builds (SHA-256 prefixes `2ea2326b` and `6c44892d`). Full forced Dune tests passed, including 401 unit checks, 310 [IPC checks](../test/ipc_tests.ml), Unicode, watcher, resilience and inherited self-tests.

- All five CTest targets passed. The [live C++ client](../gui/tests/EngineProcess_test.cpp) passed 13 checks including scan phases, both replicas, counts resetting on rescan and transfer path. The [presenter](../gui/tests/SyncPresenter_test.cpp) passed 89 checks including revised pair weights, late events and cancellation between pairs. The [offscreen view](../gui/tests/VeloSyncView_test.cpp) passed 44 checks including clock ticks without IPC, a long path and timer shutdown. The separate 100,000-row review and 201-file dense comparison smoke test also passed.
- A live check used the bundled engine with 800 disposable 1 KiB files and isolated state. Sent `abort` on a nonzero scan count and again during transfer after rescanning. Both Windows advisory locks could be acquired after each cancellation and after close. Both were held during review. In that run 17 files transferred before cancellation and 783 on retry. All contents matched and the next scan was clean. The `lk*` files remain on disk by design.
- The [worker measurements](BENCHMARKING.md#parallel-file-fingerprinting) cover warm NVMe reads. Cold drives, full comparisons with workers, a manual desktop walkthrough and cancellation during a blocking device call remain unverified.

### Sync progress window

Working tree based on `457bf7e5` with VeloUI at `c8ee1c0`. The bundled engine matched the Dune build (SHA-256 prefix `7db79e1d`). All seven CTest targets and VeloUI's 823 tests passed, as did the forced Dune tests, including 507 unit checks and 359 IPC checks.

- The [IPC tests](../test/ipc_tests.ml) pause before a transfer, refuse other requests while paused, abort and resume, and check entry counts for copied and deleted folders. The [live C++ client](../gui/tests/EngineProcess_test.cpp) pauses a sync, checks that nothing is installed meanwhile and resumes it.
- The [tracker tests](../gui/tests/SyncProgress_test.cpp) feed made-up syncs of known length: steady, large files before small ones, a single file, deletions, a drive that slows down and stalls, and a pause. The [presenter](../gui/tests/SyncPresenter_test.cpp) covers totals over two pairs and a pause requested as a pair finishes.
- The [window tests](../gui/tests/SyncProgressWindow_test.cpp) run offscreen. Pass `--snapshots <existing folder>` to save pictures in light, dark, collapsed, paused and 150% layouts. They were checked by eye.
- The real presenter, view and engine synchronized 4,000 small files and four 300 MB files offscreen in disposable folders, with a pause after 2.5 seconds. Item counts stood still during the pause. All files arrived with the right sizes. The run also led to a faster reaction of the estimate to a slowing drive.
- Not checked: the window on a real display, minimizing, displays at different scales, screen readers, slow drives and network shares, and a pause long enough for a remote connection to time out.

### Recycle Bin

Working tree based on `71e90ad5`, December 24, 2026, on NVMe with NTFS. The engine is SHA-256 prefix `a25dede1` and the bundled copy matches.

- `test_recycle_bin` in [ipc_tests.ml](../test/ipc_tests.ml) uses the real Recycle Bin and then removes only its own entries. Run it alone by adding `recycle` after the engine's path. It covers deletions, replacements, type changes, read-only files, ignored files inside a deleted folder, both directions, a renamed folder with changes, files in use, sparse files over the bin's limit, the chosen folder's checks and an interrupted replacement. Each case compares the review's counts with the result.
- [Unit tests](../test/unit_tests.ml) cover the chosen folder, undoing a failed replacement and finishing an interrupted one.
- Outside the repository, the engine was killed 24 times at random moments while it replaced 24 files. Every old version was in place or in the bin. Four times a file was missing, and the next scan finished the replacement. There were no conflicts or leftover files.
- A replica reached through `\\localhost\C$` kept a file and a folder in a chosen folder on the drive letter, by copying. The first version failed for the folder, because Windows doesn't rename across the two.
- A 53 GB sparse file was moved to the chosen folder. Before, Sync read all of it to check that it hadn't changed, as it does for any deletion.
- The real window and engine ran offscreen at 100% scale with a renamed folder, changes and deletions. The settings, plan and report were checked by eye.

The Recycle Bin was also tried by hand on a hard drive and on a USB stick in December 2026, and worked on both. The stick's file system and the number of files weren't noted.

Not checked: FAT32 and exFAT specifically, real network shares, a full bin, and other display scales. The button that opens the Recycle Bin wasn't clicked.

### Renames and moves

`test_moves` in [ipc_tests.ml](../test/ipc_tests.ml) runs each case with Automatic, Time and size and File content:

- Renamed files and folders on either side become one action that copies nothing. The destination keeps its file IDs, a further comparison finds nothing, and later edits are found. Reversing the direction undoes a rename.
- Two files with equal sizes and times but different contents are not confused when they swap names, when one is deleted and the other is new, or when both sides move a different one to the same name. In the last case Time and size counts them as equal by definition, with or without the setting, and keeps both.
- A renamed folder is recognized with an empty file or an Excel file in it, whether both sides or only one had the folder at first. The first version missed these with Time and size, which showed on a real folder with 30 empty files. An Excel edit that keeps size and time is still copied.
- An edit on the other side is kept, before or after Compare. A folder that was renamed and edited was copied in this version.
- A plain change of time still does a full check first and refuses an edit that kept size and time.

The presenter and view tests cover the names on both sides, counts, search, undoing and the setting. They also open and close a renamed folder with its arrow and with Enter, skip it while open, and check that clicking beside a file inside changes nothing. The review was checked by eye in light and dark, offscreen at 100% scale, but not at other scales or with a screen reader. A comparison and sync ran in the real window classes with SDL's offscreen driver.

On December 23, 2026, 40 files of 1 MB in one renamed folder were synchronized on NVMe with engine `9e340c9e`. "Before" is the inherited detection.

| Case | Before: read / written | Now: read / written |
|---|---|---|
| Automatic | 81 / 0 MB | 0 / 0 MB |
| Time and size | 120 / 40 MB | 0 / 0 MB |
| Mirror | 81 / 0 MB | 0 / 0 MB |
| Renamed and one file edited | 121 / 40 MB | 82 / 40 MB |

With `ignoreinodenumbers`, which imitates a drive without file IDs, Automatic read 40 MB and wrote none, and Time and size read 121 MB and wrote 40 MB. Every run ended with identical folders.

All nine CTest targets, 507 unit checks, 1,102 IPC checks and 73 Windows filesystem cases passed, and the bundled engine matches the Dune build. The measurements predate the fix for empty and Excel files. The final engine is `5469847e`. A scratch copy of that folder's 9,012 names and dates, with tiny contents, was renamed in one action. The maintainer then confirmed the rename in the desktop app on the real pair, an internal and a USB hard drive.

The [Windows filesystem cases](../test/windows_filesystem_tests.ps1) don't turn the option on.

Not checked: read and write volumes on hard drives, real FAT32 drives, network shares, remote pairs and very large folders.

#### Renamed folders that also changed

Working tree based on `048ef3f9`, engine SHA-256 prefix `73ba0911`, December 24, 2026. The bundled engine matches the Dune build. All 507 unit checks, 1,420 IPC checks, nine CTest targets and 73 Windows filesystem cases passed.

- `test_moves` renames a folder and edits, adds, deletes, touches and renames files in it, and renames and edits a subfolder. This is one action with the changes listed, in each comparison method. Unchanged files keep their file IDs. Undoing it restores every name and file.
- An edit after Compare to a changed file fails only that change, and the next Compare finds it at the new name. An edit on the other side after Compare stops the rename. An excluded change is left alone. An unrelated new folder is copied.
- The [presenter tests](../gui/tests/SyncPresenter_test.cpp) cover the listed changes, their paths, counts, search, the Deletes filter, skipping and undoing.
- Random tests outside the repository made up to seven random changes to small folder trees before each sync, in all three methods and both directions. No failure remained in about 3,300 syncs. They found wrong paths inside renamed folders, and that undoing a rename failed if a date had also changed. In about 700 more rounds, both sides changed or files changed after Compare, and no new or edited contents were lost.
- The real window and engine were checked offscreen at 100% scale, in light and dark.

| 40 files of 1 MB in a renamed folder, on NVMe | Before: read / written | Now: read / written |
|---|---|---|
| One file edited, Automatic | 82 / 40 MB | 4 / 1 MB |
| One file edited, Time and size | not measured | 4 / 1 MB |
| Four different changes | not measured | 4 / 1 MB |

A folder of 20,000 small files was compared in 0.5 seconds after a rename and one edit, and synchronized in 3 seconds. With 2,000 edits, Sync took 10 seconds. Copying the folder at first had taken 112 seconds.

Not checked: real hard drives, FAT32, network shares, remote pairs, other display scales and screen readers.

### Replacing a job and closing during a sync

Working tree based on `0e374f0e`, engine SHA-256 prefix `00bb302c`. The bundled engine matched the Dune build. The forced Dune tests passed, including 507 unit and 445 IPC checks, as did all nine CTest targets and all 73 Windows filesystem cases without the optional switches.

- The [IPC tests](../test/ipc_tests.ml) and the [live client tests](../gui/tests/EngineProcess_test.cpp) check that a name in use is refused with `profile_exists` and the profile stays as it was.
- The [presenter tests](../gui/tests/SyncPresenter_test.cpp) cover both answers, a sync that ends while the question is open, one that fails while stopping, a second close, and unsaved changes.
- An offscreen run with the real engine asked before replacing a job whose name differed only in capitals. It then closed the window during a sync of 4,000 small files on an SSD. The sync stopped after 314 files without leaving temporary files, and the next sync copied the other 3,686.
- Not checked: stopping during a large file, or on a slow or disconnected drive.

### Unsaved changes

Working tree based on `376208db`, engine unchanged (SHA-256 prefix `73eb7be6`). All nine CTest targets passed.

- The [presenter tests](../gui/tests/SyncPresenter_test.cpp) cover switching, starting a new job and closing with each answer, a failed save, a cancelled Save As, half a folder pair, a running comparison, deletion of the open job, and an exclusion made while other changes are unsaved.
- The [view tests](../gui/tests/VeloSyncView_test.cpp) click another job, **Save**, **Exit** and the answers, and check that applying unchanged settings leaves no mark. Closing the window here also exposed the use of freed memory on exit.
- An offscreen run with the real engine and an isolated state directory saved, reloaded and changed a job, then closed the window with **Save**. The new setting was in the profile. Light and dark screenshots were checked.
- Not checked: a real display, other scales, screen readers and signing out of Windows.

### Comparison methods

Working tree based on `f999ab71`, engine SHA-256 prefix `73eb7be6`. The forced Dune tests passed, including 443 IPC checks. The bundled engine matched the Dune build, and all nine CTest targets passed with it. All 73 Windows filesystem cases passed, four of them new, without the optional switches.

- The [IPC tests](../test/ipc_tests.ml) give two files the same time and size but different contents. **Time and size** accepts them, and **File content** then reports them. Files that differ in time or size, `.xls` files and files on one side only are still found.
- Files that only one side has are not read by Compare. Changing their contents but not their time or size before Sync shows this: the current contents are copied. If the time changed, Sync refuses. Later edits and deletions of the copies are found. Names that differ only in case or Unicode form are not taken for missing files.
- After a match, edits and deletions on one side are found. If the other side is edited after Compare, Sync refuses to replace or delete it. The inherited `fastercheckUNSAFE` preference used the same kind of fingerprint without this check. It now has it too.
- The first real sync with these methods, about 34 GB and 200,782 items to a USB hard drive, was said to need 8 to 90 hours, because the time of 5 to 27 large files was applied to 200,000 small ones. The [progress tests](../gui/tests/SyncProgress_test.cpp) now include a made-up sync like it and one with small files that really are slow. A rough replay of the real figures gives 20 minutes to 1 h 30 min after 156 seconds.
- Excluding a folder that exists on both sides removes the items below it from the review, and Sync leaves them alone. A folder whose name starts the same way stays. Before the fix, the items stayed and were synchronized.
- Time shifts are accepted in both directions. They don't hide different contents under **Automatic**. Settings survive saving and reloading, and invalid ones are refused.
- The `match-by-time-*` cases of the [Windows filesystem tests](../test/windows_filesystem_tests.ps1) use folder names that differ in case, with serial and parallel reads and with `openeachfile`.
- An informal run on this PC compared 125 files of 4 MiB per side for the first time. The last two of three rounds took 1,507 and 681 ms with Automatic and 61 and 57 ms with Time and size. The files were recently written, so this says little about a hard drive.
- On a real pair, an internal and a USB hard drive, Compare first read at least 170 GB that only one side had. With such files left unread, comparing one folder there took 3 seconds and read no file contents. The engine before this change had not finished after 28 seconds. Another folder with many small subfolders took over 28 seconds although only 2.7 MB was read, so listing folders remains the limit. Another comparison was using the drives at the time.
- Not checked: real FAT32 drives, drives with cold caches, network shares, and the new tab on a real display or at other scales. The methods apply to remote replicas as before, except that **Time and size** has no effect there.

### Completion report and errors

Working tree based on `00dced4a`, engine SHA-256 prefix `30ad43c3`. All nine CTest targets passed, as did the forced Dune tests, including 507 unit checks and 372 IPC checks.

- The [report tests](../gui/tests/SyncReport_test.cpp) use messages recorded from the engine on disposable folders: locks, missing and replaced folders, an unknown drive name, open files, edits after Compare on either side, a forbidden name and a damaged archive. The messages for a full disk, a lost drive and a collision were written from the source instead. The phrases are matched in the engine's English text. An unknown message gets a general explanation with its text below.
- They also count outcomes over several pairs after a failure, a cancellation and an engine exit. The [presenter tests](../gui/tests/SyncPresenter_test.cpp) check that the report survives a comparison.
- The [dialog tests](../gui/tests/ReportDialogs_test.cpp) run offscreen. Pass `--snapshots <existing folder>` to save pictures. They were checked by eye in light and dark.
- The [IPC tests](../test/ipc_tests.ml) check the reasons given for unsupported profiles, and that a refused folder copy leaves no folder and succeeds on retry. A folder with other files copied before the failure is still installed, as before.
- The real window, presenter and engine ran offscreen: a clean sync opened no dialog, an open file and an edited destination opened the report, and a missing folder was explained.
- All 69 [Windows filesystem cases](../test/windows_filesystem_tests.ps1) passed without the optional switches, and the five local `-DriveTests` cases passed. Two comparisons in these scripts expected `is_deletion` even when false, which version 2 leaves out, and stopped the run early. They are fixed. To save time, run several `-Case` patterns at once, such as `'[a-m]*'`, `'n*'`, `'r*'`, `'se*'`, `'st*'` and `'sy*'`.
- The bundled engine matches the Dune build, and the maintainer tried the bundled app on a real display.
- Not checked: the dialogs at other scales or with a screen reader, a real full disk or unplugged drive in the window, and the loopback SMB cases.

### Blank default profile

After `8d3482b`, rebuilt the engine and Release desktop. All 306 [IPC checks](../test/ipc_tests.ml) and five CTest targets passed, including 80 presenter and 10 live C++ engine checks. The bundled engine and watcher matched the Dune executables (SHA-256 prefixes `c1307439` and `3c93e77a`).

Selecting **default** in the running Windows app with an isolated comment-only profile showed two empty fields and no warning. The file hash was unchanged after closing. The tests also cover explicit first save, suppression of automatic saves until then, and rejection of incomplete profiles with directives or desktop metadata. The separate manual startup check with `--profile default` was interrupted before verification.

### Windows desktop review

The [review workflow](USER_GUIDE.md#review-changes) was checked in the working tree based on `bdcb818`. Built the engine with Dune and the Release desktop with CMake. The bundled engine and watcher matched the Dune executables (SHA-256 prefixes `17d789c3` and `1f1ae52d`). All five CTest targets passed.

- [Presenter](../gui/tests/SyncPresenter_test.cpp) passed 75 checks including startup profile selection, plan totals across two pairs, reversing a copy into a deletion, folder children, hidden actions, stale replies and saving during review.
- [Offscreen SDL](../gui/tests/VeloSyncView_test.cpp) passed 41 checks including folder drops, search shortcuts, clearing view filters, the hidden deletion prompt and the matching sample. The separate 100,000-item run passed its pane alignment, search and sort checks. Presentation took 175 ms in one offscreen run.
- JSON passed 15 checks. [Live IPC](../gui/tests/EngineProcess_test.cpp) passed nine checks, including real copies in both directions.
- In a Windows window with a disposable pair and isolated `UNISON`, hid two copies with **To Right**. F9 opened the warning and Enter restored the full review. Sync transferred four actions and left a conflict. On a later comparison, unchecked a replacement, hid a new copy to the left and chose **Synchronize** then **Sync all**. Ctrl+Shift+F revealed two **Done** rows, one **Skipped** and one **Conflict**. SHA-256 checks confirmed the copied files matched and the two skipped paths still differed.

No real deletion was performed in this walkthrough. Multiple pairs and hidden deletions were covered with test data in the presenter or offscreen view. Physical removable drives, screen readers, high DPI and a clean PC remain unverified for this change. The engine source did not change and the full engine suite was not repeated.

### Engine and filesystem

Windows, OCaml 5.5.2, MinGW GCC 12.1, Release GUI. The working tree after `4ca0dc9` lists Windows directories with [`win_list_directory`](BENCHMARKING.md#listing-directories-without-short-names).

- With that engine (SHA-256 `1076f6eb`), `dune runtest test --force`, the inherited self-tests and all 83 Windows filesystem cases passed with `-RequireCaseSensitivity -RequireSymlinks -DriveTests -LoopbackSmb`. The unit suite passed 394 checks. Seven new listing checks compare names with OCaml's `Unix.readdir` for 1,000 entries and Unicode names. They also cover an empty folder, a path over 260 characters, a missing folder and `readdir` after `closedir`. CTest passed all five targets, and the bundled engine matched the Dune build.
- The [desktop comparison benchmark](BENCHMARKING.md#desktop-comparison) checked every path, order and direction for both engines at 10,000 and 100,000 files on NVMe, and at 10,000 files on the USB and SATA HDDs. A memory-pressure stop interrupted the 100,000-file all-changed phase on NVMe.
- Compare now [reads metadata from directory entries](BENCHMARKING.md#reading-metadata-from-directory-entries) unless `openeachfile` is set. With that engine (SHA-256 `17d789c3`), all suites passed:
  - unit: 401 checks;
  - IPC: 273 checks;
  - all 39 resilience cases and the inherited self-tests;
  - Windows filesystem: all 85 cases with the same flags;
  - CTest: all five targets, with 61 presenter checks.
  - The bundled engine matched the Dune build, and the CI comparison smoke test passed.
  - Seven unit checks compare 1,006 entries field by field with `lstat`. They also cover an empty folder, a symbolic link, a followed directory link, a missing folder, a file and an open writer.
  - `hardlink-other-name` shows that the default scan misses a change made through another hard link and that `openeachfile = true` finds and syncs it. It fails if Windows starts updating the entry, so the documentation can be revisited.
  - `hardlink-after-compare` shows that Sync refuses a folder copy when a file changed through a hard link after Compare. The original `4ca0dc9` engine also refused it and also left an empty destination folder.
  - New IPC and presenter checks cover saving, listing and sending the preference.
  - `symlink-follow` caught a first prototype that listed a followed directory link as empty.
  - The settings dialog's new checkbox was not inspected in the running app.
  - exFAT, ReFS and FAT volumes were not tested; they are expected to fall back.

Earlier in the day, production build `4576235` used [protected staging folders](BENCHMARKING.md#unc-file-staging) for eligible UNC destinations. The [staging profile](BENCHMARKING.md#staging-and-installation-costs) used a separate diagnostic build from `dc8f143`.

- Dune build, internal synchronization self-tests and watcher integration passed. The expanded suite passed 387 unit/property and 272 IPC checks. The Unicode 16 sweep matched the Python 3.14.8 reference on all 17 planes.
- On December 12, both inherited link tests passed locally and over a private Windows socket. All five RPC-specific cases passed and both peers exited successfully. The production engine rejected `-selftest` with code 3. The new capability command was present only in the test executable.
- On December 12, built stock Unison from the local `v2.54.0` tag. Both CLIs passed the 11 shared checks. Verified the expected dangling directory link difference with symlinks required. The updated hosted workflow and Linux runs remain unverified locally.
- CTest passed all five targets with 15 JSON, 59 presenter, 27 headless view and 9 live engine checks. The new [100,000-row review run](BENCHMARKING.md#review-rows-on-demand) passed its row, search, sort and pane alignment checks. Both bundled executable hashes matched their Dune counterparts. The same targets passed again in a recreated `gui/build`, followed by the CI comparison smoke test.
- The [desktop comparison benchmark](BENCHMARKING.md#desktop-comparison) checked every result path, order and direction for the original and new clients at 10,000 files per side. The five junction cases passed against the production engine, including the new archived-file replacement. The full Windows filesystem suite, resilience cases and Dune tests were not rerun because the engine is unchanged since `d74a3a5`.
- All 38 standard resilience cases passed, including the production CLI check and seven [mid-sync storage cases](#drive-and-share-disconnects). Five additional [UNC cases](#unc-file-staging) passed on localhost SMB.
- All 82 Windows filesystem cases passed against the production engine with `-RequireCaseSensitivity -RequireSymlinks -DriveTests -LoopbackSmb`. Physical remounts, remote SMB outages, real volume mount points and cloud placeholders remain unverified.
- During the earlier directory identity work, a manual CLI trial seeded a disposable pair using the previous bundled engine. The new build rejected a missing root, loaded the previous format 25 pair after restoration and recorded IDs. The previous engine then refused the new feature without changing either archive. The new build rejected a replacement containing identical files and accepted the original on retry.
- An earlier manual [named-profile connection check](MIGRATION.md#upgrading-a-remote-pair) over pipes returned 3 for the upstream greeting and 0 for the production server. With logging disabled, it left only the original profile in the state directory and the pending file uncopied.
- The [individual update harness](../test/bench_updates.py) checked the exact reviewed paths, transfer count, file lists, contents and clean rescan for each sample on NVMe and loopback SMB. The rebuilt production engine passed two 51-action rounds each of existing updates, new files under existing parents and new directories. Windows CI runs one round of each with no timing threshold. A separate 2,000-file update check passed on December 12.
- After the full run, limited the new staging path to profiles using default case handling or case-insensitive matching and no resource forks. Rebuilt the engine, reran the five UNC resilience cases and four staging filesystem cases, rebuilt the bundle and repeated CTest and both hash checks.
- After adding the `same-metadata` case, all 38 default resilience cases and the production CLI check passed. All 67 standard Windows filesystem cases passed against the production engine without drive or SMB flags, including `locked-destination`, `symlink-swap-parent` and the replaced-root cases. The production engine source is unchanged.
- Outstanding verification includes Linux owner/group mapping, Windows-to-Linux SSH, manual desktop use, a clean machine bundle and new multi-device performance measurements.

## Next regression

The [staging profile](BENCHMARKING.md#staging-and-installation-costs) put the destination recheck at 5.52 ms per update and 1.62 ms per new file on loopback SMB. The [split recheck](BENCHMARKING.md#splitting-the-destination-recheck) on NVMe attributes most of the gap to hashing the existing destination: 0.124 ms of the 0.139 ms difference. Root validation took about 0.11 ms per action in both workloads. The SMB split and the HDD and USB drive classes are not measured yet.

The [`same-metadata` case](#live-interruptions) edits a destination after Compare while preserving its size and modification time. It passes against the current engine. When the recheck in `renameLocal` was temporarily changed to `checkNoUpdates ~fastCheck:true`, the case failed with "stale comparison accepted". The existing `destination-edit` case still passed. Content verification is therefore the only protection against such an edit, and metadata reuse in the recheck must not skip the hash for updates.

A refused install keeps its staged copy beside the destination. Scans skip the reserved name, and only a later transfer of the same path removes it. A large file that ends in a conflict can therefore hold disk space indefinitely.

Before changing the recheck again, keep exclusive creation, stale staging checks and per-operation identity checks. Measure any candidate with uninstrumented builds. Repeat the edit, locked-file, substituted parent, interrupted transfer and storage failure cases.

## Deferred SSH verification

Use a disposable Windows and Linux pair over SSH with both engines built from the same revision. Isolate `UNISON` on each host and pin the remote executable with `servercmd`. Record both revisions and filesystems.

1. Check the profile with `-testserver`, transfer in both directions and verify contents and a clean second comparison.
2. Interrupt only the test SSH connection mid-transfer. Confirm the previous destination remains intact and a fresh process can reconnect and complete the copy. Repeat in the opposite direction.
3. Verify a destination edit before retry produces a conflict. Preserve the test profiles, sanitized output and before/after file hashes with the results.

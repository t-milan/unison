# Testing veloUnison

See [Build](../INSTALL.md) for dependencies and [CI](../.github/workflows/CI.yml) for the Windows and Linux jobs. Use temporary replicas and a separate `UNISON` directory for manual tests. The dedicated self-test binary can perform destructive operations on its test roots.

## Repeatable checks

Run from the repository root with an initialized opam switch.

```sh
opam exec -- dune build @all
opam exec -- dune runtest --force
```

Use `opam exec -- dune runtest test --force` for the unit, watcher, resilience and IPC suites without the internal engine self-test. Dune can cache successful tests unless forced.

On Windows, build the GUI in the same checkout after the engine. Use a new value for `$build` if this checkout moved.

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
| Synchronization semantics | [test.ml](../src/test.ml) | Propagation, backups, renames, conflicts, atomic directories |
| Process boundary | [ipc_tests.ml](../test/ipc_tests.ml) | Production engine, temporary state, JSON, prompts, competing processes, recovery |
| Interrupted operations | [resilience_tests.ml](../test/resilience_tests.ml) | Cancellation, abrupt exit, edits after comparison, retry and archive installation |
| Remote compatibility | [resilience_tests.ml](../test/resilience_tests.ml) | Client and server greetings, rejection before RPC, production CLI over pipes |
| Filesystem notifications | [fsmonitor_tests.ml](../test/fsmonitor_tests.ml) | Native watcher integration |
| Desktop | [GUI tests](../gui/tests/) | JSON, presenter, headless SDL view, live engine client |
| Storage and performance | [Benchmarking](BENCHMARKING.md) | Workload setup, correctness checks, timing and raw measurements |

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

Run `opam exec -- dune exec test/resilience_tests.exe`. Every case uses disposable replicas, a private `UNISON` directory and a new engine process for each scan or retry.

- Start from a shared file and replace it on the left. Interrupt the client after at least 1 MiB of progress by requesting cancellation or exiting without cleanup. Check the previous destination, inspect the staging file after abrupt exit, retry, compare bytes and scan again. A local filesystem clone may stage the entire file in one operation.
- Run those cases locally and in both directions through the shell transport. The test executable supplies the peer over pipes with rsync disabled for whole-file transfers. A server lock lets the parent wait for the peer to exit before retrying. Real SSH and network faults need separate coverage.
- Cancel at the final local progress callback. Separately edit the source or destination after scanning. A stale transfer must fail, with a conflict on restart if both replicas have changed.
- Exit at the first `archive-install` trace after rename and directory flush. Require both staged archives and exactly one updated main. Restart twice, checking recovery, cleanup and file contents. Only the test worker overrides the trace sink.
- Park a comparison with one RPC peer. Compare, sync and close another pair using a different `xferbycopying` value and a peer missing a test-only feature. Resume the first pair, check its feature and preference and verify both destinations.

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

After building the engine, use PowerShell 7.3 or newer on Windows with a temporary directory that supports junctions. Windows CI runs this separately from Dune.

```powershell
./test/windows_filesystem_tests.ps1
./test/windows_filesystem_tests.ps1 -Case 'junction*'
./test/windows_filesystem_tests.ps1 -Case 'root-*'
opam exec -- dune exec test/resilience_tests.exe -- --roots
```

The [script](../test/windows_filesystem_tests.ps1) launches the production engine over IPC for each pair with its own temporary state. All junction targets are inside the test fixture and outside both replicas.

- Change only the spelling of a directory and file. With default Windows matching, require no pending operations. Edit each side in turn and verify both local spellings and the new contents.
- Copy, update and delete a Unicode filename under a path longer than 260 characters. Check the actual results and a clean scan after each operation.
- Hold a read handle denying replacement after Compare. Require a failed item, retry guidance and the original bytes. Release the handle, retry and check contents and staging cleanup.
- Reject a junction at Compare. Substitute a junction after Compare for a destination parent during a copy or deletion, or a nested source directory during a tree copy. Verify the target stays unchanged, no partial tree is installed and the original operation succeeds after restoring the directory.
- Move a replica aside before the first scan, after a baseline, across a profile reopen and after reviewing a copy or a deletion. Repeat with another directory at the same path. Check both sides of a deletion, the error path and recovery instructions, unchanged main archive hashes, original data and successful retry. Keep complete staged archives until the original directory returns.
- Verify that an initially absent destination can receive its first copy, and that emptying the original directory still offers deletion review.

The Windows-only `--roots` resilience cases move or replace a directory from a scan progress callback and substitute a peer directory after reviewing a deletion over pipes. They check untouched archive bytes and restart after restoration. These three cases also run under Dune on Windows.

These tests cover changes between Compare and Sync. They do not rule out changes during a filesystem call sequence. A separate manual CLI probe with `ignorecase = false` on an ordinary case-insensitive Windows directory repeatedly failed to copy a case-only rename. Keep default matching on such volumes.

## Last local verification · December 12, 2026

Windows, OCaml 5.5.2, MinGW GCC 12.1, Release GUI. Tested `d9f33b2` plus the replica identity changes in this revision.

- Dune build, internal synchronization self-tests and watcher integration passed. The expanded suite passed 301 unit/property and 272 IPC checks.
- CTest passed all four targets with 15 JSON, 54 presenter, 26 headless view and 9 live engine checks. Both bundled executable hashes matched their Dune counterparts.
- All 21 resilience cases passed, including three Windows root checks, two compatibility fixtures, four rsync retries, live archive interruption, staged recovery over RPC and two-peer retention.
- All 22 Windows filesystem cases passed against the production engine. Real volume mounts, cloud placeholders, removable drives and SMB remain untested.
- A manual CLI trial seeded a disposable pair using the previous bundled engine. The new build rejected a missing root, loaded the previous format 25 pair after restoration and recorded IDs. The previous engine then refused the new feature without changing either archive. The new build rejected a replacement containing identical files and accepted the original on retry.
- A manual [named-profile connection check](MIGRATION.md#upgrading-a-remote-pair) over pipes returned 3 for the upstream greeting and 0 for the production server. With logging disabled, it left only the original profile in the state directory and the pending file uncopied.
- Before the Phase 4.4 changes, one reduced warm benchmark run passed small and large scenario checks on Windows NVMe (`--scale 0.05 --reps 1 --cache warm --suites small,large`). Performance after session isolation remains unmeasured.
- Outstanding verification includes Linux owner/group mapping, socket self-tests, Windows-to-Linux SSH, manual desktop use, a clean machine bundle and new multi-device performance measurements.

## Next regression

Simulate a full disk in an isolated test worker or on a disposable, size-limited volume. Keep the host drive clear. Exercise a staged copy, scratch archive write and main archive installation separately. Check the original destination before installation, preserve a recoverable archive pair and verify error reporting. Restore space and retry twice. Check final bytes, cleanup and a clean comparison with history.

## Deferred SSH verification

Use a disposable Windows and Linux pair over SSH with both engines built from the same revision. Isolate `UNISON` on each host and pin the remote executable with `servercmd`. Record both revisions and filesystems.

1. Check the profile with `-testserver`, transfer in both directions and verify contents and a clean second comparison.
2. Interrupt only the test SSH connection mid-transfer. Confirm the previous destination remains intact and a fresh process can reconnect and complete the copy. Repeat in the opposite direction.
3. Verify a destination edit before retry produces a conflict. Preserve the test profiles, sanitized output and before/after file hashes with the results.

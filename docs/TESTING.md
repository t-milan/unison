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

## Last local verification · December 12, 2026

Windows, OCaml 5.5.2, MinGW GCC 12.1, Release GUI. Tested `b52f5b5` plus the Phase 4.4 session isolation changes in this revision.

- Dune build, internal synchronization self-tests and watcher integration passed. The expanded suite passed 285 unit/property and 211 IPC checks.
- CTest passed all four targets with 15 JSON, 54 presenter, 26 headless view and 9 live engine checks. Both bundled executable hashes matched their Dune counterparts.
- All ten live interruption and retry cases and the two-peer retention case passed. The added retention case was run separately with the resilience executable after the full suite.
- The subsequent range-hashing fix passed 289 unit/property checks and all four rsync retry cases on Windows.
- Before the Phase 4.4 changes, one reduced warm benchmark run passed small and large scenario checks on Windows NVMe (`--scale 0.05 --reps 1 --cache warm --suites small,large`). Performance after session isolation remains unmeasured.
- Outstanding verification includes Linux, socket self-tests, Windows-to-Linux SSH, manual desktop use, a clean machine bundle and new multi-device performance measurements.

## Next regression

Alternate progress and status callbacks across contexts, including exceptional exits. Exercise concurrent lock attempts on shared and distinct archive names. Verify that only one owner acquires a shared name and that other sessions cannot release it.

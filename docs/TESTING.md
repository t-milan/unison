# Testing veloUnison

See [Build](../INSTALL.md) for dependencies and [CI](../.github/workflows/CI.yml) for the Windows and Linux jobs. Use temporary replicas and a separate `UNISON` directory for manual tests. The dedicated self-test binary can perform destructive operations on its test roots.

## Repeatable checks

Run from the repository root with an initialized opam switch.

```sh
opam exec -- dune build @all
opam exec -- dune runtest --force
```

Use `opam exec -- dune runtest test --force` for the unit, watcher and IPC suites without the internal engine self-test. Dune can cache successful tests unless forced.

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

## Last local verification · December 12, 2026

Windows, OCaml 5.5.2, MinGW GCC 12.1, Release GUI. Working tree based on `e532db4` including the Windows metadata and benchmark changes plus stabilization work. This identifies a local snapshot, not a release tag.

- Dune build, internal synchronization self-tests and watcher integration passed. The expanded suite passed 266 unit/property and 211 IPC checks.
- CTest passed all four targets with 15 JSON, 54 presenter, 26 headless view and 9 live engine checks. Both bundled executable hashes matched their Dune counterparts.
- One reduced warm benchmark run passed small and large scenario checks on Windows NVMe (`--scale 0.05 --reps 1 --cache warm --suites small,large`). This is a smoke test only.
- Outstanding verification includes Linux, socket self-tests, Windows-to-Linux SSH, manual desktop use, process termination mid-transfer, a clean machine bundle and new multi-device performance measurements.

## Next regression

Use an isolated engine and disposable roots. Establish a shared file, change one side, then interrupt a replacement during transfer. Verify that the previous destination remains valid or the new transfer completed in full. Restart the engine, verify lock release, review the proposed retry and compare bytes after completion. Include a destination changed after the first comparison. Keep test-only fault injection in the dedicated test executable.

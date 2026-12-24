# Benchmarking

Performance work in this fork is benchmark-guided: a change ships only when
the benchmarks show it helps, and it must not make any storage class slower.
Results from one fast NVMe SSD say little about the spinning disks and USB
drives many people sync to, so each change is measured on several kinds of
storage.

## Quick check

For everyday engine changes, compare the new build with a saved copy of the
old one:

```powershell
python -B test/bench_compare.py --quick --pair C:\test C:\test --target NVMe `
    --build base gui/build/tests/unison_compare_bench.exe C:\bench\base.exe `
    --build new gui/build/tests/unison_compare_bench.exe _build/default/src/linktext.exe `
    --out quick.jsonl
```

This alternates the builds for 10 repetitions over 5,000 small files per side
and prints a verdict per phase. It took 43 s on the reference NVMe drive. It
covers warm Compare only. Changes to transfers, file reads or hard drive
behavior also need the suites below on the affected drives.

The last column counts the engine's I/O calls. Windows keeps this count for
every process, so it works with any engine build. Repeated
unchanged runs gave the same count, and first comparisons varied by up to 10
calls in 71,540. It includes reads, writes and
operations such as listing a directory. It has not been checked whether opening
a file counts, and calls do not all cost the same.

For work that does not depend on the drive, use [generated data](#generated-data).
It covers 100,000 entries without writing a file tree.

## Running

```
opam exec -- dune exec test/bench.exe -- --dir C:\test --dir D:\test --dir E:\test --out results.jsonl
opam exec -- dune exec test/bench.exe -- --pair C:\test E:\test --suites small,large
opam exec -- dune exec test/bench.exe -- --compare base.jsonl new.jsonl
```

| Option | Meaning |
|---|---|
| `--dir PATH` | Put source and destination replicas in `PATH`. Repeat for each volume. Storage suites never run anywhere else. |
| `--pair SRC DST` | Sync from a replica on `SRC` to one on `DST`, e.g. SSD to USB disk. |
| `--reps N` | Repetitions per measurement (default 3). |
| `--cache warm\|cold\|both` | Cache state before each timed phase (default both). |
| `--suites LIST` | Defaults to `micro,engine,hash,small,large`. Request `workers` explicitly for the parallel fingerprint test. |
| `--scale F` | Multiply fixture sizes by `F`. |
| `--out FILE` | Append one JSON line per measurement. |
| `--label TEXT` | Free-form label stored with each result. |
| `--home DIR` | Where the isolated archive directory goes (default: temp). |
| `--keep-fixtures` | Reuse the generated source fixture under the selected base directory. Use only a dedicated scratch location. |

The benchmark re-executes itself with `UNISON` pointing at a throwaway
directory. It removes run directories on exit. Kept source fixtures remain.
Archives live in the temp directory on the system drive, as they would for a
normal Windows user.

## What is measured

- **micro**: CPU only. BLAKE3 over 64 MiB in memory, archive-shaped
  `Umarshal` serialization of 40,000 nodes, and rsync checksum arrays.
- **engine**: [Compare stages on generated entries](#generated-data).
- **hash**: `Fingerprint.file` on one 64 MiB file and on 500 4 KiB files,
  read from the volume.
- **workers**: [parallel file fingerprinting](#parallel-file-fingerprinting) on 4,000 small files per `--dir` target.
- **small**: 2,000 4 KiB files in 40 directories. Per-file overhead and
  metadata cost dominate.
- **large**: four 16 MiB files. Copy and hash throughput dominate.

Fixtures are kept small so a run takes a few minutes per volume. Use
`--scale` for bigger fixtures when a result needs them.

Each `small` and `large` repetition syncs into a fresh, empty destination and
times these phases:

| Phase | What it covers |
|---|---|
| `initial-compare` | First scan with no archive; every file is fingerprinted. |
| `initial-sync` | Propagating everything until Unison returns. |
| `initial-sync+flush` | The same, plus writing the copied data to the device. |
| `nochange-compare` | Rescan with nothing changed; mostly metadata. |
| `modified-compare` | Rescan after rewriting 2% of small files, or one large file. |
| `modified-sync`, `+flush` | Propagating those changes. |

Unison does not `fsync` copied files, so `initial-sync` alone mostly measures
writing into the OS cache. On a spinning disk the `+flush` figure shows the
real device cost.

## Individual file updates

Use [bench_updates.py](../test/bench_updates.py) to measure the desktop IPC path
with one reviewed operation per file. The `small` scenario above changes only
40 files after the initial copy. This workload edits all 2,000 by default.
It can compare older production executables without changing their source.

Build each revision from a clean checkout with
`opam exec -- dune build src/linktext.exe`. Keep a separate copy of each
executable and supply its Git revision. The harness records the supplied
label and the SHA-256 of the executable. Both scratch directories must
exist. They can be the same directory or on different devices.

```powershell
python -B test/bench_updates.py --pair C:\test C:\test --target NVMe `
    --engine 7dd2855 C:\engines\7dd2855.exe `
    --engine c64dc43 C:\engines\c64dc43.exe `
    --engine 82dc703 C:\engines\82dc703.exe `
    --files 300 --reps 3 --out updates.jsonl
```

For SMB, replace the second scratch path with a writable UNC test folder
and change `--target`. Use `--extension txt` to vary the final filename
extension. Use `--bytes-per-file 65536` to test 64 KiB files instead of
the default 4 KiB. Earlier records without an extension field used `dat`.
Use an output file per experiment. Each invocation
appends separate rows per executable and phase. The older OCaml
`--compare` command expects one build per input file.

Each round rotates the order of the engines over the same two disposable
trees, with 50 files per directory. Every sample opens a private archive,
scans the matching replicas, rewrites all source files with new
contents and advances their modification times by ten seconds. It reads
both sides before timing to remove first-read variability. Unlike the
OCaml storage suites, this warm workload does not request a device flush.

- **Compare** measures the scan request through receipt and decoding of
  the complete response. Require exactly the expected paths, each a
  left-to-right update.
- **Sync** measures the approved transfer through its final IPC response,
  including archive commit. Require a successful transfer for every file.
- Outside the timers, require a clean rescan with history, a clean engine
  exit, matching file lists and the expected bytes on both sides.

### New files and directory installs

Use `--workload new-files` to create individual files in existing folders.
It uses the same names and layout as `updates`, with empty parent
directories on both sides at the baseline scan.

Add `--workload directories` for one new folder per 4 KiB file. Each sample starts
with two fresh empty replicas and requires one reviewed directory action
per folder. Only the source can be warmed. The same byte, count, history
and clean rescan checks apply. This exercises the rename of a staged tree.

### Timing individual operations

The [December 12 diagnostic patch](bench/2026-12-12-staging.patch)
targets `dc8f143`. It adds Windows performance counters to a separate
engine. The production engine has no staging counters. Reproduce from the
repository root using PowerShell 7 and a new directory under `_build`.
The example assumes an existing scratch folder `C:\test`.

```powershell
$diag = '_build/profile-' + [guid]::NewGuid().ToString('N')
New-Item -ItemType Directory -Path $diag -ErrorAction Stop | Out-Null
git archive --format=zip -o "$diag/src.zip" dc8f143 src dune-project unison.opam
Expand-Archive -LiteralPath "$diag/src.zip" -DestinationPath $diag
git apply --directory=$diag docs/bench/2026-12-12-staging.patch
opam exec -- dune build --root $diag src/linktext.exe
python -B test/bench_updates.py --pair C:\test C:\test --target NVMe `
    --engine dc8f143+profile "$diag/_build/default/src/linktext.exe" `
    --files 100 --reps 3 --profile-stages --out "$diag/results.jsonl"
```

Repeat with `--workload new-files` and `--workload directories`. Run all
three again with a UNC destination and a distinct target label. The
harness sets `STAGE_PROFILE` inside the isolated state
directory for each diagnostic process. The Sync row contains arrays of
call counts and elapsed milliseconds per round. The `sync` counter covers
propagation, including commit. The IPC sample also includes message handling.
The counters cover selected operations and can overlap, particularly
when rename retries occur. Use uninstrumented executables for speed claims.

The [December 13 destination recheck patch](bench/2026-12-13-check-dest.patch)
targets `40bf210` and contains every earlier counter. Use the same steps
with that commit and patch. It also [splits the destination recheck](#splitting-the-destination-recheck).
The nested counters run only inside `check-dest`, so other scans during
Sync don't add to them.

## Desktop comparison

Use [bench_compare.py](../test/bench_compare.py) to time **Compare** through
the production engine, the C++ IPC client and the presenter.
[`unison_compare_bench`](../gui/tests/Compare_bench.cpp) drives them with a
headless view, so the timings exclude SDL layout and painting. CTest builds it
next to the other GUI tests. Supply each build's Git revision as its label.
The harness records the SHA-256 of both executables.

```powershell
python -B test/bench_compare.py --pair C:\test C:\test --target NVMe `
    --build d74a3a5 C:\bench\d74a3a5\unison_compare_bench.exe C:\bench\unison.exe `
    --build 1a2b3c4 gui/build/tests/unison_compare_bench.exe _build/default/src/linktext.exe `
    --files 10000 --dense --reps 5 --out compare.jsonl
```

The harness writes 32-byte files, 100 per folder, to identical disposable
trees under each `--pair` directory. NTFS keeps files this small inside their
MFT records, so reading them costs no separate seek. Use `--file-size BYTES`
(up to 64 MiB) to place file data outside the MFT. Rows record `file_size`, and
the summary shows sizes other than 32 bytes in the Files column.
`--parallel-hash LABEL MODE` sets parallel reads for one build: `on` forces
them, `off` disables them and `auto`, the default, sends no preference so the
engine detects SSDs. Rows record the mode as `parallel_hash`. Use `auto` for
engines that predate `parallelhash`. Each build gets its own isolated
`UNISON` directory. Nothing is synchronized. The phases run in this order:

| Phase | Replicas |
|---|---|
| `initial` | No archive. The state directory is emptied before every repetition. |
| `unchanged` | Archive exists and nothing changed. |
| `one-percent` | Every hundredth left file rewritten with a later time. |
| `all-changed` | With `--dense`, every left file rewritten. |

Every row has a `cache` field. After writing files, the harness reads them
once with 32 threads, outside the timers. The first read of a new file is slow,
probably because Defender scans it. Reading 10,000 new files took 33 s with one
thread and 5 s with 32. Later comparisons took about the same time either way.

`--fresh` skips that step and times an extra repetition 0 with `cache` set to
`fresh`. That run is the first to read the new files. Only the first build
gets it, so never compare builds on it. Harness versions before December 22,
2026 always did this. Add `--fresh` to reproduce their fresh rows.
In the first measurements, fresh files took 39–99 seconds here instead of 2–4
for 10,000 files. Repetitions 1 to `--reps` (default 5) alternate the build order and
are `warm` by default.

`--cache cold` empties the system working set, writes modified pages and purges
the standby list before each repetition, as the `cold-system` mode of the OCaml
harness does. This drops NTFS metadata, so a scan reads the MFT and directory
indexes from the device. It needs an elevated prompt and refuses to start
otherwise. `--cache both` runs a cold and then a warm sample for each build and
repetition. Fresh runs never purge first.

- `compare_ms` runs from **Compare** until the presenter is idle and the first
  64 rows can be read. `present_ms` starts at the final engine callback.
- `search_ms`, `restore_ms` and `sort_ms` time one search with a single match,
  clearing it and reversing the path sort, each through the first page.
- `peak_bytes` is the client's peak working set. `engine_peak_bytes` and
  `engine_peak_private_bytes` are the engine's peak working set and peak
  private commit. `engine_user_ms` and `engine_kernel_ms` are its CPU times
  since launch, read before the client closes it. Windows counts CPU time in
  15.6 ms ticks.
- Rows also record whether the harness was elevated and Microsoft Defender's
  real-time protection state.
- After the timers, the harness checks the totals, matching count and bytes. It
  walks every result row to check path, descending order, selection and
  direction.

With several builds, the harness ends by comparing `compare_ms` of each one
with the first, using the [same test](#comparing) as the OCaml harness.
The last column shows the median I/O calls for both builds.

The harness copies every client and engine to its own temporary folder first.
The same engine takes about 16 ms longer for a small Sync when run from `_build`
or `gui/build/bin` than from a temporary folder, but 12 ms less for the Compare
before it. The two together differ by 3 to 5 ms, about 3%. The cause is not
known. An antivirus exclusion for one of the four executables tested made no
difference. `bench_updates.py` also copies its engines. Comparisons made before December 22, 2026 with executables in different
folders can contain this difference.

After files are rewritten, each build first runs a repetition 0 with `cache`
set to `unhashed`. It hashes the changed files and caches the result, so it is
much slower than the repetitions that follow. Verdicts leave it out. Older
records counted it as repetition 1, which explains their wide ranges for
`all-changed`.

Client builds before December 22, 2026 checked for the result only on 15.6 ms
timer ticks. With the same engine they reported 158 instead of 142 ms for an
unchanged comparison of 5,000 files. Use one current client for all engines.

The per-run timeout is 960 seconds or 50 ms per file, whichever is larger.
Override it with `--timeout`. Print medians and ranges for one or more
result files with:

```powershell
python -B test/bench_compare.py --summarize compare.jsonl
```

### Timing Compare stages

The [compare-stage patch](bench/2026-12-22-compare-stages.patch) targets
`88161dc6` ([an older one](bench/2026-12-13-compare-stages.patch) targets
`4ca0dc9`) and adds counters to a separate diagnostic engine. Export and build
it as for the [staging patch](#timing-individual-operations), then add
`--profile-stages` to the harness. Each row gets a `stages` object with call
counts and total milliseconds. `--summarize` prints a table for each phase.

| Counter | Covers |
|---|---|
| `rpc-open` | The `open_profile` request: preferences, root connection and root checks. |
| `rpc-scan` | The whole `scan` request up to the result object. It contains every counter below except `json-send`. |
| `scan-connect`, `find-updates`, `reconcile`, `scan-commit` | The parts of `Uicommon.Session.scan`. A first scan commits the archive in `scan-commit`. |
| `archive-lock`, `archive-load`, `root-check` | Per root, inside `find-updates`. Root checks run before and after scanning. |
| `find-local` | The walk of one replica, including the counters below. |
| `fpcache-init`, `fpcache-finish` | Loading and saving the fingerprint cache. |
| `list-dir` | Reading one directory's entries. |
| `stat` | `Fileinfo.get` for each scanned path. |
| `fingerprint` | `Fpcache.fingerprint`, including cache hits. |
| `ipc-prepare` | Filtering results, collecting the matching-file sample and building the result. It contains `json-build`. |
| `json-build` | Converting the differences and summary to JSON values. |
| `json-send` | Serializing and writing the result to the pipe. |

Nested counters overlap. At 100,000 unchanged files the instrumented engine
took [6.5% longer](#where-compare-spends-its-time), about 2 µs per timed
call. Use uninstrumented builds for speed claims. The client's share is about `compare_ms` minus
`rpc-open`, `rpc-scan` and `json-send`. That includes the pipe, JSON parsing
and the presenter.

CI runs one 201-file repetition with no timing threshold. The pre-change client
used `std::vector` rows. To measure it, build `Compare_bench.cpp` against
the exported sources of that revision. Use a copy of
[`FakeSyncView.h`](../gui/tests/FakeSyncView.h) that stores a vector and implements `updateRow`.

## Generated data

These benchmarks run production code on generated results in the shape of the
desktop comparison tree. They measure CPU and memory work. They say nothing
about directory listings, file reads, Defender or drives.

```powershell
opam exec -- dune exec test/bench.exe -- --suites engine --label new --out new.jsonl
python -B test/bench_compare.py --client-only --target local `
    --build base C:\bench\unison_compare_bench.exe _build/default/test/bench.exe `
    --build new gui/build/tests/unison_compare_bench.exe _build/default/test/bench.exe `
    --out client.jsonl
```

The `engine` suite takes about 23 s for three repetitions. `--scale` changes
the 100,000 entries. Use `--compare` on two result files.

| Phase | Covers |
|---|---|
| `reconcile-equal+save` | First comparison of matching replicas, including both archive writes to the state directory. |
| `equal-json` | Collecting the matching-file sample and totals. |
| `archive-write`, `archive-read` | Encoding and decoding one archive in memory, without its file, checksum or headers. |
| `fpcache-write`, `fpcache-read` | Saving and loading one fingerprint cache file. |
| `reconcile-changed` | Every file changed on one side. |
| `json-build`, `json-encode` | Building the differences and turning them into text. Engines since protocol version 2 do nearly all of it in `json-build`, so compare the sum. |

`--client-only` times the C++ client. It doesn't change a direction, so `edit_ms`
is zero. `bench.exe` takes the engine's place
and answers Compare at once with the same generated changes, encoded by the
production code. The time covers the pipe, parsing and the presenter. Use one
`bench.exe` for every client.

On December 22, 2026, before the [smaller item format](#smaller-comparison-results),
the results were close to the [stages measured on a real
tree](#where-compare-spends-its-time) with an older engine. Milliseconds at
100,000 files:

| Stage | Generated | Real tree, December 13 |
|---|---:|---:|
| First reconcile | 1,499 | 1,596 |
| Reconcile, all changed | 648 | 694 |
| Archive read, per side | 243 | 248 |
| Fingerprint cache read, per side | 261 | 241–287 |
| JSON build | 1,079 | 1,110 |
| JSON encoding (real tree includes sending) | 962 | 1,125 |
| Client, all changed | 1,848 | about 1,800 |

## Cache modes

The following modes apply to the OCaml harness.

- **warm**: dirty pages are flushed before each timed phase, so background
  writeback does not overlap the measurement. File data stays cached.
- **cold-file**: before each timed phase, every fixture file is flushed and
  purged from the Windows cache by opening it with `FILE_FLAG_NO_BUFFERING`.
  This needs no elevation. File data then comes from the device, but NTFS
  metadata (MFT records, directory indexes) stays cached.
- **cold-system**: chosen automatically when the benchmark runs elevated. It
  also empties the system working set and standby list, which drops metadata,
  so a scan hits the disk the way it does after a reboot. On Linux the same
  happens as root through `/proc/sys/vm/drop_caches`.

The output header states which cold mode was used. Cold mode drops the cache
before every phase, so each phase shows its device-bound cost on its own. That
models a dataset larger than RAM, or a sync run long after the last access.

## Comparing

`--compare BASE NEW` matches measurements by suite, bench, target and cache
mode and prints the change in median. Runs appended to the same file are pooled.
Each file must hold one label and commit. The verdict is `faster` or `SLOWER`
when an exact two-sided rank-sum test gives p ≤ 0.01, otherwise `within noise`.
`too few samples` means that no result could reach that level. Five samples per
build are enough, so alternate at least two runs of three.
The last line says how many false verdicts to expect from identical builds.
Repeat an isolated, unexpected `SLOWER` before acting on it.

Until December 22, 2026 the verdict only required sample ranges not to overlap,
and only the last run in each file counted. With three samples, identical builds
got a false verdict in about 10% of comparisons, half of them `SLOWER`. Earlier
verdicts in the results log used that rule.

To evaluate a change:

1. Run the baseline on the parent commit with `--label base --out base.jsonl`.
2. Run the same command on the change with `--label new --out new.jsonl`.
3. Repeat both steps, appending to the same files. Add rounds when a
   difference matters and the verdict is `within noise`.
4. Run `--compare base.jsonl new.jsonl` and record the result in the roadmap.

A change counts as an improvement only if no target or cache mode reports a
`SLOWER` that persists when repeated. Run both with the machine otherwise idle, on the same volumes, one
volume at a time.

### Spinning disks: compare over the same fixture

Comparing against a baseline from an earlier session works on the SSD but not
on a hard disk. Each run writes its fixture to a different part of the
platter, and that alone moved cold timings on `D:` by 15%, including phases
the change under test never touched. For HDD verdicts, build both versions,
keep one fixture and alternate the binaries.

Use two clean checkouts with the same benchmark harness. Build each with
`opam exec -- dune build test/bench.exe`. The commit field comes from the
working directory at runtime. Run each binary in its own checkout and
record its SHA-256. In PowerShell, adjust the two paths and use an empty
scratch directory for each experiment.

```powershell
$checkouts = @{ base = 'C:\Dev\velo-base'; new = 'C:\Dev\velo-new' }
$scratch = 'D:\test\paired-01'
New-Item -ItemType Directory -Path $scratch -ErrorAction Stop | Out-Null
foreach ($v in 'base', 'new', 'base', 'new') {
    Push-Location -LiteralPath $checkouts[$v] -ErrorAction Stop
    try {
        $bench = '.\_build\default\test\bench.exe'
        Get-FileHash $bench
        & $bench --dir $scratch --keep-fixtures --suites small --cache cold --label $v --out "$scratch\$v.jsonl"
        if ($LASTEXITCODE -ne 0) { throw "Benchmark failed for $v" }
    } finally {
        Pop-Location
    }
}
```

`--keep-fixtures` builds each source fixture once as `PATH\fixture_*` and
reuses it. Delete those directories when done.

## Reference machine

| Directory | Device | Bus | Notes |
|---|---|---|---|
| `C:\test` | Crucial P1 1 TB | NVMe SSD | System drive; archives live here. |
| `D:\test` | 4 TB 3.5" HDD | SATA HDD | Internal data disk. |
| `E:\test` | WD Elements 3 TB | USB HDD | Typical external backup disk. |

AMD Ryzen 7 3700X, 16 GB RAM, Windows 11, NTFS. Microsoft Defender real-time
protection is on, as it is for most users. It scans every file Unison creates,
which adds a fixed cost per file on every volume.

## Baseline on December 11, 2026

All three captured result files report `e532db4+dirty` for both the baseline
and candidate. Labels distinguish the measurements. The commit field alone
cannot reconstruct the binaries. Use these as historical measurements and
repeat with pinned builds before making release claims.

Default fixture sizes, three repetitions per measurement, medians shown, not
elevated (cold runs are `cold-file`). Raw results:
[`bench/2026-12-11-baseline-e532db4.jsonl`](bench/2026-12-11-baseline-e532db4.jsonl).

| Measurement | C: NVMe | D: SATA HDD | E: USB HDD |
|---|---|---|---|
| small: initial compare, warm | 342 ms | 289 ms | 294 ms |
| small: initial compare, cold | 597 ms | 9,910 ms | 1,402 ms |
| small: initial sync, warm | 2,031 ms | 1,250 ms | 5,417 ms |
| small: initial sync + flush, warm | 2,800 ms | 13,008 ms | 5,615 ms |
| small: initial sync + flush, cold | 2,983 ms | 19,181 ms | 8,496 ms |
| small: no-change compare, warm | 221 ms | 152 ms | 153 ms |
| small: modified sync + flush (40 files), warm | 118 ms | 1,240 ms | 189 ms |
| large: initial sync + flush, warm | 698 ms | 997 ms | 1,077 ms |
| large: initial sync + flush, cold | 565 ms | 2,573 ms | 2,310 ms |
| hash 64 MiB, cold | 1,034 MiB/s | 50 MiB/s | 107 MiB/s |
| hash 500 x 4 KiB, cold | 6,676 files/s | 137 files/s | 4,036 files/s |

CPU only: BLAKE3 hashes 2,170 MiB/s in memory; serializing a 40,000-node
archive takes 16 ms and loading it 28 ms.

What the baseline shows:

- **Per-file overhead dominates small-file sync on every device.** Copying
  2,000 4 KiB files costs about 1 ms per file on NVMe, 2.7 ms on the USB disk
  and 6.5 ms per file on the SATA disk once the data is written. That is far
  above the cost of moving 4 KiB.
- **The USB disk writes synchronously.** Its `sync` and `sync+flush` times are
  equal, which is consistent with Windows' quick-removal policy turning write
  caching off. Every per-file write and metadata update waits for the device.
- **The cold SATA disk pays about one seek per small file**, even when only
  comparing. The USB disk does not, so this is likely layout on that fuller
  disk rather than access order in Unison.
- **The measured HDD reads were storage limited.** BLAKE3 ran at
  1.4–2.1 GiB/s while the disks delivered 50–107 MiB/s. Faster hashing can
  matter for [large files already in cache](#first-comparison-with-official-blake3).
- **Scanning cost with cold metadata is not measured yet.** This needs an
  elevated `cold-system` run, and decides whether batched directory
  enumeration is worth doing.

## Results log

### Changing one direction

December 24, 2026, on the [reference machine](#reference-machine), not elevated.
The engine answered each change of direction with the whole list, which the client
parsed again. It now returns [only the items asked for](adr/0005-ipc-json-rpc-protocol.md#protocol-version-2-surface).

`bench_compare.py --files 20000 --reps 6 --dense` on NVMe leaves one item out
after each comparison. The time runs from the click to the first page of rows,
without painting. Medians of six
([records](bench/2026-12-24-changed-only.jsonl), `751dcd53` before, `changed-only`
after). Both clients were built with the same benchmark code:

| Differences | Before | After | Of which the presenter |
|---|---:|---:|---:|
| 200 | 4.6 ms | 1.2 ms | 1.0 ms |
| 20,000 | 281 ms | 28 ms | 26 ms |

Comparison times stayed within noise. Changing many items at once still returns
all of them.

### Decoding archives in place

December 24, 2026, on the [reference machine](#reference-machine), not elevated.
Decoding an archive called a closure and allocated a buffer for each value, even
for single bytes. Archives and the fingerprint cache are already in memory, so
values are now read from there directly. The format is the same.

[Generated data](#generated-data), 100,000 files, medians of eight samples each in
two sessions ([records](bench/2026-12-24-direct-read-engine.jsonl), `d2107414`
before, `direct-read` after):

| Stage | Before | After |
|---|---:|---:|
| `archive-read`, per side | 225 ms | 132 ms |
| `fpcache-read`, per side | 243 ms | 149 ms |

The other stages stayed within noise. `reconcile-equal+save` and `fpcache-write`
flush files to the drive and varied by up to a factor of three with both builds.

A real tree on NVMe, 20,000 files per side, eight samples each
([records](bench/2026-12-24-direct-read-real.jsonl)):

| Phase | Before | After | Change |
|---|---:|---:|---:|
| Unchanged | 298 ms | 259 ms | −13% |
| 1% changed | 319 ms | 276 ms | −14% |
| First comparison | 1,696 ms | 1,684 ms | noise |

With 5,000 files a prototype was 8% faster when unchanged, within noise. Both
engines ran from a folder that Defender doesn't scan, so the absolute times may
be lower than elsewhere.

Two further ideas were measured with prototypes. Building each folder's sorted map
without comparing names again would bring `archive-read` to about 93 ms, but the
standard library's `Map` has no function for it. Decoding both archives at once on
two domains would save another 40–60 ms at 100,000 files.

### Loading the fingerprint cache on demand

December 22, 2026, on the [reference machine](#reference-machine), not elevated.
The [compare-stage patch](#timing-compare-stages) at `88161dc6` showed where an
unchanged Compare of 10,000 files per side on NVMe spends its time
([records](bench/2026-12-22-compare-stages.jsonl), medians of five runs, 245 ms
with the timers):

| Stage, both replicas | ms |
|---|---:|
| Loading the fingerprint cache | 60 |
| Loading the archives | 60 |
| Listing directories | 51 |
| Collecting the matching-file sample | 13 |
| File metadata from the listing | 9 |
| Locking the archives | 7 |

The cache holds the digests of files hashed by an earlier scan. An unchanged
Compare never looks anything up in it. It is now read at the first lookup.
Seven samples each ([records](bench/2026-12-22-lazy-cache.jsonl)):

| Phase | Before | After | Change |
|---|---:|---:|---:|
| Unchanged | 226 ms | 174 ms | −23% |
| 1% changed | 222 ms | 199 ms | −10% |
| Every file changed | 397 ms | 371 ms | −7% |
| First comparison | 1,106 ms | 1,113 ms | noise |

The engine's peak memory for an unchanged Compare fell from 37 to 29 MiB.
`after-copy`, the same new engine from another file, gave the same verdicts.

Two other attempts were dropped. Decoding integers without boxing changed
`archive-read` from 245 to 233 ms, within noise. A minor heap of 1 or 4 million
words instead of 256,000 did not make the generated-data stages faster.

### Fewer calls per hashed file

December 22, 2026, on the [reference machine](#reference-machine), not elevated.
Hashing a small file took seven file system calls. Three opened the path a
second time to check that nothing had changed, and one read past the end. The
[check](ARCHITECTURE.md#invariants-to-preserve) now uses the handle that is already open,
and reading stops at the expected size. Four calls remain: open, read, check and
close. With parallel reads the check also moved from the scan thread to the
readers.

A real tree on NVMe, 10,000 files per side, six samples each
([records](bench/2026-12-22-file-calls.jsonl)):

| Phase | Before | After | Change | I/O calls |
|---|---:|---:|---:|---:|
| First comparison | 1,616 ms | 980 ms | −39% | 142,101 → 82,074 |
| Every file changed, not hashed yet | 1,477 ms | 1,108 ms | one sample | 70,975 → 41,268 |
| Every file changed | 367 ms | 362 ms | noise | same |
| 1% changed | 215 ms | 210 ms | noise | same |
| Unchanged | 212 ms | 211 ms | noise | same |

`after-copy`, the same new engine from another file, gave the same verdicts.

On the internal SATA hard drive with 3,000 files per side, warm, five samples
each ([records](bench/2026-12-22-file-calls-sata.jsonl)), a first comparison
took 741 instead of 846 ms (p = 0.03, not enough for a verdict). The other
phases were within noise.

With 2,000 files, [the automatic parallel mode](bench/2026-12-22-file-calls-modes.jsonl)
made 326 more calls per comparison than `parallelhash = true` and 354 more than
`false`. The number did not depend on the phase. It is the fixed cost of asking
Windows whether each drive is an SSD. Unchanged comparisons took 64 ms with it
and 61 ms without, within noise.

### Faster reconciliation

December 22, 2026, on the [reference machine](#reference-machine), not elevated.
Files that match on both sides used to be added to the archive one at a time,
rebuilding the path from the root for each. The archive and the matches are now
walked together. The size of a changed file comes from its update instead of an
archive lookup. Integers are encoded without boxing, with the same bytes.

[Generated data](#generated-data), 100,000 files, medians of six samples each
([records](bench/2026-12-22-reconcile-engine.jsonl), `r0` before, `r1` after):

| Stage | Before | After |
|---|---:|---:|
| `reconcile-equal+save` | 1,278 ms | 704 ms |
| `reconcile-changed` | 592 ms | 185 ms |
| `archive-write` | 119 ms | 96 ms |
| `fpcache-write` | 158 ms | 132 ms |

The other stages stayed within noise.

A real tree on NVMe, 10,000 files per side, six samples each
([records](bench/2026-12-22-reconcile-real.jsonl)):

| Phase | Before | After | Change |
|---|---:|---:|---:|
| Every file changed | 392 ms | 352 ms | −10% |
| First comparison | 1,596 ms | 1,531 ms | −4% |
| 1% changed | 197 ms | 198 ms | noise |
| Unchanged | 213 ms | 214 ms | noise |

`after-copy`, the same new engine from another file, gave the same verdicts.

### Smaller comparison results

December 22, 2026, on the [reference machine](#reference-machine), not elevated.
[Protocol version 2](adr/0005-ipc-json-rpc-protocol.md#items) leaves empty and
repeated members out of each item. The engine encodes items one at a time and
no longer formats a tooltip for every file. The client parses objects into flat
lists and moves strings instead of copying them.

[Generated data](#generated-data), 100,000 changed files, medians:

| Stage | Before | After | Samples |
|---|---:|---:|---:|
| Engine, build and encode | 2,050 ms | 432 ms | 6 each |
| Client, pipe to first page | 1,938 ms | 603 ms | 5 each |
| Client peak working set | 754 MiB | 287 MiB | 5 each |
| Stand-in engine peak working set | 568 MiB | 219 MiB | 5 each |

The other engine stages stayed within noise. Labels `v1`, `v2` and `v3` in the
[engine](bench/2026-12-22-json-engine.jsonl) and
[client](bench/2026-12-22-json-client.jsonl) records are the old code, the
smaller format, and the smaller format with items encoded one at a time.

A real tree on NVMe, 10,000 files per side, six samples each
([records](bench/2026-12-22-json-real.jsonl)):

| Phase | Before | After | Change |
|---|---:|---:|---:|
| Every file changed | 691 ms | 403 ms | −42% |
| 1% changed | 221 ms | 201 ms | noise |
| Unchanged | 230 ms | 222 ms | noise |
| First comparison | 1,896 ms | 1,867 ms | −2% |

`after-copy` is the same new engine from another file. It agreed with `after`
on every phase except the first comparison, where its −2% was within noise.
Individual file updates took as long as before: Sync of 51 files 119 against
116–118 ms, and of 500 files 1,106 ms with both engines.

### First comparison with official BLAKE3

December 21, 2026. Two isolated MinGW builds from the Windows working tree
based on `485766ec`, including the directory query watchdog. The local engine
(`6857816a`) used the previous in-tree implementation.
The diagnostic engine (`64805350`) uses the [official BLAKE3 1.8.2 C
library](https://github.com/BLAKE3-team/BLAKE3/tree/df610ddc3b93841ffc59a87e3da659a15910eb46/c)
with Windows x86-64 assembly. Both use the same OCaml stubs, 64 KiB file
reads, cancellation checks, automatic parallel read policy and 32-byte
digests. No production dependency changed.

On a Ryzen 7 3700X, the [memory benchmark](bench/2026-12-21-blake3.ml)
timed one thread through the OCaml API. Each build ran six times, alternating
order. Up to 64 KiB it used one call per digest. Larger inputs used streaming
updates of 64 KiB. [Raw samples](bench/2026-12-21-blake3-cpu.jsonl) are
nanoseconds per digest. Median throughput in MiB/s was

| Input | Local | Official |
|---|---:|---:|
| 4 KiB | 698 | 2,738 |
| 64 KiB | 2,234 | 4,480 |
| 1 MiB | 2,197 | 4,401 |
| 64 MiB | 1,844 | 3,579 |

The desktop [comparison harness](../test/bench_compare.py) used identical
generated files on the workspace NVMe drive. The client (`3f546e43`) checked
equal counts and bytes, then verified the unchanged and changed scans.
Each initial scan started without archives. The table uses warm file data
and excludes repetition zero, since only one implementation gets the first
read of freshly written files. [Full timings](bench/2026-12-21-blake3-compare.jsonl)
include all phases. An unrelated comparison was active during the experiment.

| Files per side | Runs per build | Local median | Official median | Change |
|---|---:|---:|---:|---:|
| 1,800 × 32 B | 4 | 865 ms | 884 ms | +2% |
| 1,200 × 4 KiB | 4 | 627 ms | 660 ms | +5% |
| 400 × 256 KiB | 4 | 326 ms | 320 ms | −2% |
| 48 × 4 MiB | 6 | 582 ms | 471 ms | −19% |
| 8 × 16 MiB | 4 | 390 ms | 243 ms | −38% |
| 4 × 64 MiB | 6 | 464 ms | 327 ms | −30% |

Official BLAKE3 won 15 of 16 paired runs with files of 4 MiB or larger.
There was no consistent gain on smaller files. These timings include opens,
reads, reconciliation and archive work. At 40 MiB/s, reading 1 GiB takes
25.6 seconds. Using the 64 MiB memory rates, hashing that data would take
about 0.56 or 0.29 seconds respectively. Even if reads and hashing never
overlap, that difference saves about 1% of elapsed time. This is an estimate.
The two builds have yet to be compared on cold HDD data.

To repeat the experiment on Windows after integration, use an unused
`_build/compare-b3` directory, Git history including `485766ec` and a
built desktop benchmark. The [build script](bench/2026-12-21-blake3.py)
creates isolated source copies. It restores the old hash core from Git in
one copy and keeps the vendored library in the other. Both use the current
scan scheduler and bindings, so the executable hashes will differ from
the original experiment. Run from the repository root.

```powershell
opam exec -- python -B docs/bench/2026-12-21-blake3.py
python -B docs/bench/2026-12-21-blake3.py --measure
$work = "_build/compare-b3"
$client = "gui/build/tests/unison_compare_bench.exe"
foreach ($case in @(@(1800,32,4), @(1200,4096,4), @(400,262144,4), @(48,4194304,6), @(8,16777216,4), @(4,67108864,6))) {
    $count, $size, $reps = $case
    python -B test/bench_compare.py --pair $work $work --target local `
        --build local $client "$work/local/_build/default/src/linktext.exe" `
        --build official $client "$work/official/_build/default/src/linktext.exe" `
        --files $count --file-size $size --reps $reps --out "$work/compare.jsonl"
}
```

### Parallel file fingerprinting

On December 13, 2026, two six-round trials ran on the Windows CT1000P1SSD8
NVMe drive with warm NTFS data. Both used the working tree based on
`de3f9a7`. The repeat used the rebuilt benchmark (SHA-256 prefix
`fca51614`). [Samples](bench/2026-12-13-workers.jsonl) list the first
trial followed by the repeat. The target path is abbreviated to NVMe.

```powershell
opam exec -- dune exec test/bench.exe -- --dir C:\test --suites workers --cache warm --reps 6 --out workers.jsonl
```

Each [trial](../test/bench.ml) creates 4,000 files of 32 bytes and
computes a serial reference. Workers each take a contiguous range and
call the engine's [Fingerprint.file](../src/fingerprint.ml). The timing
includes worker creation, file opens, reads, BLAKE3, closes and joins.
The order rotates each round. Every timed pass matched every reference
fingerprint. The table uses median milliseconds [minimum, maximum].

| Workers including the caller | First trial | Repeat |
|---:|---:|---:|
| 1 | 282.8 [269.8, 311.1] | 246.1 [237.6, 273.5] |
| 2 | 158.7 [140.6, 205.3] | 136.0 [131.4, 146.7] |
| 4 | 102.2 [94.8, 118.0] | 92.9 [89.9, 94.5] |

Four workers processed these files 2.65–2.77 times as fast as one.
This measures one component of first comparisons. Unchanged files with
reusable fingerprints avoid this work. The test excludes traversal,
cache and archive management, reconciliation, JSON and transfer safety
checks. It provides no timing for parallel copies or cold disks.

### Parallel reads during Compare

December 13, 2026, on the [reference machine](#reference-machine), not elevated,
with Microsoft Defender real-time protection on. The working tree is based on
`de3f9a7` (engine SHA-256 `42610186`, client `d2a57889`). `serial` and
`parallel` run the same engine. `parallel` set `parallelhash = true`. The command
below uses the current harness syntax, which names a mode for each build:
`on`, `off` or `auto`, the default, which sends no preference. `baseline` is the engine before this change (`2ea2326b`),
measured on NVMe only. Each target ran `--reps 3` without `--dense`, with both
replicas on the same drive.
The [raw records](bench/2026-12-13-parallel-compare-final.jsonl) are from this
engine. An [earlier run](bench/2026-12-13-parallel-compare.jsonl) of a
preliminary build (`a2cdfdf4`) gave the same picture.

```powershell
python -B test/bench_compare.py --pair C:\test C:\test --target NVMe `
    --build serial gui/build/tests/unison_compare_bench.exe _build/default/src/linktext.exe `
    --build parallel gui/build/tests/unison_compare_bench.exe _build/default/src/linktext.exe `
    --build baseline gui/build/tests/unison_compare_bench.exe C:\bench\2ea2326b.exe `
    --parallel-hash serial off --parallel-hash parallel on --files 10000 --reps 3 --out nvme.jsonl
```

Warm medians in milliseconds [minimum, maximum]:

| Phase | Target, files per side | Serial | Parallel | Change |
|---|---|---:|---:|---:|
| First comparison | NVMe, 10,000 | 2,813.8 [2,702.8, 2,929.0] | 1,911.7 [1,780.9, 1,948.3] | −32% |
| First comparison | SATA HDD, 1,500 | 378.0 [361.5, 390.0] | 300.8 [283.4, 309.6] | −20% |
| First comparison | USB HDD, 1,500 | 498.8 [438.4, 643.4] | 284.2 [266.3, 331.0] | −43% |
| Unchanged | NVMe, 10,000 | 224.0 [223.7, 245.2] | 223.7 [223.4, 231.1] | none |
| 1% changed | NVMe, 10,000 | 277.1 [235.5, 307.1] | 235.7 [230.0, 244.9] | noise |

- **Only first comparisons gain.** The engine reads ahead only for new files
  without a cached fingerprint. Unchanged and 1% changed runs on all three
  drives stayed within a 16 ms timer tick of serial.
- **Parallel reads cost CPU.** On NVMe, engine CPU time rose from 2.6 s to
  3.8 s for a 0.9 s shorter comparison. Peak engine memory rose by about
  1.5 MiB.
- **The default path did not regress.** With the setting off, the new engine
  matched `baseline` within run-to-run variation (2,814 against 2,741 ms
  first, 224 against 231 ms unchanged).
- **Hard drive results are from cache.** The 1,500 files per side fit in the
  file cache, so the HDD rows measure CPU overlap, not seeks. Fresh rows only
  exist for the first build of each run and are not comparable. Cold HDD reads
  need an elevated `--cache cold` run, which has not been done. That is the
  case where four concurrent reads could cost more seeks than they save, so
  hard drives must not get parallel reads.

An elevated `--cache cold` run on the USB HDD followed with the same engine and
client ([records](bench/2026-12-13-parallel-compare-cold-usb.jsonl)). Cold
medians in milliseconds:

| Phase | Serial | Parallel | Change |
|---|---:|---:|---:|
| First comparison | 686.0 [656.9, 693.0] | 361.5 [346.2, 532.1] | −47% |
| Unchanged | 109.8 [93.3, 110.0] | 109.9 [93.3, 110.3] | none |
| 1% changed | 109.2 [97.2, 110.6] | 96.1 [95.2, 110.1] | noise |

This shows no regression from parallel reads on a cold USB HDD, but it does
not show that seeks are safe. NTFS stores files this small (32 bytes) inside
their MFT records. Reading them needs no separate seek, and the cold serial
first comparison cost only about 0.2 ms per file.

The repeat used `--file-size 262144`, 750 MiB across both replicas, so each
read is a separate extent and the data exceeds a typical drive cache
([records](bench/2026-12-13-parallel-compare-cold-usb-256k.jsonl), client
`74e11c25`, same engine). Cold medians in milliseconds:

| Phase | Serial | Parallel | Change |
|---|---:|---:|---:|
| First comparison | 23,969.3 [23,877.4, 23,998.1] | 39,964.0 [39,936.3, 40,252.5] | +67% |
| Unchanged | 78.5 [77.7, 937.5] | 79.4 [77.4, 95.0] | none |
| 1% changed | 204.5 [155.6, 347.6] | 218.5 [94.7, 374.7] | noise |

- **Parallel reads slow a hard drive down when file data needs seeks.**
  Serial reading averaged about 31 MB/s. Four concurrent readers made the head
  move between files and averaged about 19 MB/s. The three runs in each mode
  were within 1.3% of each other.
- **CPU is not the limit.** Engine CPU time was 1.4 s serial and 1.6 s
  parallel against 24–40 s elapsed.
- **Avoid forced read-ahead on a single hard drive.** The 47% gain with 32-byte
  files and the warm HDD gains above come from overlapping CPU work and do
  not carry over to real data on a cold disk. The SATA HDD has not been
  measured this way. It is expected to behave similarly.

#### Freshly written files on NVMe

December 14, 2026, same engine (`42610186`), client `74e11c25`. Each
invocation ran one build, so each got its own fresh first read of newly
written files. Two rounds alternated the order
([records](bench/2026-12-14-parallel-compare-fresh-nvme.jsonl)). 10,000 files
of 32 bytes per side:

| Fresh first comparison | Round 1 | Round 2 |
|---|---:|---:|
| Serial | 89,326 ms | 89,609 ms |
| Parallel | 22,701 ms | 22,353 ms |

Parallel reads were four times as fast. Engine CPU time was about 7.5 s in
both modes, so the engine mostly waited. Microsoft Defender's on-access scan
of new files is the likely cause, and four concurrent opens let four scans
overlap. Defender stayed on, so this is not isolated. An engine test run
overlapped the last serial sample, which matched the first within 0.3%.

#### Automatic detection

December 14, 2026, with `parallelhash` defaulting to automatic (engine
`4be50404`, client `98f26c7e`), not elevated. `off`, `auto` and `on` builds ran
the same engine ([records](bench/2026-12-14-parallel-auto.jsonl)). Windows
reported no seek penalty for the NVMe volume and a seek penalty for both
HDDs. Warm first comparisons, medians in milliseconds:

| Target, files per side | Off | Auto | On |
|---|---:|---:|---:|
| NVMe, 10,000 (3 runs) | 2,612.6 [2,610.7, 2,764.4] | 1,726.6 [1,692.8, 1,821.7] | 1,739.6 [1,733.7, 1,871.5] |
| SATA HDD, 1,500 (5 runs) | 391.9 [373.9, 534.5] | 393.3 [360.7, 468.0] | 282.3 [279.0, 313.9] |
| USB HDD, 1,500 (5 runs) | 435.3 [376.9, 500.7] | 407.0 [390.0, 422.0] | 297.8 [295.4, 313.5] |

Automatic matched forced parallel reads on NVMe and serial reads on both
HDDs. Forced reads were faster on the HDDs here only because these small
warm files need no seeks. Unchanged comparisons were within 16 ms across all
modes.

### Desktop comparison baseline at 10,000 and 100,000 files

December 13, 2026, on the [reference machine](#reference-machine), not elevated,
with Microsoft Defender real-time protection on. The engine is `4ca0dc9`, which
has the same code as `d74a3a5` (engine SHA-256 `eb3afb39`). The client is
`4ca0dc9` with the engine counters added to
[`Compare_bench.cpp`](../gui/tests/Compare_bench.cpp). Both replicas were on
the NVMe drive. The [raw records](bench/2026-12-13-compare-baseline-nvme.jsonl)
come from one `--dense --reps 5` run per size. Warm cells show the median of
five runs with the range in brackets. Fresh cells are the single first read of
newly written files.

| Phase | 10,000 files, ms | 100,000 files, ms |
|---|---:|---:|
| First comparison, fresh | 79,179 | 803,505 |
| First comparison, warm | 3,514 [3,491, 3,680] | 34,072 [33,834, 34,153] |
| Unchanged | 1,286 [1,254, 1,403] | 11,710 [11,660, 11,921] |
| 1% changed, fresh | 1,800 | 16,163 |
| 1% changed, warm | 1,241 [1,219, 1,251] | 11,477 [11,413, 11,729] |
| All changed, fresh | 42,614 | 392,439 |
| All changed, warm | 1,641 [1,633, 1,731] | 16,482 [16,413, 17,802] |

| Peak working set, MiB | 10,000 engine | 10,000 client | 100,000 engine | 100,000 client |
|---|---:|---:|---:|---:|
| First comparison, warm | 39 | 9 | 231 | 9 |
| Unchanged | 37 | 9 | 175 | 9 |
| All changed, warm | 80 | 80 | 702 | 752 |

- **Warm comparisons scale linearly and are bound by engine CPU.** Engine
  CPU time was within 1% of the warm unchanged compare time at both sizes,
  and 77% of it was kernel time. Most of the time goes to file system calls,
  not to waiting for the drive.
- **Freshly written files are 22 to 26 times slower to read** than warm files
  when every file is hashed.
  The engine used 67 s of CPU during the 804 s fresh first comparison, so it
  was mostly waiting. Defender's on-access scan is the likely cause. This
  was not isolated, because Defender stays enabled for these measurements.
  Users meet this case when comparing right after copying a large folder in.
- **A large result list costs memory on both sides.** 100,000 differences
  took 702 MiB in the engine and 752 MiB in the client, about 7 KiB per row
  in each process. Showing the presenter's first page took 173 ms.
- Cold NTFS metadata needs an elevated `--cache cold` run and is not
  measured yet.

### Where Compare spends its time

The [compare-stage patch](#timing-compare-stages) ran with the same client and
fixture shape, `--dense --reps 3`. The [raw records](bench/2026-12-13-compare-stages.jsonl)
hold every counter. Medians in milliseconds for warm runs at 100,000 files:

| Counter | Unchanged | First comparison | All changed |
|---|---:|---:|---:|
| `compare_ms` (client) | 12,477 | 34,388 | 20,787 |
| `rpc-scan` | 12,420 | 34,345 | 17,824 |
| `stat`, 202,002 calls | 8,100 | 8,215 | 10,909 |
| `list-dir`, 2,002 directories | 2,613 | 2,615 | 2,774 |
| `fingerprint` | — | 20,547 | 361 |
| `archive-load` | 496 | 0 | 530 |
| `fpcache-init` | 481 | 0 | 573 |
| `reconcile` | 0 | 1,596 | 694 |
| `scan-commit` | 0 | 648 | 0 |
| `json-build` | 0 | 0 | 1,110 |
| `json-send` | 12 | 12 | 1,125 |

- The engine accounts for all but about 45 ms of an unchanged Compare. With
  100,000 differences, the client needs about 1.8 s after the engine has
  sent its result, of which the presenter takes 233 ms. The rest is reading
  and parsing the JSON.
- **Reading each file's metadata takes 40 µs.** That is 65% of an unchanged
  Compare. Listing directories adds 13 µs per entry, another 21%.
- Hashing 32-byte files costs 103 µs each. That is opening, reading and
  closing a file, not BLAKE3.
- With 100,000 differences, building and sending the JSON result takes 2.2 s.
- The instrumented unchanged Compare took 6.5% longer than the uninstrumented
  baseline at 100,000 files. At 10,000 files the ranges overlapped.

### Windows metadata calls

[`bench_metadata.py`](../test/bench_metadata.py) walks one disposable tree with
several Windows APIs in a shuffled order each round. It only reads. It records
wall time and the probe's own kernel and user CPU time.

```powershell
python -B test/bench_metadata.py C:\test --target NVMe --files 10000 --rounds 5 --out metadata.jsonl
```

[Results](bench/2026-12-13-metadata-probe.jsonl) on the NVMe drive, median
microseconds per entry. The 100,000-file run used three rounds. It predates
the two `find-*` strategies.

| Strategy | 10,100 entries | 101,000 entries |
|---|---:|---:|
| `os.scandir` names only | 13.8 | 14.0 |
| `FindFirstFileW` names only, as `Unix.readdir` | 14.6 | — |
| `FindFirstFileExW` with `FindExInfoBasic` and large fetch | 2.3 | — |
| Enumeration plus the engine's per-file open and query | 59.4 | 61.2 |
| Enumeration plus `GetFileInformationByName` per file | 54.3 | 53.9 |
| `FileIdExtdDirectoryInfo` on a directory handle, with all metadata | 3.5 | 3.3 |

- `FindFirstFileW` also returns each entry's 8.3 short name. Skipping it made
  name listing six times faster. The engine listed directories this way.
- `GetFileInformationByName` saves only 10% compared with opening each file.
  This explains the [rejected metadata lookup](#rejected-metadata-lookup).
- Reading all metadata through directory handles costs less than listing
  names did. Replacing per-file queries this way could save most of the
  `stat` time. See the [roadmap](ROADMAP.md#6-speed-up-comparison-and-review)
  for the correctness questions.

### Listing directories without short names

The engine listed directories through OCaml's `Unix.readdir`, which calls
`FindFirstFileW`. Windows now uses `FindFirstFileExW` with `FindExInfoBasic`
and `FIND_FIRST_EX_LARGE_FETCH` ([`win_list_directory`](../src/system/system_win_stubs.c)).
The names, order handling and validation are unchanged. Errors now use the same
storage classification as `lstat`, so a lost drive or share during a listing
stops the scan instead of reading as an empty folder.

The [paired run](bench/2026-12-13-listdir-paired.jsonl) on December 13, 2026
alternated the original engine (`4ca0dc9`, SHA-256 `eb3afb39`) and the new
engine (SHA-256 `1076f6eb`) over the same NVMe fixture. Both used the same
client. Each cell shows the median of five warm runs in milliseconds, with
the range in brackets.

| Phase | Files | Original | New | Change |
|---|---:|---:|---:|---:|
| Unchanged | 10,000 | 1,214.8 [1,209.7, 1,228.9] | 1,006.5 [992.4, 1,010.8] | −17.1% |
| 1% changed | 10,000 | 1,228.9 [1,212.1, 1,451.2] | 1,007.8 [1,003.0, 1,318.7] | −18.0% |
| All changed | 10,000 | 1,717.3 [1,689.8, 2,607.4] | 1,446.6 [1,428.8, 1,467.0] | −15.8% |
| First comparison | 10,000 | 3,561.4 [3,446.5, 3,999.6] | 3,213.4 [3,202.5, 3,377.7] | −9.8% |
| Unchanged | 100,000 | 11,805.4 [11,765.9, 12,196.8] | 9,687.8 [9,677.6, 10,122.2] | −17.9% |
| 1% changed | 100,000 | 12,003.9 [11,641.7, 12,553.8] | 9,560.4 [9,550.2, 9,850.5] | −20.4% |
| First comparison | 100,000 | 34,487.6 [34,183.3, 35,462.5] | 32,257.4 [32,054.5, 33,916.1] | −6.5% |

In every phase except 1% changed at 10,000 files, the slowest new run was
faster than the fastest original run. In that phase, one new sample of
1,318.7 ms overlapped. The savings match the
[profiled](#where-compare-spends-its-time) `list-dir` time. Engine and client
memory were unchanged. Claude Code stopped the run during the 100,000-file
all-changed phase because the computer ran low on memory. That phase is still
missing.

The same engines then ran at 10,000 files, `--dense --reps 5`, with both
replicas on the USB HDD ([records](bench/2026-12-13-listdir-paired-usb.jsonl))
and then on the SATA HDD ([records](bench/2026-12-13-listdir-paired-sata.jsonl)):

| Phase | Drive | Original | New | Change |
|---|---|---:|---:|---:|
| Unchanged | USB HDD | 1,014.1 [1,004.0, 1,037.9] | 814.2 [797.8, 836.0] | −19.7% |
| 1% changed | USB HDD | 1,023.3 [1,002.6, 1,053.2] | 817.2 [790.7, 844.0] | −20.1% |
| All changed | USB HDD | 1,729.4 [1,575.9, 2,424.7] | 1,332.0 [1,314.9, 1,340.8] | −23.0% |
| First comparison | USB HDD | 3,049.3 [2,862.1, 3,270.9] | 2,946.6 [2,748.0, 3,166.2] | −3.4% |
| Unchanged | SATA HDD | 842.0 [778.2, 862.1] | 830.5 [817.0, 904.4] | −1.4% |
| 1% changed | SATA HDD | 805.6 [801.6, 841.8] | 818.9 [772.1, 921.1] | +1.7% |
| All changed | SATA HDD | 1,265.1 [1,208.4, 2,054.2] | 1,265.8 [1,245.0, 1,441.0] | +0.1% |
| First comparison | SATA HDD | 3,109.9 [2,627.8, 3,257.6] | 2,945.0 [2,718.0, 3,294.7] | −5.3% |

- **The saving depends on whether the volume creates 8.3 names.** The NVMe
  system volume and the USB HDD create them. The SATA HDD volume does not, so
  `FindFirstFileW` had no short names to return there, and the two engines
  did not differ. `dir /x` on a new file shows which applies.
- These are warm runs, so the drive's speed does not enter. Warm unchanged
  comparisons on both hard drives were faster than on the NVMe system volume
  with the same engine. Per-file opens appear to cost more on the system
  volume. Cold runs on the hard drives still need an elevated prompt.

### Reading metadata from directory entries

The engine now applies the prototype
[patch](bench/2026-12-13-directory-stats.patch) below during the scan before
review, unless the `openeachfile` preference is set. Checks made during Sync
still open each file. The patch adds `win_directory_stats`, which reads a
folder's entries through one directory handle with
`GetFileInformationByHandleEx(FileIdExtdDirectoryInfo)`. The scan then uses
each entry's size, times, attributes and file ID instead of opening the file.
It computes the same `lstat` fields the engine's Windows `lstat` computes
from `FILE_ALL_INFORMATION`, except the link count, which nothing reads. It
falls back to per-file queries for:

- reparse points, so links keep lstat's tag policy and `follow`;
- file IDs wider than 64 bits;
- network shares, whose client may cache directory entries;
- file systems without this query;
- any folder whose first batch fails, where the name listing decides with
  its established errors.

A first version opened the folder without following links. The Windows
filesystem suite caught that a followed directory link then listed as empty.

#### When directory entries are stale

[`check_directory_entries.py`](../test/check_directory_entries.py) changes
files in a disposable folder and compares each directory entry with a query
on the file. It ran on all three drives
([records](bench/2026-12-13-directory-entries.jsonl)):

```powershell
python -B test/check_directory_entries.py C:\test --target NVMe --out entries.jsonl
```

| Case | NVMe | USB HDD | SATA HDD |
|---|---|---|---|
| Written and closed, truncated, times or read-only set, mapped write, replaced by rename | current | current | current |
| Appended, writer still open and not flushed | size, mtime, ctime stale | size, mtime, ctime stale | size, mtime stale |
| Same-size overwrite, writer still open | mtime stale | mtime stale | mtime stale |
| Appended and flushed, writer still open | current | current | current |
| Writer closed while another program keeps a read handle | current | current | current |
| Hard link changed through its other name | size, mtime, ctime stale | size, mtime, ctime stale | size, mtime stale |
| The same, after any open through this name | current | current | current |
| Symbolic link, junction | reparse tag reported | reparse tag reported | reparse tag reported |

An open writer's entry catches up when it flushes or closes. Compare would
see such a change one Compare later. That is the same as a write made just
after Compare, and propagation already rechecks the destination before
replacing it. **A change made through another hard link stays invisible**
until something opens the file by this name. The entry has no link count,
so the scan cannot tell which files are hard-linked.

#### Paired timing

The [paired run](bench/2026-12-13-entries-paired.jsonl) on December 13, 2026
alternated the listing engine (SHA-256 `1076f6eb`) and the first prototype over
the same disposable trees, `--reps 5`, with the same client. Runs at 10,000
files used `--dense`. The 100,000-file run omitted it to limit memory. Warm medians in milliseconds,
range in brackets:

| Phase | Drive, files | Listing engine | Prototype | Change |
|---|---|---:|---:|---:|
| Unchanged | NVMe, 10,000 | 1,007.0 [1,004.7, 1,038.0] | 236.5 [234.3, 236.9] | −76.5% |
| 1% changed | NVMe, 10,000 | 1,020.2 [1,008.9, 1,104.4] | 220.9 [203.8, 222.2] | −78.3% |
| All changed | NVMe, 10,000 | 1,476.4 [1,460.2, 2,477.9] | 677.9 [626.1, 689.2] | −54.1% |
| First comparison | NVMe, 10,000 | 3,318.1 [3,257.6, 3,429.7] | 2,646.7 [2,546.4, 2,746.5] | −20.2% |
| Unchanged | USB HDD, 10,000 | 786.2 [756.2, 788.9] | 219.7 [218.1, 222.9] | −72.1% |
| 1% changed | USB HDD, 10,000 | 772.5 [768.0, 789.5] | 205.6 [204.5, 206.8] | −73.4% |
| All changed | USB HDD, 10,000 | 1,232.1 [1,198.4, 2,027.8] | 649.0 [644.2, 671.7] | −47.3% |
| First comparison | USB HDD, 10,000 | 2,627.9 [2,618.0, 2,740.2] | 2,142.9 [2,094.2, 2,239.0] | −18.5% |
| Unchanged | SATA HDD, 10,000 | 754.1 [752.6, 769.9] | 219.4 [218.5, 221.6] | −70.9% |
| 1% changed | SATA HDD, 10,000 | 754.7 [739.1, 802.8] | 205.6 [204.7, 221.3] | −72.8% |
| All changed | SATA HDD, 10,000 | 1,222.5 [1,199.0, 1,915.6] | 675.1 [660.0, 691.9] | −44.8% |
| First comparison | SATA HDD, 10,000 | 2,560.8 [2,439.2, 2,621.2] | 2,035.2 [2,009.8, 3,104.6] | −20.5% |
| Unchanged | NVMe, 100,000 | 9,672.5 [9,627.7, 9,683.9] | 1,853.9 [1,848.6, 1,861.1] | −80.8% |
| 1% changed | NVMe, 100,000 | 9,527.8 [9,511.2, 9,820.9] | 1,661.6 [1,654.8, 1,675.6] | −82.6% |
| First comparison | NVMe, 100,000 | 31,799.4 [31,675.7, 31,930.4] | 24,652.6 [24,590.8, 26,203.6] | −22.5% |

The ranges did not overlap in any phase. After the link fix, a
[confirmation run](bench/2026-12-13-entries-confirm.jsonl) of the final
prototype (SHA-256 `51374a5f`) on NVMe at 10,000 files, `--reps 3`, gave
the same result: unchanged 1,036.1 → 236.9 ms and 1% changed 1,069.2 →
222.4 ms. All runs were warm. Fresh first reads are still dominated by
reading every file, and cold runs need an elevated prompt.

The production engine (SHA-256 `17d789c3`) adds the `openeachfile`
preference and keeps Sync's checks on per-file queries. Its
[confirmation run](bench/2026-12-13-entries-production.jsonl) on NVMe at
10,000 files, `--reps 3`, measured unchanged 1,210.7 [1,170.8, 1,534.4] →
300.9 [299.2, 330.7] ms. It measured 1% changed 1,394.2 [1,212.6, 1,456.8] →
312.6 [302.2, 312.7] ms. Other work slowed both engines during this run, so
compare it with its own baseline only. The benchmark does not
time `openeachfile = true`. That setting uses the listing engine's code path.

### Review rows on demand

December 13, 2026, Windows 11, MinGW GCC 12.1 Release. The desktop client now
formats an ordinary result row the first time a pane asks for it. It previously
built every row whenever the list changed. Search compares a folded query
without copying each path. An already ordered or reversed result is not sorted
again. Both clients used the same engine (`eb3afb39`). The original client is
`d74a3a5`.

The [paired run](bench/2026-12-13-review-rows.jsonl) used 10,000 files per side
on one NVMe drive with `--dense --reps 5`. Medians are in milliseconds. The
all-changed rows exclude the first repetition, which read freshly written files.

| Phase | Compare, original → new | First page after scan | Clear search | Reverse sort |
|---|---:|---:|---:|---:|
| Unchanged | 1,233.9 → 1,222.4 | 0.71 → 0.16 | 0 → 0 | 0 → 0 |
| 1% changed | 1,222.3 → 1,220.6 | 2.08 → 1.48 | 0.42 → 0.17 | 0.42 → 0.20 |
| All changed | 1,739.7 → 1,691.3 | 65.7 → 12.9 | 43.8 → 5.5 | 46.7 → 3.9 |

Compare times overlapped in every phase. With 10,000 differences, the slowest
new first page (15.8 ms) was faster than the fastest original (58.0 ms). The
same held for clearing a search and sorting. Peak client memory was equal at
79.5 MiB. Both clients passed every path, order and direction check.

A [headless window test](../gui/tests/VeloSyncView_test.cpp) supplies 100,000
differences directly to the real view and measures the time until events are
processed. It excludes the engine and painting. Medians of three runs
alternating with the original, before the pane layout fix below:

| 100,000 rows | Original | New |
|---|---:|---:|
| Show results | 754.8 | 158.4 |
| Search with one match | 97.0 | 18.4 |
| Clear search | 600.1 | 85.0 |
| Reverse sort | 630.6 | 90.9 |
| Jump scroll | 5.8 | 5.7 |

The same test showed that the right pane stopped 12 px lower than the others at
the end of the list. Only that pane has a vertical bar, so it needed a horizontal
bar while the left pane did not. All three panes now reserve a horizontal bar.

#### Rejected metadata lookup

An experimental Windows metadata lookup for archived files did not shorten
repeat comparisons. In the [trial](bench/2026-12-13-metadata-trial.jsonl), the
unchanged-tree medians over five alternating rounds were 1,334.7 ms for
`d74a3a5` and 1,330.6 ms for the experiment. The experiment's client also had
an earlier version of on-demand rows, so compare only its `unchanged`
`compare_ms` values. The engine change was discarded. Its regression case,
a junction replacing an archived file, remains in the
[Windows filesystem tests](TESTING.md#windows-filesystem-tests). Most of the
unchanged-tree time is spent before the client receives a response. The next
step is to [time each engine stage](ROADMAP.md#6-speed-up-comparison-and-review).

### UNC file staging

December 13, 2026, Windows 11. The [suffix prototype](#testing-suffixes-in-the-engine)
would have reserved names that previously belonged to users. The production
engine creates a folder with the original temporary name for an individual
file on a UNC destination, then writes `payload.dat` inside. It holds the
folder open through installation and removes it by handle. This adds folder
operations to the cost of closing the file. The [architecture guide](ARCHITECTURE.md)
describes when the ordinary file staging path still applies.

The [paired measurements](bench/2026-12-13-unc.jsonl) used the same
NVMe disk for source and destination. The destination was accessed
directly or through the existing localhost share. The original engine
is `82dc703` and the new engine is `4576235`. Both were uninstrumented.
Run [the IPC benchmark](#individual-file-updates)
with `--files 100 --reps 3`. Use `--workload new-files`, `--extension txt`
or `--bytes-per-file 65536` individually for the extra rows. Each sample
verified the plan, installed contents and clean rescan. Times below are
medians in milliseconds for 100 actions. Each round reversed engine order.

| Destination | Files | Compare, original → new | Sync, original → new | Sync time reduction |
|---|---|---:|---:|---:|
| NVMe | 4 KiB `.dat` updates | 39.6 → 45.9 | 305.1 → 287.8 | Overlap |
| Loopback SMB | 4 KiB `.dat` updates | 101.0 → 111.3 | 2,698.8 → 2,068.5 | 23.4% |
| Loopback SMB | 4 KiB `.dat` new files | 32.4 → 43.8 | 2,013.3 → 1,606.5 | 20.2% |
| Loopback SMB | 4 KiB `.txt` updates | 119.7 → 104.7 | 2,599.2 → 2,182.6 | 16.0% |
| Loopback SMB | 64 KiB `.dat` updates | 134.0 → 115.4 | 3,101.8 → 2,605.1 | 16.0% |

For every loopback SMB workload, the slowest new Sync finished before
the fastest original Sync. Compare ranges overlapped in every workload,
as did NVMe Sync. In particular, the new-file Compare median rose by
11.4 ms with high variability. The timing results cover warm transfers
on this host. An independent SMB server, different share permissions
and a physical network still need [verification](TESTING.md#unc-file-staging).

### Staging and installation costs

On December 13, 2026 the [diagnostic engine](#timing-individual-operations)
ran three rounds per workload on Windows 11. Each round had 100 actions
and 4 KiB per file. The source was on NVMe. The destination was on the
same drive, accessed locally or through localhost SMB. The [raw profile](bench/2026-12-13-staging.jsonl)
includes every phase and call count.

Results below are median milliseconds per action, calculated by dividing
each round's elapsed time by 100 before taking the median.

| Operation | Local update | Local new file | Local folder | SMB update | SMB new file | SMB folder |
|---|---:|---:|---:|---:|---:|---:|
| Check source before copying | 0.068 | 0.072 | 0.187 | 0.066 | 0.060 | 0.173 |
| Check for stale staging entry | 0.052 | 0.053 | 0.050 | 0.224 | 0.223 | 0.217 |
| Create staging file exclusively | 0.322 | 0.352 | 0.335 | 1.749 | 1.750 | 1.829 |
| Copy data | 0.148 | 0.158 | 0.171 | 0.221 | 0.216 | 0.226 |
| Close staging file | 0.073 | 0.079 | 0.071 | 6.395 | 6.279 | 0.826 |
| Set and verify properties | 0.186 | 0.124 | 0.132 | 3.029 | 2.277 | 2.078 |
| Recheck source | 0.070 | 0.076 | 0.072 | 0.095 | 0.098 | 0.092 |
| Recheck destination | 0.374 | 0.203 | 0.143 | 5.521 | 1.615 | 0.911 |
| Install by rename | 0.909 | 0.809 | 2.168 | 4.803 | 4.610 | 6.001 |
| Sleep during rename retries | 0.000 | 0.000 | 0.248 | 0.000 | 0.000 | 0.000 |
| Entire propagation | 2.983 | 2.743 | 4.899 | 26.344 | 20.648 | 19.327 |

For updates, the stale-file check took less than 2% of propagation time
on either path. On NVMe the largest measured cost was the rename. On
loopback SMB the three largest costs were closing the staging file,
rechecking the destination and renaming. Creating a new file in an
existing folder reduced the destination check by 3.9 ms, but closing
the file still took over 6 ms. Inside a newly staged directory it
took 0.83 ms.

Only local directory installs recorded rename retries. The engine
slept five times across 300 installs, for 76.8 ms in total. The rename
counter already includes these waits.

#### Does the filename affect close time?

The [standalone probe](../test/bench_stage_close.py) varies the leaf
name, whether the parent has a staging name, and whether each file
gets a fresh folder. It shuffles the 16 combinations, creates each
file exclusively, writes 4 KiB once and times only Python's `os.close`.
It reads all files back before removing the private tree. Supply an
existing scratch directory. Repeat with a UNC path and a distinct label.

```powershell
python -B test/bench_stage_close.py C:\test --target NVMe
```

[Results](bench/2026-12-13-close.jsonl) for a shared, ordinary parent,
in median milliseconds per close across three rounds of 50 files per
case. The two long controls differ only in their final extension and
match the length of the staging name.

| Filename | NVMe | Loopback SMB |
|---|---:|---:|
| Short `.dat` | 0.065 | 0.756 |
| Long `.dat` | 0.072 | 0.761 |
| Long `.tmp` | 0.074 | 6.159 |
| Unison-style `.unison.f000.dat.<hash>.unison.tmp` | 0.070 | 6.239 |

The delay followed the file extension across all four parent layouts
on loopback SMB. This test does not identify the responsible Windows
component or measure the subsequent rename.

#### Testing suffixes in the engine

For the [suffix trials](bench/2026-12-13-suffix.jsonl), export `dc8f143`
as above and change only `tempFileSuffixFixed` in `src/os.ml` from
`.unison.tmp` to `.unison.stg` or `.unison.dat`. Skip the diagnostic
patch for the alternating production comparisons. Use only disposable
replicas. A changed suffix can hide unrelated files and expose old
staging entries to sync.

Median Sync times in milliseconds for three alternating rounds of
100 actions per build. Final files used `.dat` unless marked otherwise.
The new-file comparison for `.stg` was repeated
after a concurrent build finished. The table and records use the repeat.

| Destination | Workload | Original | Candidate | Candidate suffix |
|---|---|---:|---:|---|
| NVMe | Updates | 328.4 | 313.6 | `.stg` |
| Loopback SMB | Updates | 2,611.6 | 2,612.4 | `.stg` |
| Loopback SMB | New files | 2,138.0 | 2,140.3 | `.stg` |
| Loopback SMB | Updates | 2,630.6 | 2,044.9 | `.dat` |
| Loopback SMB | New files | 2,091.1 | 1,525.0 | `.dat` |
| NVMe | Updates | 326.7 | 291.1 | `.dat` |
| Loopback SMB | Updates to `.txt` files | 2,659.2 | 2,018.3 | `.dat` |

Changing to `.stg` produced overlapping Sync ranges in all three
comparisons. A separate diagnostic build with the same suffix still
spent 6.43 ms closing each file during SMB updates.

With `.unison.dat`, median loopback SMB Sync time fell **22.3% for
updates** and **27.1% for new files**. It fell **24.1% for updates
to `.txt` files**. In all three comparisons the slowest prototype Sync
beat the fastest original Sync. NVMe Sync ranges overlapped. SMB
Compare for new files rose from 32.4 to 39.2 ms, including a 198.4 ms
sample. Repeat that comparison before drawing conclusions.

These are warm, local loopback results on one Windows machine.
The [production implementation](#unc-file-staging) keeps the reserved
`.unison.tmp` suffix and uses a `.dat` payload inside it.

#### Two metadata experiments

The [uninstrumented trials](bench/2026-12-12-staging-trials.jsonl) alternated
production build `82dc703` and one prototype on the same fixture. Both
prototypes used working copies of `dc8f143`, which has the same production
source as `82dc703`. The records identify each executable by SHA-256.
The prototype source changes were discarded.

| Experiment | Workload | NVMe Sync, median ms | Loopback SMB Sync, median ms |
|---|---|---:|---:|
| `type1` used Windows attributes for ordinary file type checks during source review and rename | 100 updates × 3 rounds | 332.2 → 321.5 | 2,928.1 → 2,926.4 |
| `props3` skipped reading old properties when the source supplied the Windows write bit and extended metadata was disabled | 200 updates × 5 rounds | 693.5 → 677.3 | 5,549.5 → 5,535.8 |

Every pair of Sync ranges overlapped. The median changes were too small
to justify the extra code. Keep the existing checks and exclusive create.

#### Splitting the destination recheck

Before installing a staged file, `Update.checkNoUpdates` checks that
the destination still matches what was reviewed. The
[diagnostic patch](bench/2026-12-13-check-dest.patch) splits its
`check-dest` counter into these parts:

- `check-dest-root`: root identity, directory case and parent checks
  (`checkReplicaRoot`).
- `check-dest-scan`: the rescan of the destination path
  (`buildUpdateRec`). It contains the next two counters.
- `check-dest-stat`: the metadata lookup (`Fileinfo.get`).
- `check-dest-hash`: the fingerprint of the existing destination
  (`Fpcache.fingerprint`). The recheck uses `fastCheck=false`, so every
  update reads the file again. A new file is absent and isn't hashed.
- `check-dest-report`: marks files and explains any change.

On December 13, 2026, three rounds of 100 actions with 4 KiB per file
ran on NVMe, source and destination on the same drive. The
[raw records](bench/2026-12-13-check-dest.jsonl) hold every counter.
The table shows median milliseconds per action.

| Part of the recheck | Local update | Local new file |
|---|---:|---:|
| Root validation | 0.109 | 0.108 |
| Metadata lookup | 0.046 | 0.034 |
| Content verification | 0.124 | — |
| Rest of the rescan | 0.003 | 0.001 |
| Archive lookup, report and timer overhead | 0.006 | 0.006 |
| Entire destination recheck | 0.288 | 0.149 |
| Entire propagation | 2.266 | 1.954 |

The recheck costs 0.139 ms more for an update than for a new file.
Hashing the existing destination accounts for 0.124 ms of that. Root
validation costs the same in both workloads. It makes up 72% of the
recheck for a new file. Archive work and reporting are negligible.

Skipping the hash would leave only size and modification time to
detect an edit made after Compare. That is the case the
[next regression](TESTING.md#next-regression) must exercise first.
The totals are lower than the 0.374 and 0.203 ms in the
[earlier profile](#staging-and-installation-costs) from the same day.
Compare counters within one run, not across sessions. Loopback SMB
wasn't rerun.

### Existing file updates on Windows

December 12, 2026, Windows 11, OCaml 5.5.2. The [individual update
workload](#individual-file-updates) changed 300 files in six directories
per sample. Both tests used the same NVMe volume. The second accessed
the destination via a localhost UNC share. It includes SMB processing
without a physical network link or remote server.

[Three rotating rounds](bench/2026-12-12-updates.jsonl), medians in milliseconds.
`7dd2855` predates the per-operation identity checks. `c64dc43` added those
checks and storage error handling. `82dc703` reads the root type and full
ID together and reuses the result for the root component of that same
parent walk. All three keep the checks on subdirectories.

| Target and phase | 7dd2855 | c64dc43 | 82dc703 |
|---|---:|---:|---:|
| NVMe Compare | 79.6 | 78.5 | 83.7 |
| NVMe Sync | 1,041.7 | 922.1 | 1,063.7 |
| Loopback SMB Compare | 344.7 | 351.0 | 364.2 |
| Loopback SMB Sync | 8,529.7 | 9,285.1 | 8,337.8 |

**SMB Sync took 10.2% less time** than `c64dc43`. The slowest optimised
run (8,809 ms) beat the fastest previous run (9,151 ms). The result was
within the range of the older build without the per-operation checks.
SMB Compare ranges overlapped.

The local three-round run showed substantial variation. NVMe Sync ranges
overlapped and Compare flagged a slowdown of 5.2 ms. To check both, the
[two relevant builds ran again](bench/2026-12-12-updates-NVMe-repeat.jsonl)
on a fresh local fixture with the same 300-file workload. They alternated
order for seven rounds.

| NVMe repeat | c64dc43 median [min, max] ms | 82dc703 median [min, max] ms |
|---|---:|---:|
| Compare | 112.7 [85.8, 125.4] | 104.6 [91.6, 106.9] |
| Sync | 1,104.8 [1,063.7, 1,190.5] | 992.8 [961.8, 1,039.1] |

**NVMe Sync took 10.1% less time** in the repeat. The Compare slowdown
did not reproduce. Its ranges overlapped, so there is no clear change
in Compare speed. Keep these results scoped to warm, existing-file
updates. Other disk types, cold caches and a separate SMB server remain
to be measured.

### Fewer path lookups when setting file properties (2026-12-11)

Copying a small file on Windows set the modification time (`utimes`), the
read-only bit (`chmod`), then checked both with `lstat`, and the paranoid
check ran `lstat` again. Each call opened the file by path. A profile of 2,000
4 KiB files on the NVMe drive put these calls at about 345 µs of the 1,070 µs
spent per file. `Fs.set_times_perm` now does all of it through one handle:
`SetFileInformationByHandle(FileBasicInfo)` sets both, and the same handle
returns the stats used by both checks. It takes about 190 µs. Calls per file
fell from 8 to 4. Other platforms keep the separate calls.

Against the baseline ([raw](bench/2026-12-11-set-times-perm.jsonl)):

| small, initial sync | C: NVMe | D: SATA HDD | E: USB HDD |
|---|---|---|---|
| warm | 2,031 → 1,786 ms, **−12%** faster | within noise | 5,417 → 4,938 ms, **−9%** faster |
| cold | 2,352 → 1,981 ms, **−16%** faster | see below | within noise |

Modified-file sync got 10–14% faster on C:. No verdict was `SLOWER` on C: or
E: in any phase this change touches. On C:, small modified-compare (warm) and
large no-change compare (cold) came out `SLOWER`, but this change does not
touch the compare code; that is drift between sessions.

On D: the cross-session comparison reported cold small-file compare 15%
slower. The compare path is untouched, so a paired run over one fixture
settled it ([raw](bench/2026-12-11-set-times-perm-D-paired.jsonl)), cold,
base/new alternated twice:

| D: cold, small | base | new |
|---|---|---|
| initial compare | 11,353 / 11,313 ms | 11,169 / 11,248 ms |
| initial sync | 19,211 / 19,389 ms | 18,975 / 18,956 ms |
| initial sync + flush | 20,773 / 20,830 ms | 20,291 / 20,480 ms |

The change is neutral to slightly faster on the cold HDD (about −2%). There
the sync costs about 9.5 ms of seeking per file, so the 150 µs saved barely
registers. Reading and writing on the same spindle remains the bottleneck
on that disk.

# Benchmarking

Performance work in this fork is benchmark-guided: a change ships only when
the benchmarks show it helps, and it must not make any storage class slower.
Results from one fast NVMe SSD say little about the spinning disks and USB
drives many people sync to, so each change is measured on several kinds of
storage.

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
| `--suites LIST` | Any of `micro,hash,small,large` (default all). |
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
- **hash**: `Fingerprint.file` on one 64 MiB file and on 500 4 KiB files,
  read from the volume.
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
    --build 1a2b3c4 gui/build/bin/unison_compare_bench.exe _build/default/src/linktext.exe `
    --files 10000 --dense --reps 5 --out compare.jsonl
```

The harness writes 32-byte files, 100 per folder, to identical disposable
trees under each `--pair` directory. Each build gets its own isolated
`UNISON` directory. Nothing is synchronized. The phases run in this order:

| Phase | Replicas |
|---|---|
| `initial` | No archive. One repetition. |
| `unchanged` | Archive exists and nothing changed. |
| `one-percent` | Every hundredth left file rewritten with a later time. |
| `all-changed` | With `--dense`, every left file rewritten. |

Build order alternates each repetition. `initial` runs once, so the first
build reads freshly written files and the second gets warm metadata. Do not
compare builds on `initial` or on the first `all-changed` repetition. Both
pay for newly written files, which took 39–99 seconds here instead of 2–4.

- `compare_ms` runs from **Compare** until the presenter is idle and the first
  64 rows can be read. `present_ms` starts at the final engine callback.
- `search_ms`, `restore_ms` and `sort_ms` time one search with a single match,
  clearing it and reversing the path sort, each through the first page.
- `peak_bytes` is the client's peak working set. The engine is not included.
- After the timers, the harness checks the totals, matching count and bytes. It
  walks every result row to check path, descending order, selection and
  direction.

CI runs one 201-file repetition with no timing threshold. The pre-change client
used `std::vector` rows. To measure it, build `Compare_bench.cpp` against
the exported sources of that revision. Use a copy of
[`FakeSyncView.h`](../gui/tests/FakeSyncView.h) that stores a vector and implements `updateRow`.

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
mode and prints the change in median. The verdict is `faster` or `SLOWER` only
when the ranges of the samples do not overlap; otherwise it is `within noise`.
With the default three repetitions that is a conservative test. Raise
`--reps` when a difference matters and the verdict is `within noise`.

To evaluate a change:

1. Run the baseline on the parent commit with `--label base --out base.jsonl`.
2. Run the same command on the change with `--label new --out new.jsonl`.
3. Run `--compare base.jsonl new.jsonl` and record the result in the roadmap.

A change counts as an improvement only if no target or cache mode reports
`SLOWER`. Run both with the machine otherwise idle, on the same volumes, one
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
- **Hashing is never the bottleneck on spinning disks.** BLAKE3 runs at
  1.4–2.1 GiB/s; the disks deliver 50–107 MiB/s. Avoiding extra reads matters
  there; faster hashing does not.
- **Scanning cost with cold metadata is not measured yet.** This needs an
  elevated `cold-system` run, and decides whether batched directory
  enumeration is worth doing.

## Results log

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

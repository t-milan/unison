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
and change `--target`. Use an output file per experiment. Each invocation
appends separate rows per executable and phase. The older OCaml
`--compare` command expects one build per input file.

Each round rotates the order of the engines over the same two disposable
trees, with 50 files per directory. Every sample opens a private archive,
scans the matching replicas, rewrites all source files with new 4 KiB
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

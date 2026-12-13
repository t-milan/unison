"""Time desktop Compare and review on disposable local replicas. Never sync."""

import argparse
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import shutil
import statistics
import subprocess
from tempfile import TemporaryDirectory
import time


def write_file(root, i, stamp, changed=False, size=32):
    path = root / f"folder-{i // 100:05d}" / f"file-{i:07d}.dat"
    if i % 100 == 0 and not changed:
        path.parent.mkdir()
    seed = f"{i}/{changed}".encode()
    # NTFS keeps files under about 700 bytes inside the MFT record. Larger
    # sizes make each fingerprint read a separate data extent.
    path.write_bytes(hashlib.sha256(seed).digest() if size == 32 else hashlib.shake_256(seed).digest(size))
    os.utime(path, (stamp, stamp))


def is_elevated():
    if os.name != "nt":
        return os.geteuid() == 0
    import ctypes
    return bool(ctypes.windll.shell32.IsUserAnAdmin())


def defender_realtime():
    """Microsoft Defender real-time protection state, or None if unknown."""
    if os.name != "nt":
        return None
    try:
        run = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command",
                              "(Get-MpComputerStatus).RealTimeProtectionEnabled"],
                             capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.TimeoutExpired):
        return None
    return {"True": True, "False": False}.get(run.stdout.strip())


def purge_system_cache():
    """Drop file data and NTFS metadata from memory, as after a reboot.

    Same steps as bench_purge_system in bench_stubs.c: empty the system
    working set, write the modified list, then purge the standby list.
    Requires an elevated process."""
    import ctypes
    from ctypes import wintypes
    advapi = ctypes.WinDLL("advapi32", use_last_error=True)
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    ntdll = ctypes.WinDLL("ntdll")

    # winnt.h packs these to 4 bytes: 12 and 16 bytes, Privileges at offset 4.
    class LUID_AND_ATTRIBUTES(ctypes.Structure):
        _pack_ = 4
        _fields_ = [("Luid", ctypes.c_int64), ("Attributes", wintypes.DWORD)]

    class TOKEN_PRIVILEGES(ctypes.Structure):
        _pack_ = 4
        _fields_ = [("PrivilegeCount", wintypes.DWORD), ("Privileges", LUID_AND_ATTRIBUTES * 1)]

    kernel.GetCurrentProcess.restype = wintypes.HANDLE
    advapi.OpenProcessToken.argtypes = [wintypes.HANDLE, wintypes.DWORD, ctypes.POINTER(wintypes.HANDLE)]
    advapi.LookupPrivilegeValueW.argtypes = [wintypes.LPCWSTR, wintypes.LPCWSTR, ctypes.POINTER(ctypes.c_int64)]
    advapi.AdjustTokenPrivileges.argtypes = [wintypes.HANDLE, wintypes.BOOL, ctypes.POINTER(TOKEN_PRIVILEGES),
                                             wintypes.DWORD, ctypes.c_void_p, ctypes.c_void_p]
    kernel.SetSystemFileCacheSize.argtypes = [ctypes.c_size_t, ctypes.c_size_t, wintypes.DWORD]
    ntdll.NtSetSystemInformation.argtypes = [ctypes.c_int, ctypes.c_void_p, wintypes.ULONG]
    ntdll.NtSetSystemInformation.restype = ctypes.c_long

    token = wintypes.HANDLE()
    if not advapi.OpenProcessToken(kernel.GetCurrentProcess(), 0x0020 | 0x0008, ctypes.byref(token)):
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        for name in ("SeIncreaseQuotaPrivilege", "SeProfileSingleProcessPrivilege"):
            luid = ctypes.c_int64()
            if not advapi.LookupPrivilegeValueW(None, name, ctypes.byref(luid)):
                raise ctypes.WinError(ctypes.get_last_error())
            privileges = TOKEN_PRIVILEGES(1)
            privileges.Privileges[0].Luid = luid.value
            privileges.Privileges[0].Attributes = 2  # SE_PRIVILEGE_ENABLED
            # Success can still leave ERROR_NOT_ALL_ASSIGNED, so clear it first.
            ctypes.set_last_error(0)
            ok = advapi.AdjustTokenPrivileges(token, False, ctypes.byref(privileges), 0, None, None)
            if not ok or ctypes.get_last_error():
                raise RuntimeError(f"Cannot enable {name}; run the benchmark elevated")
    finally:
        kernel.CloseHandle(token)
    if not kernel.SetSystemFileCacheSize(ctypes.c_size_t(-1), ctypes.c_size_t(-1), 0):
        raise ctypes.WinError(ctypes.get_last_error())
    for command in (3, 4):  # MemoryFlushModifiedList, MemoryPurgeStandbyList
        value = ctypes.c_int(command)
        status = ntdll.NtSetSystemInformation(80, ctypes.byref(value), ctypes.sizeof(value))
        if status < 0:
            raise RuntimeError(f"NtSetSystemInformation({command}) failed: {status & 0xFFFFFFFF:#x}")


def clear_directory(path):
    for child in Path(path).iterdir():
        if child.is_dir() and not child.is_symlink():
            shutil.rmtree(child)
        else:
            child.unlink()


def read_stages(path):
    """Counters written by a diagnostic engine; see BENCHMARKING.md."""
    lines = Path(path).read_text(encoding="utf-8").splitlines()
    if lines.count("end") != 1 or lines[-1] != "end":
        raise RuntimeError(f"Expected one scan profile in {path}")
    stages = {}
    for line in lines[:-1]:
        name, calls, seconds = line.split()
        stages[name] = dict(calls=int(calls), total_ms=round(1000 * float(seconds), 3))
    return stages


SUMMARY_FIELDS = [
    ("compare_ms", "Compare ms", 1),
    ("present_ms", "Present ms", 1),
    ("engine_cpu_ms", "Engine CPU ms", 1),
    ("engine_peak_mib", "Engine MiB", 2**20),
    ("client_peak_mib", "Client MiB", 2**20),
]


def summarize(paths):
    groups = {}
    for path in paths:
        with open(path, encoding="utf-8") as f:
            for line in f:
                row = json.loads(line)
                if "engine_user_ms" in row:
                    row["engine_cpu_ms"] = row["engine_user_ms"] + row["engine_kernel_ms"]
                row["engine_peak_mib"] = row.get("engine_peak_bytes")
                row["client_peak_mib"] = row.get("peak_bytes")
                key = (row["target"], row["files"], row["label"], row["phase"], row.get("cache", "?"),
                       row.get("file_size", 32))
                groups.setdefault(key, []).append(row)
    print("| Target | Files | Label | Phase | Cache | n | "
          + " | ".join(f"{title} median [min, max]" for _, title, _ in SUMMARY_FIELDS) + " |")
    print("|---|---:|---|---|---|---:|" + "---:|" * len(SUMMARY_FIELDS))
    for key, rows in groups.items():
        cells = []
        for field, _, scale in SUMMARY_FIELDS:
            values = [r[field] / scale for r in rows if r.get(field) is not None]
            if not values:
                cells.append("—")
            elif len(values) == 1:
                cells.append(f"{values[0]:,.1f}")
            else:
                cells.append(f"{statistics.median(values):,.1f} [{min(values):,.1f}, {max(values):,.1f}]")
        files = f"{key[1]:,}" if key[5] == 32 else f"{key[1]:,} × {key[5] / 1024:,.0f} KiB"
        print(f"| {key[0]} | {files} | {key[2]} | {key[3]} | {key[4]} | {len(rows)} | " + " | ".join(cells) + " |")
    for key, rows in groups.items():
        profiled = [r["stages"] for r in rows if "stages" in r]
        if not profiled:
            continue
        print(f"\nStages for {' / '.join(str(k) for k in key)}, {len(profiled)} samples")
        print("| Counter | Calls | Median ms [min, max] |")
        print("|---|---:|---:|")
        names = sorted({n for st in profiled for n in st}, key=lambda n: -statistics.median(
            st.get(n, {}).get("total_ms", 0) for st in profiled))
        for name in names:
            values = [st.get(name, {}).get("total_ms", 0) for st in profiled]
            calls = statistics.median(st.get(name, {}).get("calls", 0) for st in profiled)
            print(f"| {name} | {calls:,.0f} | {statistics.median(values):,.1f} "
                  f"[{min(values):,.1f}, {max(values):,.1f}] |")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", action="append", nargs=3,
                        metavar=("LABEL", "BENCH_EXE", "ENGINE_EXE"))
    parser.add_argument("--pair", type=Path, nargs=2)
    parser.add_argument("--parallel-hash", action="append", nargs=2, default=[], metavar=("LABEL", "MODE"),
                        help="Parallel reads for this build label: on, off or auto (the default, "
                             "which sends no preference). Repeatable.")
    parser.add_argument("--files", type=int, default=10000)
    parser.add_argument("--file-size", type=int, default=32, metavar="BYTES",
                        help="Bytes per file (default 32, stored inside the NTFS MFT record)")
    parser.add_argument("--reps", type=int, default=3)
    parser.add_argument("--dense", action="store_true", help="Also change every left file")
    parser.add_argument("--cache", choices=("warm", "cold", "both"), default="warm",
                        help="Cold purges file data and NTFS metadata before each run; needs elevation")
    parser.add_argument("--timeout", type=float,
                        help="Seconds allowed per run (default: 960 or 50 ms per file, whichever is larger)")
    parser.add_argument("--target", help="Storage description, without private paths")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--profile-stages", action="store_true",
                        help="Record counters from a diagnostic engine built with the compare-stage patch")
    parser.add_argument("--summarize", type=Path, nargs="+", metavar="JSONL",
                        help="Print median and range per build, phase and cache state, then exit")
    args = parser.parse_args()
    if args.summarize:
        summarize(args.summarize)
        return
    if not (args.build and args.pair and args.target and args.out):
        parser.error("--build, --pair, --target and --out are required unless summarizing")
    parallel = dict(args.parallel_hash)
    if set(parallel) - {build[0] for build in args.build}:
        parser.error("--parallel-hash must name a --build label")
    if set(parallel.values()) - {"on", "off", "auto"}:
        parser.error("--parallel-hash MODE must be on, off or auto")
    if not 1 <= args.files <= 1000000 or args.reps < 1:
        parser.error("Use 1 to 1,000,000 files and a positive repetition count")
    if not 1 <= args.file_size <= 64 << 20:
        parser.error("Use a file size from 1 byte to 64 MiB")
    elevated = is_elevated()
    modes = {"warm": ["warm"], "cold": ["cold"], "both": ["cold", "warm"]}[args.cache]
    if "cold" in modes:
        if os.name != "nt":
            parser.error("Cold runs are implemented for Windows only")
        if not elevated:
            parser.error("Cold runs purge the system cache and need an elevated prompt")
        purge_system_cache()  # fail before writing anything
    timeout = args.timeout or max(960.0, args.files * 0.05)
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("UNISON")}
    env.pop("STAGE_PROFILE", None)
    common = dict(files=args.files, file_size=args.file_size, target=args.target, elevated=elevated,
                  defender_realtime=defender_realtime())
    with ExitStack() as stack:
        builds = []
        for label, client, engine in args.build:
            client, engine = (Path(x).resolve(strict=True) for x in (client, engine))
            state = stack.enter_context(TemporaryDirectory(prefix="velo-state-"))
            info = dict(label=label, parallel_hash=parallel.get(label, "auto"), **common,
                        client_sha256=hashlib.sha256(client.read_bytes()).hexdigest(),
                        engine_sha256=hashlib.sha256(engine.read_bytes()).hexdigest())
            builds.append((client, engine, state, info))
        left, right = (Path(stack.enter_context(TemporaryDirectory(dir=p.resolve(strict=True),
                                                                  prefix="velo-compare-")))
                       for p in args.pair)
        stamp = int(time.time()) - 86400
        started = time.perf_counter()
        for i in range(args.files):
            for root in (left, right):
                write_file(root, i, stamp, size=args.file_size)
        print(f"Wrote {2 * args.files:,} files in {time.perf_counter() - started:.1f} s", flush=True)

        def run_once(build, phase, stride, rep, cache):
            client, engine, state, info = build
            if phase == "initial":
                clear_directory(state)
            run_env = dict(env, HOME=state, UNISON=state, UNISONBACKUPDIR=state)
            if args.profile_stages:
                profile = Path(state) / "stages.txt"
                profile.unlink(missing_ok=True)
                run_env["STAGE_PROFILE"] = str(profile)
            if cache == "cold":
                purge_system_cache()
            options = ["--file-size", str(args.file_size), "--parallel-reads", info["parallel_hash"]]
            run = subprocess.run([client, engine, left, right, str(args.files), str(stride), phase, *options],
                                 cwd=state, env=run_env, stdout=subprocess.PIPE, check=True, timeout=timeout)
            row = dict(info, phase=phase, rep=rep, cache=cache, **json.loads(run.stdout))
            if args.profile_stages:
                row["stages"] = read_stages(profile)
            print(info["label"], phase, rep, cache, row["compare_ms"], "ms", flush=True)
            with args.out.open("a", encoding="utf-8") as out:
                print(json.dumps(row), file=out)

        def measure(phase, stride, fresh):
            # Repetition 0 is the first read of newly written files. Only the
            # first build gets it, so never compare builds on it.
            if fresh:
                run_once(builds[0], phase, stride, 0, "fresh")
                builds.append(builds.pop(0))
            for rep in range(1, args.reps + 1):
                for build in builds:
                    for mode in modes:
                        run_once(build, phase, stride, rep, mode)
                builds.append(builds.pop(0))

        measure("initial", 0, True)
        measure("unchanged", 0, False)
        for i in range(0, args.files, 100):
            write_file(left, i, stamp + 10, True, args.file_size)
        measure("one-percent", 100, True)
        if args.dense:
            for i in range(args.files):
                if i % 100:
                    write_file(left, i, stamp + 10, True, args.file_size)
            measure("all-changed", 1, True)

if __name__ == "__main__":
    main()

"""Time IPC updates, new files or directory installs on disposable replicas."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import statistics
import subprocess
from tempfile import TemporaryDirectory
import time
from threading import Timer

from bench_compare import copy_program


def require(condition, reason):
    if not condition:
        raise RuntimeError(reason)


def read_stages(path):
    require(path.is_file(), "Missing stage timings. Build the diagnostic engine first.")
    lines = path.read_text(encoding="ascii").splitlines()
    require(lines and lines.pop() == "end", "Incomplete stage timings")
    stages = {}
    for line in lines:
        name, count, seconds = line.split()
        require(name not in stages, f"Duplicate timing for {name}")
        stages[name] = (int(count), round(1000 * float(seconds), 3))
    require("sync" in stages and stages["sync"][0] == 1, "Expected one sync per sample")
    stages.setdefault("retry-delay", (0, 0.0))
    return stages


def run_sample(engine, left, right, contents, mtime, workload, profiles):
    directories = workload == "directories"
    if workload == "new-files":
        for folder in {Path(name).parent for name in contents}:
            (left / folder).mkdir()
            (right / folder).mkdir()

    # A fresh archive per sample lets different engine generations share the
    # same fixture without relying on each other's archive formats.
    with TemporaryDirectory(prefix="velo-state-") as state:
        env = {k: v for k, v in os.environ.items() if not k.upper().startswith("UNISON")}
        env.update(HOME=state, UNISON=state, UNISONBACKUPDIR=state)
        env.pop("STAGE_PROFILE", None)
        if profiles is not None:
            timing_path = Path(state) / "stages.txt"
            env["STAGE_PROFILE"] = str(timing_path)
        with subprocess.Popen([engine, "-ui", "ipc"], cwd=state, env=env,
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL) as proc:
            def read():
                line = proc.stdout.readline()
                require(line, f"{engine} closed its output")
                return json.loads(line)

            def call(method, **params):
                request = {"id": 1, "method": method, "params": params}
                proc.stdin.write(json.dumps(request).encode() + b"\n")
                proc.stdin.flush()
                reply = read()
                while "event" in reply:
                    require(reply["event"] != "prompt", reply)
                    reply = read()
                require(reply.get("id") == 1 and "result" in reply, reply)
                return reply["result"]

            watchdog = Timer(600, proc.kill)
            watchdog.start()
            try:
                require(read()["event"] == "ready", "Missing ready event")
                call("open_profile", root1=str(left), root2=str(right), prefs=["log = false"])
                seed = call("scan")
                require(not seed["aborted"] and not seed["items"], "Unequal baseline")
                for name, data in contents.items():
                    path = left / name
                    if directories:
                        path.parent.mkdir()
                    path.write_bytes(data)
                    os.utime(path, (mtime, mtime))

                # Reading immediately after a write can be much slower than
                # rereading it. Put both replicas in the warm state explicitly.
                for name, data in contents.items():
                    require((left / name).read_bytes() == data, f"Failed to seed {name}")
                    if workload == "updates":
                        (right / name).read_bytes()

                start = time.perf_counter()
                scan = call("scan")
                compare_ms = (time.perf_counter() - start) * 1000
                items = scan["items"]
                expected = {n.split("/")[0] for n in contents} if directories else contents.keys()
                require(scan["found_archives"] and not scan["aborted"] and
                        len(items) == len(contents) and
                        {i["path"] for i in items} == expected and
                        all(i["direction"] == "left_to_right" and not i.get("is_deletion")
                            for i in items), "Unexpected transfer plan")
                start = time.perf_counter()
                result = call("sync")
                sync_ms = (time.perf_counter() - start) * 1000
                require(result["exit_code"] == 0 and result["transferred"] == len(items), result)
                clean = call("scan")
                require(clean["found_archives"] and not clean["aborted"] and
                        not clean["items"], "Dirty rescan")
                call("quit")
                require(proc.wait(timeout=10) == 0, "Unclean exit")
            finally:
                watchdog.cancel()
                if proc.poll() is None:
                    proc.kill()
        if profiles is not None:
            profiles.append(read_stages(timing_path))
    for root in (left, right):
        require({p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()}
                == contents.keys(), f"Unexpected file set in {root}")
        for name, data in contents.items():
            require((root / name).read_bytes() == data, f"Incorrect bytes in {root / name}")
    return compare_ms, sync_ms


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", nargs=2, action="append", required=True,
                        metavar=("REVISION", "EXE"))
    parser.add_argument("--pair", nargs=2, required=True, type=Path, metavar=("SRC", "DST"))
    parser.add_argument("--target", required=True, help="Storage description saved instead of paths")
    parser.add_argument("--files", type=int, default=2000)
    parser.add_argument("--bytes-per-file", type=int, default=4096)
    parser.add_argument("--extension", choices=("dat", "txt"), default="dat",
                        help="Extension of the original and final files")
    parser.add_argument("--workload", choices=("updates", "new-files", "directories"),
                        default="updates")
    parser.add_argument("--profile-stages", action="store_true",
                        help="Collect operation counts and timings from a diagnostic build")
    parser.add_argument("--reps", type=int, default=5)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    require(args.files > 0 and args.reps > 0, "Expected positive file and repetition counts")
    require(args.bytes_per_file > 0, "Expected a positive file size")
    engines = {rev: Path(path).resolve(strict=True) for rev, path in args.engine}
    require(len(engines) == len(args.engine), "Duplicate revision label")
    hashes = {rev: hashlib.sha256(path.read_bytes()).hexdigest() for rev, path in engines.items()}
    samples = {rev: [] for rev in engines}
    profiles = {rev: [] if args.profile_stages else None for rev in engines}
    per_dir = 1 if args.workload == "directories" else 50
    names = [f"d{i // per_dir:04d}/f{i % per_dir:03d}.{args.extension}"
             for i in range(args.files)]
    stamp = int(time.time()) - 86400
    with TemporaryDirectory(dir=args.pair[0].absolute(), prefix="velo-src-") as src, \
         TemporaryDirectory(dir=args.pair[1].absolute(), prefix="velo-dst-") as dst, \
         TemporaryDirectory(prefix="velo-programs-") as programs:
        engines = {rev: copy_program(path, Path(programs) / str(i))
                   for i, (rev, path) in enumerate(engines.items())}
        left, right = Path(src), Path(dst)
        if args.workload == "updates":
            for name in names:
                data = hashlib.shake_128(name.encode()).digest(args.bytes_per_file)
                for path in (left / name, right / name):
                    path.parent.mkdir(exist_ok=True)
                    path.write_bytes(data)
                    os.utime(path, (stamp, stamp))

        order = list(engines)
        for rep in range(args.reps):
            for rev in order:
                stamp += 10
                contents = {n: hashlib.shake_128(f"{stamp}/{n}".encode()).digest(args.bytes_per_file) for n in names}
                params = contents, stamp, args.workload, profiles[rev]
                if args.workload == "updates":
                    elapsed = run_sample(engines[rev], left, right, *params)
                else:
                    # A previous install must not turn the next one into an update.
                    with TemporaryDirectory(dir=left) as a, TemporaryDirectory(dir=right) as b:
                        elapsed = run_sample(engines[rev], Path(a), Path(b), *params)
                samples[rev].append(elapsed)
                print(f"{args.target} {rep + 1} {rev}  compare {elapsed[0]:.1f} ms  "
                      f"sync {elapsed[1]:.1f} ms", flush=True)
            order = order[1:] + order[:1]

    with args.out.open("a", encoding="utf-8") as out:
        for rev, timings in samples.items():
            for phase, values in zip(("compare", "sync"), zip(*timings)):
                row = dict(label=rev, commit=rev, sha256=hashes[rev], time=int(time.time()),
                           target=args.target, cache="warm",
                           suite=args.workload, bench=phase,
                           samples_ms=values, median_ms=statistics.median(values),
                           extra=dict(items=args.files, bytes_per_file=args.bytes_per_file,
                                      extension=args.extension))
                if phase == "sync" and args.profile_stages:
                    runs = profiles[rev]
                    row["stages"] = {}
                    for name in sorted(set().union(*runs)):
                        calls, totals = zip(*(run.get(name, (0, 0.0)) for run in runs))
                        row["stages"][name] = dict(calls=calls, total_ms=totals)
                        print(f"  {name:18} calls {calls}  median {statistics.median(totals):.3f} ms")
                print(json.dumps(row), file=out)
                print(f"{rev} {phase}  median {row['median_ms']:.1f} ms  "
                      f"[{min(values):.1f}, {max(values):.1f}]")


if __name__ == "__main__":
    main()

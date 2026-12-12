"""Alternate production engines over one disposable, warm existing-file fixture."""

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


def require(condition, reason):
    if not condition:
        raise RuntimeError(reason)


def update(engine, left, right, contents, mtime):
    # A fresh archive per sample lets different engine generations share the
    # same fixture without relying on each other's archive formats.
    with TemporaryDirectory(prefix="velo-state-") as state:
        env = {k: v for k, v in os.environ.items() if not k.upper().startswith("UNISON")}
        env.update(HOME=state, UNISON=state, UNISONBACKUPDIR=state)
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
                    path.write_bytes(data)
                    os.utime(path, (mtime, mtime))

                # Reading immediately after a write can be much slower than
                # rereading it. Put both replicas in the warm state explicitly.
                for name, data in contents.items():
                    require((left / name).read_bytes() == data, f"Failed to seed {name}")
                    (right / name).read_bytes()

                start = time.perf_counter()
                scan = call("scan")
                compare_ms = (time.perf_counter() - start) * 1000
                items = scan["items"]
                require(scan["found_archives"] and not scan["aborted"] and
                        len(items) == len(contents) and
                        {i["path"] for i in items} == contents.keys() and
                        all(i["direction"] == "left_to_right" and not i["is_deletion"]
                            for i in items), "Expected one update per file")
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
    parser.add_argument("--reps", type=int, default=5)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    require(args.files > 0 and args.reps > 0, "Expected positive file and repetition counts")
    engines = {rev: Path(path).resolve(strict=True) for rev, path in args.engine}
    require(len(engines) == len(args.engine), "Duplicate revision label")
    hashes = {rev: hashlib.sha256(path.read_bytes()).hexdigest() for rev, path in engines.items()}
    samples = {rev: [] for rev in engines}
    names = [f"d{i // 50:04d}/f{i % 50:03d}.dat" for i in range(args.files)]
    stamp = int(time.time()) - 86400
    with TemporaryDirectory(dir=args.pair[0].absolute(), prefix="velo-src-") as src, \
         TemporaryDirectory(dir=args.pair[1].absolute(), prefix="velo-dst-") as dst:
        left, right = Path(src), Path(dst)
        for name in names:
            data = hashlib.shake_128(name.encode()).digest(4096)
            for path in (left / name, right / name):
                path.parent.mkdir(exist_ok=True)
                path.write_bytes(data)
                os.utime(path, (stamp, stamp))

        order = list(engines)
        for rep in range(args.reps):
            for rev in order:
                stamp += 10
                contents = {n: hashlib.shake_128(f"{stamp}/{n}".encode()).digest(4096) for n in names}
                elapsed = update(engines[rev], left, right, contents, stamp)
                samples[rev].append(elapsed)
                print(f"{args.target} {rep + 1} {rev}  compare {elapsed[0]:.1f} ms  "
                      f"sync {elapsed[1]:.1f} ms", flush=True)
            order = order[1:] + order[:1]

    with args.out.open("a", encoding="utf-8") as out:
        for rev, timings in samples.items():
            for phase, values in zip(("compare", "sync"), zip(*timings)):
                row = dict(label=rev, commit=rev, sha256=hashes[rev], time=int(time.time()),
                           target=args.target, cache="warm", suite="updates", bench=phase,
                           samples_ms=values, median_ms=statistics.median(values),
                           extra=dict(items=args.files, bytes_per_file=4096))
                print(json.dumps(row), file=out)
                print(f"{rev} {phase}  median {row['median_ms']:.1f} ms  "
                      f"[{min(values):.1f}, {max(values):.1f}]")


if __name__ == "__main__":
    main()

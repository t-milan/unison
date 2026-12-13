"""Time desktop Compare and review on disposable local replicas. Never sync."""

import argparse
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import time


def write_file(root, i, stamp, changed=False):
    path = root / f"folder-{i // 100:05d}" / f"file-{i:07d}.dat"
    if i % 100 == 0 and not changed:
        path.parent.mkdir()
    path.write_bytes(hashlib.sha256(f"{i}/{changed}".encode()).digest())
    os.utime(path, (stamp, stamp))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", action="append", nargs=3, required=True,
                        metavar=("LABEL", "BENCH_EXE", "ENGINE_EXE"))
    parser.add_argument("--pair", type=Path, nargs=2, required=True)
    parser.add_argument("--files", type=int, default=10000)
    parser.add_argument("--reps", type=int, default=3)
    parser.add_argument("--dense", action="store_true", help="Also change every left file")
    parser.add_argument("--target", required=True, help="Storage description, without private paths")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if not 1 <= args.files <= 1000000 or args.reps < 1:
        parser.error("Use 1 to 1,000,000 files and a positive repetition count")
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("UNISON")}
    env.pop("STAGE_PROFILE", None)
    with ExitStack() as stack:
        builds = []
        for label, client, engine in args.build:
            client, engine = (Path(x).resolve(strict=True) for x in (client, engine))
            state = stack.enter_context(TemporaryDirectory(prefix="velo-state-"))
            info = dict(label=label, files=args.files, target=args.target,
                        client_sha256=hashlib.sha256(client.read_bytes()).hexdigest(),
                        engine_sha256=hashlib.sha256(engine.read_bytes()).hexdigest())
            builds.append((client, engine, state, info))
        left, right = (Path(stack.enter_context(TemporaryDirectory(dir=p.resolve(strict=True),
                                                                  prefix="velo-compare-")))
                       for p in args.pair)
        stamp = int(time.time()) - 86400
        for i in range(args.files):
            for root in (left, right):
                write_file(root, i, stamp)

        def measure(phase, stride, reps):
            for rep in range(1, reps + 1):
                for client, engine, state, info in builds:
                    run = subprocess.run([client, engine, left, right, str(args.files), str(stride), phase],
                                         cwd=state, env=dict(env, HOME=state, UNISON=state, UNISONBACKUPDIR=state),
                                         stdout=subprocess.PIPE, check=True, timeout=960)
                    row = dict(info, phase=phase, rep=rep, **json.loads(run.stdout))
                    print(info["label"], phase, rep, row["compare_ms"], "ms", flush=True)
                    with args.out.open("a", encoding="utf-8") as out:
                        print(json.dumps(row), file=out)
                builds.append(builds.pop(0))

        measure("initial", 0, 1)
        measure("unchanged", 0, args.reps)
        for i in range(0, args.files, 100):
            write_file(left, i, stamp + 10, True)
        measure("one-percent", 100, args.reps)
        if args.dense:
            for i in range(args.files):
                if i % 100:
                    write_file(left, i, stamp + 10, True)
            measure("all-changed", 1, args.reps)


if __name__ == "__main__":
    main()

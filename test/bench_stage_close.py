"""Isolate Windows file close latency from Unison's copy and rename operations."""

import argparse
import itertools
import json
import os
from pathlib import Path
import platform
import random
import tempfile
from time import perf_counter_ns


def staging(name):
    return f".unison.{name}.{'a' * 32}.unison.tmp"


def leaf(kind, index):
    name = f"f{index:03d}.dat"
    if kind == "plain":
        return name
    if kind == "stage":
        return staging(name)
    return name[:-4].ljust(len(staging(name)) - 4, "x") + "." + kind


def measure(root, trials, rng):
    cases = list(itertools.product(("shared", "fresh"), ("plain", "stage"),
                                   ("plain", "stage", "dat", "tmp")))
    totals = dict.fromkeys(cases, 0)
    checks = []
    for index in range(trials):
        rng.shuffle(cases)
        for layout, parent, kind in cases:
            folder = f"d{index if layout == 'fresh' else 0:04d}"
            directory = root / layout / parent / kind / (
                staging(folder) if parent == "stage" else folder)
            if layout == "fresh" or index == 0:
                directory.mkdir(parents=True)
            path = directory / leaf(kind, index)
            data = rng.randbytes(4096)
            fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_BINARY, 0o600)
            try:
                if os.write(fd, data) != len(data):
                    raise OSError("short write")
            finally:
                start = perf_counter_ns()
                os.close(fd)
                elapsed = perf_counter_ns() - start
            totals[layout, parent, kind] += elapsed
            checks.append((path, data))
    for path, expected in checks:
        if path.read_bytes() != expected:
            raise ValueError(f"content mismatch in {path}")
    return {"-".join(case): round(ns / trials / 1e6, 4)
            for case, ns in sorted(totals.items())}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--target", required=True)
    args = parser.parse_args()
    trials = 50
    rng = random.Random(42)
    rounds = []
    for _ in range(3):
        with tempfile.TemporaryDirectory(dir=args.directory.resolve()) as root:
            rounds.append(measure(Path(root), trials, rng))
    print(json.dumps(dict(commit="standalone", label="os.close", target=args.target,
                          python=platform.python_version(), bytes=4096,
                          trials_per_case=trials, mean_ms=rounds)))


if __name__ == "__main__":
    main()

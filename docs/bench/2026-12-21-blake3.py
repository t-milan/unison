"""Build isolated MinGW engines for the BLAKE3 comparison. Run under opam exec."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess


ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / "_build" / "compare-b3"
BASE = "485766ec"


def use_legacy(src):
    # Restore only the old hash core in the diagnostic copy. Keep the
    # current OCaml bindings, file I/O and scan scheduler in both builds.
    def history(name):
        return subprocess.check_output(
            ["git", "show", f"{BASE}:src/{name}"], cwd=ROOT, text=True)

    legacy = history("blake3_stubs.c")
    core = legacy[legacy.index("#if (defined(__x86_64__)"):
                  legacy.index("/* ---------------- OCaml C Stubs")]
    (src / "legacy_b3.c").write_text(
        '#include <string.h>\n#include "blake3_c.h"\n' + core)
    (src / "blake3_c.h").write_text(history("blake3_c.h"))
    for name in ["blake3_stubs.c", "copy_stubs.c"]:
        stubs = src / name
        code = stubs.read_text().replace('"vendor/blake3/blake3.h"', '"blake3_c.h"')
        code = code.replace("blake3_hasher", "unison_b3_hasher")
        for state in ("&h", "B3_hasher_val(v_st)"):
            code = code.replace(f"unison_b3_hasher_finalize({state}, digest, BLAKE3_OUT_LEN);",
                                f"unison_b3_hasher_finalize({state}, digest);")
        code = code.replace("BLAKE3_OUT_LEN", "UNISON_B3_OUT_LEN")
        stubs.write_text(code)
    dune = src / "dune"
    text = dune.read_text()
    start = text.index(" (foreign_stubs\n  (language c)\n  (flags :standard -DBLAKE3")
    end = text.index(" (c_library_flags", start)
    dune.write_text(text[:start] + " (foreign_stubs (language c) (names legacy_b3))\n"
                    + text[end:])


def build(label):
    dest = WORK / label
    dest.mkdir(exist_ok=False)
    for name in ["dune-project", "unison.opam"]:
        shutil.copy(ROOT / name, dest)
    shutil.copytree(ROOT / "src", dest / "src")
    if label == "local":
        use_legacy(dest / "src")
    probe = dest / "probe"
    probe.mkdir()
    shutil.copy(ROOT / "test" / "unit_tests.ml", probe)
    shutil.copy(Path(__file__).with_suffix(".ml"), probe / "hash_probe.ml")
    (probe / "dune").write_text(
        "(executables (names hash_probe unit_tests) (libraries unison_lib lwt lwt.unix re unix))\n")
    subprocess.run(["dune", "build", "--root", ".", "-j", "3", "src/linktext.exe",
                    "probe/hash_probe.exe", "probe/unit_tests.exe"], check=True, cwd=dest)


def measure():
    probes = {name: WORK / name / "_build/default/probe/hash_probe.exe"
              for name in ("local", "official")}

    def invoke(name, action):
        return subprocess.check_output([probes[name], action], text=True, timeout=25)

    local = invoke("local", "check")
    if local != invoke("official", "check") or len(local.splitlines()) != 24:
        raise SystemExit("Fingerprint comparison failed")
    samples = {}
    for rep in range(6):
        order = reversed(probes) if rep % 2 else iter(probes)
        for name in order:
            for line in invoke(name, "time").splitlines():
                size, count, duration = line.split()
                ns = float(duration) * 1e9 / int(count)
                samples.setdefault((int(size), name), []).append(round(ns, 2))
    for (size, name), times in sorted(samples.items()):
        print(json.dumps(dict(label=name, size=size, ns_per_digest=times)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--measure", action="store_true",
                        help="Compare fingerprints and time the two existing builds")
    if parser.parse_args().measure:
        measure()
    else:
        WORK.mkdir(exist_ok=True)
        for name in ["local", "official"]:
            build(name)

"""Check Windows root scheduling through the production IPC engine on disposable data."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile
import threading


def require(ok, detail):
    if not ok:
        raise RuntimeError(detail)


def exercise(engine, left, right, state, disabled, paired):
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("UNISON")}
    env.update(UNISON=state, HOME=state, UNISONBACKUPDIR=state)
    with subprocess.Popen([engine, "-ui", "ipc"], cwd=state, env=env,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        def send(method, ident=1, **params):
            proc.stdin.write(json.dumps(dict(id=ident, method=method, params=params)).encode() + b"\n")
            proc.stdin.flush()

        def call(method, cancel=False, **params):
            send(method, **params)
            history = []
            examined = 0
            sent = False
            while True:
                frame = json.loads(proc.stdout.readline())
                require("error" not in frame and frame.get("event") != "prompt", frame)
                if frame.get("event") == "scan_progress":
                    data = frame["data"]
                    require(data["examined"] >= examined, data)
                    examined = data["examined"]
                    root = data["root"]
                    if root and (not history or history[-1] != root):
                        history.append(root)
                    if cancel and not sent and len(history) == 2:
                        send("abort", 2)
                        sent = True
                if frame.get("id") == 1:
                    return frame["result"], history

        timeout = threading.Timer(90, proc.kill)
        timeout.start()
        try:
            require(json.loads(proc.stdout.readline())["event"] == "ready", "startup")
            prefs = ["log = false"] + (["parallelhash = false"] if disabled else [])
            call("open_profile", root1=str(left), root2=str(right), prefs=prefs)
            if paired:
                cancelled, _ = call("scan", cancel=True)
                require(cancelled["aborted"], "paired abort")
            plan, history = call("scan")
            require(len(set(history)) == 2 and (len(history) > 2) == paired, history)
            require(not plan["aborted"] and plan["equal_count"] == 1, plan)
            require({(i["path"], i["direction"]) for i in plan["items"]} ==
                    {("left.dat", "left_to_right"), ("right.dat", "right_to_left")}, plan)
            result, _ = call("sync")
            require(result["exit_code"] == 0 and result["transferred"] == 2, result)
            clean, _ = call("scan")
            require(clean["found_archives"] and not clean["aborted"] and not clean["items"], clean)
            # Same name, length and timestamp, but different bytes. A cache
            # or suspended lookup leaking between roots can hide the conflict.
            for root, data in [(left, b"abcd"), (right, b"wxyz")]:
                path = root / "collision.dat"
                path.write_bytes(data)
                os.utime(path, (1700000000, 1700000000))
            conflict, _ = call("scan")
            require(len(conflict["items"]) == 1 and conflict["items"][0].get("is_conflict"), conflict)
            call("quit")
            require(proc.wait(timeout=10) == 0, "unclean exit")
        finally:
            timeout.cancel()
            if proc.poll() is None:
                proc.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, default=Path("_build/default/src/linktext.exe"))
    parser.add_argument("--pair", type=Path, nargs=2, required=True)
    parser.add_argument("--expect", choices=("paired", "serial"), required=True)
    args = parser.parse_args()
    for disabled in (False, True):
        with (tempfile.TemporaryDirectory(dir=args.pair[0].resolve(), prefix="velo-a-") as a,
              tempfile.TemporaryDirectory(dir=args.pair[1].resolve(), prefix="velo-b-") as b,
              tempfile.TemporaryDirectory(prefix="velo-state-") as state):
            left, right = Path(a), Path(b)
            data = bytes(range(256)) * 20480
            for root in (left, right):
                (root / "common.dat").write_bytes(data)
            (left / "left.dat").write_bytes(b"left")
            (right / "right.dat").write_bytes(b"right")
            # Make both small files eligible for the SSD read-ahead window.
            for path in (left / "left.dat", right / "right.dat"):
                os.utime(path, (1700000000, 1700000000))
            paired = args.expect == "paired" and not disabled
            exercise(args.engine.resolve(strict=True), left, right, state, disabled, paired)
            for root in (left, right):
                for name, content in [("common", data), ("left", b"left"), ("right", b"right")]:
                    require((root / (name + ".dat")).read_bytes() == content, name)
            print("PASS", "paired" if paired else "serial", "disabled" if disabled else "auto")

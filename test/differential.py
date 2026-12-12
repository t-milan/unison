"""Compare local CLI behavior with the upstream release. See docs/TESTING.md."""
import argparse
import os
from pathlib import Path
import re
import stat
import subprocess
from tempfile import TemporaryDirectory

BUILD = Path(__file__).resolve().parents[1] / "_build"


def snapshot(root):
    result = {}
    for path in root.rglob("*"):
        name = path.relative_to(root).as_posix()
        if path.is_symlink():
            attrs = getattr(path.lstat(), "st_file_attributes", 0)
            result[name] = (os.readlink(path), bool(attrs & stat.FILE_ATTRIBUTE_DIRECTORY))
        elif path.is_dir():
            result[name] = "dir"
        else:
            result[name] = path.read_bytes()
    return result


class Pair:
    def __init__(self, engine, base, version):
        self.engine = engine.resolve(strict=True)
        self.base = base
        self.left, self.right = base / "left", base / "right"
        for name in ("left", "right", "state", "backup"):
            (base / name).mkdir(parents=True)
        self.env = {k: v for k, v in os.environ.items() if not k.upper().startswith("UNISON")}
        self.env.update(HOME=str(base), UNISON=str(base / "state"), UNISONBACKUPDIR=str(base / "backup"))
        actual = self.run(0, "-version")
        if not re.search(re.escape(version) + r"(?:\s|$)", actual):
            raise AssertionError(f"Expected {version} from {engine}, got {actual!r}")

    def run(self, expected, *args):
        proc = subprocess.run(
            [self.engine, *args], cwd=self.base, env=self.env, timeout=60,
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        )
        output = proc.stdout.decode("utf-8", errors="replace")
        if proc.returncode != expected:
            raise AssertionError(f"{self.engine} exited {proc.returncode}, expected {expected}\n{output}")
        return output

    def sync(self, expected, *prefs):
        self.run(expected, "-ui", "text", "-batch", "-fastcheck", "false",
                 "-log=false", *prefs, self.left, self.right)
        return snapshot(self.left), snapshot(self.right)


def compare(stock, fork):
    pairs = (stock, fork)

    def check(label, left, right=None, *prefs, exit_code=0):
        expected = (left, left if right is None else right)
        for pair in pairs:
            actual = pair.sync(exit_code, *prefs)
            if actual != expected:
                raise AssertionError(f"{label} {pair.engine}\nexpected {expected!r}\nactual {actual!r}")
        print(f"PASS {label}", flush=True)

    for pair in pairs:
        (pair.left / "tree/empty").mkdir(parents=True)
        (pair.left / "tree/a").write_bytes(b"first\x00\xff")
        (pair.left / "tree/z").write_bytes(b"last")
        (pair.right / "other").write_bytes(b"right")
    common = {"tree": "dir", "tree/empty": "dir", "tree/a": b"first\x00\xff",
              "tree/z": b"last", "other": b"right"}
    check("two-way initial copy", common)
    check("restart", common)

    for pair in pairs:
        (pair.right / "tree/a").write_bytes(b"other\x00\xff")
        (pair.left / "other").rename(pair.left / "renamed")
        (pair.left / "tree/z").unlink()
    common["tree/a"] = b"other\x00\xff"
    common["renamed"] = common.pop("other")
    del common["tree/z"]
    check("same-size edit, rename and deletion", common)

    for pair in pairs:
        (pair.left / "renamed").unlink()
        (pair.left / "renamed").mkdir()
        (pair.left / "renamed/x").write_bytes(b"child")
        (pair.right / "tree/empty").rmdir()
        (pair.right / "tree/empty").write_bytes(b"regular")
    common.update({"renamed": "dir", "renamed/x": b"child", "tree/empty": b"regular"})
    check("file and directory replacements", common)

    for pair in pairs:
        (pair.left / "tree/a").write_bytes(b"mine")
        (pair.right / "tree/a").write_bytes(b"theirs")
        (pair.right / "renamed/x").unlink()
        (pair.left / "renamed/x").write_bytes(b"revised")
    left = common | {"tree/a": b"mine", "renamed/x": b"revised"}
    right = common | {"tree/a": b"theirs"}
    del right["renamed/x"]
    check("edit/edit and edit/delete conflicts", left, right, exit_code=1)
    check("conflicts survive restart", left, right, exit_code=1)
    for pair in pairs:
        (pair.right / "tree/a").write_bytes(b"mine")
        (pair.right / "renamed/x").write_bytes(b"revised")
    common = left
    check("manual resolution", common)

    for pair in pairs:
        (pair.left / "private.tmp").write_bytes(b"local")
        (pair.right / "visible").write_bytes(b"remote")
    private = {"private.tmp": b"local"}
    visible = {"visible": b"remote"}
    check("restricted path", common | private, common | visible, "-path", "tree")
    common.update(visible)
    check("ignore rule", common | private, common, "-ignore", "Name *.tmp")
    common.update(private)
    check("remove ignore rule", common)
    check("final restart", common)


def compare_windows_link(stock, fork, required):
    # A dangling directory link has no target to stat. Stock infers file,
    # while veloUnison must preserve the Windows directory attribute.
    for pair in (stock, fork):
        try:
            (pair.left / "dangling").symlink_to("missing", target_is_directory=True)
        except OSError as exc:
            if required or exc.winerror != 1314:
                raise
            print("SKIP Windows link creation privilege unavailable")
            return
        before = snapshot(pair.left)
        after = before | {"dangling": ("missing", pair is fork)}
        for _ in range(2):
            actual = pair.sync(0, "-links", "true")
            if actual != (before, after):
                raise AssertionError(f"Unexpected link behavior for {pair.engine}: {actual!r}")
    print("PASS intentional difference in dangling Windows directory link kind")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stock", type=Path, default=BUILD / "upstream-254/src" /
                        ("unison.exe" if os.name == "nt" else "unison"))
    parser.add_argument("--fork", type=Path, default=BUILD / "default/src/linktext.exe")
    parser.add_argument("--require-symlinks", action="store_true")
    args = parser.parse_args()
    with TemporaryDirectory(prefix="velo-differential-") as tmp:
        stock = Pair(args.stock, Path(tmp) / "stock", "2.54.0")
        fork = Pair(args.fork, Path(tmp) / "fork", "2.54.0-fork")
        compare(stock, fork)
        if os.name == "nt":
            compare_windows_link(stock, fork, args.require_symlinks)


if __name__ == "__main__":
    main()

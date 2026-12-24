"""Check a portable zip as someone without developer tools would use it.

Unpacks it into a new folder whose name has a space and an accent, with only
Windows on PATH and a state folder of its own. Synchronizes two folders with the
engine, then starts the app, waits until its window shows the version (it does so
once the engine has answered) and closes it. A window appears for a moment."""
import argparse
import ctypes
import os
import subprocess
import tempfile
import time
import zipfile
from ctypes import wintypes
from pathlib import Path

user32 = ctypes.WinDLL("user32", use_last_error=True)
WM_CLOSE = 0x10


def titles(pid):
    """Visible windows of a process, as handle -> title."""
    found = {}

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def visit(window, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(window, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(window):
            text = ctypes.create_unicode_buffer(512)
            user32.GetWindowTextW(window, text, 512)
            found[window] = text.value
        return True

    user32.EnumWindows(visit, 0)
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("zip", type=Path)
    args = parser.parse_args()
    version = args.zip.stem.removeprefix("veloUnison-").removesuffix("-win64")
    windows = os.environ["SystemRoot"]
    with tempfile.TemporaryDirectory(prefix="velo é ") as tmp:
        tmp = Path(tmp)
        with zipfile.ZipFile(args.zip) as package:
            package.extractall(tmp)
        app = tmp / args.zip.stem
        keep = ("SystemRoot", "SystemDrive", "TEMP", "TMP", "USERPROFILE", "APPDATA", "LOCALAPPDATA")
        env = {k: os.environ[k] for k in keep if k in os.environ}
        env |= {"PATH": f"{windows}\\System32;{windows}", "UNISON": str(tmp / "state")}
        left, right = tmp / "left", tmp / "right"
        left.mkdir()
        right.mkdir()
        (left / "file.txt").write_text("contents")
        subprocess.run([app / "unison.exe", "-ui", "text", "-batch", left, right],
                       env=env, cwd=tmp, check=True, timeout=60, capture_output=True)
        assert (right / "file.txt").read_text() == "contents"
        print("PASS the engine synchronizes")
        with subprocess.Popen([app / "unison-fsmonitor.exe"], env=env, cwd=tmp,
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as watcher:
            try:
                greeting = watcher.stdout.readline().strip()
            finally:
                watcher.kill()
        if greeting != "VERSION 1":
            raise SystemExit(f"Unexpected watcher greeting: {greeting!r}")
        print("PASS the watcher starts")
        gui = subprocess.Popen([app / "unison-gui.exe"], env=env, cwd=tmp)
        try:
            deadline = time.monotonic() + 60
            while not any(version in title for title in titles(gui.pid).values()):
                if gui.poll() is not None:
                    raise SystemExit(f"The app ended with {gui.returncode}")
                if time.monotonic() > deadline:
                    raise SystemExit(f"No window with version {version}: {titles(gui.pid)}")
                time.sleep(0.1)
            print("PASS the app shows its version and reaches the engine")
            for window in titles(gui.pid):
                user32.PostMessageW(wintypes.HWND(window), WM_CLOSE, 0, 0)
            if gui.wait(timeout=30) != 0:
                raise SystemExit(f"The app closed with {gui.returncode}")
            print("PASS the app closes")
        finally:
            if gui.poll() is None:
                gui.kill()
                gui.wait()


if __name__ == "__main__":
    main()

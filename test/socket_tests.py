"""Exercise the internal self-tests over an isolated local socket."""
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import time

ENGINE = Path(__file__).resolve().parents[1] / "_build/default/src/linktest.exe"


def environment(base, role):
    state = base / role
    state.mkdir()
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("UNISON")}
    env.update(HOME=str(state), UNISON=str(state), UNISONBACKUPDIR=str(state / "testbackup"))
    return env


def main():
    # Both peers use destructive test RPCs. Keep the socket inside a private
    # temporary directory and use short relative paths for AF_UNIX.
    with TemporaryDirectory(prefix="velo-test-") as tmp:
        base = Path(tmp)
        with subprocess.Popen([ENGINE, "-socket", "./test.sock"], cwd=base,
                              env=environment(base, "server"), stdin=subprocess.DEVNULL) as server:
            try:
                deadline = time.monotonic() + 15
                while not (base / "test.sock").exists():
                    if server.poll() is not None or time.monotonic() >= deadline:
                        raise RuntimeError("Test server did not create the local socket")
                    time.sleep(0.05)
                subprocess.run(
                    [ENGINE, "-ui", "text", "-selftest", "./testr1",
                     "socket://{./test.sock}/./testr2", "-killserver"],
                    cwd=base, env=environment(base, "client"),
                    stdin=subprocess.DEVNULL, timeout=300, check=True,
                )
                if server.wait(timeout=15) != 0:
                    raise RuntimeError(f"Test server exited {server.returncode}")
            finally:
                if server.poll() is None:
                    server.kill()
                    server.wait()


if __name__ == "__main__":
    main()

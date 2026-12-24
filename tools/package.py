"""Pack the built desktop app into a portable zip.

Takes a fixed list of files, so a test program can't end up in it, and adds the
licenses of everything it contains. Build the engine and the GUI first."""
import argparse
import subprocess
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PROGRAMS = ["unison-gui.exe", "unison.exe", "unison-fsmonitor.exe", "SDL3.dll", "SDL3_ttf.dll"]

README = """veloUnison {version}

A preview for trying out on folders that you have a backup of.

Unpack the whole zip into a folder of its own and start unison-gui.exe. Nothing
is installed. Keep the files together. To update, replace the folder.
Saved configurations and sync history are kept outside it, in the .unison folder
of your user profile, or in the folder named by the UNISON variable.

Windows may warn about an unknown publisher, because the programs aren't signed.

User guide:  {url}/blob/{revision}/docs/USER_GUIDE.md
Report bugs: {url}/issues
Source code: {url}/tree/{revision}

veloUnison is based on Unison by Benjamin C. Pierce and contributors. It is free
software under the GNU General Public License, version 3, without any warranty.
See the licenses folder.
"""


def licenses():
    docs = Path(subprocess.run(["opam", "var", "doc"], capture_output=True, text=True, check=True).stdout.strip())
    velo = ROOT / "gui/external/veloUI"

    def sdl(name):
        found = sorted(velo.glob(f"external/{name}-*/LICENSE.txt"))
        if len(found) != 1:
            raise SystemExit(f"Expected one {name} license, found {len(found)}")
        return found[0]

    return {"veloUnison and Unison (GPL-3.0).txt": ROOT / "LICENSE",
            "VeloUI.txt": velo / "LICENSE",
            "SDL3.txt": sdl("SDL3"), "SDL3_ttf.txt": sdl("SDL3_ttf"),
            "NanoSVG.txt": velo / "velo/third_party/nanosvg/LICENSE.txt",
            "BLAKE3.txt": ROOT / "src/vendor/blake3/LICENSE_CC0",
            "OCaml.txt": docs / "ocaml/LICENSE",
            "Lwt.txt": docs / "lwt/LICENSE.md", "ocaml-re.txt": docs / "re/LICENSE.md"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=ROOT / "gui/build/bin")
    parser.add_argument("--out", type=Path, default=ROOT / "_build")
    parser.add_argument("--revision", help="Git revision of the sources (default: HEAD)")
    args = parser.parse_args()
    revision = args.revision or subprocess.run(["git", "-C", ROOT, "rev-parse", "HEAD"],
                                               capture_output=True, text=True, check=True).stdout.strip()
    version = (ROOT / "gui/VERSION").read_text(encoding="utf-8").strip()
    name = f"veloUnison-{version}-win64"
    files = {program: args.bin / program for program in PROGRAMS}
    files |= {f"icons/{icon.name}": args.bin / "icons" / icon.name
              for icon in sorted((ROOT / "gui/icons").glob("*.svg"))}
    files |= {f"licenses/{title}": path for title, path in licenses().items()}
    readme = README.format(version=version, revision=revision, url="https://github.com/t-milan/unison")
    args.out.mkdir(parents=True, exist_ok=True)
    target = args.out / f"{name}.zip"
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as package:
        for path, source in files.items():
            package.write(source, f"{name}/{path}")
        package.writestr(f"{name}/README.txt", readme.replace("\n", "\r\n"))
    print(f"{target} ({target.stat().st_size / 1e6:.1f} MB)")


if __name__ == "__main__":
    main()

# Build veloUnison

Run commands from the repository root. Build the engine before the GUI so CMake can bundle the matching executables. The [CI workflow](.github/workflows/CI.yml) covers the engine on Windows and Ubuntu, and the GUI on Windows.

## Prerequisites

- Git. For an existing checkout, run `git submodule update --init --recursive` to fetch the pinned VeloUI dependency before configuring the GUI.
- An initialized opam switch with OCaml **5.2 or later** and a C compiler. On Windows use a native MinGW switch. CI uses OCaml 5.5. See [unison.opam](unison.opam) for version constraints.
- For the Windows desktop app, CMake 3.21 or later and a MinGW-w64 C++17 toolchain with `g++` and `mingw32-make` on PATH. The VeloUI submodule fetches hash-checked SDL3 and SDL3_ttf development packages on first MinGW configure. This requires network access unless the packages are already available.

## Engine on Windows or Linux

```sh
opam install "dune>=3.16" "lwt>=5.7" "re>=1.10"
opam exec -- dune build @all
opam exec -- dune runtest
```

Dune produces `_build/default/src/linktext.exe` on **both** platforms. This is the production CLI, remote server and GUI engine. The watcher is `_build/default/src/fsmonitor/windows/watcher.exe` on Windows or `_build/default/src/fsmonitor/inotify/watcher.exe` on Linux. Installed names are `unison` and `unison-fsmonitor` with the platform's executable suffix.

Run `opam exec -- dune exec unison -- -version` to check the local build. Use the full path to the fork's executable when upstream Unison is also on PATH. Keep `linktest.exe` out of distributed packages. It includes test-only operations.

## Windows desktop

In PowerShell, with the engine built and submodule initialized, run

```powershell
cmake -S gui -B gui/build -G "MinGW Makefiles" -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Release
cmake --build gui/build -j 6
ctest --test-dir gui/build --output-on-failure -V
.\gui\build\bin\unison-gui.exe
```

The portable application is in `gui/build/bin`. Keep `unison-gui.exe`, `unison.exe`, `unison-fsmonitor.exe`, the `icons` directory and the SDL runtime DLLs together. CMake puts the test and benchmark executables in `gui/build/tests`. The default build refreshes the engine copies even when only OCaml code changed. Rebuild both layers after an IPC change. See [Testing](docs/TESTING.md) for bundle verification.

### Portable zip

```powershell
python tools/package.py
python test/portable_check.py (Get-Item _build/veloUnison-*.zip).FullName
```

The first command packs the desktop app with its licenses. The second unpacks it elsewhere, runs it with only Windows on PATH and shows its window for a moment. [gui/VERSION](gui/VERSION) names the release. CI does both and checks the zip on a second machine. Download it from the run's artifacts.

## Troubleshooting

- **CMake references an old checkout.** CMake caches absolute paths. After moving the repository, use an unused build directory such as `gui/build/local` for all three CMake and CTest commands. Launch the executable from that directory's `bin`.
- **Missing VeloUI or SDL.** Verify the submodule checkout. If you provide SDL3 and SDL3_ttf yourself, configure with `-DVELO_FETCH_SDL=OFF` and point CMake at their package directories.
- **An older engine is running.** The GUI looks beside its own executable first. Close running copies, rebuild with Dune and rerun the default CMake build. Confirm the hashes as described in the testing guide.
- **A profile is unavailable.** See [migration and compatibility](docs/MIGRATION.md) before reusing existing profiles or archives.

# ADR-0002: Standardize on Dune as the Single OCaml Build System

- **Status**: Accepted
- **Date**: 2026-12-08

## Context

Upstream Unison maintains two divergent build systems:
1. A portable Make setup (`Makefile`, `src/Makefile`, `src/Makefile.OCaml`, `src/Makefile.ProjectInfo`, `src/make_tools.ml`, `src/.depend`, and sub-Makefiles) built to work across GNU Make, BSD make, Solaris dmake, and Windows NMAKE without opam dependencies.
2. A secondary, partially broken `dune` setup (`dune-project`, `src/dune`, `src/ubase/dune`, `src/lwt/dune`, `src/fsmonitor/inotify/dune`) that hardcoded `myMajorVersion = "00"`, excluded `test.ml`, hardcoded Linux `-lutil` and `generic/lwt_unix_impl.ml`, and could not build on Windows.

Maintaining two build systems creates drift, hides bugs, and makes adding modern OCaml test suites and dependencies painful.

## Decision

1. **Adopt Dune as the single build system for the OCaml engine and tools** (`unison`, `unison-fsmonitor`, and dedicated test executables).
2. **Make Dune first-class on Windows and Linux**:
   - Use Dune's `enabled_if` / `(select ...)` platform selection for `system` (`win` vs `generic`), `lwt` (`win` vs `generic`), `fsmonitor` (`windows` vs `inotify`), and OS-specific C stubs/libraries.
   - Generate `projectInfo.ml` cleanly from a single version definition without shell-only bash scripts that break on Windows.
   - Split the self-test harness (`src/test.ml`) into a separate test executable (not linked into the production `unison` binary), wired to `dune runtest`.
3. **Remove all legacy Makefiles and generator scripts**: Delete `Makefile`, `src/Makefile`, `src/Makefile.OCaml`, `src/Makefile.ProjectInfo`, `src/make_tools.ml`, `src/.depend`, `src/fsmonitor/*/Makefile`, and `src/uimac/Makefile`.
4. **Target modern OCaml (5.x / >= 4.14)** while noting OCaml 5.5.2 + Dune 3.25 on native Windows (MinGW via opam 2.6+) as the primary development toolchain.

## Consequences

- **Positive**: Automatic dependency resolution (no manual `.depend`), native `dune build` / `dune test` workflow on Windows and Linux, clean library/test separation (immediately closing the production test-RPC security hole), and easy adoption of opam packages (`alcotest`, `qcheck`, `yojson`, `re`, etc.) in Phases 1–3.
- **Negative**: Building from source requires Dune (standard across the modern OCaml ecosystem). When the C++ VeloUI frontend is added in Phase 2, its CMake build will live cleanly in `gui/` and can be orchestrated from a single top-level build entry point.

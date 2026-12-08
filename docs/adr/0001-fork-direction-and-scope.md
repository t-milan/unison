# ADR-0001: Fork Direction, Upstream Divergence, and Platform Scope

- **Status**: Accepted
- **Date**: 2026-12-08

## Context

This repository was forked from `bcpierce00/unison` at `2.54.0`. Upstream Unison carries strong backwards-compatibility constraints across decades of OCaml versions (back to 4.08), legacy wire protocols (2.51/2.52 magic packets), multiple Make implementations (GNU Make, BSD make, Solaris dmake, NMAKE), Solaris/macOS/GTK3 targets, and a policy disallowing LLM-assisted contributions.

## Decision

1. **Intentional upstream divergence**: This fork will **not** maintain wire-protocol, archive-format, or CLI backwards compatibility with upstream Unison where doing so blocks security, correctness, performance, or architectural simplification.
2. **Windows-first desktop focus**: Windows is the primary target platform for both the core engine and the desktop GUI.
3. **Secondary Linux/POSIX CLI & server support**: Keep Linux/POSIX builds working for headless CLI and remote `-server` usage (e.g., syncing a Windows workstation with a Linux server over SSH), prioritized below Windows work.
4. **Retire unmaintained legacy platforms and artifacts**:
   - Remove the macOS Objective-C GUI (`src/uimac/`, `src/uimacbridge.ml`).
   - Remove the GTK3 GUI (`src/uigtk3.ml`, `src/linkgtk3.ml`, `src/pixmaps.ml`, `unison-gui.opam`).
   - Remove the Solaris FEN filesystem watcher (`src/fsmonitor/solaris/`).
   - Remove the dead Python 2 watcher (`src/fsmonitor.py`), its legacy wrapper (`src/fswatchold.ml`), dead `src/ui.mli`, and obsolete `src/TODO.txt` / `src/ROADMAP.txt`.

## Consequences

- **Positive**: Dramatically smaller maintenance surface (~7,000+ lines of fragile UI/platform/CI code eliminated), freedom to fix fundamental flaws (MD5 -> BLAKE3/SHA-256, archive checksums, clean RPC framing, modern OCaml 5 idioms), and faster iteration.
- **Negative**: Archives and RPC sessions created after future protocol bumps will not interoperate with upstream `bcpierce00/unison` servers.

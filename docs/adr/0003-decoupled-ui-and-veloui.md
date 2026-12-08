# ADR-0003: Decoupled JSON-RPC Engine and VeloUI Windows Frontend

- **Status**: Accepted
- **Date**: 2026-12-08

## Context

Unison's legacy GUIs (`uigtk3` via `lablgtk3` and `uimac` via Objective-C/Cocoa) link directly into the OCaml runtime and duplicate core sync orchestration (`uitext.ml`, `uigtk3.ml`, and `uimacbridge.ml` each re-implement startup and the two-phase transport loop). This tight coupling produced severe structural defects:
- **GTK3**: 50 ms polling hack calling `Glib.Main.iteration false` inside `Lwt_unix.run`, 9 nested modal event loops, UI freezes during disk/hash bursts, `lablgtk` soundness issues, and ~280 lines of fragile MSVC CI patches.
- **macOS (`uimac`)**: Manual Retain-Release memory leaks, deprecated macOS 10.6–10.13/Carbon APIs, off-runtime-lock OCaml GC root mutations, deadlocks in `warnPanel`, and behavioral drift (ignoring `confirmBigDeletes`, `confirmmerge`, `allowPartial`, and moves).

This fork only needs **one modern, adaptable GUI for Windows**, alongside a headless CLI/server binary (`uitext`).

## Decision

1. **Retire `uigtk3` and `uimac`** and keep `uitext` strictly as the headless CLI, TUI, and remote `-server` binary.
2. **Decouple the GUI from the OCaml runtime via an out-of-process IPC boundary**:
   - Unify sync orchestration into a single session controller in `Uicommon`.
   - Expose a versioned, line-delimited JSON-RPC interface (`unison -ui ipc`) over stdin/stdout pipes for profile management, update detection, reconciliation review, conflict/merge prompts, progress streaming, and cancellation.
3. **Adopt VeloUI (`C:\Dev\veloUI`) for the Windows desktop frontend** (Phase 2):
   - VeloUI is a lightweight C++17 / SDL3 retained-mode GUI library tailored for Windows 11 (system light/dark themes, high DPI, 0% CPU idle event loop, non-blocking modal dialogs, `ListView`, `TreeView`, `TabControl`, SVG `Toolbar`, XAML-like markup).
   - Its Model–View–Presenter architecture and SDL offscreen driver allow automated headless GUI testing in CI.
   - Its MinGW + CMake toolchain ships with minimal runtime footprint (`SDL3.dll` + `SDL3_ttf.dll`, statically linked GCC runtime) and zero OCaml↔GUI FFI complexity.

## Consequences

- **Positive**: Permanently eliminates OCaml GC/GUI-thread deadlocks, nested event-loop re-entrancy bugs, and GTK/ObjC dependency nightmares; produces a fast, native-looking Windows 11 app that is cleanly testable.
- **Negative**: Requires designing and maintaining a clean JSON-RPC engine protocol in Phase 2 and building the new VeloUI frontend (tracked in `docs/ROADMAP.md`).

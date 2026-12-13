# Working on veloUnison

This is a Windows-first fork of Unison 2.54.0. Start with [the roadmap](docs/ROADMAP.md) for the active task and acceptance criteria. [Architecture](docs/ARCHITECTURE.md) maps the code. [Testing](docs/TESTING.md) records the last local verification and what remains untested.

- Check `git status --short --branch` and the diff first. A working tree can contain ongoing benchmark and engine changes. The inherited `2.54.0-fork` string alone does not identify a build.
- The engine uses Dune. The Windows GUI uses CMake and the pinned VeloUI submodule. Build in that order using [INSTALL.md](INSTALL.md). The inherited manual in [docs/upstream-manual](docs/upstream-manual/README.md) describes upstream behavior.
- Exercise sync changes on disposable replicas with an isolated `UNISON` directory. Keep destructive test RPCs out of the production engine. Preserve review-time archive locks and profile restrictions.
- The desktop app is an early showcase for [VeloUI](https://github.com/t-milan/veloUI). Put fixes and features that any VeloUI app could use into VeloUI itself, with its own docs, tests and example. Then move the submodule pin here. Examples are widgets, rendering, scrolling, accessibility, DPI handling and Windows integration. Design the VeloUI API for any app, not around this one's needs: no synchronization concepts, names or defaults. Keep code specific to synchronization in `gui/src`. Don't patch the submodule checkout in place.
- When changing the IPC contract update both clients, the live integration tests and [ADR-0005](docs/adr/0005-ipc-json-rpc-protocol.md). Check the bundled executable after engine-only changes.
- Record changes in the appropriate project documents. Keep the next actionable step and open questions in the roadmap, verification in the testing guide and user-visible behavior in the changelog. Link to evidence rather than relying on previous conversations.

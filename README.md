# veloUnison

veloUnison is a Windows-first file synchronizer forked from [Unison 2.54.0](https://github.com/bcpierce00/unison). It compares two folders, shows what changed on each side and lets you review what will be copied, replaced or deleted. The Windows desktop app uses VeloUI. A shared OCaml engine also provides the text interface and remote server on Windows and Linux.

**Early preview.** [Download veloUnison 0.1.0-preview.1](https://github.com/t-milan/unison/releases/tag/v0.1.0-preview.1) as a portable zip for 64-bit Windows. It is meant for folders on locally attached SSDs and hard drives. The programs aren't signed yet, so Windows may warn about an unknown publisher. The engine still reports `2.54.0-fork`. See the [roadmap](docs/ROADMAP.md) for current work and release criteria.

## Try it with disposable folders

1. [Download the preview](https://github.com/t-milan/unison/releases/tag/v0.1.0-preview.1) and extract the whole zip, or [build it yourself](INSTALL.md) from a checkout with submodules.
2. Start `unison-gui.exe` from the extracted folder, or from `gui/build/bin` in your own build. Choose two test folders and keep **Two-way** selected.
3. Click **Compare** and review the arrows, conflicts and proposed deletions. **Synchronize** applies the selected operations. Compare again to verify the result.

Read the [user guide](docs/USER_GUIDE.md) for filters, saved jobs, other sync modes and recovery.

**Coming from upstream?** Start with the [migration guide](docs/MIGRATION.md). This fork uses BLAKE3 fingerprints and archive format 25. Without matching history, a file present on just one side can look like a new file even if you previously deleted it on the other side. Use separate state directories and matching fork builds at both ends. Use SSH for remote connections. Raw socket mode lacks authentication and encryption.

## What changed

- The desktop application runs separately from the engine. It supports up to eight folder pairs, a shared comparison view, direction overrides, a folder overview, text diffs and cancellation.
- The engine uses Dune, OCaml 5, upstream Lwt, Unicode 16 and BLAKE3. Archive updates use staged replacement and OS advisory locks.
- The CLI and desktop app share scan and propagation logic. Advanced CLI profiles stay available through the CLI. The GUI declines profiles it cannot safely represent.

## Working on the fork

| Question | Start here |
|---|---|
| What should I work on next? | [Roadmap and handoff](docs/ROADMAP.md) |
| How do I build and verify changes? | [Build](INSTALL.md) · [Testing](docs/TESTING.md) · [Benchmarking](docs/BENCHMARKING.md) |
| Where does a behavior live? | [Architecture](docs/ARCHITECTURE.md) · [Decision records](docs/adr/README.md) |
| What has changed? | [Changelog](CHANGELOG.md) · [Engineering history](docs/HISTORY.md) |

Report fork-specific problems in [this repository's issue tracker](https://github.com/t-milan/unison/issues). Include the revision, platforms, filesystems and a minimal example using disposable data. Remove private paths and credentials.

Based on the work of the Unison authors and contributors. See [LICENSE](LICENSE) and the [source credits](src/README).

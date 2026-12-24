# Architecture Decision Records (ADRs)

This directory documents significant architectural decisions made for this Unison fork.

For the current implementation and remaining work, see [Architecture](../ARCHITECTURE.md) and the [roadmap](../ROADMAP.md). Earlier records describe decisions at the time. For example, ADR-0007 advances the archive format from 24 to 25, and [unison.opam](../../unison.opam) specifies the current minimum compiler version.

| ADR | Title | Status |
|---|---|---|
| [0001](0001-fork-direction-and-scope.md) | Fork Direction, Upstream Divergence, and Platform Scope | Accepted |
| [0002](0002-single-build-system-dune.md) | Standardize on Dune as the Single OCaml Build System | Accepted |
| [0003](0003-decoupled-ui-and-veloui.md) | Decoupled JSON-RPC Engine and VeloUI Windows Frontend | Accepted |
| [0004](0004-durability-and-advisory-locking.md) | Archive Durability (`fsync`) and OS Advisory Replica Locking | Accepted |
| [0005](0005-ipc-json-rpc-protocol.md) | Line-Delimited JSON-RPC Engine Control Protocol (`unison -ui ipc`) | Accepted |
| [0006](0006-blake3-and-archive-integrity.md) | BLAKE3 Cryptography and Whole-Archive Integrity Checksums | Accepted |
| [0007](0007-modern-unicode-16.md) | Modern Unicode 16.0 Engine and Full Non-BMP Support | Accepted |
| [0008](0008-retire-ubase-stdlib-forks.md) | Retire Obsolete `ubase` Stdlib Forks (`Safelist`, `MyMap`, `Rx`, `Uarg`) | Accepted |
| [0009](0009-modern-lwt-and-poll-io.md) | Replace Vendored 2005 Lwt with Upstream `lwt` + `lwt.unix` and `poll(2)` Engine | Accepted |
| [0010](0010-explicit-session-context.md) | Explicit Session `Context.t` and `Prefs.Config.t` via OCaml 5 `Domain.DLS` | Accepted |
| [0011](0011-desktop-profile-compatibility.md) | Desktop profile compatibility and safe replacement | Accepted |
| [0012](0012-copy-verification.md) | File transfer verification and inline hashing | Accepted |
| [0013](0013-remote-compatibility.md) | Remote synchronization compatibility | Accepted |
| [0014](0014-windows-root-identity.md) | Windows replica directory identity | Accepted |
| [0015](0015-recycle-bin.md) | Deleted and replaced files go to the Recycle Bin | Accepted |
| [0016](0016-large-deletion-review.md) | Reviewing large folder deletions | Accepted |

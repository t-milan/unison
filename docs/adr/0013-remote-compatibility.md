# ADR-0013 · Remote synchronization compatibility

**Accepted · December 12, 2026**

## Context

Upstream Unison and earlier fork builds could agree on RPC framing version 1 while using different fingerprints, filename equivalence rules or archive recovery procedures. Several builds report the same `2.54.0-fork` version. An optional feature intersection cannot establish that two engines agree on the meaning of a synchronization.

## Decision

Require both roles to declare the same contract on every new connection in [Remote](../../src/remote.ml). The server speaks first. Each of these ASCII lines ends with a single LF.

```text
veloUnison server rpc=1 sync=2 archive=25 fingerprint=BLAKE3 unicode=16
veloUnison client rpc=1 sync=2 archive=25 fingerprint=BLAKE3 unicode=16
OK
```

The client verifies the entire first line before replying. The server verifies the entire second line before acknowledging. A mismatched client receives a `NOK` line and the server ends that session. The client must receive exactly `OK` before entering the binary protocol. Limit lines to 256 bytes excluding LF. Keep the 120-second handshake timeout. There is no upstream fallback.

This precedes flow control, root canonicalization over RPC, preference exchange, optional feature negotiation and archive access. The check applies to shell and socket connections. Local pairs, desktop IPC and the watcher have independent protocols.

## Maintenance

- Change `Remote.rpcVersion` for incompatible RPC framing or serialization changes. Only version 1 is implemented.
- Change `Sync_format.protocol` for incompatible synchronization decisions, required command changes or recovery rules even if the framing and disk format stay the same.
- [Sync_format](../../src/sync_format.ml) supplies the archive number, fingerprint and Unicode version to both the archive header and handshake. Advance the archive number when changing the stored representation, fingerprint scheme or name equivalence rules. Update the [wire tests](../../test/resilience_tests.ml) and [migration guidance](../MIGRATION.md) together.
- Keep optional capabilities in [Negotiate](../../src/negotiate.ml). A missing optional feature remains compatible when both engines can use the common subset.

## Consequences

Upgrade both ends together, including earlier builds of this fork. Sync protocol 2 adds the required [Windows replica check](0014-windows-root-identity.md). Existing format 25 archives keep the same names. The next Windows directory commit adds a local property using the feature mechanism. The declaration checks compatibility without pinning a Git revision. A match cannot establish peer identity or detect an implementation that declares the wrong contract. Stick to matching builds over SSH. Raw socket authentication and encryption remain [open issues](../ROADMAP.md).

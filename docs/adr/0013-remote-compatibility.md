# ADR-0013 · Remote synchronization compatibility

**Accepted · December 12, 2026**

## Context

Upstream Unison and earlier fork builds could agree on RPC framing version 1 while using different fingerprints, filename equivalence rules or archive recovery procedures. Several builds report the same `2.54.0-fork` version. An optional feature intersection cannot establish that two engines agree on the meaning of a synchronization.

## Decision

Require both roles to declare the same contract on every new connection in [Remote](../../src/remote.ml). The server speaks first. Each of these ASCII lines ends with a single LF.

```text
veloUnison server rpc=1 sync=7 archive=25 fingerprint=BLAKE3 unicode=16
veloUnison client rpc=1 sync=7 archive=25 fingerprint=BLAKE3 unicode=16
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

Upgrade both ends together. Sync protocol 2 added the [Windows replica check](0014-windows-root-identity.md). Protocol 3 requires both ends to treat [disk exhaustion](0004-durability-and-advisory-locking.md#disk-exhaustion) as fatal. An older receiver could return a recoverable item error and allow a partial directory to be installed.

Protocol 4 requires both hosts to apply the [Windows filename checks](../TESTING.md#windows-filesystem-tests) when either host runs Windows. The receiver must check the actual normalized installation target before renaming. An older receiver could check the decomposed path and overwrite an unrelated file at the composed path. Filename validation and installation changed. The Unicode comparison, hashing and archive representation remain unchanged, so these revisions retain format 25.

Protocol 5 requires Windows peers to verify directory case sensitivity for explicit `ignorecase = false`. Only the host accessing the directory can verify the local flag, including on a reused staging directory. Older receivers could collapse siblings and report success. On all platforms the sender must also list successful children in [ascending order](0008-retire-ubase-stdlib-forks.md#directory-retry-ordering) during a directory retry. Archive format 25 and existing name comparisons are unchanged.

Protocol 6 adds the source tree and deletion checks and carries optional Windows link kind in RPCs and archives. Format 25 supports feature-gated extensions. The `Windows symlink kind` feature controls the extra field in [Os.mlink](../../src/os.ml). A missing field decodes as unknown with the original digest tag. New archives list the feature so an older build stops before reading the payload. The marker applies even to pairs without links. Windows pairs compare both text and kind. Mixed pairs retain text-only comparison because POSIX links have no such distinction.

Protocol 7 requires rechecking [Windows root identity](0014-windows-root-identity.md) during individual transfers and stopping on recognized storage failures. A peer using protocol 6 could operate on a replacement drive before the next pass or treat an I/O failure as an isolated file error and proceed to deletions. The archive format, ID representation and RPC framing are unchanged.

The declaration checks compatibility without pinning a Git revision. A match cannot establish peer identity or detect an implementation that declares the wrong contract. Stick to matching builds over SSH. Raw socket authentication and encryption remain [open issues](../ROADMAP.md).

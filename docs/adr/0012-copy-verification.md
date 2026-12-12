# ADR-0012 · File transfer verification

**Accepted · December 12, 2026**

## Context

Fingerprinting a destination after a full copy requires another read. The engine already sees the data while copying through its own loop. A clone or resumed transfer may bypass that loop for some or all bytes.

## Decision

[Copy.paranoidCheck](../../src/copy.ml) can use an inline data digest for a regular destination with the expected length and no resource fork bytes to verify. The full buffered local copy and generic remote receive paths can supply that digest. The final fingerprint must agree with the expected fingerprint, with additional source checking when the expected fingerprint is provisional.

Keep destination fingerprinting for clones, kernel range copies, resumed transfers and rsync receives until a change demonstrates equivalent coverage for every byte. Preserve the independent source change and destination checks. Measure any proposed change across storage types using [the benchmark guide](../BENCHMARKING.md).

## Consequences

The inline digest covers the bytes sent through the copy loop. A successful write and matching size do not independently verify the bytes that a later read will return. Neither inline hashing nor an immediate cached reread guarantees persistence through power loss. Archive checksums cover the stored archive separately.

Before extending inline hashing, exercise truncation, short writes, interrupted copies, source edits and destination replacement. Check both the reported result and the bytes left on disk. The [roadmap](../ROADMAP.md) tracks that work.

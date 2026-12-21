# ADR-0006: BLAKE3 Cryptography and Whole-Archive Integrity Checksums

- **Status:** Accepted
- **Date:** 2026-12-10
- **Phase:** Phase 3.1

## Context

Upstream Unison relies on **MD5** (`Digest.MD5`) across its entire synchronization engine:
1. **File content fingerprinting** (`src/fingerprint.ml`)
2. **Fingerprint cache framing checksums** (`src/fpcache.ml`)
3. **Extended attribute & ACL content deduplication** (`src/props.ml`)
4. **Rsync strong block checksums** (`src/transfer.ml`)
5. **Archive and temp-file name hashing** (`src/update.ml`, `src/os.ml`)

Additionally, archive consistency checking relied on a **30-bit legacy OCaml 3.x hash** (`src/hash_compat.c` / `unsn_hash_univ_param`), and on-disk archive files had **no whole-file integrity checksum** — silent disk corruption or truncated writes could reach `Umarshal` deserialization undetected or manifest as obscure runtime failures.

Because this fork intentionally diverges from upstream wire and archive compatibility ([ADR-0001](0001-fork-direction-and-scope.md)), we can modernize the entire cryptographic foundation cleanly in a single archive format bump.

## Decision

**Implementation update, December 21, 2026.** The [official C library](../../src/vendor/blake3/README.md)
now implements the same unkeyed 256-bit BLAKE3 digest. The original
self-contained implementation described below was replaced after the
[first comparison benchmarks](../BENCHMARKING.md#first-comparison-with-official-blake3).
The OCaml bindings retain the same update, finalization, file descriptor
and copy interfaces. No new runtime dependency, archive version change
or protocol change is required. The current archive format is 25.

1. **Standardize on 256-bit BLAKE3 (`src/blake3_stubs.c`, `src/blake3.ml`, `src/blake3.mli`)**:
   - Vendor a self-contained, zero-dependency, strict C99 implementation of **BLAKE3 v1.0** with OCaml C stubs (`create`/`update`/`finalize` streaming + one-shot hashing, GC-safe custom blocks, bounds checking, `-Wall -Wextra` clean).
   - Verify against the official BLAKE3 v1.0 test vectors (empty input, `"abc"`, 1025-byte multi-chunk boundary, 102,400-byte multi-level Merkle tree, irregular streaming updates, and channel reads) in `test/unit_tests.ml`.
   - Replace every `Digest.MD5` usage across `Fingerprint`, `Fpcache`, `Props` (xattrs & ACLs), `Os` (truncated temp filenames), `Transfer.Rsync` (prefix-truncated BLAKE3 strong block checksums), and `Update` (archive filenames).
   - Update `Fingerprint.ispseudo` to check `String.length f <> 32 && Util.startswith f "LEN"`.
   - Bump `Fpcache` magic to `"Unison fingerprint cache format 4 (BLAKE3)"`.

2. **Bump Archive Format to v24 (`"Unison archive format 24 (BLAKE3)"`) with Whole-Archive Integrity Verification**:
   - Upgrade `Update.checkArchive` from a 30-bit `int` to a deterministic **256-bit BLAKE3 structural digest** (`string`) covering node tags, normalized name hashes, property hashes, file fingerprints, and symlink targets.
   - Append a **32-byte whole-file BLAKE3 integrity trailer** to every archive written by `storeArchiveLocal` (covering the text header lines, feature list, `mpayload`, and optional `mpaths`).
   - Verify the whole-file BLAKE3 trailer in `loadArchiveLocal` **before** `Umarshal` deserializes any bytes. Any bit flip or truncation fails fast with a clear `Util.Fatal` integrity error.

3. **Retire `src/hash_compat.c`**:
   - Replace `unsn_hash_univ_param` in `src/uutil.ml` with OCaml 5's built-in `Hashtbl.seeded_hash_param 10 100 0` and remove `src/hash_compat.c` from the repository and `src/dune`.

## Consequences

- **Stronger integrity & collision resistance**: 256-bit cryptographic fingerprints and whole-archive checksums eliminate MD5 collision weaknesses and detect silent on-disk archive corruption before deserialization.
- **Clean migration**: Because `archiveFormat = 24` is hashed into the `ar*` filename and checked on line 1, v24 BLAKE3 archives live cleanly alongside any legacy v23 archives without silently misreading old data. Users perform a one-time first sync with v24 to establish fresh BLAKE3 archives.
- **Zero new opam dependencies**: No changes to the pinned OCaml 5.5.2 Windows opam switch are required.

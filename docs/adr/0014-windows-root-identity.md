# ADR-0014 · Windows replica directory identity

**Accepted · December 12, 2026**

## Context

A Windows path can name a different directory after a drive change or a rename. A missing replica could look like a deletion of its peer. A replacement with unrelated files could propose deletions without triggering the empty-folder warning. Checking only the file about to be deleted also missed a missing source replica.

## Decision

For a Windows directory, [read](../../src/system/system_win_stubs.c) the volume serial and 64-bit file index through one handle. The fast metadata path omits or folds those values. Refuse failed queries and zero indices. Keep the existing checks for junctions and volume mount points.

[Update](../../src/update.ml) stores the ID as a local archive property. Its value is covered by the whole-file checksum and excluded from the shared tree digest. The two directories normally have different IDs. Use the existing format 25 property list and feature header so the pair keeps its history. Advertise `Windows directory identity` only in archives carrying the property. Earlier builds refuse the feature before decoding the payload.

An archived ID takes precedence over the directory seen when opening a profile. This allows recovery after reconnecting the right drive. Without a stored ID, check the directory seen at session open and require an archived directory to exist. A genuinely new destination can be absent. Its first successful copy binds the new directory at commit. Single-file roots can still change identity. Explicit `ignorearchives` skips saved history, including the saved ID.

Both hosts check their own roots before and after update detection, before propagation and before the deletion pass. Prepare and staged recovery also verify the local directory. The required `checkReplicaRoot` command advances the [sync protocol](0013-remote-compatibility.md) to 2. Desktop IPC keeps its existing fatal error response.

## Reconnection during propagation

The pass boundaries alone left a gap. After the first of two deletions, substituting a replica with matching file bytes let the second deletion run on the replacement. [Protocol 7](0013-remote-compatibility.md) checks the local root in `translatePathLocal` for transfer paths and again in `checkNoUpdates` before installation or removal. The source of a deletion also has to remain absent on the reviewed root. These checks cost additional metadata queries.

The [drive and share tests](../TESTING.md#drive-and-share-disconnects) kept the same volume and directory ID across local and loopback SMB drive-letter reattachment. A different directory on the same volume had a different ID. Keep the strict ID policy until independent storage tests show how real devices and servers behave.

## Cost of per-operation checks

An ordinary Windows root used to be opened separately for type, full ID
and the root component of the parent walk. [One handle](../../src/system/system_win_stubs.c)
now provides attributes, volume serial and file index. Reparse points still
go through `lstat` for tag inspection. Exact matching still checks the
directory flag. The immediately following parent walk can start below a
verified directory unless a `follow` rule applies to the root. Other
parent walks still start at the root. No handle or verification result
survives into the next action. The ID format and protocol are unchanged.

## Drive labels

The local Windows client resolves a bracketed volume label when opening a pair. A [bounded worker](../../src/win_disk.c) enumerates mounted local fixed and removable drives with readable labels. Require one match under [Unicode normalization and case folding](../../src/unicode.mli). Keep the letter and volume serial in the comparison context. Recheck the selection at the pair checks before and after scanning, before propagation and before deletions. Never redirect a reviewed action to another letter.

For a labeled root, the normalized label replaces the drive letter in the canonical archive name. This keeps the archive, cache and staging names stable after a remount. Using a label for the first time starts separate history from a letter-based job. Also acquire the current letter-based pair's locks during review to prevent concurrent comparisons through the two spellings. Keep the existing directory ID checks, including the saved ID check when another drive bears the same name. The archive format and IPC fields are unchanged.

## Limits

These checks detect changes at the specified boundaries. A directory can still change between checks and filesystem calls. Completed operations are not rolled back. IDs can be reused or change on some filesystems. Cloned volumes can duplicate identifiers. Verify removable drives and SMB separately. [Migration](../MIGRATION.md#windows-directory-identity) covers intentional replacement and older archives.

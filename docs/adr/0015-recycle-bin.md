# ADR-0015 · Deleted and replaced files go to the Recycle Bin

**Accepted · December 24, 2026**

## Context

Sync deletes and replaces files permanently. A dated folder on the user's drive would protect them, but the user may not know about it, and other backups and searches would include it. The inherited `backup` preferences also need a folder. By default it is in Unison's state directory, so files from other drives have to be copied there.

## Decision

- On a local Windows drive, move deleted items and the old versions of replaced files to that drive's Recycle Bin. On by default for the desktop, with a setting per job. Command-line use and existing profiles outside the desktop keep their behavior.
- Never delete permanently by surprise. Compare states how many items go to the bin and how many can't. For those, the user chooses per job: delete permanently, or keep them in a folder that the user picks. The app never creates a folder unasked.
- If moving an item to the bin fails, leave it in place and report the action as failed. Don't fall back to deletion.
- The sync report links to the Recycle Bin and says that a file restored only on a mirror's destination is removed again by the next Sync.
- Temporary files, staged copies and the destination side of a repeated rename don't go to the bin.

A job saved without the setting uses the bin in the desktop. The preferences are `recyclebin` and `recyclefolder`, both local to the client, so a remote replica always deletes permanently.

These items can't use the bin: network and remote replicas, drives without a bin or with it turned off, items over the drive's bin limit, and names that end in a dot or a space.

## Replacing a file

1. Verify the staged new copy and check the old file as now.
2. Record the replacement, as the commit log does for other two-step renames.
3. Recycle the old file from its own path, so that Windows restores it to the right place.
4. Rename the new copy into place and clear the record.

The path is briefly empty between steps 3 and 4. A stop there leaves the old version in the bin and the new one staged. If step 4 fails, move the old version back. After a crash, the record lets the next scan finish the replacement before it reads the replica, or the gap would look like a deletion. It does so only if the staged copy still has the recorded size and time.

## Evidence

Before the implementation, a scratch program called `IFileOperation` on NVMe (C:, NTFS, Windows 11 build 26300), one run each.

| Case | Result |
|---|---|
| Folder, empty folder, read-only, hidden, Unicode, over 260 characters | Recycled. A folder is one entry |
| Junction, or folder holding one | Recycled without touching the target |
| `page.htm` beside `page_files` | Only the file, with `FOF_NO_CONNECTED_ELEMENTS` |
| File in use, or folder holding one | Refused, left complete |
| Path through `\\localhost\C$` | Reported as permanent before deletion, and refused by our callback |
| 80 GB sparse file, bin limit 48.6 GB | **Not reported.** Windows announced it as recyclable. We cancelled, so what it would do is unknown |
| `dot.` beside `dot` | **Recycled `dot`, the wrong file.** The `\\?\` form is rejected. Sync already refuses such names, and the engine compares file IDs before it recycles |
| Restoring with Windows' own command | A normal and a long path returned to their places |
| Replacement stopped between steps 3 and 4, simulated | Both versions present. Moving the old one back kept its contents and date |
| 3,000 files in one folder | 1.0 s |
| 1,000 separate files in one operation | 10.6 s |
| 200 files, one operation each | 7.5 s, about 40 ms per file |

So the engine has to compare sizes with the drive's bin limit itself. Windows keeps that limit in the registry without documenting it. It stays 5% below the limit. A drive whose bin was never used has no entry. Windows then starts with 10% of the first 40 GB and 5% of the rest, which matched the limits of all four drives checked.

## Open questions

- Replacing thousands of files adds about 30 ms each. Skipping the shell's copy hooks didn't help, and one operation for many files took 10 ms each. Can that be used without delaying each replacement's result?
- What does Windows remove when a new item fits the limit but not beside the existing ones? Test this on a disposable volume.
- It worked on a hard drive and a USB stick when tried by hand. FAT32 and exFAT haven't been tested specifically.

# Moving to veloUnison

## Compatibility boundaries

| Component | Current behavior |
|---|---|
| Archive | Format 25, BLAKE3 fingerprints and Unicode 16. Earlier formats have different filenames and cannot establish history. Read about [Windows directory identity](#windows-directory-identity) before upgrading a format 25 pair. |
| CLI and remote server | Upgrade both ends together. The engine refuses upstream Unison, earlier builds without the fork handshake and peers declaring different synchronization rules. |
| Desktop and engine | Keep the bundled executables together. IPC version 1 includes extensions such as retained scans and GUI profile eligibility. |
| Transport | Prefer SSH. Raw `-socket` traffic lacks authentication and encryption. Loopback is the default bind address. |

## Upgrading a remote pair

Install the same veloUnison revision on both machines. The displayed `2.54.0-fork` version covers incompatible builds. Restart any long-running servers. For SSH, verify which executable the remote account starts. Set `servercmd` to the full remote path if upstream Unison is also installed.

Sync protocol 7 adds drive and share failure handling and rechecks Windows root identity between operations. It retains the Windows symlink checks from protocol 6. It requires the [Windows directory case checks](#windows-case-sensitivity), the [filename checks](USER_GUIDE.md#windows-folders) and protection of the normalized destination during installation. Both ends must also stop on disk exhaustion.

For a named CLI profile, run `unison -ui text work -testserver` with your own profile name in place of `work`. This tests the connection without scanning or propagating. If you see `Incompatible remote server`, check both builds and the remote command. A login script printing to standard output can also spoil the greeting. Keep the existing archives. This upgrade retains format 25. Newly written archives require the `Windows symlink kind` feature, even for pairs with no links. Older builds will refuse them. On Windows pairs, review any links with previously unknown kinds. A difference in kind alone can now produce a conflict.

The [handshake](adr/0013-remote-compatibility.md) compares declared rules. It does not identify an exact Git revision or authenticate the peer. Continue using SSH and matching builds.

## First run alongside upstream

1. Finish pending work with the old build. Pause scheduled runs and watchers. Back up both replicas, profiles and archive directories. Locate the actual state on each machine, including any `UNISON` override.
2. Start in a separate state directory. For a local test, use a fresh PowerShell window at the repository root and run

   ```powershell
   $env:UNISON = Join-Path $env:LOCALAPPDATA 'veloUnison-preview'
   New-Item -ItemType Directory -Force -Path $env:UNISON | Out-Null
   .\gui\build\bin\unison-gui.exe
   ```

   The variable applies to processes launched from that window. Use the same directory on subsequent runs. Remote processes need their own configuration. A local override does not set a remote environment variable.
3. Test copies of the folders with Two-way mode and manual review. Without shared history, a deletion can look like a new file on the remaining side. Resolve any intended deletions, case collisions or divergent files before proceeding.
4. After synchronization, compare again and verify both copies. Enable unattended use only after reviewing the results and failure handling for your setup.

To roll back, stop the fork, preserve its state and review any changes to both folders before resuming the old build. Restoring old archives alone cannot undo file operations.

## When an archive check stops comparison

An older version's files normally have different names and remain untouched. A damaged file or a header for different roots at a current archive path stops comparison. Recovery also stops if a complete staged pair cannot be verified as one commit.

Pause scheduled runs and preserve both replicas and their state directories, including `ar*` and `tm*` files. Verify the selected roots, aliases, state directories and engine versions on both ends. Avoid deleting a single archive or enabling `ignorearchives` to clear the error. Starting from scratch can turn an earlier deletion into a proposed copy.

## Interrupted directory copies

If an earlier development build resumed a directory copy after interruption, verify both replicas before applying any proposed deletions. A [cleanup regression](adr/0008-retire-ubase-stdlib-forks.md#directory-retry-ordering) could remove successful copies and record them as present. Preserve the originals and recover missing files from a verified copy. The new engine cannot determine whether a past deletion was intentional.

## Windows case sensitivity

If you used `ignorecase = false` with an ordinary Windows folder, pause automatic runs and back up both folders and their state. An earlier build could copy a directory containing `A.txt` and `a.txt`, keep just one file on the receiving side and propose deleting the other original on the next scan. Check for missing siblings and recover them before accepting any deletions.

For exact matching, prepare case-sensitive folders, including any nested folders, on both sides. For ordinary folders, rename colliding files to distinct names and use default matching. A change in matching rules can invalidate the existing comparison history. Follow the [separate-state trial](#first-run-alongside-upstream) and review every direction before resuming. Keep the original archives.

## Windows directory identity

Back up the state directories before upgrading. The new engine can load earlier format 25 archives. It requires an archived Windows directory to exist, but older archives cannot distinguish a replacement already in place. Check both paths and drives before the first comparison. A first copy to a new, absent destination is still supported.

The next archive commit records the volume serial and directory file index in the Windows archive. Compare alone can commit this change. Earlier builds refuse archives marked `Windows directory identity`.

If the check fails, pause automatic runs. Restore the original folder at its original path, reconnect the drive if needed and compare again. A new folder containing the same files can have a different ID. If the replacement is intentional, preserve both replicas and their state, then follow the separate-state trial above. Review every proposed direction before using the replacement. Without the old history a deleted file can return as a copy. Enabling `ignorearchives` also discards that history for the comparison and bypasses the saved ID.

## Windows junctions from earlier runs

Earlier builds could treat a junction as an ordinary directory and record its target's files in synchronization history. The engine now reports the junction during Compare. Pause automatic runs and inspect both sides before changing the link. Removing the junction can look like a deletion of its entire archived tree. If you want to keep that subtree out of synchronization, exclude the path on both replicas and verify the next comparison.

## Profiles

Unison can create an empty `default.prf` containing just a comment. Selecting **default** in this case starts a blank configuration with the usual desktop exclusions. No comparison starts until you choose folders and click **Compare**. Press **Ctrl+S** to save your pair as `default`, or **Ctrl+Shift+S** to save under another name. The first save can affect future command-line runs that use the default profile.

The GUI lists `.prf` files from the Unison directory. Profiles with exactly two roots and supported settings can be loaded into the editor. These settings include label, ignore and ignorenot rules, confirmbigdel, confirmmerge, auto, times, ignorearchives, openeachfile, parallelhash, fastcheck, matchbytime and timeshift. GUI-specific comments store extra pairs, mode, size and date filters.

Profiles using directives such as `path`, `nodeletion`, `force`, `include` or `source` are CLI-only. The GUI refuses to compare these as unrestricted folders or overwrite them. Select one to see which settings and lines are the reason. An unreadable profile may be absent from the list. Run an existing named profile from the state directory containing it, for example `_build/default/src/linktext.exe -ui text work` for `work.prf`. Review its options first, especially unattended or forced synchronization settings.

The CLI ignores the GUI-specific comments. A GUI mirror job or multi-pair configuration can therefore behave differently if launched as a CLI profile. Use the interface that created the job. Keep original hand-written profiles backed up. GUI saves regenerate supported settings and may discard formatting and ordinary comments. Reload configurations after external edits.

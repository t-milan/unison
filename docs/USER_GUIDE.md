# Using the Windows desktop app

Start with [a local build](../INSTALL.md) and two disposable directories. If you already use Unison, [separate the state directories first](MIGRATION.md). Keep independent backups of important files. Deletions can propagate.

## First comparison

If **default** appears in Saved Jobs with no folders, you can use it as a starting point. Opening it leaves the file alone. Even if you add an exclusion, the blank profile stays unchanged until you save. Use **Save As** (Ctrl+Shift+S) to keep your job separate from the command-line default.

1. Put a small text file in the left folder. Leave the right folder empty. Use **Choose left folder** and **Choose right folder**, or drop a folder on each half of the workspace.
2. Leave **Two-way** selected. Choose **Compare** (F5). Expect one proposed copy to the right. Compare can write synchronization history and hold locks while you review.
3. Check the center column and the **Sync plan** under the two lists. Choose **Synchronize** (F9). Check the result in the center column and confirm that each folder now contains the same file.
4. Compare again. There should be no differences. Edit the file on both sides and compare to see how a conflict is presented. Review both versions before choosing a direction.
5. Save the configuration under a new name to reuse the pair. For multiple pairs, add up to eight independent pairs. They run sequentially. A completed pair remains changed if a later pair fails.

## Follow progress

The bottom bar shows elapsed time across all pairs. Hover over the status text to read a long path.

- **Compare** shows which pair and folder it is scanning, how many entries it has checked and when it is loading history, comparing changes, saving history or preparing results. The count starts over for each pair and includes both sides. A file present on both sides can count twice. The total is unknown until the scan finishes.
- **Synchronize** shows the current path, actions, bytes, speed and estimated time remaining for the active pair when available. With several pairs, the bar tracks the whole job. Larger transfers contribute more to the overall percentage. Check the final message for any failures.
- A sync that takes more than a moment also opens the [progress window](#the-progress-window).
- After five seconds without progress, the status bar shows how long it has been waiting and the last update it received. The last file shown may already be finished. Checking a large destination or saving history can take time even when the progress bar looks full.
- **Cancel** (or **Abort** in the menu) requests a stop. During **Compare**, pressing **Cancel** again stops the engine and starts a fresh one. Your folder choices stay in place. If the restart itself stalls, press **Cancel** to stop waiting and **Compare** to retry.
- During **Synchronize**, cancellation waits for a safe stopping point. Repeated clicks won't force the engine to quit. Completed changes remain in place. Compare again before retrying.

On Windows, if a folder stops returning entries for 30 seconds, the engine discards the incomplete list and stops the job. The same limit applies when checking folder identity and case sensitivity. If Windows takes more than a second to identify an SSD, Compare continues reading one file at a time.

The engine also tries to interrupt stalled file reads, copies, metadata changes and disk flushes after 30 seconds without progress. Some drivers can take longer to respond. If a timeout stops the job, check that both original drives are connected and compare again. Changes already completed may remain.

### The progress window

The window covers all folder pairs together. You can keep scrolling through the results in the main window, minimize the progress window or close it. Closing it doesn't stop the sync. **Details** at the bottom of the main window opens it again. It closes when the sync ends, and the main window shows the outcome.

- **Time remaining** is a range when the pace varies or the sync has just begun. Many small files take longer than one large file of the same size, and the estimate allows for that. Pauses don't count.
- **Items** are files, links and folders, including the contents of copied and deleted folders. The status bar counts actions instead, where a whole folder is one.
- The colored panel shows what is happening and to which file. It turns amber when the sync has stalled or is much slower than before.
- **Performance** charts the transfer speed and the items processed per second over the last 60 seconds, 5 minutes or the entire sync. Point at either chart to read both at the same moment, or use the arrow keys. Paused time is left out. Click **Performance** to hide the charts. The app remembers this and the time span in `veloUnison-desktop.json` in the Unison directory.
- **Pause** takes effect at the next safe point, within a large file or between files. Compare's results stay locked meanwhile, so other Unison programs can't sync these folders. Files changed during a pause are still checked before they are replaced.
- **Stop** works as **Cancel** does.
- If you close the main window during a sync, the app asks first. **Stop and close** waits for a safe stopping point, then closes. If something failed, the window stays open with the report. Closing it again while it waits offers **Close now**, which can interrupt a file or the saving of history.

## Choose a mode

| Mode | Intended behavior |
|---|---|
| Two-way | Use the last shared archive to propagate changes from either side. Review conflicting edits. |
| Mirror L → R | Make the left side authoritative. Files present only on the right may be deleted. |
| Update L → R | Prefer the left version for copies and replacements. Suppress deletions on the right. |
| Mirror or Update R → L | Apply the same rule with the right side authoritative. |

Update can overwrite files even when it preserves destination-only files. Check the direction after swapping sides. Avoid overlapping pairs that could modify each other's inputs.

## Choose how files are compared

Open **Comparison** with **F6**.

| Method | What is read | Use it for |
|---|---|---|
| **Automatic** | New files, and files whose time or size changed since the last sync | Almost everything |
| **Time and size** | As Automatic, except new files that have the same name, time and size on both sides, or that only one side has | A first comparison of large folders that are already copies |
| **File content** | Every file, every time | An occasional full check, for example for damaged files |

Automatic is slow only the first time, because nothing is known about the files yet. **Time and size** avoids that by trusting files that look the same. It also leaves files that only one side has unread until Sync copies them. Listing the folders of a large hard drive can still take minutes. If two of them do differ, Compare doesn't show it. When one of them changes later, Sync replaces the other. If you change only the time of a file that was never read, Sync copies it again. To check trusted files, run **File content** once. Files that differ then appear as conflicts, and the rest are remembered as checked. Excel `.xls` files are always read, because Excel can change them without changing the time. With every method, Sync refuses to replace a file edited after Compare. For an unread file it can only notice this if the time, size or attributes changed.

There is no comparison by size alone, because edits often keep the size. If a copy has lost its original times, use Automatic and turn off **Synchronize file modification times** so that only the contents count.

**Ignore time shift** helps if every file seems to differ by a whole number of hours, for example on a FAT32 USB drive after a daylight saving change. Enter hours, or hours and minutes, such as `1` or `1, 4:30`. Times that differ by exactly that much, in either direction, count as equal and are left alone. Files with different sizes still differ. A file whose size stayed the same and whose time moved by exactly that amount is not read again, except with **File content**.

## Repeat renames and moves

Normally, Sync copies a renamed folder again and deletes the old one. With **Repeat renames and moves** under **Synchronization** (F8), it renames the folder on the other side instead, which takes a moment and copies nothing. The setting is experimental and off by default.

The review shows one purple row that says **Rename**, with the new name on one side and the old name on the other. The arrow points to the side that will change. To undo the rename, reverse the arrow. A renamed folder shows how many files it contains. If nothing inside it changed, its contents are hidden. To see them in grey, click the arrow in front of its name, double-click the folder or press **Enter**. Searching for a file inside opens it too.

If something inside the folder was also changed, added, removed or renamed, Sync renames the folder first and then synchronizes only that. The review lists these changes below the folder, each with its own arrow. They belong to the rename, so skipping or reversing the folder applies to all of them. A folder with deletions inside is also counted under **Deletes**. If one change fails, for example because a file is in use, the others still go ahead. Compare again to retry it.

It works for files and folders that were synchronized before. In these cases, Sync still copies and deletes as usual:

- A file was both renamed and changed.
- Less than half of the old folder, by number of files and by size, is in the new one.
- The folder was renamed on one side and something in it was changed on the other.
- The file or folder was moved into a folder that is itself new.

A renamed file is recognized without reading it if the drive gives files a lasting number, as NTFS does. On other drives, such as FAT32, Automatic reads the file to recognize it, and **Time and size** copies it. **File content** always reads it. Excel `.xls` files are also read, for the reason given above. An empty file renamed on its own is copied. The setting has no effect in the Update modes, because they never delete.

## Save changes to a job

Changing the folders or settings of a job doesn't change the saved job. Until you save, **Unsaved changes** appears above Saved Jobs, and the job's name ends with `*` there and in the window title. Compare and Synchronize use what you see, saved or not.

- **Save** (Ctrl+S) keeps the changes. A new job asks for a name first.
- If you open another job, start a new one or close the window, the app asks whether to save. **Cancel** stays where you were. If a folder is missing or a comparison is running, saving isn't possible, so you can only cancel or discard the changes.
- If you save under the name of another job, the app asks before replacing it.
- Excluding an item from the results saves that rule right away for a saved job, without saving your other changes.
- Signing out of Windows closes the app without asking.

## Review changes

- Read the plan under each destination. **To right** means the right folder will change. Check new items, replacements, metadata changes and deletions before you start. Byte totals are estimates for directional transfers and exclude merges. One action can affect an entire folder, including every file listed beneath it and those counted in a last row such as **... 1,001 more items**. Deleting a folder also deletes files in it that your rules exclude. The review doesn't show them, but the [question before large deletions](#large-deletions) counts them. Pair numbers identify which folders a row belongs to.
- **Ctrl+F** searches paths. **Esc** clears the search while the search box has focus. Searching for a child of a folder being copied or deleted shows the whole folder action. **Matching** shows identical files. For large comparisons the app shows a sample and reports the full count.
- Overview, search and the buttons under **Show** only change the view. If they hide planned work, the app reports how many actions are hidden, including any deletions. **Show all changes** (Ctrl+Shift+F) clears these view restrictions and keeps your decisions, scan rules and Matching preference.
- If you choose **Synchronize** with actions hidden, the default choice is **Show all changes**. **Cancel** leaves the view alone. **Sync all** includes the hidden actions. Unresolved conflicts and skipped items stay out of the transfer.
- Use **Exclude Temporarily** (Ctrl+K) to skip a selected operation. A persistent exclusion changes the filter and can be saved automatically in the active configuration.
- Use the filter dialog (F7) for exclude patterns, exceptions, file size and date limits. Include rules override exclusions. A new configuration excludes common Windows system folders and OS metadata by default.
- A text diff is available for a single folder pair. Resolve a conflict by choosing the version to propagate or skip it and reconcile manually.
- After changing folders, mode or scan rules, compare again. Saving the current configuration keeps your review open. Cancel an unexpected bulk deletion and verify the paths, mounted drives and selected mode.
- After Sync the list shows the previous comparison with read-only outcomes. **Not done** means the action never started or was cancelled halfway. **Not confirmed** means the sync stopped without reporting an outcome for it. Check both folders and press **F5** before retrying. A partial or cancelled sync may already have changed files.

### Overview

**Overview** shows the folders with differences as a tree, each with its share of the data, number of items and size. The largest come first. Select a folder to list only what is in it, or **All folders** to list everything.

- Click the arrow before a folder, or double-click the folder, to expand or collapse it. With the keyboard, **Right** expands and **Left** collapses or goes up a folder. Type the start of a name to jump to a folder that shows.
- Collapsing a folder over the selected one selects the collapsed folder.
- **Files** stands for the files that aren't in any folder.
- Drag the borders of the columns or of the panel to make room for long names. The tooltip shows the whole path.

### Deleted and replaced files

Files and folders that Sync deletes, and the old versions of files that it replaces, go to the Recycle Bin of their drive. Restore them there as usual. **Last sync** says how many there are and has a button that opens the bin. To delete permanently instead, turn off **Move deleted and replaced files to the Recycle Bin** under **Synchronization** (F8).

- This is a safety net, not a backup. Windows removes the oldest items when the bin is full, and until then they take up space on the drive.
- In a mirror job, put a file back on the side the job copies from. On the other side, the next sync removes it again.
- Network drives and most USB sticks have no Recycle Bin, and it doesn't take very large items. The plan then shows **deleted permanently**. To keep these files, choose a folder for them under the same setting. It must exist outside the folders you synchronize. Each sync gets a subfolder with its date and time. The app never empties it.
- If a file can't be moved to the Recycle Bin, for example because it is open, it stays in place and the action fails.
- Moving a file to the bin takes about 0.03 seconds. That adds up if a sync replaces thousands of files. A deleted folder counts as one.

### List the rest of a folder

Compare lists up to 5,000 files and folders inside new and deleted folders. If there are more, the folder ends with a row such as **... 1,001 more items**. Click its arrow or double-click the row to list up to 1,000 more. Subfolders that aren't listed yet open the same way.

In a folder that is to be deleted, **changed** and **new** mark files that were edited or added there since the last sync. Compare lists only those at first. Search finds only files that are listed.

### Large deletions

If a sync would delete 100 or more files and folders, or if one of the folders was emptied since the last sync, the app asks first. The number covers all folder pairs and everything inside deleted folders, but not replaced files. **Changed there** means that something in the folder was edited on the side where it is about to be deleted.

Files that your rules exclude, such as `node_modules` or `*.tmp`, are deleted with their folder. They are included in the number, and the question says how many there are. The app looks for them for up to two seconds. If that isn't enough, for example on a slow drive, it says **at least**. For network connections through another Unison it can't count them. Fewer than 100 deletions in all are not announced, even if some of the files are excluded.

- **Review deletions** shows only the deletions. Uncheck those you want to keep, then use **Show all changes** and sync.
- **Cancel** changes nothing and keeps the comparison.
- To turn the question off for a job, clear **Confirm before large deletions** under **Synchronization** (F8).

### After a sync

**Last sync** at the bottom right, also in the **View** menu, shows how the last sync ended. For each folder pair it counts the actions that were completed, failed, skipped or not done. Problems are grouped by cause with advice on what to do. Point at a path to read the engine's own message. **Copy report** copies everything, including your folder and file names. Remove private names before you post it.

The report opens by itself if something failed, but not after a clean or cancelled sync. It stays available while you compare again, until the next sync or until you close the app.

If a folder is listed as failed, some of its files may already have been copied. Compare again to see what is left.

## Windows folders

### Use a drive name

If File Explorer shows **Storage (D:)**, type `[Storage]:\test` or `[Storage]\:\test` in either folder box. Both mean `D:\test` today. Save the job with the brackets so it follows **Storage** if Windows assigns a different letter later. You can use spaces, as in `[My Backup]:\Photos`. The same syntax works in a Windows command line or a profile's `root` setting.

**Compare** looks for a unique volume label on a local fixed or removable drive with a letter. Capitalization doesn't matter. If the drive is offline or two drives match, reconnect the intended drive or give it a unique label. If a drive changes during review, compare again before syncing.

**Switching an existing job from a letter to a label starts separate sync history.** Finish any pending sync first. Review the first comparison carefully because previously deleted files can appear as new copies. Once you use a label, changing the drive letter keeps that job's history.

### Folder identity and names

The engine remembers each Windows replica folder by its volume and directory ID. If the folder disappears or a different folder takes its place, restore the original folder at the same path or reconnect the correct drive. Choose **Compare** again and review the proposed operations. Creating a new folder with the same name will not restore the original identity.

Emptying the original folder still counts as deleting its contents. If you intended to replace a drive or restore a backup into a new folder, follow the [migration guidance](MIGRATION.md#windows-directory-identity) before syncing.

By default, `Report.pdf` and `report.pdf` identify the same file. Renaming only the capitalization of a file or folder leaves each side's spelling in place. Content edits still synchronize. If the spelling matters, adjust it on both sides and compare again.

Keep default matching on ordinary Windows folders. To keep files that differ only in capitalization, use a CLI profile with `ignorecase = false` and [case-sensitive directories](https://learn.microsoft.com/en-us/windows/wsl/case-sensitivity) throughout both trees. The engine checks each Windows directory it visits and stops if it cannot confirm case sensitivity. It never changes the flag. See [migration guidance](MIGRATION.md#windows-case-sensitivity) before changing a profile with existing history.

**Filename collision** means two entries in one folder match under the current case or Unicode rules. They can look identical. For example, `é` can be one character or an `e` followed by an accent. Compare shows both paths and the first differing Unicode values. Preserve both files and rename one with a distinct base name, then compare again.

For a Windows pair, avoid [reserved device names](https://learn.microsoft.com/en-us/windows/win32/fileio/naming-a-file) such as `NUL.txt` and `COM¹.log`, [console handles](https://learn.microsoft.com/en-us/windows/console/console-handles) such as `CONOUT$`, invalid characters and names ending in a dot or space. Rename the entry on the side where it exists. A scan error inside a folder being copied as one item blocks that whole item. Other independent changes can still sync.

On Windows, the default attempts to preserve symbolic links when creation is available. Use `links = true` to request preservation or `links = false` to ignore links. Windows pairs distinguish file and directory links, even if the target is missing. A relative link can resolve differently on each replica.

An explicit `follow` rule treats the target as part of the replica, even outside the selected folder. Sync can then change or delete that target. A missing target is an error. If a link changes after Compare, check both paths and compare again before syncing.

Compare reports Windows junctions and volume mount points as errors. If you [previously synchronized a junction](MIGRATION.md#windows-junctions-from-earlier-runs), review the folder on both sides before changing it. To synchronize the contents, select the actual target directory as a separate pair after checking for overlap. Otherwise exclude the link. Avoid replacing folders or reconnecting drives during a sync.

Compare reads each file's size and modification time from the folder listing. Windows can leave a listing out of date in two cases. One is a file with several [hard links](https://learn.microsoft.com/en-us/windows/win32/fileio/hard-links-and-junctions) that was changed through another name. The other is a file a program is still writing. Compare then misses the change until the file is next opened through this folder, or until the program closes it. Sync still checks each file again before replacing it. If your folders contain hard-linked files that change, turn on **Check each file directly when comparing** in the settings, or set `openeachfile = true` in a CLI profile. Compare is then several times slower on large folders.

**Read separate drives and small SSD files in parallel** is on by default. When Windows confirms the folders are on different physical disks, Compare can read both at once. The displayed folder may switch between sides. Each hard drive normally reads one file at a time. Two folders on the same disk, a network share or an uncertain disk layout are scanned one side at a time.

On SSDs, Compare can also read up to four new files of up to 1 MiB at once within a folder. **Check each file directly when comparing** disables this SSD optimization. The two drives can still be read together. Turn parallel reads off to read one file at a time across both folders. Sync checks stay sequential.

In a CLI profile, `parallelhash = false` turns off both optimizations. The `true` setting forces small-file read-ahead even on hard drives, where it can [slow a comparison](BENCHMARKING.md#parallel-reads-during-compare). It never overrides the requirement to verify separate disks before reading both folders together.

## When something goes wrong

| Symptom | What to do |
|---|---|
| Archive locked | Finish or close other comparisons for this pair. Idle `lk*` files are reusable. Never delete one to bypass an active lock. |
| Storage or connection failure | Reconnect the original drive or network share. Check both folders and choose **Compare** again. Earlier operations may have finished. If a folder still reports a different identity, stop and verify the drive and share before accepting any changes. |
| Disk full | Free space on the destination drive and check the drive containing the Unison state directory. Leave the archives and temporary sync files in place. Choose **Compare** again and review the directions. Earlier copies may already have finished. |
| Comparison or transfer interrupted | Wait for cancellation to finish, check both folders, then compare again. Completed operations may persist. |
| Destination changed since Compare | Review the newer file and compare again before selecting a direction. |
| Cannot rename a file | Close applications using it, check write permissions and compare again. A failed replacement can leave a temporary file that the next sync can reuse. |
| A job only works from the command line | Select it to see which settings and lines the desktop can't use. Run the original named profile with the CLI. See [profile compatibility](MIGRATION.md#profiles). |
| Incompatible remote server | [Upgrade both ends](MIGRATION.md#upgrading-a-remote-pair) and check the SSH server command. Keep your archives. |
| Archive mismatch, failed recovery or missing archive | Stop automatic runs, preserve both replicas and state directories, and check [archive recovery guidance](MIGRATION.md#when-an-archive-check-stops-comparison). |

Report a reproducible issue with the Git revision, mode, filesystem, platform, actions and redacted error text. Use invented filenames and data.

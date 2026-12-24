# ADR-0016 · Reviewing large folder deletions

**Accepted · December 24, 2026.** All steps of the [order of work](#order-of-work) are implemented.

## Context

Deleting a folder is one action, whatever is in it. The review should let the user see everything the action removes. Before step 1 it didn't. A probe ran the bundled engine on disposable folders, with one synchronized pair and the folders then deleted on the left:

| Case | What the review gets | What Sync does |
|---|---|---|
| `a`, 6,000 files | 4,999 files and "1001 more" | Deletes the folder and all 6,000 files |
| `b`, 300 files in 3 subfolders, listed after `a` | Nothing listed, `children_truncated` 3, so "... 3 more items" | Deletes the folder and the 303 entries in it |
| `0c`, 50 files, one edited on the right. A conflict, then set to left to right | Only the edited file, `children_truncated` 0 | Deletes the folder and all 50 files |
| `d`, one file and an excluded `note.tmp` that exists only on the right | The one file | Deletes both |

There was no prompt in any of these cases. The causes are:

1. **One budget for all folders.** `items_and_summary_json` in [uiipc.ml](../../src/uiipc.ml) shares 5,000 entries among all items of a result. An early folder can leave nothing for later ones.
2. **The remainder is undercounted.** `children_truncated` counts each skipped subfolder as one, not what is in it.
3. **A changed folder lists only its changes.** `collect_ui_children` leaves out unchanged entries. Its size and `item_count` do include them.
4. **Excluded files aren't mentioned.** The archive doesn't know them. Only the check of the Recycle Bin's size limit reads them from disk.
5. **The prompt covers another case.** `confirmbigdel` asks only if a whole root, or a path given in the profile, was emptied. Declining it also releases the scan, so the user has to compare again.

## Decision

### 1. Show the correct remainder

The client computes the remainder as `item_count` − 1 − listed entries, and uses `children_truncated` only if that is larger. A change of the folder's own properties doesn't affect its contents, so it is left out. `item_count` was correct in every case above except for excluded files. This needs no protocol change and also works with earlier engines. If nothing is listed, the row reads "303 items, not listed".

### 2. List a folder on request

A new method in protocol version 2:

`list_folder` `{index, side: "root1" | "root2", path?, offset?, limit?}` → `{entries, total}`

- It lists **one level**, in the engine's name order. `path` is relative to the item and defaults to the item itself. `limit` defaults to 1,000, with a maximum of 10,000, so that the first page can cover everything `scan` sent. `total` is the number of entries in that level.
- An entry has `name`, `type`, `size_bytes`, `item_count`, `mtime` and, if it changed, `status`. Empty members are left out, as for items.
- It combines the archive with the scan's changes, as `updateSizeRec` in [update.ml](../../src/update.ml) does for sizes. A changed folder is then listed completely.
- It reads the retained scan and not the disk. The result stays the same between pages, and archive locks are unchanged. Direction changes don't affect it.
- Without a scan it fails with `invalid_state`. An unknown index, side or path fails with `invalid_params`. During Sync it is refused like other requests.
- An earlier engine answers `unknown_method`. The desktop then keeps the correct remainder without a way to expand it.

The `children` of `scan` stay as they are, so small folders need no extra request and earlier desktops keep working.

In the review, the remainder row of each folder opens like a folder and loads the next page. Unlisted subfolders can be expanded. The first page replaces what `scan` sent, which can have gaps, but keeps what is known of its subfolders. In a folder to be deleted, entries that changed there are marked. For several pairs, the presenter selects the item's session first. Replies from an earlier comparison are dropped, as for other requests.

### 3. Ask once, before Sync starts

The desktop asks before it sends the first `sync`, once for all pairs, if the planned deletions cover at least 100 files and folders or the engine reported `dangerous_paths`.

> **Delete 6,356 files and folders?**
> E:\Photos\a (6,001)
> E:\Photos\b (304)
> E:\Photos\0c (51, changed there)
>
> They go to the Recycle Bin.
>
> **Review deletions** · **Cancel** · **Delete and sync**

- The largest folders come first, up to five, followed by the number of others. The last line follows the `discards` of the deletions and says so if anything is deleted permanently. If a folder was emptied, the message begins with that.
- **Review deletions** filters the list to deletions. Neither it nor **Cancel** discards the comparison.
- The setting is the existing **confirm big deletes**, with a new description. If it is off, nothing is asked.
- After the user accepts, the desktop sends `confirm_big_deletes: true`, so the engine doesn't ask again. The engine's own check stays for the command line and other clients.

### 4. Mention excluded files

When the user starts Sync, the desktop asks `count_excluded` how many excluded files and folders there are in the folders to be deleted. This walks them on disk, for at most two seconds in all. They count towards the 100, and the question says how many there are. If the time runs out it says "at least". Being cut short is no reason to ask by itself.

Below 100 the user isn't told. A question or a mark for every folder with a `Thumbs.db` in it would be ignored before long.

A method of its own takes many folders with one time limit. A flag on `list_folder`, as first proposed, would have needed a request for each. The walk doesn't use the engine's usual listing, because that removes old temporary files.

Sync still deletes such a folder. Refusing would let temporary files block routine deletions.

## Alternatives

- **Raise or remove the 5,000 limit.** Every Compare would pay for lists that are rarely read, and causes 3 and 4 would remain.
- **A budget per folder.** Better than a shared one, but large folders would still be cut off.
- **Return the whole tree in one reply.** Simpler for the client, but a folder can hold hundreds of thousands of entries.
- **Change what `children_truncated` counts.** Clients couldn't tell which meaning an engine uses.

## Order of work

| Step | Changes | Checks |
|---|---|---|
| 1. Correct remainder (done) | Presenter | The first three cases above in the [presenter tests](../../gui/tests/SyncPresenter_test.cpp), a renamed folder. Size and date filters are still to be checked |
| 2. Prompt (done) | Presenter, view, settings text | Several pairs, reversed directions, hidden deletions, both exits keep the review, `dangerous_paths` asks only once |
| 3. `list_folder` (done) | Engine, C++ client, presenter, [ADR-0005](0005-ipc-json-rpc-protocol.md) | [Live IPC tests](../../test/ipc_tests.ml): all pages together equal the files on disk for the first three cases, name order across pages, parked sessions, errors, an earlier engine |
| 4. Excluded files (done) | Engine, client | Case `d`, an excluded folder with contents, the time limit. A slow drive is still to be tried |

Steps 1 and 2 need no engine change and remove the misleading counts. They can ship first.

## Open questions

- Excluded files in a folder that is replaced by a file, or deleted inside a renamed folder, aren't counted. Should they be?
- Should replacing a folder with a file count as a deletion in the prompt? It removes as much, but the plan calls it an update.
- Search knows only the listed entries. **Overview** counts the others, but shows only listed subfolders. Should search ask the engine, or say that some folders aren't fully listed?

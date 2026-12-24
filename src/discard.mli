(* Unison file synchronizer: src/discard.mli *)

(* What becomes of files that synchronizing deletes or replaces: the Recycle
   Bin, a folder chosen by the user, or nothing. See ADR-0015. *)

type place = [ `Bin | `Folder | `Permanent ]

val enabled : unit -> bool

(* Largest item the Recycle Bin of this local root takes. None without a bin. *)
val binLimit : Fspath.t -> int64 option

(* Where an item of this size at [path] in the root goes. The review and the
   synchronization both ask this, so they agree. *)
val place : Fspath.t -> Path.t -> Uutil.Filesize.t -> place

(* Start counting for a new synchronization *)
val start : unit -> unit
val deletedPermanently : unit -> unit
(* In the Recycle Bin, in the folder, permanently deleted *)
val counts : unit -> int * int * int

type kept

(* Put it back at its place *)
val bringBack : kept -> Fspath.t -> unit

(* Move the item at the given place in the file system away. If this fails,
   it stays where it is. *)
val away : Fspath.t -> Path.local -> [ `Bin | `Folder ] -> Fspath.t -> kept

(* Move [target] away, then call the function that renames [source] to it. If
   that fails, bring the old one back. If the process ends in between, the
   next scan of this root finishes the replacement. *)
val replace :
  Fspath.t -> Path.local -> [ `Bin | `Folder ] ->
  source:Fspath.t -> target:Fspath.t -> (unit -> unit) -> unit

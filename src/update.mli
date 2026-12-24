(* Unison file synchronizer: src/update.mli *)
(* Copyright 1999-2020, Benjamin C. Pierce (see COPYING for details) *)

module State : sig
  type t
  val create : unit -> t
  val current : unit -> t
  val with_state : t -> (unit -> 'a) -> 'a
  val reset : t -> unit
end

module NameMap : sig
  include Map.S with type key = Name.t
  val m : 'a Umarshal.t -> 'a t Umarshal.t
  val findi : key -> 'a t -> key * 'a
  val mapii : (key -> 'a -> key * 'b) -> 'a t -> 'b t
  val validate : 'a t -> [`Ok | `Duplicate of key | `Invalid of key * key]
end

type archive =
    ArchiveDir of Props.t * archive NameMap.t
  | ArchiveFile of Props.t * Os.fullfingerprint * Fileinfo.stamp * Osx.ressStamp
  | ArchiveSymlink of Os.link
  | NoArchive

val marchive : archive Umarshal.t

(* Calculate a canonical name for the set of roots to be synchronized.  This
   will be used in constructing the archive name for each root. Note, all
   the roots in this canonical name will contain hostnames, even local
   roots, so the roots are re-sorted. *)
val storeRootsName : unit -> unit

(* Retrieve the actual names of the roots *)
val getRootsName : unit -> string

(* Called for the local roots with the locks held, before they are scanned *)
val beforeCollecting : (Fspath.t list -> unit) ref

(* Perform update detection. Optionally, takes as input the list of
   paths known not to be synchronized and a list of paths not to
   check. Returns structures describing dirty files/dirs (1 per path
   given in the -path preference). An option controls whether we
   would like to use the external filesystem monitoring process. *)
val findUpdates :
  ?wantWatcher:bool ->
  ?onRoot:(Fspath.t -> unit) ->
  (Path.t list * Path.t list) option ->
  ((Path.local * Common.updateItem * Props.t list) *
      (Path.local * Common.updateItem * Props.t list)) list

(* Non-ignored, non-root path visits across local replicas in this scan. *)
val entriesExamined : unit -> int

(* Take a tree of equal update contents and update the archive accordingly. *)
val markEqual :
  (Name.t * Name.t, Common.updateContent * Common.updateContent) Tree.t -> unit

(* Whether new files are matched with files that were moved, by file number.
   Set by [Moves]. *)
val detectMoves : (unit -> bool) ref
(* The fingerprint of a file at [path] in the archive, as a scan reports it
   for that file at a new path *)
val movedFingerprint :
  Path.local -> Props.t -> Os.fullfingerprint -> Os.fullfingerprint

val getSubArchiveLocal : Path.t -> archive
(* Get and update a part of an archive (the archive remains unchanged) *)
val updateArchive : Fspath.t -> Path.local -> Common.updateItem -> archive
val makeArchive : Common.updateItem -> archive
(* Replace a part of an archive by another archive *)
val replaceArchive : Common.root -> Path.t -> archive -> unit Lwt.t
val replaceArchiveLocal : Fspath.t -> Path.local -> archive -> unit
(* Update only some permissions *)
val updateProps :
  Fspath.t -> 'a Path.path -> Props.t option -> Common.updateItem -> unit

(* Check that no updates has taken place in a given place of the filesystem *)
(* Returns an archive mirroring the filesystem contents *)
val checkNoUpdates :
  ?fastCheck:bool -> Fspath.t -> Path.local -> Common.updateItem -> archive

(* Turn off fastcheck for the given file on the next sync. *)
val markPossiblyUpdated : Fspath.t -> Path.local -> unit

(* Checkpoints during reconciliation must keep the scan locks until the
   final commit or explicit close. Failed commits still release locks. *)
val commitUpdates : ?keepLocks:bool -> unit -> unit

(* In the user interface, it's helpful to know whether unison was started
   with no archives.  (Then we can display file status as 'unknown' rather
   than 'new', which seems friendlier for new users.)  This flag gets set
   false by the crash recovery code when it determines that no archives were
   present. *)
val foundArchives : unit -> bool

(* Unlock the archives, if they are locked. *)
val unlockArchives : unit -> unit Lwt.t

(* Record Windows directories at profile open, then revalidate both roots
   against the loaded archives before using a reviewed plan. *)
val checkReplicaRoots : ?opening:bool -> unit -> unit Lwt.t

(* Translate a global path for transfer using the archive. On Windows
   recheck parent directories before accessing the path. *)
val translatePath : Common.root -> Path.t -> Path.local Lwt.t
val translatePathLocal : Fspath.t -> Path.t -> Path.local

(* Are we checking fast, or carefully? *)
val useFastChecking : unit -> bool

(* Print the archive to the current formatter (see Format) *)
val showArchive: archive -> unit

(* Compute the size of an update *)
val archiveSize : archive -> int * Uutil.Filesize.t
val updateSize : Path.t -> Common.updateItem -> int * Uutil.Filesize.t

(* The same, given what the archive has at the path *)
val updateSizeFrom : archive -> Common.updateItem -> int * Uutil.Filesize.t

(* The size recorded in the archive before an update *)
val previousSize : Path.t -> Common.prevState -> int * Uutil.Filesize.t

(* Iterate on all files in an archive *)
val iterFiles :
  Fspath.t -> Path.local -> archive ->
  (Fspath.t -> Path.local -> Os.fullfingerprint -> unit) -> unit

(* (For breaking the dependency loop between update.ml and stasher.ml...) *)
val setStasherFun : (Fspath.t -> Path.local -> unit) -> unit

(* Conjoin the canonical name of the current host and the canonical
   presentation of the current fspath with the list of names/fspaths of
   all the roots and the current archive format *)
val archiveHash : Fspath.t -> string

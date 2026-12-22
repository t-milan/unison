(* Unison file synchronizer: src/fileinfo.mli *)
(* Copyright 1999-2020, Benjamin C. Pierce (see COPYING for details) *)

type typ = [`ABSENT | `FILE | `DIRECTORY | `SYMLINK]
val mtyp : typ Umarshal.t
val type2string : typ -> string

type ('a, 'b) info = private { typ : typ; inode : int; desc : 'a; osX : Osx.info }
     constraint 'a = _ Props.props
type t = (Props.t, [`WithRess]) info
type basic = (Props.basic, [`NoRess]) info
type bress = (Props.basic, [`WithRess]) info

val basic : bress -> basic

val m : t Umarshal.t
val mbasic : basic Umarshal.t

val getType : bool (* fromRoot *) -> Fspath.t -> Path.local -> typ
module Links : Session_state.S
val withLinkScan : Fspath.t -> (unit -> 'a) -> 'a
val withLinkScans : Fspath.t list -> (unit -> 'a) -> 'a
val checkWindowsParents : ?rootChecked:bool -> Fspath.t -> Path.local -> unit
val checkWindowsDirectoryCase : Fspath.t -> Path.local -> unit
val getBasic : bool (* fromRoot *) -> Fspath.t -> Path.local -> basic
val getBasicWithRess : bool (* fromRoot *) -> Fspath.t -> Path.local -> bress
val get : ?archProps:Props.t -> ?stats:Unix.LargeFile.stats ->
          bool (* fromRoot *) -> Fspath.t -> Path.local -> t
val getBasicFromStats : Fspath.t -> Path.local -> Unix.LargeFile.stats -> basic
val set : Fspath.t -> Path.local ->
          [`Set of Props.basic | `Copy of Path.local | `Update of Props.t] ->
          Props.x -> unit
(* Like [set], also returning the [lstat] result the properties were
   checked against *)
val setWithStats :
  Fspath.t -> Path.local ->
  [`Set of Props.basic | `Copy of Path.local | `Update of Props.t] ->
  Props.x -> Unix.LargeFile.stats

(* IF THIS CHANGES, MAKE SURE TO INCREMENT THE ARCHIVE VERSION NUMBER!       *)
type stamp =
  | InodeStamp of int         (* inode number, for Unix systems *)
  | NoStamp
  | RescanStamp               (* stamp indicating file should be rescanned
                                 (perhaps because previous transfer failed) *)

val mstamp : stamp Umarshal.t

val stamp : _ info -> stamp

val ressStamp : t -> Osx.ressStamp

(* Check whether a file is unchanged. With [observed], the metadata read
   through the handle that was hashed, a match needs no second look at the
   path. *)
val unchanged : ?observed:Fingerprint.observed -> Fspath.t -> Path.local -> t -> (t * bool * bool)

(****)

val init : bool -> unit
val allowSymlinks : [`True|`False|`Default] Prefs.t
val shouldIgnore : string (* error message *) -> bool
val ignoreInodeNumbers : bool Prefs.t

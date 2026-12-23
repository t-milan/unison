(* Unison file synchronizer: src/fpcache.mli *)
(* Copyright 1999-2020, Benjamin C. Pierce (see COPYING for details) *)

module State : sig
  type t
  val create : unit -> t
  val current : unit -> t
  val with_state : t -> (unit -> 'a) -> 'a
  val reset : t -> unit
end

(* Initialize the cache *)
val init : bool -> bool -> string -> unit

(* Close the cache file and clear the in-memory cache *)
val finish : unit -> unit

(* Only read ahead for new files with no cached or pseudo fingerprint. *)
val canPrefetch : Path.local -> bool

(* Get the fingerprint of a file, possibly from the cache *)
val fingerprint :
  ?newfile:bool ->
  ?known:Os.fullfingerprint -> ?observed:Fingerprint.observed ->
  bool -> Fspath.t -> Path.local -> Fileinfo.t -> Os.fullfingerprint option ->
  Props.t * Os.fullfingerprint * Fileinfo.stamp * Osx.ressStamp

(* Add an entry to the cache *)
val save :
  Path.local ->
  Props.t * Os.fullfingerprint * Fileinfo.stamp * Osx.ressStamp -> unit

(****)

val dataClearlyUnchanged :
  bool -> Path.local -> Fileinfo.t -> Props.t -> Fileinfo.stamp -> bool
val ressClearlyUnchanged :
  bool -> Fileinfo.t -> 'a Osx.ressInfo -> bool -> bool
(* Is that a file for which fast checking is disabled? *)
val excelFile : Path.local -> bool

(* Unison file synchronizer: src/fingerprint.mli *)
(* Copyright 1999-2020, Benjamin C. Pierce (see COPYING for details) *)

type t

val m : t Umarshal.t

(* Os.safeFingerprint should usually be used rather than these functions *)
val file : Fspath.t -> Path.local -> t

(* Metadata of the open file right after its last byte was read, with a time
   taken before that query. Only [Os.safeFingerprint] should rely on it. *)
type observed = { since : float; stats : Unix.LargeFile.stats }

(* [length] is the expected size. Reading stops there, so the caller must
   verify the size afterwards. Without it, nothing is observed. *)
val observed_file :
  ?length:int64 -> Fspath.t -> Path.local -> t * observed option

(* A single scan thread submits a bounded window of data reads, then
   consumes their results in order inside [with_pool]. As with [file],
   the caller must check for changes with [Os.safeFingerprint]. *)
type pool
val with_pool : (pool -> 'a) -> 'a
val submit :
  pool -> ?length:int64 -> Fspath.t -> Path.local -> unit -> t * observed option
val subfile : Fspath.t -> Int64.t -> Uutil.Filesize.t -> t
val of_blake3 : Blake3.t -> t
val to_raw_bytes : t -> string

val toString : t -> string

(* This dummy fingerprint is guaranteed small and distinct from all
   other fingerprints *)
val dummy : t

val hash : t -> int
val equal : t -> t -> bool

(* A pseudo-fingerprint has the same type as a real one (so it can
   be stored in the archive, etc.), but it is computed just from the
   size of the file, ignoring the contents *)
val pseudo : Path.local -> Uutil.Filesize.t -> t
val ispseudo : t -> bool

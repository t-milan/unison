(* Unison file synchronizer: src/lock.mli *)
(* Copyright 1999-2020, Benjamin C. Pierce (see COPYING for details) *)

(* Inter-process advisory locking backed by OS file locks (LockFileEx/flock). *)

val acquire : string -> bool
val release : string -> unit
val is_locked : string -> bool
val is_held_by_self : string -> bool

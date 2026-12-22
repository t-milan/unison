(* Unison file synchronizer: src/uutil.mli *)
(* Copyright 1999-2020, Benjamin C. Pierce (see COPYING for details) *)

(* This module collects a number of low-level, Unison-specific utility
   functions.  It is kept separate from the Util module so that that module
   can be re-used by other programs. *)

(* Identification *)
val myMajorVersion : string
val myVersion : string
val myName : string
val myNameAndVersion : string

(* Hashing *)
val hash2 : int -> int -> int
(* Hash function (OCaml 3.x version) *)
val hash : 'a -> int

module type FILESIZE = sig
  type t
  val m : t Umarshal.t
  val zero : t
  val dummy : t
  val add : t -> t -> t
  val sub : t -> t -> t
  val ofFloat : float -> t
  val toFloat : t -> float
  val toString : t -> string
  val ofInt : int -> t
  val ofInt64 : int64 -> t
  val toInt : t -> int
  val toInt64 : t -> int64
  val fromStats : Unix.LargeFile.stats -> t
  val hash : t -> int
  val percentageOfTotalSize : t -> t -> float
end

module Filesize : FILESIZE

(* The UI may (if it likes) supply a function to be used to show progress of 
   file transfers. *)
module File :
  sig
    type t
    val m : t Umarshal.t
    val ofLine : int -> t
    val toLine : t -> int
    val toString : t -> string
    val dummy : t
  end
module State : Session_state.S
val setProgressPrinter :
  (File.t -> Filesize.t ->  string -> unit) -> unit
val withProgressPrinter :
  (File.t -> Filesize.t -> string -> unit) -> (unit -> 'a) -> 'a
val showProgress : File.t -> Filesize.t -> string -> unit
(* One action can copy a whole directory. These report each file, link and
   directory inside it: its path as the copy starts, and that it finished. *)
val withEntryPrinter :
  (File.t -> [`Start of string | `Done] -> unit) -> (unit -> 'a) -> 'a
val showEntry : File.t -> [`Start of string | `Done] -> unit
val setUpdateStatusPrinter : (string -> unit) option -> unit
val withUpdateStatusPrinter : (string -> unit) option -> (unit -> 'a) -> 'a
val showUpdateStatus : string -> unit
val withStatusRoot : (unit -> unit) -> (unit -> 'a) -> 'a

(* Utility function to transfer bytes from one file descriptor to another
   until EOF *)
val readWrite :
     in_channel                 (* source *)
  -> out_channel                (* target *)
  -> (int -> unit)              (* progress notification *)
  -> unit

(* Utility function to transfer a given number of bytes from one file
   descriptor to another *)
val readWriteBounded :
     in_channel                 (* source *)
  -> out_channel                (* target *)
  -> Filesize.t
  -> (int -> unit)              (* progress notification *)
  -> unit

(* Escape shell parameters *)
val quotes : string -> string

(* Unison file synchronizer: src/blake3.mli *)
(* 256-bit BLAKE3 cryptographic hashing (ADR-0006). *)

type t = string

val digest_length : int

type state

val create : unit -> state
val update_string : state -> string -> int -> int -> unit
val update_bytes : state -> bytes -> int -> int -> unit
val update_int64 : state -> int64 -> unit
val finalize : state -> t

val string : string -> t
val substring : string -> int -> int -> t
val bytes : bytes -> t
val subbytes : bytes -> int -> int -> t

(* Hash [len] bytes from [ic], or until EOF if [len < 0].
   Raises [End_of_file] if [len >= 0] and fewer than [len] bytes remain. *)
val channel : in_channel -> int -> t

(* Hash [len] bytes directly from OS file descriptor [fd] (or until EOF if
   [len < 0]), releasing the OCaml runtime lock. *)
val fd : Unix.file_descr -> int64 -> t

val to_hex : t -> string
val output : out_channel -> t -> unit
val input : in_channel -> t

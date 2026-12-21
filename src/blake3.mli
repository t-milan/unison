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

(* Raised on Windows when a watched open/read makes no I/O progress for the
   configured stall timeout and CancelSynchronousIo interrupts it. *)
exception Io_timeout

(* Feed up to [max_len] bytes from [fd] into [state], releasing the OCaml
   runtime lock. Returns the number of bytes read (< max_len implies EOF). *)
val update_fd : state -> Unix.file_descr -> int64 -> int64

(* Open a file read-only with the Windows I/O stall watchdog (or standard
   Unix.openfile on non-Windows). *)
val open_readonly : string -> Unix.file_descr

(* Override the Windows I/O stall timeout in milliseconds (0 disables). *)
val set_io_timeout_ms : int -> unit

val to_hex : t -> string
val output : out_channel -> t -> unit
val input : in_channel -> t

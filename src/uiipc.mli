(* Unison file synchronizer: src/uiipc.mli *)
(* Line-delimited JSON-RPC control protocol over stdin/stdout (ADR-0005). *)

val protocol_version : int
val start : unit -> unit

(* Unison file synchronizer: src/uiipc.mli *)
(* Line-delimited JSON-RPC control protocol over stdin/stdout (ADR-0005). *)

val protocol_version : int
val start : unit -> unit

(* Parts of a scan result, for benchmarks. [equal_items_json] needs an open
   session and returns a sample, the total count and the total bytes. The
   items are already encoded. *)
val items_and_summary_json : ?only:int list -> Common.reconItem array -> Json.t * Json.t
val equal_items_json : Common.reconItem array -> Json.t * int * int64

(* Only an explicitly paired comparison may suspend a traversal for file
   I/O. The traversal, progress and exception handlers stay on the caller.
   Each scope is constructed once and installed on every resume. *)
val independent : int option -> int option -> bool
val run :
  scope:('root -> (unit -> unit) -> unit) ->
  ('root -> 'a) -> 'root -> 'root -> 'a * 'a

(* The reader runs on a worker when paired. It must use only its own
   file handle and call the supplied checkpoint between chunks. *)
val read : progress:(unit -> unit) -> ((unit -> unit) -> string) -> string

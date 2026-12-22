(* Unison file synchronizer: src/json.mli *)
(* Minimal, strict, zero-dependency RFC 8259 JSON codec for IPC. *)

type t =
  | Null
  | Bool of bool
  | Int of int64
  | Float of float
  | String of string
  | Array of t list
  | Object of (string * t) list
  | Encoded of string
      (* Valid JSON text, written as it is. Lets a large result be encoded
         piece by piece. [of_string] never returns it. *)

exception Parse_error of string

val to_string : t -> string
val of_string : string -> t

(* An array of [f i x], encoded one element at a time so that only the text
   of earlier elements stays in memory *)
val encoded_array : (int -> 'a -> t) -> 'a array -> t

(* Helpers for constructing JSON values *)
val int : int -> t
val int64 : int64 -> t
val float : float -> t
val string : string -> t
val bool : bool -> t
val opt : ('a -> t) -> 'a option -> t

(* Helpers for reading JSON objects *)
val member : string -> t -> t option
val as_object : t -> (string * t) list option
val as_string : t -> string option
val as_int : t -> int option
val as_int64 : t -> int64 option
val as_bool : t -> bool option
val as_list : t -> t list option

(* Unison file synchronizer: src/blake3.ml *)
(* 256-bit BLAKE3 cryptographic hashing (ADR-0006). *)

type t = string

let digest_length = 32

type state

external create : unit -> state = "unison_blake3_create"
external update_string : state -> string -> int -> int -> unit = "unison_blake3_update"
external update_bytes : state -> bytes -> int -> int -> unit = "unison_blake3_update"
external update_int64 : state -> int64 -> unit = "unison_blake3_update_int64"
external finalize : state -> t = "unison_blake3_finalize"

external substring : string -> int -> int -> t = "unison_blake3_hash"
external subbytes : bytes -> int -> int -> t = "unison_blake3_hash"
exception Io_timeout
let () = Callback.register_exception "unison_blake3_io_timeout" Io_timeout

external fd : Unix.file_descr -> int64 -> t = "unison_blake3_fd"
external update_fd : state -> Unix.file_descr -> int64 -> int64 = "unison_blake3_update_fd"
external win_open_readonly : string -> Unix.file_descr = "unison_blake3_open_readonly"
external set_io_timeout_ms : int -> unit = "unison_blake3_set_io_timeout_ms"

let open_readonly path =
  if Sys.win32 then win_open_readonly path
  else Unix.openfile path [Unix.O_RDONLY] 0

let string s = substring s 0 (String.length s)
let bytes b = subbytes b 0 (Bytes.length b)

let channel_buf_size = 65536
let channel ic len =
  let st = create () in
  let buf = Bytes.create channel_buf_size in
  if len < 0 then begin
    let rec loop () =
      let n = Stdlib.input ic buf 0 channel_buf_size in
      if n > 0 then begin
        update_bytes st buf 0 n;
        loop ()
      end
    in
    loop ();
    finalize st
  end else begin
    let rec loop rem =
      if rem > 0 then begin
        let want = min channel_buf_size rem in
        let n = Stdlib.input ic buf 0 want in
        if n = 0 then raise End_of_file;
        update_bytes st buf 0 n;
        loop (rem - n)
      end
    in
    loop len;
    finalize st
  end

let hex_char n =
  Char.chr (if n < 10 then Char.code '0' + n else Char.code 'a' + (n - 10))

let to_hex d =
  let len = String.length d in
  let out = Bytes.create (len * 2) in
  for i = 0 to len - 1 do
    let v = Char.code (String.unsafe_get d i) in
    Bytes.unsafe_set out (2 * i) (hex_char (v lsr 4));
    Bytes.unsafe_set out (2 * i + 1) (hex_char (v land 0x0f))
  done;
  Bytes.unsafe_to_string out

let output oc d =
  if String.length d <> digest_length then
    invalid_arg "Blake3.output: invalid digest length";
  output_string oc d

let input ic =
  really_input_string ic digest_length

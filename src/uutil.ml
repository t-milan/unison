(* Unison file synchronizer: src/uutil.ml *)
(* Copyright 1999-2020, Benjamin C. Pierce

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
*)


(*****************************************************************************)
(*                      Unison name and version                              *)
(*****************************************************************************)

let myName = ProjectInfo.myName

let myVersion = ProjectInfo.myVersion ^ " (ocaml " ^ Sys.ocaml_version ^ ")"

let myMajorVersion = ProjectInfo.myMajorVersion

let myNameAndVersion = myName ^ " " ^ myVersion

(*****************************************************************************)
(*                             HASHING                                       *)
(*****************************************************************************)

let hash2 x y = (17 * x + 257 * y) land 0x3FFFFFFF

let hash x = Hashtbl.seeded_hash_param 10 100 0 x

(*****************************************************************************)
(*                             File sizes                                    *)
(*****************************************************************************)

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

module Filesize : FILESIZE = struct
  type t = int64
  let m = Umarshal.int64
  let zero = 0L
  let dummy = -1L
  let add = Int64.add
  let sub = Int64.sub
  let ofFloat = Int64.of_float
  let toFloat = Int64.to_float
  let toString = Int64.to_string
  let ofInt x = Int64.of_int x
  let ofInt64 x = x
  let toInt x = Int64.to_int x
  let toInt64 x = x
  let fromStats st = st.Unix.LargeFile.st_size
  let hash x =
    hash2 (Int64.to_int x) (Int64.to_int (Int64.shift_right_logical x 31))
  let percentageOfTotalSize current total =
    let total = toFloat total in
    if total = 0. then 100.0 else
    toFloat current *. 100.0 /. total
end

(*****************************************************************************)
(*                       File transfer progress display                      *)
(*****************************************************************************)

module File =
  struct
    type t = int
    let m = Umarshal.int
    let dummy = -1
    let ofLine l = l
    let toLine l = assert (l <> dummy); l
    let toString l = if l=dummy then "<dummy>" else string_of_int l
  end

type printers = {
  mutable progress : File.t -> Filesize.t -> string -> unit;
  mutable status : (string -> unit) option;
  mutable entry : File.t -> [`Start of string | `Done] -> unit;
}

module State = Session_state.Make (struct
  type t = printers
  let ignore_progress _ _ _ = ()
  let ignore_entry _ _ = ()
  let create () = { progress = ignore_progress; status = None; entry = ignore_entry }
  let reset st =
    st.progress <- ignore_progress; st.status <- None; st.entry <- ignore_entry
end)

let setProgressPrinter p = (State.current ()).progress <- p
let withProgressPrinter p f =
  let st = State.current () in
  let previous = st.progress in
  st.progress <- p;
  Fun.protect ~finally:(fun () -> st.progress <- previous) f

let showProgress i bytes ch =
  if i <> File.dummy then (State.current ()).progress i bytes ch

let withEntryPrinter p f =
  let st = State.current () in
  let previous = st.entry in
  st.entry <- p;
  Fun.protect ~finally:(fun () -> st.entry <- previous) f

let showEntry i ev =
  if i <> File.dummy then (State.current ()).entry i ev

let setUpdateStatusPrinter p = (State.current ()).status <- p
let withUpdateStatusPrinter p f =
  let st = State.current () in
  let previous = st.status in
  st.status <- p;
  Fun.protect ~finally:(fun () -> st.status <- previous) f

let showUpdateStatus path =
  match (State.current ()).status with
    Some f -> f path
  | None   -> Trace.statusDetail path

let withStatusRoot select f =
  match (State.current ()).status with
  | None -> f ()
  | Some report ->
      withUpdateStatusPrinter (Some (fun path -> select (); report path)) f

(*****************************************************************************)
(*               Copy bytes from one file_desc to another                    *)
(*****************************************************************************)

let bufsize = 65536
let bufsizeFS = Filesize.ofInt bufsize
let copy_buffer = Domain.DLS.new_key (fun () -> Bytes.create bufsize)

let readWrite source target notify =
  let buf = Domain.DLS.get copy_buffer in
  let len = ref 0 in
  let rec read () =
    let n = input source buf 0 bufsize in
    if n > 0 then begin
      output target buf 0 n;
      len := !len + n;
      if !len > 100 * 1024 then begin
        notify !len;
        len := 0
      end;
      read ()
    end else if !len > 0 then
      notify !len
  in
  Util.convertUnixErrorsToTransient "readWrite" read

let readWriteBounded source target len notify =
  let buf = Domain.DLS.get copy_buffer in
  let l = ref 0 in
  let rec read len =
    if len > Filesize.zero then begin
      let n =
        input source buf 0
          (if len > bufsizeFS then bufsize else Filesize.toInt len)
      in
      if n > 0 then begin
        let _ = output target buf 0 n in
        l := !l + n;
        if !l >= 100 * 1024 then begin
          notify !l;
          l := 0
        end;
        read (Filesize.sub len (Filesize.ofInt n))
      end else if !l > 0 then
        notify !l
    end else if !l > 0 then
      notify !l
  in
  Util.convertUnixErrorsToTransient "readWriteBounded" (fun () -> read len)

(*****************************************************************************)
(*                      ESCAPING SHELL PARAMETERS                            *)
(*****************************************************************************)

(* Using single quotes is simpler under Unix but they are not accepted
   by the Windows shell.  Double quotes without further quoting is
   sufficient with Windows as filenames are not allowed to contain
   double quotes. *)
let quotes s =
  if Sys.win32 then begin
    let len = String.length s in
    let buf = Buffer.create (len + 4) in
    Buffer.add_char buf '"';
    let bs = ref 0 in
    for i = 0 to len - 1 do
      match s.[i] with
      | '\\' ->
          incr bs;
          Buffer.add_char buf '\\'
      | '"' ->
          for _ = 1 to !bs do Buffer.add_char buf '\\' done;
          bs := 0;
          Buffer.add_string buf "\\\""
      | '\r' | '\n' ->
          bs := 0
      | c ->
          bs := 0;
          Buffer.add_char buf c
    done;
    for _ = 1 to !bs do Buffer.add_char buf '\\' done;
    Buffer.add_char buf '"';
    Buffer.contents buf
  end else
    "'" ^ Util.replacesubstring s "'" "'\\''" ^ "'"

(* Unison file synchronizer: src/fingerprint.ml *)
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

(* NOTE: IF YOU CHANGE TYPE "FINGERPRINT", THE ARCHIVE FORMAT CHANGES;       *)
(* INCREMENT "UPDATE.ARCHIVEFORMAT"                                          *)
type t = string

let m = Umarshal.string

let of_blake3 (d : Blake3.t) : t = d
let to_raw_bytes (fp : t) : string = fp

let pseudo_prefix = "LEN"

let pseudo path len = pseudo_prefix ^ (Uutil.Filesize.toString len) ^ "@" ^
                      (Blake3.string (Path.toString path))

(* Real BLAKE3 fingerprints are always 32 bytes; pseudo fingerprints start with
   "LEN" and are always > 32 bytes ("LEN<len>@<32-byte-blake3>"). Checking length
   prevents the 1-in-2^24 false positive when a real digest begins with "LEN". *)
let ispseudo f = String.length f <> Blake3.digest_length && Util.startswith f pseudo_prefix

(* Assumes that (fspath, path) is a file and gives its ``digest '', that is  *)
(* a short string of cryptographic quality representing it.                  *)
let file fspath path =
  let f = Fspath.concat fspath path in
  Util.convertUnixErrorsToTransient
    ("digesting " ^ Fspath.toPrintString f)
    (fun () ->
       let fd = Fs.openfile f [Unix.O_RDONLY] 0 in
       Fun.protect
         ~finally:(fun () -> try Unix.close fd with Unix.Unix_error _ -> ())
         (fun () -> Blake3.fd fd (-1L)))

let maxLength = Uutil.Filesize.ofInt max_int
let subfile path offset len =
  if len > maxLength then
    raise (Util.Transient
             (Format.sprintf "File '%s' too big for fingerprinting"
                (Fspath.toPrintString path)));
  Util.convertUnixErrorsToTransient
    "digesting subfile"
    (fun () ->
       (* On Windows, Unix.LargeFile.lseek can position this descriptor
          beyond EOF even for offset zero. Use the same channel seek as
          the transfer code. No buffered reads precede the direct hash. *)
       let ch = Fs.open_in_bin path in
       Fun.protect
         ~finally:(fun () -> close_in_noerr ch)
         (fun () ->
           if offset <> 0L then LargeFile.seek_in ch offset;
           try Blake3.fd (Unix.descr_of_in_channel ch) (Uutil.Filesize.toInt64 len)
           with End_of_file ->
             raise (Util.Transient
                      (Format.sprintf
                         "Error in digesting subfile '%s': truncated file"
                         (Fspath.toPrintString path)))))

let int2hexa quartet =
  if quartet < 10 then
    (char_of_int ((int_of_char '0') + quartet))
  else char_of_int ((int_of_char 'a') + quartet - 10)

let hexaCode theChar =
  let intCode = int_of_char theChar in
  let first = intCode / 16 in
  let second = intCode mod 16 in
  (int2hexa first, int2hexa second)

let toString md5 =
  if ispseudo md5 then md5 else begin
    let length = String.length md5 in
    let string = Bytes.create (length * 2) in
    for i=0 to (length - 1) do
      let c1, c2 =  hexaCode (md5.[i]) in
      Bytes.set string (2*i) c1;
      Bytes.set string (2*i + 1) c2;
    done;
    Bytes.to_string string
  end

let dummy = ""

let hash d =
  let l = String.length d in
  if l = 0 then
    1234577
  else begin
    assert (l >= 3);
    Char.code (String.unsafe_get d 0) +
    (Char.code (String.unsafe_get d 1) lsl 8) +
    (Char.code (String.unsafe_get d 2) lsl 16)
  end

let equal (d : string) d' = d = d'

(* Unison file synchronizer: src/features.ml *)
(* Copyright 2021, Tõivo Leedjärv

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

type id = string

type t = { slot : int;
           arcFormatChange : bool;
           validator : (id list -> bool -> string option) option }

let allFeatures = Hashtbl.create 8
let allNames = ref []

let all () = !allNames

let mem = List.mem

let empty = []

(* Registration is shared. Only the result of negotiation varies by
   session. Keep the per-file feature checks constant time. *)
module State = Session_state.Make (struct
  type t = bool array ref
  let create () = ref [||]
  let reset flags = flags := [||]
end)

let enabled feature =
  let flags = !(State.current ()) in
  feature.slot >= 0 && feature.slot < Array.length flags && flags.(feature.slot)

let changingArchiveFormat () =
  let enabledArch name t accu =
    if enabled t && t.arcFormatChange then name :: accu else accu
  in
  Hashtbl.fold enabledArch allFeatures []

let inter a b = List.filter (fun name -> mem name a) b

let getEnabled () =
  Hashtbl.fold (fun name t accu -> if enabled t then name :: accu else accu) allFeatures []

let setEnabled features =
  let flags = Array.make (Hashtbl.length allFeatures) false in
  Hashtbl.iter (fun name t -> flags.(t.slot) <- mem name features) allFeatures;
  State.current () := flags

let resetEnabled () = State.reset (State.current ())

(***************)

let validate features =
  let aux name t =
    let failed = match t.validator with
      | Some fn -> fn features (mem name features)
      | None -> None
    in
    match failed with
    | None -> ()
    | Some e ->
        raise (Util.Fatal
          ("Client and server are incompatible. Setting up feature \""
           ^ name ^ "\" failed with error\n\"" ^ e ^ "\".\n\n"
           ^ "It may be possible to rectify this by changing the user "
           ^ "preferences.\nUltimately, it may require upgrading either "
           ^ "the server or the client."))
  in
  Hashtbl.iter aux allFeatures

let validateEnabled () = validate (getEnabled ())

(***************)

let dummy = { slot = -1; arcFormatChange = false; validator = None }

let register name ?(arcFormatChange = false) validatefn =
  if Hashtbl.mem allFeatures name then
    raise (Util.Fatal ("Feature " ^ name ^ " registered twice"));
  let v = { slot = Hashtbl.length allFeatures; arcFormatChange; validator = validatefn } in
  Hashtbl.add allFeatures name v;
  allNames := name :: !allNames;
  v


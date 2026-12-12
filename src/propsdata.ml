(* Unison file synchronizer: src/propsdata.ml *)
(* Copyright 2020-2022, Tõivo Leedjärv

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


module type S = sig
  val get : [< `All | `New | `Kept] -> (string * string) list
  val set : (string * string) list -> unit
  val merge : (string * string) list -> unit
  val clear : [`Kept] -> unit
end


module KVStore (V : sig val initSize : int end) = struct

(* Key-value store with a relatively low number of entries (in the tens
   or hundreds, or at most in low thousands).

   This is not a generic key-value store; this is specifically intended
   for use by [Props.Data].

   Several simple implementations are possible (for example, a Map or an
   association list). There seems to be very little difference in terms
   of performance. Hashtbl has been chosen as it may have a slight scaling
   advantage. In practice, there probably are no tangile differences
   between these simple implementations in most scenarios. *)
type store = (string, string) Hashtbl.t
type stores = { main : store; fresh : store; kept : store }

module State = Session_state.Make (struct
  type t = stores
  let create () =
    let table () = Hashtbl.create V.initSize in
    { main = table (); fresh = table (); kept = table () }
  let reset st =
    Hashtbl.reset st.main;
    Hashtbl.reset st.fresh;
    Hashtbl.reset st.kept
end)

let getStore = function
  | `All -> (State.current ()).main
  | `New -> (State.current ()).fresh
  | `Kept -> (State.current ()).kept

let exists key = Hashtbl.mem (getStore `All) key

let find_opt key = Hashtbl.find_opt (getStore `All) key

let associate key value = Hashtbl.add (getStore `All) key value

let associateNew key value =
  associate key value;
  Hashtbl.add (getStore `New) key value

let add key value =
  if not (exists key) then associateNew key value

let find key =
  match find_opt key with
  | Some v -> v
  | None -> assert false (* Indicates a bug *)

let get kind =
  Hashtbl.fold (fun key value acc -> (key, value) :: acc) (getStore kind) []

let set d =
  Hashtbl.clear (getStore `All);
  Hashtbl.clear (getStore `New);
  List.iter (fun (key, value) -> associate key value) d

let associate_cmp key value =
  match find_opt key with
  | None -> associate key value
  | Some v when v = value -> ()
  | Some v ->
      raise (Util.Fatal ("Internal integrity error (propsdata). Key " ^ key
        ^ " returns different results:\n  (existing) " ^ v
        ^ "\nand\n  (new) " ^ value ^ "\n"))

let merge d =
  List.iter (fun (key, value) -> associate_cmp key value) d

let clear kind =
  Hashtbl.clear (getStore kind)

let keep key =
  let kept = getStore `Kept in
  if not (Hashtbl.mem kept key) then Hashtbl.add kept key (find key)

end (* module KVStore *)


(* ------------------------------------------------------------------------- *)
(*                       Extended attributes (xattr)                         *)
(* ------------------------------------------------------------------------- *)

module Xattr = struct
  include KVStore (struct let initSize = 200 end)

  let length () = Hashtbl.length (getStore `All)
end


(* ------------------------------------------------------------------------- *)
(*                                  ACL                                      *)
(* ------------------------------------------------------------------------- *)

module ACL = KVStore (struct let initSize = 25 end)

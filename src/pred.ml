(* Unison file synchronizer: src/pred.ml *)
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


let debug = Util.debug "pred"

(********************************************************************)
(*                              TYPES                               *)
(********************************************************************)

type compiled_cache =
  { mutable last_pref : string list;
    mutable last_def : string list;
    mutable last_mode : Case.mode;
    mutable compiled: Re.re;
    mutable associated_strings : (Re.re * string) list;
  }

type t =
  { id : int;
    pref: string list Prefs.t;
    name: string;                  (* XXX better to get it from Prefs! *)
    mutable default: string list;
  }

let next_pred_id = Atomic.make 0

let cache_key : (int, compiled_cache) Hashtbl.t Domain.DLS.key =
  Domain.DLS.new_key (fun () -> Hashtbl.create 16)

let get_cache p =
  let tbl = Domain.DLS.get cache_key in
  match Hashtbl.find_opt tbl p.id with
  | Some c -> c
  | None ->
      let c =
        { last_pref = [];
          last_def = [];
          last_mode = (Case.ops())#mode;
          compiled = Re.compile Re.empty;
          associated_strings = [] }
      in
      Hashtbl.add tbl p.id c;
      c

let error_msg s =
   Printf.sprintf "bad pattern: %s\n\
    A pattern must be introduced by one of the following keywords:\n\
 \032   Name, Path, BelowPath or Regex." s

(* [select str [(p1, f1), ..., (pN, fN)] fO]: (roughly) *)
(* match str with                                       *)
(*  p1 p' -> f1 p'                                      *)
(*  ...		       	       	       	       	       	*)
(*  pN p' -> fN p'   					*)
(*  otherwise -> fO str	       	       	       	        *)
let rec select str l f =
  match l with
    [] -> f str
  | (pref, g)::r ->
      if Util.startswith str pref then
        let l = String.length pref in
        let s =
          Util.trimWhitespace (String.sub str l (String.length str - l)) in
        g ((Case.ops())#normalizePattern s)
      else
        select str r f

let mapSeparator = "->"

(* Guard against ocaml-re's Glob.explode trailing-backslash String.sub bug *)
let has_trailing_unescaped_backslash s =
  let rec count i acc =
    if i >= 0 && s.[i] = '\\' then count (i - 1) (acc + 1) else acc
  in
  count (String.length s - 1) 0 mod 2 = 1

let globx str =
  if has_trailing_unescaped_backslash str then raise Re.Glob.Parse_error;
  Re.Glob.glob ~anchored:false ~pathname:true ~period:true
    ~expand_braces:true ~double_asterisk:false str

(* Compile a pattern (in string form) to a regular expression *)
let compile_pattern clause =
  let (p,v) =
    let sep = " "^mapSeparator^" " in
      (* Surround by spaces to make it less likely to appear in a pathspec *)
    match Util.splitAtString ~reverse:true (" "^clause^" ") sep with
        (* Actually find "(^| )mapSep( |$)" (by surrounding [clause] by spaces
           possibly removed by previous trimming) to detect an empty pattern
           and/or an empty string *)
      ("", _)     -> raise (Prefs.IllegalValue "Empty pattern")
    | (p, None)   -> (p, None)
    | (p, Some v) -> (p, Some (Util.trimWhitespace v)) in
  let compiled =
    begin try
      select (String.sub p 1 ((String.length p)-1)) (* Remove prepended space *)
        [("Name ", fun str ->
            Re.seq [Re.opt (Re.seq [Re.rep Re.any; Re.char '/']); globx str]);
         ("Path ", fun str ->
            if str<>"" && str.[0] = '/' then
              raise (Prefs.IllegalValue
                       ("Malformed pattern: "
                        ^ "\"" ^ p ^ "\"\n"
                        ^ "'Path' patterns may not begin with a slash; "
                        ^ "only relative paths are allowed."));
            globx str);
         ("BelowPath ", fun str ->
            if str<>"" && str.[0] = '/' then
              raise (Prefs.IllegalValue
                       ("Malformed pattern: "
                        ^ "\"" ^ p ^ "\"\n"
                        ^ "'BelowPath' patterns may not begin with a slash; "
                        ^ "only relative paths are allowed."));
            Re.seq [globx str; Re.opt (Re.seq [Re.char '/'; Re.rep Re.any])]);
         ("Regex ", Re.Posix.re ~opts:[`NoSub])]
        (fun _ -> raise (Prefs.IllegalValue (error_msg p)))
    with
      Re.Posix.Parse_error | Re.Posix.Not_supported | Re.Glob.Parse_error ->
        raise (Prefs.IllegalValue ("Malformed pattern \"" ^ p ^ "\"."))
    end in
  (compiled, v)

let create name ~category ?(local=false) ?send ?(initial = []) fulldoc =
  let pref =
    Prefs.create name ~category ~local ?send initial
      ("add a pattern to the " ^ name ^ " list")
      fulldoc
      (fun oldList string ->
         ignore (compile_pattern string); (* Check well-formedness *)
        string :: oldList)
      (fun l -> l) Umarshal.(list string) in
  { id = Atomic.fetch_and_add next_pred_id 1;
    pref = pref;
    name = name;
    default = [] }

let addDefaultPatterns p pats =
  p.default <- List.append pats p.default

let alias p n = Prefs.alias p.pref n

let recompile mode p c =
  let pref = Prefs.read p.pref in
  let compiledList = List.map compile_pattern (List.append p.default pref) in
  let compiled = Re.alt (List.map fst compiledList) in
  let handleCase re =
    let re = if (Case.ops())#caseInsensitiveMatch then Re.no_case re else re in
    Re.compile (Re.whole_string re)
  in
  let strings = List.filter_map
                  (fun (re,vo) ->
                     match vo with
                       None -> None
                     | Some v -> Some (handleCase re,v))
                  compiledList in
  c.compiled <- handleCase compiled;
  c.associated_strings <- strings;
  c.last_pref <- pref;
  c.last_def <- p.default;
  c.last_mode <- mode

let recompile_if_needed p =
  let c = get_cache p in
  let mode = (Case.ops())#mode in
  if
    c.last_mode <> mode ||
    c.last_pref != Prefs.read p.pref ||
    c.last_def != p.default
  then
    recompile mode p c;
  c

(********************************************************************)
(*                         IMPORT / EXPORT                          *)
(********************************************************************)

let intern p regexpStringList = Prefs.set p.pref regexpStringList

let extern p = Prefs.read p.pref

let extern_associated_strings p =
  let c = recompile_if_needed p in
  List.map snd c.associated_strings

(********************************************************************)
(*                             TESTING                              *)
(********************************************************************)

let test p s =
  if p.default = [] && Prefs.read p.pref = [] then
    false
  else begin
    let c = recompile_if_needed p in
    let res = Re.execp c.compiled ((Case.ops())#normalizeMatchedString s) in
    debug (fun() -> Util.msg "%s '%s' = %b\n" p.name s res);
    res
  end

let assoc p s =
  if p.default = [] && Prefs.read p.pref = [] then
    raise Not_found
  else begin
    let c = recompile_if_needed p in
    match c.associated_strings with
    | [] -> raise Not_found
    | assoc_list ->
        let s = (Case.ops())#normalizeMatchedString s in
        snd (List.find (fun (re,_) -> Re.execp re s) assoc_list)
  end

let assoc_all p s =
  if p.default = [] && Prefs.read p.pref = [] then
    []
  else begin
    let c = recompile_if_needed p in
    match c.associated_strings with
    | [] -> []
    | assoc_list ->
        let s = (Case.ops())#normalizeMatchedString s in
        List.map snd
          (List.filter (fun (re,_) -> Re.execp re s) assoc_list)
  end

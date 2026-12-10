(* Unison file synchronizer: src/ubase/prefs.ml *)
(* $I3: Copyright 1999-2002 (see COPYING for details) $ *)

let debug = Util.debug "prefs"

type 'a t =
  { id : int;
    defaultValue : 'a;
    mutable names : string list }

type 'a pref = 'a t

let next_pref_id = Atomic.make 0

let unset_sentinel : Obj.t = Obj.repr (ref ())

module Config = struct
  type pref_store =
    { mutable values : Obj.t array;
      mutable set_in_profile : bool array;
      mutable profile_name : string option;
      mutable profile_files : (string * Unix.LargeFile.stats) list }

  type t = pref_store

  let create () =
    let cap = max 128 (Atomic.get next_pref_id) in
    { values = Array.make cap unset_sentinel;
      set_in_profile = Array.make cap false;
      profile_name = None;
      profile_files = [] }

  let clone cfg =
    { values = Array.copy cfg.values;
      set_in_profile = Array.copy cfg.set_in_profile;
      profile_name = cfg.profile_name;
      profile_files = cfg.profile_files }

  let ensure_cap cfg id =
    let len = Array.length cfg.values in
    if id >= len then begin
      let new_len = max (id + 1) (len * 2) in
      let vals = Array.make new_len unset_sentinel in
      let flags = Array.make new_len false in
      Array.blit cfg.values 0 vals 0 len;
      Array.blit cfg.set_in_profile 0 flags 0 len;
      cfg.values <- vals;
      cfg.set_in_profile <- flags
    end

  let current_key : t Domain.DLS.key =
    Domain.DLS.new_key ~split_from_parent:clone create

  let current () = Domain.DLS.get current_key

  let get cfg (p : 'a pref) : 'a =
    if p.id < Array.length cfg.values then
      let v = Array.unsafe_get cfg.values p.id in
      if v != unset_sentinel then Obj.obj v else p.defaultValue
    else
      p.defaultValue

  let set cfg (p : 'a pref) (v : 'a) =
    ensure_cap cfg p.id;
    Array.unsafe_set cfg.values p.id (Obj.repr v);
    Array.unsafe_set cfg.set_in_profile p.id true

  let set_without_profile_flag cfg (p : 'a pref) (v : 'a) =
    ensure_cap cfg p.id;
    Array.unsafe_set cfg.values p.id (Obj.repr v)

  let override_default cfg (p : 'a pref) (v : 'a) =
    ensure_cap cfg p.id;
    if not (Array.unsafe_get cfg.set_in_profile p.id) then
      Array.unsafe_set cfg.values p.id (Obj.repr v)

  let reset cfg =
    Array.fill cfg.values 0 (Array.length cfg.values) unset_sentinel;
    Array.fill cfg.set_in_profile 0 (Array.length cfg.set_in_profile) false;
    cfg.profile_files <- []

  let with_config cfg f =
    let prev = Domain.DLS.get current_key in
    Domain.DLS.set current_key cfg;
    Fun.protect ~finally:(fun () -> Domain.DLS.set current_key prev) f
end

let read p = Config.get (Config.current ()) p

let set p v = Config.set (Config.current ()) p v

let overrideDefault p v = Config.override_default (Config.current ()) p v

let name p = p.names

let readDefault p = p.defaultValue

let rawPref default name =
  let id = Atomic.fetch_and_add next_pref_id 1 in
  { id; defaultValue = default; names = [name] }

(* ------------------------------------------------------------------------- *)

let getProfileName () = (Config.current ()).Config.profile_name
let setProfileName name = (Config.current ()).Config.profile_name <- name

let profilePathname ?(add_ext=true) n =
  let f = Util.fileInUnisonDir n in
  if (not add_ext) || System.file_exists f then f
  else Util.fileInUnisonDir (n ^ ".prf")

let thePrefsFile () =
  match getProfileName () with
    None -> raise (Util.Transient("No preference file has been specified"))
  | Some(n) -> profilePathname n

let profileUnchanged () =
  List.for_all
    (fun (path, info) ->
       try
         let newInfo = System.stat path in
         newInfo.Unix.LargeFile.st_kind = Unix.S_REG &&
         info.Unix.LargeFile.st_mtime = newInfo.Unix.LargeFile.st_mtime &&
         info.Unix.LargeFile.st_size = newInfo.Unix.LargeFile.st_size
       with Unix.Unix_error _ ->
         false)
    (Config.current ()).Config.profile_files

(* ------------------------------------------------------------------------- *)

(* When preferences change, we need to dump them out to the file we loaded   *)
(* them from.  This is accomplished by associating each preference with a    *)
(* printing function.                                                        *)

let printers = ref ([] : (string * (unit -> string list)) list)

let addprinter name f = printers := (name, f) :: !printers

(* ---------------------------------------------------------------------- *)

let resetToDefaults () =
  Config.reset (Config.current ())

(* ------------------------------------------------------------------------- *)

(* When the server starts up, we need to ship it the current state of all    *)
(* the preference settings.  This is accomplished by dumping them on the     *)
(* client side and loading on the server side; as each preference is         *)
(* created, a dumper (marshaler) and a loader (parser) are added to the list *)
(* kept here...                                                              *)

type dumpedPrefs = (string * bool * string) list

let mdumpedPrefs = Umarshal.(list (prod3 string bool string id id))

let dumpers = ref ([] : (string * bool * (unit->bool) * (int->string)) list)
let loaders = ref (Util.StringMap.empty : (int->string->unit) Util.StringMap.t)
let ignored = ref []

let adddumper name optional send f =
  dumpers := (name,optional,send,f) :: !dumpers

let addloader name f =
  loaders := Util.StringMap.add name f !loaders

let addignored name =
  ignored := name :: !ignored

let dump rpcVer =
  List.filter (fun (_, _, sf, _) -> sf ()) !dumpers
  |> List.map (fun (name, opt, _, f) -> (name, opt, f rpcVer))

let load d rpcVer =
  List.iter
    (fun (name, opt, dumpedval) ->
       match
         try Some (Util.StringMap.find name !loaders) with Not_found -> None
       with
         Some loaderfn ->
           loaderfn rpcVer dumpedval
       | None ->
           if not opt && not (List.mem name !ignored) then
             raise (Util.Fatal
                      ("Preference "^name^" not found: \
                        inconsistent Unison versions??")))
    d

(* For debugging *)
let dumpPrefsToStderr() =
  Printf.eprintf "Preferences:\n";
  List.iter
    (fun (name,f) ->
       List.iter
         (fun s -> Printf.eprintf "%s = %s\n" name s)
         (f()))
    !printers

(* ------------------------------------------------------------------------- *)

(* Each preference is associated with a handler function taking an argument  *)
(* of appropriate type.  These functions should raise IllegalValue if they   *)
(* are invoked with a value that falls outside the range they expect.  This  *)
(* exception will be caught within the preferences module and used to        *)
(* generate an appropriate usage message.                                    *)
exception IllegalValue of string

(* aliasMap: prefName -> prefName *)
let aliasMap = ref (Util.StringMap.empty : string Util.StringMap.t)

let canonicalName nm =
  try Util.StringMap.find nm !aliasMap with Not_found -> nm

type topic = [
  | `General
  | `Sync
  | `Syncprocess
  | `Syncprocess_CLI
  | `CLI
  | `GUI
  | `Remote
  | `Archive ]

type group = [
  | `Basic of topic
  | `Advanced of topic
  | `Expert
  | `Internal of
      [ `Pseudo | `Devel | `Other ] ]

let isInternal = function
  | `Internal _ -> true
  | _ -> false

let topic = function
  | `General -> "General"
  | `Sync -> "What to sync"
  | `Syncprocess -> "How to sync"
  | `Syncprocess_CLI -> "How to sync (text interface (CLI) only)"
  | `CLI -> "Text interface (CLI)"
  | `GUI -> "Graphical interface (GUI)"
  | `Remote -> "Remote connections"
  | `Archive -> "Archive management"

type typ =
  [`BOOL | `INT | `STRING | `STRING_LIST | `BOOLDEF | `CUSTOM | `UNKNOWN]

type pref_spec =
  | Bool of (bool -> unit)
  | Int of (int -> unit)
  | String of (string -> unit)

type apref =
  {
    category : group;
    doc : string;
    pspec : pref_spec;
    fulldoc : string;
    typ : typ;
    cli_only : bool;
    deprec : bool;
  }

(* prefs: prefName -> apref                                                  *)
let prefs =
  ref (Util.StringMap.empty : apref Util.StringMap.t)

let typ nm =
  try let {typ; _} = Util.StringMap.find nm !prefs in typ with
  | Not_found -> `UNKNOWN

let documentation nm =
  try
    let {category; doc; fulldoc; deprec; _} = Util.StringMap.find nm !prefs in
    if isInternal category then raise Not_found;
    let doc =
      if not deprec then doc
      else "(Deprecated) " ^ doc
    in
    let fulldoc =
      if not deprec then fulldoc
      else "{\\em (Deprecated)} " ^ fulldoc
    in
    (doc, fulldoc)
  with Not_found ->
    ("", "")

let category nm =
  try
    let {category; _} = Util.StringMap.find nm !prefs in
    Some category
  with Not_found ->
    None

let list include_cli_only =
  List.sort String.compare
    (Util.StringMap.fold
      (fun nm {category; cli_only; _} l ->
        if (not cli_only || include_cli_only) && not (isInternal category) then
          nm :: l
        else l)
      !prefs [])

(* aliased pref has *-prefixed doc and empty fulldoc                         *)
let alias pref newname =
  (* pref must have been registered, so name pref is not empty, and will be *)
  (* found in the map, no need for catching exception                       *)
  let pref' = Util.StringMap.find (List.hd (name pref)) !prefs in
  let pref' = {pref' with category = `Internal `Other; doc = "*"; fulldoc = ""} in
  prefs := Util.StringMap.add newname pref' !prefs;
  let () =
    try
      let loader = Util.StringMap.find (List.hd (name pref)) !loaders in
      addloader newname loader
    with Not_found -> ()
  in
  aliasMap := Util.StringMap.add newname (List.hd (name pref)) !aliasMap;
  pref.names <- newname :: pref.names

let combine_pspec f = function
  | Bool f' -> Bool (fun x -> f' x; f ())
  | String f' -> String (fun x -> f' x; f ())
  | Int f' -> Int (fun x -> f' x; f ())

let deprecatedPref name p =
  combine_pspec @@ fun () ->
  Util.warn ("Preference \"" ^ name ^ "\" is deprecated!\n"
    ^ "It may be removed in the next release, so you should\n"
    ^ "stop using this preference on the command line and\n"
    ^ "in the profiles."
    ^ (if read p <> readDefault p then "" else
         "\nYou will not lose out on anything; you have currently\n"
       ^ "set this preference to its default value."))

let registerPref name typ cell pspec category cli_only deprec doc fulldoc =
  if Util.StringMap.mem name !prefs then
    raise (Util.Fatal ("Preference " ^ name ^ " registered twice"));
  let pspec =
    if not deprec then pspec
    else deprecatedPref name cell pspec in
  let pref = {category; doc; pspec; fulldoc; typ; cli_only; deprec} in
  prefs := Util.StringMap.add name pref !prefs

let errRPCVersion ver  =
  raise (Util.Fatal (Printf.sprintf
    "Internal error: invalid RPC version: %d" ver))

let createPrefInternal name typ category cli_only local send default deprecated doc fulldoc printer parsefn m =
  let m = Umarshal.(prod2 m (list string) id id) in
  let newCell = rawPref default name in
  registerPref name typ newCell (parsefn newCell) category cli_only deprecated doc fulldoc;
  let (local, send) =
    if not cli_only then (local, send)
    else (true, Some (fun () -> false))
  in
  adddumper name local
    (fun () -> match send with None -> true | Some f -> f ())
    (function
     | 1 -> Umarshal.to_string m (read newCell, newCell.names)
     | v -> errRPCVersion v);
  addprinter name (fun () -> printer (read newCell));
  addloader name
    (fun rpcVer s ->
       if not cli_only then   (* Better for compatibility to not fail if cli_only *)
       let (value, _names) =
         match rpcVer with
         | 1 -> Umarshal.from_string m s 0
         | v -> errRPCVersion v
       in
       Config.set_without_profile_flag (Config.current ()) newCell value);
  newCell

let create name ~category ?(cli_only=false) ?(local=false) ?send default ?(deprecated=false) doc fulldoc intern printer m =
  createPrefInternal name `CUSTOM category cli_only local send default deprecated doc fulldoc printer
    (fun cell -> String (fun s -> set cell (intern (read cell) s)))
    m

let createBool name ~category ?(cli_only=false) ?(local=false) ?send default ?(deprecated=false) doc fulldoc =
  let doc = if default then doc ^ " (default true)" else doc in
  createPrefInternal name `BOOL category cli_only local send default deprecated doc fulldoc
    (fun v -> [if v then "true" else "false"])
    (fun cell -> Bool (fun b -> set cell b))
    Umarshal.bool

let createInt name ~category ?(cli_only=false) ?(local=false) ?send default ?(deprecated=false) doc fulldoc =
  createPrefInternal name `INT category cli_only local send default deprecated doc fulldoc
    (fun v -> [string_of_int v])
    (fun cell -> Int (fun i -> set cell i))
    Umarshal.int

let createString name ~category ?(cli_only=false) ?(local=false) ?send default ?(deprecated=false) doc fulldoc =
  createPrefInternal name `STRING category cli_only local send default deprecated doc fulldoc
    (fun v -> [v])
    (fun cell -> String (fun s -> set cell s))
    Umarshal.string

let createStringList name ~category ?(cli_only=false) ?(local=false) ?send ?(deprecated=false) doc fulldoc =
  createPrefInternal name `STRING_LIST category cli_only local send [] deprecated doc fulldoc
    (fun v -> v)
    (fun cell -> String (fun s -> set cell (s:: read cell)))
    Umarshal.(list string)

let createBoolWithDefault name ~category ?(cli_only=false) ?(local=false) ?send ?(deprecated=false) doc fulldoc =
  createPrefInternal name `BOOLDEF category cli_only local send `Default deprecated doc fulldoc
    (fun v -> [match v with
                 `True    -> "true"
               | `False   -> "false"
               | `Default -> "default"])
    (fun cell ->
       String
         (fun s ->
            let v =
              match s with
                "yes" | "true"     -> `True
              | "default" | "auto" -> `Default
              | _                  -> `False
            in
            set cell v))
    Umarshal.(sum3 unit unit unit
                (function
                 | `True -> I31 ()
                 | `False -> I32 ()
                 | `Default -> I33 ())
                (function
                 | I31 () -> `True
                 | I32 () -> `False
                 | I33 () -> `Default))

let markRemoved name =
  addignored name

(*****************************************************************************)
(*                     Preferences file parsing                              *)
(*****************************************************************************)

let string2bool name = function
   "true"  -> true
 | "false" -> false
 | other   -> raise (Util.Fatal (name^" expects a boolean value, but \n"^other
                                ^ " is not a boolean"))

let string2int name string =
 try
   int_of_string string
 with Failure _ ->
   raise (Util.Fatal (name ^ " expects an integer value, but\n"
                 ^ string ^ " is not an integer"))

(* Takes a filename and returns a list of "parsed lines" containing
      (filename, lineno, varname, value)
   in the same order as in the file. *)
let rec readAFile ?(fail=true) ?(add_ext=true) filename =
  let path = profilePathname ~add_ext:add_ext filename in
  let locname =
    if add_ext then
      Printf.sprintf "Profile \"%s\" (file \"%s\")" filename path
    else
      Printf.sprintf "File \"%s\"" path
  in
  let bom = "\xef\xbb\xbf" in (* BOM: UTF-8 byte-order mark *)
  let rec loop chan lineNum lines =
    match (try Some(input_line chan) with End_of_file -> None) with
      None -> close_in chan; parseLines lines
    | Some(theLine) ->
        let theLine =
          (* A lot of Windows tools start a UTF-8 encoded file by a
             byte-order mark.  We skip it. *)
          if lines = [] && Util.startswith theLine bom then
            String.sub theLine 3 (String.length theLine - 3)
          else
            theLine
        in
        loop chan (lineNum + 1) (((locname, lineNum), theLine) :: lines)
  in
  let chan =
    try
      let cfg = Config.current () in
      cfg.Config.profile_files <- (path, System.stat path) :: cfg.Config.profile_files;
      Some (System.open_in_bin path)
    with Unix.Unix_error _ | Sys_error _ -> None
  in
  match chan, fail with
  | None, true when add_ext ->
      raise (Util.Fatal (Printf.sprintf
        "Profile %s not found (looking for file %s)" filename path))
  | None, true ->
      raise (Util.Fatal (Printf.sprintf
        "Preference file %s not found" path))
  | None, false -> []
  | Some chan, _ ->
      try loop chan 1 [] with e -> close_in_noerr chan; raise e

(* Takes a list of strings in reverse order and yields a list of "parsed lines"
   in correct order *)
and parseLines lines =
  let rec loop lines res =
    match lines with
      [] -> res
    | (((locname, lineNum) as loc), theLine) :: rest ->
        let theLine = Util.removeTrailingCR theLine in
        let l = Util.trimWhitespace theLine in
        let includes ~fail ~add_ext =
          match Util.splitIntoWords theLine ' ' with
            [_;f] ->
              let sublines =
                try
                  readAFile f ~fail:fail ~add_ext:add_ext
                with Util.Fatal err ->
                  raise (Util.Fatal (Printf.sprintf
                    "Included from %s, line %d:\n%s"
                    (String.uncapitalize_ascii locname) lineNum err))
              in
              loop rest (List.append sublines res)
          | _ -> raise (Util.Fatal(Printf.sprintf
                                     "%s, line %d:\nGarbled 'include' directive: %s"
                                     locname lineNum theLine)) in
        if l = "" || l.[0]='#' then
          loop rest res
        else if Util.startswith theLine "include " then
          includes ~fail:true ~add_ext:true
        else if Util.startswith theLine "source " then
          includes ~fail:true ~add_ext:false
        else if Util.startswith theLine "include? " then
          includes ~fail:false ~add_ext:true
        else if Util.startswith theLine "source? " then
          includes ~fail:false ~add_ext:false
        else
          match Util.splitAtChar theLine '=' with
            i, Some j -> let (varName, theResult) = (fun f (i,j) -> (f i,f j))
                  Util.trimWhitespace (i,j) in
              loop rest ((loc, varName, theResult) :: res)
          | _ -> (* theLine does not contain '=' *)
              raise (Util.Fatal(Printf.sprintf
                                  "%s, line %d:\nGarbled line (no '='): %s"
                                  locname lineNum theLine)) in
  loop lines []

let processLines lines =
  List.iter
    (fun ((locName, lineNum), varName, theResult) ->
       try
         let pref = Util.StringMap.find varName !prefs in
         if pref.category = `Internal `Pseudo then raise Not_found;
         if pref.cli_only then
           raise (IllegalValue ("\"" ^ varName
             ^ "\" is a command line-only option; "
             ^ "it must not be present in a profile."));
         match pref.pspec with
           Bool boolFunction ->
             boolFunction (string2bool varName theResult)
         | Int intFunction ->
             intFunction (string2int varName theResult)
         | String stringFunction ->
             stringFunction theResult
       with Not_found ->
         raise (Util.Fatal (locName ^ ", line " ^
                            string_of_int lineNum ^ ": `" ^
                            varName ^ "' is not a valid option"))
       | IllegalValue str ->
           raise (Util.Fatal (locName ^ ", line " ^
                            string_of_int lineNum ^ ": " ^ str)))
    lines

let loadTheFile () =
  match getProfileName () with
    None -> ()
  | Some(n) -> processLines(readAFile n)

let loadStrings l =
  let rec loop n out = function
    | [] -> processLines (parseLines out)
    | h :: t -> loop (n + 1) ((("<internal preferences>", n), h) :: out) t
  in
  loop 1 [] l

(*****************************************************************************)
(*                      Command-line parsing                                 *)
(*****************************************************************************)

let _ = create "source" ()
  ~category:(`Advanced `General)
  ~cli_only:true
  "include a file's preferences"
  "Include preferences from a file.  \\texttt{source \\ARG{name}} reads the \
   file \\showtt{name} in the \\texttt{.unison} directory and includes its \
   contents as if it was part of a profile or given directly on command line."
  (fun _ s -> processLines (readAFile ~add_ext:false s))
  (fun v -> []) Umarshal.unit

let _ = create "include" ()
  ~category:(`Advanced `General)
  ~cli_only:true
  "include a profile's preferences"
  "Include preferences from a profile.  \\texttt{include \\ARG{name}} reads \
   the profile \\showtt{name} (or file \\showtt{name} in the \\texttt{.unison} \
   directory if profile \\showtt{name} does not exist) and includes its \
   contents as if it was part of a profile or given directly on command line."
  (fun _ s -> processLines (readAFile s))
  (fun v -> []) Umarshal.unit

let prefArg = function
    Bool(_)   -> ""
  | Int(_)    -> "n"
  | String(_) -> "xxx"

(* Prepare a map of CLI option specs ("-name" -> pref_spec) *)
let argspecs hook =
  Util.StringMap.fold
    (fun name pref m ->
       if pref.category <> `Internal `Pseudo then
         Util.StringMap.add ("-" ^ name) (hook name pref.pspec) m
       else m)
    !prefs Util.StringMap.empty

let title = function
  | `Advanced `Sync -> "Fine-tune sync"
  | `Advanced `General -> "Other"
  | `Basic t | `Advanced t -> topic t
  | `Expert -> ""
  | `Internal _ -> assert false
let topic_title = title

let topicsInOrder = [ `Sync; `Syncprocess; `Syncprocess_CLI; `CLI; `GUI; `Remote; `Archive ]

let oneLineDocs ?(hpre="") ?(hpost="") u =
  let buf = Buffer.create 1024 in
  let out = Buffer.add_string buf in
  let fmt = Format.formatter_of_buffer buf in
  let () = Format.pp_set_margin fmt 81 in  (* cols + 1 *)

  let formatPref name {pspec; doc; deprec; _ } =
    let arg = prefArg pspec in
    let s = if arg = "" then name else name ^ " " ^ arg in
    let l = max 1 (19 - String.length s) in
    Format.pp_print_string fmt ("   -" ^ s);
    Format.pp_open_box fmt l;
    Format.pp_print_break fmt l (1 - l);
    if deprec then begin
      Format.pp_print_string fmt "(deprecated)";
      Format.pp_print_space fmt ()
    end;
    Format.pp_print_text fmt doc;
    Format.pp_close_box fmt ();
    Format.pp_print_newline fmt ()
  in
  let formatTopic t =
    let m = Util.StringMap.filter (fun _ pref -> pref.category = t) !prefs in
    if Util.StringMap.cardinal m > 0 then begin
      let h = title t in
      if h <> "" then begin
        out "\n"; out hpre; out "  ";
        out h;
        out ":"; out hpost; out "\n"
      end;
      Util.StringMap.iter formatPref m
    end
  in
  let formatTopics g =
    List.iter (fun t -> formatTopic (g t))
  in

  out u; if u <> "" then out "\n";

  out (hpre ^ "Basic options:" ^ hpost ^ "\n");
  formatTopics (fun t -> `Basic t) (`General :: topicsInOrder);

  out ("\n" ^ hpre ^ "Advanced options:" ^ hpost ^ "\n");
  formatTopics (fun t -> `Advanced t) (topicsInOrder @ [`General]);

  out ("\n" ^ hpre ^ "Expert options:" ^ hpost ^ "\n");
  formatTopic (`Expert);

  Buffer.contents buf

let printUsage usage =
  Printf.printf "%s\n" (oneLineDocs usage)

let printUsageForMan () =
  print_string ".Bd -literal\n";
  print_string (oneLineDocs ~hpre:".Sy \"" ~hpost:"\"" "");
  print_string ".Ed\n"

let cli_eprintf fmt =
  Printf.ksprintf (fun s ->
    if System.has_stderr ~info:s then Printf.eprintf "%s" s else exit 2) fmt

let parseArgv specs anonfun usage =
  let argv = System.argv () in
  let l = Array.length argv in
  let progname = if l > 0 then argv.(0) else "(?)" in
  let stop msg =
    begin match msg with
    | `Help ->
        if not (System.has_stdout ~info:"") then exit 37
    | `Unknown s ->
        cli_eprintf "%s: unknown option `%s'.\n" progname s
    | `Missing s ->
        cli_eprintf "%s: option `%s' needs an argument.\n" progname s
    | `Wrong (opt, arg, expected) ->
        cli_eprintf "%s: wrong argument `%s'; option `%s' expects %s.\n"
          progname arg opt expected
    end;
    printUsage usage;
    exit 2
  in
  let current = ref 1 in
  while !current < l do
    let ss = argv.(!current) in
    if String.length ss >= 1 && ss.[0] = '-' then begin
      let (s, v) = Util.splitAtChar ss '=' in
      let parse_arg conv mesg =
        let a =
          match v with
          | Some a -> a
          | None ->
              if !current + 1 >= l then stop (`Missing s);
              incr current;
              argv.(!current)
        in
        try conv a
        with Failure _ | Invalid_argument _ -> stop (`Wrong (s, a, mesg))
      in
      let action =
        match Util.StringMap.find_opt s specs with
        | Some a -> a
        | None -> stop (if s = "-help" then `Help else `Unknown s)
      in
      begin match action with
      | Bool f ->
          begin match v with
          | None -> f true
          | Some _ -> f (parse_arg bool_of_string "a boolean")
          end
      | Int f ->
          f (parse_arg int_of_string "an integer")
      | String f ->
          f (parse_arg (fun x -> x) "")
      end
    end else
      anonfun ss;
    incr current
  done

let processCmdLine usage hook =
  let specs = argspecs hook in
  let defaultanonfun _ =
    print_string "Anonymous arguments not allowed\n";
    printUsage usage;
    exit 2
  in
  let anonfun =
    match Util.StringMap.find_opt "rest" !prefs with
    | Some {pspec = p; _} ->
        (match hook "rest" p with
         | String stringFunction -> stringFunction
         | Bool _ | Int _ -> defaultanonfun)
    | None -> defaultanonfun
  in
  try
    parseArgv specs anonfun usage
  with IllegalValue str ->
    raise (Util.Fatal str)

let parseCmdLine usage =
  processCmdLine usage (fun _ sp -> sp)

(* Scan command line without actually setting any preferences; return a      *)
(* string map associating a list of strings with each option appearing on    *)
(* the command line.                                                         *)
let scanCmdLine usage =
  let m = ref (Util.StringMap.empty : (string list) Util.StringMap.t) in
  let insert name s =
    let old = try Util.StringMap.find name !m with Not_found -> [] in
    m := Util.StringMap.add name (s :: old) !m   in
  processCmdLine usage
    (fun name p ->
       match p with
         Bool _   -> Bool   (fun b -> insert name (string_of_bool b))
       | Int _    -> Int    (fun i -> insert name (string_of_int i))
       | String _ -> String (fun s -> insert name s));
  !m

(*****************************************************************************)
(*                            Printing                                       *)
(*****************************************************************************)

let listVisiblePrefs () =
  let l =
    Util.StringMap.fold
      (fun name ({category; _} as pref) l ->
         if not (isInternal category) then begin
           (name, pref) :: l
         end else l) !prefs [] in
  List.stable_sort (fun (name1, _) (name2, _) -> compare name1 name2) l

let printFullTeXDocs () =
  Printf.eprintf "\\begin{description}\n";
  List.iter
    (fun (name, {pspec; fulldoc; deprec; _}) ->
       Printf.eprintf "\\item [{%s \\tt %s}]\n%s%s\n\n"
         name (prefArg pspec) (if deprec then "{\\em (Deprecated)} " else "") fulldoc)
    (listVisiblePrefs());
  Printf.eprintf "\\end{description}\n"

let printFullManDocs () =
  (* The output mangling code is taken from uigtk2.ml with some modifications.
     Performance is not critical here, it is only run during the build,
     never by users. *)
  let (>>>) x f = f x in
  let emptylineRe = Str.regexp "\n\n+" in
  let newlineRe = Str.regexp "\n *" in
  let nodotRe = Str.regexp "^\\([^.\n]+\\)" in
  let macroRe = Str.regexp "\\(\\.[ \n]*\\)\\([A-Z]\\)" in
  let styleRe = Str.regexp "\\([^ ]?\\){\\\\\\([a-z]+\\) \\([^{}]*\\)}\\(\\([^ }][^ ]*\\)?\\)" in
  let verbRe = Str.regexp "\\([^ ]?\\)\\\\verb|\\([^|]*\\)|\\(\\([^ }][^ ]*\\)?\\)" in
  let argRe = Str.regexp "\\([^ ]?\\)\\\\ARG{\\([^{}]*\\)}\\([^ }]*\\)" in
  let textttRe = Str.regexp "\\([^ ]?\\)\\\\texttt{\\([^{}]*\\)}\\(\\([^ }][^ ]*\\)?\\)" in
  let showttRe = Str.regexp "\\([^ ]?\\)\\\\showtt{\\([^{}]*\\)}\\([^ }]*\\)" in
  let emphRe = Str.regexp "\\([^ ]?\\)\\\\emph{\\([^{}]*\\)}\\([^ }]*\\)" in
  let sectionRe = Str.regexp "\\\\sectionref{\\([^{}]*\\)}{\\([^{}]*\\)}" in
  let emdash = Str.regexp_string "---" in
  let parRe = Str.regexp "\\\\par *" in
  let underRe = Str.regexp "\\\\_ *" in
  let dollarRe = Str.regexp "\\\\\\$ *" in
  let dquotRe = Str.regexp "\"" in
  let nn1Re = Str.regexp "\\(\\( -NN-\\)+ -NN-\\|\\( -NN-\\)* -NS-\\)\\." in
  let nn2Re = Str.regexp "\\( -NN-\\)+" in
  let substMacro m s =
    (match Str.matched_group 1 s with "" -> " -NN-." | s -> s ^ " -NS-.") ^
    m ^
    (Str.matched_group 2 s) ^
    (match Str.matched_group 3 s with "" -> "" | s -> " Ns " ^ s) ^
    " -NN-"
  in
  let tex2man doc =
    doc >>>
    Str.global_replace macroRe "\\1\\&\\2" >>>
    Str.global_substitute styleRe
      (fun s ->
         try
           let tag =
             match Str.matched_group 2 s with
               "em" -> ".Em"
             | "tt" -> ".Sy"
             | _ -> raise Exit
           in
           Printf.sprintf "%s%s %s%s -NN-"
             (match Str.matched_group 1 s with "" -> " -NN-" | s -> s ^ " -NS-")
             tag
             (Str.matched_group 3 s)
             (match Str.matched_group 4 s with "" -> "" | s -> " Ns " ^ s)
         with Exit ->
           Str.matched_group 0 s) >>>
    Str.global_substitute verbRe (substMacro "Ic ") >>>
    Str.global_substitute argRe (substMacro "Ar ") >>>
    Str.global_substitute textttRe (substMacro "Sy ") >>>
    Str.global_substitute showttRe (substMacro "Dq ") >>>
    Str.global_substitute emphRe (substMacro "Em ") >>>
    Str.global_replace sectionRe "Section\n.Dq \\2\n in the manual" >>>
    Str.global_replace emdash "\xe2\x80\x94" >>>
    Str.global_replace parRe "\n" >>>
    Str.global_replace underRe "_" >>>
    Str.global_replace dollarRe "$" >>>
    Str.global_replace dquotRe "\\&\"" >>>
    Str.global_replace nn1Re " Ns " >>>
    Str.global_replace nn2Re "\n" >>>
    Str.global_replace newlineRe "\n" >>>
    Str.global_replace emptylineRe "\n" >>>
    Str.global_replace nodotRe ".No \\1" >>>
    Util.trimWhitespace
  in
  Printf.printf ".Bl -tag\n";
  List.iter
    (fun (name, {pspec; fulldoc; deprec; _}) ->
       Printf.printf ".It Ic %s%s\n%s%s\n"
         name
         (match prefArg pspec with "" -> "" | s -> " Ar " ^ s)
         (if deprec then ".Em ( Deprecated )\n" else "")
         (tex2man fulldoc)
    )
    (listVisiblePrefs());
  Printf.printf ".El\n"

let printFullDocs = function
  | `TeX -> printFullTeXDocs ()
  | `man -> printFullManDocs ()

(*****************************************************************************)
(*                  Adding stuff to the prefs file                           *)
(*****************************************************************************)

let addprefsto = createString "addprefsto" ""
  ~category:(`Advanced `General)
  "file to add new prefs to"
  "By default, new preferences added by Unison (e.g., new \\verb|ignore| \
   clauses) will be appended to whatever preference file Unison was told \
   to load at the beginning of the run.  Setting the preference \
   \\texttt{addprefsto \\ARG{filename}} makes Unison \
   add new preferences to the file named \\ARG{filename} instead."

let addLine l =
  let filename =
    if read addprefsto <> ""
      then profilePathname (read addprefsto)
      else thePrefsFile() in
  try
    debug (fun() ->
      Util.msg "Adding '%s' to %s\n" l (System.fspathToDebugString filename));
    let resultmsg =
      l ^ "' added to profile " ^ filename in
    let ochan =
      System.open_out_gen [Open_wronly; Open_creat; Open_append] 0o600 filename
    in
    output_string ochan "\n";
    output_string ochan l;
    close_out ochan;
    resultmsg
  with
    Sys_error e ->
      begin
        let resultmsg =
          (Printf.sprintf "Could not write preferences file (%s)\n" e) in
        Util.warn resultmsg;
        resultmsg
      end

let add name value = addLine (name ^ " = " ^ value)

let addComment c = ignore (addLine ("# " ^ c))

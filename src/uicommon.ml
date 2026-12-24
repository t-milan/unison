(* Unison file synchronizer: src/uicommon.ml *)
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

open Common
open Lwt

(**********************************************************************
                             UI selection
 **********************************************************************)

type interface =
   Text
 | Graphic
 | Ipc

let minterface =
  Umarshal.(sum3 unit unit unit
              (function
               | Text -> I31 ()
               | Graphic -> I32 ()
               | Ipc -> I33 ())
              (function
               | I31 () -> Text
               | I32 () -> Graphic
               | I33 () -> Ipc))

module type UI =
sig
 val start : interface -> unit
 val defaultUi : interface
end


(**********************************************************************
                             Preferences
 **********************************************************************)

let auto =
  Prefs.createBool "auto" false
    ~category:(`Basic `Syncprocess_CLI)
    "automatically accept default (nonconflicting) actions"
    ("When set to {\\tt true}, this flag causes the user "
     ^ "interface to skip asking for confirmations on "
     ^ "non-conflicting changes.  (More precisely, when the user interface "
     ^ "is done setting the propagation direction for one entry and is about "
     ^ "to move to the next, it will skip over all non-conflicting entries "
     ^ "and go directly to the next conflict.)" )

(* This has to be here rather than in uigtk.ml, because it is part of what
   gets sent to the server at startup *)
let mainWindowHeight =
  Prefs.createInt "height" 15
    ~category:(`Advanced `GUI)
    "height (in lines) of main window in graphical interface"
    ("Used to set the height (in lines) of the main window in the graphical "
     ^ "user interface.")

let expert =
  Prefs.createBool "expert" false
    ~category:(`Internal `Devel)
    "*Enable some developers-only functionality in the UI" ""

let profileLabel =
  Prefs.createString "label" ""
    ~category:(`Advanced `General)
    "provide a descriptive string label for this profile"
    ("Used in a profile to provide a descriptive string documenting its "
     ^ "settings.  (This is useful for users that switch between several "
     ^ "profiles, especially using the `fast switch' feature of the "
     ^ "graphical user interface.)")

let profileKey =
  Prefs.createString "key" ""
    ~category:(`Advanced `General)
    "define a keyboard shortcut for this profile (in some UIs)"
    ("Used in a profile to define a numeric key (0-9) that can be used in "
     ^ "the user interface to switch immediately to this profile.")
(* This preference is not actually referred to in the code anywhere, since
   the keyboard shortcuts are constructed by a separate scan of the preference
   file in uigtk.ml, but it must be present to prevent the preferences module
   from complaining about 'key = n' lines in profiles. *)

let contactquietly =
  Prefs.createBool "contactquietly" false
    ~category:(`Advanced `General)
    "suppress the 'contacting server' message during startup"
    ("If this flag is set, Unison will skip displaying the "
     ^ "`Contacting server' message (which some users find annoying) "
     ^ "during startup.")

let contactingServerMsg () =
  Printf.sprintf "Unison %s: Contacting server..." Uutil.myVersion 

let repeat =
  let parseRepeat s =
    let parseTime ts =
      try int_of_string ts with Failure _ ->
        raise (Prefs.IllegalValue ("Value of 'repeat' preference ("
          ^ s ^ ") should be either a number, 'watch' or 'watch+<number>'"))
    in
    let nonBlankLower x =
      match String.trim x with "" -> None | s -> Some (String.lowercase_ascii s)
    in
    try
      match List.filter_map nonBlankLower (String.split_on_char '+' s) with
      | [] -> `NoRepeat
      | ["watch"] -> `Watch
      | ["watch"; i] | [i; "watch"] -> `WatchAndInterval (parseTime i)
      | _ -> `Interval (parseTime s)
    with
    | Prefs.IllegalValue _ as e -> `Invalid (s, e)
  in
  let externRepeat = function
    | `NoRepeat | `Invalid _ -> ""
    | `Watch -> "watch"
    | `WatchAndInterval i -> "watch+" ^ (string_of_int i)
    | `Interval i -> string_of_int i
  in
  Prefs.create "repeat" `NoRepeat
    ~category:(`Advanced `Syncprocess_CLI)
    "synchronize repeatedly (text interface only)"
    ("Setting this preference causes the text-mode interface to synchronize "
     ^ "repeatedly, rather than doing it just once and stopping.  If the "
     ^ "argument is a number, Unison will pause for that many seconds before "
     ^ "beginning again. When the argument is \\verb|watch|, Unison relies on "
     ^ "an external file monitoring process to synchronize whenever a change "
     ^ "happens.  You can combine the two with a \\verb|+| character to use "
     ^ "file monitoring and also do a full scan every specified number of "
     ^ "seconds.  For example, \\verb|watch+3600| will react to changes "
     ^ "immediately and additionally do a full scan every hour.")
    (fun _ -> parseRepeat)
    (fun r -> [externRepeat r])
    Umarshal.(sum1 string externRepeat parseRepeat)
let repeatWatcher () =
  match Prefs.read repeat with `Watch | `WatchAndInterval _ -> true | _ -> false

let retry =
  Prefs.createInt "retry" 0
    ~category:(`Advanced `Syncprocess_CLI)
    "re-try failed synchronizations N times (text ui only)"
    ("Setting this preference causes the text-mode interface to try again "
     ^ "to synchronize "
     ^ "updated paths where synchronization fails.  Each such path will be "
     ^ "tried N times."
    )

let confirmmerge =
  Prefs.createBool "confirmmerge" false
    ~category:(`Advanced `Syncprocess)
    "ask for confirmation before committing results of a merge"
    ("Setting this preference causes both the text and graphical interfaces"
     ^ " to ask the user if the results of a merge command may be committed "
     ^ " to the replica or not. Since the merge command works on temporary files,"
     ^ " the user can then cancel all the effects of applying the merge if it"
     ^ " turns out that the result is not satisfactory.  In "
     ^ " batch-mode, this preference has no effect.  Default is false.")

let runTestsPrefName = "selftest"
let runtests =
  Prefs.createBool runTestsPrefName false
    ~category:`Expert
    ~cli_only:true
    "run internal tests and exit"
   ("Run internal tests and exit.  This option is mostly for developers and must be used "
  ^ "carefully: in particular, "
  ^ "it will delete the contents of both roots, so that it can install its own files "
  ^ "for testing.  This flag only makes sense on the command line.  When it is "
  ^ "provided, no preference file is read: all preferences must be specified on the"
  ^ "command line.  Also, since the self-test procedure involves overwriting the roots "
  ^ "and backup directory, the names of the roots and of the backupdir preference "
  ^ "must include the string "
  ^ "\"test\" or else the tests will be aborted.  (If these are not given "
  ^ "on the command line, dummy "
  ^ "subdirectories in the current directory will be created automatically.)")

(* This ref is set to Test.test in the dedicated test binary (unison-test) *)
let testFunction =
  ref (fun () ->
    raise (Util.Fatal "Self-tests are only available in the unison-test binary."))

(**********************************************************************
                         Formatting functions
 **********************************************************************)

(* When no archives were found, we omit 'new' in status descriptions, since
   *all* files would be marked new and this won't make sense to the user. *)
let choose s1 s2 = if Update.foundArchives () then s1 else s2

let showprev =
  Prefs.createBool "showprev" false
    ~category:(`Internal `Devel)
    "*Show previous properties, if they differ from current"
    ""

(* The next function produces nothing unless the "showprev"
   preference is set.  This is because it tends to make the
   output trace too long and annoying. *)
let prevProps newprops ui =
  if not (Prefs.read showprev) then ""
  else match ui with
    NoUpdates | Error _
  | Updates (_, PrevSymlink)
      -> ""
  | Updates (_, New) ->
      " (new)"
  | Updates (_, (PrevFile (oldprops, _, _, _) | PrevDir oldprops)) ->
      (* || Props.similar newprops oldprops *)
      " (was: "^(Props.toString oldprops)^")"

let overwriteWarning = function
  | {status = `MovedOut (_, _, {typ; _}); _} when typ <> `ABSENT ->
      " <will overwrite a " ^ Fileinfo.type2string typ
      ^ " in the other replica>"
  | _ -> ""

let replicaContentDesc rc =
  Props.toString (Props.setLength rc.desc (snd rc.size))

let replicaContent2string rc sep =
  let d s = s ^ sep ^ replicaContentDesc rc ^ prevProps rc.desc rc.ui in
  let m s s2 rc = s ^ sep ^ replicaContentDesc rc ^ " " ^ s2 in
  match rc.typ, rc.status with
    `ABSENT, `Unchanged ->
      "absent"
  | _, `Unchanged ->
      "unchanged "
     ^(Util.padto 7 (Util.truncateString (Fileinfo.type2string rc.typ) 7))
     ^ sep
     ^ replicaContentDesc rc
  | `ABSENT, `Deleted -> "deleted"
  | `FILE, `Created ->
     d (choose "new file         " "file             ")
  | `FILE, `Modified ->
     d "changed file     "
  | `FILE, `PropsChanged ->
     d "changed props    "
  | `FILE, `MovedOut (n, p, _) ->
     m "moved/renamed fil" ("||--> new name: " ^ (Path.toString n) ^
       overwriteWarning rc) p
  | `FILE, `MovedIn (n, _, _) ->
     m "moved/renamed fil" ("||<-- previous name: " ^ (Path.toString n)) rc
  | `SYMLINK, `Created ->
     d (choose "new symlink      " "symlink          ")
  | `SYMLINK, `Modified ->
     d "changed symlink  "
  | `DIRECTORY, `Created ->
     d (choose "new dir          " "dir              ")
  | `DIRECTORY, `Modified ->
     d "changed dir      "
  | `DIRECTORY, `PropsChanged ->
     d "dir props changed"
  | `DIRECTORY, `MovedOut (n, p, _) ->
     m "moved/renamed dir" ("||--> new name: " ^ (Path.toString n) ^
       overwriteWarning rc) p
  | `DIRECTORY, `MovedIn (n, _, _) ->
     m "moved/renamed dir" ("||<-- previous name: " ^ (Path.toString n)) rc

  (* Some cases that can't happen... *)
  | `ABSENT, (`Created | `Modified | `PropsChanged | `MovedOut _ | `MovedIn _)
  | `SYMLINK, (`PropsChanged | `MovedOut _ | `MovedIn _)
  | (`FILE|`SYMLINK|`DIRECTORY), `Deleted ->
      assert false

let replicaContent2shortString rc =
  match rc.typ, rc.status with
    _, `Unchanged             -> "        "
  | `ABSENT, `Deleted         -> "deleted "
  | `FILE, `Created           -> choose "new file" "file    "
  | `FILE, `Modified          -> "changed "
  | `FILE, `PropsChanged      -> "props   "
  | `FILE, `MovedOut _        -> "renamed "
  | `FILE, `MovedIn _         -> "renamed "
  | `SYMLINK, `Created        -> choose "new link" "link    "
  | `SYMLINK, `Modified       -> "chgd lnk"
  | `DIRECTORY, `Created      -> choose "new dir " "dir     "
  | `DIRECTORY, `Modified     -> "chgd dir"
  | `DIRECTORY, `PropsChanged -> "props   "
  | `DIRECTORY, `MovedOut _   -> "rnmd dir"
  | `DIRECTORY, `MovedIn _    -> "rnmd dir"
  (* Cases that can't happen... *)
  | `ABSENT, (`Created | `Modified | `PropsChanged | `MovedOut _ | `MovedIn _)
  | `SYMLINK, (`PropsChanged | `MovedOut _ | `MovedIn _)
  | (`FILE|`SYMLINK|`DIRECTORY), `Deleted
                              -> assert false

let roots2niceStrings length = function
   (Local,fspath1), (Local,fspath2) ->
    let name1, name2 = Fspath.differentSuffix fspath1 fspath2 in
    (Util.truncateString name1 length, Util.truncateString name2 length)
 | (Local,fspath1), (Remote host, fspath2) ->
    (Util.truncateString "local" length, Util.truncateString host length)
 | (Remote host, fspath1), (Local,fspath2) ->
    (Util.truncateString host length, Util.truncateString "local" length)
 | _ -> assert false  (* BOGUS? *)

let details2string theRi sep =
  match theRi.replicas with
    Problem s ->
      Printf.sprintf "Error: %s\n" s
  | Different {rc1 = rc1; rc2 = rc2} ->
      let root1str, root2str =
        roots2niceStrings 12 (Globals.roots()) in
      Printf.sprintf "%-12s : %s\n%-12s : %s"
        root1str (replicaContent2string rc1 sep)
        root2str (replicaContent2string rc2 sep)

let displayPath previousPath path =
  let previousNames = Path.toNames previousPath in
  let names = Path.toNames path in
  if names = [] then "/" else
  (* Strip the greatest common prefix of previousNames and names
     from names.  level is the number of names in the greatest
     common prefix. *)
  let rec loop level names1 names2 =
    match (names1,names2) with
      (hd1::tl1,hd2::tl2) ->
        if Name.compare hd1 hd2 = 0
        then loop (level+1) tl1 tl2
        else (level,names2)
    | _ -> (level,names2) in
  let (level,suffixNames) = loop 0 previousNames names in
  let suffixPath =
    List.fold_left Path.child Path.empty suffixNames in
  let spaces = String.make (level*3) ' ' in
  spaces ^ (Path.toString suffixPath)

let roots2string () =
  let replica1, replica2 = roots2niceStrings 12 (Globals.roots()) in
  (Printf.sprintf "%-12s   %-12s       " replica1 replica2)

type action = AError | ASkip of bool | ALtoR of bool | ARtoL of bool | AMerge

let direction2action partial dir =
  match dir with
    Conflict _         -> ASkip partial
  | Replica1ToReplica2 -> ALtoR partial
  | Replica2ToReplica1 -> ARtoL partial
  | Merge              -> AMerge

let action2niceString action =
  match action with
    AError      -> "error"
  | ASkip _     -> "<-?->"
  | ALtoR false -> "---->"
  | ALtoR true  -> "--?->"
  | ARtoL false -> "<----"
  | ARtoL true  -> "<-?--"
  | AMerge      -> "<-M->"

let reconItem2stringList oldPath theRI =
  match theRI.replicas with
    Problem s ->
      ("        ", AError, "        ", displayPath oldPath theRI.path1)
  | Different diff ->
      let partial = diff.errors1 <> [] || diff.errors2 <> [] in
      let onemoved =
        match diff.rc1, diff.rc2 with
        | {status = `MovedOut _ | `MovedIn _; _},
          {status = `MovedOut _ | `MovedIn _; _} ->
            ""
        | ({status = `MovedOut (n, _, _); _} as rc), _
        | _, ({status = `MovedOut (n, _, _); _} as rc) ->
            " (--> new name: " ^ Path.toString n ^ ")"
            ^ (match diff.edits with
               | Some {inside = []; _} | None -> ""
               | Some {inside = [_]; _} -> " and 1 change inside"
               | Some {inside; _} ->
                   Printf.sprintf " and %d changes inside" (List.length inside))
            ^ overwriteWarning rc
        | {status = `MovedIn (n, _, _); _}, _
        | _, {status = `MovedIn (n, _, _); _} ->
            " (<-- previous name: " ^ Path.toString n ^ ")"
        | _ -> ""
      in
      (replicaContent2shortString diff.rc1,
       direction2action partial diff.direction,
       replicaContent2shortString diff.rc2,
       Path.toString theRI.path1 ^ onemoved)

let reconItem2string oldPath theRI status =
  let (r1, action, r2, path) = reconItem2stringList oldPath theRI in
  Format.sprintf "%s %s %s %s %s" r1 (action2niceString action) r2 status path

let exn2string e =
  match e with
     Sys.Break      -> "Terminated!"
   | Util.Fatal s   -> s
   | Util.Transient s -> s
   | Unix.Unix_error (err, fun_name, arg) ->
       Printf.sprintf "Uncaught unix error (please report a bug): %s failed%s: %s%s\n%s"
         fun_name
         (if String.length arg > 0 then Format.sprintf " on \"%s\"" arg else "")
         (Unix.error_message err)
         (match err with
            Unix.EUNKNOWNERR n -> Format.sprintf " (code %d)" n
          | _                  -> "")
         (Printexc.get_backtrace ())
   | Stack_overflow ->
       "Stack overflow. This could indicate a programming error.\n\n\
         Technical information in case you need to report a bug:\n"
       ^ (Printexc.get_backtrace ())
   | Invalid_argument s ->
       Printf.sprintf "Invalid argument (please report a bug): %s\n%s"
         s (Printexc.get_backtrace ())
   | other -> Printf.sprintf "Uncaught exception (please report a bug): %s\n%s"
       (Printexc.to_string other) (Printexc.get_backtrace ())

(* precondition: uc = File (Updates(_, ..) on both sides *)
let showDiffs ri printer errprinter id =
  match ri.replicas with
    Problem _ ->
      errprinter
        "Can't diff files: there was a problem during update detection"
  | Different {rc1 = {typ = `FILE; status = st1; ui = ui1};
               rc2 = {typ = `FILE; status = st2; ui = ui2}} ->
      let (root1,root2) = Globals.roots() in
      begin
        let path1, ui1 =
          match st1 with | `MovedOut (n, {ui}, _) -> n, ui | _ -> ri.path1, ui1
        and path2, ui2 =
          match st2 with | `MovedOut (n, {ui}, _) -> n, ui | _ -> ri.path2, ui2
        in
        try Files.diff root1 path1 ui1 root2 path2 ui2 printer id
        with Util.Transient e -> errprinter e
      end
  | Different _ ->
      errprinter "Can't diff: path doesn't refer to a file in both replicas"


exception Synch_props of Common.reconItem

(**********************************************************************
                  Common error messages
 **********************************************************************)

let dangerousPathMsg dangerousPaths =
  if dangerousPaths = [Path.empty] then
    "The root of one of the replicas has been completely emptied.\n\
     Unison may delete everything in the other replica.  (Set the \n\
     'confirmbigdel' preference to false to disable this check.)\n"
  else
    Printf.sprintf
      "The following paths have been completely emptied in one replica:\n  \
       %s\n\
       Unison may delete everything below these paths in the other replica.\n
       (Set the 'confirmbigdel' preference to false to disable this check.)\n"
      (String.concat "\n  "
         (List.map (fun p -> "'" ^ (Path.toString p) ^ "'")
            dangerousPaths))

(**********************************************************************
                  Useful patterns for ignoring paths
 **********************************************************************)

let globx_quote s =
  let len = String.length s in
  let buf = Bytes.create (2 * len) in
  let pos = ref 0 in
  for i = 0 to len - 1 do
    match s.[i] with
      '*' | '?' | '[' | '{' | '}' | ',' | '\\' as c ->
        Bytes.set buf !pos '\\'; Bytes.set buf (!pos + 1) c; pos := !pos + 2
    | c ->
        Bytes.set buf !pos c; pos := !pos + 1
  done;
  "{" ^ Bytes.sub_string buf 0 !pos ^ "}"
let quote =
  let escape_mapSeparator s =
    let sep = Util.trimWhitespace Pred.mapSeparator in
    assert ((String.length sep >= 2) &&
        (sep.[0]='-'||sep.[0]='='||sep.[0]='>'||sep.[0]='<'||sep.[0]='_'));
    let esc = "[" ^ (String.make 1 sep.[0]) ^ "]" ^
              (String.sub sep 1 ((String.length sep)-1)) in
    let rec loop s =
      let e = String.concat esc (Util.splitIntoWordsByString s sep) in
      if e = s then e else loop e in
    loop s in
  fun s -> escape_mapSeparator (globx_quote s)

let ignorePath path = "Path " ^ quote (Path.toString path)

let ignoreName path =
  match Path.finalName path with
    Some name -> "Name " ^ quote (Name.toString name)
  | None      -> assert false

let ignoreExt path =
  match Path.finalName path with
    Some name ->
      let str = Name.toString name in
      begin try
        let pos = String.rindex str '.' in
        let ext = String.sub str pos (String.length str - pos) in
        "Name {,.}*" ^ quote ext
      with Not_found -> (* str does not contain '.' *)
        "Name " ^ quote str
      end
  | None ->
      assert false

let addIgnorePattern theRegExp =
  if theRegExp = "Path " then
    raise (Util.Transient "Can't ignore the root path!");
  Globals.addRegexpToIgnore theRegExp;
  let r = Prefs.add "ignore" theRegExp in
  Trace.status r;
  (* Make sure the server has the same ignored paths (in case, for
     example, we do a "rescan") *)
  Lwt_main.run (Globals.propagatePrefs ())

(**********************************************************************
                     Statistics for update progress
 **********************************************************************)

(* This seemingly very complex code for calculating the progress rate
   and ETA has partly to do with Unison currently not tracking progress
   very accurately. Several potentially very time-consuming operations
   are not tracked at all: hashing files before and after the copy, for
   example. The entire amount of work may not even be known in advance
   when continuing partial transfers after the previous sync has been
   interrupted. This makes it very difficult to provide meaningful rate
   and ETA information. The code below is the current best approximation.
   The way to simplify this code here is to first and foremost improve
   progress tracking and reporting. *)

module Stats = struct

let calcETA rem rate =
  if Float.is_nan rate || Float.is_nan rem || rem < 0. then "" else
  let t = truncate (rem /. rate +. 0.5) in
  (* Estimating the remaining time is not accurate. Reduce the display
     precision (and reduce more when longer time remaining). *)
  if t >= 86220 then
    let u = t + 180 in
    Printf.sprintf "%dd %02d:%02d:00" (u / 86400) ((u mod 86400) / 3600)
      (((u mod 3600) / 300) * 5)
  else
    let h, (m, sec) =
      if t >= 3420 then
        let u = t + 180 in u / 3600, (((u mod 3600) / 300) * 5, 0)
      else
        0,
        if t >= 2640 then ((t + 180) / 300) * 5, 0
        else if t >= 1800 then ((t + 119) / 120) * 2, 0
        else if t >= 120 then let u = t + 15 in u / 60, ((u mod 60) / 30) * 30
        else t / 60, t mod 60
    in
    Printf.sprintf "%02d:%02d:%02d" h m sec

let movAvg curr prev ?(c = 1.) deltaTime avgPeriod =
  if Float.is_nan prev then curr else
  let a = c *. Float.min (1. -. exp (-. deltaTime /. avgPeriod)) 1. in
  (* Simplified from a *. curr +. (1. -. a) *. prev *)
  prev +. a *. (curr -. prev)

type t = (* abstract in mli *)
  { mutable t0 : float;
    mutable t : float;
    totalToComplete : int64;
    mutable completed : int64;
    mutable curRate : float;
    mutable avgRateS : float;
    mutable avgRateDoubleSGauss : float;
  }

let gaussC = 2. *. (0.025 ** 2.)
let avgPeriodS = 4.0
let avgPeriodD = 3.5
let calcPeriod = 0.25

let init totalToTransfer =
  let t0 = 0. in
  { t0; t = t0; totalToComplete = Uutil.Filesize.toInt64 totalToTransfer;
    completed = 0L;
    curRate = Float.nan; avgRateS = Float.nan; avgRateDoubleSGauss = Float.nan;
  }

let calcAvgRate' sta totTime deltaCompleted deltaTime =
  let curRate = (Int64.to_float deltaCompleted) /. deltaTime in
  (* We want to ignore small fluctuations but react faster to large
     changes (like switching from cache to disk or from disk to network
     of from receiving to sending or with wildly variable network speed). *)
  let avgRateS = movAvg curRate sta.avgRateS deltaTime
    (Float.min_num totTime avgPeriodS) in
  let cpr = (avgRateS -. sta.avgRateDoubleSGauss) /. sta.avgRateDoubleSGauss in
  let c = 1. -. exp (-.(cpr ** 2.) /. gaussC) in
  let avgRateDoubleSGauss = movAvg avgRateS sta.avgRateDoubleSGauss ~c deltaTime
    (Float.min_num totTime avgPeriodD) in
  sta.curRate <- curRate;
  sta.avgRateS <- avgRateS;
  sta.avgRateDoubleSGauss <- avgRateDoubleSGauss

let update sta t1 totalCompleted =
  let deltaTime = t1 -. sta.t in
  let totalCompleted = Uutil.Filesize.toInt64 totalCompleted in
  if sta.completed = 0L then begin
    (* Skip the very first rate calculation because it will be skewed
       due to (possibly significant) time losses during transport start. *)
    sta.completed <- totalCompleted;
    sta.t0 <- t1;
    sta.t <- t1
  end else if deltaTime >= calcPeriod then begin
    let deltaCompleted = Int64.sub totalCompleted sta.completed in
    sta.completed <- totalCompleted;
    sta.t <- t1;
    calcAvgRate' sta (t1 -. sta.t0) deltaCompleted deltaTime
  end

let curRate sta = sta.curRate
let avgRate1 sta = sta.avgRateS
let avgRate2 sta = sta.avgRateDoubleSGauss
let eta sta ?(rate = sta.avgRateDoubleSGauss) default =
  let rem = Int64.(to_float (sub sta.totalToComplete sta.completed)) in
  let eta = calcETA rem rate in
  if eta = "" then default else eta

end

(**********************************************************************
                          Update propagation
 **********************************************************************)

(* (For context: the threads in question are all cooperating Lwt threads.
   These are not OS threads or parallel running domains. There is no
   preemption and only a single thread is executing at any time.)

   Many (thousands) transport threads can run concurrently and
   independently of each other. All threads run to completion as long as
   there are no errors or only [Util.Transient] exceptions are raised.

   The threads are _not_ guaranteed to run to completion when an exception
   other than [Util.Transient] is raised in any of the threads. This means
   that the threads may not even be able to complete their own cleanup
   code and may leak resources. There must be separate resource cleanup code
   that can be run after the threads have been stopped either forcefully or
   by running to completion.

   When an uncaught exception other than [Util.Transient] is raised in any
   of the threads, the following happens:

     - the thread raising the exception is aborted (all exception handlers
       are run normally, so this thread is expected to run all its cleanup
       code);

     - any threads still waiting to be started are immediately cancelled
       (they will not have run any meaningful code and don't require any
       cleanup);

     - any threads that have already run to completion are not impacted
       in any way;

     - any (sleeping) threads running concurrently with the raising thread
       are stopped, which may have a different meaning depending on where
       in the execution each thread was when it was stopped:

         - some threads will not be able to continue at all (they are
           never woken up);
         - some threads may be woken up and may be able to continue
           running for a short while but may get an error the next time
           when accessing some resource (and may be able to run the error
           handler);
         - some threads may receive an exception and be able to continue
           running for a short while.

     - any exceptions raised in/by threads that are stopped, are ignored;

     - the original exception from the first raising thread is reraised.

   The code run in these thread must _not_ assume that:
     - it will be run to completion;
     - it can run some or all of its cleanup handlers;
     - it will have had a chance to run a certain amount of its code;
     - it will even know that it was stopped.
   Depending on where and how a thread was stopped, it may be collected by
   GC without any additional code ever being run in that thread.


   There is a limit regulating how many threads can be run concurrently in
   the [Transport] module. An attempt is made to not start threads that will
   not be able to run due to this limit. This delayed starting is done for
   two reasons. First, to make the cleanup in case of an uncaught exception
   easier: if the thread was never run then there is nothing to clean up.
   Second, even though the threads themselves are extremely lightweight,
   they still consume some resources and this will add up when the number
   of threads grows to hundreds of thousands and millions.

   Not starting up all threads at once and allowing finished threads to
   be collected by GC as soon as possible can potentially reduce the memory
   requirement by gigabytes. (This is a reference to the old implementation
   that started all threads in one go and kept them all around until all
   were completed. This approach could result in running out of memory when
   syncing large number of updates.) *)

let transportStart () = Transport.logStart ()

let transportFinish () = Transport.logFinish ()

let transportItems items pRiThisRound makeAction =
  if Abort.isAll () then () else
  let (waiter, waiter_u) = Lwt.wait () in
  let outstanding = ref 0 in
  let starting () = incr outstanding in
  let completed () =
    decr outstanding;
    if !outstanding = 0 || (!outstanding = 1 && Abort.isAll ()) then begin
      (* If there is a stop request then we might not get the [completed]
         notice for the dispense loop itself, so we also stop at count 1. *)
      try Lwt.wakeup waiter_u () with Invalid_argument _ -> ()
    end
  in
  let failed e =
    try Lwt.wakeup_exn waiter_u e with Invalid_argument _ -> ()
  in
  let waitAllCompleted () =
    if !outstanding = 0 then Lwt.return () else waiter
  in

  let im = Array.length items in
  let idx = ref 0 in
  let stopDispense () = idx := im in
  let makeAction' i item =
    Lwt.try_bind
      (fun () -> starting (); makeAction i item)
      (fun () -> completed (); Lwt.return ())
      (fun ex -> stopDispense (); failed ex; Lwt.return ())
  in
  let dispenseDone =
    let c = ref 0 in (* Make sure [completed] is never called more than once *)
    fun () ->
      if (incr c; !c = 1) then completed ();
      None
  in
  let rec dispenseAction () =
    let i = !idx in
    if Abort.isAll () then begin
      stopDispense ();
      dispenseDone ()
    end else if i < im then begin
      let item = items.(i) in
      incr idx;
      if pRiThisRound item then
        Some (fun () -> makeAction' i item)
      else
        dispenseAction ()
    end else
      dispenseDone ()
  in

  let doTransportFailCleanup () =
    (* Don't start any new threads. *)
    begin try stopDispense () with _ -> () end;
    (* Stop all transfers. *)
    begin try Abort.all () with _ -> () end;
    (* Since we don't know what state the RPC protocol is in, we need
       to close the remote connection to prevent hangs on select(2)
       the next time [Lwt_main.run] is called.

       This will immediately trigger [on_close] handlers (which will
       do some resource cleanup). *)
    begin try
      match Globals.rootsInCanonicalOrder () with
      | [_; otherRoot] -> Remote.clientCloseRootConnection otherRoot
      | _ -> assert false
    with _ -> () end;
    (* Threads that were still in the middle of execution are just
       discarded and eventually collected by GC. Resources are cleaned
       up and reclaimed by [Remote.at_conn_close] handlers.

       Not all threads are stuck or purged and will continue the next
       time [Lwt_main.run] is called. Try to finish these threads now.
       This must be done in a loop since each failing thread may raise
       an uncaught exception which will end [Lwt_main.run]. We don't
       know how many threads can finish this way, so we don't know when
       to stop looping. The limit of concurrent threads is used as an
       approximation (which is probably much more than needed). *)
    let rec loop_yield n () =
      if n = 0 then Lwt.return () else Lwt.pause () >>= loop_yield (n - 1)
    in
    for _ = 1 to Transport.maxThreads () do
      try
        Lwt_main.run (loop_yield 10 ())
      with _ -> ()
    done
  in

  starting (); (* Count the dispense loop as one of the tasks to complete *)
  try
    Transport.run dispenseAction;
    Lwt_main.run (waitAllCompleted ())
  with e -> begin
    (* Cleanup procedure must never raise exceptions. Just in case,
       don't shadow the original exception. *)
    let origbt = Printexc.get_raw_backtrace () in
    let () = doTransportFailCleanup () in
    Printexc.raise_with_backtrace e origbt
  end

(**********************************************************************
                   Profile and command-line parsing
 **********************************************************************)

let coreUsageMsg =
   "Usage: " ^ Uutil.myName
 ^ " [options]\n"
 ^ "    or " ^ Uutil.myName
 ^ " root1 root2 [options]\n"
 ^ "    or " ^ Uutil.myName
 ^ " profilename [options]\n"

let shortUsageMsg =
     coreUsageMsg ^ "\n"
   ^ "For a list of options, type \"" ^ Uutil.myName ^ " -help\".\n"
   ^ "For a tutorial on basic usage, type \"" ^ Uutil.myName
   ^ " -doc tutorial\".\n"
   ^ "For other documentation, type \"" ^ Uutil.myName ^ " -doc topics\".\n"

let usageMsg = coreUsageMsg

let debug = Trace.debug "startup"

(* ---- *)

(* Determine the case sensitivity of a root (does filename FOO==foo?) *)
let architecture =
  Remote.registerRootCmd
    "architecture"
    Umarshal.unit
    Umarshal.(prod3 bool bool bool id id)
    (fun (_,()) -> return (Sys.win32, Osx.isMacOSX, Sys.cygwin))

(* During startup the client determines the case sensitivity of each root.
   If any root is case insensitive, all roots must know this -- it's
   propagated in a pref.  Also, detects HFS (needed for resource forks) and
   Windows (needed for permissions) and does some sanity checking. *)
let validateAndFixupPrefs () =
  Props.validatePrefs();
  Globals.allRootsMap (fun r -> architecture r ()) >>= (fun archs ->
  let someHostIsRunningWindows =
    List.exists (fun (isWin, _, _) -> isWin) archs in
  let allHostsAreRunningWindows =
    List.for_all (fun (isWin, _, _) -> isWin) archs in
  let someHostIsRunningCygwin =
    List.exists (fun (_, _, isCyg) -> isCyg) archs in
  let someHostRunningOsX =
    List.exists (fun (_, isOSX, _) -> isOSX) archs in
  let someHostIsCaseInsensitive =
    someHostIsRunningWindows || someHostRunningOsX || someHostIsRunningCygwin in
  if Prefs.read Globals.fatFilesystem then begin
    Prefs.overrideDefault Props.permMask 0;
    Prefs.overrideDefault Props.dontChmod true;
    Prefs.overrideDefault Case.caseInsensitiveMode `True;
    Prefs.overrideDefault Fileinfo.allowSymlinks `False;
    Prefs.overrideDefault Fileinfo.ignoreInodeNumbers true
  end;
  Case.init someHostIsCaseInsensitive someHostRunningOsX;
  Props.init (someHostIsRunningWindows || someHostIsRunningCygwin);
  Osx.init someHostRunningOsX;
  Fileinfo.init someHostIsRunningWindows;
  Prefs.set Globals.someHostIsRunningWindows someHostIsRunningWindows;
  Prefs.set Globals.allHostsAreRunningWindows allHostsAreRunningWindows;
  if repeatWatcher () then Prefs.set Fswatch.useWatcher true;
  Features.validateEnabled ();
  return ())

(* ---- *)

type profileInfo = {roots:string list; label:string option; key:string option}

let profileKeymap = Array.make 10 None

let provideProfileKey filename k profile info =
  try
    let i = int_of_string k in
    if 0<=i && i<=9 then
      match profileKeymap.(i) with
        None -> profileKeymap.(i) <- Some(profile,info)
      | Some(otherProfile,_) ->
          raise (Util.Fatal
            ("Error scanning profile "^
                filename ^":\n"
             ^ "shortcut key "^k^" is already bound to profile "
             ^ otherProfile))
    else
      raise (Util.Fatal
        ("Error scanning profile "^ filename ^":\n"
         ^ "Value of 'key' preference must be a single digit (0-9), "
         ^ "not " ^ k))
  with Failure _ -> raise (Util.Fatal
    ("Error scanning profile "^ filename ^":\n"
     ^ "Value of 'key' preference must be a single digit (0-9), "
     ^ "not " ^ k))

let profilesAndRoots = ref []

let scanProfiles () =
  Os.createUnisonDir ();
  Array.iteri (fun i _ -> profileKeymap.(i) <- None) profileKeymap;
  profilesAndRoots :=
    (List.filter_map
       (fun f ->
          let f = Filename.chop_suffix f ".prf" in
          let filename = Prefs.profilePathname f in
          let prefs =
            try Some (Prefs.readAFile f) with
            | Util.Fatal s -> begin
                Util.warn ("Error when reading list of profiles.\n"
                         ^ "Skipping file with error: "
                         ^ filename
                         ^ "\n\n" ^ s);
                None end in
          match prefs with
          | None -> None
          | Some prefs ->
          let fileContents = List.map (fun (_, n, v) -> (n, v)) prefs in
          let roots =
            List.map snd
              (List.filter (fun (n, _) -> n = "root") fileContents) in
          let label =
            try Some(List.assoc "label" fileContents)
            with Not_found -> None in
          let key =
            try Some (List.assoc "key" fileContents)
            with Not_found -> None in
          let info = {roots=roots; label=label; key=key} in
          (* If this profile has a 'key' binding, put it in the keymap *)
          (try
             let k = List.assoc "key" fileContents in
             provideProfileKey filename k f info
           with Not_found -> ());
          Some (f, info))
       (List.filter (fun name -> not (   Util.startswith name ".#"
                                          || Util.startswith name Os.tempFilePrefix))
          (Files.ls Util.unisonDir "*.prf")))

(* ---- *)

let initRoots displayWaitMessage termInteract =
  (* The following step contacts the server, so warn the user it could take
     some time *)
  if not (Prefs.read contactquietly || Prefs.read Trace.terse) then
    displayWaitMessage();

  (* Canonize the names of the roots, sort them (with local roots first),
     and install them in Globals. *)
  Lwt_main.run (Globals.installRoots termInteract);

  Files.processCommitLogs ();

  Update.storeRootsName ();

  let hasRemote =
    match Globals.rootsInCanonicalOrder () with
    | _ :: (Remote _, _) :: [] -> true
    | _ -> false in
  if
    hasRemote && not (Prefs.read contactquietly || Prefs.read Trace.terse)
  then
    Trace.status (Printf.sprintf "Connected [%s]\n"
      (Util.replacesubstring (Update.getRootsName()) ", " " -> "));

  debug (fun() ->
       Printf.eprintf "Roots: \n";
       List.iter (fun clr -> Printf.eprintf "        %s\n" clr)
         (Globals.rawRoots ());
       Printf.eprintf "  i.e. \n";
       List.iter (fun clr -> Printf.eprintf "        %s\n"
                        (Clroot.clroot2string (Clroot.parseRoot clr)))
         (Globals.rawRoots ());
       Printf.eprintf "  i.e. (in canonical order)\n";
       List.iter (fun r ->
                        Printf.eprintf "       %s\n" (root2string r))
         (Globals.rootsInCanonicalOrder());
       Printf.eprintf "\n");

  (* Expand any "wildcard" paths [with final component *] *)
  Globals.expandWildcardPaths ();

  Lwt_main.run
    (validateAndFixupPrefs () >>=
     Globals.propagatePrefs);

  (* Initializes some backups stuff according to the preferences just loaded from the profile.
     Important to do it here, after prefs are propagated, because the function will also be
     run on the server, if any. Also, this should be done each time a profile is reloaded
     on this side, that's why it's here. *)
  Stasher.initBackups ()

(* ---- *)

let makeTempDir pattern =
  let path = Filename.temp_file pattern "" in
  System.unlink path; (* Remove file created by [temp_file]... *)
  System.mkdir path 0o755; (* ... and create a dir instead. *)
  path ^ Filename.dir_sep


(* Roots given on the command line *)
let cmdLineRawRoots = ref []

let clearClRoots () = cmdLineRawRoots := []

(* BCP: WARNING: Some of the code from here is duplicated in uimacbridge...! *)
let initPrefs ~profileName ~promptForRoots ?(prepDebug = fun () -> ()) () =
  Globals.setRootsInitialized false;
  (* Restore prefs to their default values *)
  Prefs.resetToDefaults ();
  (* Clear out any roots left from a previous profile. They can't remain
     hanging around if [initPrefs] for the new profile receives an exception
     before fully completing. *)
  Globals.uninstallRoots ();
  Globals.setRawRoots !cmdLineRawRoots;

  (* Tell the preferences module the name of the profile *)
  Prefs.setProfileName (Some profileName);

  (* Check whether the -selftest flag is present on the command line *)
  let testFlagPresent =
    Util.StringMap.mem runTestsPrefName (Prefs.scanCmdLine usageMsg) in

  (* If the -selftest flag is present, then we skip loading the preference file.
     (This is prevents possible confusions where settings from a preference
     file could cause unit tests to fail.) *)
  if not testFlagPresent then begin
    (* If the profile does not exist, create an empty one (this should only
       happen if the profile is 'default', since otherwise we will already
       have checked that the named one exists). *)
    if not(System.file_exists (Prefs.profilePathname profileName)) then
      Prefs.addComment "Unison preferences file";

    (* Load the profile *)
    (debug (fun() -> Util.msg "about to load prefs");
     Prefs.loadTheFile());

    (* Now check again that the -selftest flag has not been set, and barf otherwise *)
    if Prefs.read runtests then raise (Util.Fatal
      "The 'test' flag should only be given on the command line")
  end;

  if Prefs.read Trace.debugmods <> [] then prepDebug ();

  (* Parse the command line.  This will override settings from the profile. *)
  (* JV (6/09): always reparse the command line *)
  if true (*!firstTime*) then begin
    debug (fun() -> Util.msg "about to parse command line");
    Prefs.parseCmdLine usageMsg;
  end;

  (* Turn on GC messages, if the '-debug gc' flag was provided *)
  Gc.set {(Gc.get ()) with Gc.verbose = if Trace.enabled "gc" then 0x43F else 0};

  (* Install dummy roots and backup directory if we are running self-tests *)
  if Prefs.read runtests then begin
    let tmpdir = makeTempDir "unisontest" in
      if Globals.rawRoots() = [] then
        Prefs.loadStrings [
          "root = " ^ tmpdir ^ "a";
          "root = " ^ tmpdir ^ "b";
          "logfile = " ^ tmpdir ^ "unison.log";
        ];
      if (Prefs.read Stasher.backupdir) = "" then
        Prefs.loadStrings [ "backupdir = " ^ tmpdir ^ "backup" ]
  end;

  (* Print the preference settings *)
  debug (fun() -> Prefs.dumpPrefsToStderr() );

  Trace.logonly (Printf.sprintf "\n%s log started at %s\n\n"
    (String.capitalize_ascii Uutil.myNameAndVersion)
    (Util.time2string (Unix.gettimeofday ())));

  (* If no roots are given either on the command line or in the profile,
     ask the user *)
  if Globals.rawRoots() = [] then begin
    (* Ask the user for the roots *)
    match promptForRoots () with
    | None -> raise (Util.Fatal "no roots given on command line or in profile")
    | Some (r1, r2) ->
        begin
          (* Remember them for this run, ordering them so that the first
             will come out on the left in the UI *)
          Globals.setRawRoots [r1; r2];
          (* Save them in the current profile *)
          ignore (Prefs.add "root" r1);
          ignore (Prefs.add "root" r2)
        end
  end;

  Trace.logonly "Roots:\n";
  Globals.rawRoots () |> List.iter
    (fun s -> Trace.logonly "  "; Trace.logonly s; Trace.logonly "\n");
  Trace.logonly "\n";

  (* Parse the roots to validate them *)
  let parsedRoots =
    try Globals.parsedClRawRoots () with
    | Invalid_argument s | Util.Fatal s | Prefs.IllegalValue s ->
        raise (Util.Fatal ("There's a problem with one of the roots:\n" ^ s))
  in

  (* Check to be sure that there is at most one remote root *)
  let numRemote =
    List.fold_left
      (fun n (r : Clroot.clroot) -> match r with
        ConnectLocal _ -> n | ConnectByShell _ | ConnectBySocket _ -> n+1)
      0
      parsedRoots in
      if numRemote > 1 then
        raise(Util.Fatal "cannot synchronize more than one remote root");

  Recon.checkThatPreferredRootIsValid();

  (* If both roots are local, disable the xferhint table to save time *)
  if numRemote = 0 then Prefs.set Xferhint.xferbycopying false;

  (* If no paths were specified, then synchronize the whole replicas *)
  if Prefs.read Globals.paths = [] then Prefs.set Globals.paths [Path.empty];

  Globals.setRootsInitialized true

let connectRoots ?termInteract ~displayWaitMessage () =
  let numRoots = List.length (Globals.rawRoots ()) in
  if Globals.rootsInitialized () && numRoots > 1 then
  let numConn = ref 0 in
  Lwt_main.run (Globals.allRootsIter
    (fun r -> Remote.isRootConnected r >>= fun c -> if c then incr numConn; Lwt.return ()));
  if !numConn < numRoots then initRoots displayWaitMessage termInteract

(**********************************************************************
                       Common startup sequence
 **********************************************************************)

let anonymousArgs =
  Prefs.createStringList "rest"
    ~category:(`Internal `Other)
    "*roots or profile name" ""

let testServer =
  Prefs.createBool "testserver" false
    ~category:(`Advanced `Remote)
    ~cli_only:true
    "exit immediately after the connection to the server"
    ("Setting this flag on the command line causes Unison to attempt to "
     ^ "connect to the remote server and, if successful, print a message "
     ^ "and immediately exit.  Useful for debugging installation problems. "
     ^ "Should not be set in preference files.")

(* For backward compatibility *)
let _ = Prefs.alias testServer "testServer"

(* ---- *)

let uiInitClRootsAndProfile ?(prepDebug = fun () -> ()) () =
  (* Make sure we have a directory for archives and profiles *)
  Os.createUnisonDir();

  let args = Prefs.scanCmdLine usageMsg in
  begin
    try if Util.StringMap.find "debug" args <> [] then prepDebug ()
    with Not_found -> ()
  end;

  (* Extract any command line profile or roots *)
  match begin
    try
      match Util.StringMap.find "rest" args with
      | [] -> Ok None
      | [profile] -> Ok (Some profile)
      | [root2;root1] -> Ok (cmdLineRawRoots := [root1;root2]; None)
      | [root2;root1;profile] ->
          Ok (cmdLineRawRoots := [root1;root2]; Some profile)
      | _ ->
          Error (Printf.sprintf
                   "%s was invoked incorrectly (too many roots)" Uutil.myName)
    with Not_found -> Ok None
  end with
  | Error _ as e -> e
  | Ok clprofile ->
      debug (fun () ->
        (* Print header for debugging output *)
        Printf.eprintf "%s, version %s\n\n" Uutil.myName Uutil.myVersion;
        Util.msg "initializing UI";

        (match clprofile with
         | None -> Util.msg "No profile given on command line"
         | Some s -> Printf.eprintf "Profile '%s' given on command line" s);
        (match !cmdLineRawRoots with
         | [] -> Util.msg "No roots given on command line"
         | [root1;root2] ->
             Printf.eprintf "Roots '%s' and '%s' given on command line"
               root1 root2
         | _ -> assert false));

      match clprofile with
      | None when !cmdLineRawRoots = [] ->
          (* Ask the user to choose a profile or create a new one. *)
          Ok None
      | None ->
          (* Roots given on command line. The profile should be the default. *)
          Ok (Some "default")
      | Some n ->
          let f = Prefs.profilePathname n in
          if not (System.file_exists f)
          then Error (Printf.sprintf
                        "Profile '%s' does not exist (looking for file %s)"
                        n f)
          else Ok (Some n)

(* Exit codes *)
let perfectExit = 0   (* when everything's okay *)
let skippyExit  = 1   (* when some items were skipped, but no failure occurred *)
let failedExit  = 2   (* when there's some non-fatal failure *)
let fatalExit   = 3   (* when fatal failure occurred *)
let exitCode = function
    (false, false) -> 0
  | (true, false)  -> 1
  | _              -> 2
(* (anySkipped?, anyFailure?) -> exit code *)

(**********************************************************************
                   Unified Sync-Session Controller
 **********************************************************************)

module Session = struct
  type direction_change =
    | DirLeftToRight
    | DirRightToLeft
    | DirMerge
    | DirSkip
    | DirRevert
    | DirNewer
    | DirOlder
    | DirChanged
    | DirInvert

  type item_summary = {
    updates_to_do : int;
    skipped : int;
    bytes_to_root1 : Uutil.Filesize.t;
    bytes_to_root2 : Uutil.Filesize.t;
    total_bytes : Uutil.Filesize.t;
  }

  type scan_result = {
    items : Common.reconItem list;
    any_equal_updates : bool;
    dangerous_paths : Path.t list;
    found_archives : bool;
  }

  type progress_event = {
    index : int;
    path : Path.t;
    item_bytes_transferred : Uutil.Filesize.t;
    item_bytes_total : Uutil.Filesize.t;
    total_items_transferred : int;
    total_items_to_transfer : int;
    total_bytes_transferred : Uutil.Filesize.t;
    total_bytes_to_transfer : Uutil.Filesize.t;
    percent : float;
    rate_bytes_per_sec : float;
    eta : string;
    entry_path : string; (* May be inside the directory at [path] *)
    entries_done : int;  (* Files, links and directories, unlike items *)
    entries_total : int;
  }

  type item_outcome =
    | ItemSucceeded of { index : int; path : Path.t; partial : bool }
    | ItemFailed of { index : int; path : Path.t; error : string }

  type propagate_result = {
    transferred : int;
    skipped : int;
    failed_paths : (Path.t * string) list;
    partial_paths : Path.t list;
    not_started : int;
    aborted : bool;
  }

  let summarize items =
    let updates_to_do, skipped, bytes_to_root1, bytes_to_root2 =
      List.fold_left
        (fun (howmany, skipped, bytes1, bytes2) ri ->
          if Common.problematic ri then
            (howmany, skipped + 1, bytes1, bytes2)
          else
            let b1, b2 =
              match ri.replicas with
              | Problem _ -> (bytes1, bytes2)
              | Different { direction; _ } -> (
                  match direction with
                  | Conflict _ | Merge -> (bytes1, bytes2)
                  | Replica1ToReplica2 ->
                      (bytes1, Uutil.Filesize.add (Common.riLength ri) bytes2)
                  | Replica2ToReplica1 ->
                      (Uutil.Filesize.add (Common.riLength ri) bytes1, bytes2))
            in
            (howmany + 1, skipped, b1, b2))
        (0, 0, Uutil.Filesize.zero, Uutil.Filesize.zero)
        items
    in
    let total_bytes =
      List.fold_left
        (fun acc ri -> Uutil.Filesize.add (Common.riLength ri) acc)
        Uutil.Filesize.zero items
    in
    { updates_to_do; skipped; bytes_to_root1; bytes_to_root2; total_bytes }

  let apply_direction change ri =
    match change with
    | DirLeftToRight -> (
        match ri.replicas with
        | Different diff -> diff.direction <- Replica1ToReplica2; true
        | Problem _ -> false)
    | DirRightToLeft -> (
        match ri.replicas with
        | Different diff -> diff.direction <- Replica2ToReplica1; true
        | Problem _ -> false)
    | DirMerge -> (
        match ri.replicas with
        | Different diff -> diff.direction <- Merge; true
        | Problem _ -> false)
    | DirSkip -> (
        match ri.replicas with
        | Different { direction = Conflict _; _ } -> true
        | Different diff -> diff.direction <- Conflict "skip requested"; true
        | Problem _ -> false)
    | DirRevert -> (
        match ri.replicas with
        | Different _ -> Recon.revertToDefaultDirection ri; true
        | Problem _ -> false)
    | DirNewer -> (
        match ri.replicas with
        | Different { direction = Conflict _; _ } ->
            Recon.setDirection ri `Newer `Force; true
        | Different _ ->
            Recon.setDirection ri `Newer `Prefer; true
        | Problem _ -> false)
    | DirOlder -> (
        match ri.replicas with
        | Different { direction = Conflict _; _ } ->
            Recon.setDirection ri `Older `Force; true
        | Different _ ->
            Recon.setDirection ri `Older `Prefer; true
        | Problem _ -> false)
    | DirChanged -> (
        match ri.replicas with
        | Different ({ rc1; rc2; _ } as diff)
          when rc1.status = `Modified && rc2.status = `PropsChanged ->
            diff.direction <- Replica1ToReplica2; true
        | Different ({ rc1; rc2; _ } as diff)
          when rc1.status = `PropsChanged && rc2.status = `Modified ->
            diff.direction <- Replica2ToReplica1; true
        | Different _ -> false
        | Problem _ -> false)
    | DirInvert -> (
        match ri.replicas with
        | Different ({ direction = Replica1ToReplica2; _ } as diff) ->
            diff.direction <- Replica2ToReplica1; true
        | Different ({ direction = Replica2ToReplica1; _ } as diff) ->
            diff.direction <- Replica1ToReplica2; true
        | Different _ -> false
        | Problem _ -> false)

  let unlock_archives () =
    Lwt_main.run (Update.unlockArchives ())

  let with_archive_locks f =
    Fun.protect ~finally:unlock_archives f

  let close_session () =
    (try unlock_archives () with _ -> ());
    (try
       match Globals.rootsInCanonicalOrder () with
       | [_; otherRoot] -> Remote.clientCloseRootConnection otherRoot
       | _ -> ()
     with _ -> ());
    Globals.uninstallRoots ();
    Prefs.setProfileName None;
    Globals.setRootsInitialized false

  let finalize_roots_and_connect ~displayWaitMessage () =
    let parsedRoots =
      try Globals.parsedClRawRoots () with
      | Invalid_argument s | Util.Fatal s | Prefs.IllegalValue s ->
          raise (Util.Fatal ("There's a problem with one of the roots:\n" ^ s))
    in
    let numRemote =
      List.fold_left
        (fun n (r : Clroot.clroot) ->
          match r with
          | ConnectLocal _ -> n
          | ConnectByShell _ | ConnectBySocket _ -> n + 1)
        0 parsedRoots
    in
    if numRemote > 1 then
      raise (Util.Fatal "cannot synchronize more than one remote root");
    Recon.checkThatPreferredRootIsValid ();
    if numRemote = 0 then Prefs.set Xferhint.xferbycopying false;
    if Prefs.read Globals.paths = [] then Prefs.set Globals.paths [Path.empty];
    Globals.setRootsInitialized true;
    connectRoots ~displayWaitMessage ();
    Lwt_main.run (Update.checkReplicaRoots ~opening:true ())

  let open_profile ?(displayWaitMessage = fun () -> ()) profileName =
    close_session ();
    let f = Prefs.profilePathname profileName in
    if not (System.file_exists f) then
      raise
        (Util.Fatal
           (Printf.sprintf "Profile '%s' does not exist (looking for file %s)"
              profileName f));
    Prefs.resetToDefaults ();
    Globals.uninstallRoots ();
    Prefs.setProfileName (Some profileName);
    Prefs.loadTheFile ();
    if List.length (Globals.rawRoots ()) <> 2 then
      raise
        (Util.Fatal
           (Printf.sprintf "Profile '%s' must define exactly two roots"
              profileName));
    finalize_roots_and_connect ~displayWaitMessage ()

  let open_roots ?(displayWaitMessage = fun () -> ()) ?(prefs = []) root1 root2 =
    close_session ();
    Prefs.resetToDefaults ();
    Globals.uninstallRoots ();
    Prefs.setProfileName None;
    Globals.setRawRoots [root1; root2];
    if prefs <> [] then Prefs.loadStrings prefs;
    finalize_roots_and_connect ~displayWaitMessage ()

  let scan ?wantWatcher ?(pathsOpt = None) ?on_status ?(on_phase=ignore) ~displayWaitMessage () =
    connectRoots ~displayWaitMessage ();
    Trace.status "Looking for changes";
    on_phase `Loading;
    let onRoot root = on_phase (`Scanning root) in
    let updates =
      Uutil.withUpdateStatusPrinter on_status
        (fun () -> Update.findUpdates ?wantWatcher ~onRoot pathsOpt)
    in
    on_phase `Reconciling;
    let items, any_equal_updates, dangerous_paths =
      (* A directory installed as one item can replace an existing file.
         Never install a subset after a Windows scan error, e.g. two
         children mapping to one name. Independent items can still sync. *)
      let allowPartial = not (Prefs.read Globals.someHostIsRunningWindows) in
      Recon.reconcileAll ~allowPartial updates
    in
    let found_archives = Update.foundArchives () in
    if not found_archives || (items = [] && Prefs.read repeat = `NoRepeat) then begin
      on_phase `Saving;
      Update.commitUpdates ~keepLocks:(items <> []) ()
    end;
    { items; any_equal_updates; dangerous_paths; found_archives }

  type state_item = {
    ri : Common.reconItem;
    mutable bytes_transferred : Uutil.Filesize.t;
    bytes_to_transfer : Uutil.Filesize.t;
    mutable entries_done : int;
    entries : int;
  }

  (* What one action covers. Replacing or deleting a directory counts
     everything in it, a change of properties or a merge only itself. *)
  let rec entry_count ri =
    let count from_rc to_rc =
      max 1 (fst (if from_rc.typ = `ABSENT then to_rc.size else from_rc.size))
    in
    match ri.replicas with
    | Problem _ -> 0
    (* The rename and what else changed in the folder *)
    | Different { edits = Some { inside = _ :: _; _ }; direction = (Replica1ToReplica2 | Replica2ToReplica1) as dir; _ } ->
        List.fold_left (fun n ri -> n + entry_count ri) 1 (Common.editsInside dir ri)
    | Different { rc1 = { status = `Unchanged | `PropsChanged; _ };
                  rc2 = { status = `Unchanged | `PropsChanged; _ }; _ } -> 1
    | Different { rc1; rc2; direction; _ } ->
        match direction with
        | Replica1ToReplica2 -> count rc1 rc2
        | Replica2ToReplica1 -> count rc2 rc1
        | Merge -> 1
        | Conflict _ -> 0

  let propagate
      ?(on_progress = fun _ -> ())
      ?(on_item_done = fun _ -> ())
      ?(verify_merge = fun _ _ -> true)
      ?(wrap_transport = fun f -> f ())
      ?(abort_requested = fun () -> false)
      ?(poll_abort = fun () -> ())
      ?(commit_archive = true)
      reconItemList =
    (* Also if nothing is left to do, or the last counts would be reported *)
    Discard.start ();
    Lwt_main.run (Update.checkReplicaRoots ());
    let summary = summarize reconItemList in
    if summary.updates_to_do = 0 then begin
      if commit_archive && Update.foundArchives () && Prefs.read repeat = `NoRepeat
      then
        Update.commitUpdates ();
      {
        transferred = 0;
        skipped = summary.skipped;
        failed_paths = [];
        partial_paths = [];
        not_started = 0;
        aborted = false;
      }
    end else begin
      Abort.reset ();
      let items =
        Array.map
          (fun ri ->
            {
              ri;
              bytes_transferred = Uutil.Filesize.zero;
              bytes_to_transfer = Common.riLength ri;
              entries_done = 0;
              entries = entry_count ri;
            })
          (Array.of_list reconItemList)
      in
      let total_items_transferred = ref 0 in
      let total_items_to_transfer = Array.length items - summary.skipped in
      let total_bytes_transferred = ref Uutil.Filesize.zero in
      let total_bytes_to_transfer = summary.total_bytes in
      let total_to_transfer =
        Uutil.Filesize.(
          add total_bytes_to_transfer (ofInt total_items_to_transfer))
      in
      let entries_total =
        Array.fold_left (fun n item -> n + item.entries) 0 items in
      let entries_done = ref 0 in
      let entry_path = ref "" in
      let finish_entries item n =
        let n = min n (item.entries - item.entries_done) in
        item.entries_done <- item.entries_done + n;
        entries_done := !entries_done + n
      in
      let sta = Stats.init total_bytes_to_transfer in
      let emit_progress idx bytes =
        let item = items.(idx) in
        item.bytes_transferred <-
          Uutil.Filesize.add item.bytes_transferred bytes;
        total_bytes_transferred :=
          Uutil.Filesize.add !total_bytes_transferred bytes;
        let total_transferred =
          Uutil.Filesize.(
            add !total_bytes_transferred (ofInt !total_items_transferred))
        in
        let percent =
          Uutil.Filesize.percentageOfTotalSize total_transferred
            total_to_transfer
        in
        let now = Unix.gettimeofday () in
        Stats.update sta now !total_bytes_transferred;
        let rate = Stats.avgRate1 sta in
        let eta =
          if percent <= 0. then "--:--"
          else if percent >= 100. then "00:00:00"
          else if Float.is_nan rate then "--:--"
          else Stats.eta sta "--:--"
        in
        on_progress
          {
            index = idx;
            path = item.ri.path1;
            item_bytes_transferred = item.bytes_transferred;
            item_bytes_total = item.bytes_to_transfer;
            total_items_transferred = !total_items_transferred;
            total_items_to_transfer;
            total_bytes_transferred = !total_bytes_transferred;
            total_bytes_to_transfer;
            percent;
            rate_bytes_per_sec = rate;
            eta;
            entry_path = !entry_path;
            entries_done = !entries_done;
            entries_total;
          }
      in
      let show_progress i bytes _dbg =
        emit_progress (Uutil.File.toLine i) bytes
      in
      let show_entry id ev =
        let i = Uutil.File.toLine id in
        begin match ev with
        | `Start path -> entry_path := path
        | `Done -> finish_entries items.(i) 1
        end;
        emit_progress i Uutil.Filesize.zero
      in
      let failed_paths = ref [] in
      let partial_paths = ref [] in
      let not_started = ref (Array.length items) in
      let progress_item i =
        incr total_items_transferred;
        finish_entries items.(i) max_int;
        emit_progress i Uutil.Filesize.zero
      in
      let ui_wrapper i item =
        Lwt.try_bind
          (fun () ->
            decr not_started;
            if not (Common.problematic item.ri) then
              show_entry (Uutil.File.ofLine i) (`Start (Path.toString item.ri.path1));
            Transport.transportItem item.ri (Uutil.File.ofLine i) verify_merge)
          (fun () ->
            let not_skip = not (Common.problematic item.ri) in
            let is_partial = Common.partiallyProblematic item.ri && not_skip in
            if is_partial then partial_paths := item.ri.path1 :: !partial_paths;
            if not_skip then begin
              progress_item i;
              on_item_done
                (ItemSucceeded
                   { index = i; path = item.ri.path1; partial = is_partial })
            end;
            Lwt.return ())
          (fun e ->
            if not (Common.problematic item.ri) then progress_item i;
            match e with
            | Util.Transient s ->
                let rem =
                  Uutil.Filesize.sub item.bytes_to_transfer
                    item.bytes_transferred
                in
                if rem <> Uutil.Filesize.zero then emit_progress i rem;
                failed_paths := (item.ri.path1, s) :: !failed_paths;
                on_item_done
                  (ItemFailed { index = i; path = item.ri.path1; error = s });
                Lwt.return ()
            | _ -> Lwt.fail e)
      in
      Uutil.withProgressPrinter show_progress
        (fun () -> Uutil.withEntryPrinter show_entry
        (fun () ->
          transportStart ();
          wrap_transport (fun () ->
              (* transportStart resets Abort. Honor cancellation queued
                 during root checks before starting even a one-item job. *)
              poll_abort ();
              transportItems items
                (fun { ri; _ } -> not (Common.isDeletion ri))
                ui_wrapper;
              if not (Abort.isAll ()) &&
                 Array.exists (fun { ri; _ } -> Common.isDeletion ri) items then begin
                Lwt_main.run (Update.checkReplicaRoots ());
                poll_abort ();
                transportItems items
                  (fun { ri; _ } -> Common.isDeletion ri)
                  ui_wrapper
              end);
          transportFinish ()));
      if commit_archive then begin
        if not (Prefs.read Trace.terse) then
          Trace.status "Saving synchronizer state";
        Update.commitUpdates ()
      end;
      let failed = List.rev !failed_paths in
      let partial = List.rev !partial_paths in
      let failures = List.length failed in
      let transferred = max 0 (summary.updates_to_do - !not_started - failures) in
      {
        transferred;
        skipped = summary.skipped;
        failed_paths = failed;
        partial_paths = partial;
        not_started = !not_started;
        aborted = Abort.isAll () || abort_requested ();
      }
    end
end

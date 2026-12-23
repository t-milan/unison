(* Unison file synchronizer: src/globals.ml *)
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

let debug = Trace.debug "globals"

(*****************************************************************************)
(*                          ROOTS and PATHS                                  *)
(*****************************************************************************)

let rawroots =
  Prefs.createStringList "root"
    ~category:(`Basic `Sync)
    "root of a replica (should be used exactly twice)"
    ("Each use of this preference names the root of one of the replicas "
     ^ "for Unison to synchronize.  Exactly two roots are needed, so normal "
     ^ "modes of usage are either to give two values for \\verb|root| in the "
     ^ "profile, or to give no values in the profile and provide two "
     ^ "on the command line.  "
     ^ "Details of the syntax of roots can be found in "
     ^ "\\sectionref{roots}{Roots}.\n\n"
     ^ "The two roots can be given in either order; Unison will sort them "
     ^ "into a canonical order before doing anything else.  It also tries to "
     ^ "`canonize' the machine names and paths that appear in the roots, so "
     ^ "that, if Unison is invoked later with a slightly different name "
     ^ "for the same root, it will be able to locate the correct archives.")

let setRawRoots l = Prefs.set rawroots (List.rev l)

let rawRoots () = List.rev (Prefs.read rawroots)

module State = struct
  type t = {
    mutable rootsInitialized : bool;
    mutable theroots : Common.root list;
    mutable labeledRoots : (Fspath.t * (Drive_label.t * string)) list;
    mutable parsedClrootCache : (string list * Clroot.clroot list) list;
  }

  let create () = { rootsInitialized = false; theroots = []; labeledRoots = []; parsedClrootCache = [] }
  let key : t Domain.DLS.key = Domain.DLS.new_key create
  let current () = Domain.DLS.get key

  let with_state st f =
    let prev = Domain.DLS.get key in
    Domain.DLS.set key st;
    Fun.protect ~finally:(fun () -> Domain.DLS.set key prev) f

  let clear_roots st =
    st.theroots <- [];
    st.labeledRoots <- [];
    st.parsedClrootCache <- []

  let reset st =
    clear_roots st;
    st.rootsInitialized <- false
end

let rootsInitialized () = (State.current ()).rootsInitialized
let setRootsInitialized value = (State.current ()).rootsInitialized <- value

let parsedClRawRoots () =
  let st = State.current () in
  let key = Prefs.read rawroots in
  match List.assq_opt key st.parsedClrootCache with
  | Some x -> x
  | None -> let x = List.map Clroot.parseRoot (rawRoots ()) in
            st.parsedClrootCache <- (key, x) :: st.parsedClrootCache; x

let wrongNumRootsExn roots =
  Util.Fatal (Printf.sprintf "Wrong number of roots: \
    2 expected, but %d provided (%s)\n(Maybe you specified \
    roots both on the command line and in the profile?)"
    (List.length roots)
    (String.concat ", " roots))

let rawRootPair () =
  match rawRoots () with
    [r1; r2] -> (r1, r2)
  | roots    -> raise (wrongNumRootsExn roots)

let uninstallRoots () = State.clear_roots (State.current ())

let labeledPath fspath =
  Option.map snd (List.assoc_opt fspath (State.current ()).labeledRoots)

let checkDriveLabels () =
  match (State.current ()).labeledRoots with
  | [] -> ()
  | roots ->
      let drives = Drive_label.drives () in
      List.iter (fun (_, (drive, _)) -> Drive_label.check drives drive) roots

open Lwt
let installRoots termInteract =
  let () = uninstallRoots () in (* Clear out potential old roots *)
  let roots = rawRoots () in
  if List.length roots <> 2 then raise (wrongNumRootsExn roots);
  let drives = lazy (Drive_label.drives ()) in
  let labeled = ref [] in
  List.fold_right
    (fun r cont ->
       let parsed = Clroot.parseRoot r in
       let resolved = match parsed with
         | Clroot.ConnectLocal (Some path) when Sys.win32 -> Drive_label.resolve drives path
         | _ -> None in
       let target = match resolved with
         | Some (_, path) -> Clroot.ConnectLocal (Some path)
         | None -> parsed in
       Remote.canonizeRoot r target termInteract
       >>= (fun r' ->
       Option.iter (fun (drive, _) ->
         let f = snd r' in
         let name = Drive_label.archive_path drive (Fspath.toString f) in
         labeled := (f, (drive, name)) :: !labeled) resolved;
       cont >>= (fun l ->
       return (r' :: l))))
    roots (return []) >>= (fun roots' ->
  let () = match roots' with
           | [r1; r2] when r1 = r2 ->
               raise (Util.Fatal (Printf.sprintf
                   ("That's no good, the roots appear to be the same! Here's "
                 ^^ "what I found:\nFirst root: %s\nSecond root: %s")
                   (Common.root2string r1) (Common.root2string r2)))
           | _ -> ()
  in
  (State.current ()).theroots <- roots';
  (State.current ()).labeledRoots <- !labeled;
  Negotiate.features (Common.sortRoots roots') >>=
  return)

let roots () =
  match (State.current ()).theroots with
    [root1;root2] -> (root1,root2)
  | _ -> assert false

let rootsList() = (State.current ()).theroots

let rootsInCanonicalOrder() = Common.sortRoots ((State.current ()).theroots)

let localRoot () = List.hd (rootsInCanonicalOrder ())

let reorderCanonicalListToUsersOrder l =
  if rootsList() = rootsInCanonicalOrder() then l
  else List.rev l

let rec nice_rec i
  : unit Lwt.t =
  if i <= 0 then
    Lwt.return ()
  else
    Lwt.pause () >>= (fun () -> nice_rec (i - 1))

(* [nice r] yields 5 times on local roots [r] to give processes
   corresponding to remote roots a chance to run *)
let nice r =
  if List.exists (fun r -> fst r <> Local) (rootsList ()) && fst r = Local then
    nice_rec 5
  else
    Lwt.return ()

let allRootsIter f =
  Lwt_util.iter
    (fun r -> nice r >>= (fun () -> f r)) (rootsInCanonicalOrder ())

let allRootsIter2 f l =
  let l = List.combine (rootsList ()) l in
  Lwt_util.iter (fun (r, v) -> nice r >>= (fun () -> f r v))
    (List.sort (fun (r, _) (r', _) -> Common.compareRoots r r') l)

let allRootsMap f =
  Lwt_util.map
    (fun r -> nice r >>= (fun () -> f r >>= (fun v -> return (r, v))))
    (rootsInCanonicalOrder ()) >>= (fun l ->
      return (List.map snd (reorderCanonicalListToUsersOrder l)))

let allRootsMapWithWaitingAction f wa =
  Lwt_util.map_with_waiting_action
    (fun r -> nice r >>= (fun () -> f r >>= (fun v -> return (r, v))))
    (fun r -> wa r)
    (rootsInCanonicalOrder ()) >>= (fun l ->
      return (List.map snd (reorderCanonicalListToUsersOrder l)))

let paths =
  Prefs.create "path" []
    ~category:(`Basic `Sync)
    "path to synchronize"
    ("When no \\verb|path| preference is given, Unison will simply synchronize "
     ^ "the two entire replicas, beginning from the given pair of roots.  "
     ^ "If one or more \\verb|path| preferences are given, then Unison will "
     ^ "synchronize only these paths and their children.  (This is useful "
     ^ "for doing a fast sync of just one directory, for example.)  "
     ^ "Note that {\\tt path} preferences are interpreted literally---they "
     ^ "are not regular expressions.")
    (fun oldpaths string -> List.append oldpaths [Path.fromString string])
    (fun l -> List.map Path.toString l)
    Umarshal.(list Path.m)

(* FIX: this does weird things in case-insensitive mode... *)
let globPath lr p =
  let p = Path.forceLocal p in
  debug (fun() ->
    Util.msg "Checking path '%s' for expansions\n"
      (Path.toDebugString p) );
  match Path.deconstructRev p with
    Some(n,parent) when (Name.toString n = "*") -> begin
      debug (fun() -> Util.msg "Expanding path %s\n" (Path.toString p));
      match lr with
        None -> raise (Util.Fatal (Printf.sprintf
                  "Path %s ends with *, %s"
                  (Path.toString p)
                  "but first root (after canonizing) is non-local"))
      | Some lrfspath ->
          List.map (fun c -> Path.makeGlobal (Path.child parent c))
            (Os.childrenOf lrfspath parent)
      end
  | _ -> [Path.makeGlobal p]

let expandWildcardPaths() =
  let lr =
    match rootsInCanonicalOrder() with
      [(Local, fspath); _] -> Some fspath
    | _ -> None in
  Prefs.set paths
    (List.concat_map (globPath lr) (Prefs.read paths))

(*****************************************************************************)
(*                         PROPAGATION OF PREFERENCES                        *)
(*****************************************************************************)

let propagatePrefsTo =
  Remote.registerRootCmdWithConnection
    "installPrefs" Prefs.mdumpedPrefs Umarshal.unit
    (fun conn prefs -> return (Prefs.load prefs (Remote.connectionVersion conn)))

let propagatePrefs () =
  let toRoot = function
    | (Local, _) -> return ()
    | (Remote _, _) as root ->
        let rpcVer = Remote.(connectionVersion (connectionOfRoot root)) in
        let prefs = Prefs.dump rpcVer in
        propagatePrefsTo root root prefs
  in
  allRootsIter toRoot

(*****************************************************************************)
(*                      PREFERENCES AND PREDICATES                           *)
(*****************************************************************************)

let batch =
  Prefs.createBool "batch" false
    ~category:(`Basic `Syncprocess)
    "batch mode: ask no questions at all"
    ("When this is set to {\\tt true}, the user "
     ^ "interface will ask no questions at all.  Non-conflicting changes "
     ^ "will be propagated; conflicts will be skipped.")

let confirmBigDeletes =
  Prefs.createBool "confirmbigdel" true
    ~category:(`Advanced `Syncprocess)
    "ask about whole-replica (or path) deletes"
    ("When this is set to {\\tt true}, Unison will request an extra confirmation if it appears "
     ^ "that the entire replica has been deleted, before propagating the change.  If the {\\tt batch} "
     ^ "flag is also set, synchronization will be aborted.  When the {\\tt path} preference is used, "
     ^ "the same confirmation will be requested for top-level paths.  (At the moment, this flag only "
     ^ "affects the text user interface.)  See also the {\\tt mountpoint} preference.")

let () = Prefs.alias confirmBigDeletes "confirmbigdeletes"

let ignorePred =
  Pred.create "ignore"
    ~category:(`Basic `Sync)
    ("Including the preference \\texttt{-ignore \\ARG{pathspec}} causes Unison to "
     ^ "completely ignore paths that match \\ARG{pathspec} (as well as their "
     ^ "children).  This is useful for avoiding synchronizing temporary "
     ^ "files, object files, etc. The syntax of \\ARG{pathspec} is "
     ^ "described in \\sectionref{pathspec}{Path Specification}, and further "
     ^ "details on ignoring paths is found in"
     ^ " \\sectionref{ignore}{Ignoring Paths}.")

let ignorenotPred =
  Pred.create "ignorenot"
    ~category:(`Basic `Sync)
    ("This preference overrides the preference \\texttt{ignore}.
      It gives a list of patterns
     (in the same format as
     \\verb|ignore|) for paths that should definitely {\\em not} be ignored,
     whether or not they happen to match one of the \\verb|ignore| patterns.
     \\par Note that the semantics of {\\tt ignore} and {\\tt ignorenot} is a
     little counter-intuitive.  When detecting updates, Unison examines
     paths in depth-first order, starting from the roots of the replicas
     and working downwards.  Before examining each path, it checks whether
     it matches {\\tt ignore} and does not match {\\tt ignorenot}; in this case
     it skips this path {\\em and all its descendants}.  This means that,
     if some parent of a given path matches an {\\tt ignore} pattern, then
     it will be skipped even if the path itself matches an {\\tt ignorenot}
     pattern.  In particular, putting {\\tt ignore = Path *} in your profile
     and then using {\\tt ignorenot} to select particular paths to be
     synchronized will not work.  Instead, you should use the {\\tt path}
     preference to choose particular paths to synchronize.")

let atomic = Pred.create "atomic"
  ~category:(`Advanced `Sync)
  ~local:true
  ("This preference specifies paths for directories whose "
   ^ "contents will be considered as a group rather than individually when "
   ^ "they are both modified.  "
   ^ "The backups are also made atomically in this case.  The option "
   ^ "\\texttt{backupcurr} however has no effect on atomic directories.")

let shouldIgnore p =
  let p = Path.toString p in
  (Pred.test ignorePred p) && not (Pred.test ignorenotPred p)

(* A scan does not enter an ignored folder, so everything below is ignored
   too, even a path that matches [ignorenot]. *)
let inIgnoredFolder p =
  let rec loop parent = function
    | [] -> false
    | nm :: rest ->
        let p = Path.child parent nm in
        shouldIgnore p || loop p rest
  in
  loop Path.empty (Path.toNames p)

let addRegexpToIgnore re =
  let oldRE = Pred.extern ignorePred in
  let newRE = re::oldRE in
  Pred.intern ignorePred newRE

let merge =
  Pred.create "merge"
    ~category:(`Advanced `Sync)
    ("This preference can be used to run a merge program which will create "
     ^ "a new version for each of the files and the backup, "
     ^ "with the last backup and both replicas. "
     ^ "The syntax of \\ARG{pathspec -> cmd} is "
     ^ "described in \\sectionref{pathspec}{Path Specification}, and further "
     ^ "details on Merging functions are present in "
     ^ "\\sectionref{merge}{Merging Conflicting Versions}.")

let shouldMerge p = Pred.test merge (Path.toString p)

let mergeCmdForPath p = Pred.assoc merge (Path.toString p)

let someHostIsRunningWindows =
  Prefs.createBool "someHostIsRunningWindows" false
    ~category:(`Internal `Pseudo)
    "*" ""

let allHostsAreRunningWindows =
  Prefs.createBool "allHostsAreRunningWindows" false
    ~category:(`Internal `Pseudo)
    "*" ""

let fatFilesystem =
  Prefs.createBool "fat" false
    ~category:(`Advanced `Syncprocess)
    ~local:true
    "use appropriate options for FAT filesystems"
    ("When this is set to {\\tt true}, Unison will use appropriate options \
      to synchronize efficiently and without error a replica located on a \
      FAT filesystem on a non-Windows machine: \
      do not synchronize permissions ({\\tt perms = 0}); \
      never use chmod ({\\tt dontchmod = true}); \
      treat filenames as case insensitive ({\\tt ignorecase = true}); \
      do not attempt to synchronize symbolic links ({\\tt links = false}); \
      ignore inode number changes when detecting updates \
      ({\\tt ignoreinodenumbers = true}).  \
      Any of these change can be overridden by explicitly setting \
      the corresponding preference in the profile.")

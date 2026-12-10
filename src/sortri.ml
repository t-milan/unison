(* Unison file synchronizer: src/sortri.ml *)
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

let dbgsort = Util.debug "sort"

(* Preferences *)

let bysize =
  Prefs.createBool "sortbysize" false
    ~category:(`Advanced `Syncprocess)
    "list changed files by size, not name"
    ("When this flag is set, the user interface will list changed files "
     ^ "by size (smallest first) rather than by name.  This is useful, for "
     ^ "example, for synchronizing over slow links, since it puts very "
     ^ "large files at the end of the list where they will not prevent "
     ^ "smaller files from being transferred quickly.\n\n"
     ^ "This preference (as well as the other sorting flags, but not the "
     ^ "sorting preferences that require patterns as arguments) can be "
     ^ "set interactively and temporarily using the 'Sort' menu in the "
     ^ "graphical and text user interfaces.")

let newfirst =
  Prefs.createBool "sortnewfirst" false
    ~category:(`Advanced `Syncprocess)
    "list new before changed files"
    ("When this flag is set, the user interface will list newly created "
     ^ "files before all others.  This is useful, for example, for checking "
     ^ "that newly created files are not `junk', i.e., ones that should be "
     ^ "ignored or deleted rather than synchronized.")

let sortfirst = Pred.create "sortfirst"
    ~category:(`Advanced `Syncprocess)
    ("Each argument to \\texttt{sortfirst} is a pattern \\ARG{pathspec}, "
     ^ "which describes a set of paths.  "
     ^ "Files matching any of these patterns will be listed first in the "
     ^ "user interface. "
     ^ "The syntax of \\ARG{pathspec} is "
     ^ "described in \\sectionref{pathspec}{Path Specification}.")

let sortlast = Pred.create "sortlast"
    ~category:(`Advanced `Syncprocess)
    ("Similar to \\verb|sortfirst|, except that files matching one of these "
     ^ "patterns will be listed at the very end.")

type savedPrefs = {nf:bool; bs:bool; sf:string list; sl:string list}
let savedPrefs = ref(None)

let saveSortingPrefs () =
  if !savedPrefs = None then
    savedPrefs := Some {
      sf = Pred.extern sortfirst;
      sl = Pred.extern sortlast;
      bs = Prefs.read bysize;
      nf = Prefs.read newfirst }

let restoreDefaultSettings () =
  match !savedPrefs with
    None -> ()
  | Some {nf=nf; bs=bs; sf=sf; sl=sl} ->
      Prefs.set newfirst nf;
      Prefs.set bysize bs;
      Pred.intern sortfirst sf;
      Pred.intern sortlast sl

let zeroSortingPrefs () =
  Prefs.set newfirst false;
  Prefs.set bysize false;
  Pred.intern sortfirst [];
  Pred.intern sortlast []

(* ------------------- *)

let sortByName () =
  saveSortingPrefs();
  zeroSortingPrefs()

let sortBySize () =
  saveSortingPrefs();
  zeroSortingPrefs();
  Prefs.set bysize true

let sortNewFirst () =
  saveSortingPrefs();
  Prefs.set newfirst (not (Prefs.read newfirst))

(* ---------------------------------------------------------------------- *)
(* Main sorting functions *)

let shouldSortFirst ri =
  Pred.test sortfirst (Path.toString ri.path1)
let shouldSortLast ri =
  Pred.test sortlast (Path.toString ri.path1)

let newItem ri =
  let newItem1 ri =
    match ri.replicas with
      Different diff -> diff.rc1.status = `Created
    | _ -> false in
  let newItem2 ri =
    match ri.replicas with
      Different diff -> diff.rc2.status = `Created
    | _ -> false
  in newItem1 ri || newItem2 ri

let cmp_bool_true_first b1 b2 =
  if b1 = b2 then 0 else if b1 then -1 else 1

let compareReconItems () =
  let newfirst = Prefs.read newfirst in
  let bysize = Prefs.read bysize in
  fun ri1 ri2 ->
    let c = cmp_bool_true_first (problematic ri1) (problematic ri2) in
    let c = if c <> 0 then c else cmp_bool_true_first (partiallyProblematic ri1) (partiallyProblematic ri2) in
    let c = if c <> 0 then c else cmp_bool_true_first (shouldSortFirst ri1) (shouldSortFirst ri2) in
    let c = if c <> 0 then c else cmp_bool_true_first (shouldSortLast ri2) (shouldSortLast ri1) in
    let c = if c <> 0 || not newfirst then c else cmp_bool_true_first (newItem ri1) (newItem ri2) in
    let c =
      if c <> 0 || not bysize then c
      else compare (Common.riLength ri1) (Common.riLength ri2)
    in
    let cmp =
      if c <> 0 then c
      else String.compare (Path.toString ri1.path1) (Path.toString ri2.path1)
    in
    dbgsort (fun() -> Util.msg "%s <= %s --> %d\n"
               (Path.toString ri1.path1) (Path.toString ri2.path1) cmp);
    cmp

let sortReconItems items =
  let newfirst = Prefs.read newfirst in
  let bysize = Prefs.read bysize in
  (* Precompute sort keys once per item (O(M)) instead of re-evaluating
     Pred.test / Path.toString / Common.riLength on every O(M log M) compare. *)
  let keyed =
    List.map
      (fun ri ->
        let path_str = Path.toString ri.path1 in
        let rank =
          (if problematic ri then 0 else 1) lsl 4
          lor ((if partiallyProblematic ri then 0 else 1) lsl 3)
          lor ((if Pred.test sortfirst path_str then 0 else 1) lsl 2)
          lor ((if Pred.test sortlast path_str then 1 else 0) lsl 1)
          lor (if newfirst && newItem ri then 0 else 1)
        in
        let len = if bysize then Common.riLength ri else Uutil.Filesize.zero in
        (rank, len, path_str, ri))
      items
  in
  let sorted =
    List.stable_sort
      (fun (r1, l1, p1, _) (r2, l2, p2, _) ->
        let c = Int.compare r1 r2 in
        let c = if c <> 0 || not bysize then c else compare l1 l2 in
        let cmp = if c <> 0 then c else String.compare p1 p2 in
        dbgsort (fun () -> Util.msg "%s <= %s --> %d\n" p1 p2 cmp);
        cmp)
      keyed
  in
  List.map (fun (_, _, _, ri) -> ri) sorted

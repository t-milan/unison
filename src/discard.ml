(* Unison file synchronizer: src/discard.ml *)
(* See discard.mli *)

let debug = Trace.debug "discard"

let recycleBin =
  Prefs.createBool "recyclebin" false
    ~category:(`Advanced `Syncprocess)
    ~local:true
    "move deleted and replaced files to the Recycle Bin (Windows)"
    "When this preference is set, Unison moves the files and directories that \
     it deletes, and the old versions of those that it replaces, to the \
     Recycle Bin of their drive. This works on local Windows drives only. \
     Files that the Recycle Bin can't take are deleted for good, or moved to \
     the directory given by \\verb|recyclefolder|."

let recycleFolder =
  Prefs.createString "recyclefolder" ""
    ~category:(`Advanced `Syncprocess)
    ~local:true
    "directory for files that the Recycle Bin can't take"
    "With \\verb|recyclebin|, Unison moves deleted and replaced files here if \
     the Recycle Bin can't take them, for example on a network share. The \
     directory must exist and be outside both roots. Unison creates a \
     subdirectory for each synchronization and never removes any."

type place = [ `Bin | `Folder | `Permanent ]

let enabled () = Prefs.read recycleBin
let folder () = String.trim (Prefs.read recycleFolder)

(* ------------------------------------------------------------ *)

(* Asked once per scan. What was reviewed must not change before it is
   carried out, and Windows refuses if the bin was turned off since. *)
let limits : (string, int64) Hashtbl.t = Hashtbl.create 4

let queryLimit root =
  let limit =
    System.windows_recycle_limit (System.extendedPath (Fspath.toString root)) in
  Hashtbl.replace limits (Fspath.toString root) limit;
  limit

let binLimit root =
  let limit = match Hashtbl.find_opt limits (Fspath.toString root) with
    | Some l -> l
    | None -> queryLimit root in
  if limit > 0L then Some limit else None

(* The Windows shell drops a dot or space at the end of a name and would
   take a neighbour instead. *)
let shellName s =
  s = "" || (match s.[String.length s - 1] with '.' | ' ' -> false | _ -> true)

let shellPath s =
  List.for_all shellName
    (String.split_on_char '/' (String.map (function '\\' -> '/' | c -> c) s))

(* Windows gives no warning before it deletes something that is too big. How
   it compares sizes isn't documented, so stay clear of the limit. *)
let fits limit size = Int64.compare size (Int64.sub limit (Int64.div limit 20L)) <= 0

let place root path size : place =
  if not (enabled ()) then `Permanent
  else match binLimit root with
    | Some limit when fits limit (Uutil.Filesize.toInt64 size)
                      && shellPath (Fspath.toString root)
                      && shellPath (Path.toString path) -> `Bin
    | _ -> if folder () = "" then `Permanent else `Folder

(* ------------------------------------------------------------ *)

let recycled = ref 0
let inFolder = ref 0
let permanently = ref 0
let session = ref ""

let start () =
  recycled := 0; inFolder := 0; permanently := 0;
  let tm = Unix.localtime (Unix.gettimeofday ()) in
  session := Printf.sprintf "%04d-%02d-%02d %02d.%02d.%02d"
    (tm.Unix.tm_year + 1900) (tm.Unix.tm_mon + 1) tm.Unix.tm_mday
    tm.Unix.tm_hour tm.Unix.tm_min tm.Unix.tm_sec

let deletedPermanently () = incr permanently
let counts () = (!recycled, !inFolder, !permanently)

(* ------------------------------------------------------------ *)

type kept = InBin of string | InFolder of Fspath.t * Path.local

let failed target reason =
  raise (Util.Transient (Printf.sprintf
    "The old version of '%s' was left in place, because it couldn't be \
     moved to %s" (Fspath.toPrintString target) reason))

(* Includes ignored files, which the review doesn't count *)
let rec diskSize fspath path =
  let info = Fileinfo.getBasic false fspath path in
  match info.Fileinfo.typ with
  | `FILE -> Uutil.Filesize.toInt64 (Props.length info.Fileinfo.desc)
  | `DIRECTORY ->
      List.fold_left (fun n name ->
        Int64.add n (diskSize fspath (Path.child path name)))
        0L (Os.childrenOf fspath path)
  | `SYMLINK | `ABSENT -> 0L

let toBin root target =
  let bin reason = failed target ("the Recycle Bin: " ^ reason) in
  begin match binLimit root with
  | Some limit when fits limit (diskSize target Path.empty) -> ()
  | _ -> bin "with the ignored files in it, it is too big."
  end;
  let code, at =
    System.windows_recycle (System.extendedPath (Fspath.toString target)) in
  match code with
  | 0l -> incr recycled; InBin at
  | 1l -> bin "Windows would have deleted it permanently. Compare again."
  | 2l -> bin "Windows can't handle its name."
  | 3l ->
      (* It is gone from its place, so don't report that it was kept *)
      raise (Util.Transient (Printf.sprintf
        "Windows removed '%s' but didn't confirm that it is in the Recycle \
         Bin. Check there, then compare again." (Fspath.toPrintString target)))
  | 0x80270027l | 0x80270028l | 0x80070020l ->
      bin "it is open in another program."
  | 0x80070005l | 0x80270021l | 0x80270022l -> bin "access was denied."
  | c -> bin (Printf.sprintf "Windows error 0x%08lX." c)

let rootName root =
  let s = String.map (function '/' | '\\' | ':' -> '_' | c -> c)
    (Fspath.toString root) in
  (* A share starts with separators, a drive has a colon and one *)
  let s = String.concat "_"
    (List.filter (fun s -> s <> "") (String.split_on_char '_' s)) in
  if s = "" then "root" else s

let directoryId f =
  if not Sys.win32 then None else
  try System.windows_directory_id (System.extendedPath f)
  with Unix.Unix_error _ -> None

(* Windows can't rename a directory between a share and a drive letter, even
   if both are on one disk. The volume's serial number, which comes first in
   the identity of a directory, tells mounted folders apart. *)
let volume f =
  let start = match String.split_on_char '/' f with
    | "" :: "" :: server :: share :: _ -> server ^ "/" ^ share
    | drive :: _ -> drive
    | [] -> "" in
  (String.lowercase_ascii start,
   Option.map (fun id -> String.sub id 0 8) (directoryId f))

let toFolder root path target =
  let inTheWay = "the folder " ^ folder () in
  let base = try Fspath.canonize (Some (folder ())) with
    | Util.Fatal _ | Util.Transient _ -> failed target (inTheWay ^ ".") in
  if Fileinfo.getType false base Path.empty <> `DIRECTORY then
    failed target (inTheWay ^ ", which doesn't exist.");
  (* A replica that is a single file has an empty path *)
  let rel = if Path.isEmpty path then
      Path.fromString (Filename.basename (Fspath.toString root))
    else Path.makeGlobal path in
  let dir : Path.local = Path.child (Path.child Path.empty (Name.fromString !session))
      (Name.fromString (rootName root)) in
  let full = List.fold_left Path.child dir (Path.toNames rel) in
  let rec ensure p =
    if not (Os.exists base p) then begin
      (match Path.deconstructRev p with Some (_, up) -> ensure up | None -> ());
      Os.createDir base p (Props.perms Props.dirDefault)
    end in
  (match Path.deconstructRev full with Some (_, up) -> ensure up | None -> ());
  let rec free n =
    let p = if n = 1 then full
      else Path.addToFinalName full (Printf.sprintf " (%d)" n) in
    if Os.exists base p then free (n + 1) else p in
  let dest = free 1 in
  let copy () =
    begin try Copy.recursively target Path.empty base dest with e ->
      (try Os.delete base dest with _ -> ());
      raise e
    end;
    (* Never remove the original unless everything has arrived. *)
    if diskSize target Path.empty <> diskSize base dest then
      failed target (inTheWay ^ " completely.");
    Os.delete target Path.empty in
  begin
    let exception Other_volume in
    try
      Os.rename "keep old version" ~exdev:(fun () -> raise_notrace Other_volume)
        target Path.empty base dest
    with
    | Other_volume -> copy ()
    (* Windows moves a file to another volume by itself, but not a directory.
       Any other failure has to leave everything in place. *)
    | Util.Transient _ when
        Fileinfo.getType false target Path.empty = `DIRECTORY
        && volume (Filename.dirname (Fspath.toString target))
           <> volume (Fspath.toString base) -> copy ()
  end;
  (* Windows also reports success if it copied a file but couldn't delete
     the original. *)
  if Os.exists target Path.empty then
    failed target (inTheWay ^ ". There is a copy of it, but it couldn't be \
                               deleted.");
  incr inFolder;
  InFolder (base, dest)

let away root path where target =
  debug (fun () -> Util.msg "keeping %s\n" (Fspath.toDebugString target));
  Util.convertUnixErrorsToTransient "keeping the old version" (fun () ->
    match where with
    | `Bin -> toBin root target
    | `Folder -> toFolder root path target)

let bringBack kept target =
  match kept with
  | InBin at ->
      System.rename (System.extendedPath at)
        (System.extendedPath (Fspath.toString target));
      decr recycled;
      (* $Rxxxxxx holds the item and $Ixxxxxx describes it *)
      let name = Filename.basename at in
      if String.length name > 2 && String.sub name 0 2 = "$R" then begin
        let info = Filename.concat (Filename.dirname at)
          ("$I" ^ String.sub name 2 (String.length name - 2)) in
        try System.unlink (System.extendedPath info)
        with Unix.Unix_error _ | Sys_error _ -> ()
      end
  | InFolder (base, path) ->
      Os.rename "bring back" base path target Path.empty;
      decr inFolder

(* ------------------------------------------------------------ *)

(* A record of the replacement in progress, one at a time for each root. It
   is only there while the target may be missing. Losing it is safe: the old
   version is kept and the new one is still at its source. *)
let recordName root = Util.fileInUnisonDir ("replacing." ^ Update.archiveHash root)

let stamp fspath =
  let info = Fileinfo.getBasic false fspath Path.empty in
  match info.Fileinfo.typ with
  | `ABSENT -> None
  | `FILE -> Some (Printf.sprintf "file %Ld %.0f"
      (Uutil.Filesize.toInt64 (Props.length info.Fileinfo.desc))
      (Props.time info.Fileinfo.desc))
  | `DIRECTORY -> Some "directory"
  | `SYMLINK -> Some "link"

let eraseRecord root =
  try System.unlink (recordName root) with
  | Unix.Unix_error (Unix.ENOENT, _, _) -> ()

let writeRecord root source target =
  let c = System.open_out_gen [Open_wronly; Open_creat; Open_trunc; Open_binary]
      0o600 (recordName root) in
  Fun.protect ~finally:(fun () -> close_out_noerr c) (fun () ->
    Printf.fprintf c "%S %S %S\n" (Fspath.toString target)
      (Fspath.toString source) (Option.value ~default:"" (stamp source));
    close_out c)

let replace root path where ~source ~target rename =
  Util.convertUnixErrorsToTransient "recording a replacement" (fun () ->
    writeRecord root source target);
  let kept = try away root path where target with e ->
    (* Only if it is still there. Otherwise the next scan finishes this. *)
    if Os.exists target Path.empty then
      (try eraseRecord root with Unix.Unix_error _ -> ());
    raise e in
  begin try rename () with e ->
    begin try bringBack kept target with _ ->
      raise (Util.Transient (Printf.sprintf
        "'%s' couldn't be replaced, and its old version couldn't be put back. \
         You can find it in %s. Compare again to finish the replacement."
        (Fspath.toPrintString target)
        (match kept with InBin _ -> "the Recycle Bin" | InFolder _ -> folder ())))
    end;
    (try eraseRecord root with Unix.Unix_error _ -> ());
    raise e
  end;
  (* The next one overwrites it, and it means nothing once the target exists. *)
  (try eraseRecord root with Unix.Unix_error _ -> ())

let finishReplacement root =
  let name = recordName root in
  if System.file_exists name then
    Util.convertUnixErrorsToFatal "finishing an interrupted replacement" (fun () ->
      let record =
        let c = System.open_in_bin name in
        Fun.protect ~finally:(fun () -> close_in_noerr c) (fun () ->
          try Some (Scanf.sscanf (input_line c) "%S %S %S" (fun a b c -> (a, b, c)))
          with End_of_file | Scanf.Scan_failure _ | Failure _ -> None) in
      begin match record with
      | Some (target, source, was) ->
          let target = Fspath.canonize (Some target)
          and source = Fspath.canonize (Some source) in
          if not (Os.exists target Path.empty) && was <> "" && stamp source = Some was
          then begin
            Trace.log (Printf.sprintf "Finishing the replacement of %s\n"
              (Fspath.toPrintString target));
            Os.rename "finishing a replacement" source Path.empty target Path.empty
          end
      | None -> ()
      end;
      eraseRecord root)

(* ------------------------------------------------------------ *)

(* Compared by identity, since paths can differ in case or go through links *)
let inside dir root =
  let id = directoryId root in
  let rec up f =
    f = root || (id <> None && directoryId f = id) ||
    (let parent = Filename.dirname f in parent <> f && up parent) in
  up dir

let checkFolder roots =
  let f = folder () in
  if f <> "" then begin
    let bad why = raise (Util.Fatal (Printf.sprintf
      "The folder for files that can't go to the Recycle Bin %s:\n%s\nChoose \
       another one in the job's settings." why f)) in
    if Filename.is_relative f then bad "needs a full path";
    (* Not [Sys.file_exists]: some Windows versions find no extended path *)
    let isDirectory =
      try (System.stat (System.extendedPath f)).Unix.LargeFile.st_kind = Unix.S_DIR
      with Unix.Unix_error _ -> false in
    if not isDirectory then bad "can't be found";
    let f = Fspath.toString (Fspath.canonize (Some f)) in
    List.iter (fun root ->
      let root = Fspath.toString root in
      if inside f root || inside root f then
        bad "must be outside the folders that are synchronized") roots
  end

let () = Update.beforeCollecting := fun roots ->
  List.iter finishReplacement roots;
  if enabled () then begin
    checkFolder roots;
    List.iter (fun root -> ignore (queryLimit root)) roots
  end

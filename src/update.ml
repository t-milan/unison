(* Unison file synchronizer: src/update.ml *)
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
let (>>=)  = Lwt.(>>=)

let debug = Trace.debug "update"
let debugverbose = Trace.debug "update+"
let debugalias = Trace.debug "rootalias"
let debugignore = Trace.debug "ignore"

let ignoreArchives =
  Prefs.createBool "ignorearchives" false
    ~category:(`Advanced `Archive)
    "ignore existing archive files"
    ("When this preference is set, Unison will ignore any existing "
     ^ "archive files and behave as though it were being run for the first "
     ^ "time on these replicas.  It is "
     ^ "not a good idea to set this option in a profile: it is intended for "
     ^ "command-line use.")

(*****************************************************************************)
(*                             ARCHIVE DATATYPE                              *)
(*****************************************************************************)

let archiveFormat = Sync_format.archive

module NameMap = struct
  include Map.Make (Name)

  let m vm =
    Umarshal.map Name.m vm cardinal iter empty add

  let findi x m =
    match find_first_opt (fun k -> Name.compare k x >= 0) m with
    | Some (k, v) when Name.compare k x = 0 -> (k, v)
    | _ -> raise Not_found

  let mapii f m =
    fold
      (fun k v acc ->
         let (k', v') = f k v in
         if k' != k && Name.compare k k' <> 0 then invalid_arg "NameMap.mapii";
         add k' v' acc)
      m empty

  let validate m =
    let rec check dup prev seq =
      match seq () with
      | Seq.Nil ->
          (match dup with Some k -> `Duplicate k | None -> `Ok)
      | Seq.Cons ((k, _), rest) ->
          let c = Name.compare prev k in
          if c < 0 then check dup k rest
          else if c = 0 then check (match dup with None -> Some k | Some _ -> dup) k rest
          else `Invalid (prev, k)
    in
    match to_seq m () with
    | Seq.Nil -> `Ok
    | Seq.Cons ((k, _), rest) -> check None k rest
end

type archive =
    ArchiveDir of Props.t * archive NameMap.t
  | ArchiveFile of Props.t * Os.fullfingerprint * Fileinfo.stamp * Osx.ressStamp
  | ArchiveSymlink of Os.link
  | NoArchive

let marchive_rec marchive =
  Umarshal.(sum4
              (prod2 Props.m (NameMap.m marchive) id id)
              (prod4 Props.m Os.mfullfingerprint Fileinfo.mstamp Osx.mressStamp id id)
              Os.mlink unit
              (function
               | ArchiveDir (a, b) -> I41 (a, b)
               | ArchiveFile (a, b, c, d) -> I42 (a, b, c, d)
               | ArchiveSymlink a -> I43 a
               | NoArchive -> I44 ())
              (function
               | I41 (a, b) -> ArchiveDir (a, b)
               | I42 (a, b, c, d) -> ArchiveFile (a, b, c, d)
               | I43 a -> ArchiveSymlink a
               | I44 () -> NoArchive))

let marchive = Umarshal.rec1 marchive_rec

(* For directories, only the permissions part of the file description (desc)
   is used for synchronization at the moment. *)

let archive2string = function
    ArchiveDir(_) -> "ArchiveDir"
  | ArchiveFile(_) -> "ArchiveFile"
  | ArchiveSymlink(_) -> "ArchiveSymlink"
  | NoArchive -> "NoArchive"

(*****************************************************************************)
(*                             ARCHIVE NAMING                                *)
(*****************************************************************************)

(* DETERMINING THE ARCHIVE NAME                                              *)

(* The canonical name of a root consists of its canonical host name and
   canonical fspath.

   The canonical name of a set of roots consists of the canonical names of
   the roots in sorted order.

   There is one archive for each root to be synchronized.  The canonical
   name of the archive is the canonical name of the root plus the canonical
   name of the set of all roots to be synchronized.  Because this is a long
   string we store the archive in a file whose name is the hash of the
   canonical archive name.

   For example, suppose we are synchronizing roots A and B, with canonical
   names A' and B', where A' < B'.  Then the canonical archive name for root
   A is A' + A' + B', and the canonical archive name for root B is B' + A' +
   B'.

   Currently, we determine A' + B' during startup and store this in the
   ref cell rootsName, below.  This rootsName is passed as an argument to
   functions that need to determine a canonical archive name.  Note, since
   we have a client/server architecture, there are TWO rootsName ref cells
   (one in the client's address space, one in the server's).  It is vital
   therefore that the rootsName be determined on the client and passed to
   the server.  This is not good and we should get rid of the ref cell in
   the future; we have implemented it this way at first for historical
   reasons. *)

let rootsName : string Prefs.t =
  Prefs.createString "rootsName" ""
    ~category:(`Internal `Pseudo)
    "*Canonical root names" ""

let getRootsName () = Prefs.read rootsName

module State = struct
  type t = {
    mutable foundArchives : bool;
    archiveInfoCache : (string, Unix.LargeFile.stats option) Hashtbl.t;
    archiveCache : (string, archive) Hashtbl.t;
    archivePropCache : (string, Proplist.t) Hashtbl.t;
    archiveDirty : (string, bool) Hashtbl.t;
    openedDirectories : (string, string) Hashtbl.t;
    heldLocks : (string, bool) Hashtbl.t;
    mutable locked : bool;
    mutable fileLength : int;
    mutable entriesExamined : int;
    mutable t0 : float;
    previousFindOptions : (string, Props.dirChangedStamp * Path.t list) Hashtbl.t;
  }

  let create () = {
    foundArchives = true;
    archiveInfoCache = Hashtbl.create 7;
    archiveCache = Hashtbl.create 7;
    archivePropCache = Hashtbl.create 7;
    archiveDirty = Hashtbl.create 7;
    openedDirectories = Hashtbl.create 2;
    heldLocks = Hashtbl.create 4;
    locked = false;
    fileLength = 0;
    entriesExamined = 0;
    t0 = 0.;
    previousFindOptions = Hashtbl.create 7;
  }

  let key : t Domain.DLS.key = Domain.DLS.new_key create
  let current () = Domain.DLS.get key

  let with_state st f =
    let prev = Domain.DLS.get key in
    Domain.DLS.set key st;
    Fun.protect ~finally:(fun () -> Domain.DLS.set key prev) f

  let release_locks st =
    Hashtbl.iter (fun l _ -> Lock.release l) st.heldLocks;
    Hashtbl.clear st.heldLocks;
    st.locked <- false

  let reset st =
    release_locks st;
    st.foundArchives <- true;
    Hashtbl.clear st.archiveInfoCache;
    Hashtbl.clear st.archiveCache;
    Hashtbl.clear st.archivePropCache;
    Hashtbl.clear st.archiveDirty;
    Hashtbl.clear st.openedDirectories;
    st.fileLength <- 0;
    st.entriesExamined <- 0;
    st.t0 <- 0.;
    Hashtbl.clear st.previousFindOptions
end

let foundArchives () = (State.current ()).foundArchives
let entriesExamined () = (State.current ()).entriesExamined

(*****************************************************************************)
(*                           COMMON DEFINITIONS                              *)
(*****************************************************************************)

let rootAliases : string list Prefs.t =
  Prefs.createStringList "rootalias"
    ~category:(`Advanced `General)
   "register alias for canonical root names"
   ("When calculating the name of the archive files for a given pair of roots,"
   ^ " Unison replaces any roots matching the left-hand side of any rootalias"
   ^ " rule by the corresponding right-hand side.")

let applyRootAlias r =
  let aliases : (string * string) list =
    List.map
      (fun s -> match Util.splitIntoWordsByString s " -> " with
        [n;n'] -> (Util.trimWhitespace n, Util.trimWhitespace n')
      | _ -> raise (Util.Fatal (Printf.sprintf
                                  "rootalias %s should be two strings separated by ' -> '" s)))
      (Prefs.read rootAliases) in
  let r' = try List.assoc r aliases with Not_found -> r in
  if r<>r' then debugalias (fun()->
    Util.msg "Canonical root name %s is aliased to %s\n" r r');
  r'

(* Keep the same archive, cache and staging names after a drive-letter
   change. Only local paths selected by label get this substitution. *)
let globalRootName ~labels = function
  | Common.Local, f ->
      let host = Os.myCanonicalHostName () in
      let labeled = if labels then Globals.labeledPath f else None in
      applyRootAlias (match labeled with
        | Some path -> "//" ^ host ^ "/" ^ path
        | None -> Common.root2string (Common.Remote host, f))
  | root -> applyRootAlias (Common.root2string root)

let pairName ~labels =
  Globals.rootsInCanonicalOrder ()
  |> List.map (globalRootName ~labels) |> List.sort compare |> String.concat ", "

let storeRootsName () = Prefs.set rootsName (pairName ~labels:true)

let thisRootsGlobalName (fspath: Fspath.t): string =
  globalRootName ~labels:true (Common.Local, fspath)

(* ----- *)

(* The status of an archive *)
type archiveVersion = MainArch | NewArch | ScratchArch | Lock | FPCache

let marchiveVersion = Umarshal.(sum5 unit unit unit unit unit
                                  (function
                                   | MainArch -> I51 ()
                                   | NewArch -> I52 ()
                                   | ScratchArch -> I53 ()
                                   | Lock -> I54 ()
                                   | FPCache -> I55 ())
                                  (function
                                   | I51 () -> MainArch
                                   | I52 () -> NewArch
                                   | I53 () -> ScratchArch
                                   | I54 () -> Lock
                                   | I55 () -> FPCache))

let showArchiveName =
  Prefs.createBool "showarchive" false
    ~category:(`Advanced `General)
    "show 'true names' (for rootalias) of roots and archive"
    ("When this preference is set, Unison will print out the 'true names'"
     ^ "of the roots, in the same form as is expected by the {\\tt rootalias} "
     ^ "preference.")

let _ = Prefs.alias showArchiveName "showArchiveName"

let archiveDigest thisRoot r =
  let n = Printf.sprintf "%s;%s;%d" thisRoot r archiveFormat in
  let d = String.sub (Blake3.to_hex (Blake3.string n)) 0 32 in
  n, d

let archiveHash fspath =
  (* Conjoin the canonical name of the current host and the canonical
     presentation of the current fspath with the list of names/fspaths of
     all the roots and the current archive format *)
  let thisRoot = thisRootsGlobalName fspath in
  let r = Prefs.read rootsName in
  let n, d = archiveDigest thisRoot r in
  debugverbose (fun()-> Util.msg "Archive name is %s; hashcode is %s\n" n d);
  if Prefs.read showArchiveName then
    Util.msg "Archive name is %s; hashcode is %s\n" n d;
  d

(* We include the hash part of the archive name in the names of temp files
   created by this run of Unison.  The reason for this is that, during
   update detection, we are going to silently delete any old temp files that
   we find along the way, and we want to prevent ourselves from deleting
   temp files belonging to other instances of Unison that may be running
   in parallel, e.g. synchronizing with a different host. *)
let addHashToTempNames fspath = Os.includeInTempNames (archiveHash fspath)

(* [archiveName fspath] returns a pair (arcName, thisRootsGlobalName) *)
let archiveName fspath (v: archiveVersion): string * string =
  let n = archiveHash fspath in
  let temp = match v with
    MainArch -> "ar" | NewArch -> "tm" | ScratchArch -> "sc"
  | Lock     -> "lk" | FPCache   -> "fp"
  in
  (Printf.sprintf "%s%s" temp n,
   thisRootsGlobalName fspath)


(*****************************************************************************)
(*                             SANITY CHECKS                                 *)
(*****************************************************************************)

(* [checkArchive] checks the sanity of an archive, and returns its 256-bit
   BLAKE3 structural digest. 'Sanity' means (1) no repeated name under any path,
   and (2) NoArchive appears only at root-level (indicated by [top]).
   Property: Two archives of the same labeled-tree structure have the same
   BLAKE3 digest. *)
let hex_digit n =
  Char.unsafe_chr (if n < 10 then 48 + n else 87 + n)

let rec checkArchiveRec buf
      (top: bool) (path: Name.t list) (arch: archive) (st: Blake3.state): unit =
  match arch with
    ArchiveDir (desc, children) ->
      begin match NameMap.validate children with
        `Ok ->
          ()
      | `Duplicate nm ->
          let path =
            List.fold_right (fun n p -> Path.child p n) path Path.empty in
          raise
            (Util.Fatal (Printf.sprintf
                           "Corrupted archive: \
                            the file %s occurs twice in path %s"
                           (Name.toString nm) (Path.toString path)));
      | `Invalid (nm, nm') ->
          let path =
            List.fold_right (fun n p -> Path.child p n) path Path.empty in
          raise
            (Util.Fatal (Printf.sprintf
                           "Corrupted archive: the files %s and %s are not \
                            correctly ordered in directory %s"
                           (Name.toString nm) (Name.toString nm')
                           (Path.toString path)));
      end;
      Blake3.update_string st "D" 0 1;
      Blake3.update_int64 st (Int64.of_int (Props.hash desc 0));
      NameMap.iter
        (fun n a ->
           Blake3.update_string st "E" 0 1;
           Blake3.update_int64 st (Int64.of_int (Name.hash n));
           checkArchiveRec buf false (n :: path) a st)
        children;
      Blake3.update_string st "/" 0 1
  | ArchiveFile (desc, dig, _, _ress) ->
      Blake3.update_string st "F" 0 1;
      Blake3.update_int64 st (Int64.of_int (Props.hash desc 0));
      let fp_raw, rfp_raw = Os.fullfingerprint_raw_parts dig in
      if String.length fp_raw = 32 && String.length rfp_raw = 0 then begin
        (* Zero-alloc formatting of "(64-hex,)" matching fullfingerprint_to_string *)
        Bytes.unsafe_set buf 0 '(';
        for i = 0 to 31 do
          let b = Char.code (String.unsafe_get fp_raw i) in
          Bytes.unsafe_set buf (1 + 2 * i) (hex_digit (b lsr 4));
          Bytes.unsafe_set buf (2 + 2 * i) (hex_digit (b land 0x0f))
        done;
        Bytes.unsafe_set buf 65 ',';
        Bytes.unsafe_set buf 66 ')';
        Blake3.update_int64 st 67L;
        Blake3.update_bytes st buf 0 67
      end else begin
        let dig_s = Os.fullfingerprint_to_string dig in
        Blake3.update_int64 st (Int64.of_int (String.length dig_s));
        Blake3.update_string st dig_s 0 (String.length dig_s)
      end
  | ArchiveSymlink content ->
      let tag = match content.Os.directory with None -> "L" | Some true -> "d" | Some false -> "f" in
      let content = content.Os.target in
      Blake3.update_string st tag 0 1;
      Blake3.update_int64 st (Int64.of_int (String.length content));
      Blake3.update_string st content 0 (String.length content)
  | NoArchive ->
      ignore top;
      Blake3.update_string st "N" 0 1

let checkArchive (top: bool) (path: Name.t list) (arch: archive): string =
  let st = Blake3.create () in
  checkArchiveRec (Bytes.create 67) top path arch st;
  Blake3.finalize st

(* [archivesIdentical l] returns true if all elements in [l] are the
   same and distinct from None *)
let archivesIdentical l =
  match l with
    h::r -> h <> None && List.for_all (fun h' -> h = h') r
  | _    -> true

let (archiveNameOnRoot
       : Common.root ->  archiveVersion -> (string * string * bool) Lwt.t)
    =
  Remote.registerRootCmd
    "archiveName" marchiveVersion Umarshal.(prod3 string string bool id id)
      (fun (fspath, v) ->
       let (name,_) = archiveName fspath v in
       Lwt.return
         (name,
          Os.myCanonicalHostName (),
          System.file_exists (Util.fileInUnisonDir name)))


(*****************************************************************************)
(*                      LOADING AND SAVING ARCHIVES                          *)
(*****************************************************************************)

(* [formatString] and [verboseArchiveName thisRoot] are the verbose forms of
   archiveFormat and root names.  They appear in the header of the archive
   files *)
let formatString = Sync_format.archiveHeader

let verboseArchiveName thisRoot =
  Printf.sprintf "Archive for root %s synchronizing roots %s"
    thisRoot (Prefs.read rootsName)

module PathMap = struct
  include Map.Make (Path)

  let m vm =
    Umarshal.(sum1 (list (prod2 Path.m vm id id))
                bindings
                (fun x -> List.fold_left (fun accu (k, v) -> add k v accu) empty x))
end

let mpaths = PathMap.m Proplist.m

let propPathKey : Proplist.t PathMap.t Proplist.key =
  Proplist.register "paths" mpaths

(* This property is local to one archive. Advertise it only in archives
   that actually use it, so older readers stop before decoding the payload. *)
let rootIdFeature = "Windows directory identity"
let _ = Features.register rootIdFeature None
let rootIdKey = Proplist.register rootIdFeature Umarshal.string

let mpayload = Umarshal.prod4
                 marchive Umarshal.string Umarshal.string Proplist.m
                 Umarshal.id Umarshal.id

let read_all_bytes ic =
  match in_channel_length ic with
  | len when len >= 0 ->
      let b = Bytes.create len in
      really_input ic b 0 len;
      b
  | _ | exception Sys_error _ ->
      let buf = Buffer.create 4096 in
      let tmp = Bytes.create 65536 in
      let rec loop () =
        let n = input ic tmp 0 65536 in
        if n > 0 then begin
          Buffer.add_subbytes buf tmp 0 n;
          loop ()
        end
      in
      loop ();
      Buffer.to_bytes buf

let find_line_in_bytes data start limit =
  let rec scan i =
    if i >= limit then None
    else if Bytes.get data i = '\n' then Some i
    else scan (i + 1)
  in
  match scan start with
  | None -> None
  | Some nl ->
      let len =
        if nl > start && Bytes.get data (nl - 1) = '\r' then nl - start - 1
        else nl - start
      in
      Some (Bytes.sub_string data start len, nl + 1)

(* Verify the whole-file BLAKE3 trailer before interpreting the format,
   roots, features or payload. Only an absent archive returns None. *)
let loadArchiveLocal fspath (thisRoot: string) :
    (archive * string * string * Proplist.t) option =
  debug (fun() ->
    Util.msg "Loading archive from %s\n" (System.fspathToDebugString fspath));
  Util.convertUnixErrorsToFatal "loading archive" (fun () ->
    if System.file_exists fspath then begin
      let c = System.open_in_bin fspath in
      let data =
        Fun.protect ~finally:(fun () -> close_in_noerr c) (fun () -> read_all_bytes c)
      in
      (* The format and roots already participate in the archive name.
         A mismatch here is a misplaced or damaged archive, not a first
         synchronization. Verify the trailer before trusting any header. *)
      let body_len = Bytes.length data - Blake3.digest_length in
      if body_len <= 0 then
        raise (Util.Fatal (Printf.sprintf
          "Archive file integrity check failed (empty or truncated archive): %s" fspath));
      let actual = Blake3.subbytes data 0 body_len in
      let stored = Bytes.sub_string data body_len Blake3.digest_length in
      if not (String.equal actual stored) then
        raise (Util.Fatal (Printf.sprintf
          "Archive file integrity check failed (BLAKE3 checksum mismatch): %s\n\
           Preserve the archives on both replicas and check for corruption before retrying."
          fspath));
      let header_line label offset =
        match find_line_in_bytes data offset body_len with
        | Some line -> line
        | None ->
            raise (Util.Fatal (Printf.sprintf
              "Archive file seems damaged (missing %s header): %s" label fspath))
      in
      let header, after_line1 = header_line "format" 0 in
      if header <> formatString then
        raise (Util.Fatal (Printf.sprintf
          "Archive format mismatch in %s. Expected %s. Check the engine version and state directory."
          fspath formatString));
      let roots, after_line2 = header_line "roots" after_line1 in
      if roots <> verboseArchiveName thisRoot then
        raise (Util.Fatal (Printf.sprintf
          "Archive root mismatch in %s. Check the selected roots, aliases and state directory."
          fspath));
      let line3, payload_ofs = header_line "features" after_line2 in
      let featrs =
        match String.split_on_char '\030' line3 with
        | [] -> []
        | _ :: rest ->
            List.filter (fun x -> x <> "") rest
      in
      let commonFts = Features.inter featrs (Features.all ()) in
      if List.length featrs <> List.length commonFts then
        raise
          (Util.Fatal ("Archive format mismatch: the archive was stored with \
                       features that are currently not available.\n\
                       Missing features: "
                       ^ (String.concat ", " (List.filter
                           (fun x -> not (List.mem x commonFts)) featrs))
                       ^ "\nArchive file: "
                       ^ fspath ^ "\n\
                       Use matching builds with support for these features before retrying."));
      let negotiatedFts = Features.getEnabled () in
      Fun.protect ~finally:(fun () -> Features.setEnabled negotiatedFts) (fun () ->
        try
          Features.setEnabled commonFts;
          if payload_ofs + Umarshal.header_size > body_len then
            raise (Umarshal.Error "truncated archive payload header");
          let payload_data_len = Umarshal.data_size data payload_ofs in
          let payload_end = payload_ofs + Umarshal.header_size + payload_data_len in
          if payload_data_len < 0 || payload_end > body_len then
            raise (Umarshal.Error "truncated archive payload");
          let ((archive, hash, magic, properties) : archive * string * string * Proplist.t) =
            Umarshal.from_bytes mpayload data payload_ofs in
          let properties =
            if payload_end < body_len then begin
              if payload_end + Umarshal.header_size > body_len then
                raise (Umarshal.Error "truncated archive paths header");
              let paths_data_len = Umarshal.data_size data payload_end in
              if paths_data_len < 0 || payload_end + Umarshal.header_size + paths_data_len > body_len then
                raise (Umarshal.Error "truncated archive paths payload");
              let paths = Umarshal.from_bytes mpaths data payload_end in
              Proplist.add propPathKey paths properties
            end else properties
          in
          Some (archive, hash, magic, properties)
        with Failure s | Invalid_argument s | Umarshal.Error s ->
          raise (Util.Fatal (Printf.sprintf
            "Archive file %s seems damaged (%s). \
             Preserve the archives on both replicas before investigating." fspath s)))
    end else
      (debug (fun() ->
         Util.msg "Archive %s not found\n"
           (System.fspathToDebugString fspath));
      None))

(* Inverse to loadArchiveLocal: writes header + Umarshal payload + 32-byte BLAKE3 trailer *)
let storeArchiveLocal fspath thisRoot archive hash magic properties =
 debug (fun() ->
    Util.msg "Saving archive in %s\n" (System.fspathToDebugString fspath));
 Util.convertUnixErrorsToFatal "saving archive" (fun () ->
   let c =
     System.open_out_gen
       [Open_wronly; Open_creat; Open_trunc; Open_binary] 0o600 fspath
   in
   let close_on_error f =
     try f () with e -> close_out_noerr c; raise e
   in
   close_on_error (fun () ->
   let st = Blake3.create () in
   let write_str s =
     output_string c s;
     Blake3.update_string st s 0 (String.length s)
   in
   write_str formatString;
   write_str "\n";
   write_str (verboseArchiveName thisRoot);
   write_str "\n";
   write_str (Printf.sprintf "Written at %s - %s mode"
                (Util.time2string (Util.time()))
                ((Case.ops())#modeDesc));
   write_str "\030";
   let features = Features.changingArchiveFormat () in
   let features = if Proplist.mem rootIdKey properties then rootIdFeature :: features else features in
   write_str (String.concat "\030" features);
   write_str "\n";
   let paths =
     try Proplist.find propPathKey properties with Not_found -> PathMap.empty in
   let properties = Proplist.remove propPathKey properties in
   write_str (Umarshal.to_string mpayload (archive, hash, magic, properties));
   if not (PathMap.is_empty paths) then
     write_str (Umarshal.to_string mpaths paths);
   Util.debug "archive-seal" (fun () -> Util.msg "Writing checksum for %s\n" fspath);
   Blake3.output c (Blake3.finalize st);
   System.fsync_out_channel c;
   close_out c;
   System.fsync_dir (Filename.dirname fspath)))

(* Remove the archive under the root path [fspath] with archiveVersion [v] *)
let removeArchiveLocal ((fspath: Fspath.t), (v: archiveVersion)): unit Lwt.t =
  Lwt.return
    (let (name, _) = archiveName fspath v in
     let fspath = Util.fileInUnisonDir name in
     debug (fun() ->
       Util.msg "Removing archive %s\n" (System.fspathToDebugString fspath));
     Util.convertUnixErrorsToFatal "removing archive" (fun () ->
       try
         System.unlink fspath;
         System.fsync_dir (Filename.dirname fspath)
       with Unix.Unix_error (Unix.ENOENT, _, _) -> ()))

(* [removeArchiveOnRoot root v] invokes [removeArchive fspath v] on the
   server, where [fspath] is the path to root on the server *)
let removeArchiveOnRoot: Common.root -> archiveVersion -> unit Lwt.t =
  Remote.registerRootCmd "removeArchive" marchiveVersion Umarshal.unit removeArchiveLocal

(* [commitArchive (fspath, ())] commits the archive for [fspath] by changing
   the filenames from ScratchArch-ones to a NewArch-ones *)
let commitArchiveLocal ((fspath: Fspath.t), ())
    : unit Lwt.t =
  Lwt.return
    (let (fromname,_) = archiveName fspath ScratchArch in
     let (toname,_) = archiveName fspath NewArch in
     let ffrom = Util.fileInUnisonDir fromname in
     let fto = Util.fileInUnisonDir toname in
     Util.convertUnixErrorsToFatal
       "committing"
         (fun () ->
           System.rename ffrom fto;
           System.fsync_dir (Filename.dirname fto)))

(* [commitArchiveOnRoot root v] invokes [commitArchive fspath v] on the
   server, where [fspath] is the path to root on the server *)
let commitArchiveOnRoot: Common.root -> unit -> unit Lwt.t =
  Remote.registerRootCmd "commitArchive" Umarshal.unit Umarshal.unit commitArchiveLocal

let getArchiveInfo f =
  Util.convertUnixErrorsToTransient "querying file information"
    (fun () ->
       try
         Some (System.stat f)
       with Unix.Unix_error ((Unix.ENOENT | Unix.ENOTDIR), _, _) ->
         None)

(* [postCommitArchive (fspath, v)] finishes the committing protocol by
   copying files from NewArch-files to MainArch-files *)
let postCommitArchiveLocal (fspath,())
    : unit Lwt.t =
  Lwt.return
    (let (fromname,_) = archiveName fspath NewArch in
     let (toname, thisRoot) = archiveName fspath MainArch in
     let ffrom = Util.fileInUnisonDir fromname in
     let fto = Util.fileInUnisonDir toname in
     debug (fun() ->
       Util.msg "Copying archive %s to %s\n"
         (System.fspathToDebugString ffrom)
         (System.fspathToDebugString fto));
     Util.convertUnixErrorsToFatal "copying archive" (fun () ->
       (* Stage into a temp file while keeping [ffrom] (NewArch) intact,
          then atomically rename over [fto] (MainArch) so MainArch is never
          missing or zero-byte even across power loss. *)
       let ftmp = fto ^ ".install" in
       begin try System.unlink ftmp with Unix.Unix_error (Unix.ENOENT, _, _) -> () end;
       begin try
         System.link ffrom ftmp
       with Unix.Unix_error (err, _, _) when not (Util.fatalStorageError err) ->
         let outFd =
           System.open_out_gen
             [Open_wronly; Open_creat; Open_trunc; Open_binary] 0o600 ftmp in
         let close_on_error f =
           try f () with e ->
             close_out_noerr outFd;
             (try System.unlink ftmp with Unix.Unix_error _ -> ());
             raise e
         in
         close_on_error (fun () ->
           begin try
             System.chmod ftmp 0o600
           with Unix.Unix_error _ -> () end;
           let inFd = System.open_in_bin ffrom in
           let close_in_on_error f =
             try f () with e -> close_in_noerr inFd; raise e
           in
           close_in_on_error (fun () ->
             Uutil.readWrite inFd outFd (fun _ -> ());
             close_in inFd;
             System.fsync_out_channel outFd;
             close_out outFd))
       end;
       begin try
         Util.debug "archive-replace" (fun () -> Util.msg "Installing %s\n" fto);
         System.rename ftmp fto
       with exn ->
         (* Keep the complete NewArch pair for recovery. Only the install
            copy (or additional hard link) is disposable. *)
         (try System.unlink ftmp with Unix.Unix_error _ -> ());
         raise exn
       end;
       System.fsync_dir (Filename.dirname fto);
       Util.debug "archive-install" (fun () ->
         Util.msg "Installed archive %s\n" (System.fspathToDebugString fto));
       let arcFspath = Util.fileInUnisonDir toname in
       let st = State.current () in
       Hashtbl.replace st.archiveInfoCache thisRoot (getArchiveInfo arcFspath);
       Hashtbl.replace st.archiveDirty thisRoot false))

(* [postCommitArchiveOnRoot root v] invokes [postCommitArchive fspath v] on
   the server, where [fspath] is the path to root on the server *)
let postCommitArchiveOnRoot: Common.root -> unit -> unit Lwt.t =
  Remote.registerRootCmd "postCommitArchive" Umarshal.unit Umarshal.unit postCommitArchiveLocal


(*************************************************************************)
(*                           Archive cache                               *)
(*************************************************************************)

(* Retrieve an archive from the cache *)
let getArchive (thisRoot: string): archive =
  Hashtbl.find (State.current ()).archiveCache thisRoot

(* Update the cache. *)
let setArchiveLocal (thisRoot: string) (archive: archive) =
  (* Also this: *)
  debug (fun () -> Printf.eprintf "Setting archive for %s\n" thisRoot);
  let st = State.current () in
  let changed =
    match Hashtbl.find_opt st.archiveCache thisRoot with
    | Some prev -> prev != archive
    | None -> true
  in
  Hashtbl.replace st.archiveCache thisRoot archive;
  if changed then Hashtbl.replace st.archiveDirty thisRoot true

(* Retrieve an archive property list from the cache *)
let getArchiveProps (thisRoot: string): Proplist.t =
  Hashtbl.find (State.current ()).archivePropCache thisRoot

(* Update the property list cache. *)
let setArchivePropsLocal (thisRoot: string) (props: Proplist.t) =
  let st = State.current () in
  let changed =
    match Hashtbl.find_opt st.archivePropCache thisRoot with
    | Some prev ->
        prev != props && not (try prev = props with Invalid_argument _ -> false)
    | None -> true
  in
  Hashtbl.replace st.archivePropCache thisRoot props;
  if changed then Hashtbl.replace st.archiveDirty thisRoot true

(* A missing directory replica is not a deletion. Old archives have no ID,
   but an archived directory still has to exist. A new, absent target may
   legitimately be created by the first copy. File roots are replaceable. *)
let windowsRootId fspath archive expected =
  let reject why =
    raise (Util.Fatal (Printf.sprintf
      "Windows replica root %s %s. Restore the original folder or reconnect \
       the drive, then compare again." (Fspath.toPrintString fspath) why))
  in
  let actual =
    try System.windows_directory_id (System.extendedPath (Fspath.toString fspath))
    with
    | Unix.Unix_error (Unix.ENOENT, _, _) -> None
    | Unix.Unix_error (e, op, _) ->
        reject (Printf.sprintf "cannot be verified (%s: %s)" op (Unix.error_message e))
  in
  match expected, actual, archive with
  | Some old, Some id, _ when old <> id -> reject "has been replaced"
  | Some _, None, _ | _, None, ArchiveDir _ -> reject "is missing or no longer a directory"
  | _ -> actual

let archivedRootId props =
  try Some (Proplist.find rootIdKey props) with Not_found -> None

let checkReplicaRoot ?path fspath =
  if Sys.win32 then begin
    let root = thisRootsGlobalName fspath in
    let props = getArchiveProps root in
    (* A saved identity takes priority if the profile was opened while the
       wrong device was connected. Restoring the original must allow retry. *)
    let expected = match archivedRootId props with
      | Some _ as id -> id
      | None -> Hashtbl.find_opt (State.current ()).openedDirectories root
    in
    let actual = windowsRootId fspath (getArchive root) expected in
    begin match actual with
    | Some id ->
        Fileinfo.checkWindowsDirectoryCase fspath Path.empty;
        if not (Proplist.mem rootIdKey props) then
          setArchivePropsLocal root (Proplist.add rootIdKey id props)
    | None when Prefs.read Case.caseInsensitiveMode = `False &&
                not (Os.exists fspath Path.empty) ->
        (* A first directory copy inherits the parent's case flag. Reject
           an incompatible parent before creating a staging directory. *)
        let parent, _ = Fspath.findWorkingDir fspath Path.empty in
        Fileinfo.checkWindowsDirectoryCase parent Path.empty
    | None -> ()
    end;
    (* Only reuse the directory check inside this very same parent walk. *)
    Option.iter (Fileinfo.checkWindowsParents ~rootChecked:(Option.is_some actual) fspath) path
  end

let checkRootOnHost =
  Remote.registerRootCmd "checkReplicaRoot" Umarshal.bool Umarshal.unit
    (fun (fspath, opening) ->
      if opening && Sys.win32 then begin
        let dirs = (State.current ()).openedDirectories in
        let root = thisRootsGlobalName fspath in
        match windowsRootId fspath NoArchive None with
        | None -> Hashtbl.remove dirs root
        | Some id -> Hashtbl.replace dirs root id
      end else checkReplicaRoot fspath;
      Lwt.return ())

let checkReplicaRoots ?(opening=false) () =
  Globals.checkDriveLabels ();
  if Prefs.read Globals.someHostIsRunningWindows then
    Globals.allRootsIter (fun r -> checkRootOnHost r opening)
  else Lwt.return ()

let fileUnchanged oldInfo newInfo =
  match oldInfo, newInfo with
  | None, _ | _, None -> false
  | Some o, Some n ->
      o.Unix.LargeFile.st_kind = S_REG && n.Unix.LargeFile.st_kind = S_REG
        &&
      o.Unix.LargeFile.st_mtime = n.Unix.LargeFile.st_mtime
        &&
      o.Unix.LargeFile.st_size = n.Unix.LargeFile.st_size
        &&
      (o.Unix.LargeFile.st_ino = n.Unix.LargeFile.st_ino
          ||
        Prefs.read Fileinfo.ignoreInodeNumbers
          ||
        not (System.hasInodeNumbers ()))

let archiveUnchanged thisRoot newInfo =
  (* A failed propagation or prepare can leave the in-memory tree ahead
     of the main archive even if its stat data still matches exactly. *)
  let st = State.current () in
  Hashtbl.find_opt st.archiveDirty thisRoot = Some false &&
  try
    fileUnchanged (Hashtbl.find st.archiveInfoCache thisRoot) newInfo
  with Not_found ->
    false


(*************************************************************************)
(*                     Shared props data in archive                      *)
(*************************************************************************)

let debugpd = Util.debug "propsdata+"

let propsDataKey = Proplist.register "props data" Props.Data.m

let prunePropsdata archive =
  (* Do propsdata-GC by keeping live props *)
  let rec prunePropsdata = function
    | ArchiveDir (props, children) ->
        Props.Data.gcKeep props;
        NameMap.iter (fun _ c -> prunePropsdata c) children
    | ArchiveFile (props, _, _, _) ->
        Props.Data.gcKeep props
    | ArchiveSymlink _ -> ()
    | NoArchive -> ()
  in
  let t0 = Unix.gettimeofday () in
  debugpd (fun () -> Util.msg "Pruning shared props data...\n");
  Props.Data.gcInit ();
  prunePropsdata archive;
  let pd = Props.Data.gcDone () in
  debugpd (fun () ->
    let t1 = Unix.gettimeofday () in
    Util.msg "Shared props data pruning took %.3f milliseconds\n"
      ((t1 -. t0) *. 1000.));
  pd

let externArchivePropsdata archive props =
  match prunePropsdata archive with
  | [] -> props
  | pd -> Proplist.add propsDataKey pd props

let internArchivePropsdata props =
  let t0 = Unix.gettimeofday () in
  debugpd (fun () -> Util.msg "Restoring shared props data...\n");
  let data = try Proplist.find propsDataKey props with Not_found -> [] in
  Props.Data.intern data;
  debugpd (fun () ->
    let t1 = Unix.gettimeofday () in
    Util.msg "Shared props data restoring took %.3f milliseconds\n"
      ((t1 -. t0) *. 1000.))


(*************************************************************************
                           DUMPING ARCHIVES
 *************************************************************************)

let rec showArchive = function
    ArchiveDir (props, children) ->
      Format.printf "Directory, %s@\n @[" (Props.syncedPartsToString props);
      NameMap.iter (fun n c ->
        Format.printf "%s -> @\n " (Name.toString n);
        showArchive c)
        children;
      Format.printf "@]"
  | ArchiveFile (props, fingerprint, _, _) ->
      Format.printf "File, %s   %s@\n"
        (Props.syncedPartsToString props)
        (Os.fullfingerprint_to_string fingerprint)
  | ArchiveSymlink(s) ->
      Format.printf "Symbolic link: %s@\n" s.Os.target
  | NoArchive ->
      Format.printf "No archive@\n"

let dumpArchiveLocal (fspath,()) =
  let (name, root) = archiveName fspath MainArch in
  let archive = getArchive root in
  let f = Util.fileInUnisonDir (name ^ ".unison.dump") in
  debug (fun () -> Printf.eprintf "Dumping archive into `%s'\n"
                     (System.fspathToDebugString f));
  let ch = System.open_out_gen [Open_wronly; Open_creat; Open_trunc] 0o600 f in
  let close_on_error f =
    try f () with e -> close_out_noerr ch; raise e
  in
  close_on_error (fun () ->
  let (outfn,flushfn) = Format.get_formatter_output_functions () in
  Format.set_formatter_out_channel ch;
  Format.printf "Contents of archive for %s\n" root;
  Format.printf "Written at %s\n\n" (Util.time2string (Util.time()));
  showArchive archive;
  Format.print_flush();
  Format.set_formatter_output_functions outfn flushfn;
  flush ch;
  close_out ch);
  Lwt.return ()

let dumpArchiveOnRoot : Common.root -> unit -> unit Lwt.t =
  Remote.registerRootCmd "dumpArchive" Umarshal.unit Umarshal.unit dumpArchiveLocal

(*****************************************************************************)
(*                          ARCHIVE CASE CONVERSION                          *)
(*****************************************************************************)

(* Stamp for marking unchange directories *)
let dirStampKey : Props.dirChangedStamp Proplist.key =
  Proplist.register "unchanged directory stamp" Props.mdirChangedStamp

(* Property containing a description of the archive case sensitivity mode *)
let caseKey : string Proplist.key = Proplist.register "case mode" Umarshal.string

(* Turn a case sensitive archive into a case insensitive archive.
   Directory children are resorted and duplicates are removed.
*)
let rec makeCaseSensitiveRec arch =
  match arch with
    ArchiveDir (desc, children) ->
      let dups = ref [] in
      let children =
        NameMap.fold
          (fun nm ch chs ->
             if Name.badEncoding nm then chs else begin
               if NameMap.mem nm chs then dups := nm :: !dups;
               NameMap.add nm (makeCaseSensitiveRec ch) chs
             end)
          children NameMap.empty
      in
      let children =
        List.fold_left (fun chs nm -> NameMap.remove nm chs) children !dups in
      ArchiveDir (desc, children)
  | ArchiveFile _ | ArchiveSymlink _ | NoArchive ->
      arch

let makeCaseSensitive thisRoot =
  setArchiveLocal thisRoot (makeCaseSensitiveRec (getArchive thisRoot));
  (* We need to recheck all directories, so we mark them possibly changed *)
  setArchivePropsLocal thisRoot
    (Proplist.add dirStampKey (Props.freshDirStamp ())
       (Proplist.add caseKey (Case.ops ())#modeDesc
          (getArchiveProps thisRoot)))

let makeCaseSensitiveOnRoot =
  Remote.registerRootCmd "makeCaseSensitive" Umarshal.unit Umarshal.unit
    (fun (fspath, ()) ->
       makeCaseSensitive (thisRootsGlobalName fspath);
       Lwt.return ())

(****)

(* Get the archive case sensitivity mode from the archive magic. *)
let archiveMode magic =
  let currentMode = (Case.ops ())#modeDesc in
  if magic = "" then currentMode (* Newly created archive *) else
  try
    String.sub magic 0 (String.index magic '\000')
  with Not_found ->
    (* Legacy format.  Cannot be Unicode case insensitive. *)
    if (Case.ops ())#mode = Case.UnicodeInsensitive then
      "some non-Unicode"
    else
      currentMode

let checkArchiveCaseSensitivity l =
  let root = thisRootsGlobalName (snd (Globals.localRoot ())) in
  let curMode = (Case.ops ())#modeDesc in
  let archMode = Proplist.find caseKey (getArchiveProps root) in
  if curMode = archMode then
    Lwt.return ()
  else begin
    if archMode = Case.caseSensitiveModeDesc then
      Globals.allRootsIter (fun r -> makeCaseSensitiveOnRoot r ())
    else begin
      (* We cannot compute the archive name locally as it
         currently depends on the os type *)
      Globals.allRootsMap
        (fun r -> archiveNameOnRoot r MainArch) >>= fun names ->
      let l =
        List.map
          (fun (name, host, _) ->
             Format.sprintf "    archive %s on host %s" name host)
          names
      in
      Lwt.fail
        (Util.Fatal
           (String.concat "\n"
              ("Warning: incompatible case sensitivity settings." ::
                Format.sprintf "Unison is currently in %s mode," curMode ::
                Format.sprintf
                  "while the archives were created in %s mode." archMode ::
                "You should either change Unison's setup or delete" ::
                "the following archives from the .unison directories:" ::
                l @
                ["(or invoke Unison once with -ignorearchives flag).";
                 "Then, try again."])))
    end
  end

(****)

let rec populateCacheFromArchiveRec path arch =
  match arch with
    ArchiveDir (_, children) ->
      NameMap.iter
        (fun nm ch -> populateCacheFromArchiveRec (Path.child path nm) ch)
        children
  | ArchiveFile (desc, dig, stamp, ress) ->
      Fpcache.save path (desc, dig, stamp, ress)
  | ArchiveSymlink _ | NoArchive ->
      ()

let populateCacheFromArchive fspath arch =
  let (cacheFilename, _) = archiveName fspath FPCache in
  let cacheFile = Util.fileInUnisonDir cacheFilename in
  Fpcache.init true (Prefs.read ignoreArchives) cacheFile;
  populateCacheFromArchiveRec Path.empty arch;
  Fpcache.finish ()

(*************************************************************************)
(*                         Loading archives                              *)
(*************************************************************************)

let setArchiveData thisRoot fspath (arch, hash, magic, properties) info =
  let archMode = archiveMode magic in
  let curMode = (Case.ops ())#modeDesc in
  let properties = Proplist.add caseKey archMode properties in
  setArchiveLocal thisRoot arch;
  setArchivePropsLocal thisRoot properties;
  internArchivePropsdata properties;
  let st = State.current () in
  Hashtbl.replace st.archiveInfoCache thisRoot info;
  Hashtbl.replace st.archiveDirty thisRoot (archMode <> curMode);
  if archMode <> curMode then populateCacheFromArchive fspath arch;
  Lwt.return (Some (hash, magic))

let clearArchiveData thisRoot =
  setArchiveLocal thisRoot NoArchive;
  setArchivePropsLocal thisRoot
    (Proplist.add caseKey (Case.ops ())#modeDesc Proplist.empty);
  internArchivePropsdata Proplist.empty;
  let st = State.current () in
  Hashtbl.remove st.archiveInfoCache thisRoot;
  Hashtbl.replace st.archiveDirty thisRoot true;
  Lwt.return (Some ("", ""))

(* Load (main) root archive and cache it on the given server *)
(* FIXME?
   Due to a slight bug (or possibly a design oversight) in the current code,
   under some circumstances the archives will be loaded twice. In particular,
   [archivesIdentical checksums] in [loadArchives] below fails at [optimistic]
   loading when one of the hosts has the archive cached in memory and the other
   one loads from the disk, causing both hosts to load the archive from disk
   again, this time with [optimistic = false]. The verification fails because
   [optimistic] loading of an archive that is already cached in memory returns
   [Some (0, "")], a value that can't be verified against an archive loaded
   from disk.

   In practice, this scenario will happen in a very specific situation only: A
   long-running socket server to which a client connects repeatedly (client has
   to have exited between connects because this is the only way it would not
   have the archive cached in memory; the caches are currently not purged). It
   can't happen with ssh server as that has the same life cycle as the client.
   This means that the vast majority of users will never even hit this bug; and
   those few who do will never notice it.

   In future, should purging of the in-memory archive cache be implemented,
   this scenario could become more common when the server and client don't
   purge their caches at the same time.

   Additionally, while not directly conflicting with the situation above, it is
   unfortunate that [clearArchiveData] also returns [Some (0, "")] to signal an
   empty/missing archive. *)
let loadArchiveOnRoot: Common.root -> bool -> (string * string) option Lwt.t =
  Remote.registerRootCmd
    "loadArchive" Umarshal.bool Umarshal.(option (prod2 string string id id))
    (fun (fspath, optimistic) ->
       let (arcName,thisRoot) = archiveName fspath MainArch in
       let arcFspath = Util.fileInUnisonDir arcName in

       if Prefs.read ignoreArchives then begin
         (State.current ()).foundArchives <- false;
         clearArchiveData thisRoot
       end else if optimistic then begin
         let (newArcName, _) = archiveName fspath NewArch in
         if
           (* If the archive is not in a stable state, we need to
              perform archive recovery.  So, the optimistic loading
              fails. *)
           System.file_exists (Util.fileInUnisonDir newArcName)
             ||
           let (lockFilename, _) = archiveName fspath Lock in
           let lockFile = Util.fileInUnisonDir lockFilename in
           not (Hashtbl.mem (State.current ()).heldLocks lockFile) && Lock.is_locked lockFile
         then
           Lwt.return None
         else
           let info = getArchiveInfo arcFspath in
           if archiveUnchanged thisRoot info then
             (* The archive is unchanged.  So, we don't need to do
                anything. *)
             Lwt.return (Some ("", ""))
           else begin
             match loadArchiveLocal arcFspath thisRoot with
               Some archData ->
                 let info' = getArchiveInfo arcFspath in
                 if fileUnchanged info info' then
                   setArchiveData thisRoot fspath archData info
                 else
                   (* The archive was modified during loading.  We fail. *)
                   Lwt.return None
             | None ->
                 (* No archive found *)
                 Lwt.return None
           end
       end else begin
         match loadArchiveLocal arcFspath thisRoot with
           Some archData ->
             setArchiveData thisRoot fspath archData (getArchiveInfo arcFspath)
         | None ->
             (* No archive found *)
             clearArchiveData thisRoot
       end)

let dumpArchives =
  Prefs.createBool "dumparchives" false
    ~category:`Expert
    ~cli_only:true
    "dump contents of archives just after loading"
    ("When this preference is set, Unison will create a file unison.dump "
     ^ "on each host, containing a text summary of the archive, immediately "
     ^ "after loading it.")

(* For all roots (local or remote), load the archive and cache *)
let loadArchives (optimistic: bool) =
  Globals.allRootsMap (fun r -> loadArchiveOnRoot r optimistic)
     >>= (fun checksums ->
  let identicals = archivesIdentical checksums in
  if not (optimistic || identicals) then
    raise (Util.Fatal (Printf.sprintf
      "The main archives belong to different commits. Preserve both replicas and \
       their archive directories. Check the host names, roots and state directories \
       before retrying. The local state directory is %s." Util.unisonDir));
  Lwt.return (identicals, checksums))


(*****************************************************************************)
(*                               Archive locking                             *)
(*****************************************************************************)

let releaseHeldLocks () =
  State.release_locks (State.current ())

let () = at_exit releaseHeldLocks

(* Attempt releasing locks when the connection is dropped (yet the process
   may remain running). This is normally done via exception handlers but
   these are not reliably run in all cases (as they are Lwt-based and may
   be stopped/collected before getting a chance to run; also restricted when
   there is no more communication between client and server). *)
(* Connection cleanup must only release locks owned by this context. A
   process-wide resource registry would include other parked comparisons. *)
let () = Remote.at_conn_close releaseHeldLocks

let acquireLock name =
  if Lock.acquire name then begin
    Hashtbl.replace (State.current ()).heldLocks name true;
    true
  end else false

let releaseLock name =
  let held = (State.current ()).heldLocks in
  if Hashtbl.mem held name then begin
    Hashtbl.remove held name;
    Lock.release name
  end

(* A comparison of the same pair by its current letters must also
   contend with the review, even though it has separate history. *)
let archiveLocks fspath =
  let (lockFilename, _) = archiveName fspath Lock in
  let lockFile = Util.fileInUnisonDir lockFilename in
  if List.exists (fun (_, f) -> Option.is_some (Globals.labeledPath f)) (Globals.rootsList ()) then
    let name = globalRootName ~labels:false (Common.Local, fspath) in
    let _, digest = archiveDigest name (pairName ~labels:false) in
    let physical = Util.fileInUnisonDir ("lk" ^ digest) in
    if physical <> lockFile then [lockFile; physical] else [lockFile]
  else [lockFile]

let lockArchiveLocal fspath =
  let rec lock = function
    | [] -> None
    | file :: rest ->
        if not (acquireLock file) then
          Some (Printf.sprintf "Archive lock in use: %s on host %s"
                  file (Os.myCanonicalHostName ()))
        else match lock rest with
          | None -> None
          | Some _ as busy -> releaseLock file; busy
          | exception e -> releaseLock file; raise e
  in
  lock (archiveLocks fspath)

let lockArchiveOnRoot: Common.root -> unit -> string option Lwt.t =
  Remote.registerRootCmd
    "lockArchive" Umarshal.unit Umarshal.(option string) (fun (fspath, ()) -> Lwt.return (lockArchiveLocal fspath))

let unlockArchiveLocal fspath = List.iter releaseLock (archiveLocks fspath)

let unlockArchiveOnRoot: Common.root -> unit -> unit Lwt.t =
  Remote.registerRootCmd
    "unlockArchive" Umarshal.unit Umarshal.unit
    (fun (fspath, ()) -> Lwt.return (unlockArchiveLocal fspath))

let ignorelocks =
  Prefs.createBool "ignorelocks" false
    ~category:(`Advanced `General)
    "ignore active archive locks (dangerous!)"
    ("Bypassing active archive locks can corrupt synchronization state. "
     ^ "The operating system releases locks on exit. Unlocked files left "
     ^ "on disk are reused automatically.")

let lockArchives () =
  let st = State.current () in
  if st.locked then
    Lwt.return ()
  else
  (* Wait for both attempts even if one lock file cannot be created. The
     pair isn't marked locked yet, so unlockArchives would miss its peer. *)
  Globals.allRootsMap (fun r ->
    Lwt.catch (fun () -> lockArchiveOnRoot r () >>= fun v -> Lwt.return (Ok v))
      (fun e -> Lwt.return (Result.Error e))) >>= (fun result ->
  let failure = List.find_map (function Result.Error e -> Some e | Ok _ -> None) result in
  let busy = List.filter_map (function Ok v -> v | Error _ -> None) result in
  if Option.is_some failure || (busy <> [] && not (Prefs.read ignorelocks)) then begin
    Globals.allRootsIter2
      (fun r st ->
         match st with
           Ok None -> unlockArchiveOnRoot r ()
         | _ -> Lwt.return ())
      result >>= (fun () ->
    Option.iter raise failure;
    raise
      (Util.Fatal
         (String.concat "\n"
            (["Warning: the archives are locked by another running instance of "
              ^ Uutil.myName ^ "."]
             @ busy @
              ["Finish or close the other comparison before retrying."]))))
    end else begin
      st.locked <- true;
      Lwt.return ()
    end)

let unlockArchives () =
  let st = State.current () in
  if st.locked then begin
    Globals.allRootsIter (fun r -> unlockArchiveOnRoot r ()) >>= (fun () ->
    st.locked <- false;
    Lwt.return ())
  end else
    Lwt.return ()

(*************************************************************************)
(*                          CRASH RECOVERY                               *)
(*************************************************************************)

(* We avoid getting into an unsafe situation if the synchronizer is
   interrupted during the writing of the archive files by adopting a
   simple joint commit protocol.

   The invariant that we maintain at all times is:
      if all hosts have a temp archive,
        then these temp archives contain coherent information
      if NOT all hosts have a temp archive,
        then the regular archives contain coherent information

   When we WRITE archives (markUpdated), we maintain this invariant
   as follows:
     - first, write all archives to a temporary filename
     - then copy all the temp files to the corresponding regular archive
       files
     - finally, delete all the temp files

   Before we LOAD archives (findUpdates), we perform a crash recovery
   procedure, in case there was a crash during any of the above operations.
     - if all hosts have a temporary archive, we validate the complete
       generation before copying it to the regular archive names
     - otherwise, if some hosts have temporary archives, we delete them
*)

let archivesExistOnRoot: Common.root -> unit -> (bool * bool) Lwt.t =
  Remote.registerRootCmd
    "archivesExist" Umarshal.unit Umarshal.(prod2 bool bool id id)
    (fun (fspath,rootsName) ->
       let (oldname,_) = archiveName fspath MainArch in
       let oldexists =
         System.file_exists (Util.fileInUnisonDir oldname) in
       let (newname,_) = archiveName fspath NewArch in
       let newexists =
         System.file_exists (Util.fileInUnisonDir newname) in
       Lwt.return (oldexists, newexists))

let forall = List.for_all (fun x -> x)
let exists = List.exists (fun x -> x)

(* A complete set of names alone cannot establish a coherent commit.
   Check the same digest and commit marker as loadArchives, without
   publishing anything or populating the main archive caches. *)
let stagedArchiveSummary =
  let cmd = "stagedArchiveSummary" in
  let read = Remote.registerRootCmd cmd Umarshal.unit
    Umarshal.(option (prod2 string string id id))
    (fun (fspath, ()) ->
      let name, root = archiveName fspath NewArch in
      let archive = loadArchiveLocal (Util.fileInUnisonDir name) root in
      Lwt.return (Option.map (fun (tree, hash, magic, props) ->
        if Sys.win32 then ignore (windowsRootId fspath tree (archivedRootId props));
        hash, magic) archive))
  in
  fun root ->
    Remote.commandAvailable root cmd >>= fun available ->
    if available then read root ()
    else Lwt.fail (Util.Fatal
      "The peer cannot validate staged archives. Use matching veloUnison builds before retrying.")

let doArchiveCrashRecovery () =
  (* Check which hosts have copies of the old/new archive *)
  Globals.allRootsMap (fun r -> archivesExistOnRoot r ()) >>= (fun exl ->
  let oldnamesExist,newnamesExist =
    List.split exl
  in

  (* Do something with the new archives, if there are any *)
  begin if forall newnamesExist then begin
    Globals.allRootsMap stagedArchiveSummary >>= fun summaries ->
    if not (archivesIdentical summaries) then
      raise (Util.Fatal
        "Staged archives are missing or belong to different commits. \
         Preserve the archive directories on both replicas before investigating.");
    Util.warn
      (Printf.sprintf
         "Warning: %s may have terminated abnormally last time.\n\
          A new archive exists on all hosts: I'll use them.\n"
         Uutil.myName);
    Globals.allRootsIter (fun r -> postCommitArchiveOnRoot r ()) >>= (fun () ->
    Globals.allRootsIter (fun r -> removeArchiveOnRoot r NewArch) >>= (fun () ->
    (* Re-query archive presence now that MainArch has been installed on all roots *)
    Globals.allRootsMap (fun r -> archivesExistOnRoot r ()) >>= (fun exl' ->
    Lwt.return (fst (List.split exl')))))
  end else if exists newnamesExist then begin
    Util.warn
      (Printf.sprintf
         "Warning: %s may have terminated abnormally last time.\n\
          A new archive exists on some hosts only; it will be ignored.\n"
         Uutil.myName);
    Globals.allRootsIter (fun r -> removeArchiveOnRoot r NewArch) >>= (fun () ->
    Lwt.return oldnamesExist)
  end else
    Lwt.return oldnamesExist
  end >>= (fun oldnamesExist ->

  (* Now verify that there are old archives on all hosts *)
  if forall oldnamesExist then begin
    (* We're happy *)
    (State.current ()).foundArchives <- true;
    Lwt.return ()
  end else if exists oldnamesExist then
    Globals.allRootsMap
      (fun r -> archiveNameOnRoot r MainArch) >>= (fun names ->
    let locations =
      List.map
        (fun (name,host,exists) ->
          Printf.sprintf "  Archive %s on host %s %s"
            name
            host
            (if exists then "is present" else "is missing"))
        names in
    raise
      (Util.Fatal
         (String.concat "\n"
            (["An archive is missing for one replica."]
             @ locations @
             ["Preserve both replicas and the remaining archives.";
              "Check the selected roots and state directories before retrying."]))))
  else begin
    (State.current ()).foundArchives <- false;
    let expectedRoots =
      String.concat "\n\t" (List.map root2string (Globals.rootsList ())) in
     Util.warn
     ("No archive files were found for these roots, whose canonical names are:\n\t"
     ^ expectedRoots ^ "\nThis can happen either\n"
     ^ "because this is the first time you have synchronized these roots, \n"
     ^ "or because you have upgraded Unison to a new version with a different\n"
     ^ "archive format.  \n\n"
     ^ "Update detection may take a while on this run if the replicas are \n"
     ^ "large.\n\n"
     ^ "Unison will assume that the 'last synchronized state' of both replicas\n"
     ^ "was completely empty.  This means that any files that are different\n"
     ^ "will be reported as conflicts, and any files that exist only on one\n"
     ^ "replica will be judged as new and propagated to the other replica.\n"
     ^ "If the two replicas are identical, then no changes will be reported.\n\n"
     ^ "If you see this message repeatedly, it may be because one of your machines\n"
     ^ "is getting its address from DHCP, which is causing its host name to change\n"
     ^ "between synchronizations.  See the documentation for the UNISONLOCALHOSTNAME\n"
     ^ "environment variable for advice on how to correct this.\n"
     ^ "\n"
     (* ^ "\nThe expected archive names were:\n" ^ expectedNames *) );
    Lwt.return ()
  end))

(*************************************************************************
                       Update a part of an archive
 *************************************************************************)

(* perform [action] on the relative path [rest] in the archive.  If it
   returns [(ar, result)], then update archive with [ar] at [rest] and
   return [result]. *)
let rec updatePathInArchive archive fspath
    (here: Path.local) (rest: 'a Path.path)
    (action: archive -> Path.local -> archive):
    archive
    =
  debugverbose
    (fun() ->
      Printf.eprintf "updatePathInArchive %s %s [%s] [%s]\n"
        (archive2string archive) (Fspath.toDebugString fspath)
        (Path.toString here) (Path.toString rest));
  match Path.deconstruct rest with
    None ->
      action archive here
  | Some(name, rest') ->
      let (desc, name', child, otherChildren) =
        match archive with
          ArchiveDir (desc, children) ->
            begin try
              let (name', child) = NameMap.findi name children in
              (desc, name', child, NameMap.remove name children)
            with Not_found ->
              (desc, name, NoArchive, children)
            end
        | _ ->
            (Props.dummy, name, NoArchive, NameMap.empty) in
      match
        updatePathInArchive child fspath (Path.child here name') rest' action
      with
        NoArchive ->
          if NameMap.is_empty otherChildren && desc == Props.dummy then
            NoArchive
          else
            ArchiveDir (desc, otherChildren)
      | child ->
          ArchiveDir (desc, NameMap.add name' child otherChildren)

(*************************************************************************)
(*                  Extract of a part of a archive                       *)
(*************************************************************************)

(* Get the archive found at [rest] of [archive] *)
let rec getPathInArchive archive here rest =
  match Path.deconstruct rest with
    None ->
      (here, archive)
  | Some (name, rest') ->
      let (name', child) =
        match archive with
          ArchiveDir (desc, children) ->
            begin try
              NameMap.findi name children
            with Not_found ->
              (name, NoArchive)
            end
        | _ ->
            (name, NoArchive)
      in
      getPathInArchive child (Path.child here name') rest'

let archivePathLocal fspath path =
  let root = thisRootsGlobalName fspath in
  let (localPath, _) = getPathInArchive (getArchive root) Path.empty path in
  localPath

let translatePathLocal fspath path =
  (* The drive can be remapped between actions in a single pass. Matching
     contents at the next path do not prove this is still the same tree. *)
  let localPath = archivePathLocal fspath path in
  checkReplicaRoot ~path:localPath fspath;
  localPath

let translatePath =
  Remote.registerRootCmd "translatePath" Path.m Path.mlocal
    (fun (fspath, path) -> Lwt.return (translatePathLocal fspath path))

(***********************************************************************
                             MOUNT POINTS
************************************************************************)

let mountpoints =
  Prefs.createStringList "mountpoint"
    ~category:(`Advanced `General)
    "abort if this path does not exist"
    ("Including the preference \\texttt{-mountpoint PATH} causes Unison to "
     ^ "check, at the end of update detection, that \\texttt{PATH} exists "
     ^ "within each root, and abort if not.  This can avoid synchronzing when"
     ^ "removable media is not mounted.  This preference can be given more than once.  "
     ^ "See \\sectionref{mountpoints}{Mount Points and Removable Media}.")

let abortIfAnyMountpointsAreMissing fspath =
  List.iter
    (fun s ->
       let path = Path.fromString s in
       if not (Os.exists fspath path) then
         raise (Util.Fatal
           (Printf.sprintf "Path %s/%s is designated as a mountpoint, but points to nothing on host %s\n"
             (Fspath.toPrintString fspath) (Path.toString path)
             (Os.myCanonicalHostName ()))))
    (Prefs.read mountpoints)

(***********************************************************************
                           Set of paths
************************************************************************)

type pathTree = PathTreeLeaf
              | PathTreeNode of pathTree NameMap.t

let rec addPathToTree path tree =
  match Path.deconstruct path, tree with
    None, _ | _, Some PathTreeLeaf ->
      PathTreeLeaf
  | Some (nm, p), None ->
      PathTreeNode (NameMap.add nm (addPathToTree p None) NameMap.empty)
  | Some (nm, p), Some (PathTreeNode children) ->
      let t = try Some (NameMap.find nm children) with Not_found -> None in
      PathTreeNode (NameMap.add nm (addPathToTree p t) children)

let rec removePathFromTree path tree =
  match Path.deconstruct path, tree with
    None, _ ->
      None
  | Some (nm, p), PathTreeLeaf ->
      Some tree
  | Some (nm, p), PathTreeNode children ->
      try
        let t = NameMap.find nm children in
        match removePathFromTree p t with
          None ->
            let newChildren = NameMap.remove nm children in
            if NameMap.is_empty newChildren then None else
            Some (PathTreeNode newChildren)
        | Some t ->
            Some (PathTreeNode (NameMap.add nm t children))
      with Not_found ->
        Some tree

let pathTreeOfList l =
  List.fold_left (fun t p -> Some (addPathToTree p t)) None l

let removePathsFromTree l treeOpt =
  List.fold_left
    (fun t p ->
       match t with
         None   -> None
       | Some t -> removePathFromTree p t)
    treeOpt l

let rec getSubTree path tree =
  match Path.deconstruct path, tree with
    None, _ ->
      Some tree
  | Some (nm, p), PathTreeLeaf ->
      Some PathTreeLeaf
  | Some (nm, p), PathTreeNode children ->
      try
        let t = NameMap.find nm children in
        getSubTree p t
      with Not_found ->
        None

(***********************************************************************
                           UPDATE DETECTION
************************************************************************)

(* Generate a tree of changes. Also, update the archive in case some
   timestamps have been changed without the files being actually updated. *)

let fastcheck =
  Prefs.createBoolWithDefault "fastcheck"
    ~category:(`Advanced `Syncprocess)
    "do fast update detection (true/false/default)"
    ( "When this preference is set to \\verb|true|, \
       Unison will use the modification time and length of a file as a
       `pseudo inode number' \
       when scanning replicas for updates, \
       instead of reading the full contents of every file.  (This does not \
       apply to the very first run, when Unison will always scan \
       all files regardless of this switch).  Under \
       Windows, this may cause Unison to miss propagating an update \
       if the modification time and length of the \
       file are both unchanged by the update.  However, Unison will never \
       {\\em overwrite} such an update with a change from the other \
       replica, since it always does a safe check for updates just \
       before propagating a change.  Thus, it is reasonable to use \
       this switch under Windows most of the time and occasionally \
       run Unison once with {\\tt fastcheck} set to \
       \\verb|false|, if you are \
       worried that Unison may have overlooked an update. \
       For backward compatibility, \
       \\verb|yes|, \\verb|no|, and \\verb|default| can be used in place \
       of \\verb|true|, \\verb|false|, and \\verb|auto|.  See \
       \\sectionref{fastcheck}{Fast Update Detection} for more information.")

let useFastChecking () =
      Prefs.read fastcheck = `True
   || (Prefs.read fastcheck = `Default (*&& Sys.unix*))

(* Optional for a peer that predates it: such a peer always opens each file,
   which is the safe reading of [true]. *)
let openEachFile =
  Prefs.createBool "openeachfile" false
    ~category:(`Advanced `Syncprocess)
    ~local:true
    "open each file to read its size and time during update detection"
    ("On Windows, Unison normally reads the size, modification time and \
      attributes of the files in a directory from the directory listing, \
      without opening each file. NTFS updates a directory entry lazily. \
      If a file has several hard links and is changed through another \
      name, its entry here can show the old size and time until something \
      opens the file by this name, so Unison misses the change. A program \
      that still has a file open for writing can also leave the entry \
      behind until it flushes or closes the file. When this preference is \
      set to {\\tt true}, Unison opens each file instead, which is slower. \
      Unison still checks a file again just before replacing it. Network \
      shares, links and file systems without this listing always open each \
      file.")

let matchByTime =
  Prefs.createBool "matchbytime" false
    ~category:(`Advanced `Syncprocess)
    ~local:true
    "compare new files by time and size where possible"
    "Normally Unison reads every file it has no record of, so the first \
     comparison of two large folders can take hours. When this preference is \
     set to {\\tt true}, a file that is new in both replicas, with the same \
     name, size and modification time, counts as equal without being read. \
     A new file whose name does not exist in the other replica is not read \
     either until it is copied, so {\\tt moves-experimental} recognizes \
     it as a renamed file only by its file number. All other new files are still read. \
     If two files taken as equal do differ, Unison \
     does not notice until one of them changes, and then replaces the other. \
     Run once with {\\tt fastcheck = false} to read all files and find such \
     differences. This applies to two local replicas and has no effect when \
     {\\tt fastcheck} is {\\tt false}."

let parallelHash =
  Prefs.createBoolWithDefault "parallelhash" ~local:true
    ~category:(`Advanced `Syncprocess)
    "read small new files in parallel during Windows comparison \
     (true/false/default)"
    "Use up to four simultaneous reads for new files up to 1 MiB on local \
     Windows volumes with directory metadata. With {\\tt default}, each \
     replica gets parallel reads only if Windows reports that its volume has \
     no seek penalty, as for an SSD. Hard drives, network and removable \
     drives and unidentified devices are read one file at a time. On a cold \
     USB hard drive, parallel reads made a first comparison 67% slower. \
     {\\tt true} forces parallel reads and {\\tt false} disables them. \
     When two Windows roots have verified distinct physical disks, Compare \
     can also overlap their reads. False disables this too. Sync checks \
     are always serial."

(* Decided per replica, since a pair can join an SSD and a hard drive. *)
let parallelReads fspath =
  match Prefs.read parallelHash with
  | `True -> true
  | `False -> false
  | `Default ->
      System.windows_no_seek_penalty (System.extendedPath (Fspath.toString fspath))

let immutable = Pred.create "immutable"
  ~category:(`Advanced `Sync)
  ("This preference specifies paths for directories whose \
     immediate children are all immutable files --- i.e., once a file has been \
     created, its contents never changes.  When scanning for updates, \
     Unison does not check whether these files have been modified; \
     this can speed update detection significantly (in particular, for mail \
     directories).")

let immutablenot = Pred.create "immutablenot"
  ~category:(`Advanced `Sync)
  ("This preference overrides {\\tt immutable}.")

type scanInfo =
    { fastCheck : bool;
      hashPool : Fingerprint.pool option;
      dirFastCheck : bool;
      dirStamp : Props.dirChangedStamp;
      rescanProps : bool;
      archHash : string;
      showStatus : bool;
      (* Take file details from directory listings where Windows offers
         them. Only for a scan before review: an entry can lag behind the
         file, so checks just before changing files must query it. *)
      listingStats : bool;
      (* The other replica, if new files may be compared by time and size *)
      peer : peer;
      (* The files of this replica at the last sync, by file number, if moved
         files are to be recognized *)
      previous : previousFiles Lazy.t option }

and previousFiles =
  (int, Path.local * Props.t * Os.fullfingerprint
        * Fileinfo.stamp * Osx.ressStamp) Hashtbl.t

and peer =
  | NoPeer
  | Peer of Fspath.t
  | PeerLacksFolder (* It has nothing at or below the current folder *)

(** Status display **)

let bigFileLength = 10 * 1024
let bigFileLengthFS = Uutil.Filesize.ofInt bigFileLength
let smallFileLength = 1024

(* Note that we do *not* want to do any status displays from the server
   side, since this will cause the server to block until the client has
   finished its own update detection and can receive and acknowledge
   the status display message -- thus effectively serializing the client
   and server! *)
let showStatusAddLength scanInfo info =
  let st = State.current () in
  let len1 = Props.length info.Fileinfo.desc in
  let len2 = Osx.ressLength info.Fileinfo.osX.Osx.ressInfo in
    if len1 >= bigFileLengthFS || len2 >= bigFileLengthFS then
      st.fileLength <- bigFileLength
    else
      st.fileLength <-
        min bigFileLength
          (st.fileLength + Uutil.Filesize.toInt len1 + Uutil.Filesize.toInt len2)

let showStatus scanInfo path =
  let st = State.current () in
  if scanInfo.showStatus && not (Path.isEmpty path) then
    st.entriesExamined <- st.entriesExamined + 1;
  st.fileLength <- st.fileLength + smallFileLength;
  if st.fileLength >= bigFileLength then begin
    st.fileLength <- 0;
    let t = Unix.gettimeofday () in
      if t -. st.t0 > 0.05 then begin
        if scanInfo.showStatus then
          Uutil.showUpdateStatus (Path.toString path);
        Abort.checkAll ();
        st.t0 <- t
      end
  end

let showStatusDir scanInfo path =
  let st = State.current () in
  let t = Unix.gettimeofday () in
  if t -. st.t0 > 0.05 then begin
    if scanInfo.showStatus then
      Uutil.showUpdateStatus (Path.toString path);
    Abort.checkAll ();
    st.t0 <- t
  end

(* BCP (4/09) The code above tries to be smart about showing status messages
   at regular intervals, but people seem to find this confusing.
   I tried replace all this with something simpler -- just show directories as
   they are scanned -- but this seems worse: it prints far too much stuff.
   So I'm going to revert to the old version. *)
(*
  let showStatus path = ()
  let showStatusAddLength info = ()
  let showStatusDir path =
  if not !Trace.runningasserver then begin
  Trace.statusDetail ("scanning... " ^ Path.toString path);
  end
*)

(* ------- *)

let absentInfo = Common.New

let oldInfoOf archive =
  match archive with
    ArchiveDir  (oldDesc, _) ->
      Common.PrevDir oldDesc
  | ArchiveFile (oldDesc, dig, oldStamp, ress) ->
      Common.PrevFile (oldDesc, dig, oldStamp, ress)
  | ArchiveSymlink _ ->
      Common.PrevSymlink
  | NoArchive ->
      absentInfo

(* Check whether the directory immediate children may have changed *)
let rec noChildChange childUpdates =
  match childUpdates with
    [] ->
      true
  | (_, Updates (File _, PrevFile _)) :: rem
  | (_, Updates (Dir _, PrevDir _)) :: rem
  | (_, Updates (Symlink _, PrevSymlink)) :: rem ->
      noChildChange rem
  | _ ->
      false

(* Check whether the directory contents is different from what is in
   the archive *)
let directoryCheckContentUnchanged
      currfspath path info archDesc childUpdates scanInfo =
  if not scanInfo.dirFastCheck then
    Props.setDirChangeFlag archDesc Props.changedDirStamp 0
  else if
    noChildChange childUpdates
      &&
    let (info', dataUnchanged, ressUnchanged) =
      Fileinfo.unchanged currfspath path info in
    dataUnchanged
  then begin
    let (archDesc, updated) =
      let inode =
        match Fileinfo.stamp info with Fileinfo.InodeStamp i -> i | _ -> 0 in
      Props.setDirChangeFlag archDesc scanInfo.dirStamp inode in
    if updated then
      debugverbose (fun()->
        Util.msg "Contents of directory %s marked unchanged\n"
          (Fspath.toDebugString (Fspath.concat currfspath path)));
    (archDesc, updated)
  end else begin
    let (archDesc, updated) =
      Props.setDirChangeFlag archDesc Props.changedDirStamp 0 in
    if updated then
      debugverbose (fun()->
        Util.msg "Contents of directory %s marked changed\n"
          (Fspath.toDebugString (Fspath.concat currfspath path)));
    (archDesc, updated)
  end

(* Check whether the list of children of a directory is clearly unchanged *)
let dirContentsClearlyUnchanged info archDesc scanInfo =
  scanInfo.dirFastCheck
    &&
  let inode =
   match Fileinfo.stamp info with Fileinfo.InodeStamp i -> i | _ -> 0 in
  Props.dirMarkedUnchanged archDesc scanInfo.dirStamp inode
    &&
  Props.same_time info.Fileinfo.desc archDesc
    &&
  (* Check the date is meaningful: the root directory of a FAT
     filesystem does not have modification time, so the time returned
     by [stat] is usually way in the past. *)
  Props.time archDesc >= 631152000. (* Jan 1, 1990 *)

(* Check whether a file's permissions have not changed *)
let isPropUnchanged desc archiveDesc = Props.similar desc archiveDesc

(* Handle file permission change *)
let checkPropChange desc archive archDesc =
  if isPropUnchanged desc archDesc then begin
    debugverbose (fun() -> Util.msg "  Unchanged file\n");
    NoUpdates
  end else begin
    debug (fun() -> Util.msg "  File permissions updated\n");
    Updates (File (desc, ContentsSame), oldInfoOf archive)
  end

(* Check whether a file has changed has changed, by comparing its digest and
   properties against [archDesc], [archFp], and [archStamp].
   Returns a pair (optArch, ui) where [optArch] is *not* None when the file remains
   unchanged but time might be changed.  [optArch] is used by [buildUpdate]
   series functions to compute the _old_ archive with updated time stamp
   (thus, there will no false update the next time) *)
let checkContentsChange
      currfspath path info archive archDesc archFp archStamp archRess scanInfo
   : archive option * Common.updateItem
   =
  debug (fun () ->
           Util.msg "checkContentsChange: ";
           begin
             match archStamp with
               Fileinfo.InodeStamp inode ->
                 (Util.msg "archStamp is inode (%d)" inode;
                  Util.msg " / info.inode (%d)" info.Fileinfo.inode)
             | Fileinfo.NoStamp ->
                 (Util.msg "archStamp is no-stamp")
             | Fileinfo.RescanStamp ->
                 (Util.msg "archStamp is rescan-possibly-updated")
           end;
           Util.msg " / times: %f = %f... %b"
             (Props.time archDesc) (Props.time info.Fileinfo.desc)
             (Props.same_time info.Fileinfo.desc archDesc);
           Util.msg " / lengths: %s - %s"
             (Uutil.Filesize.toString (Props.length archDesc))
             (Uutil.Filesize.toString  (Props.length info.Fileinfo.desc));
           Util.msg "\n");
  let resetCTimeAtRescan () =
    if not scanInfo.rescanProps || Props.same_ctime archDesc Props.dummy then
      None
    else (* Props changed when props rescan was requested: reset ctime *)
      let newprops = Props.resetCTime archDesc Props.dummy in
      Some (ArchiveFile (newprops, archFp, archStamp, archRess))
  in
  let fastCheck = scanInfo.fastCheck in
  let dataClearlyUnchanged =
    Fpcache.dataClearlyUnchanged fastCheck path info archDesc archStamp in
  let ressClearlyUnchanged =
    Fpcache.ressClearlyUnchanged fastCheck info archRess dataClearlyUnchanged
  in
  if dataClearlyUnchanged && ressClearlyUnchanged then begin
    Xferhint.insertEntry currfspath path archFp;
    let propsUpdates = checkPropChange info.Fileinfo.desc archive archDesc in
    let propsChanged = propsUpdates <> NoUpdates in
    (* ctime in the archive is updated under two conditions only: if there is
       nothing to propagate, or props changed while a props rescan was
       requested (in this case the ctime is reset to force a rescan every time
       until the sync is completed). Otherwise, if propagation fails (or the
       user skips this file) and times in archive are updated anyway then the
       changes that failed to propagate may be missed at the next scan. *)
    let optArch =
      if propsChanged then resetCTimeAtRescan ()
      else if Props.same_ctime info.Fileinfo.desc archDesc then None
      else (* Nothing, other than ctime, changed: update ctime in archive *)
        let newprops = Props.setTime archDesc info.Fileinfo.desc in
        Some (ArchiveFile (newprops, archFp, archStamp, archRess))
    in
    optArch, propsUpdates
  end else begin
    debugverbose (fun() -> Util.msg "  Double-check possibly updated file\n");
    showStatusAddLength scanInfo info;
    let (newDesc, newFp, newStamp, newRess) =
      Fpcache.fingerprint fastCheck currfspath path info
        (if dataClearlyUnchanged then Some archFp else None) in
    Xferhint.insertEntry currfspath path newFp;
    debug (fun() -> Util.msg "  archive digest = %s   current digest = %s\n"
             (Os.fullfingerprint_to_string archFp)
             (Os.fullfingerprint_to_string newFp));
    if archFp = newFp then begin
      let propsUpdates = checkPropChange newDesc archive archDesc in
      let propsChanged = propsUpdates <> NoUpdates in
      (* Only update the archive if there is nothing to propagate (with one
         exception, see the comment about resetting ctime above). Otherwise,
         if propagation fails and times in archive are updated anyway then the
         changes that failed to propagate may be missed at the next scan. *)
      begin if propsChanged then
        resetCTimeAtRescan ()
      else
      let newprops = Props.setTime archDesc newDesc in
      let newarch = ArchiveFile (newprops, archFp, newStamp, newRess) in
      debugverbose (fun() ->
        Util.msg "  Contents match: update archive with new time...%f\n"
                   (Props.time newprops));
      Some newarch end, propsUpdates
    end else begin
      debug (fun() -> Util.msg "  Updated file\n");
      (* [BCP 5/2011] We might add a sanity check here: if the file contents
         have changed but the modtime has not, signal an error.  I.e., abort if
           Props.same_time info.Fileinfo.desc archDesc
         is true at this point.
      *)
      None,
      Updates (File (newDesc, ContentsUpdated (newFp, newStamp, newRess)),
               oldInfoOf archive)
    end
  end


(* Apply the same rules to both replicas. Even a Windows directory may
   contain distinct names that compare equal after Unicode normalization. *)
let checkFilename s =
  if Name.badEncoding s then
    `BadEnc
  else if
    (* Don't check unless we are syncing with Windows *)
    Prefs.read Globals.someHostIsRunningWindows &&
    Name.badFile s
  then
    `BadName
  else
    `Ok

(* A missing name may come from the watcher or an older archive. Validate
   it before attempting to stat that path. *)
let absentFilename name =
  match checkFilename name with
  | `Ok -> `Abs
  | (`BadEnc | `BadName) as problem -> problem

(* Canonically equivalent names may render identically. Identify the first
   differing scalar as well as both paths, without dumping a whole filename
   as escaped bytes. *)
let differingScalars a b =
  let scalar s i =
    if i = String.length s then None else Some (String.get_utf_8_uchar s i)
  in
  let describe = function
    | None -> "end of name"
    | Some d -> Printf.sprintf "U+%04X" (Uchar.to_int (Uchar.utf_decode_uchar d))
  in
  let rec loop i =
    match scalar a i, scalar b i with
    | Some x, Some y when Uchar.utf_decode_is_valid x && x = y ->
        loop (i + Uchar.utf_decode_length x)
    | None, None -> ""
    | x, y -> Printf.sprintf " (%s and %s)" (describe x) (describe y)
  in
  loop 0

let filenameError parent name status =
  let path n = Path.toString (Path.child parent n) in
  Error (match status with
    | `Dup other ->
        Printf.sprintf
          "Filename collision: '%s' and '%s'%s match under the current case \
           and Unicode rules. Rename one of them and compare again."
          (path name) (path other)
          (differingScalars (Name.toString name) (Name.toString other))
    | `BadEnc ->
        Printf.sprintf "The filename '%s' is not valid UTF-8." (path name)
    | `BadName ->
        Printf.sprintf
          "The filename '%s' is not allowed under Windows. Check for a reserved \
           device name, invalid character, trailing dot or space. Rename it \
           and compare again." (path name))

let groupChildren names =
  (* Return one entry per equivalence class in ascending NameMap order.
     Preserve a second spelling for diagnostics, even for larger groups. *)
  let rec group acc name status = function
    | other :: rest when Name.eq name other ->
        group acc name (`Dup other) rest
    | remaining ->
        next ((name, status) :: acc) remaining
  and next acc = function
    | [] -> acc
    | name :: rest -> group acc name (checkFilename name) rest
  in
  next [] (List.sort (fun a b -> Name.compare b a) names)

let getChildren fspath path = groupChildren (Os.childrenOf fspath path)

(* Children, and the [lstat] result the listing gave for a name. *)
let getChildrenWithStats useListing fspath path =
  if not useListing then (getChildren fspath path, fun _ -> None) else
  let entries = Os.childrenWithStats fspath path in
  let stats = Hashtbl.create (List.length entries) in
  List.iter
    (fun (name, st) -> Option.iter (Hashtbl.replace stats name) st) entries;
  (groupChildren (List.map fst entries), Hashtbl.find_opt stats)

(* Moves of files keep their file number, size and time. This is the evidence
   on which an unchanged file at its old path is not read again either. *)

(* Set by [Moves], which depends on this module *)
let detectMoves = ref (fun () -> false)

(* Files that were not read can share a pseudo-fingerprint. To follow such a
   file, identify it by its path at the last sync, in any spelling. *)
let movedFingerprint path desc fp =
  if not (Os.isPseudoFingerprint fp) then fp else
  let old = (Case.ops ())#normalizeMatchedString (Path.toString path) in
  Os.pseudoFingerprint (Path.fromString ("moved/" ^ old)) (Props.length desc)

let previousFiles archive =
  let t = Hashtbl.create 1024 in
  let rec add path = function
    | ArchiveFile (desc, fp, (Fileinfo.InodeStamp n as stamp), ress)
      when n <> 0 ->
        Hashtbl.add t n (path, desc, fp, stamp, ress)
    | ArchiveDir (_, children) ->
        NameMap.iter (fun nm a -> add (Path.child path nm) a) children
    | ArchiveFile _ | ArchiveSymlink _ | NoArchive -> () in
  add Path.empty archive;
  t

let mayHaveMoved scanInfo stats =
  match scanInfo.previous with
  | None -> false
  | Some files ->
      Hashtbl.mem (Lazy.force files) (stats.Unix.LargeFile.st_ino land 0x3FFFFFFF)

(* Excel files are never trusted without reading them. Read one that may have
   moved, to find out whether it still has the contents of the last sync. *)
let mustReadMoved scanInfo path info =
  Fpcache.excelFile path &&
  match scanInfo.previous with
  | None -> false
  | Some files -> Hashtbl.mem (Lazy.force files) info.Fileinfo.inode

(* The fingerprint that a new file had at its previous path *)
let previousFingerprint scanInfo path info =
  Option.bind scanInfo.previous (fun files ->
    Hashtbl.find_all (Lazy.force files) info.Fileinfo.inode
    |> List.find_map (fun (old, desc, fp, stamp, ress) ->
         let data = Fpcache.dataClearlyUnchanged true path info desc stamp in
         if data && Fpcache.ressClearlyUnchanged true info ress data
         then Some (movedFingerprint old desc fp) else None))

(* What the other replica has in the folder being scanned. That folder is
   listed at most once, and only if needed. *)
type peerFolder =
  { (* A regular file with exactly this name, time and size *)
    has : Name.t -> float -> Uutil.Filesize.t -> bool;
    (* Certain that no entry has this name in any spelling *)
    lacks : Name.t -> bool }

let peerFolder scanInfo path =
  match scanInfo.peer with
  | NoPeer -> { has = (fun _ _ _ -> false); lacks = fun _ -> false }
  | PeerLacksFolder -> { has = (fun _ _ _ -> false); lacks = fun _ -> true }
  | Peer root ->
      let folder = Fspath.concat root path in
      let failed = function
        | Unix.Unix_error _ | Util.Transient _ -> true
        | _ -> false in
      let listing = lazy (
        try Fs.directory_stats folder with e when failed e -> None) in
      let stats = lazy (
        if not scanInfo.listingStats then None else
        Option.map (fun l ->
          let t = Hashtbl.create (List.length l) in
          List.iter (fun (name, st) -> Option.iter (Hashtbl.replace t name) st) l;
          t) (Lazy.force listing)) in
      let stats nm =
        match Lazy.force stats with
        | Some t -> Hashtbl.find_opt t (Name.toString nm)
        | None ->
            try Some (Fs.lstat (Fspath.concat root (Path.child path nm)))
            with e when failed e -> None
      in
      let readNames () =
        let dir = Fs.opendir folder in
        Fun.protect ~finally:dir.Fs.closedir (fun () ->
          let rec loop l =
            match dir.Fs.readdir () with
            | name -> loop (name :: l)
            | exception End_of_file -> l in
          loop []) in
      (* [None] if the folder could not be listed *)
      let names = lazy (
        try
          let l = match Lazy.force listing with
            | Some l -> List.map fst l
            | None -> readNames () in
          Some (List.fold_left (fun m name ->
            NameMap.add (Name.fromString name) () m) NameMap.empty l)
        with e when failed e -> None) in
      { has = (fun nm time length ->
          match stats nm with
          | Some st ->
              st.Unix.LargeFile.st_kind = Unix.S_REG &&
              Uutil.Filesize.ofInt64 st.st_size = length &&
              Props.sameOrShiftedTimes st.st_mtime time
          | None -> false);
        lacks = fun nm ->
          match Lazy.force names with
          | Some m -> not (NameMap.mem nm m)
          | None -> false }

(* The key for [Fpcache.fingerprint] if a new file need not be read. Equal
   files share a key, without the path because its spelling can differ. The
   key of a file that is missing from the other replica names its own replica,
   so it never equals a file that appears there during the scan. *)
let unreadKey peer scanInfo path nm time length =
  if peer.has nm time length then
    (if Fpcache.excelFile path then None else Some Path.empty)
  else if peer.lacks nm then
    Some (Path.fromString (scanInfo.archHash ^ "/" ^ Path.toString path))
  else None

let readSyncLink fspath path =
  let link = Os.readLink fspath path in
  if Prefs.read Globals.allHostsAreRunningWindows then link
  else {link with Os.directory = None}

(* from a list of (name, archive) pairs {usually the items in the same
   directory}, build two lists: the first a named list of the _old_
   archives, with their timestamps updated for the files whose contents
   remain unchanged, the second a named list of updates; also returns
   whether the directory is now empty *)
let rec buildUpdateChildren
    fspath path (archChi: archive NameMap.t) unchangedChildren scanInfo
    : archive NameMap.t option * (Name.t * Common.updateItem) list *
      bool * bool
    =
  showStatusDir scanInfo path;
  Fswatch.scanDirectory path;
  let skip =
    Pred.test immutable (Path.toString path) &&
    not (Pred.test immutablenot (Path.toString path)) in

  if unchangedChildren then begin
    if skip then begin
      if Prefs.read Xferhint.xferbycopying then
        NameMap.iter
          (fun nm archive ->
             match archive with
               ArchiveFile (_, archFp, _, _) ->
                 Xferhint.insertEntry fspath (Path.child path nm) archFp
             | _ ->
                 ())
          archChi;
      (None, [], false, false)
    end else begin
      let updates = ref [] in
      let children = ref archChi in
      let handleChild nm archive =
        let path' = Path.child path nm in
        debugverbose (fun () -> Util.msg
          "buildUpdateChildren(handleChild): %s\n" (Path.toString path'));
        if Globals.shouldIgnore path' then begin
          (* We have to ignore paths which are in the archive but no
             longer exists in the filesystem. Note that we cannot
             reach this point for files that exists on the filesystem
             ([hasIgnoredChildren] below would have been true). *)
          debugignore (fun()->Util.msg "buildUpdateChildren: ignoring path %s\n"
                                (Path.toString path'))
        end else begin
          showStatus scanInfo path';
          let (arch,uiChild) =
            buildUpdateRec archive fspath path' scanInfo in
          if uiChild <> NoUpdates then
            updates := (nm, uiChild) :: !updates;
          match arch with
            None      -> ()
          | Some arch -> children := NameMap.add nm arch !children
        end in
      NameMap.iter handleChild archChi;
      let newChiOpt =
        if !children == archChi then None else Some !children
      in
      (* The Recon module relies on the updates to be sorted *)
      (newChiOpt, List.rev !updates, false, false)
    end
  end else
  let (children, childStats) =
    getChildrenWithStats scanInfo.listingStats fspath path in
  let peer = peerFolder scanInfo path in
  let curChildren = ref children in
  let emptied = not (NameMap.is_empty archChi) && !curChildren = [] in
  let hasIgnoredChildren = ref false in
  let updates = ref [] in
  let children = ref archChi in
  (* The only deferred case is a new regular file, which cannot update
     [children]. Finish visits in enumeration order before processing
     anything else, especially before descending into a subdirectory. *)
  let pending = Queue.create () in
  let finishOne () = (Queue.take pending) () in
  let drain () = while not (Queue.is_empty pending) do finishOne () done in
  let handleChild nm archive status =
    let path' = Path.child path nm in
    if Globals.shouldIgnore path' then begin
      hasIgnoredChildren := !hasIgnoredChildren || (archive <> NoArchive);
      debugignore (fun()->Util.msg "buildUpdateChildren: ignoring path %s\n"
                            (Path.toString path'));
      archive
    end else begin
      showStatus scanInfo path';
      match status with
        `Ok | `Abs ->
          if skip && archive <> NoArchive && status <> `Abs then begin
            begin match archive with
              ArchiveFile (_, archFp, _, _) ->
                Xferhint.insertEntry fspath path' archFp
            | _ ->
                ()
            end;
            archive
          end else begin
            let stats = childStats nm in
            let unread = unreadKey peer scanInfo path' nm in
            let scanInfo' =
              match scanInfo.peer, stats with
              | Peer _, Some {Unix.LargeFile.st_kind = Unix.S_REG; _} -> scanInfo
              | Peer _, _ when archive = NoArchive && peer.lacks nm ->
                  {scanInfo with peer = PeerLacksFolder}
              | _ -> scanInfo in
            let visit read =
              let (arch,uiChild) =
                buildUpdateRecWithStats ?read ~unread stats archive fspath path' scanInfo' in
              if uiChild <> NoUpdates then updates := (nm, uiChild) :: !updates;
              match arch with None -> archive | Some arch -> arch
            in
            match scanInfo.hashPool, archive, status, stats with
            | Some pool, NoArchive, `Ok, Some st
              when st.Unix.LargeFile.st_kind = Unix.S_REG &&
                   st.st_size <= 1048576L &&
                   st.st_mtime < Unix.gettimeofday () -. 2. &&
                   not (Path.followLink path') && Fpcache.canPrefetch path' &&
                   not (mayHaveMoved scanInfo st) &&
                   unread st.st_mtime (Uutil.Filesize.ofInt64 st.st_size) = None ->
                if Queue.length pending >= 16 then finishOne ();
                let read = Fingerprint.submit pool ~length:st.st_size fspath path' in
                Queue.add (fun () -> let a = visit (Some read) in assert (a = NoArchive)) pending;
                NoArchive
            | _ ->
                drain ();
                visit None
          end
      | (`Dup _ | `BadEnc | `BadName) as problem ->
          drain ();
          updates := (nm, filenameError path nm problem) :: !updates;
          archive
    end
  in
  let updateChild oldName name archive status =
    let child = handleChild name archive status in
    if oldName <> name && status = `Ok then
      children := NameMap.add name child (NameMap.remove oldName !children)
    else if child != archive then
      children := NameMap.add oldName child !children
  in
  let rec matchChild nm archive =
    match !curChildren with
      [] ->
        updateChild nm nm archive (absentFilename nm)
    | (nm', st) :: rem ->
        let c = Name.compare nm nm' in
        if c < 0 then
          updateChild nm nm archive (absentFilename nm)
        else begin
          curChildren := rem;
          if c = 0 then begin
            updateChild nm nm' archive st
          end else begin
            let arch = handleChild nm' NoArchive st in
            assert (arch = NoArchive);
            matchChild nm archive
          end
        end
  in
  NameMap.iter matchChild archChi;
  List.iter
    (fun (nm, st) ->
       let arch = handleChild nm NoArchive st in
       assert (arch = NoArchive))
    !curChildren;
  drain ();
  let newChiOpt = if !children == archChi then None else Some !children in
  (* The Recon module relies on the updates to be sorted *)
  (newChiOpt, List.rev !updates, emptied, !hasIgnoredChildren)

and buildUpdateRec archive currfspath path scanInfo =
  buildUpdateRecWithStats None archive currfspath path scanInfo

and buildUpdateRecWithStats ?read ?(unread = fun _ _ -> None) stats archive currfspath path scanInfo =
  try
    let data = Option.map (fun await -> await ()) read in
    debug (fun() ->
      Util.msg "buildUpdateRec: %s\n"
        (Fspath.toDebugString (Fspath.concat currfspath path)));
    let archProps =
      match scanInfo.fastCheck, scanInfo.rescanProps, archive with
      | true, false, ArchiveFile (archDesc, _, _, _) -> Some archDesc
      | true, false, ArchiveDir (archDesc, _) -> Some archDesc
      | _ -> None
    in
    let info = Fileinfo.get ?archProps ?stats true currfspath path in
    match (info.Fileinfo.typ, archive) with
      (`ABSENT, NoArchive) ->
        debug (fun() -> Util.msg "  buildUpdate -> Absent and no archive\n");
        None, NoUpdates
    | (`ABSENT, _) ->
        debug (fun() -> Util.msg "  buildUpdate -> Deleted\n");
        None, Updates (Absent, oldInfoOf archive)
    (* --- *)
    | (`FILE, ArchiveFile (archDesc, archFp, archStamp, archRess)) ->
        checkContentsChange
          currfspath path info archive
          archDesc archFp archStamp archRess scanInfo
    | (`FILE, _) ->
        debug (fun() -> Util.msg "  buildUpdate -> New file\n");
        None,
        begin
          showStatusAddLength scanInfo info;
          (* The listing predates the read. Os.safeFingerprint compares it
             with the metadata seen after the read, or with the path, and
             retries with a fresh digest if anything changed. *)
          let observed = Option.bind data snd in
          let fp = Option.map (fun (digest, _) ->
              Os.fullfingerprint_of_data digest currfspath path info.typ) data in
          (* A digest already read means that the file had to be read. *)
          let known =
            if archive <> NoArchive || data <> None then None else
            let length = Props.length info.desc in
            let unread = unread (Props.time info.desc) length in
            (* A file that matches the other replica is equal to it, moved or not *)
            let previous =
              if unread = Some Path.empty then None else
              previousFingerprint scanInfo path info in
            if previous <> None then previous else
            if mustReadMoved scanInfo path info then None else
            Option.map (fun key -> Os.pseudoFingerprint key length) unread in
          let (desc, fp, stamp, ress) =
            Fpcache.fingerprint ~newfile:true ?known ?observed
              scanInfo.fastCheck currfspath path info fp in
          Xferhint.insertEntry currfspath path fp;
          Updates (File (desc, ContentsUpdated (fp, stamp, ress)),
                   oldInfoOf archive)
        end
    (* --- *)
    | (`SYMLINK, ArchiveSymlink prevl) ->
        let l = readSyncLink currfspath path in
        debug (fun() ->
          if l = prevl then
            Util.msg "  buildUpdate -> Symlink %s (unchanged)\n" l.target
          else
            Util.msg "  buildUpdate -> Symlink %s (previously: %s)\n" l.target prevl.target);
        (None,
         if l = prevl then NoUpdates else
         Updates (Symlink l, oldInfoOf archive))
    | (`SYMLINK, _) ->
        let l = readSyncLink currfspath path in
        debug (fun() -> Util.msg "  buildUpdate -> New symlink %s\n" l.target);
        None, Updates (Symlink l, oldInfoOf archive)
    (* --- *)
    | (`DIRECTORY, ArchiveDir (archDesc, prevChildren)) ->
        debugverbose (fun() -> Util.msg "  buildUpdate -> Directory\n");
        let (permchange, desc) =
          (* BCP 10/17: If this directory is being treated atomically,
             then we want to use its real modtime; otherwise, we don't
             want to consider it as modified unless its own properties
             have changed (i.e., we don't want touching a file inside
             the directory to count as a modification to the
             directory). *)
          if isPropUnchanged info.Fileinfo.desc archDesc then
            if Pred.test Globals.atomic (Path.toString path) then
              (PropsSame, info.Fileinfo.desc)
            else
              (PropsSame, archDesc)
          else
            (PropsUpdated, info.Fileinfo.desc) in
        let unchanged =
          dirContentsClearlyUnchanged info archDesc scanInfo in
        let (newChildren, childUpdates, emptied, hasIgnoredChildren) =
          buildUpdateChildren
            currfspath path prevChildren unchanged scanInfo in
        let (archDesc, updated) =
          (* If the archive contain ignored children, we cannot use it to
             skip reading the directory contents from the filesystem.
             Actually, we could check for ignored children in the archive,
             but this has a significant cost.  We could mark directories
             with ignored children, and only perform the checks for them,
             but that does not seem worthwhile, as directories with
             ignored children are expected to be rare in the archive.
             (These are files or directories which used not to be
             ignored and are now ignored.) *)
          if hasIgnoredChildren then (archDesc, true) else
          directoryCheckContentUnchanged
            currfspath path info archDesc childUpdates scanInfo in
        let (archDesc, updated) =
          (* Only update the times in archive if there is nothing to propagate
             for the dir itself (with the exception of ctime). ctime in the
             archive must be updated if props changed while a props rescan was
             requested (in this case the ctime is reset to force a rescan every
             time until the sync is completed). Otherwise, if propagation fails
             and times in archive are updated anyway then the changes that
             failed to propagate may be missed at the next scan. If there is
             something to propagate then all archive changes must go through
             propagation. With the exception of dirChangeFlag, which is safe to
             update without updating mtime. *)
          if permchange <> PropsSame then begin
            if not scanInfo.rescanProps || Props.same_ctime archDesc Props.dummy then
              (archDesc, updated)
            else (* Props changed when props rescan was requested: reset ctime *)
              (Props.resetCTime archDesc Props.dummy, true)
          end else begin
            let updated =
              updated || not (Props.same_time info.Fileinfo.desc archDesc)
                || not (Props.same_ctime info.desc archDesc) in
            (Props.setTime archDesc info.Fileinfo.desc, updated)
          end
        in
        (begin match newChildren with
           Some ch ->
             Some (ArchiveDir (archDesc, ch))
         | None ->
             if updated then Some (ArchiveDir (archDesc, prevChildren))
             else None
         end,
         if childUpdates <> [] || permchange = PropsUpdated then
           Updates (Dir (desc, childUpdates, permchange, emptied),
                    oldInfoOf archive)
         else
           NoUpdates)
    | (`DIRECTORY, _) ->
        debug (fun() -> Util.msg "  buildUpdate -> New directory\n");
        let (newChildren, childUpdates, _, _) =
          buildUpdateChildren
            currfspath path NameMap.empty false scanInfo in
        (None,
         Updates (Dir (info.Fileinfo.desc, childUpdates, PropsUpdated, false),
                  oldInfoOf archive))
  with
    Util.Transient(s) as e when not (Abort.testException e) -> None, Error(s)

(* Compute the updates for the tree of paths [tree] against archive. *)
let rec buildUpdatePathTree archive fspath here tree scanInfo =
  match tree, archive with
    PathTreeNode children, ArchiveDir (archDesc, archChildren)
      (* A watcher may name a descendant without reporting the change
         to its parent. Fall back to normal inspection on a redirect. *)
      when not Sys.win32 ||
           (try Fileinfo.getType true fspath here = `DIRECTORY
            with Util.Transient _ -> false) ->
      let curChildren =
        lazy (List.fold_left (fun m (nm, st) -> NameMap.add nm st m)
                NameMap.empty (getChildren fspath here))
      in
      let updates = ref [] in
      let archUpdated = ref false in
      let newChi = ref archChildren in
      let handleChild nm archive status tree' =
        let path' = Path.child here nm in
        if Os.isTempFile (Name.toString nm) || Globals.shouldIgnore path' then
          archive
        else begin
          match status with
            `Ok | `Abs ->
              let (arch,uiChild) =
                buildUpdatePathTree archive fspath path' tree' scanInfo in
              if uiChild <> NoUpdates then
                updates := (nm, uiChild) :: !updates;
              begin match arch with
                None      -> archive
              | Some arch -> archUpdated := true; arch
              end
          | (`Dup _ | `BadEnc | `BadName) as problem ->
              updates := (nm, filenameError here nm problem) :: !updates;
              archive
        end
      in
      NameMap.iter
        (fun nm tree' ->
           let inArchive = NameMap.mem nm archChildren in
           let arch =
             (* A watcher may report only a descendant of a newly
                ambiguous parent. Check each touched level on Windows
                pairs, sharing one directory listing across siblings. *)
             if tree' = PathTreeLeaf || not inArchive ||
                Prefs.read Globals.someHostIsRunningWindows then begin
               let (nm', st) =
                 try
                   NameMap.findi nm (Lazy.force curChildren)
                 with Not_found ->
                   let name = if inArchive then fst (NameMap.findi nm archChildren) else nm in
                   (name, absentFilename name)
               in
               let arch =
                 try NameMap.find nm archChildren with Not_found -> NoArchive
               in
               handleChild nm' arch st tree'
             end else begin
               let (nm', arch) = NameMap.findi nm archChildren in
               handleChild nm' arch `Ok tree'
             end
           in
           if inArchive then newChi := NameMap.add nm arch !newChi)
        children;
      (begin if !archUpdated then
          Some (ArchiveDir (archDesc, !newChi))
        else
          None
       end,
       if !updates <> [] then
         (* The Recon module relies on the updates to be sorted *)
         Updates (Dir (archDesc, List.rev !updates, PropsSame, false),
                  oldInfoOf archive)
       else
         NoUpdates)
  | _ ->
      showStatus scanInfo here;
      Fswatch.startScanning scanInfo.archHash fspath here;
      let res = buildUpdateRec archive fspath here scanInfo in
      Fswatch.stopScanning ();
      res

(* Compute the updates for [path] against archive.  Also returns an
   archive, which is the old archive with time stamps updated
   appropriately (i.e., for those files whose contents remain
   unchanged).  The filenames are also updated to match the filesystem
   contents.  The directory permissions along the path are also
   collected, in case we need to build the directory hierarchy
   on one side. *)
let rec buildUpdate archive fspath fullpath here path pathTree scanInfo =
  match Path.deconstruct path with
    None ->
      let (arch, ui) =
        buildUpdatePathTree archive fspath here pathTree scanInfo in
      (begin match arch with
         None      -> archive
       | Some arch -> arch
       end,
       ui, here, [])
  | Some(name, path') ->
      let archProps =
        match scanInfo.fastCheck, scanInfo.rescanProps, archive with
        | true, false, ArchiveFile (archDesc, _, _, _) -> Some archDesc
        | true, false, ArchiveDir (archDesc, _) -> Some archDesc
        | _ -> None
      in
      let info = Fileinfo.get ?archProps true fspath here in
      if info.Fileinfo.typ <> `DIRECTORY && info.Fileinfo.typ <> `ABSENT then
        let error =
          if Path.isEmpty here then
            Printf.sprintf
              "path %s is not valid because the root of one of the replicas \
               is not a directory"
              (Path.toString fullpath)
          else
            Printf.sprintf
              "path %s is not valid because %s is not a directory in one of \
               the replicas"
              (Path.toString fullpath) (Path.toString here)
        in
        (archive, Error error, archivePathLocal fspath fullpath, [])
      else
      let (name', status) =
        if info.Fileinfo.typ = `ABSENT then
          (name, checkFilename name)
        else
          let children = getChildren fspath here in
          try
            List.find (fun (name', _) -> Name.eq name name') children
          with Not_found ->
            (name, checkFilename name)
      in
      match status with
      | (`Dup _ | `BadEnc | `BadName) as problem ->
          (archive, filenameError here name' problem, archivePathLocal fspath fullpath, [])
      | `Ok ->
          match archive with
            ArchiveDir (desc, children) ->
              let archChild =
                try NameMap.find name children with Not_found -> NoArchive in
              let otherChildren = NameMap.remove name children in
              let (arch, updates, localPath, props) =
                buildUpdate
                  archChild fspath fullpath (Path.child here name')
                  path' pathTree scanInfo
              in
              let children =
                if arch = NoArchive then otherChildren else
                NameMap.add name' arch otherChildren
              in
              (ArchiveDir (desc, children), updates, localPath,
               if info.Fileinfo.typ = `ABSENT then [] else
               info.Fileinfo.desc :: props)
          | _ ->
              let (arch, updates, localPath, props) =
                buildUpdate
                  NoArchive fspath fullpath (Path.child here name')
                  path' pathTree scanInfo
              in
              assert (arch = NoArchive);
              (archive, updates, localPath,
               if info.Fileinfo.typ = `ABSENT then [] else
               info.Fileinfo.desc :: props)

(* All the predicates that may change the set of files scanned during
   update detection *)
let updatePredicates =
  [("immutable", immutable); ("immutablenot", immutablenot);
   ("ignore", Globals.ignorePred); ("ignorenot", Globals.ignorenotPred);
   ("follow", Path.followPred)]

let predKey : (string * string list) list Proplist.key =
  Proplist.register "update predicates" Umarshal.(list (prod2 string (list string) id id))
let rsrcKey : bool Proplist.key = Proplist.register "rsrc pref" Umarshal.bool

let updatePredicateChanged props setProps =
  let oldPreds = try Proplist.find predKey props with Not_found -> [] in
  let newPreds =
    List.map (fun (nm, p) -> (nm, Pred.extern p)) updatePredicates in
(*
List.iter
  (fun (nm, l) ->
     Format.eprintf "%s@." nm;
     List.iter (fun s -> Format.eprintf "  %s@." s) l)
newPreds;
Format.eprintf "==> %b@." (oldPreds = newPreds);
*)
  let oldRsrc =
    try Some (Proplist.find rsrcKey props) with Not_found -> None in
  let newRsrc = Prefs.read Osx.rsrc in
  if oldPreds <> newPreds || oldRsrc <> Some newRsrc then begin
    setProps
      (Proplist.add predKey newPreds
         (Proplist.add rsrcKey newRsrc props));
    true
  end else
    false

(* All the predicates that may change the set of props scanned during
   update detection *)
let propsPredicates =
  [ ("xattrignore", Props.xattrIgnorePred, Props.xattrEnabled);
    ("xattrignorenot", Props.xattrIgnorenotPred, Props.xattrEnabled);
  ]

let pred2Key : (string * string list) list Proplist.key =
  Proplist.register "props predicates" Umarshal.(list (prod2 string (list string) id id))
let xattrsKey : bool Proplist.key = Proplist.register "xattrs pref" Umarshal.bool
let aclKey : bool Proplist.key = Proplist.register "acl pref" Umarshal.bool

let mustRescanProps props setProps =
  let oldPreds = try Proplist.find pred2Key props with Not_found -> [] in
  let newPreds =
    List.filter_map (fun (nm, p, c) ->
      if c () then Some (nm, Pred.extern p) else None) propsPredicates in
  let oldXattrs =
    try Some (Proplist.find xattrsKey props) with Not_found -> None in
  let newXattrs =
    if Props.xattrEnabled () then Some (Prefs.read Props.syncXattrs) else None in
  let oldACL =
    try Some (Proplist.find aclKey props) with Not_found -> None in
  let newACL =
    if Props.aclEnabled () then Some (Prefs.read Props.syncACL) else None in
  if oldPreds = newPreds && oldXattrs = newXattrs && oldACL = newACL then
    false
  else begin
    let props =
      match newACL with
      | Some x -> Proplist.add aclKey x props
      | None -> props in
    let props =
      match newXattrs with
      | Some x -> Proplist.add xattrsKey x props
      | None -> props in
    let props =
      if newPreds <> [] then Proplist.add pred2Key newPreds props
      else props in
    let () = setProps props in
    newXattrs = Some true || newACL = Some true
  end

let getArchivePropsForPath thisRoot path =
  let props = getArchiveProps thisRoot in
  try
    PathMap.find path (Proplist.find propPathKey props)
  with Not_found -> Proplist.empty

let mapPropPaths f props =
  let propPaths = try Proplist.find propPathKey props with Not_found -> PathMap.empty in
  Proplist.add propPathKey (f propPaths) props

let setArchivePropsForPath thisRoot path pathProps =
  mapPropPaths (PathMap.add path pathProps) (getArchiveProps thisRoot)
  |> setArchivePropsLocal thisRoot

let purgeArchivePropsOverriddenChildren thisRoot paths =
  let f propPaths =
    let clearChildren propPaths path =
      let rec isParent p c =
        match Path.deconstruct p, Path.deconstruct c with
        | None, Some _ -> true
        | Some (p, px), Some (c, cx) -> Name.compare p c = 0 && isParent px cx
        | _ -> false
      in
      let overrideChildren k v acc =
        (* If a child path is not ignored within a parent path then the properties
           specific to this child must be removed to avoid any conflicts between
           child and parent properties. Otherwise, the files under the child path
           could be synced with overlapping properties (once within the parent,
           once within the child path), which makes detecting predicate changes
           difficult. *)
        if not (isParent path k) then
          PathMap.add k v acc
        else if Globals.shouldIgnore k then
          PathMap.add k v acc
        else
          acc
      in
      PathMap.fold overrideChildren propPaths PathMap.empty
    in
    List.fold_left clearChildren propPaths paths
  in
  mapPropPaths f (getArchiveProps thisRoot)
  |> setArchivePropsLocal thisRoot

(* Purge archive properties for paths that are no longer present
   in the archive. *)
let purgePropsForPaths archive props =
  let f propPaths =
    let keepExisting k v acc =
      match getPathInArchive archive Path.empty k with
      | (_, NoArchive) -> acc
      | _ -> PathMap.add k v acc
    in
    PathMap.fold keepExisting propPaths PathMap.empty
  in
  mapPropPaths f props

(* Remove old-style props used by versions <= 2.53.3 as they will be recorded
   in the per-path format. *)
let clearOldStyleProps props =
  props
  |> Proplist.remove predKey
  |> Proplist.remove rsrcKey
  |> Proplist.remove pred2Key
  |> Proplist.remove xattrsKey
  |> Proplist.remove aclKey

(* Extract props to be converted to the per-path format from old-style props
   used by versions <= 2.53.3 *)
let extractOldStyleProps props =
  let maybeGet k m =
    try Proplist.add k (Proplist.find k props) m with Not_found -> m
  in
  Proplist.empty
  |> maybeGet predKey
  |> maybeGet rsrcKey
  |> maybeGet pred2Key
  |> maybeGet xattrsKey
  |> maybeGet aclKey

let checkNoUpdatePredicateChange thisRoot paths =
  (* Default to old style (<= 2.53.3) and then the new style, per path *)
  let hasNewPropPaths =
    try
      ignore (Proplist.find propPathKey (getArchiveProps thisRoot));
      true
    with Not_found -> false
  in
  let oldprops =
    if hasNewPropPaths then Proplist.empty else getArchiveProps thisRoot in
  (* FIXME: Enable in some future version:  setArchivePropsLocal thisRoot (clearOldStyleProps oldprops); *)
  (* FIXME: Remove in some future version.
     Store global paths props for versions <= 2.53.3. Only for compatibility. *)
  ignore (mustRescanProps (getArchiveProps thisRoot) (setArchivePropsLocal thisRoot));
  ignore (updatePredicateChanged (getArchiveProps thisRoot) (setArchivePropsLocal thisRoot));
  (* FIXME: ^ Remove the above in some future version ^ *)
  let getPropsForPath path =
    let pprops = getArchivePropsForPath thisRoot path in
    if pprops <> Proplist.empty then pprops
    else
      let newprops = extractOldStyleProps oldprops in
      let () = setArchivePropsForPath thisRoot path newprops in
      newprops
  in
  let rescanProps = List.fold_left (fun acc path ->
      mustRescanProps (getPropsForPath path)
        (fun props -> setArchivePropsForPath thisRoot path props) || acc)
    false paths
  in
  let predsChanged = List.fold_left (fun acc path ->
      updatePredicateChanged (getPropsForPath path)
        (fun props -> setArchivePropsForPath thisRoot path props) || acc)
    false paths
  in
  purgeArchivePropsOverriddenChildren thisRoot paths;
  debug (fun () ->
    Util.msg "Optim: rescan ext props = %b; rescan dir entries \
      (dir stamp changed) = %b\n" rescanProps predsChanged);
  (* If the list of scanned files changes then must also force rescan of all
     file properties because previously ignored files may already be in the
     archive (for example, some were synced before being ignored). *)
  let rescanProps = rescanProps || predsChanged in
  let dirStamp =
    try
      if predsChanged || rescanProps then raise_notrace Not_found;
      Proplist.find dirStampKey (getArchiveProps thisRoot)
    with Not_found ->
      let stamp = Props.freshDirStamp () in
      (* dirStampKey is intentionally kept as global property (while not
         strictly correct) because managing it per path is too difficult
         and fragile. *)
      setArchivePropsLocal thisRoot
        (Proplist.add dirStampKey stamp (getArchiveProps thisRoot));
      stamp
  in
  (rescanProps, dirStamp)

(* This contains the list of synchronized paths and the directory stamps
   used by the previous update detection, when a watcher process is used.
   Stored per-session in [State.t.previousFindOptions]. *)

(* for the given path, find the archive and compute the list of update
   items; as a side effect, update the local archive w.r.t. time-stamps for
   unchanged files *)
let findLocal wantWatcher fspath pathList subpaths :
      (Path.local * Common.updateItem * Props.t list) list =
  debug (fun() -> Util.msg
    "findLocal %s (%s)\n" (Fspath.toDebugString fspath)
    (String.concat " " (List.map Path.toString pathList)));
  addHashToTempNames fspath;
  let (arcName,thisRoot) = archiveName fspath MainArch in
  let archive = getArchive thisRoot in
  let (rescanProps, dirStamp) = checkNoUpdatePredicateChange thisRoot pathList in
(*
let t1 = Unix.gettimeofday () in
*)
  let scanInfo =
    { fastCheck = useFastChecking (); hashPool = None;
      (* Directory optimization is disabled under Windows,
         as Windows does not update directory modification times
         on FAT filesystems. *)
      dirFastCheck = useFastChecking () && Sys.unix;
      dirStamp; rescanProps; archHash = archiveHash fspath;
      showStatus = not !Trace.runningasserver;
      listingStats = not (Prefs.read openEachFile);
      previous =
        if !detectMoves () && useFastChecking ()
        then Some (lazy (previousFiles archive)) else None;
      peer =
        if not (Prefs.read matchByTime && useFastChecking ()) ||
           !Trace.runningasserver then NoPeer else
        match Globals.rootsList () with
        | [Local, a; Local, b] -> Peer (if a = fspath then b else a)
        | _ -> NoPeer }
  in
  let (cacheFilename, _) = archiveName fspath FPCache in
  let cacheFile = Util.fileInUnisonDir cacheFilename in
  Fpcache.init scanInfo.fastCheck (Prefs.read ignoreArchives) cacheFile;
  let prevOpts = (State.current ()).previousFindOptions in
  let unchangedOptions =
    try
      Hashtbl.find prevOpts scanInfo.archHash
      = (scanInfo.dirStamp, pathList)
    with Not_found ->
      false
  in
  let paths =
    match subpaths with
      Some (unsynchronizedPaths, blacklistedPaths) when unchangedOptions
          && Fswatch.running scanInfo.archHash ->
        let (>>) x f = f x in
        let paths =
          Fswatch.getChanges scanInfo.archHash
          (* We do not really need to filter here (they are filtered also
             by [buildUpdatePathTree], but that might reduce greatly and
             cheaply number of paths to consider... *)
          >> List.filter (fun path -> not (Globals.shouldIgnore path))
        in
        let filterPaths paths subpaths =
          let number_list l =
            let i = ref (-1) in
            List.map (fun x -> incr i; (!i, x)) l
          in
          paths >> (* We number paths, to be able to recover their
                      initial order. *)
                   number_list
                >> (* We put longest paths first, in order to deal
                      correctly with nested paths (tough that might be
                      overkill...) *)
                   List.sort (fun (_, p1) (_, p2) -> Path.compare p2 p1)
                >> (* We extract the set of changed paths included in
                      each synchronized path *)
                   List.fold_left
                     (fun (l, tree) (i, p) ->
                        match tree with
                          None ->
                            ((i, (p, None)) :: l, None)
                        | Some tree ->
                            ((i, (p, getSubTree p tree)) :: l,
                             removePathFromTree p tree))
                     ([], pathTreeOfList subpaths)
                >> fst
                >> (* Finally, we restaure the initial order *)
                   List.sort (fun (i1, _) (i2, _) -> compare i1 i2)
                >> List.map snd
        in
        filterPaths pathList (List.append unsynchronizedPaths paths)
    | _ ->
        if wantWatcher && Fswatch.start scanInfo.archHash then
          Hashtbl.replace prevOpts
            scanInfo.archHash (scanInfo.dirStamp, pathList)
        else
          Hashtbl.remove prevOpts scanInfo.archHash;
        List.map (fun p -> (p, Some PathTreeLeaf)) pathList
  in
  let scan scanInfo =
      List.fold_left
        (fun (arch, upd) (path, pathTreeOpt) ->
           Abort.checkAll ();
           match pathTreeOpt with
             Some pathTree when not (Globals.shouldIgnore path) ->
               let (arch', ui, localPath, props) =
                 buildUpdate arch fspath path Path.empty path pathTree scanInfo
               in
               (arch', (localPath, ui, props) :: upd)
           | _ ->
               (arch, (archivePathLocal fspath path, NoUpdates, []) :: upd))
        (archive, []) (List.rev paths)
  in
  let (archive, updates) =
    Fun.protect ~finally:Fpcache.finish (fun () ->
        let parallel =
          Sys.win32 && scanInfo.showStatus && scanInfo.listingStats &&
          not (Prefs.read Osx.rsrc) && parallelReads fspath in
        debug (fun () -> Util.msg "parallel reads %s for %s\n"
                           (if parallel then "on" else "off") (Fspath.toDebugString fspath));
        if parallel then
          Fingerprint.with_pool (fun pool -> scan {scanInfo with hashPool = Some pool})
        else scan scanInfo)
  in
(*
let t2 = Unix.gettimeofday () in
Format.eprintf "Update detection: %f@." (t2 -. t1);
*)
  setArchiveLocal thisRoot archive;
  abortIfAnyMountpointsAreMissing fspath;
  updates

let findOnRoot =
  Remote.registerRootCmd
    "find"
    Umarshal.(prod3 bool (list Path.m) (option (prod2 (list Path.m) (list Path.m) id id)) id id)
    Umarshal.(list (prod3 Path.mlocal Common.mupdateItem (list Props.m) id id))
    (fun (fspath, (wantWatcher, pathList, subpaths)) ->
       Lwt.return (Fileinfo.withLinkScan fspath (fun () ->
         findLocal wantWatcher fspath pathList subpaths)))

let mergePropsdataOnRoot =
  Remote.registerRootCmd "propsdata" Props.Data.m Props.Data.m
  (fun (fspath, propsdata) ->
     Props.Data.merge propsdata;
     if Props.Data.enabled () then begin
       let (_, thisRoot) = archiveName fspath MainArch in
       Hashtbl.replace (State.current ()).archiveDirty thisRoot true
     end;
     Lwt.return (Props.Data.extern `New))

(* Use the normal local traversal, suspending only for uncached file
   reads. Keep each root's cache writer and temp suffix across resumes.
   Link observations are keyed by root and retained through review. *)
let findPaired ~onRoot pathList subpaths left right =
  (* Sequential scans leave the suffix of the last root in canonical
     order for staging, regardless of the order selected in the UI. *)
  let last = if Fspath.compare left right < 0 then right else left in
  let shown = ref None in
  let select root () =
    if !shown <> Some root then (shown := Some root; onRoot root)
  in
  let scope root =
    let cache = Fpcache.State.create () in
    let temp = if root = last then Os.Temp.current () else Os.Temp.create () in
    fun f -> Fpcache.State.with_state cache (fun () ->
      Os.Temp.with_state temp (fun () -> Uutil.withStatusRoot (select root) f))
  in
  let scan root =
    select root ();
    findLocal false root pathList subpaths
  in
  Fileinfo.withLinkScans [left; right] (fun () ->
      let a, b = Paired_read.run ~scope scan left right in
      [a; b])

let independentDisks left right =
  let disk root =
    System.windows_physical_disk (Fspath.toString root)
  in
  match disk left with
  | None -> false
  | Some _ as first -> Paired_read.independent first (disk right)

let collectChanges ~wantWatcher ~onRoot pathList subpaths =
  match Globals.rootsList () with
  | [Local, left; Local, right]
    when Sys.win32 && not !Trace.runningasserver && not wantWatcher &&
         not (Fswatch.connected ()) && Pred.extern Path.followPred = [] &&
         Prefs.read parallelHash <> `False && independentDisks left right ->
      debug (fun () -> Util.msg "Overlapping reads on independent physical disks\n");
      Lwt.return (findPaired ~onRoot pathList subpaths left right)
  | _ ->
      Globals.allRootsMapWithWaitingAction (fun r ->
        (match r with Local, root -> onRoot root | Remote _, _ -> ());
        debug (fun() -> Util.msg "findOnRoot %s\n" (root2string r));
        findOnRoot r (wantWatcher, pathList, subpaths))
        (fun (host, _) ->
          match host with
          | Remote _ -> Uutil.showUpdateStatus "";
                        Trace.statusDetail "Waiting for changes from server"
          | Local -> ())

(* With the locks held and the right directories connected, before their
   contents are read. Gets the local roots. *)
let beforeCollecting : (Fspath.t list -> unit) ref = ref ignore

let findUpdatesOnPaths ?(wantWatcher=false) ~onRoot pathList subpaths =
  Lwt_main.run
    (lockArchives () >>= (fun () ->
     Remote.Thread.unwindProtect
       (fun () ->
          loadArchives true >>= (fun (ok, checksums) ->
          begin if ok then begin
            if not (Prefs.read ignoreArchives) then (State.current ()).foundArchives <- true;
            Lwt.return checksums
          end else begin
            doArchiveCrashRecovery () >>= (fun () ->
            loadArchives false >>= fun (_, checksums) ->
            Lwt.return checksums)
          end end >>= (fun checksums ->
          checkReplicaRoots () >>= fun () ->
          checkArchiveCaseSensitivity checksums >>= fun () ->
          begin if Prefs.read dumpArchives then
            Globals.allRootsIter (fun r -> dumpArchiveOnRoot r ())
          else
            Lwt.return ()
          end >>= fun () ->
          !beforeCollecting (List.filter_map (function
            | (Local, fspath) -> Some fspath
            | (Remote _, _) -> None) (Globals.rootsInCanonicalOrder ()));
          let t = Trace.startTimer "Collecting changes" in
          collectChanges ~wantWatcher ~onRoot pathList subpaths
            >>= (fun updates ->
          checkReplicaRoots () >>= fun () ->
          begin Globals.allRootsIter (fun r ->
            match r with
            | (Local, _) -> Lwt.return ()
            | (Remote _, _) when not (Props.Data.enabled ()) -> Lwt.return ()
            | (Remote _, _) -> begin
                mergePropsdataOnRoot r (Props.Data.extern `New) >>= fun propsdata ->
                Props.Data.merge propsdata;
                Lwt.return ()
              end)
          end >>= fun () ->
          Trace.showTimer t;
          let result =
            match updates with
            | [u1; u2] -> List.combine u1 u2
            | _        -> assert false
          in
          Trace.status "";
          Lwt.return result))))
       (fun _ -> unlockArchives ())))

let findUpdates ?wantWatcher ?(onRoot=ignore) subpaths =
  (State.current ()).entriesExamined <- 0;
  let compareByComponents x y =
    let rec cmp l1 l2 =
      match l1, l2 with
      | [], [] -> 0
      | [], _ -> -1
      | _, [] -> 1
      | hd1 :: tl1, hd2 :: tl2 ->
          let c = Name.compare hd1 hd2 in
          if c <> 0 then c else cmp tl1 tl2
    in
    cmp (Path.toNames x) (Path.toNames y)
  in
  let notIgnored p = not (Globals.shouldIgnore p) in
  let (//>) p ch =
    let rec prefix n1 n2 =
      match n1, n2 with
      | [], _ -> true
      | _, [] -> false
      | hd1 :: tl1, hd2 :: tl2 when Name.compare hd1 hd2 = 0 -> prefix tl1 tl2
      | _ -> false
    in
    prefix (Path.toNames p) (Path.toNames ch)
  in
  let keepPrefix acc p =
    match acc with
    | hd :: _ when hd //> p -> acc (* hd is already a prefix of p, drop p *)
    | _ -> p :: acc
  in
  let filteredPaths =
    Prefs.read Globals.paths
    |> List.sort compareByComponents
    |> List.fold_left keepPrefix []
    |> List.rev
    |> List.filter notIgnored
  in
  findUpdatesOnPaths ?wantWatcher ~onRoot filteredPaths subpaths


(*****************************************************************************)
(*                          Committing updates to disk                       *)
(*****************************************************************************)

(* To prepare for committing, write to Scratch Archive *)
let prepareCommitLocal (fspath, magic) =
  checkReplicaRoot fspath;
  let (newName, root) = archiveName fspath ScratchArch in
  let archive = getArchive root in
  (**
     :ZheDebug:
     Format.set_formatter_out_channel stdout;
     Format.printf "prepareCommitLocal: %s\n" (thisRootsGlobalName fspath);
     showArchive archive;
     Format.print_flush();
   **)
  let archiveHash = checkArchive true [] archive in
  let props = getArchiveProps root in
  let props = purgePropsForPaths archive props in
  let props = externArchivePropsdata archive props in
  storeArchiveLocal
    (Util.fileInUnisonDir newName) root archive archiveHash magic props;
  Lwt.return (Some archiveHash)

let prepareCommitOnRoot =
   Remote.registerRootCmd "prepareCommit"
     Umarshal.string Umarshal.(option string)
     prepareCommitLocal

let isArchiveDirtyLocal (fspath, ()) =
  let (_, thisRoot) = archiveName fspath MainArch in
  let dirty =
    match Hashtbl.find_opt (State.current ()).archiveDirty thisRoot with
    | Some d -> d
    | None -> true
  in
  Lwt.return dirty

let isArchiveDirtyOnRoot =
  Remote.registerRootCmd "isArchiveDirty" Umarshal.unit Umarshal.bool
    isArchiveDirtyLocal

(* To really commit, first prepare (write to scratch arch.), then make sure
   the checksum on all archives are equal, finally flip scratch to main.  In
   the event of checksum mismatch, dump archives on all roots and fail *)
let commitUpdates ?(keepLocks=false) () =
  let finish () = if keepLocks then Lwt.return () else unlockArchives () in
  Lwt_main.run
    (Globals.allRootsMap (fun r -> isArchiveDirtyOnRoot r ()) >>= fun dirties ->
     if foundArchives () && List.for_all not dirties then begin
       debug (fun () -> Util.msg "Archives unchanged; skipping commit\n");
       finish ()
     end else begin
     debug (fun() -> Util.msg "Updating archives\n");
     lockArchives () >>= (fun () ->
     Remote.Thread.unwindProtect
       (fun () ->
          let magic =
            Format.sprintf "%s\000%.0f.%d"
              ((Case.ops ())#modeDesc) (Unix.gettimeofday ()) (Unix.getpid ())
          in
          Globals.allRootsMap (fun r -> prepareCommitOnRoot r magic)
            >>= (fun checksums ->
          if archivesIdentical checksums then begin
            (* Move scratch archives to new *)
            Globals.allRootsIter (fun r -> commitArchiveOnRoot r ())
              >>= (fun () ->
            (* Copy new to main *)
            Globals.allRootsIter (fun r -> postCommitArchiveOnRoot r ())
              >>= (fun () ->
            (* Clean up *)
            Globals.allRootsIter
              (fun r -> removeArchiveOnRoot r NewArch)))
          end else begin
            let warn =
              if (Unix.isatty Unix.stderr) then Util.msg "%s"
              else Trace.log in
            warn "Dumping archives to ~/unison.dump on both hosts\n";
            Globals.allRootsIter (fun r -> dumpArchiveOnRoot r ())
              >>= (fun () ->
            warn "Finished dumping archives\n";
            raise (Util.Fatal (
                 "Internal error: New archives are not identical.\n"
               ^ "Retaining original archives.  "
               ^    "Please run Unison again to bring them up to date.\n"
               (*
               ^ "If you get this message, please \n "
               ^ "  a) notify unison-help@cis.upenn.edu\n"
               ^ "  b) send us the contents of the file unison.dump \n"
               ^ "     from both hosts (or just do a 'diff'\n"
               ^ "     on these files and tell us what the differences\n"
               ^ "     look like)\n" *)
                   )))
          end))
       (fun _ ->
          (* A peer may already have prepared a full scratch archive. Free
             both scratch files under the locks. Never discard NewArch here. *)
          Globals.allRootsIter (fun r ->
            Lwt.catch (fun () -> removeArchiveOnRoot r ScratchArch)
              (fun _ -> Lwt.return ())) >>= fun () ->
          unlockArchives ()) >>= (fun () ->
     finish ()))
     end)

(*****************************************************************************)
(*                            MARKING UPDATES                                *)
(*****************************************************************************)

(* the result of patching [archive] using [ui] *)
let rec updateArchiveRec ui archive =
  match ui with
    NoUpdates ->
      archive
  | Error _ ->
      NoArchive
  | Updates (uc, _) ->
      match uc with
        Absent ->
          NoArchive
      | File (desc, ContentsSame) ->
          begin match archive with
            ArchiveFile (_, fp, stamp, ress) ->
              ArchiveFile (desc, fp, stamp, ress)
          | _ ->
              assert false
          end
      | File (desc, ContentsUpdated (fp, stamp, ress)) ->
          ArchiveFile (desc, fp, stamp, ress)
      | Symlink l ->
          ArchiveSymlink l
      | Dir (desc, children, _, _) ->
          begin match archive with
            ArchiveDir (_, arcCh) ->
              let ch =
                List.fold_left
                  (fun ch (nm, uiChild) ->
                    let ch' = NameMap.remove nm ch in
                    let child =
                      try NameMap.find nm ch with Not_found -> NoArchive in
                    match updateArchiveRec uiChild child with
                      NoArchive -> ch'
                    | arch      -> NameMap.add nm arch ch')
                  arcCh (List.rev children) in
              ArchiveDir (desc, ch)
          | _ ->
              ArchiveDir
                (desc,
                 List.fold_left
                   (fun ch (nm, uiChild) ->
                      match updateArchiveRec uiChild NoArchive with
                        NoArchive -> ch
                      | arch      -> NameMap.add nm arch ch)
                   NameMap.empty (List.rev children))
          end

let makeArchive ui = updateArchiveRec ui NoArchive

(* Remove ignored files and properties that are not synchronized *)
let rec stripArchive path arch =
  if Globals.shouldIgnore path then NoArchive else
  match arch with
    ArchiveDir (desc, children) ->
      ArchiveDir
        (Props.strip desc,
         NameMap.fold
           (fun nm ar ch ->
              match stripArchive (Path.child path nm) ar with
                NoArchive -> ch
              | ar'       -> NameMap.add nm ar' ch)
           children NameMap.empty)
  | ArchiveFile (desc, fp, stamp, ress) ->
      ArchiveFile (Props.strip desc, fp, stamp, ress)
  | ArchiveSymlink _ | NoArchive ->
      arch

let updateArchive fspath path ui =
  debug (fun() ->
    Util.msg "updateArchive %s %s\n"
      (Fspath.toDebugString fspath) (Path.toString path));
  let root = thisRootsGlobalName fspath in
  let archive = getArchive root in
  let (_, subArch) = getPathInArchive archive Path.empty path in
  updateArchiveRec ui (stripArchive path subArch)

(* (For breaking the dependency loop between update.ml and stasher.ml...) *)
let stashCurrentVersion = ref (fun _ _ -> ())
let setStasherFun f = stashCurrentVersion := f

(* This function is called for files changed only in identical ways.
   It only updates the archives and perhaps makes backups. *)
let markEqualLocal fspath paths =
  let root = thisRootsGlobalName fspath in
  let mark archive localPath uc =
    debug (fun() ->
      Util.msg "markEqualLocal %s %s\n"
        (Fspath.toDebugString fspath) (Path.toString localPath));
    !stashCurrentVersion fspath localPath;
    updateArchiveRec (Updates (uc, New)) archive
  in
  (* Same result as [updatePathInArchive] on every marked path, but walks
     the tree and the archive together. Each directory on the way is then
     rebuilt once instead of once per file below it. *)
  let rec markTree archive localPath tree =
    match tree with
      Tree.Leaf uc ->
        mark archive localPath uc
    | Tree.Node (children, uc) ->
        let archive =
          match uc with
            None    -> archive
          | Some uc -> mark archive localPath uc
        in
        if children = [] then archive else begin
          let (desc, archChildren) =
            match archive with
              ArchiveDir (desc, ch) -> (desc, ch)
            | _                     -> (Props.dummy, NameMap.empty)
          in
          let archChildren =
            List.fold_left
              (fun ch (name, subtree) ->
                 let (name', child) =
                   try NameMap.findi name ch
                   with Not_found -> (name, NoArchive)
                 in
                 match markTree child (Path.child localPath name') subtree with
                   NoArchive -> NameMap.remove name' ch
                 | child     -> NameMap.add name' child ch)
              archChildren children
          in
          if NameMap.is_empty archChildren && desc == Props.dummy then
            NoArchive
          else
            ArchiveDir (desc, archChildren)
        end
  in
  setArchiveLocal root (markTree (getArchive root) Path.empty paths)

let markEqualOnRoot =
  Remote.registerRootCmd
    "markEqual" (Tree.m Name.m Common.mupdateContent) Umarshal.unit
    (fun (fspath, paths) -> markEqualLocal fspath paths; Lwt.return ())

let markEqual equals =
  debug (fun()-> Util.msg "Marking %d paths equal\n" (Tree.size equals));
  if not (Tree.is_empty equals) then begin
    Lwt_main.run
      (Globals.allRootsIter2
         markEqualOnRoot
         [Tree.map (fun (nm1, nm2) -> nm1) (fun (uc1,uc2) -> uc1) equals;
          Tree.map (fun (nm1, nm2) -> nm2) (fun (uc1,uc2) -> uc2) equals])
  end

let replaceArchiveLocal fspath path newArch =
  debug (fun() -> Util.msg
             "replaceArchiveLocal %s %s\n"
             (Fspath.toDebugString fspath)
             (Path.toString path)
        );
  let root = thisRootsGlobalName fspath in
  let archive = getArchive root in
  let archive =
    updatePathInArchive archive fspath Path.empty path (fun _ _ -> newArch) in
  setArchiveLocal root archive

let replaceArchiveOnRoot =
  Remote.registerRootCmd
    "replaceArchive"
    Umarshal.(prod2 Path.m marchive id id) Umarshal.unit
    (fun (fspath, (pathTo, arch)) ->
       replaceArchiveLocal fspath pathTo arch;
       Lwt.return ())

let replaceArchive root pathTo archive =
  replaceArchiveOnRoot root (pathTo, archive)

(* Update the archive to reflect
      - the last observed state of the file on disk (ui)
      - the permission bits that have been propagated from the other
        replica, if any (permOpt) *)
let doUpdateProps arch propOpt ui =
  let newArch =
    match ui with
      Updates (File (desc, ContentsSame), _) ->
        begin match arch with
          ArchiveFile (_, fp, stamp, ress) ->
            ArchiveFile (desc, fp, stamp, ress)
        | _ ->
            assert false
        end
    | Updates (File (desc, ContentsUpdated (fp, stamp, ress)), _) ->
        ArchiveFile(desc, fp, stamp, ress)
    | Updates (Dir (desc, _, _, _), _) ->
        begin match arch with
          ArchiveDir (_, children) -> ArchiveDir (desc, children)
        | _                        -> ArchiveDir (desc, NameMap.empty)
        end
    | NoUpdates ->
        arch
    | Updates _ | Error _ ->
        assert false
  in
  match propOpt with
    Some desc' ->
      begin match newArch with
        ArchiveFile (desc, fp, stamp, ress) ->
          ArchiveFile (Props.override desc desc', fp, stamp, ress)
      | ArchiveDir (desc, children) ->
          ArchiveDir (Props.override desc desc', children)
      | _ ->
          assert false
      end
  | None -> newArch

let updateProps fspath path propOpt ui =
  debug (fun() ->
    Util.msg "updateProps %s %s\n"
      (Fspath.toDebugString fspath) (Path.toString path));
  let root = thisRootsGlobalName fspath in
  let archive = getArchive root in
  let archive =
    updatePathInArchive archive fspath Path.empty path
      (fun arch _ -> doUpdateProps arch propOpt ui) in
  setArchiveLocal root archive

(*************************************************************************)
(*                  Make sure no change has happened                     *)
(*************************************************************************)

let fastCheckMiss path desc ress oldDesc oldRess =
  useFastChecking()
    &&
  Props.same_time desc oldDesc
    &&
  Props.length desc = Props.length oldDesc
    &&
  not (Fpcache.excelFile path)
    &&
  Osx.ressUnchanged oldRess ress None true

let doMarkPossiblyUpdated arch =
  match arch with
    ArchiveFile (desc, fp, stamp, ress) ->
      ArchiveFile (desc, fp, Fileinfo.RescanStamp, ress)
  | ArchiveDir (desc, ch) ->
      ArchiveDir (fst (Props.setDirChangeFlag desc Props.changedDirStamp 0), ch)
  | _ ->
      (* Should not happen, actually.  But this is hard to test... *)
      arch

let markPossiblyUpdated fspath path =
  debug (fun() ->
    Util.msg "markPossiblyUpdated %s %s\n"
      (Fspath.toDebugString fspath) (Path.toString path));
  let root = thisRootsGlobalName fspath in
  let archive = getArchive root in
  let archive =
    updatePathInArchive archive fspath Path.empty path
      (fun arch _ -> doMarkPossiblyUpdated arch) in
  setArchiveLocal root archive

let rec markPossiblyUpdatedRec fspath path ui =
  match ui with
    Updates (File (desc, ContentsUpdated (_, _, ress)),
             PrevFile (oldDesc, _, _, oldRess)) ->
      if fastCheckMiss path desc ress oldDesc oldRess then
        markPossiblyUpdated fspath path
  | Updates (Dir (_, uiChildren, _, _), _) ->
      List.iter
        (fun (nm, uiChild) ->
           markPossiblyUpdatedRec fspath (Path.child path nm) uiChild)
        uiChildren
  | _ ->
      ()

let reportUpdate warnFastCheck explanation =
  let msg =
    "Destination updated during synchronization\n" ^ explanation ^
   if warnFastCheck then
     "  (if this happens repeatedly on a file that has not been changed, \n\
     \  try running once with 'fastcheck' set to false)"
   else
     ""
  in
  raise (Util.Transient msg)

let rec explainUpdate path ui =
  match ui with
    NoUpdates ->
      ()
  | Error err ->
      raise (Util.Transient ("Could not check destination:\n" ^ err))
  | Updates (Absent, _) ->
      reportUpdate false
        (Format.sprintf "The file %s has been deleted\n"
           (Path.toString path))
  | Updates (File (_, ContentsSame), _) ->
      reportUpdate false
        (Format.sprintf "The properties of file %s have been modified\n"
           (Path.toString path))
  | Updates (File (desc, ContentsUpdated (_, _, ress)),
             PrevFile (oldDesc, oldFp, _, oldRess)) ->
      if not (Os.isPseudoFingerprint oldFp) then
        reportUpdate (fastCheckMiss path desc ress oldDesc oldRess)
          (Format.sprintf "The contents of file %s have been modified\n"
             (Path.toString path))
      (* The reviewed contents were never read. What was seen must hold. *)
      else if Props.length desc <> Props.length oldDesc ||
              not (Props.closeTimes (Props.time desc) (Props.time oldDesc)) ||
              not (Props.similar desc oldDesc) then
        reportUpdate false
          (Format.sprintf "The file %s has been modified\n"
             (Path.toString path))
  | Updates (File (_, ContentsUpdated _), _) ->
      reportUpdate false
        (Format.sprintf "The file %s has been created\n"
           (Path.toString path))
  | Updates (Symlink _, PrevSymlink) ->
      reportUpdate false
        (Format.sprintf "The symlink %s has been modified\n"
           (Path.toString path))
  | Updates (Symlink _, _) ->
      reportUpdate false
        (Format.sprintf "The symlink %s has been created\n"
           (Path.toString path))
  | Updates (Dir (_, _, PropsUpdated, _), PrevDir _) ->
      reportUpdate false
        (Format.sprintf
           "The properties of directory %s have been modified\n"
           (Path.toString path))
  | Updates (Dir (_, _, PropsUpdated, _), _) ->
      reportUpdate false
        (Format.sprintf "The directory %s has been created\n"
           (Path.toString path))
  | Updates (Dir (_, uiChildren, PropsSame, _), _) ->
      List.iter
        (fun (nm, uiChild) -> explainUpdate (Path.child path nm) uiChild)
        uiChildren

let checkNoUpdates ?(fastCheck=false) fspath pathInArchive ui =
  debug (fun() ->
    Util.msg "checkNoUpdates %s %s\n"
      (Fspath.toDebugString fspath) (Path.toString pathInArchive));
  let archive = getArchive (thisRootsGlobalName fspath) in
  let (localPath, archive) =
    getPathInArchive archive Path.empty pathInArchive in
  (* Staging may have taken a long time since path translation. *)
  checkReplicaRoot ~path:localPath fspath;
  (* Update the original archive to reflect what we believe is the current
     state of the replica... *)
  let archive = updateArchiveRec ui archive in
  (* ...and check that this is a good description of what's out in the world *)
  let scanInfo =
    { fastCheck; dirFastCheck = false; hashPool = None;
      dirStamp = Props.changedDirStamp; rescanProps = true;
      archHash = "" (* Not used *); showStatus = false;
      listingStats = false; peer = NoPeer; previous = None } in
  let (_, uiNew) = buildUpdateRec archive fspath localPath scanInfo in
  markPossiblyUpdatedRec fspath pathInArchive uiNew;
  explainUpdate pathInArchive uiNew;
  archive

(*****************************************************************************)
(*                                UPDATE SIZE                                *)
(*****************************************************************************)

let sizeZero = (0, Uutil.Filesize.zero)
let sizeOne = (1, Uutil.Filesize.zero)
let sizeAdd (items, bytes) (items', bytes') =
  (items + items', Uutil.Filesize.add bytes bytes')

let fileSize desc ress =
  (1, Uutil.Filesize.add (Props.length desc) (Osx.ressLength ress))

let rec archiveSize arch =
  match arch with
    NoArchive ->
      sizeZero
  | ArchiveDir (_, arcCh) ->
      NameMap.fold
        (fun _ ar size -> sizeAdd size (archiveSize ar))
        arcCh sizeOne
  | ArchiveFile (desc, _, _, ress) ->
      fileSize desc ress
  | ArchiveSymlink _ ->
      sizeOne

let rec updateSizeRec archive ui =
  match ui with
    NoUpdates ->
      archiveSize archive
  | Error _ ->
      sizeZero
  | Updates (uc, _) ->
      match uc with
        Absent ->
          sizeZero
      | File (desc, ContentsSame) ->
          begin match archive with
            ArchiveFile (_, _, _, ress) -> fileSize desc ress
          | _                           -> assert false
          end
      | File (desc, ContentsUpdated (_, _, ress)) ->
          fileSize desc ress
      | Symlink l ->
          sizeOne
      | Dir (_, children, _, _) ->
          match archive with
            ArchiveDir (_, arcCh) ->
              let ch = NameMap.map (fun ch -> (ch, NoUpdates)) arcCh in
              let ch =
                List.fold_left
                  (fun ch (nm, uiChild) ->
                     let arcChild =
                       try fst (NameMap.find nm ch)
                       with Not_found -> NoArchive
                     in
                     NameMap.add nm (arcChild, uiChild) ch)
                  ch children
              in
              NameMap.fold
                (fun _ (ar, ui) size -> sizeAdd size (updateSizeRec ar ui))
                ch sizeOne
          | _ ->
              List.fold_left
                (fun size (_, uiChild) ->
                   sizeAdd size (updateSizeRec NoArchive uiChild))
                sizeOne children

let getSubArchiveLocal path =
  let rootLocal = Globals.localRoot () in
  let fspathLocal = snd rootLocal in
  let root = thisRootsGlobalName fspathLocal in
  let archive = getArchive root in
  let (_, subArch) = getPathInArchive archive Path.empty path in
  subArch

let updateSizeFrom = updateSizeRec

let updateSize path ui =
  match ui with
    Error _
  | Updates ((Absent | Symlink _ | File (_, ContentsUpdated _)), _) ->
      (* The update alone gives the size *)
      updateSizeRec NoArchive ui
  | Updates (File (desc, ContentsSame), PrevFile (_, _, _, ress)) ->
      fileSize desc ress
  | NoUpdates | Updates _ ->
      updateSizeRec (getSubArchiveLocal path) ui

let previousSize path (prev : Common.prevState) =
  match prev with
    New                         -> sizeZero
  | PrevSymlink                 -> sizeOne
  | PrevFile (desc, _, _, ress) -> fileSize desc ress
  | PrevDir _                   -> updateSize path NoUpdates

(*****************************************************************************)
(*                                MISC                                       *)
(*****************************************************************************)

let rec iterFiles fspath path arch f =
  match arch with
    ArchiveDir (_, children) ->
      NameMap.iter
        (fun nm arch -> iterFiles fspath (Path.child path nm) arch f) children
  | ArchiveFile (desc, fp, stamp, ress) ->
      f fspath path fp
  | _ ->
      ()

(* Hook for filesystem auto-detection (not implemented yet) *)
let inspectFilesystem =
  Remote.registerRootCmd
    "inspectFilesystem" Umarshal.unit Proplist.m
    (fun _ -> Lwt.return Proplist.empty)

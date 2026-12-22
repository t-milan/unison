(* Unison file synchronizer: src/fileinfo.ml *)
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


let debugV = Util.debug "fileinfo+"

let allowSymlinks =
  Prefs.createBoolWithDefault "links"
    ~category:(`Advanced `Sync)
    "allow the synchronization of symbolic links (true/false/default)"
    ("When set to {\\tt true}, this flag causes Unison to synchronize \
      symbolic links.  When the flag is set to {\\tt false}, symbolic \
      links will be ignored during update detection.  \
      Ordinarily, when the flag is set to {\\tt default}, symbolic \
      links are synchronized except when one of the hosts is running \
      Windows.  On a Windows client, Unison makes an attempt to detect \
      if symbolic links are supported and allowed by user privileges.  \
      You may have to get elevated privileges to create symbolic links.  \
      When the flag is set to {\\tt default} and symbolic links can't be \
      synchronized then an error is produced during update detection.")

let symlinksAllowed =
  Prefs.createBool "links-aux" true
    ~category:(`Internal `Pseudo)
    "*Pseudo-preference for internal use only" ""

let init b =
  Prefs.set symlinksAllowed
    (Prefs.read allowSymlinks = `True ||
      (Prefs.read allowSymlinks = `Default &&
      (not b || System.hasSymlink ())))

type typ = [ `ABSENT | `FILE | `DIRECTORY | `SYMLINK ]

let mtyp = Umarshal.(sum4 unit unit unit unit
                       (function
                        | `ABSENT -> I41 ()
                        | `FILE -> I42 ()
                        | `DIRECTORY -> I43 ()
                        | `SYMLINK -> I44 ())
                       (function
                        | I41 () -> `ABSENT
                        | I42 () -> `FILE
                        | I43 () -> `DIRECTORY
                        | I44 () -> `SYMLINK))

let type2string = function
    `ABSENT    -> "nonexistent"
  | `FILE      -> "file"
  | `DIRECTORY -> "dir"
  | `SYMLINK   -> "symlink"

type ('a, 'b) info = { typ : typ; inode : int; desc : 'a; osX : Osx.info }
     constraint 'a = _ Props.props
type t = (Props.t, [`WithRess]) info
type basic = (Props.basic, [`NoRess]) info
type bress = (Props.basic, [`WithRess]) info

let minfo propsm = Umarshal.(prod4 mtyp int propsm Osx.minfo
                    (fun {typ; inode; desc; osX} -> typ, inode, desc, osX)
                    (fun (typ, inode, desc, osX) -> {typ; inode; desc; osX}))

let m = minfo Props.m
let mbasic = minfo Props.mbasic

(* Only a comparison may authorize a Windows redirect. Keep each root's
   observations separate, including when two comparisons are parked. *)
module LinkState = struct
  type t = {
    mutable scanning : bool;
    roots : (Fspath.t, (Path.local, string * string) Hashtbl.t) Hashtbl.t;
  }
  let create () = {scanning = false; roots = Hashtbl.create 2}
  let reset t = t.scanning <- false; Hashtbl.clear t.roots
end
module Links = Session_state.Make (LinkState)

let withLinkScans roots f =
  if not Sys.win32 then f () else
  let state = Links.current () in
  List.iter (fun root -> Hashtbl.replace state.roots root (Hashtbl.create 8)) roots;
  state.scanning <- true;
  Fun.protect ~finally:(fun () -> state.scanning <- false) f

let withLinkScan root = withLinkScans [root]

let checkFollowedLink fspath path fullpath isLink =
  let state = Links.current () in
  let reviewed = Hashtbl.find_opt state.roots fspath in
  let changed () = raise (Util.Transient (Printf.sprintf
    "Symbolic link changed at '%s'. Compare again before syncing."
    (Fspath.toPrintString fullpath))) in
  let previous = Option.bind reviewed (fun links -> Hashtbl.find_opt links path) in
  if not isLink then begin
    if not state.scanning && previous <> None then changed ()
  end else begin
    if not state.scanning && previous = None then changed ();
    let target = Fs.readlink fullpath, Unix.realpath (System.extendedPath (Fspath.toString fullpath)) in
    if state.scanning then
      Hashtbl.replace (Hashtbl.find state.roots fspath) path target
    else if previous <> Some target then changed ()
  end

(* Stat function that pays attention to pref for following links             *)
let statFn fromRoot fspath path =
  let fullpath = Fspath.concat fspath path in
  let stats = Fs.lstat fullpath in
  if stats.Unix.LargeFile.st_kind = Unix.S_LNK
     && fromRoot
     && Path.followLink path
  then begin
    Fswatch.followLink path;
    try
      let followed = Fs.stat fullpath in
      if Sys.win32 then checkFollowedLink fspath path fullpath true;
      followed
    with Unix.Unix_error((Unix.ENOENT | Unix.ENOTDIR),_,_) ->
      raise (Util.Transient (Printf.sprintf
        "Path %s is marked 'follow' but its target is missing"
        (Fspath.toPrintString fullpath)))
  end else begin
    if Sys.win32 && fromRoot && Path.followLink path then
      checkFollowedLink fspath path fullpath false;
    stats
  end

(* Warning! Do not change this string without some backwards compatibility
   code in place. This string is not only meant for humans, it is also
   processed by code. *)
let symlinkErr = " is a symbolic link"
let symlinkErrLen = String.length symlinkErr

let shouldIgnore s =
  Prefs.read allowSymlinks = `False &&
    let l = String.length s in
    if l > symlinkErrLen then
      String.sub s (l - symlinkErrLen) symlinkErrLen = symlinkErr
    else
      false

(* Exact matching gives A and a independent archive entries. Refuse a
   Windows directory that could collapse them, including a reused staging
   directory. A per-item error would allow a partial tree or later deletion. *)
let checkWindowsDirectoryCase fspath path =
  if Sys.win32 && Prefs.read Case.caseInsensitiveMode = `False then begin
    let dir = Fspath.concat fspath path in
    let reject reason =
      raise (Util.Fatal (Printf.sprintf
        "Cannot use ignorecase = false. Windows directory '%s' %s. \
         Use default matching for ordinary folders or select case-sensitive \
         directories on both sides. Compare again before syncing."
        (Fspath.toPrintString dir) reason))
    in
    match System.windows_case_sensitive (System.extendedPath (Fspath.toString dir)) with
    | true -> ()
    | false -> reject "is not case-sensitive"
    | exception Unix.Unix_error (e, _, _) ->
        reject ("could not be verified as case-sensitive (" ^ Unix.error_message e ^ ")")
  end

let getAux ?stats fromRoot fspath path getProps =
  Util.convertUnixErrorsToTransient
  "querying file information"
    (fun () ->
       try
         let stats =
           match stats with
             Some stats when not (fromRoot && Path.followLink path) -> stats
           | _ -> statFn fromRoot fspath path in
         debugV (fun () ->
                   Util.msg "%s: %b %f %f\n"
                     (Fspath.toDebugString (Fspath.concat fspath path))
                     fromRoot stats.Unix.LargeFile.st_ctime stats.Unix.LargeFile.st_mtime);
         let typ =
           match stats.Unix.LargeFile.st_kind with
             Unix.S_REG -> Util.debug "fileinfo+" (fun () -> Util.msg "get: FILE\n"); `FILE
           | Unix.S_DIR ->
               if fromRoot then checkWindowsDirectoryCase fspath path;
               `DIRECTORY
           | Unix.S_LNK ->
               if not fromRoot || Prefs.read symlinksAllowed then
                 `SYMLINK
               else
                 raise
                   (Util.Transient
                      ("path " ^
                       (Fspath.toPrintString (Fspath.concat fspath path)) ^
                       symlinkErr))
           | _ ->
               raise (Util.Transient
                        ("path " ^
                         (Fspath.toPrintString (Fspath.concat fspath path)) ^
                         " has unknown file type"))
         in
         let osxInfos = Osx.getFileInfos fspath path typ in
         { typ = typ;
           inode    = (* The inode number is truncated so that
                         it fits in a 31 bit ocaml integer *)
                      stats.Unix.LargeFile.st_ino land 0x3FFFFFFF;
           desc     = getProps fspath path stats osxInfos;
           osX      = osxInfos }
       with
         Unix.Unix_error((Unix.ENOENT | Unix.ENOTDIR),_,_) ->
         { typ = `ABSENT;
           inode    = 0;
           desc     = Props.dummy;
           osX      = Osx.getFileInfos fspath path `ABSENT })

let getType fromRoot fspath path =
  (getAux fromRoot fspath path (fun _ _ _ _ -> Props.dummy)).typ

(* Windows lstat opens only the last component without following reparse
   points. A directory may have been replaced since Compare. Walk from
   the root before staging a copy, and again before installing it. Missing
   parents can legitimately be created for a restricted path. *)
let checkWindowsParents ?(rootChecked=false) fspath path =
  let rec check here rest =
    match Path.deconstruct rest with
    | None -> ()
    | Some (name, tail) ->
        match getType true fspath here with
        | `DIRECTORY -> check (Path.child here name) tail
        | `ABSENT -> ()
        | _ -> raise (Util.Transient (Printf.sprintf
                 "Parent is no longer a directory: %s"
                 (Fspath.toPrintString (Fspath.concat fspath here))))
  in
  if Sys.win32 then begin
    (* A followed root still needs the reviewed link comparison in statFn. *)
    begin match Path.deconstruct path with
    | Some (name, tail) when rootChecked && not (Path.followLink Path.empty) ->
        check (Path.child Path.empty name) tail
    | _ -> check Path.empty path
    end;
    (* findWorkingDir can resolve the leaf before staging anything. *)
    if Path.followLink path then ignore (getType true fspath path)
  end

let getBasic fromRoot fspath path =
  getAux fromRoot fspath path (fun _ _ st _ -> Props.get' st)

(* Same as [getBasic false] for a path whose [lstat] result is [stats]. *)
let getBasicFromStats fspath path stats =
  getAux ~stats false fspath path (fun _ _ st _ -> Props.get' st)

let getBasicWithRess fromRoot fspath path =
  getAux fromRoot fspath path (fun _ _ st i -> Props.getWithRess st i)

let get ?(archProps = Props.dummy) ?stats fromRoot fspath path =
  let getProps fspath path stats typ =
    Props.get ~archProps fspath path stats typ in
  getAux ?stats fromRoot fspath path getProps

let basic x =
  { typ = x.typ;
    inode = x.inode;
    desc = x.desc;
    osX = x.osX }

let check fspath path props =
  Util.convertUnixErrorsToTransient
  "checking file information"
    (fun () -> Props.check fspath path (statFn false fspath path) props)

(* Returns the [lstat] result the new properties were checked against. *)
let setWithStats fspath path action newDesc =
  let (kind, p) =
    match action with
      `Set defDesc ->
        (* Set the permissions and maybe the other properties                *)
        (* BCP [Nov 2008]: Jerome, in a message to unison-hackers on
           Oct 5, 2005, suggested that this would be better as
              `Set, Props.override (get false fspath path).desc newDesc
           but this does not seem right to me (bcp): if the file was just
           created, then its permissions are something like 0x600, whereas
           the default permissions will set the world read bit, etc. *)
        `Set, Props.override defDesc newDesc
    | `Copy oldPath ->
        (* Set the permissions (using the permissions of the file at         *)
        (* [oldPath] as a default) and maybe the other properties            *)
        `Set, Props.override (get false fspath oldPath).desc newDesc
    | `Update oldDesc ->
        (* Update the different properties (only if necessary)               *)
        `Update,
        Props.override
          (get false fspath path).desc (Props.diff oldDesc newDesc)
  in
  let stats = Props.setWithStats fspath path kind p in
  Util.convertUnixErrorsToTransient
  "checking file information"
    (fun () ->
       let stats =
         match stats with
           Some stats -> stats
         | None -> statFn false fspath path in
       Props.check fspath path stats p;
       stats)

let set fspath path action newDesc =
  ignore (setWithStats fspath path action newDesc)

type stamp =
  | InodeStamp of int         (* inode number, for Unix systems *)
  | NoStamp
  | RescanStamp               (* stamp indicating file should be rescanned
                                 (perhaps because previous transfer failed) *)

let mstamp = Umarshal.(sum3 int unit unit
                         (function
                          | InodeStamp a -> I31 a
                          | NoStamp -> I32 ()
                          | RescanStamp -> I33 ())
                         (function
                          | I31 a -> InodeStamp a
                          | I32 () -> NoStamp
                          | I33 () -> RescanStamp))

let ignoreInodeNumbers =
  Prefs.createBool "ignoreinodenumbers" false
    ~category:(`Advanced `Syncprocess)
    "ignore inode number changes when detecting updates"
    ("When set to true, this preference makes Unison not take advantage \
      of inode numbers during fast update detection. \
      This switch should be used with care, as it \
      is less safe than the standard update detection method, but it \
      can be useful with filesystems which do not support inode numbers.")
let _ = Prefs.alias ignoreInodeNumbers "pretendwin"

let stamp info =
  if Prefs.read ignoreInodeNumbers then NoStamp else
  if Fs.hasInodeNumbers () then InodeStamp info.inode else NoStamp

let ressStamp info = Osx.stamp info.osX

(* The file that was read, looked at through its own handle. It can only
   confirm that nothing changed. The size, the time and the file index must
   all be what the caller saw at this path. In every other case, including a
   link or a very recent change, look at the path again. *)
let confirmed fspath path info (observed : Fingerprint.observed option) =
  match observed with
  | Some {since; stats}
    when info.typ = `FILE && not (Path.followLink path) &&
         stats.Unix.LargeFile.st_kind = Unix.S_REG &&
         info.inode <> 0 &&
         stats.Unix.LargeFile.st_ino land 0x3FFFFFFF = info.inode ->
      let info' = get ~archProps:info.desc ~stats true fspath path in
      if Props.length info.desc = Props.length info'.desc
         && Props.time info.desc = Props.time info'.desc
         && Props.time info'.desc < since -. 2.
      then Some (info', true,
                 Osx.ressUnchanged info.osX.Osx.ressInfo info'.osX.Osx.ressInfo
                   (Some (floor since)) true)
      else None
  | _ -> None

let unchanged ?observed fspath path info =
  match confirmed fspath path info observed with
  | Some result -> result
  | None ->
  (* The call to [Unix.gettimeofday] must be before the call to [get] *)
  let t0 = Unix.gettimeofday () in
  let info' = get ~archProps:info.desc true fspath path in
  let dataUnchanged =
    Props.length info.desc = Props.length info'.desc
      &&
    Props.time info.desc = Props.time info'.desc
      &&
    stamp info = stamp info'
      &&
    if floor (Props.time info'.desc) = floor t0 then begin
      Unix.sleep 1;
      false
    end else
      true
  in
  (info', dataUnchanged,
   Osx.ressUnchanged info.osX.Osx.ressInfo info'.osX.Osx.ressInfo
     (Some (floor t0)) dataUnchanged)

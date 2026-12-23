(* Unison file synchronizer: src/fpcache.ml *)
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

let debug = Trace.debug "fpcache"

(* In-memory cache *)

module PathTbl =
  Hashtbl.Make
    (struct
       type t = string
       let equal (s1 : string) (s2 : string) = s1 = s2
       let hash = Hashtbl.hash
     end)

type entry =
  int * string * (Props.t * Os.fullfingerprint * Fileinfo.stamp * Osx.ressStamp)

let mentry = Umarshal.(prod3 int string
                         (prod4 Props.m Os.mfullfingerprint Fileinfo.mstamp Osx.mressStamp id id)
                         id id)

let mentry_list = Umarshal.list mentry

type state_out_channel =
  | OpenForWriting of out_channel * string * string
  | Closed of (unit -> state_out_channel)
  | Error

type writer_state =
  { mutable oc : state_out_channel;
    mutable count : int;
    mutable size : Uutil.Filesize.t;
    mutable last : string;
    mutable queue : entry list }

module State = struct
  type t = {
    tbl : (Props.t * Os.fullfingerprint * Fileinfo.stamp * Osx.ressStamp) PathTbl.t;
    mutable writer : writer_state option;
    mutable unread : (unit -> unit) option; (* loads [tbl] when first needed *)
  }

  let create () = { tbl = PathTbl.create 101; writer = None; unread = None }
  let key : t Domain.DLS.key = Domain.DLS.new_key create
  let current () = Domain.DLS.get key

  let with_state st f =
    let prev = Domain.DLS.get key in
    Domain.DLS.set key st;
    Fun.protect ~finally:(fun () -> Domain.DLS.set key prev) f

  let reset st =
    PathTbl.clear st.tbl;
    st.unread <- None;
    st.writer <- None
end

(* Most scans find no changed file and never look anything up. The cache
   file stays in place until [finish] renames its replacement over it. *)
let table () =
  let st = State.current () in
  Option.iter (fun load -> st.unread <- None; load ()) st.unread;
  st.tbl

(****)

(* Path compression and decompression (use delta from previous path for
   compression) *)

let decompress st i path =
  let l = String.length path in
  let s = Bytes.create (l + i) in
  begin try
    String.blit !st 0 s 0 i;
    String.blit path 0 s i l;
  with Invalid_argument _ ->
    debug (fun () -> Util.msg "Delta path error when reading from file, \
                               ignoring remainder of the file; len_st = %d; \
                               i = %d; l = %d\n" (String.length !st) i l);
    raise End_of_file
  end;
  let s = Bytes.to_string s in
  st := s;
  s

let compress state path =
  let s = state.last in
  let p = Path.toString path in
  let l = min (String.length p) (String.length s) in
  let i = ref 0 in
  while !i < l && p.[!i] = s.[!i] do incr i done;
  state.last <- p;
  (!i, String.sub p !i (String.length p - !i))

(*****)

(* Read and write a chunk of file fingerprints from the cache *)

let read st ic =
  (* I/O errors are dealt with at a higher level *)
  let fp1 = Blake3.input ic in
  let fp2 = Blake3.input ic in
  let headerSize = Umarshal.header_size in
  let header = Bytes.create headerSize in
  really_input ic header 0 headerSize;
  if fp1 <> Blake3.bytes header then begin
    debug (fun () -> Util.msg "bad header checksum\n");
    raise End_of_file
  end;
  let dataSize = Umarshal.data_size header 0 in
  let s = Bytes.create (headerSize + dataSize) in
  Bytes.blit header 0 s 0 headerSize;
  really_input ic s headerSize dataSize;
  if fp2 <> Blake3.bytes s then begin
    debug (fun () -> Util.msg "bad chunk checksum\n");
    raise End_of_file
  end;
  let q =
    try Umarshal.from_bytes mentry_list s 0 with
    | Umarshal.Error _ ->
        debug (fun () -> Util.msg "Umarshal error when reading from file, \
                                   ignoring remainder of the file\n");
        raise End_of_file
  in
  debug (fun () -> Util.msg "read chunk of %d files\n" (List.length q));
  List.iter (fun (l, p, i) -> PathTbl.add (State.current ()).tbl (decompress st l p) i) q

let closeOut ?(commit = false) st =
  (State.current ()).writer <- None;
  match st.oc with
  | OpenForWriting (oc, tmpPath, finalPath) ->
      if commit then begin
        try
          System.fsync_out_channel oc;
          close_out oc;
          System.rename tmpPath finalPath;
          System.fsync_dir (Filename.dirname finalPath)
        with Sys_error error ->
          close_out_noerr oc;
          (try System.unlink tmpPath with Unix.Unix_error _ -> ());
          debug (fun () -> Util.msg "error in committing cache file: %s\n" error)
        | Unix.Unix_error (err, fn, _) ->
          close_out_noerr oc;
          (try System.unlink tmpPath with Unix.Unix_error _ -> ());
          debug (fun () -> Util.msg "error in committing cache file (%s): %s\n"
                             fn (Unix.error_message err))
      end else begin
        close_out_noerr oc;
        (try System.unlink tmpPath with Unix.Unix_error _ -> ())
      end
  | _ -> ()

let rec write ?(tries = 1) state =
  begin match state.oc with
  | Closed tryOpenOc when tries > 0 ->
      state.oc <- tryOpenOc ();
      write ~tries:(tries - 1) state
  | Error | Closed _->
      closeOut ~commit:false state
  | OpenForWriting (oc, _, _) ->
      debug (fun () -> Util.msg "Writing cache...\n");
      let q = List.rev state.queue in
      let s = Umarshal.to_string mentry_list q in
      let fp1 = Blake3.substring s 0 Umarshal.header_size in
      let fp2 = Blake3.string s in
      begin try
        Blake3.output oc fp1; Blake3.output oc fp2;
        output_string oc s; flush oc
      with Sys_error error ->
        debug (fun () -> Util.msg "error in writing to cache file: %s\n" error);
        closeOut ~commit:false state
      end
  end;
  state.count <- 0;
  state.size <- Uutil.Filesize.zero;
  state.queue <- []

(****)

(* Start and finish dealing with the cache *)

let finish () =
  let cur = State.current () in
  PathTbl.clear cur.tbl;
  cur.unread <- None;
  match cur.writer with
    Some st -> if st.queue <> [] then write st;
               closeOut ~commit:true st
  | None    -> ()

let magic = "Unison fingerprint cache format 4 (BLAKE3)"

let init fastCheck ignorearchives fspath =
  finish ();
  if fastCheck && not ignorearchives then begin
    (State.current ()).unread <- Some (fun () ->
      try
      debug (fun () -> Util.msg "opening cache file %s for input\n"
                         (System.fspathToDebugString fspath));
      let ic = System.open_in_bin fspath in
      begin try
        let header = input_line ic in
        if header <> magic then raise (Sys_error "wrong header");
        let st = ref "" in
        while true do read st ic done
      with
        Sys_error error ->
          debug (fun () -> Util.msg "error in loading cache file %s: %s\n"
                             (System.fspathToDebugString fspath) error)
      | End_of_file ->
          ()
      end;
      begin try
        close_in ic
      with Sys_error error ->
        debug (fun () -> Util.msg "error in closing cache file %s: %s\n"
                             (System.fspathToDebugString fspath) error)
      end;
    with Sys_error error ->
      debug (fun () -> Util.msg "could not open cache file %s: %s\n"
                         (System.fspathToDebugString fspath) error));
    let open_cache_file () =
      try
        let tmpPath = fspath ^ ".tmp" in
        debug (fun () -> Util.msg "opening temp cache file %s for output\n"
                           (System.fspathToDebugString tmpPath));
        let oc =
          System.open_out_gen
            [Open_wronly; Open_creat; Open_trunc; Open_binary] 0o600 tmpPath in
        output_string oc magic; output_string oc "\n"; flush oc;
        OpenForWriting (oc, tmpPath, fspath)
      with Sys_error error ->
        debug (fun () -> Util.msg "could not open cache file %s: %s\n"
                           (System.fspathToDebugString fspath) error);
        Error
    in
    (State.current ()).writer <-
      Some { oc = Closed open_cache_file; count = 0; size = Uutil.Filesize.zero;
             last = ""; queue = [] }
  end

(****)

(* Enqueue a fingerprint to be written to disk. *)

let maxCount = 5000
let maxSize = Uutil.Filesize.ofInt (100 * 1024 * 1024)

let save path v =
  match (State.current ()).writer with
    None ->
      ()
  | Some state ->
      let (desc, _, _, _) = v in
      let l = Props.length desc in
      state.size <- Uutil.Filesize.add state.size l;
      state.count <- state.count + 1;
      let (l, s) = compress state path in
      state.queue <- (l, s, v) :: state.queue;
      if state.count > maxCount || state.size > maxSize then write state

(****)

(* Check whether a fingerprint is in the in-memory cache and store it
   to the on-disk cache in any case. *)

(* HACK: we disable fastcheck for Excel (and MPP) files, as Excel
   sometimes modifies a file without updating the time stamp. *)
let excelFile path =
  let s = Path.toString path in
     Util.endswith s ".xls"
  || Util.endswith s ".mpp"

let dataClearlyUnchanged fastCheck path info desc stamp =
  fastCheck
    &&
  Props.same_time info.Fileinfo.desc desc
    &&
  Props.length info.Fileinfo.desc = Props.length desc
    &&
  not (excelFile path)
    &&
  match stamp with
    Fileinfo.InodeStamp inode ->
      info.Fileinfo.inode = inode
  | Fileinfo.NoStamp ->
      true
  | Fileinfo.RescanStamp ->
      false

let ressClearlyUnchanged fastCheck info ress dataClearlyUnchanged =
  fastCheck
    &&
  Osx.ressUnchanged ress info.Fileinfo.osX.Osx.ressInfo
    None dataClearlyUnchanged

let clearlyUnchanged fastCheck path newInfo oldDesc oldStamp oldRess =
  let du =
    dataClearlyUnchanged fastCheck path newInfo oldDesc oldStamp
  in
  du && ressClearlyUnchanged fastCheck newInfo oldRess du

let fastercheckUNSAFE =
  Prefs.createBool "fastercheckUNSAFE" false
    ~category:`Expert
    "skip computing fingerprints for new files (experts only!)"
    (  "THIS FEATURE IS STILL EXPERIMENTAL AND SHOULD BE USED WITH EXTREME CAUTION.  "
       ^ "\n\n"
       ^ "When this flag is set to {\\tt true}, Unison will compute a 'pseudo-"
       ^ "fingerprint' the first time it sees a file (either because the file is "
       ^ "new or because Unison is running for the first time).  This enormously "
       ^ "speeds update detection, but it must be used with care, as it can cause "
       ^ "Unison to miss conflicts: If "
       ^ "a given path in the filesystem contains files on {\\em both} sides that "
       ^ "Unison has not yet seen, and if those files have the same length but different "
       ^ "contents, then Unison will not notice the presence of a conflict.  If, later, one "
       ^ "of the files is changed, the changed file will be propagated, overwriting  "
       ^ "the other.  "
       ^ "\n\n"
       ^ "Moreover, even when the files are initially identical, setting this flag can lead "
       ^ "to potentially confusing behavior: "
       ^ "if a newly created file is later touched without being modified, Unison will "
       ^ "treat this "
       ^ "conservatively as a potential change (since it has no record of the earlier "
       ^ "contents) and show it as needing to be propagated to the other replica. "
       ^ "\n\n"
       ^ "Most users should leave this flag off -- the small time savings of not "
       ^ "fingerprinting new files is not worth the cost in terms of safety.  However, "
       ^ "it can be very useful for power users with huge replicas that are known to "
       ^ "be already synchronized (e.g., because one replica is a newly created duplicate "
       ^ "of the other, or because they have previously been synchronized with Unison but "
       ^ "Unison's archives need to be rebuilt).  In such situations, it is recommended "
       ^ "that this flag be set only for the initial run of Unison, so that new archives "
       ^ "can be created quickly, and then turned off for normal use.")

(* Leave even potentially stale cache entries to the normal lookup. *)
let canPrefetch path =
  not (Prefs.read fastercheckUNSAFE) &&
  not (PathTbl.mem (table ()) (Path.toString path))

let fingerprint ?(newfile=false) ?unread ?observed fastCheck currfspath path info optFp =
  match unread with
  | Some key ->
    (* Neither look this up nor save it: a later scan may want the real one.
       Files of the same size are taken as equal if they have the same key. *)
    (info.Fileinfo.desc,
     Os.pseudoFingerprint key (Props.length info.Fileinfo.desc),
     Fileinfo.stamp info, Fileinfo.ressStamp info)
  | None ->
  let res =
    try
      let (cachedDesc, cachedFp, cachedStamp, cachedRess) =
        PathTbl.find (table ()) (Path.toString path) in
      if
        not (clearlyUnchanged
               fastCheck path info cachedDesc cachedStamp cachedRess)
      then
        raise Not_found;
      debug (fun () -> Util.msg "cache hit for path %s\n"
                         (Path.toDebugString path));
      (info.Fileinfo.desc, cachedFp, Fileinfo.stamp info,
       Fileinfo.ressStamp info)
    with Not_found ->
      if fastCheck then
        debug (fun () -> Util.msg "cache miss for path %s\n"
                           (Path.toDebugString path));
      let (info, dig) =
        if Prefs.read fastercheckUNSAFE && newfile then begin
          debug (fun()-> Util.msg "skipping initial fingerprint of %s\n"
                            (Fspath.toDebugString (Fspath.concat currfspath path)));
          (Fileinfo.get ~archProps:info.desc true currfspath path,
           Os.pseudoFingerprint path (Props.length info.Fileinfo.desc))
        end else begin
          Os.safeFingerprint ?observed currfspath path info optFp
        end in
      (info.Fileinfo.desc, dig, Fileinfo.stamp info, Fileinfo.ressStamp info)
  in
  save path res;
  res

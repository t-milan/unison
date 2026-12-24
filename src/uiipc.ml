(* Unison file synchronizer: src/uiipc.ml *)
(* Line-delimited JSON-RPC control protocol over stdin/stdout (ADR-0005). *)

open Common

let protocol_version = 2

external fd_has_data : Unix.file_descr -> bool = "unison_fd_has_data"

(* ---------------- Framed I/O with stdout isolation ---------------- *)

let ipc_out_ref : out_channel option ref = ref None

let setup_ipc_channels () =
  let dup_out = Unix.dup Unix.stdout in
  Unix.dup2 Unix.stderr Unix.stdout;
  let ch = Unix.out_channel_of_descr dup_out in
  set_binary_mode_out ch true;
  ipc_out_ref := Some ch;
  Trace.sendLogMsgsToStderr := true

let send_json_buffered (v : Json.t) =
  match !ipc_out_ref with
  | None -> ()
  | Some ch ->
      output_string ch (Json.to_string v);
      output_char ch '\n'

let flush_ipc () =
  match !ipc_out_ref with
  | None -> ()
  | Some ch -> flush ch

let send_json (v : Json.t) =
  send_json_buffered v;
  flush_ipc ()

let emit_event name data =
  send_json (Json.Object [("event", Json.string name); ("data", data)])

let emit_event_buffered name data =
  send_json_buffered (Json.Object [("event", Json.string name); ("data", data)])

let send_result id result =
  send_json (Json.Object [("id", id); ("result", result)])

let send_error id code message =
  send_json
    (Json.Object
       [
         ("id", id);
         ( "error",
           Json.Object
             [("code", Json.string code); ("message", Json.string message)] );
       ])

(* Line-buffered raw FD stdin reader so non-blocking PeekNamedPipe/select
   stays in sync with already-read bytes. *)
let stdin_buf = Buffer.create 65536
let stdin_scan_pos = ref 0
let stdin_read_tmp = Bytes.create 65536
let stdin_eof = ref false

let pop_line_from_buf () =
  let len = Buffer.length stdin_buf in
  if !stdin_scan_pos >= len then None
  else
    let rec find_nl i =
      if i >= len then -1
      else if Buffer.nth stdin_buf i = '\n' then i
      else find_nl (i + 1)
    in
    let idx = find_nl !stdin_scan_pos in
    if idx < 0 then (
      stdin_scan_pos := len;
      None)
    else begin
      let line_len =
        if idx > 0 && Buffer.nth stdin_buf (idx - 1) = '\r' then idx - 1 else idx
      in
      let line = Buffer.sub stdin_buf 0 line_len in
      let rest_start = idx + 1 in
      let rest_len = len - rest_start in
      if rest_len = 0 then
        Buffer.clear stdin_buf
      else begin
        let rest = Buffer.sub stdin_buf rest_start rest_len in
        Buffer.clear stdin_buf;
        Buffer.add_string stdin_buf rest
      end;
      stdin_scan_pos := 0;
      Some line
    end

let read_more_stdin () =
  let rec do_read () =
    try Unix.read Unix.stdin stdin_read_tmp 0 (Bytes.length stdin_read_tmp)
    with Unix.Unix_error (Unix.EINTR, _, _) -> do_read ()
  in
  let n = do_read () in
  if n = 0 then (
    stdin_eof := true;
    false)
  else (
    Buffer.add_subbytes stdin_buf stdin_read_tmp 0 n;
    true)

let rec read_line_blocking () =
  match pop_line_from_buf () with
  | Some line -> Some line
  | None ->
      if !stdin_eof then
        let rem = Buffer.contents stdin_buf in
        if rem = "" then None
        else (
          Buffer.clear stdin_buf;
          Some rem)
      else if read_more_stdin () then read_line_blocking ()
      else read_line_blocking ()

let try_read_line_nonblocking () =
  match pop_line_from_buf () with
  | Some line -> Some line
  | None ->
      if !stdin_eof then None
      else if fd_has_data Unix.stdin then
        if read_more_stdin () then pop_line_from_buf () else None
      else None

(* ---------------- Serialization helpers ---------------- *)

let typ_to_string = function
  | `ABSENT -> "absent"
  | `FILE -> "file"
  | `DIRECTORY -> "dir"
  | `SYMLINK -> "symlink"

let status_to_string_and_moved = function
  | `Unchanged -> ("unchanged", None)
  | `Created -> ("created", None)
  | `Modified -> ("modified", None)
  | `PropsChanged -> ("props_changed", None)
  | `Deleted -> ("deleted", None)
  | `MovedOut (p, _, _) -> ("moved_out", Some (Path.toString p))
  | `MovedIn (p, _, _) -> ("moved_in", Some (Path.toString p))

let direction_to_string = function
  | Replica1ToReplica2 -> "left_to_right"
  | Replica2ToReplica1 -> "right_to_left"
  | Merge -> "merge"
  | Conflict _ -> "conflict"

(* Large results carry one of these per file and side. Leave out members
   with no information. The client reads a missing member as empty, zero or
   false. *)
let compact_object fields =
  Json.Object
    (List.filter
       (fun (_, v) ->
         match v with
         | Json.Null | Json.Bool false | Json.Int 0L | Json.String "" | Json.Array [] -> false
         | _ -> true)
       fields)

let mtime_json desc =
  let t = Props.time desc in
  if t > 0.0 && Float.is_finite t then Json.float t else Json.Null

let rec collect_ui_children ~budget ~truncated kids =
  let acc = ref [] in
  let total_cnt = ref 0 in
  let total_sz = ref 0L in
  List.iter
    (fun (nm, child_ui) ->
      if !budget <= 0 then begin
        incr truncated;
        let cnt, sz = Update.updateSize Path.empty child_ui in
        total_cnt := !total_cnt + cnt;
        total_sz := Int64.add !total_sz (Uutil.Filesize.toInt64 sz)
      end else
        match child_ui with
        | Updates (File (desc, cont), _) ->
            decr budget;
            let data_sz = Uutil.Filesize.toInt64 (Props.length desc) in
            let ress_sz =
              match cont with
              | ContentsUpdated (_, _, ress) ->
                  Uutil.Filesize.toInt64 (Osx.ressLength ress)
              | ContentsSame -> 0L
            in
            incr total_cnt;
            total_sz := Int64.add !total_sz (Int64.add data_sz ress_sz);
            acc :=
              Json.Object
                [
                  ("name", Json.string (Name.toString nm));
                  ("type", Json.string "file");
                  ("size_bytes", Json.int64 data_sz);
                  ("mtime", mtime_json desc);
                ]
              :: !acc
        | Updates (Symlink _, _) ->
            decr budget;
            incr total_cnt;
            acc :=
              Json.Object
                [
                  ("name", Json.string (Name.toString nm));
                  ("type", Json.string "symlink");
                  ("size_bytes", Json.int64 0L);
                  ("mtime", Json.Null);
                ]
              :: !acc
        | Updates (Dir (desc, subkids, _, _), _) ->
            decr budget;
            let sub_json, sub_cnt, sub_sz =
              collect_ui_children ~budget ~truncated subkids
            in
            let item_cnt = 1 + sub_cnt in
            total_cnt := !total_cnt + item_cnt;
            total_sz := Int64.add !total_sz sub_sz;
            acc :=
              Json.Object
                [
                  ("name", Json.string (Name.toString nm));
                  ("type", Json.string "dir");
                  ("size_bytes", Json.int64 sub_sz);
                  ("item_count", Json.int item_cnt);
                  ("mtime", mtime_json desc);
                  ("children", Json.Array sub_json);
                ]
              :: !acc
        | _ -> ())
    kids;
  (List.rev !acc, !total_cnt, !total_sz)

let rec archive_stats = function
  | Update.ArchiveFile (desc, _, _, _) -> (1, Uutil.Filesize.toInt64 (Props.length desc))
  | Update.ArchiveSymlink _ -> (1, 0L)
  | Update.ArchiveDir (_, cmap) ->
      Update.NameMap.fold
        (fun _ sub (c, s) ->
          let sc, ss = archive_stats sub in
          (c + sc, Int64.add s ss))
        cmap (1, 0L)
  | Update.NoArchive -> (0, 0L)

let rec collect_archive_children ~budget ~truncated prefix cmap =
  let acc = ref [] in
  let total_cnt = ref 0 in
  let total_sz = ref 0L in
  (* Update.NameMap is Map.Make(Name), already ordered by Name.compare. *)
  Update.NameMap.iter
    (fun nm sub ->
      let child_path = Path.child prefix nm in
      if Globals.shouldIgnore child_path then ()
      else if !budget <= 0 then begin
        incr truncated;
        let sc, ss = archive_stats sub in
        total_cnt := !total_cnt + sc;
        total_sz := Int64.add !total_sz ss
      end else
        match sub with
        | Update.ArchiveFile (desc, _, _, _) ->
            decr budget;
            let sz = Uutil.Filesize.toInt64 (Props.length desc) in
            incr total_cnt;
            total_sz := Int64.add !total_sz sz;
            acc :=
              Json.Object
                [
                  ("name", Json.string (Name.toString nm));
                  ("type", Json.string "file");
                  ("size_bytes", Json.int64 sz);
                  ("mtime", mtime_json desc);
                ]
              :: !acc
        | Update.ArchiveSymlink _ ->
            decr budget;
            incr total_cnt;
            acc :=
              Json.Object
                [
                  ("name", Json.string (Name.toString nm));
                  ("type", Json.string "symlink");
                  ("size_bytes", Json.int64 0L);
                  ("mtime", Json.Null);
                ]
              :: !acc
        | Update.ArchiveDir (desc, submap) ->
            decr budget;
            let sub_json, sub_cnt, sub_sz =
              collect_archive_children ~budget ~truncated child_path submap
            in
            let item_cnt = 1 + sub_cnt in
            total_cnt := !total_cnt + item_cnt;
            total_sz := Int64.add !total_sz sub_sz;
            acc :=
              Json.Object
                [
                  ("name", Json.string (Name.toString nm));
                  ("type", Json.string "dir");
                  ("size_bytes", Json.int64 sub_sz);
                  ("item_count", Json.int item_cnt);
                  ("mtime", mtime_json desc);
                  ("children", Json.Array sub_json);
                ]
              :: !acc
        | Update.NoArchive -> ())
    cmap;
  (List.rev !acc, !total_cnt, !total_sz)

let replica_content_to_json ~budget path rc errors =
  let status_str, moved_path = status_to_string_and_moved rc.status in
  let item_count, size = rc.size in
  (* The old path of a renamed item describes what is at the new one *)
  let desc = match rc.status with
    | `MovedOut (_, moved, _) -> moved.desc | _ -> rc.desc in
  let mtime =
    if rc.typ = `ABSENT then Json.Null else mtime_json desc
  in
  let truncated = ref 0 in
  let children =
    if rc.typ <> `DIRECTORY then []
    else
      match rc.ui with
      | Updates (Dir (_, kids, _, _), _) ->
          let cs, _, _ = collect_ui_children ~budget ~truncated kids in
          cs
      | NoUpdates -> (
          try
            match Update.getSubArchiveLocal path with
            | Update.ArchiveDir (_, cmap) ->
                let cs, _, _ =
                  collect_archive_children ~budget ~truncated path cmap
                in
                cs
            | _ -> []
          with _ -> [])
      | _ -> []
  in
  compact_object
    [
      ("type", Json.string (typ_to_string rc.typ));
      ("status", Json.string status_str);
      ("moved_path", Json.opt Json.string moved_path);
      ("size_bytes", Json.int64 (Uutil.Filesize.toInt64 size));
      ("item_count", Json.int item_count);
      ("mtime", mtime);
      ( "attributes",
        Json.string (if rc.typ = `ABSENT then "" else Props.attributesToString desc) );
      ("errors", Json.Array (List.map Json.string errors));
      ("children", Json.Array children);
      ("children_truncated", Json.int !truncated);
    ]

(* What else changed in a renamed folder, with paths inside the folder under its
   new name. A folder in it that was itself renamed and changed comes before
   its own changes. *)
let edits_to_json ~budget ri =
  let left = ref 0 in
  let top = ri.path1 in
  (* [now] is [ri] with the paths of the new names *)
  let rec inside ~onto ri now =
    match ri.replicas, now.replicas with
    | Different {edits = Some e; _}, Different {edits = Some e'; _} ->
        List.map2 (fun ri inner ->
          change ri (Common.rebase ~from:now.path1 ~onto inner)) e.inside e'.inside
        |> List.concat
    | _ -> []
  and change ri now =
    match now.replicas with
    | Problem _ -> []
    | Different d ->
        let changed, before = match d.rc1.status, d.rc2.status with
          | `Unchanged, _ -> d.rc2, d.rc1 | _ -> d.rc1, d.rc2 in
        let status, moved = status_to_string_and_moved changed.status in
        let desc = match changed.status with
          | `MovedOut (_, moved, _) -> moved.desc | _ -> changed.desc in
        let gone = changed.typ = `ABSENT in
        let bytes rc = Json.int64 (Uutil.Filesize.toInt64 (snd rc.size)) in
        let path = Path.toString now.path1 in
        let old = Path.toString
          (Common.rebasePath ~from:top ~onto:Path.empty ri.path1) in
        let entry = compact_object [
          ("path", Json.string path);
          ("old_path", Json.string (if old = path then "" else old));
          ("moved_path", Json.opt Json.string moved);
          ("status", Json.string status);
          ("type", Json.string (typ_to_string (if gone then before.typ else changed.typ)));
          ("size_bytes", bytes (if gone then before else changed));
          ("item_count", Json.int (fst (if gone then before.size else changed.size)));
          ("mtime", mtime_json (if gone then before.desc else desc));
          ("old_size_bytes", if gone then Json.Null else bytes before);
          ("old_mtime", if gone then Json.Null else mtime_json before.desc)] in
        entry :: (match changed.status with
          | `MovedOut (onto, _, _) -> inside ~onto ri now
          | _ -> []) in
  let all = inside ~onto:Path.empty ri ri in
  let shown = List.filter (fun _ ->
    if !budget > 0 then (decr budget; true) else (incr left; false)) all in
  shown, !left

(* How many files and folders the item deletes or replaces in each direction,
   by where they go *)
let discards_to_json ri =
  let direction name dir =
    let places = Transport.discards dir ri in
    let count place =
      Json.int (List.length (List.filter ((=) place) places)) in
    if places = [] then None else
    Some (name, compact_object
      ["bin", count `Bin; "folder", count `Folder; "permanent", count `Permanent]) in
  match List.filter_map Fun.id
    [direction "left_to_right" `LeftToRight; direction "right_to_left" `RightToLeft]
  with
  | [] -> Json.Null
  | fields -> Json.Object fields

(* The largest item for each side's Recycle Bin, or null without one *)
let recycle_bins_to_json () =
  if not (Discard.enabled ()) then Json.Null else
  let limit = function
    | (Common.Local, root) -> Json.opt Json.int64 (Discard.binLimit root)
    | (Common.Remote _, _) -> Json.Null in
  let left, right = Globals.roots () in
  Json.Object ["root1", limit left; "root2", limit right]

let recon_item_to_json ~budget ~edits_budget index ri =
  let path1 = Path.toString ri.path1 in
  let path2 = Path.toString ri.path2 in
  let size_bytes = Uutil.Filesize.toInt64 (Common.riLength ri) in
  let file_type = Common.riFileType ri in
  let is_del = Common.isDeletion ri in
  (* [index] must not be left out for the first item. *)
  let item fields =
    match compact_object fields with
    | Json.Object fields -> Json.Object (("index", Json.int index) :: fields)
    | other -> other
  in
  let unless_same default s = Json.string (if s = default then "" else s) in
  match ri.replicas with
  | Problem msg ->
      item
        [
          ("path", Json.string path1);
          ("path2", unless_same path1 path2);
          ("kind", Json.string "problem");
          ("problem", Json.string msg);
          ("direction", Json.string "error");
          ("is_deletion", Json.bool is_del);
          ("size_bytes", Json.int64 size_bytes);
          ("file_type", Json.string file_type);
        ]
  | Different diff ->
      let conflict_reason =
        match diff.direction with Conflict r -> Some r | _ -> None
      in
      let forced = diff.direction <> diff.default_direction in
      let partial = diff.errors1 <> [] || diff.errors2 <> [] in
      let direction = direction_to_string diff.direction in
      let changes, changes_truncated = edits_to_json ~budget:edits_budget ri in
      let copies dir =
        if changes = [] then Json.Null
        else Json.int64 (Uutil.Filesize.toInt64
               (Common.riLength (Common.inDirection dir ri))) in
      item
        [
          ("path", Json.string path1);
          ("path2", unless_same path1 path2);
          ("direction", Json.string direction);
          ( "default_direction",
            unless_same direction (direction_to_string diff.default_direction) );
          ("conflict_reason", Json.opt Json.string conflict_reason);
          ("is_conflict", Json.bool (Common.isConflict diff.direction));
          ("is_deletion", Json.bool is_del);
          ("forced", Json.bool forced);
          ("partial", Json.bool partial);
          ("size_bytes", Json.int64 size_bytes);
          ("file_type", Json.string file_type);
          (* The directions in which this only renames on the other side *)
          ("renames", Json.Array (List.filter_map
             (fun (dir, from, target) ->
               if Common.isRename from target then Some (Json.string dir) else None)
             [("left_to_right", diff.rc1, diff.rc2);
              ("right_to_left", diff.rc2, diff.rc1)]));
          ("changes", Json.Array changes);
          ("changes_truncated", Json.int changes_truncated);
          ("bytes_to_right", copies Replica1ToReplica2);
          ("bytes_to_left", copies Replica2ToReplica1);
          ("entries", if changes = [] then Json.Null
                      else Json.int (Uicommon.Session.entry_count
                             (Common.inDirection Replica1ToReplica2 ri)));
          ("discards", if Discard.enabled () then discards_to_json ri else Json.Null);
          ("root1", replica_content_to_json ~budget ri.path1 diff.rc1 diff.errors1);
          ("root2", replica_content_to_json ~budget ri.path2 diff.rc2 diff.errors2);
        ]

let summary_to_json (s : Uicommon.Session.item_summary) =
  Json.Object
    [
      ("updates_to_do", Json.int s.updates_to_do);
      ("skipped", Json.int s.skipped);
      ("bytes_to_root1", Json.int64 (Uutil.Filesize.toInt64 s.bytes_to_root1));
      ("bytes_to_root2", Json.int64 (Uutil.Filesize.toInt64 s.bytes_to_root2));
      ("total_bytes", Json.int64 (Uutil.Filesize.toInt64 s.total_bytes));
    ]

let parse_extra_profile_metadata name =
  let filename = Prefs.profilePathname name in
  (* The GUI reconstructs prefs from this subset. Reject the entire profile
     if doing so would silently change the scope or direction of a sync. *)
  let roots = ref 0 and line_number = ref 0 in
  (* Why the GUI cannot open it, in file order after the final reversal. *)
  let problems = ref [] in
  let problem ?(line = !line_number) ?setting reason =
    problems := (reason, line, setting) :: !problems in
  (* Unison creates default.prf with just a comment. A profile with no
     roots can still contain real preferences, including GUI comments. *)
  let blank_default = ref (name = "default") in
  let extra_pairs = ref [] in
  let ignores = ref [] in
  let ignore_nots = ref [] in
  let confirm_big = ref true in
  let confirm_merge = ref false in
  let auto_pref = ref false in
  let sync_times = ref true in
  let ignore_archives = ref false in
  let open_each_file = ref false in
  let fast_check = ref true in
  let match_by_time = ref false in
  let time_shift = ref "" in
  let detect_moves = ref false in
  let recycle_bin = ref None in
  let recycle_folder = ref "" in
  let parallel_hash = ref "default" in
  let sync_mode = ref "two_way" in
  let min_size_val = ref 0L in
  let min_size_unit = ref "none" in
  let max_size_val = ref 0L in
  let max_size_unit = ref "none" in
  let time_span_kind = ref "none" in
  let time_span_days = ref 7 in
  let parse_size_spec setting rest val_ref unit_ref =
    let unsupported () = problem ~setting "value" in
    match String.split_on_char ' ' (String.trim rest) |> List.filter (fun s -> s <> "") with
    | [v; u] -> (
        match Int64.of_string_opt v, String.lowercase_ascii u with
        | Some n, (("none" | "bytes" | "kb" | "mb" | "gb") as unit) when n >= 0L ->
            val_ref := n;
            unit_ref := unit
        | _ -> unsupported ())
    | _ -> unsupported ()
  in
  (try
     if (System.lstat filename).Unix.LargeFile.st_kind <> Unix.S_REG then problem "file";
     let ic = System.open_in_bin filename in
     Fun.protect
       ~finally:(fun () -> close_in_noerr ic)
       (fun () ->
         try
           while true do
             let raw = input_line ic in
             incr line_number;
             let line = String.trim raw in
             if !blank_default && line <> "" &&
                (line.[0] <> '#' || Util.startswith line "# unison-gui-")
             then blank_default := false;
             let pair_prefix = "# unison-gui-pair =" in
             let mode_prefix = "# unison-gui-mode =" in
             let minsz_prefix = "# unison-gui-minsize =" in
             let maxsz_prefix = "# unison-gui-maxsize =" in
             let tspan_prefix = "# unison-gui-timespan =" in
             if Util.startswith line pair_prefix then begin
               let rest =
                 String.trim
                   (String.sub line (String.length pair_prefix)
                      (String.length line - String.length pair_prefix))
               in
               match String.index_opt rest '|' with
               | Some sep ->
                   let l = String.trim (String.sub rest 0 sep) in
                   let r =
                     String.trim
                       (String.sub rest (sep + 1) (String.length rest - sep - 1))
                   in
                   if l <> "" && r <> "" && not (String.contains r '|') then
                     extra_pairs := (l, r) :: !extra_pairs
                   else problem "pair"
               | None -> problem "pair"
             end else if Util.startswith line mode_prefix then begin
               let m =
                 String.lowercase_ascii
                   (String.trim
                      (String.sub line (String.length mode_prefix)
                         (String.length line - String.length mode_prefix)))
               in
               match m with
               | "two_way" | "mirror_left" | "mirror_right" | "update_left" | "update_right" ->
                   sync_mode := m
               | _ -> problem ~setting:"mode" "value"
             end else if Util.startswith line minsz_prefix then begin
               let rest =
                 String.sub line (String.length minsz_prefix)
                   (String.length line - String.length minsz_prefix)
               in
               parse_size_spec "minsize" rest min_size_val min_size_unit
             end else if Util.startswith line maxsz_prefix then begin
               let rest =
                 String.sub line (String.length maxsz_prefix)
                   (String.length line - String.length maxsz_prefix)
               in
               parse_size_spec "maxsize" rest max_size_val max_size_unit
             end else if Util.startswith line tspan_prefix then begin
               let rest =
                 String.trim
                   (String.sub line (String.length tspan_prefix)
                      (String.length line - String.length tspan_prefix))
               in
               match String.split_on_char ' ' rest |> List.filter (fun s -> s <> "") with
               | k :: tl -> (
                   match String.lowercase_ascii k with
                   | ("none" | "today" | "this_week" | "this_month" | "this_year" | "last_days") as kind ->
                       time_span_kind := kind;
                       (match tl with
                        | d :: _ -> (
                            match int_of_string_opt d with
                            | Some n when n > 0 -> time_span_days := n
                            | _ -> problem ~setting:"timespan" "value")
                        | [] -> ())
                   | _ -> problem ~setting:"timespan" "value")
               | [] -> problem ~setting:"timespan" "value"
             end else if Util.startswith line "# unison-gui-" then problem "line"
             else if line <> "" && not (Util.startswith line "#") then begin
               match String.index_opt line '=' with
               | Some eq ->
                   let k = String.lowercase_ascii (String.trim (String.sub line 0 eq)) in
                   let v =
                     String.trim
                       (String.sub line (eq + 1) (String.length line - eq - 1))
                   in
                   let boolean dest =
                     match bool_of_string_opt (String.lowercase_ascii v) with
                     | Some b -> dest := b
                     | None -> problem ~setting:k "value"
                   in
                   (match k with
                    | "root" when v <> "" -> incr roots
                    | "label" -> ()
                    | "ignore" when v <> "" -> ignores := v :: !ignores
                    | "ignorenot" when v <> "" -> ignore_nots := v :: !ignore_nots
                    | "confirmbigdel" -> boolean confirm_big
                    | "confirmmerge" -> boolean confirm_merge
                    | "auto" -> boolean auto_pref
                    | "times" -> boolean sync_times
                    | "ignorearchives" -> boolean ignore_archives
                    | "openeachfile" -> boolean open_each_file
                    | "fastcheck" when String.lowercase_ascii v = "default" -> fast_check := true
                    | "fastcheck" -> boolean fast_check
                    | "matchbytime" -> boolean match_by_time
                    | "moves-experimental" -> boolean detect_moves
                    | "recyclebin" ->
                        let on = ref false in
                        boolean on;
                        recycle_bin := Some !on
                    | "recyclefolder" -> recycle_folder := v
                    | "timeshift" ->
                        if Props.parseTimeShifts v = None then problem ~setting:k "value"
                        else time_shift := v
                    | "parallelhash" -> (
                        match String.lowercase_ascii v with
                        | ("default" | "true" | "false") as m -> parallel_hash := m
                        | _ -> problem ~setting:k "value")
                    | "root" | "ignore" | "ignorenot" -> problem ~setting:k "value"
                    | _ -> problem ~setting:k "setting")
               | None -> problem "line"
             end
           done
         with End_of_file -> ())
   with Sys_error _ | Unix.Unix_error _ -> problem ~line:0 "file");
  if not !blank_default then begin
    if !roots <> 2 then problem ~line:0 "roots";
    if List.length !extra_pairs >= 8 then problem ~line:0 "pairs"
  end;
  List.rev !problems,
  ( List.rev !extra_pairs,
    List.rev !ignores,
    List.rev !ignore_nots,
    !confirm_big,
    !confirm_merge,
    !auto_pref,
    !sync_times,
    !ignore_archives,
    !open_each_file,
    (if not !fast_check then "content"
     else if !match_by_time then "time_size" else "automatic"),
    !time_shift,
    !detect_moves,
    !recycle_bin,
    !recycle_folder,
    !parallel_hash,
    !sync_mode,
    !min_size_val,
    !min_size_unit,
    !max_size_val,
    !max_size_unit,
    !time_span_kind,
    !time_span_days )

let profile_info_to_json (name, (info : Uicommon.profileInfo)) =
  let problems, ( extra_pairs,
        ignores,
        ignore_nots,
        confirm_big,
        confirm_merge,
        auto_pref,
        sync_times,
        ignore_archives,
        open_each_file,
        compare_by,
        time_shift,
        detect_moves,
        recycle_bin,
        recycle_folder,
        parallel_hash,
        sync_mode,
        min_size_val,
        min_size_unit,
        max_size_val,
        max_size_unit,
        time_span_kind,
        time_span_days ) =
    parse_extra_profile_metadata name
  in
  let primary_pair =
    match info.roots with
    | r1 :: r2 :: _ -> [(r1, r2)]
    | _ -> []
  in
  let all_pairs = primary_pair @ extra_pairs in
  let pairs_json =
    List.map
      (fun (l, r) ->
        Json.Object [("left", Json.string l); ("right", Json.string r)])
      all_pairs
  in
  Json.Object
    [
      ("name", Json.string name);
      ("gui_compatible", Json.bool (problems = []));
      ("gui_problems", Json.Array (List.map (fun (reason, line, setting) ->
        Json.Object
          [
            ("reason", Json.string reason);
            ("line", if line > 0 then Json.int line else Json.Null);
            ("setting", Json.opt Json.string setting);
          ]) problems));
      ("label", Json.opt Json.string info.label);
      ("key", Json.opt Json.string info.key);
      ("roots", Json.Array (List.map Json.string info.roots));
      ("pairs", Json.Array pairs_json);
      ("ignore", Json.Array (List.map Json.string ignores));
      ("ignorenot", Json.Array (List.map Json.string ignore_nots));
      ("confirm_big_deletes", Json.bool confirm_big);
      ("confirm_merge", Json.bool confirm_merge);
      ("auto", Json.bool auto_pref);
      ("sync_times", Json.bool sync_times);
      ("ignore_archives", Json.bool ignore_archives);
      ("open_each_file", Json.bool open_each_file);
      ("compare_by", Json.string compare_by);
      ("time_shift", Json.string time_shift);
      ("detect_moves", Json.bool detect_moves);
      ("recycle_bin", Json.opt Json.bool recycle_bin);
      ("recycle_folder", Json.string recycle_folder);
      ("parallel_hash", Json.string parallel_hash);
      ("sync_mode", Json.string sync_mode);
      ("min_size_value", Json.int64 min_size_val);
      ("min_size_unit", Json.string min_size_unit);
      ("max_size_value", Json.int64 max_size_val);
      ("max_size_unit", Json.string max_size_unit);
      ("time_span_kind", Json.string time_span_kind);
      ("time_span_days", Json.int time_span_days);
    ]

(* ---------------- Validation helpers ---------------- *)

let is_safe_profile_name name =
  let len = String.length name in
  if len = 0 || len > 128 then false
  else if name = "." || name = ".." then false
  else
    let ok = ref true in
    for i = 0 to len - 1 do
      match name.[i] with
      | '/' | '\\' | ':' | '*' | '?' | '"' | '<' | '>' | '|' -> ok := false
      | c when Char.code c < 0x20 -> ok := false
      | _ -> ()
    done;
    !ok && not (Util.startswith name ".#")

let contains_newline s =
  String.contains s '\n' || String.contains s '\r'

(* ---------------- Session State ---------------- *)

type scan_file_filter = {
  min_size : int64 option;
  max_size : int64 option;
  min_mtime : float option;
}

type session_state =
  | Idle
  | Open of { profile : string option; ctx : Context.t }
  | Scanned of {
      profile : string option;
      ctx : Context.t;
      mutable items : Common.reconItem array;
      filter : scan_file_filter;
      dangerous_paths : Path.t list;
    }

let state_name = function
  | Idle -> "idle"
  | Open _ -> "open"
  | Scanned _ -> "scanned"

let state_context = function
  | Idle -> None
  | Open { ctx; _ } -> Some ctx
  | Scanned { ctx; _ } -> Some ctx

let current_state : session_state ref = ref Idle

let with_active_context f =
  match state_context !current_state with
  | Some ctx -> Context.with_context ctx f
  | None -> f ()

let close_active_session () =
  match state_context !current_state with
  | Some ctx ->
      Context.with_context ctx (fun () ->
        (try Uicommon.Session.close_session () with _ -> ());
        Context.reset ctx);
      current_state := Idle
  | None ->
      current_state := Idle
(* Only inactive scans live in this table. The active scan is owned by
   current_state so scan, direction edits and sync share the same items. *)
let parked = Hashtbl.create 8
let active_slot = ref None

let leave_active () =
  (match !active_slot, !current_state with
   | Some slot, (Scanned _ as scan) ->
       Hashtbl.replace parked slot scan;
       current_state := Idle
   | _ -> close_active_session ());
  active_slot := None

let close_sessions () =
  close_active_session ();
  Hashtbl.iter (fun _ scan ->
    current_state := scan;
    close_active_session ()) parked;
  Hashtbl.clear parked;
  active_slot := None

let next_prompt_id = ref 1

let alloc_prompt_id () =
  let id = !next_prompt_id in
  incr next_prompt_id;
  id

(* ---------------- Parameter extraction ---------------- *)

exception Rpc_error of string * string

let rpc_err code msg = raise (Rpc_error (code, msg))

let req_string params key =
  match Json.member key params |> Option.map Json.as_string with
  | Some (Some s) -> s
  | _ -> rpc_err "invalid_params" ("Missing or invalid string parameter: " ^ key)

let opt_string params key =
  match Json.member key params with
  | None | Some Json.Null -> None
  | Some v -> (
      match Json.as_string v with
      | Some s -> Some s
      | None -> rpc_err "invalid_params" ("Expected string for parameter: " ^ key))

let opt_bool params key default =
  match Json.member key params with
  | None | Some Json.Null -> default
  | Some v -> (
      match Json.as_bool v with
      | Some b -> b
      | None -> rpc_err "invalid_params" ("Expected boolean for parameter: " ^ key))

let opt_int64 params key =
  match Json.member key params with
  | None | Some Json.Null -> None
  | Some v -> (
      match Json.as_int64 v with
      | Some n -> Some n
      | None -> rpc_err "invalid_params" ("Expected integer for parameter: " ^ key))

let opt_float params key =
  match Json.member key params with
  | None | Some Json.Null -> None
  | Some (Json.Float f) -> Some f
  | Some (Json.Int n) -> Some (Int64.to_float n)
  | Some _ -> rpc_err "invalid_params" ("Expected number for parameter: " ^ key)

let req_int params key =
  match Json.member key params |> Option.map Json.as_int with
  | Some (Some n) -> n
  | _ -> rpc_err "invalid_params" ("Missing or invalid integer parameter: " ^ key)

let req_int_list params key =
  match Json.member key params |> Option.map Json.as_list with
  | Some (Some lst) ->
      List.map
        (fun v ->
          match Json.as_int v with
          | Some n -> n
          | None ->
              rpc_err "invalid_params"
                ("Expected integer array for parameter: " ^ key))
        lst
  | _ -> rpc_err "invalid_params" ("Missing or invalid array parameter: " ^ key)

let opt_string_list params key =
  match Json.member key params with
  | None | Some Json.Null -> None
  | Some v -> (
      match Json.as_list v with
      | None ->
          rpc_err "invalid_params" ("Expected string array for parameter: " ^ key)
      | Some lst ->
          Some
            (List.map
               (fun x ->
                 match Json.as_string x with
                 | Some s -> s
                 | None ->
                     rpc_err "invalid_params"
                       ("Expected string element in parameter: " ^ key))
               lst))

(* ---------------- Request parsing ---------------- *)

let parse_request line =
  let json =
    try Json.of_string line
    with Json.Parse_error msg -> raise (Rpc_error ("parse_error", msg))
  in
  let id =
    match Json.member "id" json with
    | Some ((Json.Int _ | Json.String _) as id) -> id
    | _ -> raise (Rpc_error ("invalid_request", "Missing integer or string 'id'"))
  in
  let method_name =
    match Json.member "method" json |> Option.map Json.as_string with
    | Some (Some m) -> m
    | _ -> raise (Rpc_error ("invalid_request", "Missing string 'method'"))
  in
  let params =
    match Json.member "params" json with
    | None | Some Json.Null -> Json.Object []
    | Some (Json.Object _ as obj) -> obj
    | Some _ -> raise (Rpc_error ("invalid_params", "'params' must be an object"))
  in
  (id, method_name, params)

(* ---------------- Interactive prompt & abort polling ---------------- *)

(* Set by "pause" and cleared by "resume" while Sync runs. *)
let pause_requested = ref false

let handle_pause id method_name =
  pause_requested := (method_name = "pause");
  send_result id (Json.Object [("paused", Json.bool !pause_requested)])

let poll_abort_during_op op_name () =
  let rec drain () =
    match try_read_line_nonblocking () with
    | None -> ()
    | Some line ->
        let trimmed = String.trim line in
        if trimmed <> "" then begin
          match parse_request trimmed with
          | id, "abort", _ ->
              Abort.all ();
              send_result id (Json.Object [("aborted", Json.bool true)])
          | id, (("pause" | "resume") as m), _ when op_name = "sync" ->
              handle_pause id m
          | id, method_name, _ ->
              send_error id "busy"
                ("Cannot handle '" ^ method_name ^ "' while " ^ op_name ^ " is in progress")
          | exception Rpc_error (code, msg) ->
              send_error Json.Null code msg
        end;
        drain ()
  in
  drain ()

let poll_abort_during_sync () = poll_abort_during_op "sync" ()

(* Requests can arrive while a system call is outstanding, when only the flag
   may be set. Wait here instead: between chunks of a staged copy or between
   actions, with no I/O in flight. The checks before a file is installed run
   after its copy, so they still see changes made during the pause. *)
let wait_while_paused () =
  if !pause_requested && not (Abort.isAll ()) then begin
    emit_event "sync_paused" (Json.Object [("paused", Json.bool true)]);
    let rec loop () =
      if !pause_requested && not (Abort.isAll ()) then
        match read_line_blocking () with
        | None -> Abort.all ()
        | Some line ->
            begin match parse_request (String.trim line) with
            | id, "abort", _ ->
                Abort.all ();
                send_result id (Json.Object [("aborted", Json.bool true)])
            | id, (("pause" | "resume") as m), _ -> handle_pause id m
            | id, method_name, _ ->
                send_error id "busy"
                  ("Cannot handle '" ^ method_name ^ "' while sync is paused")
            | exception Rpc_error (code, msg) -> send_error Json.Null code msg
            end;
            loop ()
    in
    loop ();
    emit_event "sync_paused" (Json.Object [("paused", Json.bool false)])
  end

let poll_comparison operation () =
  poll_abort_during_op operation ();
  Abort.checkAll ()

let wait_for_prompt_reply prompt_id =
  let rec loop () =
    match read_line_blocking () with
    | None ->
        Abort.all ();
        false
    | Some line -> (
        let trimmed = String.trim line in
        if trimmed = "" then loop ()
        else
          match parse_request trimmed with
          | id, "prompt_reply", params -> (
              try
                let pid = req_int params "prompt_id" in
                let accept = opt_bool params "accept" false in
                if pid <> prompt_id then begin
                  send_error id "invalid_params"
                    (Printf.sprintf "Expected prompt_id %d, got %d" prompt_id pid);
                  loop ()
                end else begin
                  send_result id (Json.Object [("accepted", Json.bool accept)]);
                  accept
                end
              with Rpc_error (code, msg) ->
                send_error id code msg;
                loop ())
          | id, "abort", _ ->
              Abort.all ();
              send_result id (Json.Object [("aborted", Json.bool true)]);
              false
          | id, method_name, _ ->
              send_error id "busy"
                ("Waiting for prompt_reply to prompt_id "
                 ^ string_of_int prompt_id
                 ^ "; rejected '" ^ method_name ^ "'");
              loop ()
          | exception Rpc_error (code, msg) ->
              send_error Json.Null code msg;
              loop ())
  in
  loop ()

(* ---------------- Command Handlers ---------------- *)

(* With [only], ascending indices, just those items. The budgets then go at
   least as far for each of them as in the whole list. *)
let items_and_summary_json ?only items_arr =
  let item = recon_item_to_json ~budget:(ref 5000) ~edits_budget:(ref 5000) in
  let items_json = match only with
    | None -> Json.encoded_array item items_arr
    | Some indices ->
        Json.encoded_array (fun _ i -> item i items_arr.(i)) (Array.of_list indices) in
  let summary = Uicommon.Session.summarize (Array.to_list items_arr) in
  (items_json, summary_to_json summary)

let handle_ping () =
  Json.Object
    [
      ("protocol_version", Json.int protocol_version);
      ("unison_version", Json.string Uutil.myVersion);
      ("unison_dir", Json.string Util.unisonDir);
      ("state", Json.string (state_name !current_state));
    ]

let handle_list_profiles () =
  Uicommon.scanProfiles ();
  let sorted =
    List.sort (fun (a, _) (b, _) -> String.compare a b)
      !Uicommon.profilesAndRoots
  in
  Json.Object
    [("profiles", Json.Array (List.map profile_info_to_json sorted))]

(* Recheck on disk even for automatic saves. A listing can predate manual
   edits. Keep the old file intact until the replacement is flushed. *)
let write_profile name overwrite write =
  Os.createUnisonDir ();
  let filename = Prefs.profilePathname name in
  if filename <> Util.fileInUnisonDir (name ^ ".prf") then
    rpc_err "invalid_params" "Name conflicts with an existing file in the Unison directory";
  let check_existing () =
    match System.lstat filename with
    | exception Unix.Unix_error (Unix.ENOENT, _, _) -> ()
    | st ->
        if st.Unix.LargeFile.st_kind <> Unix.S_REG
           || fst (parse_extra_profile_metadata name) <> [] then
          rpc_err "invalid_params"
            ("Cannot replace CLI-only profile '" ^ name ^ "'. Save under a different name.");
        if not overwrite then
          rpc_err "profile_exists" ("Profile already exists: " ^ name)
  in
  check_existing ();
  let temp, ch = Filename.open_temp_file ~temp_dir:Util.unisonDir
    ~mode:[Open_binary] ~perms:0o600 ".#profile-" ".tmp" in
  try
    write ch;
    flush ch;
    System.fsync_out_channel ch;
    close_out ch;
    check_existing ();
    System.rename temp filename;
    System.fsync_dir Util.unisonDir
  with e ->
    close_out_noerr ch;
    (try System.unlink temp with Unix.Unix_error _ -> ());
    raise e

let handle_create_profile params =
  let name = req_string params "name" in
  let root1 = req_string params "root1" in
  let root2 = req_string params "root2" in
  let label = opt_string params "label" in
  let overwrite = opt_bool params "overwrite" false in
  if not (is_safe_profile_name name) then
    rpc_err "invalid_params" ("Invalid profile name: " ^ name);
  if root1 = "" || root2 = "" || contains_newline root1 || contains_newline root2
  then
    rpc_err "invalid_params" "Roots must be non-empty single-line paths/URIs";
  (match label with
   | Some l when contains_newline l ->
       rpc_err "invalid_params" "Label must be a single line"
   | _ -> ());
  write_profile name overwrite (fun ch ->
      output_string ch "# Unison preferences file\n";
      (match label with
       | Some l when String.trim l <> "" ->
           Printf.fprintf ch "label = %s\n" l
       | _ -> ());
      Printf.fprintf ch "root = %s\n" root1;
      Printf.fprintf ch "root = %s\n" root2);
  Json.Object
    [
      ("name", Json.string name);
      ("gui_compatible", Json.bool true);
      ("label", Json.opt Json.string label);
      ("key", Json.Null);
      ("roots", Json.Array [Json.string root1; Json.string root2]);
    ]

let handle_save_profile params =
  let name = req_string params "name" in
  let label = opt_string params "label" in
  let overwrite = opt_bool params "overwrite" true in
  if not (is_safe_profile_name name) then
    rpc_err "invalid_params" ("Invalid profile name: " ^ name);
  (match label with
   | Some l when contains_newline l ->
       rpc_err "invalid_params" "Label must be a single line"
   | _ -> ());
  let pairs =
    match Json.member "pairs" params |> Option.map Json.as_list with
    | Some (Some lst) when lst <> [] ->
        List.map
          (fun p ->
            let l = req_string p "left" in
            let r = req_string p "right" in
            if l = "" || r = "" || contains_newline l || contains_newline r then
              rpc_err "invalid_params" "Folder pair paths must be non-empty single lines";
            (l, r))
          lst
    | _ ->
        let r1 = req_string params "root1" in
        let r2 = req_string params "root2" in
        if r1 = "" || r2 = "" || contains_newline r1 || contains_newline r2 then
          rpc_err "invalid_params" "Roots must be non-empty single-line paths/URIs";
        [(r1, r2)]
  in
  let ignores = Option.value ~default:[] (opt_string_list params "ignore") in
  List.iter
    (fun pat ->
      if contains_newline pat then
        rpc_err "invalid_params" "Ignore pattern must be a single line")
    ignores;
  let ignore_nots = Option.value ~default:[] (opt_string_list params "ignorenot") in
  List.iter
    (fun pat ->
      if contains_newline pat then
        rpc_err "invalid_params" "Include pattern must be a single line")
    ignore_nots;
  let confirm_big = opt_bool params "confirm_big_deletes" true in
  let confirm_merge = opt_bool params "confirm_merge" false in
  let auto_pref = opt_bool params "auto" false in
  let sync_times = opt_bool params "sync_times" true in
  let ignore_archives = opt_bool params "ignore_archives" false in
  let open_each_file = opt_bool params "open_each_file" false in
  let compare_by =
    match opt_string params "compare_by" with
    | Some (("automatic" | "time_size" | "content") as m) -> m
    | None -> "automatic"
    | Some m -> rpc_err "invalid_params" ("Unknown comparison method: " ^ m)
  in
  let time_shift =
    String.trim (Option.value ~default:"" (opt_string params "time_shift")) in
  if contains_newline time_shift || Props.parseTimeShifts time_shift = None then
    rpc_err "invalid_params" ("Invalid time shift: " ^ time_shift);
  let detect_moves = opt_bool params "detect_moves" false in
  let recycle_bin = match Json.member "recycle_bin" params with
    | Some (Json.Bool b) -> Some b
    | None | Some Json.Null -> None
    | Some _ -> rpc_err "invalid_params" "recycle_bin must be true or false"
  in
  let recycle_folder =
    String.trim (Option.value ~default:"" (opt_string params "recycle_folder")) in
  if contains_newline recycle_folder then
    rpc_err "invalid_params" "recycle_folder must be a single line";
  let parallel_hash =
    match opt_string params "parallel_hash" with
    | Some (("default" | "true" | "false") as m) -> m
    | _ -> "default"
  in
  let sync_mode =
    match opt_string params "sync_mode" with
    | Some (("two_way" | "mirror_left" | "mirror_right" | "update_left" | "update_right") as m) -> m
    | _ -> "two_way"
  in
  let min_size_val = Option.value ~default:0L (opt_int64 params "min_size_value") in
  let min_size_unit =
    match opt_string params "min_size_unit" with
    | Some (("none" | "bytes" | "kb" | "mb" | "gb") as u) -> u
    | _ -> "none"
  in
  let max_size_val = Option.value ~default:0L (opt_int64 params "max_size_value") in
  let max_size_unit =
    match opt_string params "max_size_unit" with
    | Some (("none" | "bytes" | "kb" | "mb" | "gb") as u) -> u
    | _ -> "none"
  in
  let time_span_kind =
    match opt_string params "time_span_kind" with
    | Some (("none" | "today" | "this_week" | "this_month" | "this_year" | "last_days") as k) -> k
    | _ -> "none"
  in
  let time_span_days =
    match opt_int64 params "time_span_days" with
    | Some n when n > 0L -> Int64.to_int n
    | _ -> 7
  in
  let primary_l, primary_r = List.hd pairs in
  let extra_pairs = List.tl pairs in
  if List.length pairs > 8 then rpc_err "invalid_params" "At most eight folder pairs are supported";
  if List.exists (fun (l, r) -> String.contains l '|' || String.contains r '|') extra_pairs then
    rpc_err "invalid_params" "Additional folder pair paths cannot contain '|'";
  write_profile name overwrite (fun ch ->
      output_string ch "# Unison preferences file\n";
      (match label with
       | Some l when String.trim l <> "" -> Printf.fprintf ch "label = %s\n" l
       | _ -> ());
      Printf.fprintf ch "root = %s\n" primary_l;
      Printf.fprintf ch "root = %s\n" primary_r;
      List.iter
        (fun (l, r) -> Printf.fprintf ch "# unison-gui-pair = %s | %s\n" l r)
        extra_pairs;
      if sync_mode <> "two_way" then
        Printf.fprintf ch "# unison-gui-mode = %s\n" sync_mode;
      if min_size_unit <> "none" then
        Printf.fprintf ch "# unison-gui-minsize = %Ld %s\n" min_size_val min_size_unit;
      if max_size_unit <> "none" then
        Printf.fprintf ch "# unison-gui-maxsize = %Ld %s\n" max_size_val max_size_unit;
      if time_span_kind <> "none" then
        Printf.fprintf ch "# unison-gui-timespan = %s %d\n" time_span_kind time_span_days;
      List.iter
        (fun pat ->
          if String.trim pat <> "" then Printf.fprintf ch "ignore = %s\n" pat)
        ignores;
      List.iter
        (fun pat ->
          if String.trim pat <> "" then Printf.fprintf ch "ignorenot = %s\n" pat)
        ignore_nots;
      if not confirm_big then output_string ch "confirmbigdel = false\n";
      if confirm_merge then output_string ch "confirmmerge = true\n";
      if auto_pref then output_string ch "auto = true\n";
      Printf.fprintf ch "times = %b\n" sync_times;
      if ignore_archives then output_string ch "ignorearchives = true\n";
      if open_each_file then output_string ch "openeachfile = true\n";
      if compare_by = "content" then output_string ch "fastcheck = false\n";
      if compare_by = "time_size" then output_string ch "matchbytime = true\n";
      if detect_moves then output_string ch "moves-experimental = true\n";
      Option.iter (Printf.fprintf ch "recyclebin = %b\n") recycle_bin;
      if recycle_folder <> "" then
        Printf.fprintf ch "recyclefolder = %s\n" recycle_folder;
      if time_shift <> "" then Printf.fprintf ch "timeshift = %s\n" time_shift;
      if parallel_hash <> "default" then Printf.fprintf ch "parallelhash = %s\n" parallel_hash);
  let pairs_json =
    List.map
      (fun (l, r) ->
        Json.Object [("left", Json.string l); ("right", Json.string r)])
      pairs
  in
  Json.Object
    [
      ("name", Json.string name);
      ("gui_compatible", Json.bool true);
      ("label", Json.opt Json.string label);
      ("key", Json.Null);
      ("roots", Json.Array [Json.string primary_l; Json.string primary_r]);
      ("pairs", Json.Array pairs_json);
      ("ignore", Json.Array (List.map Json.string ignores));
      ("ignorenot", Json.Array (List.map Json.string ignore_nots));
      ("confirm_big_deletes", Json.bool confirm_big);
      ("confirm_merge", Json.bool confirm_merge);
      ("auto", Json.bool auto_pref);
      ("sync_times", Json.bool sync_times);
      ("ignore_archives", Json.bool ignore_archives);
      ("open_each_file", Json.bool open_each_file);
      ("compare_by", Json.string compare_by);
      ("time_shift", Json.string time_shift);
      ("detect_moves", Json.bool detect_moves);
      ("recycle_bin", Json.opt Json.bool recycle_bin);
      ("recycle_folder", Json.string recycle_folder);
      ("parallel_hash", Json.string parallel_hash);
      ("sync_mode", Json.string sync_mode);
      ("min_size_value", Json.int64 min_size_val);
      ("min_size_unit", Json.string min_size_unit);
      ("max_size_value", Json.int64 max_size_val);
      ("max_size_unit", Json.string max_size_unit);
      ("time_span_kind", Json.string time_span_kind);
      ("time_span_days", Json.int time_span_days);
    ]

let handle_delete_profile params =
  let name = req_string params "name" in
  if not (is_safe_profile_name name) then
    rpc_err "invalid_params" ("Invalid profile name: " ^ name);
  (match !current_state with
   | Open { profile = Some p; _ } | Scanned { profile = Some p; _ } when p = name ->
       rpc_err "invalid_state" "Cannot delete the currently open profile"
   | _ -> ());
  let filename = Prefs.profilePathname name in
  if not (System.file_exists filename) then
    rpc_err "not_found" ("Profile does not exist: " ^ name);
  System.unlink filename;
  Json.Object [("deleted", Json.bool true)]

let current_roots_json profile =
  let r1, r2 = Globals.roots () in
  let l1, l2 = Uicommon.roots2niceStrings 32 (r1, r2) in
  let is_remote =
    match (r1, r2) with
    | (Remote _, _), _ | _, (Remote _, _) -> true
    | _ -> false
  in
  Json.Object
    [
      ("profile", Json.opt Json.string profile);
      ("root1", Json.string (Common.root2string r1));
      ("root2", Json.string (Common.root2string r2));
      ("root1_label", Json.string l1);
      ("root2_label", Json.string l2);
      ("is_remote", Json.bool is_remote);
    ]

let handle_open_profile params =
  let displayWaitMessage () =
    emit_event "status" (Json.Object [("message", Json.string (Uicommon.contactingServerMsg ()))])
  in
  let slot = match opt_int64 params "session" with
    | None -> None
    | Some n when n >= 0L && n < 8L -> Some (Int64.to_int n)
    | _ -> rpc_err "invalid_params" "session must be between 0 and 7"
  in
  if opt_bool params "keep_sessions" false then begin
    match slot with
    | Some n when slot <> !active_slot && not (Hashtbl.mem parked n) -> leave_active ()
    | _ -> rpc_err "invalid_params" "Expected an unused session slot"
  end else close_sessions ();
  let ctx = Context.create () in
  active_slot := slot;
  current_state := Open { profile = None; ctx };
  try
    Context.with_context ctx (fun () ->
      match opt_string params "name" with
      | Some name ->
          if not (is_safe_profile_name name) then
            rpc_err "invalid_params" ("Invalid profile name: " ^ name);
          let filename = Prefs.profilePathname name in
          if not (System.file_exists filename) then
            rpc_err "not_found" ("Profile does not exist: " ^ name);
          Uicommon.Session.open_profile ~displayWaitMessage name;
          current_state := Open { profile = Some name; ctx };
          current_roots_json (Some name)
      | None ->
          let root1 = req_string params "root1" in
          let root2 = req_string params "root2" in
          let prefs = Option.value ~default:[] (opt_string_list params "prefs") in
          Uicommon.Session.open_roots ~displayWaitMessage ~prefs root1 root2;
          current_state := Open { profile = None; ctx };
          current_roots_json None)
  with exn ->
    close_active_session ();
    active_slot := None;
    raise exn

let handle_select_session params =
  let slot = req_int params "session" in
  if !active_slot <> Some slot then begin
    let scan = match Hashtbl.find_opt parked slot with
      | Some scan -> scan
      | None -> rpc_err "invalid_state" "No retained scan for this session"
    in
    leave_active ();
    Hashtbl.remove parked slot;
    current_state := scan;
    active_slot := Some slot
  end;
  match !current_state with
  | Scanned _ -> Json.Object []
  | _ -> rpc_err "invalid_state" "Session has no active scan"

let handle_close_profile () =
  close_sessions ();
  Json.Object [("closed", Json.bool true)]

let empty_scan_filter = { min_size = None; max_size = None; min_mtime = None }

let filter_is_active f =
  f.min_size <> None || f.max_size <> None || f.min_mtime <> None

let desc_matches_filter f desc =
  let sz = Uutil.Filesize.toInt64 (Props.length desc) in
  let ok_min = match f.min_size with None -> true | Some mn -> sz >= mn in
  let ok_max = match f.max_size with None -> true | Some mx -> sz <= mx in
  let ok_time =
    match f.min_mtime with
    | None -> true
    | Some mt ->
        let t = Props.time desc in
        t > 0.0 && Float.is_finite t && t >= mt
  in
  ok_min && ok_max && ok_time

let rec filter_ui_by_attrs f = function
  | Updates (Dir (desc, kids, perm, emptied), prev) ->
      let kids' =
        List.filter_map
          (fun (nm, child_ui) ->
            match child_ui with
            | Updates (File (fdesc, _), _) ->
                if desc_matches_filter f fdesc then Some (nm, child_ui) else None
            | Updates (Dir _, _) -> Some (nm, filter_ui_by_attrs f child_ui)
            | _ -> Some (nm, child_ui))
          kids
      in
      Updates (Dir (desc, kids', perm, emptied), prev)
  | other -> other

let filter_rc_by_attrs f path rc =
  let ui' = filter_ui_by_attrs f rc.ui in
  if ui' == rc.ui then rc
  else { rc with ui = ui'; size = Update.updateSize path ui' }

(* Changes in a renamed folder that are left out stay different, and the next
   Compare finds them at the new path. *)
let map_edits f diff =
  match diff.edits with
  | None -> diff
  | Some e -> { diff with edits = Some { e with inside = f e.inside } }

let rec apply_scan_filter_to_items f items =
  if not (filter_is_active f) then items
  else
    List.filter_map
      (fun ri ->
        match ri.replicas with
        | Problem _ -> Some ri
        | Different diff ->
            let has_dir = diff.rc1.typ = `DIRECTORY || diff.rc2.typ = `DIRECTORY in
            let has_file = diff.rc1.typ = `FILE || diff.rc2.typ = `FILE in
            if has_file && not has_dir then
              let ok1 = diff.rc1.typ = `FILE && desc_matches_filter f diff.rc1.desc in
              let ok2 = diff.rc2.typ = `FILE && desc_matches_filter f diff.rc2.desc in
              if ok1 || ok2 then Some ri else None
            else if has_dir then
              let rc1' = filter_rc_by_attrs f ri.path1 diff.rc1 in
              let rc2' = filter_rc_by_attrs f ri.path2 diff.rc2 in
              let diff = map_edits (apply_scan_filter_to_items f) diff in
              Some { ri with replicas = Different { diff with rc1 = rc1'; rc2 = rc2' } }
            else Some ri)
      items

let collect_equal_items flt items_arr =
  let diff_paths = Hashtbl.create (max 16 (Array.length items_arr * 2)) in
  Array.iter
    (fun ri ->
      Hashtbl.replace diff_paths (Path.toString ri.path1) ();
      Hashtbl.replace diff_paths (Path.toString ri.path2) ())
    items_arr;
  let equal_count = ref 0 in
  let equal_bytes = ref 0L in
  let budget = ref 5000 in
  let acc = ref [] in
  let rec walk prefix cmap =
    (* Update.NameMap is Map.Make(Name), already ordered by Name.compare. *)
    Update.NameMap.iter
      (fun nm sub ->
        let name_str = Name.toString nm in
        let full = if prefix = "" then name_str else prefix ^ "/" ^ name_str in
        let full_path = Path.fromString full in
        if not (Hashtbl.mem diff_paths full) && not (Globals.shouldIgnore full_path) then
          match sub with
          | Update.ArchiveFile (desc, _, _, _) ->
              if desc_matches_filter flt desc then begin
                let sz = Uutil.Filesize.toInt64 (Props.length desc) in
                incr equal_count;
                equal_bytes := Int64.add !equal_bytes sz;
                if !budget > 0 then begin
                  decr budget;
                  acc :=
                    Json.Object
                      [
                        ("path", Json.string full);
                        ("type", Json.string "file");
                        ("size_bytes", Json.int64 sz);
                        ("mtime", mtime_json desc);
                      ]
                    :: !acc
                end
              end
          | Update.ArchiveSymlink _ ->
              incr equal_count;
              if !budget > 0 then begin
                decr budget;
                acc :=
                  Json.Object
                    [
                      ("path", Json.string full);
                      ("type", Json.string "symlink");
                      ("size_bytes", Json.int64 0L);
                      ("mtime", Json.Null);
                    ]
                  :: !acc
              end
          | Update.ArchiveDir (_, submap) ->
              walk full submap
          | Update.NoArchive -> ())
      cmap
  in
  (try
     match Update.getSubArchiveLocal Path.empty with
     | Update.ArchiveDir (_, cmap) -> walk "" cmap
     | _ -> ()
   with _ -> ());
  (Json.Array (List.rev !acc), !equal_count, !equal_bytes)

let equal_items_json items_arr = collect_equal_items empty_scan_filter items_arr

let handle_scan params =
  let profile, ctx =
    match !current_state with
    | Idle -> rpc_err "invalid_state" "No profile or roots open; call open_profile first"
    | Open { profile; ctx } -> (profile, ctx)
    | Scanned { profile; ctx; _ } ->
        Uicommon.Session.unlock_archives ();
        current_state := Open { profile; ctx };
        (profile, ctx)
  in
  let pathsOpt =
    match opt_string_list params "paths" with
    | None | Some [] -> None
    | Some ps -> Some (List.map Path.fromString ps, [])
  in
  let scan_flt =
    {
      min_size = opt_int64 params "min_size_bytes";
      max_size = opt_int64 params "max_size_bytes";
      min_mtime = opt_float params "min_mtime";
    }
  in
  let root = ref "" in
  let report phase path =
    poll_abort_during_op "scan" ();
    Abort.checkAll ();
    let examined = if phase = "loading" then 0 else Update.entriesExamined () in
    emit_event "scan_progress"
      (Json.Object [("path", Json.string path);
                    ("root", Json.string (if phase = "scanning" then !root else ""));
                    ("phase", Json.string phase);
                    ("examined", Json.int examined)])
  in
  let on_phase = function
    | `Loading -> report "loading" ""
    | `Scanning dir -> root := Fspath.toString dir; report "scanning" ""
    | `Reconciling -> report "reconciling" ""
    | `Saving -> report "saving" ""
  in
  (* Update already throttles path reports. Always send phase changes. *)
  let on_status = report "scanning" in
  let displayWaitMessage () =
    emit_event "status"
      (Json.Object [("message", Json.string (Uicommon.contactingServerMsg ()))])
  in
  Abort.reset ();
  let scan_outcome =
    try
      let result = System.with_read_poll (poll_comparison "scan") (fun () ->
          Uicommon.Session.scan ~pathsOpt ~on_status ~on_phase ~displayWaitMessage ()) in
      report "preparing" "";
      Ok result
    with
    | e when Abort.testException e ->
        (try Uicommon.Session.unlock_archives () with _ -> ());
        current_state := Open { profile; ctx };
        Error `Aborted
    | e ->
        (try Uicommon.Session.unlock_archives () with _ -> ());
        raise e
  in
  match scan_outcome with
  | Error `Aborted ->
      Json.Object
        [
          ("aborted", Json.bool true);
          ("items", Json.Array []);
          ("summary", summary_to_json (Uicommon.Session.summarize []));
          ("any_equal_updates", Json.bool false);
          ("dangerous_paths", Json.Array []);
          ("found_archives", Json.bool false);
          ("equal_items", Json.Array []);
          ("equal_count", Json.int 0);
          ("equal_bytes", Json.int64 0L);
        ]
  | Ok res ->
      let filtered_items = apply_scan_filter_to_items scan_flt res.items in
      let items_arr = Array.of_list filtered_items in
      let equal_json, equal_count, equal_bytes = collect_equal_items scan_flt items_arr in
      if Array.length items_arr = 0 then begin
        Uicommon.Session.unlock_archives ();
        current_state := Open { profile; ctx }
      end else
        current_state :=
          Scanned
            {
              profile;
              ctx;
              items = items_arr;
              filter = scan_flt;
              dangerous_paths = res.dangerous_paths;
            };
      let items_json, summary_json = items_and_summary_json items_arr in
      Json.Object
        [
          ("aborted", Json.bool false);
          ("items", items_json);
          ("summary", summary_json);
          ("any_equal_updates", Json.bool res.any_equal_updates);
          ( "dangerous_paths",
            Json.Array (List.map (fun p -> Json.string (Path.toString p)) res.dangerous_paths) );
          ("found_archives", Json.bool res.found_archives);
          ("recycle_bins", recycle_bins_to_json ());
          ("equal_items", equal_json);
          ("equal_count", Json.int equal_count);
          ("equal_bytes", Json.int64 equal_bytes);
        ]

let parse_direction = function
  | "left_to_right" -> Uicommon.Session.DirLeftToRight
  | "right_to_left" -> Uicommon.Session.DirRightToLeft
  | "merge" -> Uicommon.Session.DirMerge
  | "skip" -> Uicommon.Session.DirSkip
  | "revert" -> Uicommon.Session.DirRevert
  | "newer" -> Uicommon.Session.DirNewer
  | "older" -> Uicommon.Session.DirOlder
  | "changed" -> Uicommon.Session.DirChanged
  | "invert" -> Uicommon.Session.DirInvert
  | other -> rpc_err "invalid_params" ("Unknown direction: " ^ other)

let handle_set_direction params =
  match !current_state with
  | Scanned s ->
      let indices = req_int_list params "indices" in
      let dir = parse_direction (req_string params "direction") in
      let only =
        if opt_bool params "changed_only" false
        then Some (List.sort_uniq Int.compare indices) else None in
      let len = Array.length s.items in
      let changed = ref 0 in
      List.iter
        (fun idx ->
          if idx < 0 || idx >= len then
            rpc_err "invalid_params"
              (Printf.sprintf "Item index out of range: %d (count=%d)" idx len))
        indices;
      List.iter
        (fun idx ->
          if Uicommon.Session.apply_direction dir s.items.(idx) then
            incr changed)
        indices;
      let items_json, summary_json = items_and_summary_json ?only s.items in
      Json.Object
        [
          ("changed", Json.int !changed);
          ("items", items_json);
          ("summary", summary_json);
        ]
  | _ -> rpc_err "invalid_state" "No active scan; call scan first"

let rec prune_ignored_ui path = function
  | Updates (Dir (desc, kids, perm, emptied), prev) ->
      let kids' =
        List.filter_map
          (fun (nm, child_ui) ->
            let cp = Path.child path nm in
            if Globals.shouldIgnore cp then None
            else Some (nm, prune_ignored_ui cp child_ui))
          kids
      in
      Updates (Dir (desc, kids', perm, emptied), prev)
  | other -> other

let prune_ignored_rc ~real path rc =
  let ui' = prune_ignored_ui (real path) rc.ui in
  if ui' == rc.ui then rc
  else { rc with ui = ui'; size = Update.updateSize path ui' }

(* [real] is the path that an item inside a renamed folder really has *)
let rec prune_ignored_ri ?(real = Fun.id) ri =
  match ri.replicas with
  | Problem _ -> ri
  | Different diff ->
      let diff = match diff.edits, diff.rc1.status, diff.rc2.status with
        | Some _, `MovedOut (onto, _, _), _ | Some _, _, `MovedOut (onto, _, _) ->
            let real =
              Common.rebasePath ~from:ri.path1 ~onto:(real onto) in
            map_edits (List.filter_map (fun inner ->
              if Globals.inIgnoredFolder (real inner.path1) then None
              else Some (prune_ignored_ri ~real inner))) diff
        | _ -> diff in
      let rc1' = prune_ignored_rc ~real ri.path1 diff.rc1 in
      let rc2' = prune_ignored_rc ~real ri.path2 diff.rc2 in
      if rc1' == diff.rc1 && rc2' == diff.rc2 && diff.edits = None then ri
      else { ri with replicas = Different { diff with rc1 = rc1'; rc2 = rc2' } }

let handle_ignore params =
  let mode = req_string params "mode" in
  let path =
    match opt_string params "path" with
    | Some p ->
        let trimmed = String.trim p in
        if trimmed = "" then
          rpc_err "invalid_params" "Parameter 'path' must be non-empty";
        Path.fromString trimmed
    | None -> (
        match !current_state with
        | Scanned s ->
            let idx = req_int params "index" in
            let len = Array.length s.items in
            if idx < 0 || idx >= len then
              rpc_err "invalid_params"
                (Printf.sprintf "Item index out of range: %d (count=%d)" idx len);
            s.items.(idx).path1
        | _ -> rpc_err "invalid_state" "No active scan; call scan first or pass 'path'")
  in
  let pattern =
    match mode with
    | "path" -> Uicommon.ignorePath path
    | "name" -> (
        match Path.finalName path with
        | Some _ -> Uicommon.ignoreName path
        | None -> rpc_err "invalid_params" "Cannot ignore root path by name")
    | "ext" -> (
        match Path.finalName path with
        | Some _ -> Uicommon.ignoreExt path
        | None -> rpc_err "invalid_params" "Cannot ignore root path by extension")
    | other -> rpc_err "invalid_params" ("Unknown ignore mode: " ^ other)
  in
  let persisted =
    match Prefs.getProfileName () with
    | Some _ ->
        Uicommon.addIgnorePattern pattern;
        true
    | None ->
        if pattern = "Path " then
          raise (Util.Transient "Can't ignore the root path!");
        Globals.addRegexpToIgnore pattern;
        (match !current_state with
         | Open _ | Scanned _ -> Lwt_main.run (Globals.propagatePrefs ())
         | Idle -> ());
        false
  in
  let items_arr, filter =
    match !current_state with
    | Scanned s ->
        let remaining =
          List.filter_map
            (fun ri ->
              if Globals.inIgnoredFolder ri.path1 then None
              else Some (prune_ignored_ri ri))
            (Array.to_list s.items)
        in
        s.items <- Array.of_list remaining;
        if remaining = [] then begin
          Uicommon.Session.unlock_archives ();
          current_state := Open { profile = s.profile; ctx = s.ctx }
        end;
        s.items, s.filter
    | Open _ | Idle -> [||], empty_scan_filter
  in
  let equal_json, equal_count, equal_bytes = collect_equal_items filter items_arr in
  let items_json, summary_json = items_and_summary_json items_arr in
  Json.Object
    [
      ("pattern", Json.string pattern);
      ("persisted", Json.bool persisted);
      ("items", items_json);
      ("summary", summary_json);
      ("equal_items", equal_json);
      ("equal_count", Json.int equal_count);
      ("equal_bytes", Json.int64 equal_bytes);
    ]

(* What is in a folder now, one level deep, in name order: what the archive has,
   with the changes that the scan found. None if it isn't a folder. *)
let folder_entries (arch, ui) =
  let archived = match arch with
    | Update.ArchiveDir (_, cmap) -> Some cmap
    | _ -> None in
  match ui with
  | NoUpdates ->
      Option.map (fun cmap ->
        List.map (fun (nm, sub) -> (nm, (sub, NoUpdates)))
          (Update.NameMap.bindings cmap)) archived
  | Updates (Dir (_, kids, _, _), _) ->
      let before = Option.value ~default:Update.NameMap.empty archived in
      let all = List.fold_left (fun all (nm, kid) ->
          let sub = Option.value ~default:Update.NoArchive
            (Update.NameMap.find_opt nm before) in
          Update.NameMap.add nm (sub, kid) (Update.NameMap.remove nm all))
        (Update.NameMap.map (fun sub -> (sub, NoUpdates)) before) kids in
      Some (List.filter (function
          | _, (_, (Updates (Absent, _) | Error _)) -> false
          | _, (Update.NoArchive, NoUpdates) -> false
          | _ -> true) (Update.NameMap.bindings all))
  | _ -> None

let folder_entry_to_json (nm, (arch, ui)) =
  let count, size = Update.updateSizeFrom arch ui in
  let status = function New -> "created" | _ -> "modified" in
  let typ, mtime, status = match ui, arch with
    | Updates (File (desc, change), prev), _ ->
        "file", mtime_json desc,
        if change = ContentsSame && prev <> New then "props_changed" else status prev
    | Updates (Dir (desc, kids, _, _), prev), _ ->
        "dir", mtime_json desc,
        (match prev with PrevDir _ when kids = [] -> "props_changed" | _ -> status prev)
    | Updates (Symlink _, prev), _ -> "symlink", Json.Null, status prev
    | _, Update.ArchiveFile (desc, _, _, _) -> "file", mtime_json desc, ""
    | _, Update.ArchiveDir (desc, _) -> "dir", mtime_json desc, ""
    | _ -> "symlink", Json.Null, "" in
  compact_object
    [ ("name", Json.string (Name.toString nm));
      ("type", Json.string typ);
      ("status", Json.string status);
      ("size_bytes", Json.int64 (Uutil.Filesize.toInt64 size));
      ("item_count", Json.int count);
      ("mtime", mtime) ]

(* Reads the retained scan, not the disk, so that pages fit together *)
let handle_list_folder params =
  match !current_state with
  | Scanned s ->
      let idx = req_int params "index" in
      if idx < 0 || idx >= Array.length s.items then
        rpc_err "invalid_params"
          (Printf.sprintf "Item index out of range: %d (count=%d)" idx (Array.length s.items));
      let bounded key default low high =
        match opt_int64 params key with
        | None -> default
        | Some n when n >= low && n <= high -> Int64.to_int n
        | Some _ -> rpc_err "invalid_params" ("Out of range: " ^ key) in
      let offset = bounded "offset" 0 0L 0x3fffffffL in
      let limit = bounded "limit" 1000 1L 10000L in
      let side = req_string params "side" in
      let not_a_folder () = rpc_err "invalid_params" "No such folder in this item" in
      let path, rc = match s.items.(idx).replicas, side with
        | Different d, "root1" -> s.items.(idx).path1, d.rc1
        | Different d, "root2" -> s.items.(idx).path2, d.rc2
        | Different _, _ -> rpc_err "invalid_params" "side must be root1 or root2"
        | Problem _, _ -> not_a_folder () in
      let arch = match rc.ui with
        | NoUpdates | Updates (Dir (_, _, _, _), PrevDir _) -> Update.getSubArchiveLocal path
        | _ -> Update.NoArchive in
      let names = match opt_string params "path" with
        | None | Some "" -> []
        | Some p -> (try Path.toNames (Path.fromString p) with _ -> not_a_folder ()) in
      let entries node =
        match folder_entries node with Some l -> l | None -> not_a_folder () in
      let node = List.fold_left (fun node name ->
          match List.find_opt (fun (nm, _) -> Name.compare nm name = 0) (entries node) with
          | Some (_, node) -> node
          | None -> not_a_folder ()) (arch, rc.ui) names in
      let all = entries node in
      let page = List.to_seq all |> Seq.drop offset |> Seq.take limit |> List.of_seq in
      Json.Object
        [ ("entries", Json.Array (List.map folder_entry_to_json page));
          ("total", Json.int (List.length all)) ]
  | _ -> rpc_err "invalid_state" "No active scan; call scan first"

exception Out_of_time

(* Files and folders on disk in a folder to be deleted that the review doesn't
   show, because the profile excludes them. Something excluded only after it
   was synchronized is still in the archive, and so in the item's own count. *)
let count_excluded ~expired fspath path ui =
  let count = ref 0 in
  let rec walk here local node excluded =
    if expired () then raise Out_of_time;
    let known = match Option.bind node folder_entries with
      | Some l -> List.fold_left (fun m (nm, n) -> Update.NameMap.add nm n m)
                    Update.NameMap.empty l
      | None -> Update.NameMap.empty in
    List.iter (fun (name, is_dir) ->
        let path = Path.child here name in
        let node = Update.NameMap.find_opt name known in
        let excluded = excluded || Globals.shouldIgnore path
                       || Os.isTempFile (Name.toString name) in
        if excluded && node = None then incr count;
        if is_dir then walk path (Path.child local name) node excluded)
      (Os.listing fspath local)
  in
  let complete =
    try
      let local = Update.translatePathLocal fspath path in
      walk path local (Some (Update.getSubArchiveLocal path, ui)) false;
      true
    with Out_of_time | Util.Transient _ -> false in
  !count, complete

(* One time limit for all of them. Requests that arrive meanwhile wait. *)
let handle_count_excluded params =
  match !current_state with
  | Scanned s ->
      let timeout = match opt_int64 params "timeout_ms" with
        | None -> 2000L
        | Some n when n >= 0L && n <= 30000L -> n
        | Some _ -> rpc_err "invalid_params" "Out of range: timeout_ms" in
      let folders = match Option.bind (Json.member "folders" params) Json.as_list with
        | Some l -> List.map (fun f ->
            let idx = req_int f "index" in
            if idx < 0 || idx >= Array.length s.items then
              rpc_err "invalid_params" "Item index out of range";
            let left, right = Globals.roots () in
            match s.items.(idx).replicas, req_string f "side" with
            | Different d, "root1" -> left, s.items.(idx).path1, d.rc1
            | Different d, "root2" -> right, s.items.(idx).path2, d.rc2
            | _ -> rpc_err "invalid_params" "Expected root1 or root2 of a difference") l
        | None -> rpc_err "invalid_params" "Missing or invalid list parameter: folders" in
      let deadline = Unix.gettimeofday () +. Int64.to_float timeout /. 1000. in
      let expired () = Unix.gettimeofday () >= deadline in
      let count ((host, fspath), path, rc) =
        match host with
        | _ when rc.typ <> `DIRECTORY -> 0, true
        | Common.Remote _ -> 0, false
        | Common.Local ->
            count_excluded ~expired fspath path rc.ui in
      (* Also ends a listing that a slow drive holds up *)
      let counts = System.with_read_poll
        (fun () -> if expired () then raise Out_of_time)
        (fun () -> List.map count folders) in
      Json.Object
        [ ("folders", Json.Array (List.map (fun (n, complete) ->
            Json.Object ["count", Json.int n; "complete", Json.bool complete]) counts)) ]
  | _ -> rpc_err "invalid_state" "No active scan; call scan first"

let handle_diff params =
  match !current_state with
  | Scanned s ->
      let idx = req_int params "index" in
      let len = Array.length s.items in
      if idx < 0 || idx >= len then
        rpc_err "invalid_params"
          (Printf.sprintf "Item index out of range: %d (count=%d)" idx len);
      let diff_result = ref None in
      let diff_error = ref None in
      Uicommon.showDiffs s.items.(idx)
        (fun title text -> diff_result := Some (title, text))
        (fun err -> diff_error := Some err)
        Uutil.File.dummy;
      (match (!diff_result, !diff_error) with
       | Some (title, text), _ ->
           Json.Object
             [("title", Json.string title); ("text", Json.string text)]
       | None, Some err -> rpc_err "transient" err
       | None, None ->
           Json.Object [("title", Json.string ""); ("text", Json.string "")])
  | _ -> rpc_err "invalid_state" "No active scan; call scan first"

let handle_sync params =
  match !current_state with
  | Scanned s ->
      let confirm_big = opt_bool params "confirm_big_deletes" false in
      let items_list = Array.to_list s.items in
      let proceed =
        if s.dangerous_paths <> [] && Prefs.read Globals.confirmBigDeletes && not confirm_big
        then begin
          let pid = alloc_prompt_id () in
          emit_event "prompt"
            (Json.Object
               [
                 ("prompt_id", Json.int pid);
                 ("kind", Json.string "confirm_big_deletes");
                 ( "paths",
                   Json.Array
                     (List.map (fun p -> Json.string (Path.toString p))
                        s.dangerous_paths) );
                 ("message", Json.string (Uicommon.dangerousPathMsg s.dangerous_paths));
               ]);
          wait_for_prompt_reply pid
        end else
          true
      in
      if not proceed then begin
        Uicommon.Session.unlock_archives ();
        current_state := Open { profile = s.profile; ctx = s.ctx };
        Json.Object
          [
            ("transferred", Json.int 0);
            ("skipped", Json.int (Array.length s.items));
            ("failed", Json.Array []);
            ("partial", Json.Array []);
            ("not_started", Json.int (Array.length s.items));
            ("aborted", Json.bool true);
            ("exit_code", Json.int Uicommon.skippyExit);
          ]
      end else begin
        let last_progress_t = ref 0. in
        let last_flush_t = ref 0. in
        let last_abort_t = ref 0. in
        let sent_final_progress = ref false in
        let maybe_poll_abort now =
          if now < !last_abort_t || now -. !last_abort_t >= 0.05 then begin
            last_abort_t := now;
            poll_abort_during_sync ()
          end
        in
        pause_requested := false;
        let on_progress (ev : Uicommon.Session.progress_event) =
          maybe_poll_abort (Unix.gettimeofday ());
          wait_while_paused ();
          let now = Unix.gettimeofday () in
          let is_final =
            not !sent_final_progress
            && (ev.percent >= 100.
                || (ev.total_items_to_transfer > 0
                    && ev.total_items_transferred >= ev.total_items_to_transfer))
          in
          if now -. !last_progress_t >= 0.05 || is_final then begin
            last_progress_t := now;
            last_flush_t := now;
            if is_final then sent_final_progress := true;
            emit_event "transfer_progress"
              (Json.Object
                 [
                   ("index", Json.int ev.index);
                   ("path", Json.string (Path.toString ev.path));
                   ("item_bytes", Json.int64 (Uutil.Filesize.toInt64 ev.item_bytes_transferred));
                   ("item_total", Json.int64 (Uutil.Filesize.toInt64 ev.item_bytes_total));
                   ("items_done", Json.int ev.total_items_transferred);
                   ("items_total", Json.int ev.total_items_to_transfer);
                   ("bytes_done", Json.int64 (Uutil.Filesize.toInt64 ev.total_bytes_transferred));
                   ("bytes_total", Json.int64 (Uutil.Filesize.toInt64 ev.total_bytes_to_transfer));
                   ("percent", Json.float ev.percent);
                   ( "rate_bps",
                     if Float.is_finite ev.rate_bytes_per_sec then
                       Json.float ev.rate_bytes_per_sec
                     else Json.Null );
                   ("eta", Json.string ev.eta);
                   ("entry_path", Json.string ev.entry_path);
                   ("entries_done", Json.int ev.entries_done);
                   ("entries_total", Json.int ev.entries_total);
                 ])
          end
        in
        let on_item_done = function
          | Uicommon.Session.ItemSucceeded { index; path; partial } ->
              let now = Unix.gettimeofday () in
              maybe_poll_abort now;
              emit_event_buffered "item_done"
                (Json.Object
                   [
                     ("index", Json.int index);
                     ("path", Json.string (Path.toString path));
                     ("status", Json.string (if partial then "partial" else "ok"));
                     ("error", Json.Null);
                   ]);
              if now -. !last_flush_t >= 0.05 then begin
                last_flush_t := now;
                flush_ipc ()
              end
          | Uicommon.Session.ItemFailed { index; path; error } ->
              let now = Unix.gettimeofday () in
              maybe_poll_abort now;
              last_flush_t := now;
              emit_event "item_done"
                (Json.Object
                   [
                     ("index", Json.int index);
                     ("path", Json.string (Path.toString path));
                     ("status", Json.string "failed");
                     ("error", Json.string error);
                   ])
        in
        let verify_merge title text =
          if Prefs.read Uicommon.confirmmerge then begin
            let pid = alloc_prompt_id () in
            emit_event "prompt"
              (Json.Object
                 [
                   ("prompt_id", Json.int pid);
                   ("kind", Json.string "confirm_merge");
                   ("title", Json.string title);
                   ("text", Json.string text);
                 ]);
            wait_for_prompt_reply pid
          end else
            true
        in
        let res =
          Fun.protect
            ~finally:(fun () ->
              flush_ipc ();
              (try Uicommon.Session.unlock_archives () with _ -> ());
              current_state := Open { profile = s.profile; ctx = s.ctx })
            (fun () ->
              (* Rechecking a large destination can take minutes without
                 transferring a byte. Poll during those reads, and again
                 before each transport round regardless of throttling. *)
              let checking path =
                maybe_poll_abort (Unix.gettimeofday ());
                if not (Abort.isAll ()) then
                  emit_event "status"
                    (Json.Object ["message", Json.string ("Checking " ^ path)])
              in
              (* During propagation set the abort flag, leaving the actual
                 stop to a safe boundary outside any destructive operation. *)
              System.with_read_poll poll_abort_during_sync (fun () ->
              Uutil.withUpdateStatusPrinter (Some checking) (fun () ->
                Uicommon.Session.propagate
                  ~on_progress
                  ~on_item_done
                  ~verify_merge
                  ~poll_abort:(fun () ->
                    poll_abort_during_sync ();
                    wait_while_paused ())
                  ~commit_archive:true
                  items_list)))
        in
        let any_skipped =
          res.skipped > 0 || res.partial_paths <> [] || res.not_started > 0 || res.aborted
        in
        let any_failures = res.failed_paths <> [] in
        let exit_code = Uicommon.exitCode (any_skipped, any_failures) in
        let recycled, kept_in_folder, _ = Discard.counts () in
        Json.Object
          [
            ("transferred", Json.int res.transferred);
            ("skipped", Json.int res.skipped);
            ( "failed",
              Json.Array
                (List.map
                   (fun (p, err) ->
                     Json.Object
                       [
                         ("path", Json.string (Path.toString p));
                         ("error", Json.string err);
                       ])
                   res.failed_paths) );
            ( "partial",
              Json.Array
                (List.map (fun p -> Json.string (Path.toString p))
                   res.partial_paths) );
            ("not_started", Json.int res.not_started);
            ("recycled", Json.int recycled);
            ("kept_in_folder", Json.int kept_in_folder);
            ("aborted", Json.bool res.aborted);
            ("exit_code", Json.int exit_code);
          ]
      end
  | _ -> rpc_err "invalid_state" "No active scan; call scan first"

(* ---------------- Main IPC Loop ---------------- *)

let dispatch_request id method_name params =
  match method_name with
  | "ping" | "hello" ->
      send_result id (handle_ping ());
      true
  | "list_profiles" ->
      send_result id (handle_list_profiles ());
      true
  | "create_profile" ->
      send_result id (handle_create_profile params);
      true
  | "save_profile" ->
      send_result id (handle_save_profile params);
      true
  | "delete_profile" ->
      send_result id (handle_delete_profile params);
      true
  | "open_profile" ->
      send_result id (System.with_read_poll (poll_comparison "open_profile")
                        (fun () -> handle_open_profile params));
      true
  | "select_session" ->
      send_result id (handle_select_session params);
      true
  | "close_profile" ->
      send_result id (handle_close_profile ());
      true
  | "scan" ->
      send_result id (with_active_context (fun () -> handle_scan params));
      true
  | "set_direction" ->
      send_result id (with_active_context (fun () -> handle_set_direction params));
      true
  | "ignore" ->
      send_result id (with_active_context (fun () -> handle_ignore params));
      true
  | "list_folder" ->
      send_result id (with_active_context (fun () -> handle_list_folder params));
      true
  | "count_excluded" ->
      send_result id (with_active_context (fun () -> handle_count_excluded params));
      true
  | "diff" ->
      send_result id (with_active_context (fun () -> handle_diff params));
      true
  | "sync" ->
      send_result id (with_active_context (fun () -> handle_sync params));
      true
  | "abort" ->
      with_active_context (fun () -> Abort.all ());
      send_result id (Json.Object [("aborted", Json.bool true)]);
      true
  | "prompt_reply" ->
      rpc_err "invalid_state" "No prompt is currently active"
  | "quit" ->
      close_sessions ();
      send_result id (Json.Object [("ok", Json.bool true)]);
      false
  | other ->
      rpc_err "unknown_method" ("Unknown IPC method: " ^ other)

let start () =
  setup_ipc_channels ();
  Sys.catch_break true;
  Os.createUnisonDir ();
  Trace.messageDisplayer :=
    (fun s ->
      let s = String.trim s in
      if s <> "" then
        emit_event "status" (Json.Object [("message", Json.string s)]));
  Util.warnPrinter :=
    Some
      (fun s ->
        emit_event "warning" (Json.Object [("message", Json.string s)]));
  emit_event "ready"
    (Json.Object
       [
         ("protocol_version", Json.int protocol_version);
         ("unison_version", Json.string Uutil.myVersion);
         ("unison_dir", Json.string Util.unisonDir);
       ]);
  Fun.protect
    ~finally:close_sessions
    (fun () ->
      let rec loop () =
        match read_line_blocking () with
        | None -> ()
        | Some line ->
            let trimmed = String.trim line in
            if trimmed = "" then loop ()
            else
              let keep_going =
                try
                  let id, method_name, params = parse_request trimmed in
                  try dispatch_request id method_name params with
                  | Rpc_error (code, msg) ->
                      send_error id code msg;
                      true
                  | Util.Transient msg ->
                      send_error id "transient" msg;
                      true
                  | Util.Fatal msg | Prefs.IllegalValue msg ->
                      send_error id "fatal" msg;
                      true
                  | Sys.Break ->
                      send_error id "fatal" "Interrupted";
                      false
                  | e ->
                      send_error id "fatal" (Uicommon.exn2string e);
                      true
                with Rpc_error (code, msg) ->
                  send_error Json.Null code msg;
                  true
              in
              if keep_going then loop ()
      in
      loop ());
  exit 0

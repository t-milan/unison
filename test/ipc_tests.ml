(* Live integration tests for `unison -ui ipc` (ADR-0005).
   Spawns the production unison binary over stdin/stdout pipes with an
   isolated UNISON directory and exercises the full JSON-RPC lifecycle. *)

let passed = ref 0
let failed = ref 0

let check name cond =
  if cond then incr passed
  else (
    incr failed;
    Printf.eprintf "FAIL: %s\n%!" name)

let rec rm_rf path =
  if Sys.file_exists path then begin
    let is_dir =
      try (Unix.lstat path).Unix.st_kind = Unix.S_DIR
      with Unix.Unix_error _ -> false
    in
    if is_dir then begin
      Array.iter (fun e -> rm_rf (Filename.concat path e)) (Sys.readdir path);
      Unix.rmdir path
    end else
      Unix.unlink path
  end

let make_temp_dir prefix =
  let base = Filename.get_temp_dir_name () in
  let dir =
    Filename.concat base
      (Printf.sprintf "%s_%d_%06d" prefix (Unix.getpid ()) (Random.int 999999))
  in
  Unix.mkdir dir 0o700;
  dir

let write_text path content =
  let oc = open_out_bin path in
  output_string oc content;
  close_out oc

let read_text path =
  let ic = open_in_bin path in
  let s = really_input_string ic (in_channel_length ic) in
  close_in ic;
  s

let set_env_list env key value =
  let prefix = key ^ "=" in
  let filtered =
    Array.to_list env
    |> List.filter (fun s ->
           not
             (String.length s >= String.length prefix
              && String.lowercase_ascii (String.sub s 0 (String.length prefix))
                 = String.lowercase_ascii prefix))
  in
  Array.of_list ((prefix ^ value) :: filtered)

type ipc_client = {
  ic : in_channel;
  oc : out_channel;
  pid : int;
  mutable next_id : int;
  mutable events : (string * Json.t) list;
}

let spawn_ipc unison_bin unison_dir =
  let in_r, in_w = Unix.pipe ~cloexec:true () in
  let out_r, out_w = Unix.pipe ~cloexec:true () in
  let env = set_env_list (Unix.environment ()) "UNISON" unison_dir in
  let argv = [| unison_bin; "-ui"; "ipc" |] in
  let pid = Unix.create_process_env unison_bin argv env in_r out_w Unix.stderr in
  Unix.close in_r;
  Unix.close out_w;
  let ic = Unix.in_channel_of_descr out_r in
  let oc = Unix.out_channel_of_descr in_w in
  set_binary_mode_in ic true;
  set_binary_mode_out oc true;
  { ic; oc; pid; next_id = 1; events = [] }

let read_frame c =
  let line = input_line c.ic in
  let line =
    if String.length line > 0 && line.[String.length line - 1] = '\r' then
      String.sub line 0 (String.length line - 1)
    else line
  in
  Json.of_string line

let send_raw c v =
  output_string c.oc (Json.to_string v);
  output_char c.oc '\n';
  flush c.oc

let call_with_prompt_handler c ?(on_prompt = fun _ -> None) method_name params =
  let id = c.next_id in
  c.next_id <- id + 1;
  let req =
    Json.Object
      [
        ("id", Json.int id);
        ("method", Json.string method_name);
        ("params", params);
      ]
  in
  send_raw c req;
  let rec wait_resp () =
    let msg = read_frame c in
    match Json.member "event" msg |> Option.map Json.as_string with
    | Some (Some ev_name) ->
        let data = Option.value ~default:Json.Null (Json.member "data" msg) in
        c.events <- (ev_name, data) :: c.events;
        if ev_name = "prompt" then begin
          match on_prompt data with
          | None -> ()
          | Some accept ->
              let pid =
                Json.member "prompt_id" data
                |> Option.map Json.as_int
                |> Option.join
                |> Option.get
              in
              let reply_id = c.next_id in
              c.next_id <- reply_id + 1;
              send_raw c
                (Json.Object
                   [
                     ("id", Json.int reply_id);
                     ("method", Json.string "prompt_reply");
                     ( "params",
                       Json.Object
                         [
                           ("prompt_id", Json.int pid);
                           ("accept", Json.bool accept);
                         ] );
                   ]);
              (* Consume prompt_reply response *)
              let rec wait_prompt_ack () =
                let ack = read_frame c in
                match Json.member "id" ack |> Option.map Json.as_int with
                | Some (Some rid) when rid = reply_id -> ()
                | _ -> wait_prompt_ack ()
              in
              wait_prompt_ack ()
        end;
        wait_resp ()
    | _ -> (
        match Json.member "id" msg |> Option.map Json.as_int with
        | Some (Some rid) when rid = id -> msg
        | _ -> wait_resp ())
  in
  wait_resp ()

let expect_ok label resp =
  match Json.member "result" resp with
  | Some r ->
      check (label ^ " ok") true;
      r
  | None ->
      Printf.eprintf "FAIL (%s): expected result, got %s\n%!" label
        (Json.to_string resp);
      incr failed;
      Json.Null

let expect_err label expected_code resp =
  match Json.member "error" resp with
  | Some err ->
      let code =
        Json.member "code" err |> Option.map Json.as_string |> Option.join
      in
      check (label ^ " error code=" ^ expected_code) (code = Some expected_code)
  | None ->
      Printf.eprintf "FAIL (%s): expected error, got %s\n%!" label
        (Json.to_string resp);
      incr failed

let () =
  Random.self_init ();
  if Array.length Sys.argv < 2 then begin
    Printf.eprintf "Usage: %s <path-to-unison.exe>\n" Sys.argv.(0);
    exit 2
  end;
  let unison_bin = Sys.argv.(1) in
  let tmp = make_temp_dir "unison_ipc_test" in
  let unison_dir = Filename.concat tmp "unison_home" in
  let root1 = Filename.concat tmp "root1" in
  let root2 = Filename.concat tmp "root2" in
  Unix.mkdir unison_dir 0o700;
  Unix.mkdir root1 0o700;
  Unix.mkdir root2 0o700;
  Fun.protect
    ~finally:(fun () -> try rm_rf tmp with _ -> ())
    (fun () ->
      let c = spawn_ipc unison_bin unison_dir in

      (* 1. Expect startup ready event *)
      let ready = read_frame c in
      check "ready event received"
        (Json.member "event" ready = Some (Json.String "ready"));
      let ready_data = Option.value ~default:Json.Null (Json.member "data" ready) in
      check "ready protocol_version=1"
        (Json.member "protocol_version" ready_data = Some (Json.int 1));

      (* 2. Ping *)
      let ping =
        call_with_prompt_handler c "ping" (Json.Object []) |> expect_ok "ping"
      in
      check "ping state=idle" (Json.member "state" ping = Some (Json.String "idle"));

      (* 3. Profile creation, traversal rejection, listing *)
      let bad_prof =
        call_with_prompt_handler c "create_profile"
          (Json.Object
             [
               ("name", Json.string "../escape");
               ("root1", Json.string root1);
               ("root2", Json.string root2);
             ])
      in
      expect_err "create_profile rejects traversal" "invalid_params" bad_prof;

      ignore
        (call_with_prompt_handler c "create_profile"
           (Json.Object
              [
                ("name", Json.string "work");
                ("label", Json.string "Work Sync");
                ("root1", Json.string root1);
                ("root2", Json.string root2);
              ])
         |> expect_ok "create_profile");

      let listed =
        call_with_prompt_handler c "list_profiles" (Json.Object [])
        |> expect_ok "list_profiles"
      in
      let profiles =
        Json.member "profiles" listed
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
      in
      check "list_profiles contains 'work'" (List.length profiles = 1);

      (* 4. Seed files in both roots *)
      write_text (Filename.concat root1 "only_left.txt") "hello from left\n";
      write_text (Filename.concat root2 "only_right.txt") "hello from right\n";
      write_text (Filename.concat root1 "conflict.txt") "left version\n";
      write_text (Filename.concat root2 "conflict.txt") "right version\n";
      write_text (Filename.concat root1 "skip_me.tmp") "ignored temp\n";

      (* 5. Open profile & scan *)
      let opened =
        call_with_prompt_handler c "open_profile"
          (Json.Object [("name", Json.string "work")])
        |> expect_ok "open_profile"
      in
      check "open_profile is_remote=false"
        (Json.member "is_remote" opened = Some (Json.Bool false));

      let scan1 =
        call_with_prompt_handler c "scan" (Json.Object []) |> expect_ok "scan 1"
      in
      let items1 =
        Json.member "items" scan1
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
      in
      check "scan 1 found 4 items" (List.length items1 = 4);

      let find_idx path items =
        let rec loop = function
          | [] -> None
          | item :: rest ->
              if Json.member "path" item = Some (Json.String path) then
                Json.member "index" item |> Option.map Json.as_int |> Option.join
              else loop rest
        in
        loop items
      in
      let conflict_idx = Option.get (find_idx "conflict.txt" items1) in
      let conflict_item = List.nth items1 conflict_idx in
      check "conflict.txt detected as conflict"
        (Json.member "is_conflict" conflict_item = Some (Json.Bool true));
      let r1_obj = Option.value ~default:Json.Null (Json.member "root1" conflict_item) in
      check "root1 includes numeric mtime"
        (match Json.member "mtime" r1_obj with Some (Json.Float f) -> f > 0.0 | _ -> false);

      (* Test built-in unified diff on conflict.txt *)
      let diff_res =
        call_with_prompt_handler c "diff"
          (Json.Object [("index", Json.int conflict_idx)])
        |> expect_ok "diff conflict.txt"
      in
      let diff_text =
        Json.member "text" diff_res
        |> Option.map Json.as_string |> Option.join |> Option.value ~default:""
      in
      check "diff returned unified diff with left line"
        (Util.findsubstring "-left version" diff_text <> None);
      check "diff returned unified diff with right line"
        (Util.findsubstring "+right version" diff_text <> None);

      (* Test save_profile with multiple pairs and settings *)
      let saved_multi =
        call_with_prompt_handler c "save_profile"
          (Json.Object
             [
               ("name", Json.string "multi");
               ("label", Json.string "Multi Pair");
               ( "pairs",
                 Json.Array
                   [
                     Json.Object [("left", Json.string root1); ("right", Json.string root2)];
                     Json.Object [("left", Json.string root2); ("right", Json.string root1)];
                   ] );
               ("ignore", Json.Array [Json.string "Name *.bak"]);
               ("ignorenot", Json.Array [Json.string "Name keep.bak"]);
               ("confirm_big_deletes", Json.bool true);
               ("sync_mode", Json.string "update_left");
               ("sync_times", Json.bool true);
               ("ignore_archives", Json.bool false);
               ("min_size_value", Json.int 10);
               ("min_size_unit", Json.string "kb");
               ("max_size_value", Json.int 50);
               ("max_size_unit", Json.string "mb");
               ("time_span_kind", Json.string "last_days");
               ("time_span_days", Json.int 14);
             ])
        |> expect_ok "save_profile multi"
      in
      let saved_pairs =
        Json.member "pairs" saved_multi
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
      in
      check "save_profile preserved 2 pairs" (List.length saved_pairs = 2);
      check "save_profile preserved sync_mode"
        (Json.member "sync_mode" saved_multi = Some (Json.String "update_left"));
      check "save_profile preserved sync_times"
        (Json.member "sync_times" saved_multi = Some (Json.Bool true));
      check "save_profile preserved ignorenot"
        (Json.member "ignorenot" saved_multi = Some (Json.Array [Json.String "Name keep.bak"]));
      check "save_profile preserved size and time span filters"
        (Json.member "min_size_unit" saved_multi = Some (Json.String "kb")
         && Json.member "max_size_unit" saved_multi = Some (Json.String "mb")
         && Json.member "time_span_kind" saved_multi = Some (Json.String "last_days")
         && Json.member "time_span_days" saved_multi = Some (Json.int 14));
      let listed_multi =
        call_with_prompt_handler c "list_profiles" (Json.Object [])
        |> expect_ok "list_profiles multi"
      in
      let multi_entry =
        Json.member "profiles" listed_multi
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
        |> List.find_opt (fun p -> Json.member "name" p = Some (Json.String "multi"))
      in
      check "list_profiles reloaded ignorenot and size/time filters"
        (match multi_entry with
         | Some p ->
             Json.member "ignorenot" p = Some (Json.Array [Json.String "Name keep.bak"])
             && Json.member "min_size_unit" p = Some (Json.String "kb")
             && Json.member "time_span_kind" p = Some (Json.String "last_days")
             && Json.member "time_span_days" p = Some (Json.int 14)
         | None -> false);
      ignore
        (call_with_prompt_handler c "delete_profile"
           (Json.Object [("name", Json.string "multi")])
         |> expect_ok "delete_profile multi");

      (* 6. Override conflict direction to left_to_right *)
      let set_res =
        call_with_prompt_handler c "set_direction"
          (Json.Object
             [
               ("indices", Json.Array [Json.int conflict_idx]);
               ("direction", Json.string "left_to_right");
             ])
        |> expect_ok "set_direction"
      in
      let items2 =
        Json.member "items" set_res
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
      in
      let updated_conflict = List.nth items2 conflict_idx in
      check "conflict.txt direction updated to left_to_right"
        (Json.member "direction" updated_conflict
         = Some (Json.String "left_to_right"));
      check "conflict.txt marked forced=true"
        (Json.member "forced" updated_conflict = Some (Json.Bool true));

      (* 7. Permanently ignore skip_me.tmp *)
      let skip_idx = Option.get (find_idx "skip_me.tmp" items2) in
      let ign_res =
        call_with_prompt_handler c "ignore"
          (Json.Object
             [("index", Json.int skip_idx); ("mode", Json.string "path")])
        |> expect_ok "ignore"
      in
      check "ignore persisted=true"
        (Json.member "persisted" ign_res = Some (Json.Bool true));
      let items3 =
        Json.member "items" ign_res
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
      in
      check "ignore removed item from active list" (List.length items3 = 3);

      (* 8. Sync and verify events + disk state *)
      c.events <- [];
      let sync1 =
        call_with_prompt_handler c "sync" (Json.Object []) |> expect_ok "sync 1"
      in
      check "sync 1 exit_code=0" (Json.member "exit_code" sync1 = Some (Json.int 0));
      check "sync 1 transferred=3" (Json.member "transferred" sync1 = Some (Json.int 3));
      let saw_progress =
        List.exists (fun (ev, _) -> ev = "transfer_progress") c.events
      in
      let saw_item_done =
        List.exists (fun (ev, _) -> ev = "item_done") c.events
      in
      check "sync 1 emitted transfer_progress" saw_progress;
      check "sync 1 emitted item_done" saw_item_done;

      check "only_left.txt synced to root2"
        (read_text (Filename.concat root2 "only_left.txt") = "hello from left\n");
      check "only_right.txt synced to root1"
        (read_text (Filename.concat root1 "only_right.txt") = "hello from right\n");
      check "conflict.txt resolved to left version in root2"
        (read_text (Filename.concat root2 "conflict.txt") = "left version\n");
      check "skip_me.tmp was not synced to root2"
        (not (Sys.file_exists (Filename.concat root2 "skip_me.tmp")));

      (* 9. Rescan should now be clean *)
      let scan2 =
        call_with_prompt_handler c "scan" (Json.Object []) |> expect_ok "scan 2"
      in
      let items_clean =
        Json.member "items" scan2
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
      in
      check "scan 2 has 0 items" (items_clean = []);
      check "scan 2 found_archives=true"
        (Json.member "found_archives" scan2 = Some (Json.Bool true));
      check "scan 2 reported 3 equal files"
        (Json.member "equal_count" scan2 = Some (Json.int 3));
      let eq_list =
        Json.member "equal_items" scan2
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
      in
      check "scan 2 serialized 3 equal_items" (List.length eq_list = 3);

      (* 9b. New directory exposes recursive children in scan JSON *)
      let subdir = Filename.concat root1 "sub" in
      Unix.mkdir subdir 0o755;
      write_text (Filename.concat subdir "nested.txt") "nested payload\n";
      let scan_dir =
        call_with_prompt_handler c "scan" (Json.Object []) |> expect_ok "scan dir"
      in
      let dir_items =
        Json.member "items" scan_dir
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
      in
      check "scan dir found 1 dir item" (List.length dir_items = 1);
      let sub_r1 =
        List.hd dir_items |> Json.member "root1" |> Option.value ~default:Json.Null
      in
      let sub_kids =
        Json.member "children" sub_r1
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
      in
      check "new dir serialized 1 child" (List.length sub_kids = 1);
      check "new dir child name is nested.txt"
        (Json.member "name" (List.hd sub_kids) = Some (Json.String "nested.txt"));
      check "scan dir returned aborted=false"
        (Json.member "aborted" scan_dir = Some (Json.Bool false));

      (* 9c. Path-based ignore prunes child from new directory ReconItem *)
      write_text (Filename.concat subdir "keep.txt") "keep me\n";
      ignore
        (call_with_prompt_handler c "scan" (Json.Object []) |> expect_ok "scan dir 2");
      let ign_sub =
        call_with_prompt_handler c "ignore"
          (Json.Object
             [
               ("path", Json.string "sub/nested.txt");
               ("mode", Json.string "path");
             ])
        |> expect_ok "ignore sub/nested.txt by path"
      in
      let ign_sub_items =
        Json.member "items" ign_sub
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
      in
      let ign_sub_kids =
        List.hd ign_sub_items |> Json.member "root1"
        |> Option.value ~default:Json.Null
        |> Json.member "children" |> Option.map Json.as_list |> Option.join
        |> Option.value ~default:[]
      in
      check "path-based ignore pruned sub/nested.txt from dir children"
        (List.length ign_sub_kids = 1
         && Json.member "name" (List.hd ign_sub_kids) = Some (Json.String "keep.txt"));
      Unix.unlink (Filename.concat subdir "keep.txt");
      Unix.unlink (Filename.concat subdir "nested.txt");
      Unix.rmdir subdir;

      (* 9d. Default Windows system exclusion pattern ignores $RECYCLE.BIN *)
      let recycle = Filename.concat root1 "$RECYCLE.BIN" in
      Unix.mkdir recycle 0o755;
      write_text (Filename.concat recycle "deleted.dat") "trash\n";
      ignore
        (call_with_prompt_handler c "open_profile"
           (Json.Object
              [
                ("root1", Json.string root1);
                ("root2", Json.string root2);
                ("prefs", Json.Array [Json.string "ignore = Name $RECYCLE.BIN"]);
              ])
         |> expect_ok "open_roots with $RECYCLE.BIN ignore");
      let scan_recycle =
        call_with_prompt_handler c "scan" (Json.Object [])
        |> expect_ok "scan with $RECYCLE.BIN ignored"
      in
      let recycle_items =
        Json.member "items" scan_recycle
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
      in
      check "$RECYCLE.BIN excluded by Name $RECYCLE.BIN"
        (not (List.exists (fun it -> Json.member "path" it = Some (Json.String "$RECYCLE.BIN")) recycle_items));
      Unix.unlink (Filename.concat recycle "deleted.dat");
      Unix.rmdir recycle;

      (* 9e. Scan file size and mtime filters exclude out-of-range files *)
      write_text (Filename.concat root1 "tiny.txt") "hi";
      write_text (Filename.concat root1 "big.txt") (String.make 500 'X');
      let scan_sz =
        call_with_prompt_handler c "scan"
          (Json.Object [("min_size_bytes", Json.int 100); ("max_size_bytes", Json.int 1000)])
        |> expect_ok "scan with size filter"
      in
      let sz_items =
        Json.member "items" scan_sz
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
      in
      check "size filter kept big.txt and excluded tiny.txt"
        (List.exists (fun it -> Json.member "path" it = Some (Json.String "big.txt")) sz_items
         && not (List.exists (fun it -> Json.member "path" it = Some (Json.String "tiny.txt")) sz_items));
      let scan_future =
        call_with_prompt_handler c "scan"
          (Json.Object [("min_mtime", Json.float (Unix.gettimeofday () +. 3600.0))])
        |> expect_ok "scan with future min_mtime"
      in
      let future_items =
        Json.member "items" scan_future
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
      in
      check "time span min_mtime excluded older files" (future_items = []);
      Unix.unlink (Filename.concat root1 "tiny.txt");
      Unix.unlink (Filename.concat root1 "big.txt");

      ignore
        (call_with_prompt_handler c "open_profile"
           (Json.Object [("name", Json.string "work")])
         |> expect_ok "reopen work profile");

      (* 10. Dangerous big-delete prompt flow: empty root1, reject prompt *)
      Unix.unlink (Filename.concat root1 "only_left.txt");
      Unix.unlink (Filename.concat root1 "only_right.txt");
      Unix.unlink (Filename.concat root1 "conflict.txt");
      Unix.unlink (Filename.concat root1 "skip_me.tmp");
      let scan3 =
        call_with_prompt_handler c "scan" (Json.Object []) |> expect_ok "scan 3"
      in
      let dangerous =
        Json.member "dangerous_paths" scan3
        |> Option.map Json.as_list |> Option.join |> Option.value ~default:[]
      in
      check "scan 3 flagged dangerous_paths" (dangerous <> []);

      let saw_big_del_prompt = ref false in
      let sync_aborted =
        call_with_prompt_handler c
          ~on_prompt:(fun data ->
            if Json.member "kind" data = Some (Json.String "confirm_big_deletes")
            then (
              saw_big_del_prompt := true;
              Some false)
            else Some false)
          "sync" (Json.Object [])
        |> expect_ok "sync rejected big deletes"
      in
      check "received confirm_big_deletes prompt" !saw_big_del_prompt;
      check "rejected sync marked aborted=true"
        (Json.member "aborted" sync_aborted = Some (Json.Bool true));
      check "root2 preserved after rejecting big deletes"
        (Sys.file_exists (Filename.concat root2 "only_left.txt"));

      (* 10b. Archive whole-file BLAKE3 integrity verification: flip 1 bit in an archive file *)
      ignore
        (call_with_prompt_handler c "close_profile" (Json.Object [])
         |> expect_ok "close_profile before corruption test");
      let arch_files =
        Sys.readdir unison_dir |> Array.to_list
        |> List.filter (fun f -> String.length f >= 2 && String.sub f 0 2 = "ar")
      in
      check "v24 BLAKE3 archive files exist on disk" (arch_files <> []);
      (match arch_files with
       | first_ar :: _ ->
           let ar_path = Filename.concat unison_dir first_ar in
           let ic = open_in_bin ar_path in
           let n = in_channel_length ic in
           let b = Bytes.create n in
           really_input ic b 0 n;
           close_in ic;
           (* Flip 1 bit near the end of the archive payload *)
           let flip_idx = max 0 (n - 40) in
           Bytes.set b flip_idx (Char.chr (Char.code (Bytes.get b flip_idx) lxor 0x01));
           let oc = open_out_bin ar_path in
           output_bytes oc b;
           close_out oc;
           ignore
             (call_with_prompt_handler c "open_profile"
                (Json.Object [("name", Json.string "work")])
              |> expect_ok "reopen work for corruption test");
           let corrupt_scan =
             call_with_prompt_handler c "scan" (Json.Object [])
           in
           expect_err "corrupted archive rejected by BLAKE3 integrity check" "fatal" corrupt_scan;
           let err_msg =
             Json.member "error" corrupt_scan
             |> Option.value ~default:Json.Null
             |> Json.member "message" |> Option.map Json.as_string |> Option.join
             |> Option.value ~default:""
           in
           check "corrupted archive error mentions BLAKE3 checksum mismatch"
             (let sub = "BLAKE3" in
              let sl = String.length sub and el = String.length err_msg in
              let found = ref false in
              for i = 0 to el - sl do
                if String.sub err_msg i sl = sub then found := true
              done;
              !found)
       | [] -> ());

      (* Independent pairs can retain decisions and stale-file checks across switches. *)
      let request method_name fields =
        call_with_prompt_handler c method_name (Json.Object fields) |> expect_ok method_name
      in
      let open_pair slot =
        let root suffix =
          let dir = Filename.concat tmp (Printf.sprintf "pair%d_%s" slot suffix) in
          Unix.mkdir dir 0o700;
          dir
        in
        let left = root "left" and right = root "right" in
        write_text (Filename.concat left "file.txt") "original";
        ignore (request "open_profile"
          ["session", Json.int slot; "keep_sessions", Json.bool (slot > 0);
           "root1", Json.string left; "root2", Json.string right]);
        ignore (request "scan" []);
        left, right
      in
      let _, first_right = open_pair 0 in
      ignore (request "set_direction"
        ["indices", Json.Array [Json.int 0]; "direction", Json.string "skip"]);
      let _, second_right = open_pair 1 in
      write_text (Filename.concat second_right "file.txt") "created after Compare";
      ignore (request "select_session" ["session", Json.int 0]);
      ignore (request "sync" []);
      check "retained skip decision survives switching pairs"
        (not (Sys.file_exists (Filename.concat first_right "file.txt")));
      ignore (request "select_session" ["session", Json.int 1]);
      let stale = request "sync" [] in
      check "retained scan reports changed destination"
        (match Json.member "failed" stale with Some (Json.Array (_ :: _)) -> true | _ -> false);
      check "changed destination survives retained sync"
        (read_text (Filename.concat second_right "file.txt") = "created after Compare");

      (* 11. Close profile, delete profile, quit *)
      ignore
        (call_with_prompt_handler c "close_profile" (Json.Object [])
         |> expect_ok "close_profile");
      ignore
        (call_with_prompt_handler c "delete_profile"
           (Json.Object [("name", Json.string "work")])
         |> expect_ok "delete_profile");
      ignore
        (call_with_prompt_handler c "quit" (Json.Object []) |> expect_ok "quit");

      close_out_noerr c.oc;
      close_in_noerr c.ic;
      let _, status = Unix.waitpid [] c.pid in
      check "IPC process exited cleanly with code 0" (status = Unix.WEXITED 0);

      Printf.printf "IPC integration tests: %d passed, %d failed\n%!" !passed
        !failed;
      if !failed > 0 then exit 1)

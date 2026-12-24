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

(* Recreate observable commit boundaries using two real archive generations.
   Each scan runs in a new process, so recovery cannot use cached archives.
   A file only on the left is a creation with the old generation and a
   deletion with the new one. Never propagate these proposed actions. *)
let test_archive_recovery unison_bin tmp =
  let dir name =
    let p = Filename.concat tmp name in
    Unix.mkdir p 0o700;
    p
  in
  let home = dir "recovery_home" and left = dir "recovery_left" and right = dir "recovery_right" in
  let scan_response () =
    let c = spawn_ipc unison_bin home in
    Fun.protect ~finally:(fun () ->
      close_out_noerr c.oc;
      close_in_noerr c.ic;
      check "recovery engine exits cleanly" (snd (Unix.waitpid [] c.pid) = Unix.WEXITED 0))
      (fun () ->
        ignore (call_with_prompt_handler c "open_profile"
          (Json.Object ["root1", Json.string left; "root2", Json.string right])
          |> expect_ok "open recovery pair");
        call_with_prompt_handler c "scan" (Json.Object []))
  in
  let scan () = scan_response () |> expect_ok "recovery scan" in
  let file root = Filename.concat root "marker.txt" in
  ignore (scan ());
  let names = Sys.readdir home |> Array.to_list |> List.filter (fun n -> Util.startswith n "ar") in
  check "one archive per recovery root" (List.length names = 2);
  let archive name = Filename.concat home name in
  let staged name = archive ("tm" ^ String.sub name 2 (String.length name - 2)) in
  let snapshot () = List.map (fun name -> read_text (archive name)) names in
  let old = snapshot () in
  List.iter (fun root -> write_text (file root) "marker") [left; right];
  ignore (scan ());
  let fresh = snapshot () in
  Unix.unlink (file right);
  let scenario label installed pending expect_new =
    List.iteri (fun i name ->
      let main = archive name in
      if installed < 0 then Unix.unlink main
      else write_text main (List.nth (if i < installed then fresh else old) i);
      if i < pending then write_text (staged name) (List.nth fresh i)) names;
    for attempt = 1 to 2 do
      let result = scan () in
      check (Printf.sprintf "%s, restart %d" label attempt)
        (Json.member "found_archives" result = Some (Json.Bool true) &&
         match Json.member "items" result with
         | Some (Json.Array [item]) ->
             Json.member "path" item = Some (Json.String "marker.txt") &&
             Json.member "direction" item = Some (Json.String
               (if expect_new then "right_to_left" else "left_to_right"))
         | _ -> false);
      check (label ^ " cleans up staged archives")
        (List.for_all (fun n -> not (Sys.file_exists (staged n) ||
          Sys.file_exists (archive n ^ ".install"))) names);
      check (label ^ " leaves both replicas untouched")
        (read_text (file left) = "marker" && not (Sys.file_exists (file right)))
    done
  in
  scenario "incomplete preparation" 0 1 false;
  scenario "complete preparation" 0 2 true;
  scenario "one main installed" 1 2 true;
  scenario "interrupted cleanup" 2 1 true;
  scenario "first commit without main archives" (-1) 2 true;

  (* A misplaced or damaged file at a current archive path must never
     silently turn the deletion above into a new file. *)
  let reject label message mains pending =
    List.iter2 (fun name data -> write_text (archive name) data) names mains;
    List.iter2 (fun name data ->
      match data with
      | None -> if Sys.file_exists (staged name) then Unix.unlink (staged name)
      | Some bytes -> write_text (staged name) bytes) names pending;
    let response = scan_response () in
    expect_err label "fatal" response;
    let error = Option.bind (Json.member "error" response) (Json.member "message") in
    check (label ^ " explains the problem")
      (match error with
       | Some (Json.String s) -> Util.findsubstring message s <> None
       | _ -> false);
    check (label ^ " preserves main archives") (snapshot () = mains);
    check (label ^ " preserves staged archives")
      (List.for_all2 (fun name data ->
        let path = staged name in
        (if Sys.file_exists path then Some (read_text path) else None) = data) names pending);
    check (label ^ " preserves replicas")
      (read_text (file left) = "marker" && not (Sys.file_exists (file right)))
  in
  let damage data =
    let b = Bytes.of_string data in
    Bytes.set b 0 'X';
    Bytes.to_string b
  in
  let different_format data =
    let body = String.sub data 0 (String.length data - Blake3.digest_length) in
    let _, rest = Util.splitAtChar body '\n' in
    let body = "Unison archive format 24\n" ^ Option.get rest in
    body ^ Blake3.string body
  in
  let none = [None; None] in
  reject "damaged format line" "BLAKE3 checksum mismatch" (List.map damage fresh) none;
  reject "foreign format at current path" "Archive format mismatch"
    (List.map different_format fresh) none;
  reject "exchanged archive files" "Archive root mismatch" (List.rev fresh) none;
  reject "main archives from distinct commits" "different commits"
    [List.hd fresh; List.nth old 1] none;
  let missing = archive (List.hd names) and remaining = archive (List.nth names 1) in
  Unix.unlink missing;
  let response = scan_response () in
  expect_err "single missing archive" "fatal" response;
  let error = Option.bind (Json.member "error" response) (Json.member "message") in
  check "missing archive identifies the file and advises preservation"
    (match error with
     | Some (Json.String s) ->
         Util.findsubstring (List.hd names) s <> None && Util.findsubstring "Preserve" s <> None
     | _ -> false);
  check "remaining archive preserved"
    (not (Sys.file_exists missing) && read_text remaining = List.nth old 1);
  reject "corrupt staged pair" "BLAKE3 checksum mismatch" old
    [Some (List.hd fresh); Some (damage (List.nth fresh 1))];
  reject "staged pair from distinct commits" "different commits" old
    [Some (List.hd fresh); Some (List.nth old 1)];
  (* Old-format filenames alone do not establish history. This simulates
     a change of format number using the fork's current naming scheme. *)
  let legacy = List.map2 (fun name data ->
    Unix.unlink (archive name);
    if Sys.file_exists (staged name) then Unix.unlink (staged name);
    let roots = List.nth (String.split_on_char '\n' data) 1 in
    let _, rest = Util.splitAtString roots "Archive for root " in
    let here, both = Util.splitAtString (Option.get rest) " synchronizing roots " in
    let filename version =
      let key = Printf.sprintf "%s;%s;%d" here (Option.get both) version in
      "ar" ^ String.sub (Blake3.to_hex (Blake3.string key)) 0 32
    in
    check "fixture reproduces current archive name" (filename 25 = name);
    let path = archive (filename 24) in
    write_text path "older state";
    path) names fresh in
  let first = scan () in
  check "other archive namespace gives first-sync direction"
    (Json.member "found_archives" first = Some (Json.Bool false) &&
     match Json.member "items" first with
     | Some (Json.Array [item]) -> Json.member "direction" item = Some (Json.String "left_to_right")
     | _ -> false);
  check "older archive namespace untouched" (List.for_all (fun p -> read_text p = "older state") legacy);
  check "first scan leaves replicas untouched"
    (read_text (file left) = "marker" && not (Sys.file_exists (file right)))

let test_drive_labels c tmp =
  let request method_name args = call_with_prompt_handler c method_name (Json.Object args) in
  let ok method_name args = request method_name args |> expect_ok ("drive label " ^ method_name) in
  let dir name =
    let path = Filename.concat tmp name in
    Unix.mkdir path 0o700;
    Fspath.toString (Fspath.canonize (Some path)) in
  let left = dir "label left" and right = dir "label right" in
  let roots r = ["root1", Json.string left; "root2", Json.string r] in
  let missing = {|[veloUnison missing drive 0000000000000]\:\test|} in
  ignore (ok "save_profile" (("name", Json.string "offline") :: roots missing));
  let profiles = ok "list_profiles" [] |> Json.member "profiles" |> Option.get |> Json.as_list |> Option.get in
  check "offline label stays editable and unchanged" (List.exists (fun p ->
    Json.member "roots" p = Some (Json.Array [Json.string left; Json.string missing]) &&
    Json.member "gui_compatible" p = Some (Json.Bool true)) profiles);
  let response = request "open_profile" ["name", Json.string "offline"] in
  expect_err "absent labeled drive" "fatal" response;
  check "missing label error identifies the problem"
    (match Option.bind (Json.member "error" response) (Json.member "message") with
     | Some (Json.String s) -> Util.startswith s "No mounted local drive"
     | _ -> false);
  (* Use only the test's own temporary directory. Set TEMP to a directory
     on a uniquely labeled drive to include a real transfer. *)
  let drives = System.windows_drive_labels () in
  match List.find_opt (fun (letter, _, _) -> letter = right.[0]) drives with
  | Some (_, label, _) when List.length (List.filter (fun (_, other, _) ->
      Unicode.normalize label = Unicode.normalize other) drives) = 1 ->
      let suffix p = String.sub p 1 (String.length p - 1) in
      let labeled = "[" ^ label ^ "]\\" ^ suffix right in
      expect_err "label and letter cannot select the same folder" "fatal"
        (request "open_profile" (roots ("[" ^ label ^ "]" ^ suffix left)));
      ignore (ok "save_profile" (("name", Json.string "portable") :: roots labeled));
      let opened = ok "open_profile" ["name", Json.string "portable"; "session", Json.int 0] in
      check "label opens the intended directory" (Json.member "root2" opened = Some (Json.string right));
      let file path = Filename.concat path "sample.txt" in
      write_text (file left) "portable";
      ignore (ok "scan" []);
      ignore (ok "open_profile" (["session", Json.int 1; "keep_sessions", Json.bool true] @ roots right));
      expect_err "letter cannot bypass label review locks" "fatal" (request "scan" []);
      ignore (ok "select_session" ["session", Json.int 0]);
      ignore (ok "sync" []);
      check "transfer to labeled drive" (Sys.file_exists (file right) && read_text (file right) = "portable");
      let alternate = "[" ^ String.uppercase_ascii label ^ "]" ^ suffix right in
      ignore (ok "open_profile" (roots alternate));
      let scan = ok "scan" [] in
      check "reopened drive uses the same history"
        (Json.member "found_archives" scan = Some (Json.Bool true) &&
         Json.member "items" scan = Some (Json.Array []));
      ignore (ok "open_profile" (roots right));
      ignore (ok "scan" []);
      ignore (ok "close_profile" [])
  | _ -> Printf.printf "Skipping drive label transfer (TEMP has no unique local label)\n%!"

(* Pipelining a request behind "sync" makes the first poll see it, before
   anything transfers, so these checks don't depend on timing. *)
(* A folder none of whose files could be copied leaves nothing behind. *)
let test_refused_folder c tmp =
  let ok method_name args =
    call_with_prompt_handler c method_name (Json.Object args) |> expect_ok ("refused folder " ^ method_name) in
  let dir path = Unix.mkdir path 0o700; path in
  let left = dir (Filename.concat tmp "refused_left") and right = dir (Filename.concat tmp "refused_right") in
  ignore (dir (Filename.concat left "photos"));
  ignore (dir (Filename.concat left "photos/raw"));
  let file = "photos/raw/a.txt" in
  let scan () =
    ignore (ok "open_profile" ["root1", Json.string left; "root2", Json.string right]);
    ok "scan" [] in
  write_text (Filename.concat left file) "one";
  ignore (scan ());
  write_text (Filename.concat left file) "changed after Compare";
  let result = ok "sync" [] in
  check "folder with a changed file fails"
    (match Json.member "failed" result with Some (Json.Array [_]) -> true | _ -> false);
  check "no empty folder is left behind" (not (Sys.file_exists (Filename.concat right "photos")));
  ignore (scan ());
  let result = ok "sync" [] in
  check "retry copies the folder"
    (Json.member "failed" result = Some (Json.Array []) &&
     read_text (Filename.concat right file) = "changed after Compare");
  ignore (ok "close_profile" [])

let test_compare_methods c tmp =
  let ok method_name args =
    call_with_prompt_handler c method_name (Json.Object args) |> expect_ok ("compare method " ^ method_name) in
  let count = ref 0 in
  (* A fresh pair without history for each case *)
  let pair () =
    incr count;
    let dir side =
      let path = Filename.concat tmp (Printf.sprintf "method%d_%s" !count side) in
      Unix.mkdir path 0o700; path in
    let left = dir "left" in (left, dir "right") in
  let put ?(time = 1_600_000_000.) root name text =
    let path = Filename.concat root name in
    write_text path text; Unix.utimes path time time in
  let scan ?(prefs = []) (left, right) =
    ignore (ok "open_profile"
      ["root1", Json.string left; "root2", Json.string right;
       "prefs", Json.Array (List.map Json.string ("times = true" :: prefs))]);
    match Json.member "items" (ok "scan" []) with Some (Json.Array l) -> l | _ -> [] in
  let failures result =
    match Json.member "failed" result with Some (Json.Array l) -> List.length l | _ -> -1 in
  let quick = ["matchbytime = true"] and full = ["fastcheck = false"] in

  let (left, right) as roots = pair () in
  List.iter (fun r -> Unix.mkdir (Filename.concat r "sub") 0o700) [left; right];
  put left "same" "one"; put right "same" "one";
  put left "sub/hidden" "abc"; put right "sub/hidden" "xyz";
  put left "size" "1"; put right "size" "22";
  put left "time" "p"; put right "time" "q" ~time:1_600_000_100.;
  put left "sheet.xls" "abc"; put right "sheet.xls" "xyz";
  put left "alone" "left only";
  let paths items = List.sort compare (List.filter_map (fun i ->
    match Json.member "path" i with Some (Json.String s) -> Some s | _ -> None) items) in
  check "time and size reads only files that can differ"
    (paths (scan ~prefs:quick roots) = ["alone"; "sheet.xls"; "size"; "time"]);
  check "automatic keeps files matched by time and size"
    (not (List.mem "sub/hidden" (paths (scan roots))));
  check "file content finds a difference that time and size hid"
    (List.mem "sub/hidden" (paths (scan ~prefs:(full @ quick) roots))
     && not (List.mem "same" (paths (scan ~prefs:full roots))));

  (* The contents of a matched file are unknown, but later edits are not. *)
  let (left, right) as roots = pair () in
  List.iter (fun name -> put left name "one"; put right name "one")
    ["edit"; "stale"; "touched"; "remove"];
  check "matched files need no action" (scan ~prefs:quick roots = []);
  List.iter (fun name -> put left name "two" ~time:1_600_000_200.) ["edit"; "stale"];
  put left "touched" "one" ~time:1_600_000_200.;
  Sys.remove (Filename.concat left "remove");
  check "changes after a match are found" (List.length (scan ~prefs:quick roots) = 4);
  put right "stale" "new" ~time:1_600_000_300.;
  put right "remove" "new" ~time:1_600_000_300.;
  check "edits after Compare are kept" (failures (ok "sync" []) = 2);
  check "only unedited files were replaced"
    (read_text (Filename.concat right "edit") = "two"
     && read_text (Filename.concat right "stale") = "new"
     && read_text (Filename.concat right "remove") = "new");
  check "edits on both sides become conflicts" (List.length (scan ~prefs:quick roots) = 2);

  (* Compare does not read what only one side has. Changing the contents but
     not the time or size afterwards shows that: Sync would refuse if Compare
     had read the file, and otherwise copies what is there now. *)
  let (left, right) as roots = pair () in
  List.iter (fun d -> Unix.mkdir (Filename.concat left d) 0o700) ["new"; "new/deep"];
  let alone = ["top"; "new/a"; "new/deep/b"] in
  List.iter (fun name -> put left name "one") alone;
  put left "late" "one"; put right "back" "one";
  check "files on one side are found" (paths (scan ~prefs:quick roots) = ["back"; "late"; "new"; "top"]);
  List.iter (fun name -> put left name "two") alone;
  put left "late" "changed" ~time:1_600_000_200.;
  check "a file edited after Compare is not copied" (failures (ok "sync" []) = 1);
  check "files on one side are copied without reading them first"
    (List.for_all (fun name -> read_text (Filename.concat right name) = "two") alone
     && read_text (Filename.concat left "back") = "one"
     && not (Sys.file_exists (Filename.concat right "late")));
  check "copied files are up to date" (paths (scan ~prefs:quick roots) = ["late"]);
  put right "new/deep/b" "edited" ~time:1_600_000_300.;
  Sys.remove (Filename.concat left "top");
  check "changes after such a copy are found"
    (paths (scan ~prefs:quick roots) = ["late"; "new/deep/b"; "top"]);
  check "and synchronized" (failures (ok "sync" []) = 0
    && read_text (Filename.concat left "new/deep/b") = "edited"
    && not (Sys.file_exists (Filename.concat right "top")));

  (* A folder on both sides is reviewed as separate items below it. *)
  let (left, right) as roots = pair () in
  List.iter (fun d -> Unix.mkdir (Filename.concat left d) 0o700) ["both"; "both/new"; "both2"];
  List.iter (fun d -> Unix.mkdir (Filename.concat right d) 0o700) ["both"; "both2"];
  List.iter (fun name -> put left name "one") ["both/a"; "both/new/b"; "both2/c"];
  put right "both/gone" "one";
  check "a shared folder is reviewed by its contents"
    (paths (scan roots) = ["both/a"; "both/gone"; "both/new"; "both2/c"]);
  let excluded = ok "ignore" ["path", Json.string "both"; "mode", Json.string "path"] in
  check "excluding a folder removes everything below it"
    (match Json.member "items" excluded with
     | Some (Json.Array l) -> paths l = ["both2/c"] | _ -> false);
  check "an excluded folder is not synchronized"
    (failures (ok "sync" []) = 0
     && Sys.file_exists (Filename.concat right "both2/c")
     && not (Sys.file_exists (Filename.concat right "both/a"))
     && not (Sys.file_exists (Filename.concat right "both/new"))
     && not (Sys.file_exists (Filename.concat left "both/gone")));

  let (left, right) as roots = pair () in
  put left "a" "one"; put right "a" "one" ~time:1_600_003_600.;
  put left "b" "one"; put right "b" "one" ~time:(1_600_000_000. -. 16201.);
  put left "c" "one"; put right "c" "one" ~time:1_600_007_200.;
  check "shifted times are differences by default" (List.length (scan roots) = 3);
  check "an ignored time shift matches both ways"
    (paths (scan ~prefs:["timeshift = 1, 4:30"] roots) = ["c"]);
  let (left, right) as roots = pair () in
  put left "a" "one"; put right "a" "two" ~time:1_600_003_600.;
  check "a shifted time does not hide different contents"
    (List.length (scan ~prefs:["timeshift = 1"] roots) = 1);
  check "time and size accepts the shift"
    (scan ~prefs:("timeshift = 1" :: quick) roots = []);
  ignore (ok "close_profile" []);

  let save args =
    call_with_prompt_handler c "save_profile" (Json.Object
      (["name", Json.string "method"; "overwrite", Json.bool true;
        "pairs", Json.Array [Json.Object ["left", Json.string left; "right", Json.string right]]] @ args)) in


  List.iter (fun (name, line) ->
    ignore (expect_ok "save method" (save ["compare_by", Json.string name; "time_shift", Json.string "1, 4:30"]));
    let entry = match Json.member "profiles" (ok "list_profiles" []) with
      | Some (Json.Array l) -> List.find (fun p -> Json.member "name" p = Some (Json.String "method")) l
      | _ -> Json.Null in
    check ("saved comparison method " ^ line)
      (Json.member "compare_by" entry = Some (Json.String name)
       && Json.member "time_shift" entry = Some (Json.String "1, 4:30")
       && Json.member "gui_compatible" entry = Some (Json.Bool true)))
    ["automatic", "default"; "time_size", "matchbytime"; "content", "fastcheck"];
  List.iter (fun args ->
    check "invalid comparison setting refused"
      (Json.member "error" (save args) <> None))
    [["time_shift", Json.string "1:99"]; ["time_shift", Json.string "25"];
     ["time_shift", Json.string "1\nroot = x"]; ["compare_by", Json.string "size"]];
  ignore (ok "delete_profile" ["name", Json.string "method"])

(* The bin's entries for items that were below [tmp]: original path, place in
   the bin and description file. Others belong to the user. *)
let recycled_from tmp =
  let marker = String.lowercase_ascii (Filename.basename tmp) in
  let contains s sub =
    let n = String.length sub in
    let rec at i = i + n <= String.length s && (String.sub s i n = sub || at (i + 1)) in
    at 0 in
  let bin = String.sub tmp 0 2 ^ "\\$Recycle.Bin" in
  (* Sys.readdir aborts OCaml 5.5 on another user's folder there *)
  let list d = match Unix.opendir d with
    | exception Unix.Unix_error _ -> []
    | h -> Fun.protect ~finally:(fun () -> Unix.closedir h) (fun () ->
        let rec go l = match Unix.readdir h with
          | "." | ".." -> go l | n -> go (n :: l) | exception End_of_file -> l
          (* A name of the user's that isn't valid Unicode *)
          | exception Sys_error _ -> go l in
        go []) in
  List.concat_map (fun user ->
    let dir = Filename.concat bin user in
    List.filter_map (fun name ->
      if String.length name < 3 || String.sub name 0 2 <> "$I" then None else
      let info = Filename.concat dir name in
      match read_text info with
      | exception Sys_error _ -> None
      | text ->
          (* UTF-16 after a 28-byte header. The test's names are ASCII. *)
          let path = String.concat "" (List.filter_map (fun i ->
            let c = text.[28 + 2 * i] in
            if c = '\000' then None else Some (String.make 1 c))
            (List.init (max 0 ((String.length text - 28) / 2)) Fun.id)) in
          if contains (String.lowercase_ascii path) marker then
            Some (path, Filename.concat dir ("$R" ^ String.sub name 2 (String.length name - 2)), info)
          else None) (list dir)) (list bin)

let empty_test_bin tmp =
  List.iter (fun (_, item, info) ->
    if Sys.file_exists item then Unix.chmod item 0o666;
    rm_rf item; Sys.remove info) (recycled_from tmp)

let test_recycle_bin c tmp unison_dir =
  let (/) = Filename.concat in
  let call name args = call_with_prompt_handler c name (Json.Object args) in
  let ok name args = expect_ok ("recycle " ^ name) (call name args) in
  let put path text = write_text path text; Unix.utimes path 1_600_000_000. 1_600_000_000. in
  let count = ref 0 in
  let pair () =
    incr count;
    let dir side = let p = tmp / Printf.sprintf "bin%d_%s" !count side in Unix.mkdir p 0o700; p in
    let left = dir "left" in
    (* Emptying a folder would ask first *)
    put (left / "stay") "stay";
    left, dir "right" in
  let scanned = ref Json.Null in
  let on = "recyclebin = true" in
  let open_ prefs (left, right) =
    call "open_profile" ["root1", Json.string left; "root2", Json.string right;
      "prefs", Json.Array (List.map Json.string ("times = true" :: prefs))] in
  let scan prefs roots =
    ignore (expect_ok "recycle open" (open_ prefs roots));
    scanned := ok "scan" [];
    match Json.member "items" !scanned with Some (Json.Array l) -> l | _ -> [] in
  let text name item = match Json.member name item with Some (Json.String s) -> s | _ -> "" in
  let number name v = match Json.member name v with Some (Json.Int n) -> Int64.to_int n | _ -> 0 in
  let discards ?(dir = "left_to_right") item =
    match Option.bind (Json.member "discards" item) (Json.member dir) with
    | Some d -> number "bin" d, number "folder" d, number "permanent" d
    | None -> 0, 0, 0 in
  let review items = List.sort compare (List.map (fun i -> text "path" i, discards i) items) in
  (* Recycled, kept in the folder, and the errors *)
  let sync () =
    let r = ok "sync" [] in
    number "recycled" r, number "kept_in_folder" r,
    match Json.member "failed" r with
    | Some (Json.Array l) -> List.map (text "error") l | _ -> [] in
  let mentions sub s =
    let n = String.length sub in
    let rec at i = i + n <= String.length s && (String.sub s i n = sub || at (i + 1)) in at 0 in
  let settle roots = ignore (scan [on] roots); ignore (sync ()) in
  let from_bin path =
    let same (p, _, _) = Filename.basename p = Filename.basename path
      && Filename.basename (Filename.dirname p) = Filename.basename (Filename.dirname path) in
    List.filter same (recycled_from tmp) in
  let kept path = match from_bin path with [_, item, _] -> Some item | _ -> None in

  (* Portable: the setting is stored, and changes nothing elsewhere *)
  let save extra = call "save_profile" (["name", Json.string "bin"; "root1", Json.string tmp;
    "root2", Json.string (tmp / "x"); "overwrite", Json.bool true] @ extra) in
  let saved extra = ignore (expect_ok "save" (save extra));
    match Json.member "profiles" (ok "list_profiles" []) with
    | Some (Json.Array l) -> List.find (fun p -> text "name" p = "bin") l | _ -> Json.Null in
  check "recycle bin: not decided in old jobs"
    (Json.member "recycle_bin" (saved []) = Some Json.Null);
  let p = saved ["recycle_bin", Json.bool true; "recycle_folder", Json.string "D:\\Old files"] in
  check "recycle bin: setting is stored" (Json.member "recycle_bin" p = Some (Json.Bool true)
    && text "recycle_folder" p = "D:\\Old files" && Json.member "gui_compatible" p = Some (Json.Bool true));
  check "recycle bin: off is stored"
    (Json.member "recycle_bin" (saved ["recycle_bin", Json.bool false]) = Some (Json.Bool false));
  ignore (ok "delete_profile" ["name", Json.string "bin"]);

  let (left, right) as roots = pair () in
  put (left / "f") "old"; settle roots;
  Sys.remove (left / "f");
  let items = scan [] roots in
  check "recycle bin: off by default" (List.for_all (fun i -> Json.member "discards" i = None) items);
  let items = scan [on] roots in
  let limit = Option.bind (Json.member "recycle_bins" !scanned) (Json.member "root2") in
  match limit with
  | None | Some Json.Null ->
      check "recycle bin: deleted for good without one" (review items = ["f", (0, 0, 1)]
        && sync () = (0, 0, []) && not (Sys.file_exists (right / "f")));
      if Sys.win32 then print_endline "SKIP: no Recycle Bin for the temporary directory"
  | Some limit ->
  let limit = Option.get (Json.as_int64 limit) in
  Fun.protect ~finally:(fun () -> empty_test_bin tmp) (fun () ->
    check "recycle bin: deletion reviewed" (review items = ["f", (1, 0, 0)]);
    check "recycle bin: deletion" (sync () = (1, 0, []) && not (Sys.file_exists (right / "f"))
      && Option.map read_text (kept (right / "f")) = Some "old");
    check "recycle bin: deletion settles" (scan [on] roots = []);
    put (left / "skipped") "new";
    ignore (scan [on] roots);
    ignore (ok "set_direction" ["indices", Json.Array [Json.int 0]; "direction", Json.string "skip"]);
    check "recycle bin: skipping everything counts nothing" (sync () = (0, 0, []));

    let (left, right) as roots = pair () in
    List.iter (fun (n, t) -> put (left / n) t)
      ["change", "before"; "turn", "file"; "ro", "read"; "page.htm", "page"];
    List.iter (fun d -> Unix.mkdir (left / d) 0o700) ["dir"; "dir/sub"; "page_files"; "into"];
    put (left / "dir/sub/x") "deep"; put (left / "page_files/i") "img"; put (left / "into/y") "inner";
    settle roots;
    put (right / "dir/note.skip") "ignored";
    Unix.chmod (right / "ro") 0o444;
    write_text (left / "change") "after!"; Sys.remove (left / "turn"); Unix.mkdir (left / "turn") 0o700;
    put (left / "turn/z") "now a folder"; rm_rf (left / "ro"); Sys.remove (left / "page.htm");
    rm_rf (left / "dir"); rm_rf (left / "into"); put (left / "into") "now a file";
    put (left / "new") "new";
    let prefs = [on; "ignore = Name *.skip"; "perms = 0"] in
    check "recycle bin: mixed review" (review (scan prefs roots)
      = ["change", (1, 0, 0); "dir", (1, 0, 0); "into", (1, 0, 0); "new", (0, 0, 0);
         "page.htm", (1, 0, 0); "ro", (1, 0, 0); "turn", (1, 0, 0)]);
    let r, _, errors = sync () in
    List.iter prerr_endline errors;
    check "recycle bin: mixed sync" (r = 6 && errors = []
      && read_text (right / "change") = "after!" && read_text (right / "turn/z") = "now a folder"
      && read_text (right / "into") = "now a file" && not (Sys.file_exists (right / "dir")));
    let old name = kept (right / name) in
    check "recycle bin: old versions" (Option.map read_text (old "change") = Some "before"
      && Option.map read_text (old "turn") = Some "file"
      && Option.map (fun d -> read_text (d / "y")) (old "into") = Some "inner"
      && Option.map (fun d -> read_text (d / "sub/x") ^ read_text (d / "note.skip")) (old "dir")
         = Some "deepignored");
    check "recycle bin: companion folder stays" (Sys.file_exists (right / "page_files/i"));
    check "recycle bin: mixed settles" (scan prefs roots = []);

    (* The other side, and the opposite direction of the same item *)
    write_text (right / "change") "from the right";
    let items = scan prefs roots in
    check "recycle bin: replacing on the left" (List.map (discards ~dir:"right_to_left") items = [1, 0, 0]);
    check "recycle bin: replaced on the left" (sync () = (1, 0, [])
      && Option.map read_text (kept (left / "change")) = Some "after!");

    (* A rename with changes inside *)
    let (left, right) as roots = pair () in
    Unix.mkdir (left / "a") 0o700;
    List.iter (fun n -> put (left / "a" / n) (n ^ n)) ["1"; "2"; "3"; "4"; "5"];
    settle roots;
    Sys.rename (left / "a") (left / "b");
    write_text (left / "b/1") "edited"; Sys.remove (left / "b/2");
    let prefs = [on; "moves-experimental = true"] in
    check "recycle bin: rename reviewed" (review (scan prefs roots) = ["a", (2, 0, 0)]);
    check "recycle bin: rename" (sync () = (2, 0, [])
      && Option.map read_text (kept (right / "b/1")) = Some "11"
      && Option.map read_text (kept (right / "b/2")) = Some "22"
      && from_bin (right / "a") = [] && scan prefs roots = []);

    (* In use: nothing may be lost, and a retry must work *)
    let (left, right) as roots = pair () in
    put (left / "gone") "gone"; put (left / "edit") "edit"; settle roots;
    Sys.remove (left / "gone"); write_text (left / "edit") "newer";
    ignore (scan [on] roots);
    let busy = List.map (fun n -> Unix.openfile (right / n) [Unix.O_RDONLY] 0) ["gone"; "edit"] in
    let r, _, errors = sync () in
    List.iter Unix.close busy;
    check "recycle bin: files in use" (r = 0 && List.length errors = 2
      && List.for_all (mentions "open in another program") errors
      && read_text (right / "gone") = "gone" && read_text (right / "edit") = "edit");
    check "recycle bin: no record stays"
      (not (Array.exists (String.starts_with ~prefix:"replacing.") (Sys.readdir unison_dir)));
    check "recycle bin: retried" (List.length (scan [on] roots) = 2 && sync () = (2, 0, [])
      && read_text (right / "edit") = "newer");

    (* Too big. Sparse, and equal by time and size, so nothing is read. *)
    let huge path =
      put path "";
      Sys.command (Printf.sprintf "fsutil sparse setflag %s >NUL 2>&1" (Filename.quote path)) = 0
      && (Unix.LargeFile.truncate path (Int64.add limit (Int64.div limit 10L));
          Unix.utimes path 1_600_000_000. 1_600_000_000.; true) in
    let (left, right) as roots = pair () in
    Unix.mkdir (left / "d") 0o700; put (left / "d/x") "x"; settle roots;
    if List.for_all huge [left / "huge"; right / "huge"; right / "d/h.skip"]
    then begin
      let prefs = [on; "matchbytime = true"; "ignore = Name *.skip"] in
      ignore (scan prefs roots);
      Sys.remove (left / "huge"); rm_rf (left / "d");
      check "recycle bin: too big reviewed"
        (review (scan prefs roots) = ["d", (1, 0, 0); "huge", (0, 0, 1)]);
      (* Deleting it would read all of it first *)
      ignore (ok "set_direction" ["indices", Json.Array [Json.int 1]; "direction", Json.string "skip"]);
      let r, _, errors = sync () in
      check "recycle bin: ignored files make it too big" (r = 0 && List.length errors = 1
        && List.for_all (mentions "too big") errors && Sys.file_exists (right / "d/h.skip")
        && Sys.file_exists (right / "d/x"));
      let keep = tmp / "keep" in
      let into folder = ("recyclefolder = " ^ folder) :: prefs in
      let refused prefs = ignore (expect_ok "open" (open_ prefs roots));
        Json.member "error" (call "scan" []) <> None in
      check "recycle bin: folder must exist" (refused (into keep));
      check "recycle bin: folder must be outside" (refused (into (right / "d")) && refused (into tmp));
      Unix.mkdir keep 0o700;
      check "recycle bin: folder reviewed"
        (review (scan (into keep) roots) = ["d", (1, 0, 0); "huge", (0, 1, 0)])
    end else print_endline "SKIP: no sparse files";

    (* The process ended after the old version was moved away *)
    let (left, right) as roots = pair () in
    put (left / "doc") "one"; settle roots;
    write_text (left / "doc") "two!";
    let staged = right / ".unison.doc.0123.unison.tmp" in
    write_text staged "two!"; Unix.utimes staged 1_600_000_100. 1_600_000_100.;
    let archives = Array.to_list (Sys.readdir unison_dir)
      |> List.filter (String.starts_with ~prefix:"ar") in
    let slash = String.map (function '\\' -> '/' | c -> c) in
    let record time = Printf.sprintf "%S %S %S\n" (slash (right / "doc")) (slash staged)
      (Printf.sprintf "file 4 %s" time) in
    (* Only this pair's archive hashes matter. The others see no target gap
       because their roots are never opened again. *)
    let write time = List.iter (fun a -> write_text
      (unison_dir / ("replacing." ^ String.sub a 2 (String.length a - 2))) (record time)) archives in
    Sys.remove (right / "doc"); write "1600000999";
    check "recycle bin: a changed copy isn't used"
      (List.exists (fun i -> text "direction" i = "conflict") (scan [on] roots)
       && not (Sys.file_exists (right / "doc")));
    write "1600000100";
    ignore (scan [on] roots);
    check "recycle bin: interrupted replacement is finished"
      (read_text (right / "doc") = "two!" && not (Sys.file_exists staged));
    Array.iter (fun n -> if String.starts_with ~prefix:"replacing." n then Sys.remove (unison_dir / n))
      (Sys.readdir unison_dir);
    ignore (ok "close_profile" []))

(* What the review can list of a folder, against what is on disk *)
let test_list_folder c tmp =
  let request name args = call_with_prompt_handler c name (Json.Object args) in
  let ok name args = request name args |> expect_ok ("list folder " ^ name) in
  let (/) = Filename.concat in
  let dir name = let p = tmp / name in Unix.mkdir p 0o700; p in
  let left = dir "list_left" and right = dir "list_right" in
  let folder path = Unix.mkdir (left / path) 0o700 in
  let fill path n = for i = 1 to n do
    write_text (left / path / Printf.sprintf "f%04d" i) "x" done in
  folder "a"; fill "a" 1100;
  folder "b"; List.iter (fun d -> folder ("b" / d); fill ("b" / d) 100) ["Sub2"; "sub0"; "sub1"];
  folder "c"; fill "c" 50; folder "c/deep"; fill "c/deep" 3; folder "c/same"; fill "c/same" 4;
  write_text (left / "keep") "x";
  let compare_roots ?(prefs = []) args =
    ignore (ok "open_profile" (["root1", Json.string left; "root2", Json.string right;
      "prefs", Json.Array (List.map Json.string prefs)] @ args));
    match Json.member "items" (ok "scan" []) with Some (Json.Array l) -> l | _ -> [] in
  let text key v = match Json.member key v with Some (Json.String s) -> s | _ -> "" in
  let int key v = match Json.member key v with Some (Json.Int n) -> Int64.to_int n | _ -> 0 in
  let list ?(side = "root2") ?(more = []) index path =
    ["index", Json.int index; "side", Json.string side; "path", Json.string path] @ more in
  let page args =
    let r = ok "list_folder" args in
    (match Json.member "entries" r with Some (Json.Array l) -> l | _ -> []), int "total" r in
  (* Every file and folder in the item, asked for a few at a time *)
  let rec tree ?side ~limit index path =
    let rec pages offset =
      let l, total = page (list ?side index path
        ~more:["offset", Json.int offset; "limit", Json.int limit]) in
      if l = [] || offset + List.length l >= total then l
      else l @ pages (offset + List.length l) in
    List.concat_map (fun e ->
      let p = if path = "" then text "name" e else path ^ "/" ^ text "name" e in
      let below = if text "type" e = "dir" then tree ?side ~limit index p else [] in
      check ("item_count of " ^ p) (int "item_count" e = 1 + List.length below);
      p :: below) (pages 0) in
  let rec disk root path =
    Sys.readdir (root / path) |> Array.to_list |> List.concat_map (fun n ->
      let p = if path = "" then n else path ^ "/" ^ n in
      if Sys.is_directory (root / p) then p :: disk root p else [p]) in
  let same ?side ~limit index root item =
    let listed = tree ?side ~limit index "" in
    List.sort compare listed = List.sort compare (disk (root / item) "") in
  let index name items =
    let rec at n = function
      | [] -> -1 | i :: _ when text "path" i = name -> n | _ :: l -> at (n + 1) l in at 0 items in

  let created = compare_roots [] in
  check "new folder is listed completely"
    (same ~side:"root1" ~limit:10000 (index "a" created) left "a"
     && same ~side:"root1" ~limit:7 (index "b" created) left "b");
  let l, _ = page (list ~side:"root1" (index "b" created) "") in
  check "new entries say so" (List.map (text "status") l = ["created"; "created"; "created"]);
  ignore (ok "sync" []);

  List.iter (fun d -> rm_rf (left / d)) ["a"; "b"; "c"];
  write_text (right / "c/f0001") "edited";
  write_text (right / "c/new") "new";
  Sys.remove (right / "c/f0002");
  write_text (right / "c/deep/f0001") "edited too";
  let items = compare_roots [] in
  let a = index "a" items and b = index "b" items and cc = index "c" items in
  check "deleted folder is listed completely" (same ~limit:400 a right "a" && same ~limit:40 b right "b");
  check "changed folder is listed with its unchanged contents" (same ~limit:9 cc right "c");
  let l, total = page (list b "") in
  check "names are in the engine's order" (* Case counts on Linux *)
    (List.map (text "name") l = (if Sys.win32 then ["sub0"; "sub1"; "Sub2"] else ["Sub2"; "sub0"; "sub1"])
     && total = 3);
  let l, total = page (list a "") in
  check "a page has 1,000 entries by default" (List.length l = 1000 && total = 1100);
  check "a page past the end is empty" (page (list a "" ~more:["offset", Json.int 1100]) = ([], 1100));
  let l, _ = page (list cc "") in
  let status name = List.find_opt (fun e -> text "name" e = name) l |> Option.map (text "status") in
  check "changes are marked"
    (List.map status ["f0001"; "f0002"; "f0003"; "new"; "deep"; "same"]
     = [Some "modified"; None; Some ""; Some "created"; Some "modified"; Some ""]);
  List.iter (fun (what, args) -> expect_err what "invalid_params" (request "list_folder" args))
    [ "index out of range", list 99 ""; "negative index", list (-1) "";
      "unknown side", list ~side:"left" a ""; "deleted side", list ~side:"root1" a "";
      "missing folder", list a "none"; "file", list a "f0001"; "outside", list a "../b";
      "negative offset", list a "" ~more:["offset", Json.int (-1)];
      "empty page", list a "" ~more:["limit", Json.int 0];
      "page too long", list a "" ~more:["limit", Json.int 10001] ];
  ignore (ok "set_direction" ["indices", Json.Array [Json.int cc]; "direction", Json.string "left_to_right"]);
  check "a new direction doesn't change the listing" (same ~limit:100 cc right "c");
  (* The scan keeps its answer. Sync is what checks the disk again. *)
  write_text (right / "c/late") "after Compare";
  check "the listing belongs to the comparison"
    (not (List.mem "late" (tree ~limit:100 cc "")));
  Sys.remove (right / "c/late");

  (* Another scan in between *)
  let left2 = dir "list_left2" and right2 = dir "list_right2" in
  Unix.mkdir (left2 / "other") 0o700; write_text (left2 / "other/one") "x";
  ignore (compare_roots ["session", Json.int 0]);
  ignore (ok "open_profile" ["session", Json.int 1; "keep_sessions", Json.bool true;
    "root1", Json.string left2; "root2", Json.string right2]);
  ignore (ok "scan" []);
  check "second session lists its own folder" (tree ~side:"root1" ~limit:10 0 "" = ["one"]);
  ignore (ok "select_session" ["session", Json.int 0]);
  check "selecting a session lists its folders" (same ~limit:40 b right "b");
  ignore (ok "close_profile" []);
  expect_err "no comparison" "invalid_state" (request "list_folder" (list 0 ""));

  (* A renamed folder is listed where it keeps its old name *)
  ignore (compare_roots []);
  ignore (ok "set_direction" ["indices", Json.Array [Json.int a; Json.int b; Json.int cc];
    "direction", Json.string "right_to_left"]);
  ignore (ok "sync" []);
  Sys.rename (left / "b") (left / "renamed");
  (match compare_roots ~prefs:["moves-experimental = true"] [] with
   | [item] ->
       check "rename found" (text "path" item = "b");
       check "renamed folder is listed" (same ~limit:40 0 right "b")
   | l -> check (Printf.sprintf "one rename, not %d items" (List.length l)) false);
  ignore (ok "close_profile" [])

(* Files that a deletion removes although the review doesn't show them *)
let test_count_excluded c tmp =
  let request name args = call_with_prompt_handler c name (Json.Object args) in
  let ok name args = request name args |> expect_ok ("excluded " ^ name) in
  let (/) = Filename.concat in
  let dir name = let p = tmp / name in Unix.mkdir p 0o700; p in
  let left = dir "excluded_left" and right = dir "excluded_right" in
  let mkdir p = Unix.mkdir p 0o700 in
  let review ?(ignored = ["Name *.tmp"; "Name cache"; "Path d/only"]) () =
    ignore (ok "open_profile" ["root1", Json.string left; "root2", Json.string right;
      "prefs", Json.Array (List.map (fun i -> Json.string ("ignore = " ^ i)) ignored)]);
    match Json.member "items" (ok "scan" []) with Some (Json.Array l) -> l | _ -> [] in
  mkdir (left / "d"); mkdir (left / "d/sub"); mkdir (left / "e");
  List.iter (fun f -> write_text (left / f) "x") ["d/a"; "d/sub/b"; "d/late.bak"; "e/f"; "file"; "keep"];
  ignore (review ()); ignore (ok "sync" []);
  List.iter (fun d -> mkdir (right / d)) ["d/cache"; "d/cache/deep"; "d/only"];
  List.iter (fun f -> write_text (right / f) "mine")
    ["d/note.tmp"; "d/cache/one"; "d/cache/deep/two"; "d/sub/x.tmp"];
  (* An old temporary file of the engine. Counting must not remove it. *)
  let temp = right / "d/cache/.unison.old.0123456789abcdef0123456789abcdef.unison.tmp" in
  write_text temp "mine"; Unix.utimes temp 1_500_000_000. 1_500_000_000.;
  rm_rf (left / "d"); rm_rf (left / "e"); Sys.remove (left / "file");
  (* d/late.bak was synchronized before it was excluded *)
  let items = review ~ignored:["Name *.tmp"; "Name cache"; "Path d/only"; "Name *.bak"] () in
  let index name =
    let rec at n = function
      | [] -> -1
      | i :: _ when Json.member "path" i = Some (Json.String name) -> n
      | _ :: l -> at (n + 1) l in at 0 items in
  let args ?(more = []) l = ("folders", Json.Array (List.map (fun (i, side) ->
    Json.Object ["index", Json.int i; "side", Json.string side]) l)) :: more in
  let counts ?more l = match Json.member "folders" (ok "count_excluded" (args ?more l)) with
    | Some (Json.Array l) -> List.map (fun f -> Json.member "count" f, Json.member "complete" f) l
    | _ -> [] in
  let is n complete = Some (Json.int n), Some (Json.bool complete) in
  let d = index "d", "root2" in
  let before = Sys.readdir (right / "d/cache") in
  let found = counts [d; index "e", "root2"; index "file", "root2"; index "d", "root1"] in
  check "excluded files are counted with what is in excluded folders"
    (found = [is 8 true; is 0 true; is 0 true; is 0 true]);
  let entries = match List.nth items (index "d") |> Json.member "root2" with
    | Some r -> Json.member "item_count" r | None -> None in
  let rec on_disk p = if Sys.is_directory p
    then Array.fold_left (fun n f -> n + on_disk (p / f)) 1 (Sys.readdir p) else 1 in
  check "with the item's own count that is all there is"
    (entries = Some (Json.int (on_disk (right / "d") - 8)));
  check "counting removes nothing" (Sys.readdir (right / "d/cache") = before && Sys.file_exists temp);
  check "no time left" (counts [d] ~more:["timeout_ms", Json.int 0] = [is 0 false]);
  check "nothing to count" (counts [] = []);
  List.iter (fun (what, args) -> expect_err what "invalid_params" (request "count_excluded" args))
    [ "no folders", []; "unknown item", args [99, "root2"]; "unknown side", args [fst d, "right"];
      "too much time", args [d] ~more:["timeout_ms", Json.int 30001] ];
  ignore (ok "sync" []);
  check "and all of it is deleted" (not (Sys.file_exists (right / "d")));
  ignore (ok "close_profile" []);
  expect_err "no comparison to count in" "invalid_state" (request "count_excluded" (args [d]))

let test_moves c tmp =
  let ok method_name args =
    call_with_prompt_handler c method_name (Json.Object args) |> expect_ok ("move " ^ method_name) in
  let count = ref 0 in
  let (/) = Filename.concat in
  let put ?(time = 1_600_000_000.) path text = write_text path text; Unix.utimes path time time in
  let mkdir path = Unix.mkdir path 0o700 in
  let id path = (Unix.LargeFile.stat path).st_ino in
  let moves = "moves-experimental = true" in
  let scan prefs (left, right) =
    ignore (ok "open_profile"
      ["root1", Json.string left; "root2", Json.string right;
       "prefs", Json.Array (List.map Json.string ("times = true" :: prefs))]);
    match Json.member "items" (ok "scan" []) with Some (Json.Array l) -> l | _ -> [] in
  let failures () =
    match Json.member "failed" (ok "sync" []) with Some (Json.Array l) -> List.length l | _ -> -1 in
  let text name item = match Json.member name item with Some (Json.String s) -> s | _ -> "" in
  let status side item = Option.fold ~none:"" ~some:(text "status") (Json.member side item) in
  let target side item = Option.fold ~none:"" ~some:(text "moved_path") (Json.member side item) in
  let paths items = List.sort compare (List.map (text "path") items) in
  let copies_nothing item = match Json.member "size_bytes" item with
    | None | Some (Json.Int 0L) -> true | _ -> false in

  List.iter (fun (mode, prefs) ->
    let check name = check (mode ^ ": " ^ name) in
    (* A synchronized pair: two files that look the same but for their
       contents, and a folder. The second round lets both histories settle. *)
    let pair () =
      incr count;
      let dir side = let p = tmp / Printf.sprintf "moves%d_%s" !count side in mkdir p; p in
      let (left, right) as roots = (dir "left", dir "right") in
      List.iter (fun r ->
        put (r / "a") "AAAA"; put (r / "b") "BBBB";
        List.iter (fun d -> mkdir (r / d)) ["Photos"; "Photos/raw"; "Photos/raw/deep"];
        put (r / "Photos/1") "1111"; put (r / "Photos/raw/deep/2") "2222") [left; right];
      put (left / "late") "late";
      ignore (scan prefs roots); check "first sync" (failures () = 0);
      check "nothing left to do" (scan prefs roots = []);
      roots in
    let on = moves :: prefs in

    let (left, right) as roots = pair () in
    let before = id (right / "Photos/raw/deep/2") in
    Sys.rename (left / "Photos") (left / "Pictures");
    Sys.rename (left / "late") (left / "Photos.txt");
    check "without the setting a rename is a deletion and a new folder"
      (paths (scan prefs roots) = ["Photos"; "Photos.txt"; "Pictures"; "late"]);
    let items = scan on roots in
    check "renames are found"
      (paths items = ["Photos"; "late"]
       && List.for_all (fun i -> status "root1" i = "moved_out" && copies_nothing i
                                 && Json.member "renames" i = Some (Json.Array
                                      [Json.string "left_to_right"; Json.string "right_to_left"])
                                 && text "direction" i = "left_to_right") items
       && List.sort compare (List.map (target "root1") items) = ["Photos.txt"; "Pictures"]
       && List.exists (fun i -> Option.bind (Json.member "root1" i) (Json.member "mtime")
                                = Some (Json.Float 1_600_000_000.)) items);
    check "renames are repeated" (failures () = 0
      && not (Sys.file_exists (right / "Photos")) && read_text (right / "Photos.txt") = "late"
      && read_text (right / "Pictures/1") = "1111"
      && id (right / "Pictures/raw/deep/2") = before);
    check "and remembered" (scan on roots = [] && scan prefs roots = []);
    put (left / "Pictures/raw/deep/2") "edit" ~time:1_600_000_500.;
    check "a later edit is found" (paths (scan on roots) = ["Pictures/raw/deep/2"]);
    check "and synchronized" (failures () = 0 && read_text (right / "Pictures/raw/deep/2") = "edit");
    Sys.rename (right / "Pictures") (right / "Photos");
    check "a rename on the right is found"
      (match scan on roots with
       | [i] -> status "root2" i = "moved_out" && text "direction" i = "right_to_left" | _ -> false);
    ignore (ok "set_direction" ["indices", Json.Array [Json.int 0]; "direction", Json.string "left_to_right"]);
    check "undoing a rename" (failures () = 0 && Sys.file_exists (right / "Pictures/1")
      && not (Sys.file_exists (right / "Photos")) && scan on roots = []);

    (* Two new files with one name, time and size are equal by definition with
       Time and size. The setting must not change either outcome. *)
    List.iter (fun (name, prefs) ->
      let (left, right) as roots = pair () in
      Sys.rename (left / "a") (left / "x"); Sys.rename (right / "b") (right / "x");
      let items = scan prefs roots in
      check ("different files moved to one name, " ^ name)
        (if mode = "time and size" then paths items = ["a"; "b"]
         else List.exists (fun i -> text "path" i = "x" && text "direction" i = "conflict") items);
      if items <> [] then ignore (failures ());
      check ("both of them are kept, " ^ name)
        (read_text (left / "x") = "AAAA" && read_text (right / "x") = "BBBB"))
      ["setting off", prefs; "setting on", on];

    let (left, right) as roots = pair () in
    Sys.rename (left / "a") (left / "tmp"); Sys.rename (left / "b") (left / "a");
    Sys.rename (left / "tmp") (left / "b");
    ignore (scan on roots); check "swapped names" (failures () = 0);
    check "swapped files keep their contents"
      (read_text (right / "a") = read_text (left / "a") && read_text (right / "b") = read_text (left / "b")
       && read_text (left / "a") = "BBBB");

    (* One file that is not recognized makes the whole folder different. *)
    List.iter (fun (name, text) ->
      List.iter (fun both ->
        let (left, right) as roots = pair () in
        List.iter (fun r -> mkdir (r / "Uni"); put (r / "Uni/notes") "notes"; put (r / "Uni" / name) text)
          (if both then [left; right] else [left]);
        if scan prefs roots <> [] then ignore (failures ());
        check "a folder to rename is synchronized" (scan on roots = []);
        let before = id (right / "Uni" / name) in
        Sys.rename (left / "Uni") (left / "Uni-1");
        let where = Printf.sprintf " with %s, first on %s" name (if both then "both sides" else "one side") in
        check ("a renamed folder" ^ where)
          (match scan on roots with
           | [i] -> status "root1" i = "moved_out" && copies_nothing i | _ -> false);
        check ("is renamed" ^ where)
          (failures () = 0 && not (Sys.file_exists (right / "Uni"))
           && id (right / "Uni-1" / name) = before && scan on roots = []);
        (* Excel can keep the time and size of a file that it changes. *)
        if name = "sheet.xls" then begin
          Sys.rename (left / "Uni-1") (left / "Uni-2");
          put (left / "Uni-2" / name) "SHEET";
          ignore (scan on roots);
          check ("a hidden Excel edit is copied" ^ where)
            (failures () = 0 && read_text (right / "Uni-2" / name) = "SHEET")
        end)
        [true; false])
      ["empty", ""; "sheet.xls", "sheet"];

    let (left, right) as roots = pair () in
    put (left / "copy") "CCCC"; Sys.remove (left / "a");
    ignore (scan on roots); check "a new file and a deletion" (failures () = 0);
    check "a new file that looks like a deleted one is copied"
      (read_text (right / "copy") = "CCCC" && not (Sys.file_exists (right / "a")));

    let (left, right) as roots = pair () in
    List.iter (fun r -> Sys.rename (r / "Photos") (r / "Pictures")) [left; right];
    check "the same rename on both sides needs no action" (scan on roots = []);

    let (left, right) as roots = pair () in
    Sys.rename (left / "Photos") (left / "Pictures");
    put (right / "Photos/1") "edit" ~time:1_600_000_500.;
    ignore (scan on roots); ignore (failures ());
    check "an edit on the other side is kept" (read_text (right / "Photos/1") = "edit");

    let (left, right) as roots = pair () in
    Sys.rename (left / "Photos") (left / "Pictures");
    check "rename to refuse" (List.length (scan on roots) = 1);
    put (right / "Photos/raw/deep/2") "edit" ~time:1_600_000_500.;
    check "an edit after Compare stops the rename" (failures () = 1
      && read_text (right / "Photos/raw/deep/2") = "edit" && not (Sys.file_exists (right / "Pictures")));

    (* A folder that was renamed and also changed. A file with another time is
       not read by Time and size, so it counts as changed there. *)
    let unread = mode = "time and size" in
    let changes item = match Json.member "changes" item with
      | Some (Json.Array l) ->
          List.map (fun c -> text "path" c, text "status" c, text "moved_path" c) l
      | _ -> [] in
    let number name item = match Json.member name item with
      | Some (Json.Int n) -> Int64.to_int n | _ -> 0 in
    let edited_pair () =
      let (left, right) as roots = pair () in
      List.iter (fun n -> put (left / "Photos" / n) (n ^ n)) ["gone"; "old"; "same1"; "same2"];
      mkdir (left / "Photos/sub");
      List.iter (fun n -> put (left / "Photos/sub" / n) (n ^ "!")) ["s1"; "s2"];
      ignore (scan on roots); check "more files" (failures () = 0); ignore (scan on roots);
      let before = id (right / "Photos/same1"), id (right / "Photos/sub/s1") in
      Sys.rename (left / "Photos") (left / "Pictures");
      put (left / "Pictures/1") "edited" ~time:1_600_000_500.;
      Sys.remove (left / "Pictures/gone");
      put (left / "Pictures/new") "added";
      Unix.utimes (left / "Pictures/same2") 1_600_009_000. 1_600_009_000.;
      Sys.rename (left / "Pictures/old") (left / "Pictures/moved");
      Sys.rename (left / "Pictures/sub") (left / "Pictures/sub2");
      put (left / "Pictures/sub2/s2") "edited too" ~time:1_600_000_500.;
      roots, before in
    let (_, right) as roots, (same, deep) = edited_pair () in
    (match scan on roots with
     | [i] ->
         check "a folder that was renamed and changed is one item"
           (text "path" i = "Photos" && target "root1" i = "Pictures"
            && Json.member "renames" i <> None);
         let found = List.sort compare (changes i) in
         check "it lists what changed under the new name"
           (List.filter (fun (p, _, _) -> p <> "same2") found =
              ["1", "modified", ""; "gone", "deleted", ""; "new", "created", "";
               "old", "moved_out", "moved"; "sub", "moved_out", "sub2";
               "sub2/s2", "modified", ""]
            && List.mem ("same2", (if unread then "modified" else "props_changed"), "") found);
         check "and counts only what is copied in each direction"
           (let same2 = if unread then 10 else 0 in
            number "size_bytes" i = 6 + 5 + 10 + same2
            && number "bytes_to_right" i = 6 + 5 + 10 + same2
            && number "bytes_to_left" i = 4 + 8 + 3 + same2)
     | l -> check (Printf.sprintf "one item, not %d" (List.length l)) false);
    check "a renamed and edited folder" (failures () = 0);
    check "is renamed, and only the changes are repeated"
      (not (Sys.file_exists (right / "Photos")) && id (right / "Pictures/same1") = same
       && id (right / "Pictures/sub2/s1") = deep
       && read_text (right / "Pictures/1") = "edited" && read_text (right / "Pictures/new") = "added"
       && not (Sys.file_exists (right / "Pictures/gone")) && not (Sys.file_exists (right / "Pictures/old"))
       && read_text (right / "Pictures/moved") = "oldold"
       && read_text (right / "Pictures/sub2/s2") = "edited too"
       && (Unix.stat (right / "Pictures/same2")).st_mtime = 1_600_009_000.);
    check "nothing is left" (scan on roots = [] && scan prefs roots = []);

    let (left, right) as roots, _ = edited_pair () in
    ignore (scan on roots);
    ignore (ok "set_direction" ["indices", Json.Array [Json.int 0]; "direction", Json.string "right_to_left"]);
    check "undoing a rename with changes" (failures () = 0);
    check "restores the folder" (not (Sys.file_exists (left / "Pictures"))
      && read_text (left / "Photos/1") = "1111" && read_text (left / "Photos/gone") = "gonegone"
      && read_text (left / "Photos/old") = "oldold" && read_text (left / "Photos/sub/s2") = "s2!"
      && not (Sys.file_exists (left / "Photos/new")) && Sys.file_exists (right / "Photos/1")
      && scan on roots = []);

    let (left, right) as roots, _ = edited_pair () in
    ignore (scan on roots);
    put (left / "Pictures/1") "once more" ~time:1_600_000_900.;
    check "an edit after Compare fails only that change" (failures () = 1
      && read_text (right / "Pictures/1") = "1111" && read_text (right / "Pictures/new") = "added"
      && not (Sys.file_exists (right / "Pictures/gone")));
    check "the next Compare finds it at the new name" (paths (scan on roots) = ["Pictures/1"]);
    check "and it can be repeated" (failures () = 0 && read_text (right / "Pictures/1") = "once more"
      && scan on roots = []);

    let (left, right) as roots, _ = edited_pair () in
    ignore (scan on roots);
    put (right / "Photos/1") "theirs" ~time:1_600_000_700.;
    check "an edit on the other side after Compare stops everything" (failures () = 1
      && read_text (right / "Photos/1") = "theirs" && not (Sys.file_exists (right / "Pictures"))
      && read_text (left / "Pictures/1") = "edited");

    let (_, right) as roots, _ = edited_pair () in
    ignore (scan on roots);
    let left_out = match Json.member "items" (ok "ignore"
        ["mode", Json.string "path"; "path", Json.string "Pictures/gone"]) with
      | Some (Json.Array [i]) -> not (List.exists (fun (p, _, _) -> p = "gone") (changes i))
      | _ -> false in
    check "excluding a file inside drops its change" (left_out && failures () = 0
      && Sys.file_exists (right / "Pictures/gone") && read_text (right / "Pictures/1") = "edited");

    (* Less than half in common *)
    let (left, right) as roots = pair () in
    Sys.remove (left / "Photos/1"); Sys.remove (left / "Photos/raw/deep/2");
    Unix.rmdir (left / "Photos/raw/deep"); Unix.rmdir (left / "Photos/raw"); Unix.rmdir (left / "Photos");
    mkdir (left / "Other"); put (left / "Other/1") "3333";
    check "an unrelated new folder is not a rename" (paths (scan on roots) = ["Other"; "Photos"]);
    check "it is copied" (failures () = 0 && read_text (right / "Other/1") = "3333"
      && not (Sys.file_exists (right / "Photos"))))
    ["automatic", []; "time and size", ["matchbytime = true"]; "content", ["fastcheck = false"]];

  (* Only a rename skips the full check before setting properties. *)
  let left = tmp / "movesprops_left" and right = tmp / "movesprops_right" in
  List.iter (fun r -> mkdir r; put (r / "a") "AAAA") [left; right];
  check "equal files" (scan [moves] (left, right) = []);
  Unix.utimes (left / "a") 1_600_000_500. 1_600_000_500.;
  check "a changed time" (List.length (scan [moves] (left, right)) = 1);
  put (right / "a") "BBBB";
  check "an edit that keeps size and time still stops a plain time change"
    (failures () = 1 && (Unix.stat (right / "a")).st_mtime = 1_600_000_000.);

  (* The two sides can spell a folder differently. *)
  let left = tmp / "movescase_left" and right = tmp / "movescase_right" in
  List.iter mkdir [left; right; left / "Docs"; right / "docs"];
  List.iter (fun p -> put p "same") [left / "Docs/a"; right / "docs/a"];
  let prefs = [moves; "matchbytime = true"] in
  if Sys.win32 then begin
    check "nothing to do" (scan prefs (left, right) = []);
    Sys.rename (left / "Docs") (left / "Papers");
    check "a rename is found if folder names differ in case"
      (match scan prefs (left, right) with [i] -> status "root1" i = "moved_out" | _ -> false);
    check "and repeated" (failures () = 0 && read_text (right / "Papers/a") = "same")
  end;
  ignore (ok "close_profile" []);

  ignore (ok "save_profile" ["name", Json.string "moves"; "root1", Json.string left;
                             "root2", Json.string right; "detect_moves", Json.bool true]);
  check "the setting is saved and reloads"
    (match Json.member "profiles" (ok "list_profiles" []) with
     | Some (Json.Array l) ->
         let p = List.find (fun p -> Json.member "name" p = Some (Json.String "moves")) l in
         Json.member "detect_moves" p = Some (Json.Bool true)
         && Json.member "gui_compatible" p = Some (Json.Bool true)
     | _ -> false);
  ignore (ok "delete_profile" ["name", Json.string "moves"])

let test_pause c tmp =
  let request method_name args = call_with_prompt_handler c method_name (Json.Object args) in
  let ok method_name args = request method_name args |> expect_ok ("pause " ^ method_name) in
  let dir name =
    let path = Filename.concat tmp name in
    Unix.mkdir path 0o700;
    path in
  let left = dir "pause_left" and right = dir "pause_right" in
  let folder = Filename.concat left "photos" in
  Unix.mkdir folder 0o700;
  let sub = Filename.concat folder "raw" in
  Unix.mkdir sub 0o700;
  for i = 1 to 20 do
    write_text (Filename.concat (if i <= 10 then folder else sub) (Printf.sprintf "%02d.txt" i)) "x"
  done;
  write_text (Filename.concat left "single.txt") "y";
  let copied () = Sys.file_exists (Filename.concat right "single.txt")
                  || Sys.file_exists (Filename.concat right "photos") in
  let open_and_scan () =
    ignore (ok "open_profile" ["root1", Json.string left; "root2", Json.string right]);
    ignore (ok "scan" []);
    c.events <- [] in
  let post method_name =
    let id = c.next_id in
    c.next_id <- id + 1;
    send_raw c (Json.Object ["id", Json.int id; "method", Json.string method_name;
                             "params", Json.Object []]);
    id in
  let responses = Hashtbl.create 8 in
  let rec wait_until pred =
    if not (pred ()) then begin
      let msg = read_frame c in
      (match Json.member "event" msg, Json.member "id" msg with
       | Some (Json.String name), _ ->
           c.events <- (name, Option.value ~default:Json.Null (Json.member "data" msg)) :: c.events
       | _, Some (Json.Int id) -> Hashtbl.replace responses (Int64.to_int id) msg
       | _ -> ());
      wait_until pred
    end in
  let response id = wait_until (fun () -> Hashtbl.mem responses id); Hashtbl.find responses id in
  let paused v () =
    List.exists (fun e -> e = ("sync_paused", Json.Object ["paused", Json.bool v])) c.events in

  expect_err "pause without a sync" "unknown_method" (request "pause" []);
  open_and_scan ();
  let sync = post "sync" in
  let pause = post "pause" in
  wait_until (paused true);
  check "pause acknowledged" (Json.member "result" (response pause)
                              = Some (Json.Object ["paused", Json.bool true]));
  expect_err "other requests wait while paused" "busy" (response (post "scan"));
  check "nothing transferred while paused"
    (not (copied ()) && not (Hashtbl.mem responses sync));
  ignore (response (post "abort"));
  let result = response sync |> expect_ok "abort while paused" in
  check "abort ends a paused sync before any transfer"
    (Json.member "aborted" result = Some (Json.Bool true) && not (copied ()) && paused false ());

  open_and_scan ();
  let sync = post "sync" in
  ignore (post "pause");
  wait_until (paused true);
  ignore (response (post "resume"));
  let result = response sync |> expect_ok "resumed sync" in
  check "resumed sync completes"
    (Json.member "aborted" result = Some (Json.Bool false) && paused false () && copied ()
     && Sys.file_exists (Filename.concat right "photos/raw/20.txt"));
  let progress key = List.filter_map (fun (name, data) ->
    if name = "transfer_progress" then Json.member key data else None) c.events in
  check "entries include everything inside a folder"
    (List.for_all ((=) (Json.int 23)) (progress "entries_total")
     && (match progress "entries_done" with last :: _ -> last = Json.int 23 | [] -> false));
  let done_counts = List.filter_map Json.as_int (progress "entries_done") in
  check "entry counts never go back" (List.sort (fun a b -> compare b a) done_counts = done_counts);
  check "actions still count a folder once"
    (List.for_all ((=) (Json.int 2)) (progress "items_total"));
  ignore (ok "scan" []);

  (* Deleting a folder is one action too. *)
  let rec remove path =
    if Sys.is_directory path then begin
      Array.iter (fun n -> remove (Filename.concat path n)) (Sys.readdir path);
      Unix.rmdir path
    end else Unix.unlink path in
  remove folder;
  open_and_scan ();
  ignore (ok "sync" ["confirm_big_deletes", Json.bool true]);
  check "deleting a folder counts its contents"
    (match progress "entries_done" with last :: _ -> last = Json.int 22 | [] -> false);
  check "folder deleted" (not (Sys.file_exists (Filename.concat right "photos")));
  ignore (ok "close_profile" [])

let () =
  Random.self_init ();
  if Array.length Sys.argv < 2 then begin
    Printf.eprintf "Usage: %s <path-to-unison.exe>\n" Sys.argv.(0);
    exit 2
  end;
  let unison_bin = Sys.argv.(1) in
  (* "recycle" or "folders" runs only those cases *)
  let only = if Array.length Sys.argv > 2 then Some Sys.argv.(2) else None in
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
      if only <> None then begin
        let c = spawn_ipc unison_bin unison_dir in
        if only = Some "folders" then (test_list_folder c tmp; test_count_excluded c tmp)
        else test_recycle_bin c tmp unison_dir;
        ignore (call_with_prompt_handler c "quit" (Json.Object []));
        Printf.printf "Selected tests: %d passed, %d failed\n%!" !passed !failed;
        exit (if !failed > 0 then 1 else 0)
      end;
      test_archive_recovery unison_bin tmp;
      let c = spawn_ipc unison_bin unison_dir in

      (* 1. Expect startup ready event *)
      let ready = read_frame c in
      check "ready event received"
        (Json.member "event" ready = Some (Json.String "ready"));
      let ready_data = Option.value ~default:Json.Null (Json.member "data" ready) in
      check "ready protocol_version=2"
        (Json.member "protocol_version" ready_data = Some (Json.int 2));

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
      check "simple profiles are editable in the GUI"
        (Json.member "gui_compatible" (List.hd profiles) = Some (Json.Bool true));

      let default = Filename.concat unison_dir "default.prf" in
      let list_default () =
        let result = call_with_prompt_handler c "list_profiles" (Json.Object [])
          |> expect_ok "list default" in
        Json.member "profiles" result |> Option.get |> Json.as_list |> Option.get
        |> List.find (fun p -> Json.member "name" p = Some (Json.String "default"))
      in
      let save_default = Json.Object [
        "name", Json.string "default"; "root1", Json.string root1;
        "root2", Json.string root2; "overwrite", Json.bool true] in
      List.iter (fun contents ->
        write_text default contents;
        let entry = list_default () in
        check "blank default opens without folders or a rewrite"
          (Json.member "gui_compatible" entry = Some (Json.Bool true) &&
           Json.member "pairs" entry = Some (Json.Array []) &&
           Json.member "roots" entry = Some (Json.Array []) &&
           read_text default = contents))
        [""; "\n# Unison preferences file\n"; "  \r\n# comment\r\n"];
      List.iter (fun directive ->
        let contents = "# Unison preferences file\n" ^ directive ^ "\n" in
        write_text default contents;
        check ("default with settings is not blank: " ^ directive)
          (Json.member "gui_compatible" (list_default ()) = Some (Json.Bool false));
        expect_err "recheck default before saving" "invalid_params"
          (call_with_prompt_handler c "save_profile" save_default);
        check "preserve configured default" (read_text default = contents))
        ["root = " ^ root1; "ignore = Name *.tmp"; "path = inside.txt";
         "include? optional"; "# unison-gui-mode = mirror_left";
         "# unison-gui-pair = left|right"];
      write_text default "# Unison preferences file\n";
      ignore (call_with_prompt_handler c "save_profile" save_default |> expect_ok "save first default pair");
      let saved_default = list_default () in
      check "saved default reloads as a normal job"
        (Json.member "gui_compatible" saved_default = Some (Json.Bool true) &&
         Json.member "roots" saved_default = Some (Json.Array [Json.string root1; Json.string root2]));
      let kept = read_text default in
      expect_err "a name in use needs overwrite" "profile_exists"
        (call_with_prompt_handler c "save_profile" (Json.Object [
          "name", Json.string "default"; "root1", Json.string root2;
          "root2", Json.string root1; "overwrite", Json.bool false]));
      check "refused save leaves the profile alone" (read_text default = kept);
      Unix.unlink default;

      (* Saving via either IPC entry point must never discard a CLI restriction,
         even if the caller sends overwrite=true or the file changed after listing. *)
      let restricted = Filename.concat unison_dir "restricted.prf" in
      let restricted_params = Json.Object [
        "name", Json.string "restricted"; "root1", Json.string root1;
        "root2", Json.string root2; "overwrite", Json.bool true] in
      List.iter (fun directive ->
        let original = Printf.sprintf "root = %s\nroot = %s\n%s\n" root1 root2 directive in
        write_text restricted original;
        let list = call_with_prompt_handler c "list_profiles" (Json.Object [])
          |> expect_ok "list restricted profile" in
        let entry = Json.member "profiles" list |> Option.get |> Json.as_list |> Option.get
          |> List.find (fun p -> Json.member "name" p = Some (Json.String "restricted")) in
        check ("CLI-only directive: " ^ directive)
          (Json.member "gui_compatible" entry = Some (Json.Bool false));
        check ("reason names line 3: " ^ directive)
          (match Json.member "gui_problems" entry with
           | Some (Json.Array [p]) ->
               Json.member "line" p = Some (Json.int 3) &&
               Json.member "reason" p = Some (Json.String
                 (if String.contains directive '=' then "setting" else "line"))
           | _ -> false);
        List.iter (fun meth ->
          expect_err ("protect restricted profile: " ^ meth) "invalid_params"
            (call_with_prompt_handler c meth restricted_params);
          check "protected profile is byte-identical" (read_text restricted = original))
          ["save_profile"; "create_profile"])
        ["path = inside.txt"; "nodeletion = " ^ root2; "include? optional"];
      Unix.unlink restricted;
      ignore (call_with_prompt_handler c "save_profile" restricted_params |> expect_ok "create GUI profile");
      ignore (call_with_prompt_handler c "save_profile" restricted_params |> expect_ok "replace GUI profile");
      check "successful replacements leave no staging files"
        (not (Array.exists (fun n -> Util.startswith n ".#profile-") (Sys.readdir unison_dir)));
      Unix.unlink restricted;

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

      c.events <- [];
      let scan1 =
        call_with_prompt_handler c "scan" (Json.Object []) |> expect_ok "scan 1"
      in
      let progress = List.rev c.events |> List.filter_map (function
        | "scan_progress", data ->
            let field name = Json.member name data |> Option.get in
            Some (field "phase", field "root", field "path", field "examined" |> Json.as_int |> Option.get)
        | _ -> None) in
      check "scan begins with loading and a fresh count"
        (match progress with (Json.String "loading", _, _, 0) :: _ -> true | _ -> false);
      let roots = List.filter_map (function
        | Json.String "scanning", Json.String root, Json.String _, _ when root <> "" -> Some root
        | _ -> None) progress in
      check "progress identifies both local roots" (List.length (List.sort_uniq String.compare roots) = 2);
      let counts = List.map (fun (_, _, _, n) -> n) progress in
      check "scan counts increase across both sides" (counts = List.sort Int.compare counts);
      check "scan reports reconciliation and result preparation"
        (List.exists (fun (phase, _, _, _) -> phase = Json.String "reconciling") progress &&
         match List.rev progress with (Json.String "preparing", _, _, 5) :: _ -> true | _ -> false);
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
      check "item leaves out members without information"
        (List.for_all (fun key -> Json.member key conflict_item = None)
           ["path2"; "kind"; "problem"; "default_direction"; "is_deletion"; "forced"; "partial"]
         && Json.member "errors" r1_obj = None && Json.member "moved_path" r1_obj = None);
      check "first item keeps index 0"
        (Json.member "index" (List.hd items1) = Some (Json.int 0));
      check "root1 includes attributes"
        (match Json.member "attributes" r1_obj with Some (Json.String s) -> s <> "" | _ -> false);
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
               ("open_each_file", Json.bool true);
               ("parallel_hash", Json.string "false");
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
      check "save_profile preserved open_each_file"
        (Json.member "open_each_file" saved_multi = Some (Json.Bool true));
      check "save_profile preserved parallel_hash"
        (Json.member "parallel_hash" saved_multi = Some (Json.String "false")
         && Util.findsubstring "parallelhash = false"
              (read_text (Filename.concat unison_dir "multi.prf")) <> None);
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
             && Json.member "open_each_file" p = Some (Json.Bool true)
             && Json.member "parallel_hash" p = Some (Json.String "false")
             && Json.member "gui_compatible" p = Some (Json.Bool true)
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
      let edit indices fields =
        call_with_prompt_handler c "set_direction" (Json.Object
          (["indices", Json.Array (List.map Json.int indices);
            "direction", Json.string "left_to_right"] @ fields)) in
      let changed_only = ["changed_only", Json.Bool true] in
      let some = edit [conflict_idx; 0; conflict_idx] changed_only
        |> expect_ok "set_direction, changed only" in
      let whole = edit [0] [] |> expect_ok "set_direction, whole list" in
      let listed = Option.get (Option.bind (Json.member "items" whole) Json.as_list) in
      check "changed_only returns those items in order, as in the whole list"
        (Json.member "items" some = Some (Json.Array
           (List.map (List.nth listed) (List.sort_uniq compare [0; conflict_idx]))));
      check "changed_only still summarizes everything"
        (Json.member "summary" some = Json.member "summary" whole
         && List.length listed = List.length items2);
      expect_err "changed_only checks indices" "invalid_params" (edit [0; 9999] changed_only);
      expect_err "changed_only must be a boolean" "invalid_params"
        (edit [0] ["changed_only", Json.int 1]);
      ignore (call_with_prompt_handler c "set_direction" (Json.Object
        ["indices", Json.Array [Json.int 0]; "direction", Json.string "revert"])
        |> expect_ok "revert");
      ignore (edit [conflict_idx] [] |> expect_ok "set_direction again");
      let updated_conflict = List.nth items2 conflict_idx in
      check "conflict.txt direction updated to left_to_right"
        (Json.member "direction" updated_conflict
         = Some (Json.String "left_to_right"));
      check "conflict.txt marked forced=true"
        (Json.member "forced" updated_conflict = Some (Json.Bool true)
         && Json.member "default_direction" updated_conflict = Some (Json.String "conflict"));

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
      check "BLAKE3 archive files exist on disk" (arch_files <> []);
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
      let first_left, first_right = open_pair 0 in
      ignore (request "set_direction"
        ["indices", Json.Array [Json.int 0]; "direction", Json.string "skip"]);
      let _, second_right = open_pair 1 in
      let other = spawn_ipc unison_bin unison_dir in
      let compete () =
        ignore (call_with_prompt_handler other "open_profile"
          (Json.Object ["root1", Json.string first_left; "root2", Json.string first_right])
          |> expect_ok "open competing pair");
        let response = call_with_prompt_handler other "scan" (Json.Object []) in
        ignore (call_with_prompt_handler other "close_profile" (Json.Object [])
          |> expect_ok "close competing pair");
        response
      in
      let expect_locked label =
        let response = compete () in
        expect_err label "fatal" response;
        let message = Option.bind (Json.member "error" response) (Json.member "message") in
        check (label ^ " reports lock contention")
          (match message with Some (Json.String s) -> Util.startswith s "Warning: the archives are locked" | _ -> false)
      in
      expect_locked "first comparison retains its locks while parked";
      ignore (request "open_profile" ["session", Json.int 2; "keep_sessions", Json.bool true;
        "root1", Json.string first_left; "root2", Json.string first_right]);
      expect_err "duplicate pair cannot acquire a parked pair's locks" "fatal"
        (call_with_prompt_handler c "scan" (Json.Object []));
      write_text (Filename.concat second_right "file.txt") "created after Compare";
      ignore (request "select_session" ["session", Json.int 0]);
      expect_locked "closing a failed duplicate comparison preserves the original locks";
      ignore (request "sync" []);
      check "retained skip decision survives switching pairs"
        (not (Sys.file_exists (Filename.concat first_right "file.txt")));
      ignore (compete () |> expect_ok "sync releases first comparison locks");
      ignore (request "select_session" ["session", Json.int 1]);
      let stale = request "sync" [] in
      check "retained scan reports changed destination"
        (match Json.member "failed" stale with Some (Json.Array (_ :: _)) -> true | _ -> false);
      check "changed destination survives retained sync"
        (read_text (Filename.concat second_right "file.txt") = "created after Compare");

      (* Reconciliation itself checkpoints identical changes before review. *)
      List.iter (fun root -> write_text (Filename.concat root "equal.txt") "same")
        [first_left; first_right];
      ignore (request "open_profile" ["root1", Json.string first_left; "root2", Json.string first_right]);
      let mixed = request "scan" [] in
      check "mixed scan includes equal updates" (Json.member "any_equal_updates" mixed = Some (Json.Bool true));
      expect_locked "equal update checkpoint retains pending comparison locks";
      ignore (request "close_profile" []);
      ignore (compete () |> expect_ok "close releases pending comparison locks");
      (* Write both frames at once. Cancellation already in the input
         buffer must win even when only one tiny file would transfer. *)
      ignore (request "open_profile" ["root1", Json.string first_left; "root2", Json.string first_right]);
      ignore (request "scan" []);
      let sync_id = c.next_id in
      c.next_id <- sync_id + 2;
      Printf.fprintf c.oc
        "{\"id\":%d,\"method\":\"sync\",\"params\":{}}\n{\"id\":%d,\"method\":\"abort\",\"params\":{}}\n%!"
        sync_id (sync_id + 1);
      let rec response () =
        let frame = read_frame c in
        if Json.member "id" frame = Some (Json.int sync_id) then expect_ok "cancel queued sync" frame
        else response ()
      in
      let cancelled = response () in
      check "queued cancellation prevents first install"
        (Json.member "aborted" cancelled = Some (Json.Bool true) &&
         Json.member "not_started" cancelled = Some (Json.int 1) &&
         not (Sys.file_exists (Filename.concat first_right "file.txt")));
      ignore (compete () |> expect_ok "cancelled sync releases locks");
      ignore (request "open_profile" ["session", Json.int 0;
        "root1", Json.string first_left; "root2", Json.string first_right]);
      ignore (request "scan" ["min_size_bytes", Json.int 6]);
      (* Closing an empty pair triggers connection cleanup in that context. *)
      let empty_left = Filename.concat tmp "empty_left" and empty_right = Filename.concat tmp "empty_right" in
      Unix.mkdir empty_left 0o700;
      Unix.mkdir empty_right 0o700;
      ignore (request "open_profile" ["session", Json.int 1; "keep_sessions", Json.bool true;
        "root1", Json.string empty_left; "root2", Json.string empty_right]);
      ignore (request "scan" []);
      ignore (request "select_session" ["session", Json.int 0]);
      expect_locked "closing empty pair leaves the other pair locked";
      let ignored = request "ignore" ["index", Json.int 0; "mode", Json.string "path"] in
      check "retained scan keeps its size filter when recomputing equal items"
        (Json.member "equal_count" ignored = Some (Json.int 0));
      ignore (compete () |> expect_ok "excluding the last difference releases locks");
      close_out_noerr other.oc;
      close_in_noerr other.ic;
      check "competing engine exits on EOF" (snd (Unix.waitpid [] other.pid) = Unix.WEXITED 0);

      (* More than one read window, including an intervening directory,
         ignored files and equal-size conflicts. Reuse the very same paths
         and timestamps but ignore archives for each comparison. *)
      let seed root side =
        let put name text =
          let file = Filename.concat root name in
          write_text file text;
          Unix.utimes file 1700000000. 1700000000.
        in
        Unix.mkdir (Filename.concat root "f025a") 0o700;
        put "f025a/nested" side;
        put "f025b.bak" side;
        for i = 0 to 69 do
          let name = Printf.sprintf "f%03d" i in
          match i mod 4 with
          | 0 -> put name name
          | 1 -> put name (side ^ name)
          | 2 when side = "L" -> put name name
          | 3 when side = "R" -> put name name
          | _ -> ()
        done
      in
      seed empty_left "L";
      seed empty_right "R";
      let compare_with mode =
        ignore (request "open_profile" ["root1", Json.string empty_left; "root2", Json.string empty_right;
          "prefs", Json.Array (List.map Json.string
            ["ignorearchives = true"; "ignore = Name *.bak"; "parallelhash = " ^ mode])]);
        let result = request "scan" [] in
        ignore (request "close_profile" []);
        result
      in
      let serial = compare_with "false" in
      let parallel = compare_with "true" in
      check "parallel hashes preserve mixed results, order and summaries"
        (serial = parallel && Json.member "equal_count" parallel = Some (Json.int 18));
      (* Detection picks either path depending on the temporary drive. *)
      check "automatic parallel reads preserve the same results"
        (compare_with "default" = serial);

      (* 11. Close profile, delete profile, quit *)
      ignore
        (call_with_prompt_handler c "close_profile" (Json.Object [])
         |> expect_ok "close_profile");
      ignore
        (call_with_prompt_handler c "delete_profile"
           (Json.Object [("name", Json.string "work")])
         |> expect_ok "delete_profile");
      if Sys.win32 then test_drive_labels c tmp;
      test_refused_folder c tmp;
      test_compare_methods c tmp;
      test_list_folder c tmp;
      test_count_excluded c tmp;
      test_moves c tmp;
      test_recycle_bin c tmp unison_dir;
      test_pause c tmp;
      ignore
        (call_with_prompt_handler c "quit" (Json.Object []) |> expect_ok "quit");

      close_out_noerr c.oc;
      close_in_noerr c.ic;
      let _, status = Unix.waitpid [] c.pid in
      check "IPC process exited cleanly with code 0" (status = Unix.WEXITED 0);

      Printf.printf "IPC integration tests: %d passed, %d failed\n%!" !passed
        !failed;
      if !failed > 0 then exit 1)

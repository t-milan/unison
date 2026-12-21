(* Phase 4.4. Each worker starts with fresh engine state. All fault injection
   lives here. The remote cases run a second engine on the shell pipes,
   without opening a network listener or contacting an SSH host. *)
module Session = Uicommon.Session

let require label ok = if not ok then failwith label
let path = Filename.concat
let self = Unix.realpath Sys.executable_name
let interrupted = 73
let marker dir = path dir "marker.bin"
let read file = In_channel.with_open_bin file In_channel.input_all
let write file data = Out_channel.with_open_bin file (fun oc -> output_string oc data)
let old = "previous destination"
let same_metadata_edit = String.uppercase_ascii old
let mib = 1024 * 1024
let replacement () =
  (* Larger than both a 10 MiB range-copy request and a 4 MiB buffered
     chunk. A filesystem clone may report a single completed extent. *)
  String.init (12 * mib + 17) (fun i -> Char.chr ((i + (i lsr 16)) land 255))

(* Leave long matching runs around two literal ranges. The first run
   exercises block reuse before the interruption, the second after it. *)
let delta_contents original =
  let data = Bytes.of_string original in
  Bytes.fill data (3 * mib) (2 * mib) '\xaa';
  Bytes.fill data (9 * mib) (mib / 2) '\x55';
  Bytes.unsafe_to_string data

let roots base = path base "left", path base "right"
let server_lock base host = path base (host ^ ".lock")

(* An orphaned peer can still be unwinding after the client exits. Wait
   for the OS to release its lock before inspecting files or retrying. *)
let await_server_exit base host =
  let deadline = Unix.gettimeofday () +. 15. in
  while Lock.is_locked (server_lock base host) do
    require "server did not exit after client disconnect" (Unix.gettimeofday () < deadline);
    Unix.sleepf 0.02
  done

let quiet () =
  Trace.messageDisplayer := ignore;
  Trace.sendLogMsgsToStderr := false;
  Util.warnPrinter := Some ignore

let fixture_feature () = Features.register "test-retained-peer" None

(* Pin the wire contract independently of the implementation. The peers
   below have no test commands and never need a network listener. *)
let greeting ?(rpc=1) ?(sync=7) ?(archive=25) ?(hash="BLAKE3") ?(unicode=16) role =
  Printf.sprintf "veloUnison %s rpc=%d sync=%d archive=%d fingerprint=%s unicode=%d\n"
    role rpc sync archive hash unicode

let incompatible = [
  "upstream", (function "server" -> "Unison RPC\nVERSIONS 1\n" | _ -> "VERSION 1\n");
  "rpc", (fun role -> greeting ~rpc:2 role);
  "sync", (fun role -> greeting ~sync:6 role);
  "archive", (fun role -> greeting ~archive:24 role);
  "fingerprint", (fun role -> greeting ~hash:"MD5" role);
  "unicode", (fun role -> greeting ~unicode:15 role);
  "overlong", (fun _ -> String.make 257 '\r');
]

let bound_probe () =
  (* An incorrect peer may wait indefinitely for the other side to close. *)
  ignore (Thread.create (fun () -> Thread.delay 10.; Unix._exit 74) ())

let simulate_server base host =
  bound_probe ();
  set_binary_mode_in stdin true;
  set_binary_mode_out stdout true;
  let hello =
    if host = "denied" then greeting "server" ^ "NOK incompatible client\n"
    else List.assoc host incompatible "server"
  in
  output_string stdout hello;
  flush stdout;
  write (path base (host ^ ".reply")) (In_channel.input_all stdin)

let check_client base host =
  let left, right = roots base in
  let prefs = ["sshcmd = " ^ self; "batch = true"; "log = false"] in
  let remote = "ssh://" ^ host ^ "/" ^ right in
  Fun.protect ~finally:Session.close_session (fun () ->
    match Session.open_roots ~prefs left remote with
    | exception Util.Fatal reason ->
        require (host ^ ": missing upgrade advice: " ^ reason)
          (Util.findsubstring "same veloUnison build" reason <> None)
    | () -> failwith (host ^ ": client accepted incompatible server"));
  let expected = if host = "denied" then greeting "client" else "" in
  require (host ^ ": client sent unexpected data before handshake")
    (read (path base (host ^ ".reply")) = expected)

let check_server host hello =
  let ic, oc = Unix.open_process_args self [|self; "probe-server"|] in
  set_binary_mode_in ic true;
  set_binary_mode_out oc true;
  let response =
    Fun.protect ~finally:(fun () ->
      require (host ^ ": server did not exit cleanly")
        (Unix.close_process (ic, oc) = Unix.WEXITED 0)) (fun () ->
      require "unexpected server greeting" (input_line ic ^ "\n" = greeting "server");
      output_string oc (hello "client");
      flush oc;
      (* Keep stdin open. Rejection must end the session without even a
         binary flow-control token, including for an unterminated line. *)
      In_channel.input_all ic)
  in
  require (host ^ ": expected only NOK and upgrade advice, got " ^ String.escaped response)
    (String.starts_with ~prefix:"NOK " response &&
     Util.findsubstring "same veloUnison build" response <> None &&
     String.index_opt response '\n' = Some (String.length response - 1))

let check_compatibility base =
  quiet ();
  let left, right = roots base in
  let snapshot dir =
    Sys.readdir dir |> Array.to_list |> List.sort String.compare
    |> List.map (fun name -> name, read (path dir name))
  in
  let state () = List.map snapshot [left; right; path base "state"] in
  let before = state () in
  let unchanged host =
    require (host ^ ": rejection changed replicas or state") (state () = before)
  in
  List.iter (fun (host, hello) ->
    check_client base host;
    unchanged host;
    check_server host hello;
    unchanged host) incompatible;
  check_client base "denied";
  unchanged "denied"

(* Park a scan while another pair negotiates a different feature set.
   Only the first peer registers the test feature. *)
let run_pairs base =
  quiet ();
  let feature = fixture_feature () in
  let with_pair host supports f =
    let ctx = Context.create () in
    let within thunk = Context.with_context ctx thunk in
    let close () = within Session.close_session; Context.reset ctx in
    Fun.protect ~finally:close (fun () ->
      let left, right = path base (host ^ "-src"), path base (host ^ "-dst") in
      List.iter (fun p -> Unix.mkdir p 0o700) [left; right];
      write (marker left) host;
      let check_session () =
        require (host ^ " negotiated features changed") (Features.enabled feature = supports);
        require (host ^ " preferences changed") (Prefs.read Xferhint.xferbycopying = supports)
      in
      let items = within (fun () ->
        let prefs = ["sshcmd = " ^ self; "batch = true"; "log = false";
                     "xferbycopying = " ^ string_of_bool supports] in
        Session.open_roots ~prefs left ("ssh://" ^ host ^ "/" ^ right);
        let result = Session.scan ~displayWaitMessage:ignore () in
        check_session ();
        require "expected one change for retained pair" (List.length result.items = 1);
        result.items)
      in
      let sync () = within (fun () ->
        check_session ();
        let r = Session.propagate items in
        require (host ^ " propagation failed") (r.transferred = 1 && r.failed_paths = []);
        require (host ^ " wrong destination contents") (read (marker right) = host))
      in
      f sync)
  in
  with_pair "first" true (fun sync_first ->
    with_pair "second" false (fun sync_second -> sync_second ());
    sync_first ())

(* Change the root synchronously at a real scan callback, or on the peer
   after review. No sleeps, polling or fault hooks in the production engine. *)
let change_root base phase scan =
  let _, right = roots base in
  let saved = path base "saved" in
  let changed = ref false in
  let swap _ =
    if not !changed then begin
      Unix.rename right saved;
      changed := true;
      if phase <> "missing-during-scan" then begin
        Unix.mkdir right 0o700;
        write (marker right) old
      end
    end
  in
  let attempt () =
    if phase = "replaced-peer" then begin
      let items = (scan ()).Session.items in
      require "expected a pending deletion" (List.length items = 1 && Common.isDeletion (List.hd items));
      swap ();
      ignore (Session.propagate items)
    end else ignore (Session.scan ~on_status:swap ~displayWaitMessage:ignore ())
  in
  match attempt () with
  | exception Util.Fatal reason when !changed && Util.findsubstring "replica root" reason <> None -> ()
  | _ -> failwith ("expected a root failure: " ^ phase)

let files_with_prefix dir prefix =
  Sys.readdir dir |> Array.to_list |> List.filter (fun name -> Util.startswith name prefix)

let mains home =
  files_with_prefix home "ar" |> List.sort compare
  |> List.map (fun name -> read (path home name))

let spare dir = path dir "deferred.txt"
let tree_case = function "full-tree" | "full-log" | "lost-tree" -> true | _ -> false
let disconnect phase = String.starts_with ~prefix:"lost-" phase
let copy_failure phase = tree_case phase || phase = "full-copy" || disconnect phase

(* Use a directory where the second lock file should be. A failed open,
   including ENOSPC, has to release the first lock before a live retry. *)
let failed_lock scan =
  let lock (_, root) = Util.fileInUnisonDir ("lk" ^ Update.archiveHash root) in
  let first, second = match Globals.rootsInCanonicalOrder () with
    | [a; b] -> lock a, lock b
    | _ -> assert false
  in
  Unix.mkdir second 0o700;
  (match scan () with
   | exception (Util.Fatal _ | Util.Transient _) -> ()
   | _ -> failwith "unexpected success opening lock directory");
  require "failed acquisition leaked the first lock"
    (Sys.file_exists first && not (Lock.is_held_by_self first));
  Unix.rmdir second;
  require "retry after lock failure failed" ((scan ()).Session.items = [])

(* Raise the errors returned by descriptor and buffered channel writes at
   real transfer and commit boundaries. Only the worker replaces the sink. *)
let disk_worker base phase scan =
  let left, right = roots base and home = path base "state" in
  let before = mains home in
  let items = (scan ()).Session.items in
  let count = if copy_failure phase then 2 else 1 in
  require "unexpected disk fixture plan" ((Session.summarize items).updates_to_do = count);
  let injected = ref false and calls = ref 0 in
  let fail op =
    injected := true;
    let err = match phase with
      | "lost-tree" -> Unix.EIO
      | "lost-timeout" -> Unix.ETIMEDOUT
      | "lost-channel" -> Unix.ENETDOWN
      | "lost-smb" -> Unix.EUNKNOWNERR (-64)       (* ERROR_NETNAME_DELETED *)
      | "lost-device" -> Unix.EUNKNOWNERR (-1167)  (* ERROR_DEVICE_NOT_CONNECTED *)
      | _ -> Unix.ENOSPC
    in
    if phase = "full-scratch" || phase = "lost-channel" then
      raise (Sys_error ("fixture: " ^ Unix.error_message err))
    else raise (Unix.Unix_error (err, op, "fixture"))
  in
  let trace tag message =
    let target = match phase with
      | "full-install" -> "archive-replace"
      | "full-scratch" | "full-retry" -> "archive-seal"
      | "full-log" -> "commit-log-flush"
      | _ -> ""
    in
    if target <> "" && tag = target && not !injected then begin
      incr calls;
      if !calls = (if phase = "full-log" then 1 else 2) then fail tag
    end;
    Trace.debug tag message
  in
  let on_progress (ev : Session.progress_event) =
    if (phase = "full-copy" || phase = "full-tree" || disconnect phase) && not !injected &&
       ev.total_items_transferred = 0 && ev.item_bytes_transferred > Uutil.Filesize.zero
    then fail "write"
  in
  let original = !Util.debugPrinter in
  let error = Fun.protect ~finally:(fun () -> Util.debugPrinter := original) (fun () ->
    Util.debugPrinter := Some trace;
    try
      let r = Session.with_archive_locks (fun () -> Session.propagate ~on_progress items) in
      Printf.sprintf "continued with %d transfers, %d errors" r.transferred (List.length r.failed_paths)
    with Util.Fatal s -> s)
  in
  require ("fault missed: " ^ phase) !injected;
  if count = 2 then begin
    require ("continued to deletions after storage failure: " ^ error) (Sys.file_exists (spare right));
    require "lost original before install" (not (Sys.is_directory (marker right)) && read (marker right) = old);
    require "modified pending deletion after storage failure" (read (spare right) = old)
  end;
  if phase = "full-retry" then begin
    (* Restore the old destination before comparing again in this process.
       Using uncommitted cached history would reverse the direction. *)
    require "failed prepare changed mains" (mains home = before);
    write (marker right) old;
    let retry = (scan ()).Session.items in
    require "retry used uncommitted history" ((Session.summarize retry).bytes_to_root2 > Uutil.Filesize.zero);
    require "same-session retry failed" ((Session.propagate retry).transferred = 1);
    require "same-session retry overwrote source" (read (marker left) = read (marker right))
  end;
  let advice = if disconnect phase then "Reconnect" else "Free space" in
  require ("missing recovery advice: " ^ error)
    (Util.findsubstring advice error <> None && Util.findsubstring "compare again" error <> None)

(* Replace a drive's directory between two operations of the same pass.
   Identical file contents deliberately defeat the ordinary per-file check. *)
let remap_worker base phase scan =
  let left, right = roots base in
  let victim = if phase = "remap-source" then left else right in
  let items = (scan ()).Session.items in
  require "expected two reviewed actions" ((Session.summarize items).updates_to_do = 2);
  let swapped = ref false in
  let on_item_done = function
    | Session.ItemSucceeded _ when not !swapped ->
        Unix.rename victim (path base "saved");
        Unix.rename (path base "replacement") victim;
        swapped := true
    | _ -> ()
  in
  match Session.propagate ~on_item_done items with
  | exception Util.Fatal reason when !swapped &&
       Util.findsubstring "replica root" reason <> None -> ()
  | _ -> failwith ("missed root substitution: " ^ phase)

let run_worker base mode phase =
  let left, right = roots base in
  let delta = String.starts_with ~prefix:"rsync-" mode in
  let src, dst, prefs =
    let remote p = "ssh://fixture/" ^ p in
    let rpc = ["sshcmd = " ^ self; "rsync = " ^ string_of_bool delta; "xferbycopying = false"] in
    match mode with
    | "local" -> left, right, []
    | "unc" when Sys.win32 && String.length right >= 3 && right.[1] = ':' ->
        let share = Printf.sprintf "\\\\localhost\\%c$%s" right.[0]
          (String.sub right 2 (String.length right - 2)) in
        left, share, []
    | "receive" | "rsync-receive" -> remote left, right, rpc
    | "send" | "rsync-send" -> left, remote right, rpc
    | _ -> invalid_arg mode
  in
  let remap = String.starts_with ~prefix:"remap-" phase in
  let prefs = if remap then "maxthreads = 1" :: prefs else prefs in
  (* The desktop compares with fast checking. Use it where a same-size
     edit with a restored time must still be found. *)
  let fast = List.mem phase ["same-metadata"; "conflict-fast"] in
  let prefs = ["batch = true"; "log = false"; "fastcheck = " ^ string_of_bool fast] @ prefs in
  quiet ();
  Session.open_roots ~prefs src dst;
  Fun.protect ~finally:Session.close_session (fun () ->
    let scan () = Session.scan ~displayWaitMessage:ignore () in
    if remap then remap_worker base phase scan
    else if phase = "failed-lock" then failed_lock scan
    else if String.starts_with ~prefix:"full-" phase || disconnect phase then disk_worker base phase scan
    else if phase = "retry-delete" then begin
      let items = (scan ()).items in
      require "wrong deletion retry plan" (List.length items = 1 && Common.isDeletion (List.hd items));
      require "deletion retry failed" ((Session.propagate items).transferred = 1)
    end else if phase = "retry-both" then begin
      let items = (scan ()).items in
      let r = Session.propagate items in
      require "disk retry failed" (r.transferred = 2 && r.failed_paths = [])
    end else if List.mem phase ["missing-during-scan"; "replaced-during-scan"; "replaced-peer"] then
      change_root base phase scan
    else if phase = "mixed" then
      match scan () with
      | exception Util.Fatal reason when Util.findsubstring "different commits" reason <> None -> ()
      | _ -> failwith "mixed staged generations were accepted"
    else
    let result = scan () in
    let items = result.items in
    if phase = "seed" || phase = "clean" then begin
      require "unexpected differences" (items = []);
      if phase = "clean" then require "missing archive on restart" result.found_archives
    end else begin
      require "expected one change with shared history"
        (result.found_archives && List.length items = 1);
      let summary = Session.summarize items in
      if phase = "deletion" then
        require "expected deletion based on the recovered generation"
          (summary.updates_to_do = 1 && Common.isDeletion (List.hd items))
      else if phase = "conflict" || phase = "conflict-fast" then
        require "concurrent destination edit was not a conflict"
          (summary.skipped = 1 && summary.updates_to_do = 0)
      else begin
        require "unexpected retry direction"
          (summary.updates_to_do = 1 && summary.bytes_to_root2 > Uutil.Filesize.zero);
        if phase = "source-edit" then write (marker left) "source changed since scan";
        if phase = "destination-edit" then write (marker right) "destination changed since scan";
        if phase = "same-metadata" then begin
          (* Rewrite in place, as an editor that preserves timestamps would.
             Only the contents can show that the file changed. *)
          let file = marker right in
          let before = Unix.stat file in
          write file same_metadata_edit;
          Unix.utimes file before.st_atime before.st_mtime;
          let after = Unix.stat file in
          require "fixture changed the destination size or time"
            (after.st_size = before.st_size && after.st_mtime = before.st_mtime)
        end;
        (* Exit synchronously after the first main archive is installed.
           Only the disposable worker overrides the engine's trace sink. *)
        if phase = "install" then
          Util.debugPrinter := Some (fun tag message ->
            if tag = "archive-install" then Unix._exit interrupted
            else Trace.debug tag message);
        let previous =
          if delta && phase <> "crash" then read (marker right) else ""
        in
        let triggered = ref false in
        let wire () = Remote.emittedBytes () +. Remote.receivedBytes () in
        let before = wire () in
        let check_wire low high =
          let bytes = wire () -. before in
          require (Printf.sprintf "%s/%s unexpected RPC traffic (%.0f bytes)" mode phase bytes)
            (bytes >= float low && bytes < float high)
        in
        let threshold = Uutil.Filesize.ofInt (if delta then 9 * mib / 2 else mib) in
        let progress (ev : Session.progress_event) =
          (* Get past buffered writes before an abrupt exit. *)
          if not !triggered && ev.total_items_transferred = 0 &&
             ev.item_bytes_transferred >= threshold then begin
            let complete = ev.item_bytes_transferred >= ev.item_bytes_total in
            match phase with
            | "crash" ->
                if delta then begin
                  require "rsync transfer already complete" (not complete);
                  check_wire mib (2 * mib)
                end;
                Unix._exit interrupted
            | "resume" | "rebuild" ->
                triggered := true;
                require "retry overwrote the destination before installation"
                  (read (marker right) = previous)
            | "cancel" | "cancel-last" when phase = "cancel" || complete ->
                triggered := true;
                if mode = "unc" then begin
                  (* An unpinned staging folder can be redirected between
                     writes and installation. Use the local server path to
                     exercise sharing across the two handles. *)
                  let stage = Sys.readdir right |> Array.to_list
                    |> List.find (String.starts_with ~prefix:".unison.")
                    |> path right in
                  require "missing staged folder" (Sys.is_directory stage);
                  match Unix.rename stage (path right "substitute") with
                  | exception Unix.Unix_error ((Unix.EACCES | Unix.EPERM | Unix.EBUSY), _, _) -> ()
                  | () -> failwith "renamed the live staging folder"
                end;
                Abort.all ()
            | _ -> ()
          end
        in
        let r = Session.propagate ~on_progress:progress items in
        match phase with
        | "cancel" | "cancel-last" ->
            require "cancellation did not reach a transfer boundary" (!triggered && r.aborted);
            require "cancelled replacement counted as successful" (r.transferred = 0)
        | "source-edit" | "destination-edit" | "same-metadata" ->
            require "stale comparison accepted" (r.transferred = 0 && r.failed_paths <> [])
        | "retry" | "resume" | "rebuild" ->
            require "retry failed" (r.transferred = 1 && r.failed_paths = [] && not r.aborted);
            if delta then begin
              require "missing retry progress" !triggered;
              (* A restart sends all 2.5 MiB of literals. An intact prefix
                 saves at least 1 MiB. Both must reuse the unchanged blocks. *)
              if phase = "resume" then check_wire (mib / 2) (2 * mib)
              else check_wire (5 * mib / 2) (4 * mib)
            end
        | _ -> failwith ("missing interruption: " ^ phase)
      end
    end)

let rec remove_fixture dir =
  Array.iter (fun name ->
    let p = path dir name in
    if (Unix.lstat p).Unix.st_kind = Unix.S_DIR then remove_fixture p
    else Unix.unlink p) (Sys.readdir dir);
  Unix.rmdir dir

let check_interrupted_install home =
  let staged = files_with_prefix home "tm" in
  require "both new archives should still be staged" (List.length staged = 2);
  let installed name =
    let main = "ar" ^ String.sub name 2 (String.length name - 2) in
    read (path home name) = read (path home main)
  in
  require "expected one old and one new main archive"
    (List.length (List.filter installed staged) = 1)

let with_fixture mode phase test =
  let base = Filename.temp_dir "velo-resilience-" "" |> Unix.realpath in
  let left, right = roots base and home = path base "state" in
  let worker ?(expected=0) action =
    let argv = [|self; "worker"; mode; action|] in
    let pid = Unix.create_process self argv Unix.stdin Unix.stdout Unix.stderr in
    let status = snd (Unix.waitpid [] pid) in
    if mode = "pairs" then List.iter (await_server_exit base) ["first"; "second"]
    else if mode <> "local" && mode <> "unc" then await_server_exit base "fixture";
    require (mode ^ "/" ^ phase ^ ": worker " ^ action ^ " failed")
      (status = Unix.WEXITED expected)
  in
  Fun.protect ~finally:(fun () -> remove_fixture base) (fun () ->
    List.iter (fun p -> Unix.mkdir p 0o700) [left; right; home];
    Unix.putenv "HOME" base;
    Unix.putenv "UNISON" home;
    Unix.putenv "VELO_TEST_FIXTURE" base;
    test left right home worker;
    Printf.printf "PASS %s/%s\n%!" mode phase)

let disk_case mode phase =
  with_fixture mode phase (fun left right home worker ->
    let copying = copy_failure phase in
    List.iter (fun dir ->
      write (marker dir) old;
      if copying then write (spare dir) old) [left; right];
    worker "seed";
    let before = mains home in
    require "missing disk fixture archives" (List.length before = 2);
    let payload dir = if tree_case phase then marker (marker dir) else marker dir in
    if copying then Unix.unlink (spare left);
    if tree_case phase then begin Unix.unlink (marker left); Unix.mkdir (marker left) 0o700 end;
    let bytes = if copying then replacement () else "updated before archive failure" in
    write (payload left) bytes;
    worker phase;
    let check_cleanup () =
      require "leftover scratch, install or commit log"
        (Array.for_all (fun name ->
           not (Util.startswith "sc" name || Util.startswith "DANGER." name ||
                String.ends_with ~suffix:".install" name)) (Sys.readdir home))
    in
    check_cleanup ();
    if phase = "full-install" then check_interrupted_install home
    else if phase <> "full-retry" then require "main archives changed" (mains home = before);
    if copying then begin
      require "destination changed before retry" (read (marker right) = old);
      worker "retry-both";
      require "deletion missing after retry" (not (Sys.file_exists (spare right)))
    end else begin
      require "completed file lost" (read (marker right) = bytes);
      worker "clean"
    end;
    worker "clean";
    require "disk retry lost bytes" (read (payload left) = bytes && read (payload right) = bytes);
    require "staging files left after retry"
      (files_with_prefix home "tm" = [] && Sys.readdir right = [|"marker.bin"|]);
    check_cleanup ())

let disk_cases () =
  with_fixture "local" "failed-lock" (fun _ _ _ worker ->
    worker "failed-lock"; worker "clean");
  List.iter (disk_case "local")
    ["full-copy"; "full-tree"; "full-log"; "full-scratch"; "full-install"; "full-retry"];
  disk_case "receive" "full-copy"

let remap_case mode phase =
  with_fixture mode phase (fun left right home worker ->
    let base = Filename.dirname right in
    let replacement = path base "replacement" in
    let source = phase = "remap-source" and copying = phase = "remap-copy" in
    let victim = if source then left else right in
    let names = [marker; spare] in
    Unix.mkdir replacement 0o700;
    List.iter (fun dir ->
      write (path dir "keep") "keep";
      List.iter (fun name -> write (name dir) old) names) [left; right; replacement];
    worker "seed";
    let before = mains home in
    List.iter (fun name ->
      if copying then write (name left) "changed" else Unix.unlink (name left);
      if source then Unix.unlink (name replacement)) names;
    worker phase;
    require "changed an unrelated replacement" (source ||
      List.for_all (fun name -> Sys.file_exists (name right) && read (name right) = old) names);
    require "committed after replacement" (mains home = before && List.length before = 2);
    Unix.rename victim replacement;
    Unix.rename (path base "saved") victim;
    let pending = List.filter (fun name -> Sys.file_exists (name right) && read (name right) = old) names in
    require "wrong number of completed actions" (List.length pending = 1);
    worker (if copying then "retry" else "retry-delete");
    require "retry changed the wrong data" (List.for_all (fun name ->
      if copying then read (name right) = "changed" else not (Sys.file_exists (name right))) names);
    worker "clean")

let remap_cases () =
  if Sys.win32 then begin
    remap_case "local" "remap-delete";
    remap_case "local" "remap-source";
    remap_case "send" "remap-copy"
  end

let storage_cases () =
  remap_cases ();
  disk_case "local" "lost-tree";
  disk_case "local" "lost-timeout";
  disk_case "local" "lost-channel";
  if Sys.win32 then begin
    disk_case "local" "lost-smb";
    disk_case "receive" "lost-device"
  end

let root_cases () =
  if Sys.win32 then
    List.iter (fun (mode, phase) ->
      with_fixture mode phase (fun left right home worker ->
        List.iter (fun dir ->
          write (marker dir) old;
          write (path dir "keep") "keep") [left; right];
        worker "seed";
        let before = mains home in
        require "expected two main archives" (List.length before = 2);
        if phase = "replaced-peer" then Unix.unlink (marker left);
        worker phase;
        require "root failure changed archives" (mains home = before);
        let base = Filename.dirname right in
        if phase = "missing-during-scan" then
          require "recreated missing directory" (not (Sys.file_exists right))
        else begin
          require "modified replacement directory" (read (marker right) = old);
          Unix.rename right (path base "replacement")
        end;
        Unix.rename (path base "saved") right;
        require "changed original directory" (read (marker right) = old);
        worker (if phase = "replaced-peer" then "deletion" else "clean")))
      ["local", "missing-during-scan"; "local", "replaced-during-scan"; "send", "replaced-peer"]

let staging_file right =
  match files_with_prefix right ".unison." with
  | [name] -> path right name
  | _ -> failwith "expected one staging file after abrupt exit"

let interrupted_tree mode =
  with_fixture mode "interrupted-tree" (fun left right _ worker ->
    worker "seed";
    let src = path left "tree" and dst = path right "tree" in
    Unix.mkdir src 0o700;
    let children = ["first"; "middle"; "third"] in
    List.iter (fun name -> write (path src name) name) children;
    write (path src "middle") (replacement ());
    worker ~expected:interrupted "crash";
    let staging = staging_file right in
    require "interrupted tree installed" (not (Sys.file_exists dst) && Sys.is_directory staging);
    write (path staging "obsolete") "stale";
    worker "retry";
    require "staging cleanup lost a child or kept stale files"
      (List.sort String.compare (Array.to_list (Sys.readdir dst)) = children);
    List.iter (fun name ->
      require ("wrong staged contents: " ^ name) (read (path src name) = read (path dst name)))
      children;
    worker "clean")

let tree_cases () = List.iter interrupted_tree ["local"; "send"]

let run_delta mode phase =
  with_fixture mode phase (fun left right _ worker ->
    let source = marker left and destination = marker right in
    let original = replacement () in
    let changed = delta_contents original in
    write source original;
    write destination original;
    worker "seed";
    write source changed;
    worker ~expected:interrupted "crash";
    require "interrupted delta changed replicas" (read source = changed && read destination = original);
    let file = staging_file right in
    let prefix = read file in
    let len = String.length prefix in
    require (Printf.sprintf "expected a resumable prefix, got %d bytes" len)
      (len >= 4 * mib && len < 5 * mib && String.starts_with ~prefix changed);
    if phase = "rebuild" then begin
      (* Corrupt a byte near the end without truncating the staged file. *)
      let offset = len - 17 in
      Out_channel.with_open_gen [Open_wronly; Open_binary] 0o600 file (fun out ->
        seek_out out offset;
        output_byte out (Char.code prefix.[offset] lxor 1));
      let damaged = read file in
      require "failed to damage partial file in place"
        (String.length damaged = len && damaged.[offset] <> prefix.[offset])
    end;
    worker phase;
    require "delta retry changed source or installed wrong bytes"
      (read source = changed && read destination = changed);
    require "delta staging file left after retry" (Sys.readdir right = [|"marker.bin"|]);
    worker "clean")

let delta_cases () =
  List.iter (fun mode -> List.iter (run_delta mode) ["resume"; "rebuild"])
    ["rsync-receive"; "rsync-send"]

let compatibility_cases () =
  with_fixture "send" "compatibility" (fun left right home worker ->
    write (marker left) old;
    write (marker right) old;
    worker "seed";
    require "missing compatibility fixture archives" (List.length (files_with_prefix home "ar") = 2);
    write (marker left) "pending change";
    worker "compatibility";
    worker "retry";
    require "matching peers failed after rejection" (read (marker right) = "pending change");
    worker "clean");
  with_fixture "pairs" "retain" (fun _ _ _ worker -> worker "retain")

(* The CLI registers preferences that the engine-only workers don't have.
   Run the production executable at both ends of a real transfer as well. *)
let cli_compatibility engine =
  let engine = Unix.realpath engine in
  with_fixture "cli" "compatibility" (fun left right home _ ->
    Unix.putenv "VELO_TEST_ENGINE" engine;
    let profile = "log = false\n" in
    write (path home "default.prf") profile;
    write (marker left) "from production";
    let run host =
      let args = [|engine; "-ui"; "text"; "-batch";
                   "-sshcmd"; self; left; "ssh://" ^ host ^ "/" ^ right|] in
      (* The server inherits stderr. Wait for its EOF as well as the CLI
         exit before inspecting state or removing the fixture. *)
      let input, output = Unix.pipe ~cloexec:true () in
      let ic = Unix.in_channel_of_descr input in
      Fun.protect ~finally:(fun () -> close_in_noerr ic) (fun () ->
        let pid = Fun.protect ~finally:(fun () -> Unix.close output) (fun () ->
          Unix.create_process engine args Unix.stdin output output)
        in
        let log = In_channel.input_all ic in
        snd (Unix.waitpid [] pid), log)
    in
    let status, output = run "upstream" in
    require ("CLI failed to diagnose incompatible server: " ^ output)
      (status = Unix.WEXITED Uicommon.fatalExit &&
       Util.findsubstring "same veloUnison build" output <> None);
    require "rejected CLI run changed replicas or state"
      (Sys.readdir home = [|"default.prf"|] && read (path home "default.prf") = profile &&
       Sys.readdir left = [|"marker.bin"|] && read (marker left) = "from production" &&
       Sys.readdir right = [||]);
    let status, output = run "production" in
    require ("matching CLI transfer failed: " ^ output)
      (status = Unix.WEXITED 0 && read (marker right) = "from production"))

let remote_recovery () =
  with_fixture "send" "recovery" (fun left right home worker ->
    write (marker left) old;
    write (marker right) old;
    worker "seed";
    let mains = files_with_prefix home "ar" in
    require "expected archives on both peers" (List.length mains = 2);
    let main name = path home name in
    let staged name = path home ("tm" ^ String.sub name 2 (String.length name - 2)) in
    let snapshot name_of = List.map (fun name -> read (name_of name)) mains in
    let restore name_of data = List.iter2 (fun name bytes -> write (name_of name) bytes) mains data in
    let before = snapshot main in
    write (marker left) "new contents";
    worker "retry";
    let after = snapshot main in
    restore main before;
    let mixed = [List.hd before; List.nth after 1] in
    restore staged mixed;
    worker "mixed";
    require "remote recovery replaced inconsistent archives"
      (snapshot main = before && snapshot staged = mixed);
    (* With the new generation this is a deletion. The old generation
       would instead give a deletion versus modification conflict. *)
    Unix.unlink (marker right);
    restore staged after;
    worker "deletion";
    require "consistent staged pair was not installed"
      (files_with_prefix home "tm" = []);
    worker "deletion";
    require "remote recovery changed replicas"
      (read (marker left) = "new contents" && not (Sys.file_exists (marker right))))

let run_case mode phase =
  with_fixture mode phase (fun left right home worker ->
    let source = marker left and destination = marker right in
    write source old;
    write destination old;
    if phase = "same-metadata" then begin
      (* A whole second survives the restore exactly on NTFS. *)
      let t = Float.round (Unix.time ()) -. 3600. in
      Unix.utimes destination t t
    end;
    worker "seed";
    let bytes = replacement () in
    write source bytes;
    worker ~expected:(if phase = "crash" || phase = "install" then interrupted else 0) phase;
    if phase = "install" then begin
      check_interrupted_install home;
      require "replacement incomplete at commit" (read source = bytes && read destination = bytes);
      worker "clean";
      require "staged archives left after recovery" (files_with_prefix home "tm" = []);
      worker "clean";
      require "recovery changed replicas" (read source = bytes && read destination = bytes)
    end else if phase = "destination-edit" then begin
      worker "conflict";
      require "destination edit lost" (read destination = "destination changed since scan");
      require "source edit lost" (read source = bytes)
    end else if phase = "same-metadata" then begin
      (* A refused install must leave the entry marked for rescanning.
         Otherwise the next fast check would offer the replacement again. *)
      worker "conflict-fast";
      require "same-size destination edit lost" (read destination = same_metadata_edit);
      require "source edit lost" (read source = bytes);
      (* A refused install currently keeps its staged copy until the path
         is transferred again. Scans skip the reserved name. *)
      require "unexpected file beside the refused destination"
        (Array.for_all (fun name -> name = "marker.bin" || Os.isTempFile name)
           (Sys.readdir right))
    end else begin
      require "previous destination lost" (read destination = old);
      let latest = if phase = "source-edit" then "source changed since scan" else bytes in
      require "unexpected source change" (read source = latest);
      if phase = "crash" then begin
        let entry = staging_file right in
        let staged = read (if mode = "unc" then path entry "payload.dat" else entry) in
        require (Printf.sprintf "%s staging file has unexpected content (%d bytes)"
                   mode (String.length staged))
          (staged <> "" && String.starts_with ~prefix:staged bytes &&
           (mode = "local" || mode = "unc" || String.length staged < String.length bytes))
      end;
      worker "retry";
      require "retried file differs from source" (read destination = latest && read source = latest);
      require "staging file left after retry" (Sys.readdir right = [|"marker.bin"|]);
      worker "clean"
    end)

let () =
  Printexc.record_backtrace true;
  Context.init ();
  match Array.to_list Sys.argv with
  | [_; "--cli"; engine] -> cli_compatibility engine
  | [_; "--compatibility"] -> compatibility_cases ()
  | [_; "--delta"] -> delta_cases ()
  | [_; "--roots"] -> root_cases ()
  | [_; "--tree"] -> tree_cases ()
  | [_; "--disk"] -> disk_cases ()
  | [_; "--storage"] -> storage_cases ()
  | [_; "--loopback-smb"] when Sys.win32 ->
      List.iter (run_case "unc") ["crash"; "cancel"; "cancel-last"; "destination-edit"];
      interrupted_tree "unc"
  | [_; "--recovery"] -> remote_recovery (); run_case "local" "install"
  | [_; "--edits"] ->
      List.iter (run_case "local") ["source-edit"; "destination-edit"; "same-metadata"]
  | [_] ->
      tree_cases ();
      disk_cases ();
      storage_cases ();
      root_cases ();
      remote_recovery ();
      delta_cases ();
      compatibility_cases ();
      List.iter (fun mode -> List.iter (run_case mode) ["crash"; "cancel"]) ["receive"; "send"];
      List.iter (run_case "local")
        ["install"; "crash"; "cancel"; "source-edit"; "destination-edit"; "same-metadata";
         "cancel-last"]
  | [_; "worker"; "pairs"; "retain"] -> run_pairs (Sys.getenv "VELO_TEST_FIXTURE")
  | [_; "worker"; "send"; "compatibility"] ->
      check_compatibility (Sys.getenv "VELO_TEST_FIXTURE")
  | [_; "probe-server"] -> bound_probe (); Remote.beAServer ()
  | [_; "worker"; mode; phase] ->
      run_worker (Sys.getenv "VELO_TEST_FIXTURE") mode phase
  | [_; "-e"; "none"; "--"; (("fixture" | "first" | "second") as host); _] ->
      if host = "first" then ignore (fixture_feature ());
      require "overlapping test servers"
        (Lock.acquire (server_lock (Sys.getenv "VELO_TEST_FIXTURE") host));
      Remote.beAServer ()
  | [_; "-e"; "none"; "--"; "production"; cmd] ->
      require "unexpected remote command" (String.ends_with ~suffix:" -server" cmd);
      let engine = Sys.getenv "VELO_TEST_ENGINE" in
      let pid = Unix.create_process engine [|engine; "-server"|] Unix.stdin Unix.stdout Unix.stderr in
      require "production server failed" (snd (Unix.waitpid [] pid) = Unix.WEXITED 0)
  | [_; "-e"; "none"; "--"; host; _] ->
      simulate_server (Sys.getenv "VELO_TEST_FIXTURE") host
  | _ -> failwith "unexpected resilience test invocation"

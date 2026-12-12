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
let replacement () =
  (* Larger than both a 10 MiB range-copy request and a 4 MiB buffered
     chunk. A filesystem clone may report a single completed extent. *)
  String.init (12 * 1024 * 1024 + 17) (fun i -> Char.chr ((i + (i lsr 16)) land 255))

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

let run_worker base mode phase =
  let left, right = roots base in
  let src, dst, prefs =
    let remote p = "ssh://fixture/" ^ p in
    let rpc = ["sshcmd = " ^ self; "rsync = false"; "xferbycopying = false"] in
    match mode with
    | "local" -> left, right, []
    | "receive" -> remote left, right, rpc
    | "send" -> left, remote right, rpc
    | _ -> invalid_arg mode
  in
  let prefs = ["batch = true"; "log = false"; "fastcheck = false"] @ prefs in
  quiet ();
  Session.open_roots ~prefs src dst;
  Fun.protect ~finally:Session.close_session (fun () ->
    let scan () = Session.scan ~displayWaitMessage:ignore () in
    let result = scan () in
    let items = result.items in
    if phase = "seed" || phase = "clean" then begin
      require "unexpected differences" (items = []);
      if phase = "clean" then require "missing archive on restart" result.found_archives
    end else begin
      require "expected one change with shared history"
        (result.found_archives && List.length items = 1);
      let summary = Session.summarize items in
      if phase = "conflict" then
        require "concurrent destination edit was not a conflict"
          (summary.skipped = 1 && summary.updates_to_do = 0)
      else begin
        require "unexpected retry direction"
          (summary.updates_to_do = 1 && summary.bytes_to_root2 > Uutil.Filesize.zero);
        if phase = "source-edit" then write (marker left) "source changed since scan";
        if phase = "destination-edit" then write (marker right) "destination changed since scan";
        (* Exit synchronously after the first main archive is installed.
           Only the disposable worker overrides the engine's trace sink. *)
        if phase = "install" then
          Util.debugPrinter := Some (fun tag message ->
            if tag = "archive-install" then Unix._exit interrupted
            else Trace.debug tag message);
        let triggered = ref false in
        let progress (ev : Session.progress_event) =
          (* Get past buffered writes before an abrupt exit. *)
          if not !triggered && ev.total_items_transferred = 0 &&
             ev.item_bytes_transferred >= Uutil.Filesize.ofInt (1024 * 1024) then begin
            let complete = ev.item_bytes_transferred >= ev.item_bytes_total in
            match phase with
            | "crash" -> Unix._exit interrupted
            | "cancel" | "cancel-last" when phase = "cancel" || complete ->
                triggered := true;
                Abort.all ()
            | _ -> ()
          end
        in
        let r = Session.propagate ~on_progress:progress items in
        match phase with
        | "cancel" | "cancel-last" ->
            require "cancellation did not reach a transfer boundary" (!triggered && r.aborted);
            require "cancelled replacement counted as successful" (r.transferred = 0)
        | "source-edit" | "destination-edit" ->
            require "stale comparison accepted" (r.transferred = 0 && r.failed_paths <> [])
        | "retry" ->
            require "retry failed" (r.transferred = 1 && r.failed_paths = [] && not r.aborted)
        | _ -> failwith ("missing interruption: " ^ phase)
      end
    end)

let rec remove_fixture dir =
  Array.iter (fun name ->
    let p = path dir name in
    if (Unix.lstat p).Unix.st_kind = Unix.S_DIR then remove_fixture p
    else Unix.unlink p) (Sys.readdir dir);
  Unix.rmdir dir

let files_with_prefix dir prefix =
  Sys.readdir dir |> Array.to_list |> List.filter (fun name -> Util.startswith name prefix)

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
    else if mode <> "local" then await_server_exit base "fixture";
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

let run_case mode phase =
  with_fixture mode phase (fun left right home worker ->
    let source = marker left and destination = marker right in
    write source old;
    write destination old;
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
    end else begin
      require "previous destination lost" (read destination = old);
      let latest = if phase = "source-edit" then "source changed since scan" else bytes in
      require "unexpected source change" (read source = latest);
      if phase = "crash" then begin
        match files_with_prefix right ".unison." with
        | [name] ->
            let staged = read (path right name) in
            require (Printf.sprintf "%s staging file has unexpected content (%d bytes)"
                       mode (String.length staged))
              (staged <> "" && String.starts_with ~prefix:staged bytes &&
               (mode = "local" || String.length staged < String.length bytes))
        | _ -> failwith "expected one staging file after abrupt exit"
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
  | [_] ->
      with_fixture "pairs" "retain" (fun _ _ _ worker -> worker "retain");
      List.iter (fun mode -> List.iter (run_case mode) ["crash"; "cancel"]) ["receive"; "send"];
      List.iter (run_case "local")
        ["install"; "crash"; "cancel"; "source-edit"; "destination-edit"; "cancel-last"]
  | [_; "worker"; "pairs"; "retain"] -> run_pairs (Sys.getenv "VELO_TEST_FIXTURE")
  | [_; "worker"; mode; phase] ->
      run_worker (Sys.getenv "VELO_TEST_FIXTURE") mode phase
  | [_; "-e"; "none"; "--"; (("fixture" | "first" | "second") as host); _] ->
      if host = "first" then ignore (fixture_feature ());
      require "overlapping test servers"
        (Lock.acquire (server_lock (Sys.getenv "VELO_TEST_FIXTURE") host));
      Remote.beAServer ()
  | _ -> failwith "unexpected resilience test invocation"

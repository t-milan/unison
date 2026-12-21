(* Saturate the native worker limit to exercise the same required-read
   failure and optional-probe fallback paths as a driver timeout. *)
external query : slow:bool -> optional:bool -> int -> (unit -> unit) -> int = "test_read_job"
external hold : bool -> unit = "hold_test_jobs"

let check label ok =
  if not ok then failwith label;
  Printf.printf "PASS Windows/%s\n%!" label

let timeout label f =
  check label (match f () with
    | exception Unix.Unix_error (err, _, _) -> Util.fatalStorageError err
    | _ -> false)

let () =
  Context.init ();
  if Array.length Sys.argv > 1 then begin
    for i = 1 to Array.length Sys.argv - 1 do
      let disk = System.windows_physical_disk (System.extendedPath Sys.argv.(i)) in
      Printf.printf "Root %d disk %s\n%!" i (Option.fold ~none:"unknown" ~some:string_of_int disk)
    done;
    exit 0
  end;
  let dir = Filename.concat (Filename.get_temp_dir_name ())
      (Printf.sprintf "velo-query-%d" (Unix.getpid ())) in
  Unix.mkdir dir 0o700;
  let file = Filename.concat dir "keep.txt" in
  let root = Fspath.canonize (Some dir) in
  Fun.protect ~finally:(fun () ->
      hold false;
      if Sys.file_exists file then Unix.unlink file;
      Unix.rmdir dir)
    (fun () ->
      check "empty directory" (Os.childrenOf root Path.empty = []);
      check "missing directory cannot look empty"
        (match Os.childrenOf root (Path.child Path.empty (Name.fromString "missing")) with
         | exception Util.Transient _ -> true | _ -> false);
      close_out (open_out_bin file);
      let polls = ref 0 in
      let result = query ~slow:true ~optional:false 350 (fun () -> incr polls) in
      check "active batches renew the deadline" (result = 0 && !polls > 0);
      (* Hold all eight slots until explicitly released. The fixture
         also has its own five-second failsafe. *)
      let waiting = Atomic.make 0 in
      let workers = List.init 8 (fun i -> Thread.create (fun () ->
          let seen = ref false in
          ignore (query ~slow:false ~optional:(i = 0) 0 (fun () ->
              if not !seen then (seen := true; Atomic.incr waiting)))) ()) in
      let rec wait n =
        if Atomic.get waiting = 8 then ()
        else if n = 0 then failwith "test worker startup"
        else (Thread.delay 0.01; wait (n-1))
      in
      wait 200;
      check "no second outstanding drive probe"
        (query ~slow:false ~optional:true 250 ignore = 170 (* ERROR_BUSY *));
      timeout "identity timeout" (fun () -> System.windows_directory_id dir);
      timeout "case flag timeout" (fun () -> System.windows_case_sensitive dir);
      timeout "metadata timeout does not trigger fallback" (fun () -> System.directory_stats dir);
      timeout "name timeout does not return an empty directory" (fun () -> System.opendir dir);
      List.iter (fun (name, f) ->
        check name (match f () with
          | exception Util.Fatal _ -> true
          | _ -> false))
        ["name scan stops", (fun () -> ignore (Os.childrenOf root Path.empty));
         "metadata scan stops", (fun () -> ignore (Os.childrenWithStats root Path.empty))];
      check "SSD query defaults to serial" (not (System.windows_no_seek_penalty dir));
      check "disk identity defaults to unknown" (System.windows_physical_disk dir = None);
      hold false;
      List.iter Thread.join workers;
      hold true;
      check "caller can cancel a blocked read"
        (match query ~slow:false ~optional:false 0 (fun () -> raise Exit) with
         | exception Exit -> true | _ -> false);
      check "unresponsive read times out"
        (query ~slow:false ~optional:false 250 ignore = 121 (* ERROR_SEM_TIMEOUT *));
      check "retry reads the original directory"
        (List.map Name.toString (Os.childrenOf root Path.empty) = ["keep.txt"]))

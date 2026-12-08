(* Integration test for unison-fsmonitor (Windows ReadDirectoryChangesW / Linux inotify). *)

let fail msg =
  Printf.eprintf "FAIL (fsmonitor): %s\n%!" msg;
  exit 1

let with_temp_dir prefix f =
  let base = Filename.get_temp_dir_name () in
  let rec mk n =
    let dir =
      Filename.concat base
        (Printf.sprintf "%s_%d_%d" prefix (Unix.getpid ()) n)
    in
    try
      Unix.mkdir dir 0o700;
      dir
    with Unix.Unix_error (Unix.EEXIST, _, _) -> mk (n + 1)
  in
  let dir = mk 0 in
  let rec rm_rf path =
    match (Unix.lstat path).Unix.st_kind with
    | Unix.S_DIR ->
        let dh = Unix.opendir path in
        (try
           while true do
             let entry = Unix.readdir dh in
             if entry <> "." && entry <> ".." then
               rm_rf (Filename.concat path entry)
           done
         with End_of_file -> Unix.closedir dh);
        Unix.rmdir path
    | _ -> Unix.unlink path
  in
  Fun.protect ~finally:(fun () -> try rm_rf dir with _ -> ()) (fun () -> f dir)

let pct_encode s =
  let b = Buffer.create (String.length s) in
  String.iter (fun c ->
    match c with
    | ' ' | '%' | '\n' | '\r' ->
        Buffer.add_string b (Printf.sprintf "%%%02X" (Char.code c))
    | _ -> Buffer.add_char b c
  ) s;
  Buffer.contents b

let read_line_trimmed ic =
  let line = input_line ic in
  let n = String.length line in
  if n > 0 && line.[n - 1] = '\r' then String.sub line 0 (n - 1) else line

let () =
  if Array.length Sys.argv < 2 then fail "usage: fsmonitor_tests <watcher_exe>";
  let fsm_exe = Sys.argv.(1) in
  with_temp_dir "unison_fsm_test" (fun dir ->
    let (ic, oc) = Unix.open_process_args fsm_exe [| fsm_exe |] in
    Fun.protect
      ~finally:(fun () ->
        (try close_out oc with _ -> ());
        (try ignore (Unix.close_process (ic, oc)) with _ -> ()))
      (fun () ->
        let send s =
          output_string oc s;
          output_char oc '\n';
          flush oc
        in
        let expect_prefix prefix =
          let line = read_line_trimmed ic in
          let pl = String.length prefix in
          if String.length line < pl || String.sub line 0 pl <> prefix then
            fail (Printf.sprintf "expected prefix %S, got %S" prefix line);
          line
        in
        send "VERSION 1";
        ignore (expect_prefix "VERSION 1");

        let hash = "testhash123" in
        send (Printf.sprintf "START %s %s %s" hash (pct_encode dir) "");
        ignore (expect_prefix "OK");
        send "DIR ";
        ignore (expect_prefix "OK");
        send "DONE";

        (* Request notification and mutate a file inside the watched directory *)
        send ("WAIT " ^ hash);
        Unix.sleepf 0.15;
        let test_file = Filename.concat dir "hello.txt" in
        let f = open_out_bin test_file in
        output_string f "initial content\n";
        close_out f;

        ignore (expect_prefix ("CHANGES " ^ hash));

        send ("CHANGES " ^ hash);
        let saw_hello = ref false in
        let rec read_changes () =
          let line = read_line_trimmed ic in
          if line = "DONE" then ()
          else begin
            if String.length line >= 10 &&
               String.sub line 0 10 = "RECURSIVE " &&
               (let p = String.sub line 10 (String.length line - 10) in
                p = "hello.txt" || p = "") then
              saw_hello := true;
            read_changes ()
          end
        in
        read_changes ();
        if not !saw_hello then
          fail "did not receive RECURSIVE notification for hello.txt";

        Printf.printf "fsmonitor integration test passed\n%!"
      )
  )

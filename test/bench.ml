(* Unison performance benchmark suite (test/bench.ml)
   Run via: opam exec -- dune exec test/bench.exe -- [--dir <path>] *)

let now () = Unix.gettimeofday ()

let time_it f =
  let t0 = now () in
  let r = f () in
  let dt = now () -. t0 in
  (r, dt)

let rec rm_rf path =
  match Unix.lstat path with
  | exception Unix.Unix_error _ -> ()
  | st -> (
      match st.Unix.st_kind with
      | Unix.S_DIR ->
          let dh = Unix.opendir path in
          (try
             while true do
               match Unix.readdir dh with
               | "." | ".." -> ()
               | name -> rm_rf (Filename.concat path name)
             done
           with End_of_file -> ());
          Unix.closedir dh;
          (try Unix.rmdir path with _ -> ())
      | _ ->
          (try Unix.chmod path 0o600 with _ -> ());
          (try Unix.unlink path with _ -> ()))

let rec mkdir_p path =
  if not (Sys.file_exists path) then begin
    let parent = Filename.dirname path in
    if parent <> path then mkdir_p parent;
    try Unix.mkdir path 0o755 with Unix.Unix_error (Unix.EEXIST, _, _) -> ()
  end

let write_file_bytes path len seed =
  let oc = open_out_bin path in
  let chunk = Bytes.create 65536 in
  for i = 0 to Bytes.length chunk - 1 do
    Bytes.set chunk i (Char.chr ((i + seed) land 0xff))
  done;
  let rem = ref len in
  while !rem > 0 do
    let n = min !rem (Bytes.length chunk) in
    output oc chunk 0 n;
    rem := !rem - n
  done;
  close_out oc;
  let past = now () -. 10.0 in
  Unix.utimes path past past

let bench_blake3_mem () =
  let mb = 64 in
  let len = mb * 1024 * 1024 in
  let buf = Bytes.create len in
  for i = 0 to (len / 4096) - 1 do
    Bytes.set buf (i * 4096) (Char.chr (i land 0xff))
  done;
  (* Warmup *)
  ignore (Blake3.subbytes buf 0 (1024 * 1024));
  let digest, dt = time_it (fun () -> Blake3.bytes buf) in
  let mb_s = float mb /. dt in
  Printf.printf "  [BLAKE3 mem 64 MiB]          %7.1f ms  (%7.1f MiB/s)  [%s...]\n%!"
    (dt *. 1000.) mb_s (String.sub (Blake3.to_hex digest) 0 12)

let bench_blake3_files base =
  let dir = Filename.concat base "b3_files" in
  mkdir_p dir;
  let big = Filename.concat dir "big64m.bin" in
  write_file_bytes big (64 * 1024 * 1024) 7;
  let fsp = Fspath.canonize (Some dir) in
  let _, dt_big =
    time_it (fun () -> Fingerprint.file fsp (Path.fromString "big64m.bin"))
  in
  Printf.printf "  [BLAKE3 file 64 MiB]         %7.1f ms  (%7.1f MiB/s)\n%!"
    (dt_big *. 1000.) (64. /. dt_big);

  let small_dir = Filename.concat dir "small" in
  mkdir_p small_dir;
  let n_small = 2000 in
  for i = 0 to n_small - 1 do
    write_file_bytes (Filename.concat small_dir (Printf.sprintf "f_%04d.dat" i)) 4096 i
  done;
  let fsp_s = Fspath.canonize (Some small_dir) in
  let _, dt_small =
    time_it (fun () ->
      for i = 0 to n_small - 1 do
        ignore
          (Fingerprint.file fsp_s
             (Path.fromString (Printf.sprintf "f_%04d.dat" i)))
      done)
  in
  Printf.printf "  [BLAKE3 2000 x 4 KiB files]  %7.1f ms  (%7.0f files/s)\n%!"
    (dt_small *. 1000.) (float n_small /. dt_small)

let bench_umarshal () =
  (* 1. Recursive tree mimicking a 40,000-entry archive *)
  let module M = struct
    type node =
      | File of string * int64 * int64 * string
      | Dir of string * (string * node) list

    let mnode =
      Umarshal.rec1 (fun self ->
          Umarshal.sum2
            Umarshal.(prod4 string int64 int64 string id id)
            Umarshal.(prod2 string (list (prod2 string self id id)) id id)
            (function
              | File (a, b, c, d) -> I21 (a, b, c, d)
              | Dir (a, ks) -> I22 (a, ks))
            (function
              | I21 (a, b, c, d) -> File (a, b, c, d)
              | I22 (a, ks) -> Dir (a, ks)))
  end in
  let dig = String.make 32 '\xab' in
  let dirs =
    List.init 200 (fun d ->
        let kids =
          List.init 200 (fun f ->
              let nm = Printf.sprintf "file_%03d.txt" f in
              (nm, M.File (nm, Int64.of_int (f * 1024), 1700000000L, dig)))
        in
        let dnm = Printf.sprintf "dir_%03d" d in
        (dnm, M.Dir (dnm, kids)))
  in
  let tree = M.Dir ("root", dirs) in
  let s, dt_ser = time_it (fun () -> Umarshal.to_string M.mnode tree) in
  let _, dt_deser = time_it (fun () -> Umarshal.from_string M.mnode s 0) in
  Printf.printf
    "  [Umarshal tree 40k nodes]    ser %6.1f ms | deser %6.1f ms  (%.2f MiB)\n%!"
    (dt_ser *. 1000.) (dt_deser *. 1000.)
    (float (String.length s) /. (1024. *. 1024.));

  (* 2. int32bigarray (100k rsync weak checksums) *)
  let n = 100_000 in
  let ba = Bigarray.Array1.create Bigarray.int32 Bigarray.c_layout n in
  for i = 0 to n - 1 do
    Bigarray.Array1.set ba i (Int32.of_int (i * 2654435761))
  done;
  let enc, dt_ba_ser =
    time_it (fun () -> Umarshal.marshal_to_bytearray Umarshal.int32bigarray ba)
  in
  let _, dt_ba_deser =
    time_it (fun () ->
        Umarshal.unmarshal_from_bytearray Umarshal.int32bigarray enc 0)
  in
  Printf.printf
    "  [Umarshal int32ba 100k]      ser %6.1f ms | deser %6.1f ms\n%!"
    (dt_ba_ser *. 1000.) (dt_ba_deser *. 1000.)

let bench_sync_e2e base =
  let r1 = Filename.concat base "root1" in
  let r2 = Filename.concat base "root2" in
  mkdir_p r1;
  mkdir_p r2;
  (* 100 dirs x 20 files (4 KiB) + 8 x 8 MiB files = 64 MiB + 8 MiB *)
  for d = 0 to 99 do
    let sub = Filename.concat r1 (Printf.sprintf "sub_%03d" d) in
    mkdir_p sub;
    for f = 0 to 19 do
      write_file_bytes
        (Filename.concat sub (Printf.sprintf "item_%02d.dat" f))
        4096 ((d * 31) + f)
    done
  done;
  let big_dir = Filename.concat r1 "big" in
  mkdir_p big_dir;
  for i = 0 to 7 do
    write_file_bytes
      (Filename.concat big_dir (Printf.sprintf "blob_%d.bin" i))
      (8 * 1024 * 1024) (i + 100)
  done;

  let ctx = Context.create () in
  Context.with_context ctx (fun () ->
      Uicommon.Session.open_roots
        ~prefs:[ "batch = true"; "auto = true"; "terse = true"; "log = false"; "times = true" ]
        r1 r2;

      (* 1. Cold compare *)
      let scan1, dt_cold =
        time_it (fun () ->
            Uicommon.Session.scan ~displayWaitMessage:(fun () -> ()) ())
      in
      Printf.printf
        "  [E2E Cold Compare (2008 f)]  %7.1f ms  (%d recon items)\n%!"
        (dt_cold *. 1000.) (List.length scan1.items);

      (* 2. Initial full sync (64+8 MiB + 2000 files) *)
      let prop1, dt_sync1 =
        time_it (fun () ->
            Uicommon.Session.propagate ~commit_archive:true scan1.items)
      in
      Printf.printf
        "  [E2E Initial Sync (72 MiB)]  %7.1f ms  (transferred=%d, failed=%d)\n%!"
        (dt_sync1 *. 1000.) prop1.transferred (List.length prop1.failed_paths);

      (* 3. Warm 0-change compare *)
      let scan2, dt_warm =
        time_it (fun () ->
            Uicommon.Session.scan ~displayWaitMessage:(fun () -> ()) ())
      in
      Printf.printf
        "  [E2E Warm Compare (0 chg)]   %7.1f ms  (%d recon items)\n%!"
        (dt_warm *. 1000.) (List.length scan2.items);

      (* 4. Modify 100 small files + 4 x 8 MiB files, compare + sync *)
      for d = 0 to 99 do
        let p =
          Filename.concat
            (Filename.concat r1 (Printf.sprintf "sub_%03d" d))
            "item_00.dat"
        in
        write_file_bytes p 4096 (d + 999);
        let t = now () -. 5.0 in
        Unix.utimes p t t
      done;
      for i = 0 to 3 do
        let p = Filename.concat big_dir (Printf.sprintf "blob_%d.bin" i) in
        write_file_bytes p (8 * 1024 * 1024) (i + 500);
        let t = now () -. 5.0 in
        Unix.utimes p t t
      done;
      let scan3, dt_mod_cmp =
        time_it (fun () ->
            Uicommon.Session.scan ~displayWaitMessage:(fun () -> ()) ())
      in
      let prop3, dt_mod_sync =
        time_it (fun () ->
            Uicommon.Session.propagate ~commit_archive:true scan3.items)
      in
      Printf.printf
        "  [E2E Mod Compare (104 chg)]  %7.1f ms  (%d recon items)\n%!"
        (dt_mod_cmp *. 1000.) (List.length scan3.items);
      Printf.printf
        "  [E2E Mod Sync (32 MiB+100f)] %7.1f ms  (transferred=%d, failed=%d)\n%!"
        (dt_mod_sync *. 1000.) prop3.transferred (List.length prop3.failed_paths);

      Uicommon.Session.close_session ();
      if prop1.failed_paths <> [] || prop1.transferred <> 101
         || scan2.items <> [] || List.length scan3.items <> 104
         || prop3.failed_paths <> [] || prop3.transferred <> 104 then
        failwith "Unexpected end-to-end benchmark result")

let () =
  let base_dir = ref (Filename.concat (Filename.get_temp_dir_name ()) "unison_bench_tmp") in
  let i = ref 1 in
  while !i < Array.length Sys.argv do
    if Sys.argv.(!i) = "--dir" && !i + 1 < Array.length Sys.argv then begin
      base_dir := Sys.argv.(!i + 1);
      i := !i + 2
    end else
      incr i
  done;
  (* Re-exec once with UNISON set BEFORE Util.unisonDir is initialized so
     benchmarks never touch the user's real ~/.unison directory. *)
  if Sys.getenv_opt "UNISON_BENCH_ISO" = None then begin
    mkdir_p !base_dir;
    let rec create_run_dir attempt =
      let name = Printf.sprintf "run_%d_%d" (Unix.getpid ()) attempt in
      let path = Filename.concat !base_dir name in
      try Unix.mkdir path 0o700; path with
      | Unix.Unix_error (Unix.EEXIST, _, _) -> create_run_dir (attempt + 1)
    in
    let run_dir = create_run_dir 0 in
    let unison_dir = Filename.concat run_dir "unison_home" in
    mkdir_p unison_dir;
    Unix.putenv "UNISON" unison_dir;
    Unix.putenv "UNISON_BENCH_ISO" run_dir;
    let pid =
      Unix.create_process Sys.executable_name Sys.argv Unix.stdin Unix.stdout
        Unix.stderr
    in
    let _, st = Unix.waitpid [] pid in
    rm_rf run_dir;
    match st with
    | Unix.WEXITED c -> exit c
    | _ -> exit 1
  end;
  let run_dir = Sys.getenv "UNISON_BENCH_ISO" in
  Printf.printf "=== Unison Benchmark Suite (dir=%s) ===\n%!" run_dir;
  bench_blake3_mem ();
  bench_blake3_files run_dir;
  bench_umarshal ();
  bench_sync_e2e run_dir

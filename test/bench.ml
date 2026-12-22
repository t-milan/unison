(* Unison performance benchmark suite (test/bench.ml)

   Usage:
     dune exec test/bench.exe -- [options]
     dune exec test/bench.exe -- --compare BASE.jsonl NEW.jsonl

   Options:
     --dir PATH        Benchmark source and destination replicas on PATH.
                       Repeat for several volumes, e.g. C:\test (SSD),
                       D:\test (HDD) and E:\test (USB HDD). Storage
                       suites only run where --dir or --pair says.
     --pair SRC DST    Benchmark syncing from replica on SRC to replica on DST
                       (e.g. SSD -> USB HDD). Repeatable.
     --reps N          Repetitions per measurement (default 3).
     --cache MODE      warm | cold | both (default both).
     --suites LIST     Default micro,engine,hash,small,large. Also accepts
                       workers.
     --scale F         Multiply fixture sizes by F (default 1.0: 2,000 small
                       files, 4 x 16 MiB, 64 MiB hash file).
     --out FILE        Append results as JSON lines to FILE.
     --label TEXT      Free-form label stored with the results.
     --home DIR        Where the isolated archive directory is created
                       (default: system temp directory).
     --keep-fixtures   Build source fixtures once as PATH/fixture_* and
                       reuse them in later runs. On a spinning disk, where
                       files land on the platter dominates cold timings;
                       comparing two builds over the same fixture removes
                       that noise.

   Cache modes:
     warm   Dirty pages are flushed before each timed phase so that background
            writeback does not overlap a measurement; data stays cached.
     cold   Before each timed phase every fixture file is flushed and purged
            from the OS file cache. Without elevation only file data is
            purged ("cold-file"); NTFS metadata stays cached. Run elevated
            (Windows) or as root (Linux) to also drop metadata
            ("cold-system").

   Each sync phase is reported twice: "<phase>" is the time until Unison
   returns, "<phase>+flush" adds the time to write the copied data to the
   device. *)

external bench_now : unit -> float = "bench_now"
external flush_file : string -> bool = "bench_flush_file"
external purge_file : string -> bool = "bench_purge_file"
external purge_system : unit -> bool = "bench_purge_system"
external volume_info : string -> string = "bench_volume_info"

let time_it f =
  let t0 = bench_now () in
  let r = f () in
  (r, bench_now () -. t0)

(* ------------------------------------------------------------------ *)
(* Filesystem helpers                                                   *)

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

(* Apply [on_file] to every regular file and [on_dir] to every directory
   (children first) under [root]. *)
let rec walk ~on_file ~on_dir root =
  match Unix.lstat root with
  | exception Unix.Unix_error _ -> ()
  | st -> (
      match st.Unix.st_kind with
      | Unix.S_DIR ->
          let dh = Unix.opendir root in
          let names = ref [] in
          (try
             while true do
               match Unix.readdir dh with
               | "." | ".." -> ()
               | n -> names := n :: !names
             done
           with End_of_file -> ());
          Unix.closedir dh;
          List.iter
            (fun n -> walk ~on_file ~on_dir (Filename.concat root n))
            (List.rev !names);
          on_dir root
      | Unix.S_REG -> on_file root
      | _ -> ())

let fill_pattern buf seed =
  (* Cheap xorshift fill: incompressible enough that no layer can shortcut
     it, and different for every seed. *)
  let x = ref (Int64.of_int ((seed * 2654435761) lor 1)) in
  let n = Bytes.length buf in
  let i = ref 0 in
  while !i + 8 <= n do
    x := Int64.logxor !x (Int64.shift_left !x 13);
    x := Int64.logxor !x (Int64.shift_right_logical !x 7);
    x := Int64.logxor !x (Int64.shift_left !x 17);
    Bytes.set_int64_le buf !i !x;
    i := !i + 8
  done

let chunk = Bytes.create (1024 * 1024)

(* Fixture mtimes are set explicitly: Unison treats mtimes within ~2 s as
   equal (FAT tolerance), so rewrites must be given clearly distinct times. *)
let write_file path len seed ~mtime =
  let oc = open_out_bin path in
  let rem = ref len and k = ref 0 in
  while !rem > 0 do
    fill_pattern chunk (seed + (!k * 7919));
    let n = min !rem (Bytes.length chunk) in
    output oc chunk 0 n;
    rem := !rem - n;
    incr k
  done;
  close_out oc;
  Unix.utimes path mtime mtime

let fixture_time = Unix.gettimeofday () -. 86400.
let modified_time rep = fixture_time +. (float rep *. 10.)

(* ------------------------------------------------------------------ *)
(* Cache control                                                        *)

type cache = Warm | Cold

let system_purge_available = lazy (purge_system ())

let cache_name = function
  | Warm -> "warm"
  | Cold -> if Lazy.force system_purge_available then "cold-system" else "cold-file"

let flush_tree root =
  walk ~on_file:(fun p -> ignore (flush_file p)) ~on_dir:(fun _ -> ()) root

(* Bring [roots] to the state required by [cache] before a timed phase. *)
let settle cache roots =
  match cache with
  | Warm -> List.iter flush_tree roots
  | Cold ->
      List.iter
        (walk
           ~on_file:(fun p -> ignore (flush_file p); ignore (purge_file p))
           ~on_dir:(fun p -> ignore (purge_file p)))
        roots;
      if Lazy.force system_purge_available then ignore (purge_system ())

(* ------------------------------------------------------------------ *)
(* Results                                                              *)

type result = {
  target : string;
  media : string;
  cache_mode : string;
  suite : string;
  bench : string;
  samples : float list; (* milliseconds *)
  extra : (string * Json.t) list;
}

let median l =
  let a = Array.of_list l in
  Array.sort compare a;
  let n = Array.length a in
  if n = 0 then nan
  else if n mod 2 = 1 then a.(n / 2)
  else (a.((n / 2) - 1) +. a.(n / 2)) /. 2.

let list_min = List.fold_left min infinity
let list_max = List.fold_left max neg_infinity

let meta_label = ref ""
let meta_commit = ref "unknown"
let out_file = ref None

let git_commit () =
  let read cmd =
    try
      let ic = Unix.open_process_in cmd in
      let l = try input_line ic with End_of_file -> "" in
      let rest = try ignore (input_line ic); true with End_of_file -> false in
      ignore (Unix.close_process_in ic);
      (String.trim l, rest || l <> "")
    with _ -> ("", false)
  in
  match read "git rev-parse --short HEAD" with
  | "", _ -> "unknown"
  | c, _ ->
      let _, dirty = read "git status --porcelain --untracked-files=no" in
      if dirty then c ^ "+dirty" else c

let extra_to_string extra =
  String.concat "  "
    (List.map
       (fun (k, v) ->
         match v with
         | Json.String s -> k ^ "=" ^ s
         | Json.Int n -> k ^ "=" ^ Int64.to_string n
         | Json.Float f -> Printf.sprintf "%s=%.1f" k f
         | v -> k ^ "=" ^ Json.to_string v)
       extra)

let report r =
  let med = median r.samples in
  Printf.printf "  %-6s %-24s %-11s %9.1f ms  [min %9.1f  max %9.1f]  %s\n%!"
    r.suite r.bench r.cache_mode med (list_min r.samples) (list_max r.samples)
    (extra_to_string r.extra);
  match !out_file with
  | None -> ()
  | Some f ->
      let j =
        Json.Object
          ([ ("label", Json.String !meta_label);
             ("commit", Json.String !meta_commit);
             ("time", Json.Float (Unix.time ()));
             ("target", Json.String r.target);
             ("media", Json.String r.media);
             ("cache", Json.String r.cache_mode);
             ("suite", Json.String r.suite);
             ("bench", Json.String r.bench);
             ("samples_ms", Json.Array (List.map (fun s -> Json.Float s) r.samples));
             ("median_ms", Json.Float med) ]
          @ if r.extra = [] then [] else [ ("extra", Json.Object r.extra) ])
      in
      let oc = open_out_gen [ Open_wronly; Open_creat; Open_append ] 0o644 f in
      output_string oc (Json.to_string j);
      output_char oc '\n';
      close_out oc

(* Collects samples for several named phases across repetitions, keeping
   the order in which phases were first seen. *)
module Phases = struct
  type t = { mutable order : string list; tbl : (string, float list ref) Hashtbl.t;
             extra : (string, (string * Json.t) list) Hashtbl.t }

  let create () = { order = []; tbl = Hashtbl.create 8; extra = Hashtbl.create 8 }

  let add t ?(extra = []) name secs =
    (match Hashtbl.find_opt t.tbl name with
     | Some r -> r := (secs *. 1000.) :: !r
     | None ->
         t.order <- t.order @ [ name ];
         Hashtbl.add t.tbl name (ref [ secs *. 1000. ]));
    if extra <> [] then Hashtbl.replace t.extra name extra

  let report t ~target ~media ~cache_mode ~suite =
    List.iter
      (fun name ->
        report
          { target; media; cache_mode; suite; bench = name;
            samples = List.rev !(Hashtbl.find t.tbl name);
            extra = Option.value ~default:[] (Hashtbl.find_opt t.extra name) })
      t.order
end

(* ------------------------------------------------------------------ *)
(* Micro benchmarks (CPU only, no storage)                              *)

let bench_micro reps =
  let ph = Phases.create () in
  let mb = 64 in
  let len = mb * 1024 * 1024 in
  let buf = Bytes.create len in
  fill_pattern buf 1;
  ignore (Blake3.subbytes buf 0 (1024 * 1024));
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
  let tree =
    M.Dir
      ( "root",
        List.init 200 (fun d ->
            let dnm = Printf.sprintf "dir_%03d" d in
            ( dnm,
              M.Dir
                ( dnm,
                  List.init 200 (fun f ->
                      let nm = Printf.sprintf "file_%03d.txt" f in
                      (nm, M.File (nm, Int64.of_int (f * 1024), 1700000000L, dig))) ) )) )
  in
  let n = 100_000 in
  let ba = Bigarray.Array1.create Bigarray.int32 Bigarray.c_layout n in
  for i = 0 to n - 1 do
    Bigarray.Array1.set ba i (Int32.of_int (i * 2654435761))
  done;
  for _ = 1 to reps do
    let _, dt = time_it (fun () -> Blake3.bytes buf) in
    Phases.add ph "blake3-mem-64MiB" dt
      ~extra:[ ("MiB/s", Json.Float (float mb /. dt)) ];
    let s, dt = time_it (fun () -> Umarshal.to_string M.mnode tree) in
    Phases.add ph "umarshal-tree40k-ser" dt
      ~extra:[ ("MiB", Json.Float (float (String.length s) /. 1048576.)) ];
    let _, dt = time_it (fun () -> Umarshal.from_string M.mnode s 0) in
    Phases.add ph "umarshal-tree40k-deser" dt;
    let enc, dt =
      time_it (fun () -> Umarshal.marshal_to_bytearray Umarshal.int32bigarray ba)
    in
    Phases.add ph "umarshal-int32ba-ser" dt;
    let _, dt =
      time_it (fun () -> Umarshal.unmarshal_from_bytearray Umarshal.int32bigarray enc 0)
    in
    Phases.add ph "umarshal-int32ba-deser" dt
  done;
  Printf.printf "\n== cpu ==\n%!";
  Phases.report ph ~target:"cpu" ~media:"cpu" ~cache_mode:"-" ~suite:"micro"

(* ------------------------------------------------------------------ *)
(* Storage targets                                                      *)

type target = {
  name : string;
  src_base : string; (* the source directory given on the command line *)
  src_root : string; (* run directory on the source volume *)
  dst_root : string; (* run directory on the destination volume *)
  media : string;
}

let scale = ref 1.0
let keep_fixtures = ref false

(* A source fixture directory: kept and reused across runs with
   --keep-fixtures, otherwise private to this run. Returns the directory and
   whether it still needs building. A marker beside the directory records a
   completed build. *)
let fixture_dir t name =
  if !keep_fixtures then begin
    let dir = Filename.concat t.src_base (Printf.sprintf "fixture_%s_x%g" name !scale) in
    let marker = dir ^ ".complete" in
    if Sys.file_exists marker then (dir, false)
    else begin
      rm_rf dir;
      mkdir_p dir;
      (dir, true)
    end
  end else begin
    let dir = Filename.concat t.src_root name in
    mkdir_p dir;
    (dir, true)
  end

let fixture_built dir =
  if !keep_fixtures then close_out (open_out (dir ^ ".complete"))

let fixture_done dir = if not !keep_fixtures then rm_rf dir
let scaled n = max 1 (int_of_float (Float.round (float n *. !scale)))

(* Fingerprinting straight from the device: one large file and many small
   ones, on the source volume. *)
let bench_hash t caches reps =
  let dir, needs_build = fixture_dir t "hash" in
  let big_mb = scaled 64 in
  let small_dir = Filename.concat dir "small" in
  let n_small = scaled 500 in
  if needs_build then begin
    write_file (Filename.concat dir "big.bin") (big_mb * 1024 * 1024) 7 ~mtime:fixture_time;
    mkdir_p small_dir;
    for i = 0 to n_small - 1 do
      write_file (Filename.concat small_dir (Printf.sprintf "f_%05d.dat" i)) 4096 i ~mtime:fixture_time
    done;
    fixture_built dir
  end;
  let fsp = Fspath.canonize (Some dir) in
  let fsp_s = Fspath.canonize (Some small_dir) in
  List.iter
    (fun cache ->
      let ph = Phases.create () in
      for _ = 1 to reps do
        settle cache [ dir ];
        let _, dt = time_it (fun () -> Fingerprint.file fsp (Path.fromString "big.bin")) in
        Phases.add ph (Printf.sprintf "hash-%dMiB" big_mb) dt
          ~extra:[ ("MiB/s", Json.Float (float big_mb /. dt)) ];
        settle cache [ dir ];
        let _, dt =
          time_it (fun () ->
              for i = 0 to n_small - 1 do
                ignore
                  (Fingerprint.file fsp_s (Path.fromString (Printf.sprintf "f_%05d.dat" i)))
              done)
        in
        Phases.add ph (Printf.sprintf "hash-%dx4KiB" n_small) dt
          ~extra:[ ("files/s", Json.Float (float n_small /. dt)) ]
      done;
      Phases.report ph ~target:t.name ~media:t.media ~cache_mode:(cache_name cache)
        ~suite:"hash")
    caches;
  fixture_done dir

(* Isolate file opening and hashing from mutable scan state. Each domain
   owns a contiguous range. Include startup and joins in the timing. *)
let bench_workers t caches reps =
  let dir, needs_build = fixture_dir t "workers" in
  let n = scaled 4000 in
  let paths = Array.init n (fun i ->
      let name = Printf.sprintf "file_%06d.dat" i in
      if needs_build then write_file (Filename.concat dir name) 32 i ~mtime:fixture_time;
      Path.fromString name) in
  if needs_build then fixture_built dir;
  let root = Fspath.canonize (Some dir) in
  let hash workers =
    let results = Array.make n Fingerprint.dummy in
    let run k =
      for i = k * n / workers to (k + 1) * n / workers - 1 do
        results.(i) <- Fingerprint.file root paths.(i)
      done
    in
    let rec fork k =
      if k = 0 then run 0 else
        let worker = Domain.spawn (fun () -> run k) in
        Fun.protect ~finally:(fun () -> Domain.join worker) (fun () -> fork (k - 1))
    in
    fork (workers - 1);
    results
  in
  let reference = hash 1 in
  List.iter (fun cache ->
      let ph = Phases.create () in
      for rep = 1 to reps do
        let order = match rep mod 3 with 1 -> [1; 2; 4] | 2 -> [2; 4; 1] | _ -> [4; 1; 2] in
        List.iter (fun workers ->
            settle cache [dir];
            let results, dt = time_it (fun () -> hash workers) in
            if results <> reference then failwith "fingerprints changed";
            Phases.add ph (Printf.sprintf "%d-domains-%dx32B" workers n) dt
              ~extra:[("files/s", Json.Float (float n /. dt))])
          order
      done;
      Phases.report ph ~target:t.name ~media:t.media ~cache_mode:(cache_name cache)
        ~suite:"workers")
    caches;
  fixture_done dir

(* An end-to-end scenario: build a source tree once, then for each
   repetition sync it into a fresh destination (initial compare + sync),
   re-compare with no changes, modify some files and sync again. *)
type scenario = {
  sname : string;
  build : string -> unit;          (* populate source root *)
  modify : string -> int -> string list; (* src root, rep -> modified rel paths *)
}

let small_scenario () =
  let dirs = scaled 40 and per_dir = 50 in
  let rel d f = Filename.concat (Printf.sprintf "d%04d" d) (Printf.sprintf "f%03d.dat" f) in
  {
    sname = "small";
    build =
      (fun root ->
        for d = 0 to dirs - 1 do
          mkdir_p (Filename.concat root (Printf.sprintf "d%04d" d));
          for f = 0 to per_dir - 1 do
            write_file (Filename.concat root (rel d f)) 4096 ((d * per_dir) + f) ~mtime:fixture_time
          done
        done);
    modify =
      (fun root rep ->
        (* 2% of files: the first file of every directory *)
        List.init dirs (fun d ->
            let r = rel d 0 in
            write_file (Filename.concat root r) 4096 ((rep * 1_000_003) + d)
              ~mtime:(modified_time rep);
            r));
  }

let large_scenario () =
  let mb = scaled 16 and n = 4 in
  let rel i = Printf.sprintf "large_%d.bin" i in
  {
    sname = "large";
    build =
      (fun root ->
        for i = 0 to n - 1 do
          write_file (Filename.concat root (rel i)) (mb * 1024 * 1024) (100 + i) ~mtime:fixture_time
        done);
    modify =
      (fun root rep ->
        write_file (Filename.concat root (rel 0)) (mb * 1024 * 1024) (rep * 7777)
          ~mtime:(modified_time rep);
        [ rel 0 ]);
  }

let prefs = [ "batch = true"; "auto = true"; "log = false"; "times = true" ]

let check what ~expected actual =
  if expected <> actual then
    failwith
      (Printf.sprintf "benchmark sanity check failed: %s (expected %d, got %d)" what
         expected actual)

let bench_scenario t caches reps sc =
  let src, needs_build = fixture_dir t ("src_" ^ sc.sname) in
  if needs_build then begin
    let (), dt_build = time_it (fun () -> sc.build src) in
    fixture_built src;
    Printf.printf "  (%s fixture built in %.1f s)\n%!" sc.sname dt_build
  end else
    Printf.printf "  (%s fixture reused from %s)\n%!" sc.sname src;
  let rep_counter = ref 0 in
  List.iter
    (fun cache ->
      let ph = Phases.create () in
      for _ = 1 to reps do
        incr rep_counter;
        let rep = !rep_counter in
        let dst = Filename.concat t.dst_root (Printf.sprintf "dst_%s_%d" sc.sname rep) in
        mkdir_p dst;
        let ctx = Context.create () in
        Context.with_context ctx (fun () ->
            Uicommon.Session.open_roots ~prefs src dst;
            let scan () = Uicommon.Session.scan ~displayWaitMessage:(fun () -> ()) () in
            settle cache [ src; dst ];
            let s1, dt = time_it scan in
            Phases.add ph "initial-compare" dt
              ~extra:[ ("items", Json.Int (Int64.of_int (List.length s1.items))) ];
            settle cache [ src; dst ];
            let p1, dt = time_it (fun () ->
                Uicommon.Session.propagate ~commit_archive:true s1.items) in
            let (), dtf = time_it (fun () -> flush_tree dst) in
            check "initial sync failures" ~expected:0 (List.length p1.failed_paths);
            check "initial sync transfers" ~expected:(List.length s1.items) p1.transferred;
            Phases.add ph "initial-sync" dt;
            Phases.add ph "initial-sync+flush" (dt +. dtf);
            settle cache [ src; dst ];
            let s2, dt = time_it scan in
            check "no-change compare items" ~expected:0 (List.length s2.items);
            Phases.add ph "nochange-compare" dt;
            let changed = sc.modify src rep in
            settle cache [ src; dst ];
            let s3, dt = time_it scan in
            check "modified compare items" ~expected:(List.length changed) (List.length s3.items);
            Phases.add ph "modified-compare" dt
              ~extra:[ ("items", Json.Int (Int64.of_int (List.length s3.items))) ];
            settle cache [ src; dst ];
            let p3, dt = time_it (fun () ->
                Uicommon.Session.propagate ~commit_archive:true s3.items) in
            let (), dtf = time_it (fun () ->
                List.iter (fun r -> ignore (flush_file (Filename.concat dst r))) changed) in
            check "modified sync failures" ~expected:0 (List.length p3.failed_paths);
            check "modified sync transfers" ~expected:(List.length changed) p3.transferred;
            Phases.add ph "modified-sync" dt;
            Phases.add ph "modified-sync+flush" (dt +. dtf);
            Uicommon.Session.close_session ());
        rm_rf dst
      done;
      Phases.report ph ~target:t.name ~media:t.media ~cache_mode:(cache_name cache)
        ~suite:sc.sname)
    caches;
  fixture_done src

(* ------------------------------------------------------------------ *)
(* Compare stages over generated entries, without a file tree           *)

let entry_props () =
  let file = Filename.concat Util.unisonDir "bench_entry" in
  write_file file 32 1 ~mtime:fixture_time;
  let dir = Fspath.canonize (Some Util.unisonDir) in
  let get name = (Fileinfo.get true dir (Path.fromString name)).Fileinfo.desc in
  (get "bench_entry", get "")

let fake_fingerprint =
  let dir = lazy (Fspath.canonize (Some Util.unisonDir)) in
  fun seed ->
    Os.fullfingerprint_of_data (Fingerprint.of_blake3 (Blake3.string seed))
      (Lazy.force dir) Path.empty `FILE

(* [n] files, 100 per folder, as bench_compare.py writes them. [`New] is a
   first scan and [`Changed] is one with every file rewritten. *)
let generated_update (file, dir) kind n =
  let stamp = Fileinfo.RescanStamp and ress = Osx.ressDummy in
  let entry i =
    let fp = fake_fingerprint (string_of_int i) in
    let prev = match kind with
      | `New -> Common.New
      | `Changed -> Common.PrevFile (file, fake_fingerprint (Printf.sprintf "old %d" i), stamp, ress) in
    (Name.fromString (Printf.sprintf "file-%07d.dat" i),
     Common.Updates (Common.File (file, Common.ContentsUpdated (fp, stamp, ress)), prev))
  in
  let prev, perms = match kind with
    | `New -> (Common.New, Common.PropsUpdated)
    | `Changed -> (Common.PrevDir dir, Common.PropsSame) in
  let folder children = Common.Updates (Common.Dir (dir, children, perms, false), prev) in
  folder (List.init ((n + 99) / 100) (fun d ->
      (Name.fromString (Printf.sprintf "folder-%05d" d),
       folder (List.init (min 100 (n - d * 100)) (fun f -> entry (d * 100 + f))))))

let generated_changes n =
  let update = generated_update (entry_props ()) `Changed n in
  [ ((Path.empty, update, []), (Path.empty, Common.NoUpdates, [])) ]

(* Open two empty replicas in the isolated state directory. *)
let with_empty_session name f =
  let root side = Filename.concat Util.unisonDir (name ^ side) in
  mkdir_p (root "_l");
  mkdir_p (root "_r");
  Context.with_context (Context.create ()) (fun () ->
      Uicommon.Session.open_roots ~prefs (root "_l") (root "_r");
      let scan = Uicommon.Session.scan ~displayWaitMessage:(fun () -> ()) () in
      check "empty scan" ~expected:0 (List.length scan.items);
      Fun.protect ~finally:Uicommon.Session.close_session f)

let bench_engine reps =
  let n = scaled 100_000 in
  let props = entry_props () in
  let ph = Phases.create () in
  let timed name f =
    Gc.compact ();
    let r, dt = time_it f in
    Phases.add ph name dt ~extra:[ ("us/entry", Json.Float (dt *. 1e6 /. float n)) ];
    r
  in
  let found = generated_update props `New n in
  let changes = generated_changes n in
  for rep = 1 to reps do
    with_empty_session (Printf.sprintf "engine_%d" rep) (fun () ->
        let both = [ ((Path.empty, found, []), (Path.empty, found, [])) ] in
        let items, equal, _ =
          timed "reconcile-equal+save" (fun () -> Recon.reconcileAll both) in
        check "equal files left to sync" ~expected:0 (List.length items);
        check "equal files found" ~expected:1 (Bool.to_int equal);
        let _, count, _ = timed "equal-json" (fun () -> Uiipc.equal_items_json [||]) in
        check "matching files" ~expected:n count;
        let archive = Update.getSubArchiveLocal Path.empty in
        let data = timed "archive-write" (fun () -> Umarshal.to_string Update.marchive archive) in
        let parsed = timed "archive-read" (fun () -> Umarshal.from_string Update.marchive data 0) in
        let files = ref [] in
        Update.iterFiles (Fspath.canonize (Some Util.unisonDir)) Path.empty parsed
          (fun _ path fp -> files := (path, fp) :: !files);
        check "archived files" ~expected:n (List.length !files);
        let files = List.rev !files in
        let cache = Filename.concat Util.unisonDir "bench_fpcache" in
        Fpcache.init true false cache;
        timed "fpcache-write" (fun () ->
            List.iter (fun (path, fp) ->
                Fpcache.save path (fst props, fp, Fileinfo.RescanStamp, Osx.ressDummy)) files;
            Fpcache.finish ());
        timed "fpcache-read" (fun () ->
            (* The first lookup reads the file *)
            Fpcache.init true false cache;
            ignore (Fpcache.canPrefetch Path.empty));
        check "uncached files" ~expected:0
          (List.length (List.filter (fun (path, _) -> Fpcache.canPrefetch path) files));
        Fpcache.finish ();
        let items, _, _ = timed "reconcile-changed" (fun () -> Recon.reconcileAll changes) in
        check "changed files" ~expected:n (List.length items);
        let items = Array.of_list items in
        let json, _ = timed "json-build" (fun () -> Uiipc.items_and_summary_json items) in
        let text = timed "json-encode" (fun () -> Json.to_string json) in
        if String.length text < 100 * n then failwith "benchmark JSON is too short")
  done;
  Printf.printf "\n== compare stages, %d generated files per side ==\n%!" n;
  Phases.report ph ~target:(Printf.sprintf "%d entries" n) ~media:"cpu" ~cache_mode:"-"
    ~suite:"engine"

(* Stand in for the engine behind [bench_compare.py --client-only]. Answer
   Compare at once with [n] changed files in the production wire format, so
   the time is spent in the pipe, the client's parser and its presenter. *)
let serve_client n =
  set_binary_mode_out stdout true;
  let send j = print_string (Json.to_string j); print_char '\n'; flush stdout in
  let items, summary = with_empty_session "client" (fun () ->
      let items, _, _ = Recon.reconcileAll (generated_changes n) in
      Uiipc.items_and_summary_json (Array.of_list items)) in
  let result = Json.to_string (Json.Object [
      ("aborted", Json.Bool false); ("items", items); ("summary", summary);
      ("any_equal_updates", Json.Bool false); ("dangerous_paths", Json.Array []);
      ("found_archives", Json.Bool true); ("equal_items", Json.Array []);
      ("equal_count", Json.int 0); ("equal_bytes", Json.int 0) ]) in
  send (Json.Object [ ("event", Json.String "ready"); ("data", Json.Object [
      ("protocol_version", Json.int Uiipc.protocol_version);
      ("unison_version", Json.String Uutil.myVersion);
      ("unison_dir", Json.String Util.unisonDir) ]) ]);
  try
    while true do
      let request = Json.of_string (input_line stdin) in
      let field k j = Option.value ~default:Json.Null (Json.member k j) in
      let id = field "id" request in
      match field "method" request with
      | Json.String "scan" ->
          Printf.printf "{\"id\":%s,\"result\":%s}\n%!" (Json.to_string id) result
      | Json.String "open_profile" ->
          let params = field "params" request in
          send (Json.Object [ ("id", id); ("result", Json.Object [
              ("profile", Json.String ""); ("root1", field "root1" params);
              ("root2", field "root2" params) ]) ])
      | Json.String "list_profiles" ->
          send (Json.Object [ ("id", id); ("result", Json.Object [ ("profiles", Json.Array []) ]) ])
      | Json.String "quit" -> raise End_of_file
      | _ -> send (Json.Object [ ("id", id); ("result", Json.Object []) ])
    done
  with End_of_file -> ()

(* ------------------------------------------------------------------ *)
(* Comparison of two result files                                       *)

(* Exact two-sided rank-sum test: the probability that two sets of samples
   from identical builds differ in rank at least this much. Ties share their
   average rank. Ranks are doubled to stay integral. The same test is in
   bench_compare.py. *)
let rank_sum_p a b =
  let a = Array.of_list a and b = Array.of_list b in
  let all = Array.append a b in
  let count f = Array.fold_left (fun n x -> if f x then n + 1 else n) 0 all in
  let rank v = 2 * count (fun x -> x < v) + count (fun x -> x = v) + 1 in
  let k = Array.length a and n = Array.length all in
  let ranks = Array.map rank all in
  let total = Array.fold_left (+) 0 ranks in
  (* ways.(size).(sum): subsets of the ranks seen so far *)
  let ways = Array.make_matrix (k + 1) (total + 1) 0. in
  ways.(0).(0) <- 1.;
  Array.iter (fun r ->
      for size = k downto 1 do
        for sum = total downto r do
          ways.(size).(sum) <- ways.(size).(sum) +. ways.(size - 1).(sum - r)
        done
      done) ranks;
  let distance sum = abs (sum * n - k * total) in
  let observed = distance (Array.fold_left (fun s v -> s + rank v) 0 a) in
  let extreme = ref 0. and every = ref 0. in
  Array.iteri (fun sum w ->
      every := !every +. w;
      if distance sum >= observed then extreme := !extreme +. w) ways.(k);
  !extreme /. !every

let significance = 0.01

let load_results file =
  let build = ref None in
  let ic = open_in file in
  let rec loop acc =
    match input_line ic with
    | exception End_of_file -> close_in ic; List.rev acc
    | "" -> loop acc
    | line ->
        let j = Json.of_string line in
        let str k = Option.value ~default:"" (Option.bind (Json.member k j) Json.as_string) in
        let samples =
          match Option.bind (Json.member "samples_ms" j) Json.as_list with
          | Some l ->
              List.filter_map (function Json.Float f -> Some f
                                       | Json.Int n -> Some (Int64.to_float n)
                                       | _ -> None) l
          | None -> []
        in
        let this = (str "label", str "commit") in
        if Option.value ~default:this !build <> this then
          failwith (file ^ " holds results from more than one label or commit");
        build := Some this;
        let key = (str "suite", str "bench", str "target", str "cache") in
        loop ((key, samples) :: acc)
  in
  (* Alternated runs append to the same file. Pool their samples. *)
  let tbl = Hashtbl.create 64 and order = ref [] in
  List.iter
    (fun (k, s) ->
      if not (Hashtbl.mem tbl k) then order := k :: !order;
      Hashtbl.replace tbl k (Option.value ~default:[] (Hashtbl.find_opt tbl k) @ s))
    (loop []);
  (List.rev !order, tbl)

let compare_files base_file new_file =
  let _, base = load_results base_file in
  let order, next = load_results new_file in
  let compared = ref 0 in
  Printf.printf "%-6s %-24s %-28s %-11s %7s %10s %10s %8s %7s  %s\n"
    "suite" "bench" "target" "cache" "n" "base ms" "new ms" "delta" "p" "verdict";
  List.iter
    (fun ((suite, bench, target, cache) as k) ->
      match Hashtbl.find_opt base k with
      | None -> ()
      | Some b ->
          let n = Hashtbl.find next k in
          let mb = median b and mn = median n in
          let p = rank_sum_p b n in
          let best = rank_sum_p (List.map (fun _ -> 0.) b) (List.map (fun _ -> 1.) n) in
          let verdict =
            if best > significance then "too few samples"
            else if p > significance || mn = mb then "within noise"
            else if mn < mb then "faster"
            else "SLOWER"
          in
          incr compared;
          Printf.printf "%-6s %-24s %-28s %-11s %3d/%-3d %10.1f %10.1f %+7.1f%% %7.4f  %s\n"
            suite bench target cache (List.length b) (List.length n) mb mn
            ((mn -. mb) /. mb *. 100.) p verdict)
    order;
  Printf.printf
    "\n%d comparisons at p <= %g. Identical builds would give up to %.1f false verdicts on average.\n"
    !compared significance (float !compared *. significance)

(* ------------------------------------------------------------------ *)
(* Main                                                                 *)

(* Keep engine console output out of the measurements, as the IPC UI does. *)
let silence () =
  Trace.messageDisplayer := (fun _ -> ());
  Trace.sendLogMsgsToStderr := false;
  Util.warnPrinter := Some (fun _ -> ())

let () =
  let argv = Sys.argv in
  if Array.length argv = 4 && argv.(1) = "--compare" then begin
    compare_files argv.(2) argv.(3);
    exit 0
  end;
  (match Sys.getenv_opt "UNISON_BENCH_CLIENT_FILES" with
   | Some n -> silence (); serve_client (int_of_string n); exit 0
   | None -> ());
  let dirs = ref [] and pairs = ref [] and reps = ref 3 and caches = ref [ Warm; Cold ] in
  let suites = ref [ "micro"; "engine"; "hash"; "small"; "large" ] and home = ref None in
  let i = ref 1 in
  let arg () =
    if !i + 1 >= Array.length argv then failwith ("missing value for " ^ argv.(!i));
    incr i;
    argv.(!i)
  in
  while !i < Array.length argv do
    (match argv.(!i) with
     | "--dir" -> dirs := !dirs @ [ arg () ]
     | "--pair" ->
         let a = arg () in
         let b = arg () in
         pairs := !pairs @ [ (a, b) ]
     | "--reps" -> reps := max 1 (int_of_string (arg ()))
     | "--cache" ->
         caches :=
           (match arg () with
            | "warm" -> [ Warm ]
            | "cold" -> [ Cold ]
            | "both" -> [ Warm; Cold ]
            | s -> failwith ("bad --cache " ^ s))
     | "--suites" -> suites := String.split_on_char ',' (arg ())
     | "--scale" -> scale := float_of_string (arg ())
     | "--out" -> out_file := Some (arg ())
     | "--label" -> meta_label := arg ()
     | "--home" -> home := Some (arg ())
     | "--keep-fixtures" -> keep_fixtures := true
     | s -> failwith ("unknown argument " ^ s));
    incr i
  done;
  (* Storage suites only ever run in directories named explicitly. *)
  if !dirs = [] && !pairs = [] then suites := List.filter (fun s -> s = "micro" || s = "engine") !suites;
  (* Re-exec once with UNISON set BEFORE Util.unisonDir is initialized so
     benchmarks never touch the user's real ~/.unison directory. *)
  if Sys.getenv_opt "UNISON_BENCH_HOME" = None then begin
    let base =
      match !home with
      | Some h -> h
      | None -> Filename.get_temp_dir_name ()
    in
    mkdir_p base;
    let rec create attempt =
      let p = Filename.concat base (Printf.sprintf "unison_bench_home_%d_%d" (Unix.getpid ()) attempt) in
      try Unix.mkdir p 0o700; p with Unix.Unix_error (Unix.EEXIST, _, _) -> create (attempt + 1)
    in
    let h = create 0 in
    Unix.putenv "UNISON" h;
    Unix.putenv "UNISON_BENCH_HOME" h;
    let pid = Unix.create_process Sys.executable_name argv Unix.stdin Unix.stdout Unix.stderr in
    let _, st = Unix.waitpid [] pid in
    rm_rf h;
    match st with Unix.WEXITED c -> exit c | _ -> exit 1
  end;
  meta_commit := git_commit ();
  silence ();
  let caches = !caches and reps = !reps and suites = !suites in
  let cold_mode = if List.mem Cold caches then cache_name Cold else "n/a" in
  Printf.printf "=== Unison benchmark  commit=%s  reps=%d  scale=%g  cold mode=%s ===\n%!"
    !meta_commit reps !scale cold_mode;
  if List.mem Cold caches && not (Lazy.force system_purge_available) then
    Printf.printf
      "    (not elevated: cold runs purge file data only; NTFS metadata stays cached)\n%!";
  if List.mem "micro" suites then bench_micro reps;
  if List.mem "engine" suites then bench_engine reps;
  let run_dirs = ref [] in
  let make_run_dir base =
    mkdir_p base;
    let p = Filename.concat base (Printf.sprintf "ubench_%d" (Unix.getpid ())) in
    mkdir_p p;
    run_dirs := p :: !run_dirs;
    p
  in
  at_exit (fun () -> List.iter rm_rf !run_dirs);
  let targets =
    List.map
      (fun d ->
        let r = make_run_dir d in
        { name = d; src_base = d; src_root = r; dst_root = r; media = volume_info r })
      !dirs
    @ List.map
        (fun (a, b) ->
          let ra = make_run_dir a and rb = make_run_dir b in
          { name = a ^ " -> " ^ b; src_base = a; src_root = ra; dst_root = rb;
            media = volume_info ra ^ " -> " ^ volume_info rb })
        !pairs
  in
  List.iter
    (fun t ->
      Printf.printf "\n== %s  [%s] ==\n%!" t.name t.media;
      if List.mem "hash" suites && t.src_root = t.dst_root then bench_hash t caches reps;
      if List.mem "workers" suites && t.src_root = t.dst_root then bench_workers t caches reps;
      if List.mem "small" suites then bench_scenario t caches reps (small_scenario ());
      if List.mem "large" suites then bench_scenario t caches reps (large_scenario ()))
    targets

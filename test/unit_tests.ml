(* Out-of-binary unit and property test suite for Unison core modules. *)

let passed = ref 0
let failed = ref 0

let check name cond =
  if cond then
    incr passed
  else begin
    incr failed;
    Printf.eprintf "FAIL: %s\n%!" name
  end

let check_eq ~pp name expected actual =
  if expected = actual then
    incr passed
  else begin
    incr failed;
    Printf.eprintf "FAIL: %s (expected %s, got %s)\n%!"
      name (pp expected) (pp actual)
  end

let check_raises name pred f =
  try
    ignore (f ());
    incr failed;
    Printf.eprintf "FAIL: %s (expected exception, succeeded)\n%!" name
  with e ->
    if pred e then incr passed
    else begin
      incr failed;
      Printf.eprintf "FAIL: %s (unexpected exception: %s)\n%!"
        name (Printexc.to_string e)
    end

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

(* Deterministic PRNG for reproducible property tests *)
let rng = Random.State.make [| 0x2026; 0x1208; 0x554E; 0x4953 |]

let rand_string max_len =
  let len = Random.State.int rng (max_len + 1) in
  String.init len (fun _ -> Char.chr (Random.State.int rng 256))

let rand_ascii max_len =
  let len = Random.State.int rng (max_len + 1) in
  String.init len (fun _ -> Char.chr (32 + Random.State.int rng 95))

(* ------------------------------------------------------------------------- *)
(* 1. Umarshal round-trip & adversarial/fuzzing tests                        *)
(* ------------------------------------------------------------------------- *)

let test_umarshal () =
  (* Basic round trips via to_string/from_string and bytearray *)
  let roundtrip_str m x =
    let s = Umarshal.to_string m x in
    Umarshal.from_string m s 0
  in
  let roundtrip_ba m x =
    let ba = Umarshal.marshal_to_bytearray m x in
    Umarshal.unmarshal_from_bytearray m ba 0
  in
  check_eq ~pp:string_of_bool "umarshal bool true" true (roundtrip_str Umarshal.bool true);
  check_eq ~pp:string_of_bool "umarshal bool false" false (roundtrip_ba Umarshal.bool false);
  check_eq ~pp:string_of_int "umarshal int min_int" min_int (roundtrip_str Umarshal.int min_int);
  check_eq ~pp:string_of_int "umarshal int max_int" max_int (roundtrip_ba Umarshal.int max_int);
  check_eq ~pp:(function None -> "None" | Some i -> Printf.sprintf "Some %d" i)
    "umarshal option" (Some (-12345)) (roundtrip_str (Umarshal.option Umarshal.int) (Some (-12345)));
  check_eq ~pp:Int64.to_string "umarshal int64" Int64.max_int (roundtrip_ba Umarshal.int64 Int64.max_int);
  check_eq ~pp:string_of_float "umarshal float" 3.14159265358979 (roundtrip_ba Umarshal.float 3.14159265358979);

  (* Large (> 64 KiB) string & bytearray round-trip through chunked path *)
  let big_str = String.init 150_000 (fun i -> Char.chr ((i * 31) land 255)) in
  check "umarshal 150KB string" (roundtrip_str Umarshal.string big_str = big_str);
  check "umarshal 150KB string via ba" (roundtrip_ba Umarshal.string big_str = big_str);

  let big_ba = Bigarray.(Array1.create char c_layout 140_000) in
  for i = 0 to 139_999 do big_ba.{i} <- Char.chr ((i * 17) land 255) done;
  let big_ba' = roundtrip_ba Umarshal.bytearray big_ba in
  let ba_eq = ref (Bigarray.Array1.dim big_ba' = 140_000) in
  if !ba_eq then
    for i = 0 to 139_999 do
      if big_ba'.{i} <> big_ba.{i} then ba_eq := false
    done;
  check "umarshal 140KB bytearray" !ba_eq;

  let big_i32 = Bigarray.(Array1.create int32 c_layout 20_000) in
  for i = 0 to 19_999 do big_i32.{i} <- Int32.of_int (i * 13 - 5000) done;
  let big_i32' = roundtrip_ba Umarshal.int32bigarray big_i32 in
  let i32_eq = ref (Bigarray.Array1.dim big_i32' = 20_000) in
  if !i32_eq then
    for i = 0 to 19_999 do
      if big_i32'.{i} <> big_i32.{i} then i32_eq := false
    done;
  check "umarshal 20k int32bigarray" !i32_eq;

  (* Property test: 50 random lists of strings *)
  let m_list = Umarshal.list Umarshal.string in
  let prop_ok = ref true in
  for _ = 1 to 50 do
    let n = Random.State.int rng 25 in
    let xs = List.init n (fun _ -> rand_string 64) in
    if roundtrip_ba m_list xs <> xs then prop_ok := false
  done;
  check "umarshal list string property (50 trials)" !prop_ok;

  (* Adversarial inputs: must raise Umarshal.Error, never OOM or Invalid_argument *)
  let is_umarshal_err = function Umarshal.Error _ -> true | _ -> false in

  let make_raw_packet payload =
    let len = String.length payload in
    let b = Bytes.create (8 + len) in
    Bytes.set_int64_be b 0 (Int64.of_int len);
    Bytes.blit_string payload 0 b 8 len;
    b
  in
  let encode_int_payload n =
    let s = Umarshal.to_string Umarshal.int n in
    String.sub s Umarshal.header_size (String.length s - Umarshal.header_size)
  in

  (* Truncated header *)
  check_raises "umarshal short header" is_umarshal_err (fun () ->
    Umarshal.from_string Umarshal.int "1234" 0);
  (* Negative offset *)
  check_raises "umarshal negative offset" is_umarshal_err (fun () ->
    let s = Umarshal.to_string Umarshal.int 42 in
    Umarshal.from_string Umarshal.int s (-1));
  (* Negative string length *)
  check_raises "umarshal negative string len" is_umarshal_err (fun () ->
    let b = make_raw_packet (encode_int_payload (-1)) in
    Umarshal.from_bytes Umarshal.string b 0);
  (* Huge fake string length (100 GB) in tiny packet: must fail without OOM *)
  check_raises "umarshal 100GB fake string len" is_umarshal_err (fun () ->
    let b = make_raw_packet (encode_int_payload 100_000_000_000) in
    Umarshal.from_bytes Umarshal.string b 0);
  (* Huge fake bytearray length *)
  check_raises "umarshal 100GB fake bytearray len" is_umarshal_err (fun () ->
    let b = make_raw_packet (encode_int_payload 100_000_000_000) in
    Umarshal.from_bytes Umarshal.bytearray b 0);
  (* Huge fake int32bigarray length *)
  check_raises "umarshal huge int32bigarray len" is_umarshal_err (fun () ->
    let b = make_raw_packet (encode_int_payload 1_000_000_000) in
    Umarshal.from_bytes Umarshal.int32bigarray b 0);
  (* Huge fake unit list length (CPU/OOM spin defense) *)
  check_raises "umarshal huge unit list len" is_umarshal_err (fun () ->
    let b = make_raw_packet (encode_int_payload max_int) in
    Umarshal.from_bytes (Umarshal.list Umarshal.unit) b 0);

  (* Fuzz test: 200 random byte buffers must never crash or raise unexpected exns *)
  let fuzz_ok = ref true in
  let m_complex = Umarshal.(list (prod2 string int (fun x -> x) (fun x -> x))) in
  for _ = 1 to 200 do
    let raw = rand_string 64 in
    let ba = Bytearray.of_string raw in
    try ignore (Umarshal.unmarshal_from_bytearray m_complex ba 0)
    with
    | Umarshal.Error _ -> ()
    | e ->
        Printf.eprintf "Fuzz unexpected exn: %s\n%!" (Printexc.to_string e);
        fuzz_ok := false
  done;
  check "umarshal fuzzing 200 random payloads" !fuzz_ok

(* ------------------------------------------------------------------------- *)
(* 2. Unicode & Case equivalence-class tests                                 *)
(* ------------------------------------------------------------------------- *)

let test_unicode_and_case () =
  (* UTF-8 validation across 1, 2, 3, and 4 byte characters *)
  let samples = [
    "hello.txt";
    "caf\xc3\xa9";                 (* 2-byte é NFC *)
    "cafe\xcc\x81";                (* e + combining acute NFD *)
    "\xe4\xb8\xad\xe6\x96\x87";    (* 3-byte CJK 中文 *)
    "\xf0\x9f\x98\x80";            (* 4-byte emoji 😀 *)
    "a\xc3\xa9\xe2\x82\xac\xf0\x9f\x9a\x80"; (* mixed 1/2/3/4 bytes *)
  ] in
  List.iter (fun s ->
    check ("utf8 valid: " ^ String.escaped s) (Unicode.check_utf_8 s);
    let u16 = Unicode.to_utf_16 s in
    let back = Unicode.from_utf_16 u16 in
    check ("utf16 roundtrip: " ^ String.escaped s) (back = s);
    let comp = Unicode.compose (Unicode.decompose s) in
    check ("compose(decompose) valid utf8: " ^ String.escaped s) (Unicode.check_utf_8 comp)
  ) samples;

  (* NFC vs NFD equivalence *)
  let nfc = "caf\xc3\xa9" in
  let nfd = "cafe\xcc\x81" in
  check "unicode case_sensitive_compare NFC == NFD"
    (Unicode.case_sensitive_compare nfc nfd = 0);
  check "unicode case_insensitive_compare CAFÉ == cafe+combining"
    (Unicode.case_insensitive_compare "CAF\xc3\x89" nfd = 0);
  check "unicode invalid utf8 rejected"
    (not (Unicode.check_utf_8 "\xff\xfe"));

  (* Case mode invariant: compare a b = 0 => hash a = hash b *)
  let modes = [
    (false, false, "Sensitive");
    (true,  false, "Insensitive");
    (false, true,  "UnicodeSensitive");
    (true,  true,  "UnicodeInsensitive");
  ] in
  let pairs = [
    ("FooBar", "foobar");
    ("caf\xc3\xa9", "cafe\xcc\x81");
    ("CAF\xc3\x89", "caf\xc3\xa9");
    ("a.txt", "b.txt");
    ("\xe4\xb8\xad", "\xe4\xb8\xad");
    ("\xf0\x9f\x98\x80", "\xf0\x9f\x98\x80");
  ] in
  List.iter (fun (insens, uni, label) ->
    Case.init insens uni;
    let ops = Case.ops () in
    let ok = ref true in
    List.iter (fun (a, b) ->
      let c1 = ops#compare a b in
      let c2 = ops#compare b a in
      if (c1 < 0 && not (c2 > 0)) || (c1 > 0 && not (c2 < 0)) || (c1 = 0 && c2 <> 0) then
        ok := false;
      if c1 = 0 && ops#hash a <> ops#hash b then
        ok := false
    ) pairs;
    check ("Case invariant (" ^ label ^ ")") !ok
  ) modes;
  Case.init false true

(* ------------------------------------------------------------------------- *)
(* 3. Rx, Pred, and Path tests                                               *)
(* ------------------------------------------------------------------------- *)

let test_rx_pred_path () =
  (* Rx BOL vs non-BOL cache isolation *)
  let r_bol = Rx.rx "^abc" in
  check "rx ^abc matches abc" (Rx.match_string r_bol "abc");
  check "rx ^abc does not match substring xabc" (not (Rx.match_substring r_bol "xabc"));
  check "rx ^abc matches substring after newline" (Rx.match_substring r_bol "x\nabc");

  (* Rx.globx trailing backslash must raise Parse_error, not Invalid_argument *)
  check_raises "rx globx trailing backslash raises Parse_error"
    (function Rx.Parse_error -> true | _ -> false)
    (fun () -> Rx.globx "trailing\\");

  let g = Rx.globx "*.{ml,mli}" in
  check "rx globx matches foo.ml" (Rx.match_string g "foo.ml");
  check "rx globx matches foo.mli" (Rx.match_string g "foo.mli");
  check "rx globx rejects foo.c" (not (Rx.match_string g "foo.c"));

  (* Path basics *)
  let p = Path.fromString "a/b/c.txt" in
  check_eq ~pp:(fun s -> s) "Path.toString" "a/b/c.txt" (Path.toString p);
  check_eq ~pp:string_of_int "Path.toNames len" 3 (List.length (Path.toNames p))

(* ------------------------------------------------------------------------- *)
(* 4. Clroot SSH injection & URI parsing tests                               *)
(* ------------------------------------------------------------------------- *)

let test_clroot () =
  let is_rejected = function Util.Fatal _ | Prefs.IllegalValue _ -> true | _ -> false in

  (match Clroot.parseRoot "ssh://alice@example.com:2222/sync/dir" with
   | Clroot.ConnectByShell ("ssh", "example.com", Some "alice", Some "2222", Some "sync/dir") ->
       check "clroot valid ssh" true
   | _ -> check "clroot valid ssh" false);

  (match Clroot.parseRoot "socket://127.0.0.1:55443/dir" with
   | Clroot.ConnectBySocket ("127.0.0.1", "55443", Some "dir") ->
       check "clroot valid socket" true
   | _ -> check "clroot valid socket" false);

  (match Clroot.parseRoot "socket://{/tmp/unison.sock}/dir" with
   | Clroot.ConnectBySocket ("{/tmp/unison.sock}", "", Some "dir") ->
       check "clroot valid unix socket" true
   | _ -> check "clroot valid unix socket" false);

  (* Reject SSH option injection payloads *)
  check_raises "clroot rejects leading-dash ssh host" is_rejected (fun () ->
    Clroot.parseRoot "ssh://-oProxyCommand=evil/path");
  check_raises "clroot rejects leading-dash ssh user" is_rejected (fun () ->
    Clroot.parseRoot "ssh://-evil@host/path");
  check_raises "clroot rejects spaces/flags in ssh port" is_rejected (fun () ->
    Clroot.parseRoot "ssh://host:22 -oProxyCommand=evil/path");
  check_raises "clroot rejects unix socket syntax with ssh" is_rejected (fun () ->
    Clroot.parseRoot "ssh://{/tmp/sock}/path")

(* ------------------------------------------------------------------------- *)
(* 5. Fingerprint, Rsync memoryFootprint & delta transfer, Uutil.quotes      *)
(* ------------------------------------------------------------------------- *)

let test_blake3_vectors () =
  let make_pattern n =
    String.init n (fun i -> Char.chr (i mod 251))
  in
  (* Official BLAKE3 v1.0 test vectors *)
  check "BLAKE3 empty string vector"
    (Blake3.to_hex (Blake3.string "")
     = "af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262");
  check "BLAKE3 'abc' vector"
    (Blake3.to_hex (Blake3.string "abc")
     = "6437b3ac38465133ffb63b75273a8db548c558465d79db03fd359c6cd5bd9d85");
  check "BLAKE3 1025-byte multi-chunk vector"
    (Blake3.to_hex (Blake3.string (make_pattern 1025))
     = "d00278ae47eb27b34faecf67b4fe263f82d5412916c1ffd97c8cb7fb814b8444");
  let big = make_pattern 102400 in
  let big_expected =
    "bc3e3d41a1146b069abffad3c0d44860cf664390afce4d9661f7902e7943e085"
  in
  check "BLAKE3 102400-byte Merkle tree one-shot vector"
    (Blake3.to_hex (Blake3.string big) = big_expected);

  (* Streaming incremental update with irregular chunk sizes must match one-shot *)
  let st = Blake3.create () in
  let pos = ref 0 in
  let step = ref 1 in
  while !pos < String.length big do
    let take = min !step (String.length big - !pos) in
    Blake3.update_string st big !pos take;
    pos := !pos + take;
    step := (!step * 37 + 13) mod 4099 + 1
  done;
  check "BLAKE3 streaming irregular chunk sizes matches one-shot"
    (Blake3.to_hex (Blake3.finalize st) = big_expected);

  (* Channel hashing (full file & exact subrange) *)
  with_temp_dir "unison_blake3" (fun dir ->
    let f = Filename.concat dir "vec.bin" in
    let oc = open_out_bin f in
    output_string oc big;
    close_out oc;
    let ic = open_in_bin f in
    let d_all = Blake3.channel ic (-1) in
    close_in ic;
    check "BLAKE3 channel EOF matches 102400-byte vector"
      (Blake3.to_hex d_all = big_expected);
    let ic2 = open_in_bin f in
    let d_sub = Blake3.channel ic2 1025 in
    close_in ic2;
    check "BLAKE3 channel exact 1025-byte prefix matches 1025-byte vector"
      (Blake3.to_hex d_sub
       = "d00278ae47eb27b34faecf67b4fe263f82d5412916c1ffd97c8cb7fb814b8444"))

let test_fingerprint_rsync_quotes () =
  test_blake3_vectors ();
  let pf = Fingerprint.pseudo (Path.fromString "foo.bin") (Uutil.Filesize.ofInt 12345) in
  check "Fingerprint.pseudo ispseudo = true" (Fingerprint.ispseudo pf);

  (* Construct a 32-byte real BLAKE3 digest starting with "LEN" via Umarshal *)
  let fake_b3_raw = "LEN0123456789abcdef0123456789abc" in
  assert (String.length fake_b3_raw = 32);
  let encoded = Umarshal.to_string Umarshal.string fake_b3_raw in
  let real_fp = Umarshal.from_string Fingerprint.m encoded 0 in
  check "Fingerprint 32-byte BLAKE3 starting with LEN is NOT pseudo"
    (not (Fingerprint.ispseudo real_fp));

  (* Rsync memoryFootprint must return KiB, not bytes *)
  let size_100mb = Uutil.Filesize.ofInt64 104_857_600L in
  let fp_kib = Transfer.Rsync.memoryFootprint size_100mb size_100mb in
  check
    (Printf.sprintf "Rsync.memoryFootprint 100MB in KiB (%d < 4096)" fp_kib)
    (fp_kib > 0 && fp_kib < 4096);

  (* End-to-end Rsync preprocess + compress + decompress round-trip *)
  with_temp_dir "unison_rsync" (fun dir ->
    let old_f = Filename.concat dir "old.bin" in
    let new_f = Filename.concat dir "new.bin" in
    let out_f = Filename.concat dir "out.bin" in
    let base = Bytes.init 80_000 (fun i -> Char.chr ((i * 7 + 13) land 255)) in
    let oc = open_out_bin old_f in
    output_bytes oc base;
    close_out oc;
    let modified = Bytes.copy base in
    for i = 20_000 to 21_999 do Bytes.set modified i 'Z' done;
    let oc2 = open_out_bin new_f in
    output_bytes oc2 modified;
    close_out oc2;

    let src_len = Uutil.Filesize.ofInt (Bytes.length modified) in
    let dst_len = Uutil.Filesize.ofInt (Bytes.length base) in
    let ic_old = open_in_bin old_f in
    let (bi, bsize) = Transfer.Rsync.rsyncPreprocess ic_old src_len dst_len in
    let ic_new = open_in_bin new_f in
    let oc_out = open_out_bin out_f in
    let finished = ref false in
    Lwt_unix.run
      (Transfer.Rsync.rsyncCompress bi ic_new src_len (fun _ -> ())
         (fun ti ->
            finished := Transfer.Rsync.rsyncDecompress bsize ic_old oc_out (fun _ -> ()) ti;
            Lwt.return ()));
    close_in ic_old;
    close_in ic_new;
    close_out oc_out;
    check "Rsync decompress signaled finished" !finished;
    let ic_res = open_in_bin out_f in
    let res = really_input_string ic_res (in_channel_length ic_res) in
    close_in ic_res;
    check "Rsync output matches modified file byte-for-byte"
      (res = Bytes.to_string modified)
  );

  (* Uutil.quotes safety *)
  let q_newline = Uutil.quotes "a\nb\"c\\" in
  if Sys.win32 then begin
    check "Uutil.quotes Windows strips newline" (not (String.contains q_newline '\n'));
    check "Uutil.quotes Windows escapes embedded quote"
      (Util.findsubstring "\\\"" q_newline <> None);
    check "Uutil.quotes Windows doubles trailing backslash"
      (String.length q_newline >= 3 &&
       q_newline.[String.length q_newline - 1] = '"' &&
       q_newline.[String.length q_newline - 2] = '\\' &&
       q_newline.[String.length q_newline - 3] = '\\')
  end else
    check "Uutil.quotes Unix wraps in single quotes" (q_newline.[0] = '\'')

(* ------------------------------------------------------------------------- *)
(* 6. OS Advisory Locking, fsync, and Fpcache atomic persistence             *)
(* ------------------------------------------------------------------------- *)

let test_lock_fsync_fpcache () =
  with_temp_dir "unison_lock" (fun dir ->
    let lk = Filename.concat dir "lk.test" in
    check "Lock initially unlocked" (not (Lock.is_locked lk));
    check "Lock.acquire succeeds" (Lock.acquire lk);
    check "Lock.is_held_by_self true" (Lock.is_held_by_self lk);
    check "Lock.is_locked true" (Lock.is_locked lk);
    check "Lock.acquire duplicate fails" (not (Lock.acquire lk));

    (* Verify real OS-level contention on a separate file descriptor *)
    let fd2 = System.openfile lk [Unix.O_RDWR; Unix.O_CLOEXEC] 0o600 in
    let contended = not (System.try_lock_fd fd2) in
    Unix.close fd2;
    check "OS advisory lock blocks second handle" contended;

    Lock.release lk;
    check "Lock.is_held_by_self false after release" (not (Lock.is_held_by_self lk));
    check "Lock.is_locked false after release" (not (Lock.is_locked lk));
    check "Lock re-acquire succeeds" (Lock.acquire lk);
    Lock.release lk;

    (* Simulate stale lock file left after a crash (file exists, no OS lock held) *)
    let stale = Filename.concat dir "lk.stale" in
    let oc = open_out_bin stale in
    output_string oc "pid=999999 host=crashed\n";
    System.fsync_out_channel oc;
    close_out oc;
    System.fsync_dir dir;
    check "Stale unheld lock file reports is_locked = false" (not (Lock.is_locked stale));
    check "Lock.acquire succeeds over stale lock file" (Lock.acquire stale);
    Lock.release stale;

    (* Fpcache atomic persistence: temp file committed on finish *)
    let cache = Filename.concat dir "fp.cache" in
    Fpcache.init true false cache;
    let fp_dummy = Os.pseudoFingerprint (Path.fromString "x") (Uutil.Filesize.ofInt 10) in
    Fpcache.save (Path.fromString "x")
      (Props.dummy, fp_dummy, Fileinfo.NoStamp, Osx.ressDummy);
    Fpcache.finish ();
    check "Fpcache file exists after finish" (Sys.file_exists cache);
    check "Fpcache .tmp removed after finish" (not (Sys.file_exists (cache ^ ".tmp")));
    let _ = rand_ascii 8 in
    ()
  )

(* ------------------------------------------------------------------------- *)
(* 7. JSON Codec (RFC 8259)                                                  *)
(* ------------------------------------------------------------------------- *)

let test_json () =
  let roundtrip label v =
    let encoded = Json.to_string v in
    let decoded = Json.of_string encoded in
    check ("Json roundtrip: " ^ label) (decoded = v)
  in
  roundtrip "null" Json.Null;
  roundtrip "bool true" (Json.Bool true);
  roundtrip "bool false" (Json.Bool false);
  roundtrip "int64 large" (Json.Int 9_007_199_254_740_993L);
  roundtrip "int64 negative" (Json.Int (-42L));
  roundtrip "string escapes" (Json.String "line1\nline2\t\"quoted\"\\slash\x01\x1f");
  roundtrip "utf8 string" (Json.String "café 日本語 rocket");
  roundtrip "nested object"
    (Json.Object
       [
         ("id", Json.int 7);
         ("ok", Json.bool true);
         ("items", Json.Array [Json.Null; Json.string "a"; Json.int64 1234567890123L]);
       ]);

  (* UTF-16 surrogate pair decoding: \uD83D\uDE00 -> U+1F600 (UTF-8: F0 9F 98 80) *)
  let emoji = Json.of_string "\"\\uD83D\\uDE00\"" in
  check "Json decodes UTF-16 surrogate pair"
    (emoji = Json.String "\xF0\x9F\x98\x80");
  let bmp = Json.of_string "\"\\u00e9\"" in
  check "Json decodes BMP \\uXXXX" (bmp = Json.String "\xC3\xA9");

  (* Float formatting preserves decimal/finite semantics *)
  let f = Json.of_string "1.5e2" in
  check "Json parses exponent float" (f = Json.Float 150.0);
  check "Json encodes NaN as null" (Json.to_string (Json.Float Float.nan) = "null");

  (* Strict rejection of malformed inputs *)
  let expect_parse_err label s =
    let threw =
      try ignore (Json.of_string s); false
      with Json.Parse_error _ -> true
    in
    check ("Json rejects " ^ label) threw
  in
  expect_parse_err "empty" "";
  expect_parse_err "trailing garbage" "123 456";
  expect_parse_err "trailing comma" "[1, 2,]";
  expect_parse_err "unquoted key" "{a: 1}";
  expect_parse_err "unescaped newline" "\"a\nb\"";
  expect_parse_err "unpaired high surrogate" "\"\\uD83D\"";
  expect_parse_err "unpaired low surrogate" "\"\\uDE00\"";
  expect_parse_err "leading zero int" "01";
  let deep = String.make 200 '[' ^ String.make 200 ']' in
  expect_parse_err "excessive nesting depth" deep

let () =
  test_umarshal ();
  test_unicode_and_case ();
  test_rx_pred_path ();
  test_clroot ();
  test_fingerprint_rsync_quotes ();
  test_lock_fsync_fpcache ();
  test_json ();
  Printf.printf "Unit & property tests: %d passed, %d failed\n%!" !passed !failed;
  if !failed > 0 then exit 1

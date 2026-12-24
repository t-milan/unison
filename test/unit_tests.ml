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

(* ------------------------------------------------------------------------- *)
(* 1. Umarshal round-trip & adversarial/fuzzing tests                        *)
(* ------------------------------------------------------------------------- *)

let test_umarshal () =
  (* Basic round trips via to_string/from_string and bytearray *)
  let roundtrip_str m x =
    let s = Umarshal.to_string m x in
    Umarshal.from_string m s 0
  in
  Features.State.with_state (Features.State.create ()) (fun () ->
    let target = "../missing" in
    let old = Umarshal.to_string Umarshal.string target in
    check "legacy link text decodes without a kind"
      (Umarshal.from_string Os.mlink old 0 = {Os.target; directory = None});
    Features.setEnabled (Features.all ());
    List.iter (fun (name, directory) ->
      let link = {Os.target; directory} in
      check ("archive link round trip " ^ name) (roundtrip_str Os.mlink link = link))
      ["POSIX", None; "Windows file", Some false; "Windows directory", Some true]);
  let roundtrip_ba m x =
    let ba = Umarshal.marshal_to_bytearray m x in
    Umarshal.unmarshal_from_bytearray m ba 0
  in
  check_eq ~pp:string_of_bool "umarshal bool true" true (roundtrip_str Umarshal.bool true);
  check_eq ~pp:string_of_bool "umarshal bool false" false (roundtrip_ba Umarshal.bool false);
  List.iter (fun x ->
      check ("umarshal int matches int64 for " ^ string_of_int x)
        (Umarshal.to_string Umarshal.int x
         = Umarshal.to_string Umarshal.int64 (Int64.of_int x)))
    [0; 1; -1; 127; 128; -128; -129; 32767; 32768; -32768; -32769;
     0x7fffffff; 0x80000000; -0x80000000; -0x80000001; max_int; min_int];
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

  (* A value must not read past its own payload, even if the buffer goes on *)
  let truncations m x =
    let s = Umarshal.to_string m x in
    let n = String.length s - Umarshal.header_size in
    List.for_all (fun keep ->
        let b = Bytes.of_string (s ^ String.make 16 '\001') in
        Bytes.set_int64_be b 0 (Int64.of_int keep);
        match Umarshal.from_bytes m b 0 with
        | _ -> false
        | exception Umarshal.Error _ -> true)
      (List.init n Fun.id) in
  check "umarshal truncated values"
    (List.for_all (truncations Umarshal.int) [0; 1; -300; 70_000; max_int; min_int]
     && truncations Umarshal.float 1.5
     && truncations Umarshal.string "some text"
     && truncations Umarshal.bytearray (Bytearray.of_string "bytes")
     && truncations Umarshal.int32bigarray
          Bigarray.(Array1.init int32 c_layout 3 Int32.of_int)
     && truncations Umarshal.(list int) [1; 1000; 100_000]);
  let at_offset =
    let s = Umarshal.to_string Umarshal.string "second" in
    Umarshal.from_string Umarshal.string (Umarshal.to_string Umarshal.int 7 ^ s ^ "tail")
      (Umarshal.header_size + 2) in
  check "umarshal value inside a buffer" (at_offset = "second");
  check "umarshal long strings"
    (List.for_all (fun n -> let x = String.init n (fun i -> Char.chr (i * 7 land 255)) in
        Umarshal.from_string Umarshal.string (Umarshal.to_string Umarshal.string x) 0 = x
        && Bytearray.to_string (Umarshal.unmarshal_from_bytearray Umarshal.bytearray
             (Umarshal.marshal_to_bytearray Umarshal.bytearray (Bytearray.of_string x)) 0) = x)
      [0; 65_535; 65_536; 65_537; 200_000]);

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

let utf8_of_cp cp =
  if cp < 0x80 then
    String.make 1 (Char.chr cp)
  else if cp < 0x800 then
    let b = Bytes.create 2 in
    Bytes.set b 0 (Char.chr ((cp lsr 6) lor 0xC0));
    Bytes.set b 1 (Char.chr ((cp land 0x3F) lor 0x80));
    Bytes.unsafe_to_string b
  else if cp < 0x10000 then
    let b = Bytes.create 3 in
    Bytes.set b 0 (Char.chr ((cp lsr 12) lor 0xE0));
    Bytes.set b 1 (Char.chr (((cp lsr 6) land 0x3F) lor 0x80));
    Bytes.set b 2 (Char.chr ((cp land 0x3F) lor 0x80));
    Bytes.unsafe_to_string b
  else
    let b = Bytes.create 4 in
    Bytes.set b 0 (Char.chr ((cp lsr 18) lor 0xF0));
    Bytes.set b 1 (Char.chr (((cp lsr 12) land 0x3F) lor 0x80));
    Bytes.set b 2 (Char.chr (((cp lsr 6) land 0x3F) lor 0x80));
    Bytes.set b 3 (Char.chr ((cp land 0x3F) lor 0x80));
    Bytes.unsafe_to_string b

let utf8_of_cps cps = String.concat "" (List.map utf8_of_cp cps)

let test_unicode_and_case () =
  check_eq ~pp:(fun s -> s) "unicode_version is 16.0.0" "16.0.0" Unicode.unicode_version;

  (* UTF-8 validation & UTF-16LE round-trips across 1, 2, 3, and 4 byte characters,
     including emoji ZWJ sequences and regional indicator flags *)
  let samples = [
    "hello.txt";
    "caf\xc3\xa9";                 (* 2-byte é NFC *)
    "cafe\xcc\x81";                (* e + combining acute NFD *)
    "\xe4\xb8\xad\xe6\x96\x87";    (* 3-byte CJK 中文 *)
    "\xf0\x9f\x98\x80";            (* 4-byte emoji 😀 *)
    "a\xc3\xa9\xe2\x82\xac\xf0\x9f\x9a\x80"; (* mixed 1/2/3/4 bytes *)
    utf8_of_cps [0x1F468; 0x200D; 0x1F469; 0x200D; 0x1F467; 0x200D; 0x1F466]; (* 👨‍👩‍👧‍👦 *)
    utf8_of_cps [0x1F1FA; 0x1F1F8]; (* 🇺🇸 *)
  ] in
  List.iter (fun s ->
    check ("utf8 valid: " ^ String.escaped s) (Unicode.check_utf_8 s);
    let u16 = Unicode.to_utf_16 s in
    let back = Unicode.from_utf_16 u16 in
    check ("utf16 roundtrip: " ^ String.escaped s) (back = s);
    let comp = Unicode.compose (Unicode.decompose s) in
    check ("compose(decompose) valid utf8: " ^ String.escaped s) (Unicode.check_utf_8 comp);
    check ("compose idempotent: " ^ String.escaped s) (Unicode.compose comp = comp);
    let decomp = Unicode.decompose s in
    check ("decompose idempotent: " ^ String.escaped s) (Unicode.decompose decomp = decomp);
    let norm = Unicode.normalize s in
    check ("normalize idempotent: " ^ String.escaped s) (Unicode.normalize norm = norm)
  ) samples;

  (* Strict UTF-8 rejection: NUL, overlong, surrogates, > U+10FFFF, FFFE/FFFF, truncated *)
  List.iter (fun (label, bad) ->
    check ("invalid utf8 rejected: " ^ label) (not (Unicode.check_utf_8 bad))
  ) [
    ("FF FE", "\xff\xfe");
    ("NUL", "a\x00b");
    ("overlong 2-byte", "\xc0\x80");
    ("overlong 3-byte", "\xe0\x80\xaf");
    ("UTF-8 surrogate U+D800", "\xed\xa0\x80");
    ("UTF-8 surrogate U+DFFF", "\xed\xbf\xbf");
    ("above U+10FFFF", "\xf4\x90\x80\x80");
    ("nonchar U+FFFE", "\xef\xbf\xbe");
    ("nonchar U+FFFF", "\xef\xbf\xbf");
    ("truncated 4-byte", "\xf0\x9f\x98");
  ];

  (* NFC vs NFD equivalence & UAX #15 canonical reordering (BMP) *)
  let nfc = "caf\xc3\xa9" in
  let nfd = "cafe\xcc\x81" in
  check "unicode case_sensitive_compare NFC == NFD"
    (Unicode.case_sensitive_compare nfc nfd = 0);
  check "unicode case_insensitive_compare CAFÉ == cafe+combining"
    (Unicode.case_insensitive_compare "CAF\xc3\x89" nfd = 0);
  check "unicode compose NFD -> NFC"
    (Unicode.compose nfd = nfc);

  (* Vietnamese double diacritics: unordered combining marks must reorder and compose *)
  let viet_nfc = utf8_of_cps [0x1EC7] in (* ệ *)
  let viet_nfd_ordered = utf8_of_cps [0x65; 0x0323; 0x0302] in
  let viet_nfd_unordered = utf8_of_cps [0x65; 0x0302; 0x0323] in
  check "vietnamese unordered combining marks == NFC (cs)"
    (Unicode.case_sensitive_compare viet_nfc viet_nfd_unordered = 0);
  check "vietnamese compose unordered -> NFC"
    (Unicode.compose viet_nfd_unordered = viet_nfc);
  check "vietnamese decompose -> canonical order"
    (Unicode.decompose viet_nfc = viet_nfd_ordered);

  (* Hangul algorithmic NFD/NFC round-trip (한글) *)
  let hangul_nfc = utf8_of_cps [0xD55C; 0xAE00] in
  let hangul_nfd = utf8_of_cps [0x1112; 0x1161; 0x11AB; 0x1100; 0x1173; 0x11AF] in
  check "hangul decompose" (Unicode.decompose hangul_nfc = hangul_nfd);
  check "hangul compose" (Unicode.compose hangul_nfd = hangul_nfc);
  check "hangul cs compare" (Unicode.case_sensitive_compare hangul_nfc hangul_nfd = 0);

  (* UAX #15 non-blocked starter composition, blocked composition, leading combiner, singletons *)
  let non_blocked = utf8_of_cps [0x65; 0x031D; 0x0301] in (* e + ccc220 + acute(230) -> é + ccc220 *)
  check "UAX#15 non-blocked composition composes across lower CCC"
    (Unicode.compose non_blocked = utf8_of_cps [0xE9; 0x031D]);
  let blocked = utf8_of_cps [0x65; 0x030D; 0x0301] in (* e + ccc230 + acute(230): blocked *)
  check "UAX#15 blocked composition does not cross equal CCC"
    (Unicode.compose blocked = blocked);
  let leading_comb = utf8_of_cps [0x0301; 0x65; 0x0301] in
  check "UAX#15 leading combining mark does not abort composition"
    (Unicode.compose leading_comb = utf8_of_cps [0x0301; 0xE9]);
  check "UAX#15 singleton U+212B Angstrom -> U+00C5"
    (Unicode.compose (utf8_of_cp 0x212B) = utf8_of_cp 0x00C5);
  check "UAX#15 singleton U+2126 Ohm -> U+03A9"
    (Unicode.compose (utf8_of_cp 0x2126) = utf8_of_cp 0x03A9);

  (* Non-BMP canonical combining class reordering (U+101FD ccc=220, U+1D16D ccc=226) *)
  let nonbmp_ord = utf8_of_cps [0x61; 0x101FD; 0x1D16D] in
  let nonbmp_rev = utf8_of_cps [0x61; 0x1D16D; 0x101FD] in
  check "non-BMP combining marks canonical reordering (cs)"
    (Unicode.case_sensitive_compare nonbmp_ord nonbmp_rev = 0);
  check "non-BMP combining marks canonical reordering (ci)"
    (Unicode.case_insensitive_compare nonbmp_ord nonbmp_rev = 0);
  check "non-BMP decompose produces canonical CCC order"
    (Unicode.decompose nonbmp_rev = nonbmp_ord);

  (* Non-BMP canonical decomposition (Musical Symbol Eighth Note U+1D160, comp-excluded) *)
  let note_comp = utf8_of_cp 0x1D160 in
  let note_nfd = utf8_of_cps [0x1D158; 0x1D165; 0x1D16E] in
  check "non-BMP musical symbol U+1D160 NFD" (Unicode.decompose note_comp = note_nfd);
  check "non-BMP musical symbol U+1D160 comp exclusion in NFC" (Unicode.compose note_comp = note_nfd);

  (* Non-BMP primary canonical composition (Kaithi, Chakma, Unicode 16.0 Todhri & Tulu-Tigalari) *)
  List.iter (fun (label, a, b, res) ->
    let pair = utf8_of_cps [a; b] in
    let comp = utf8_of_cp res in
    check ("non-BMP NFC compose " ^ label) (Unicode.compose pair = comp);
    check ("non-BMP NFD decompose " ^ label) (Unicode.decompose comp = pair);
    check ("non-BMP cs compare " ^ label) (Unicode.case_sensitive_compare pair comp = 0)
  ) [
    ("Kaithi U+1109A", 0x11099, 0x110BA, 0x1109A);
    ("Chakma U+1112E", 0x11131, 0x11127, 0x1112E);
    ("Todhri U+105C9 (Unicode 16.0)", 0x105D2, 0x0307, 0x105C9);
    ("Tulu-Tigalari U+11383 (Unicode 16.0)", 0x11382, 0x113C9, 0x11383);
  ];

  (* Modern BMP & non-BMP 1-to-1 Simple Case Folding (Unicode 7.0 - 16.0) *)
  List.iter (fun (label, upper_cp, lower_cp) ->
    let u = utf8_of_cp upper_cp in
    let l = utf8_of_cp lower_cp in
    check ("casefold " ^ label) (Unicode.case_insensitive_compare u l = 0);
    check ("case-sensitive distinct " ^ label) (Unicode.case_sensitive_compare u l <> 0)
  ) [
    ("Latin Sharp S U+1E9E/U+00DF", 0x1E9E, 0x00DF);
    ("Greek Sigma U+03A3/U+03C3", 0x03A3, 0x03C3);
    ("Greek Final Sigma U+03C2/U+03C3", 0x03C2, 0x03C3);
    ("Greek Polytonic U+1F88/U+1F80", 0x1F88, 0x1F80);
    ("Cherokee (Unicode 8.0)", 0x13A0, 0xAB70);
    ("Georgian Mtavruli (Unicode 11.0)", 0x1C90, 0x10D0);
    ("Deseret (non-BMP)", 0x10400, 0x10428);
    ("Warang Citi (non-BMP)", 0x118A0, 0x118C0);
    ("Osage (non-BMP)", 0x104B0, 0x104D8);
    ("Adlam (non-BMP)", 0x1E900, 0x1E922);
    ("Vithkuqi (non-BMP, Unicode 14.0)", 0x10570, 0x10597);
    ("Garay (non-BMP, Unicode 16.0)", 0x10D50, 0x10D70);
  ];
  (* 1-to-1 filename semantics: ß does NOT collide with "ss" (matching NTFS/APFS) *)
  check "1-to-1 casefold keeps sharp-s distinct from ss"
    (Unicode.case_insensitive_compare (utf8_of_cp 0x00DF) "ss" <> 0);
  check "1-to-1 casefold keeps Greek U+1F80 distinct from alpha+iota"
    (Unicode.case_insensitive_compare (utf8_of_cp 0x1F80) (utf8_of_cps [0x1F00; 0x03B9]) <> 0);

  (* Case mode invariant: compare a b = 0 => hash a = hash b across BMP & non-BMP *)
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
    (viet_nfc, viet_nfd_unordered);
    (hangul_nfc, hangul_nfd);
    (nonbmp_ord, nonbmp_rev);
    (utf8_of_cp 0x10D50, utf8_of_cp 0x10D70); (* Garay Unicode 16.0 *)
    (utf8_of_cp 0x1E900, utf8_of_cp 0x1E922); (* Adlam *)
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
(* 3. Re, Pred, NameMap, Name, and Path tests                                *)
(* ------------------------------------------------------------------------- *)

let test_rx_pred_path () =
  (* Re POSIX & Glob semantics *)
  let r_bol = Re.compile (Re.Posix.re ~opts:[`Newline; `NoSub] "^abc") in
  check "re ^abc matches abc" (Re.execp r_bol "abc");
  check "re ^abc does not match substring xabc" (not (Re.execp r_bol "xabc"));
  check "re ^abc matches substring after newline" (Re.execp r_bol "x\nabc");

  let g =
    Re.compile
      (Re.Glob.glob ~anchored:true ~pathname:true ~period:true
         ~expand_braces:true ~double_asterisk:false "*.{ml,mli}")
  in
  check "re globx matches foo.ml" (Re.execp g "foo.ml");
  check "re globx matches foo.mli" (Re.execp g "foo.mli");
  check "re globx rejects foo.c" (not (Re.execp g "foo.c"));
  check "re globx rejects leading dot .foo.ml" (not (Re.execp g ".foo.ml"));

  (* Pred patterns backed by ocaml-re *)
  Case.init false true;
  let pred = Pred.create "unit_test_pred" ~category:(`Internal `Other) "" in
  (* Trailing unescaped backslash must raise Prefs.IllegalValue, not Invalid_argument *)
  check_raises "pred Name trailing backslash raises IllegalValue"
    (function Prefs.IllegalValue _ -> true | _ -> false)
    (fun () -> Pred.intern pred ["Name trailing\\"]; ignore (Pred.test pred "x"));
  check_raises "pred Path leading slash raises IllegalValue"
    (function Prefs.IllegalValue _ -> true | _ -> false)
    (fun () -> Pred.intern pred ["Path /abs"]; ignore (Pred.test pred "x"));
  check_raises "pred bad Regex raises IllegalValue"
    (function Prefs.IllegalValue _ -> true | _ -> false)
    (fun () -> Pred.intern pred ["Regex [unclosed"]; ignore (Pred.test pred "x"));

  Pred.intern pred [
    "Name *.{ml,mli} -> ocaml";
    "Path sub/*.txt";
    "BelowPath build";
    "Regex ^exact[0-9]+$ -> num";
  ];
  check "pred Name matches root file" (Pred.test pred "foo.ml");
  check "pred Name matches nested file" (Pred.test pred "a/b/bar.mli");
  check "pred Name rejects dotfile" (not (Pred.test pred ".hidden.ml"));
  check "pred Name rejects nested dotfile" (not (Pred.test pred "a/.hidden.ml"));
  check "pred Path matches sub/a.txt" (Pred.test pred "sub/a.txt");
  check "pred Path rejects deeper sub/x/a.txt" (not (Pred.test pred "sub/x/a.txt"));
  check "pred BelowPath matches dir itself" (Pred.test pred "build");
  check "pred BelowPath matches descendant" (Pred.test pred "build/x/y.o");
  check "pred BelowPath rejects sibling prefix" (not (Pred.test pred "builder/x"));
  check "pred Regex matches exact123" (Pred.test pred "exact123");
  check "pred Regex rejects partial xexact123" (not (Pred.test pred "xexact123"));
  check_eq ~pp:(fun s -> s) "pred assoc ocaml" "ocaml" (Pred.assoc pred "src/a.ml");
  check_eq ~pp:(fun s -> s) "pred assoc num" "num" (Pred.assoc pred "exact7");

  (* Case-insensitive Pred matching *)
  Case.init true true;
  check "pred case-insensitive Name matches FOO.ML" (Pred.test pred "FOO.ML");
  check "pred case-insensitive BelowPath matches BUILD/Out" (Pred.test pred "BUILD/Out");
  Case.init false true;

  (* Update.NameMap (stdlib Map.Make + findi/mapii/validate/Umarshal) *)
  Case.init true true;
  let nm_foo = Name.fromString "Foo" in
  let nm_bar = Name.fromString "Bar" in
  let nm_foo_lo = Name.fromString "foo" in
  let nm_baz = Name.fromString "baz" in
  let m = Update.NameMap.(empty |> add nm_bar 1 |> add nm_foo 2) in
  let (stored_k, stored_v) = Update.NameMap.findi nm_foo_lo m in
  check_eq ~pp:(fun s -> s) "NameMap.findi preserves stored key" "Foo" (Name.toString stored_k);
  check_eq ~pp:string_of_int "NameMap.findi value" 2 stored_v;
  check_raises "NameMap.findi missing raises Not_found"
    (function Not_found -> true | _ -> false)
    (fun () -> Update.NameMap.findi nm_baz m);
  let m2 =
    Update.NameMap.mapii
      (fun k v ->
         if Name.compare k nm_foo = 0 then (nm_foo_lo, v * 10) else (k, v))
      m
  in
  let (k2, v2) = Update.NameMap.findi nm_foo m2 in
  check_eq ~pp:(fun s -> s) "NameMap.mapii updates equivalent key" "foo" (Name.toString k2);
  check_eq ~pp:string_of_int "NameMap.mapii value" 20 v2;
  check_raises "NameMap.mapii rejects non-equivalent key"
    (function Invalid_argument _ -> true | _ -> false)
    (fun () -> Update.NameMap.mapii (fun _ v -> (nm_baz, v)) m);
  check "NameMap.validate Ok" (Update.NameMap.validate m = `Ok);
  let enc = Umarshal.to_string (Update.NameMap.m Umarshal.int) m in
  let dec = Umarshal.from_string (Update.NameMap.m Umarshal.int) enc 0 in
  check "NameMap Umarshal round-trip" (Update.NameMap.equal Int.equal m dec);

  (* NameMap.validate catches duplicates when switching from case-sensitive to case-insensitive *)
  Case.init false true;
  let m_cs = Update.NameMap.(empty |> add (Name.fromString "Foo") 1 |> add (Name.fromString "foo") 2) in
  check "NameMap.validate Ok in CS mode" (Update.NameMap.validate m_cs = `Ok);
  Case.init true true;
  (match Update.NameMap.validate m_cs with
   | `Duplicate _ -> check "NameMap.validate detects duplicate in CI mode" true
   | _ -> check "NameMap.validate detects duplicate in CI mode" false);
  Case.init false true;

  (* Name.badFile (Windows reserved names & illegal characters) *)
  check "Name.badFile rejects CON" (Name.badFile (Name.fromString "CON"));
  check "Name.badFile rejects con.txt" (Name.badFile (Name.fromString "con.txt"));
  check "Name.badFile rejects com1" (Name.badFile (Name.fromString "com1"));
  check "Name.badFile rejects colon" (Name.badFile (Name.fromString "a:b"));
  check "Name.badFile rejects trailing space" (Name.badFile (Name.fromString "foo "));
  check "Name.badFile rejects trailing dot" (Name.badFile (Name.fromString "foo."));
  check "Name.badFile rejects control char" (Name.badFile (Name.fromString "a\nb"));
  check "Name.badFile accepts normal file" (not (Name.badFile (Name.fromString "console.log")));
  (* Never probe device names with filesystem calls. *)
  List.iter (fun s ->
      check (Printf.sprintf "Windows rejects %S" s) (Name.badFile (Name.fromString s)))
    ["NuL.tar.gz"; "AUX .bak"; "prn  .txt"; "CoM9..log"; "LPT1.bin";
     "conin$"; "ConOut$.txt"; "a\\b"; "a|b"; "a\000b"; "a\031b";
     "a<b"; "a>b"; "a\"b"; "a?b"; "a*b"; "a. "; "a ."];
  List.iter (fun digit ->
      List.iter (fun prefix ->
          let s = prefix ^ digit ^ ".txt" in
          check ("Windows rejects " ^ s) (Name.badFile (Name.fromString s)))
        ["com"; "Lpt"])
    ["¹"; "²"; "³"];
  List.iter (fun s ->
      check ("Windows accepts " ^ s) (not (Name.badFile (Name.fromString s))))
    [".CON"; "auxiliary.txt"; "nulled"; "prn1"; "COM0"; "COM10"; "LPT⁴";
     "lpt1a"; "com¹a"; "conin"; "some .file"; "safe.nul"; "file².txt"];

  (* Path basics *)
  let p = Path.fromString "a/b/c.txt" in
  check_eq ~pp:(fun s -> s) "Path.toString" "a/b/c.txt" (Path.toString p);
  check_eq ~pp:string_of_int "Path.toNames len" 3 (List.length (Path.toNames p))

(* ------------------------------------------------------------------------- *)
(* 4. Clroot SSH injection & URI parsing tests                               *)
(* ------------------------------------------------------------------------- *)

let test_drive_labels () =
  let drives = ['D', "Storage", 123l; 'F', "Média USB", 456l] in
  let resolve = Drive_label.resolve (lazy drives) in
  let fatal = function Util.Fatal _ -> true | _ -> false in
  let drive, path = Option.get (resolve {|[Storage]\:\test|}) in
  check "drive label with escaped colon" (path = {|D:\test|});
  check "drive label normal colon" (resolve {|[Storage]:\test|} = Some (drive, path));
  check "Unicode drive label, spaces, case and slash"
    (snd (Option.get (resolve "[MÉDIA USB]:/photos")) = "F:/photos");
  check "whole drive" (snd (Option.get (resolve {|[Storage]:\|})) = {|D:\|});
  List.iter (fun p ->
    check ("no lookup for " ^ p) (Drive_label.resolve (lazy (assert false)) p = None))
    [{|C:\test|}; {|\\server\share|}; {|[files]\test|}; "sub/[Storage]:/test"];
  List.iter (fun p -> check_raises ("invalid label root " ^ p) fatal (fun () -> resolve p))
    [{|[]:\test|}; "[ ]:/"; "[Storage]:"; "[Storage]:relative"; "[missing]:/test"];
  let duplicate = ('X', "STORAGE", 789l) :: drives in
  check_raises "ambiguous drive label" fatal (fun () -> Drive_label.find duplicate "storage");
  let moved = ['G', "Storage", 123l] in
  let reopened = Drive_label.find moved "STORAGE" in
  check "same label archive after remount"
    (Drive_label.archive_path drive "D:/test" = Drive_label.archive_path reopened "G:/test");
  Drive_label.check drives drive;
  List.iter (fun (name, changed) ->
    check_raises ("review rejects " ^ name) fatal (fun () -> Drive_label.check changed drive))
    ["changed letter", moved; "duplicate label", duplicate; "missing drive", [];
     "changed serial", ['D', "Storage", 789l]]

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

external copy_chunk : Unix.file_descr -> Unix.file_descr -> Blake3.state -> int -> int
  = "unison_copy_and_hash_chunk"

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
    let file = Fspath.canonize (Some f) in
    let range offset len =
      Fingerprint.subfile file (Int64.of_int offset) (Uutil.Filesize.ofInt len)
      |> Fingerprint.to_raw_bytes
    in
    let check_range label offset len =
      check label
        (try range offset len = Blake3.substring big offset len
         with Util.Transient _ -> false)
    in
    check_range "subfile digest at start" 0 65537;
    check_range "subfile digest after nonzero seek" 1025 65537;
    check_range "subfile digest ending at EOF" 4097 (String.length big - 4097);
    check_raises "subfile digest rejects truncated input"
      (function Util.Transient _ -> true | _ -> false)
      (fun () -> range 4097 (String.length big - 4096));
    let fd = Unix.openfile f [Unix.O_RDONLY] 0 in
    Fun.protect ~finally:(fun () -> Unix.close fd) (fun () ->
      check "BLAKE3 fd exact prefix"
        (Blake3.fd fd 1025L = Blake3.string (make_pattern 1025));
      check "BLAKE3 fd continues from current offset to EOF"
        (Blake3.fd fd (-1L) = Blake3.substring big 1025 (String.length big - 1025));
      check "BLAKE3 fd short bounded input raises End_of_file"
        (match Blake3.fd fd 1L with
         | exception End_of_file -> true
         | _ -> false));
    let fd2 = Unix.openfile f [Unix.O_RDONLY] 0 in
    Fun.protect ~finally:(fun () -> Unix.close fd2) (fun () ->
      let st2 = Blake3.create () in
      let rec feed total =
        let n = Blake3.update_fd st2 fd2 16384L in
        if n = 16384L then feed (Int64.add total n)
        else Int64.add total n
      in
      let read_total = feed 0L in
      check "BLAKE3 update_fd reads full length"
        (read_total = Int64.of_int (String.length big));
      check "BLAKE3 update_fd at EOF returns 0"
        (Blake3.update_fd st2 fd2 16384L = 0L);
      check "BLAKE3 update_fd chunked digest matches 102400-byte vector"
        (Blake3.to_hex (Blake3.finalize st2) = big_expected));
    if Sys.win32 then begin
      (* Close the peer even if the watchdog regresses. A failed test
         should never leave the suite blocked on a synchronous pipe. *)
      let blocked ~writing test =
        let r, w = Unix.pipe () in
        let fd, peer = if writing then w, r else r, w in
        let done_ = Atomic.make false in
        let rescue = Thread.create (fun () ->
            let rec wait n =
              if n > 0 && not (Atomic.get done_) then (Thread.delay 0.025; wait (n-1))
            in
            wait 160;
            Unix.close peer) () in
        Fun.protect ~finally:(fun () ->
            Atomic.set done_ true;
            Thread.join rescue;
            Unix.close fd)
          (fun () -> test fd)
      in
      Fun.protect
        ~finally:(fun () -> Blake3.set_io_timeout_ms 30000)
        (fun () ->
          Blake3.set_io_timeout_ms 250;
          List.iter (fun (name, read) ->
            blocked ~writing:false (fun fd ->
              check_raises ("Windows stalled " ^ name ^ " raises Io_timeout")
                (function Blake3.Io_timeout -> true | _ -> false)
                (fun () -> read fd)))
            ["serial read", (fun fd -> ignore (Blake3.update_fd (Blake3.create ()) fd 65536L));
             "worker read", (fun fd -> ignore (Blake3.fd fd (-1L)))];
          List.iter (fun writing ->
            blocked ~writing (fun pipe ->
              let src = Unix.openfile f [Unix.O_RDONLY] 0 in
              Fun.protect ~finally:(fun () -> Unix.close src) (fun () ->
                let input, output = if writing then src, pipe else pipe, src in
                check_raises ("Windows copy stalls stop sync on " ^
                              (if writing then "write" else "read"))
                  (function Unix.Unix_error (err, _, _) -> Util.fatalStorageError err | _ -> false)
                  (fun () -> copy_chunk input output (Blake3.create ()) (String.length big)))))
            [false; true])
    end;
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
    Lwt_main.run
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
    check "release keeps a stable advisory lock path" (Sys.file_exists lk);
    check "Lock re-acquire succeeds" (Lock.acquire lk);
    Lock.release lk;

    (* Each contender keeps its locks until both attempts finish. *)
    let start = Atomic.make false in
    let contend suffix =
      let own = lk ^ suffix in
      while not (Atomic.get start) do Domain.cpu_relax () done;
      let shared = Lock.acquire lk in
      let separate = Lock.acquire own in
      shared, separate
    in
    let peer = Domain.spawn (fun () -> contend ".peer") in
    Atomic.set start true;
    let first, local = contend ".local" in
    let second, remote = Domain.join peer in
    check "one domain acquires the shared archive" (first <> second && Lock.is_held_by_self lk);
    check "both domains can lock independent archives"
      (local && remote && Lock.is_held_by_self (lk ^ ".local") && Lock.is_held_by_self (lk ^ ".peer"));
    List.iter Lock.release [lk; lk ^ ".local"; lk ^ ".peer"];
    check "contended lock can be acquired again" (Lock.acquire lk);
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
    let known name = not (Fpcache.canPrefetch (Path.fromString name)) in
    let reopen () = Fpcache.init true false cache in
    let save name =
      Fpcache.save (Path.fromString name)
        (Props.dummy, fp_dummy, Fileinfo.NoStamp, Osx.ressDummy) in
    reopen ();
    check "Fpcache is read at the first lookup" (known "x" && not (known "y"));
    Fpcache.finish ();
    check "Fpcache forgets its entries after finish" (not (known "x"));
    reopen ();
    Fpcache.finish ();
    check "Fpcache left unread is not read after finish" (not (known "x"));
    reopen ();
    check "Fpcache survives a scan without lookups or changes" (known "x");
    save "y";
    check "Fpcache keeps the loaded entries while writing" (known "x");
    Fpcache.finish ();
    reopen ();
    save "z";
    check "Fpcache can be read after a save" (known "y" && not (known "x"));
    Fpcache.finish ();
    let data = In_channel.with_open_bin cache In_channel.input_all in
    let damaged = Bytes.of_string data in
    let last = Bytes.length damaged - 1 in
    Bytes.set damaged last (Char.chr (Char.code data.[last] lxor 1));
    Out_channel.with_open_bin cache (fun oc -> output_bytes oc damaged);
    reopen ();
    check "Damaged Fpcache is ignored" (not (known "z"));
    Fpcache.finish ();
    Sys.remove cache;
    reopen ();
    check "Missing Fpcache is ignored" (not (known "z"));
    Fpcache.finish ()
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
  List.iter (fun n ->
      check ("Json encodes " ^ Int64.to_string n)
        (Json.to_string (Json.Int n) = Int64.to_string n))
    [ 0L; 9L; 10L; -1L; -10L; Int64.max_int; Int64.min_int;
      Int64.of_int max_int; Int64.of_int min_int; Int64.succ (Int64.of_int max_int) ];
  let item i s = Json.Object [ ("i", Json.int i); ("s", Json.String s) ] in
  List.iter (fun names ->
      check "Json encodes an array piece by piece"
        (Json.to_string (Json.Object [ ("a", Json.encoded_array item names) ])
         = Json.to_string (Json.Object [ ("a", Json.Array (List.mapi item (Array.to_list names))) ])))
    [ [||]; [| "x" |]; [| "x"; "\"q\"\n"; "" |] ];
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
  List.iter (fun (value, text) ->
      check ("Json encodes " ^ text) (Json.to_string (Json.Float value) = text))
    [ 1700000000., "1700000000.0"; -3., "-3.0"; 0., "0.0"; -0., "-0.0"; 1e15, "1000000000000000.0";
      0.5, "0.5" ];
  List.iter (fun x -> roundtrip (string_of_float x) (Json.Float x))
    [ 1700000000.1234567; 999999999999999.; 1e300; -1.5e-7 ];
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

(* ------------------------------------------------------------------------- *)
(* 9. Explicit Context.t, Prefs.Config.t & OCaml 5 multicore Domain tests    *)
(* ------------------------------------------------------------------------- *)

let test_session_callbacks () =
  let a = Context.create () and b = Context.create () in
  let seen = ref [] in
  let record value = seen := value :: !seen in
  let install label =
    Uutil.setProgressPrinter (fun _ _ _ -> record (label ^ "-progress"));
    Uutil.setUpdateStatusPrinter (Some (fun _ -> record (label ^ "-scan")))
  in
  let emit () =
    Uutil.showProgress (Uutil.File.ofLine 0) Uutil.Filesize.zero "test";
    Uutil.showUpdateStatus "file"
  in
  let display = !Trace.messageDisplayer and warn = !Util.warnPrinter in
  Fun.protect ~finally:(fun () ->
    Trace.messageDisplayer := display;
    Util.warnPrinter := warn) (fun () ->
    Trace.messageDisplayer := record;
    Util.warnPrinter := Some record;
    Context.with_context a (fun () ->
      install "a";
      Trace.status "first";
      (try Context.with_context b (fun () ->
         install "b";
         Trace.status "second";
         Trace.setMessageForwarder (fun _ -> record "b-message");
         Util.setWarningForwarder (fun _ -> record "b-warning");
         emit ();
         raise Exit)
       with Exit -> ());
      seen := [];
      emit ();
      check "callbacks restored after nested session exception"
        (!seen = ["a-scan"; "a-progress"]);
      seen := [];
      (try
         Uutil.withUpdateStatusPrinter None (fun () ->
           Uutil.withProgressPrinter (fun _ _ _ -> raise Exit) emit)
       with Exit -> ());
      emit ();
      check "failed operation restores previous callbacks"
        (!seen = ["a-scan"; "a-progress"]);
      Trace.statusMinor "detail";
      check "status detail uses its own session heading" (List.hd !seen = "first detail");
      Util.warn "local";
      check "another session cannot intercept warnings" (List.hd !seen = "local"));
    Context.reset a;
    seen := [];
    Context.with_context a (fun () ->
      Uutil.showProgress (Uutil.File.ofLine 0) Uutil.Filesize.zero "test";
      check "reset drops progress callbacks" (!seen = []);
      Uutil.showUpdateStatus "file";
      check "reset clears status heading and scan callback" (!seen = [" file"]));
    seen := [];
    Context.with_context b emit;
    check "other session keeps its callbacks" (!seen = ["b-scan"; "b-progress"]);
    let report () = Trace.message "message"; Util.warn "warning" in
    seen := [];
    Context.with_context b report;
    check "peer receives its own messages and warnings" (!seen = ["b-warning"; "b-message"]);
    Context.reset b;
    seen := [];
    Context.with_context b report;
    check "reset drops peer forwarders" (!seen = ["warning"; "message"]))

let test_paired_reads () =
  let open Paired_read in
  check "different physical disks permit concurrent reads"
    (independent (Some 0) (Some 3));
  check "shared and unidentified disks keep the roots sequential"
    (List.for_all (fun (a,b) -> not (independent a b))
       [Some 1, Some 1; None, Some 0; Some 2, None; None, None; Some (-1), Some 1]);
  let main = Domain.self () in
  let entered = Atomic.make 0 and completed = ref 0 in
  let scope _ =
    let cache = Fpcache.State.create () in
    fun f -> Fpcache.State.with_state cache f
  in
  let scan name =
    let cache = Fpcache.State.current () in
    let verify () =
      if Domain.self () <> main || Fpcache.State.current () != cache then
        failwith "wrong resume context"
    in
    let progress () = verify (); incr completed in
    let s = read ~progress (fun checkpoint ->
        Atomic.incr entered;
        let rec wait n =
          if Atomic.get entered = 2 then ()
          else if n = 0 then failwith "readers did not overlap"
          else (Thread.delay 0.001; wait (n-1))
        in
        wait 2000;
        checkpoint ();
        name)
    in
    verify ();
    s ^ read ~progress (fun _ -> name)
  in
  let before = Fpcache.State.current () in
  let result = run ~scope scan "a" "b" in
  check "overlap preserves progress, root order and state"
    (result = ("aa", "bb") && !completed = 2 && Fpcache.State.current () == before);
  let finished = ref 0 in
  let interrupted _ =
    Fun.protect ~finally:(fun () -> incr finished) (fun () ->
        read ~progress:(fun () -> raise Exit) (fun checkpoint ->
            checkpoint (); "unused"))
  in
  check_raises "cancelling a paired scan propagates the original exception"
    (function Exit -> true | _ -> false)
    (fun () -> run ~scope interrupted 0 1);
  check "cancellation unwinds both traversals and restores serial reads"
    (!finished = 2 && read ~progress:ignore (fun _ -> "serial") = "serial");
  with_temp_dir "unison_paired" (fun dir ->
    let root = Fspath.canonize (Some dir) in
    let contents = String.make 4_194_305 'x' in
    let file = Filename.concat dir "file" in
    Out_channel.with_open_bin file (fun oc -> output_string oc contents);
    let digest name =
      try Some (Fingerprint.file root (Path.fromString name))
      with Util.Transient _ -> None
    in
    let good, missing = run ~scope digest "file" "missing" in
    check "read errors reach only their own path"
      (good = Some (Fingerprint.of_blake3 (Blake3.string contents)) && missing = None);
    Unix.unlink file)

(* Checking a file through the handle that was hashed *)
let test_observed_hash () =
  with_temp_dir "unison_observed" (fun dir ->
    let root = Fspath.canonize (Some dir) in
    let file name = Filename.concat dir name in
    let old = 1700000000. in
    let write ?(time = old) name text =
      Out_channel.with_open_bin (file name) (fun oc -> output_string oc text);
      if time > 0. then Unix.utimes (file name) time time in
    let path = Path.fromString "a" in
    let info ?(path = path) () = Fileinfo.get true root path in
    let length i = Uutil.Filesize.toInt64 (Props.length i.Fileinfo.desc) in
    let read i = Fingerprint.observed_file ~length:(length i) root path in
    let safe i (fp, observed) =
      let i', full =
        Os.safeFingerprint ?observed root path i
          (Some (Os.fullfingerprint_of_data fp root path `FILE)) in
      (i', full) in
    let current () = Os.fingerprint root path `FILE in
    let is_current label (i, fp) =
      let now = info () in
      check label
        (Os.fullfingerprintEqual fp (current ()) && length i = length now
         && i.Fileinfo.inode = now.Fileinfo.inode) in

    List.iter (fun (label, n) ->
      write "a" (String.init n (fun k -> Char.chr (k land 255)));
      let i = info () in
      let fp, _ = read i in
      check ("reading exactly " ^ label)
        (Fingerprint.equal fp (Fingerprint.file root path)))
      ["0 bytes", 0; "1 byte", 1; "64 KiB", 65536; "64 KiB + 1", 65537;
       "4 MiB", 4194304; "4 MiB + 1", 4194305; "8 MiB", 8388608];

    write "a" "before";
    let i = info () in
    let fp, observed = read i in
    check "only Windows observes the open file" ((observed <> None) = Sys.win32);
    Option.iter (fun (o : Fingerprint.observed) ->
      let st = System.lstat (file "a") in
      check "the open file reports the metadata of its path"
        ((o.stats.st_kind, o.stats.st_size, o.stats.st_ino, o.stats.st_perm,
          o.stats.st_mtime, o.stats.st_ctime)
         = (st.st_kind, st.st_size, st.st_ino, st.st_perm, st.st_mtime,
            st.st_ctime));
      (* A result that needs no second look works after the path is gone *)
      Unix.rename (file "a") (file "moved");
      let i', data, _ = Fileinfo.unchanged ~observed:o root path i in
      check "an unchanged open file needs no path lookup"
        (data && i'.Fileinfo.inode = i.Fileinfo.inode);
      let _, data, _ = Fileinfo.unchanged ~observed:{o with since = old +. 1.} root path i in
      check "a very recent change needs a path lookup" (not data);
      Unix.rename (file "moved") (file "a");
      write "b" "BEFORE";
      let b = info ~path:(Path.fromString "b") () in
      let swapped, _, _ = Fileinfo.unchanged ~observed:o root (Path.fromString "b") b in
      check "the metadata of another file is not used"
        (swapped.Fileinfo.inode = b.Fileinfo.inode)) observed;
    is_current "an unchanged file keeps its digest" (safe i (fp, observed));

    (* Changes between the listing and the read *)
    let i = info () in
    write "a" "before and more";
    is_current "a file that grew is hashed again" (safe i (read i));
    let i = info () in
    write "a" "short";
    is_current "a file that shrank is hashed again" (safe i (read i));
    let i = info () in
    write ~time:(old +. 10.) "a" "SHORT";
    is_current "a file with a new time is hashed again" (safe i (read i));
    let i = info () in
    write ~time:(old +. 10.) "new" "sHoRt";
    Sys.remove (file "a");
    Unix.rename (file "new") (file "a");
    is_current "a replaced file is described as it is now" (safe i (read i));
    write ~time:0. "a" "fresh";
    let i = info () in
    is_current "a file written just now is checked twice" (safe i (read i)))

let test_parallel_hash () =
  with_temp_dir "unison_hash_pool" (fun dir ->
    let root = Fspath.canonize (Some dir) in
    let path = Path.fromString "test.dat" in
    let write text =
      let name = Filename.concat dir "test.dat" in
      let oc = open_out_bin name in
      output_string oc text;
      close_out oc;
      Unix.utimes name 1700000000. 1700000000.
    in
    write "before";
    let info = Fileinfo.get true root path in
    let original = Fingerprint.file root path in
    Fingerprint.with_pool (fun pool ->
      let missing = Fingerprint.submit pool root (Path.fromString "missing") in
      let reads = Array.init 15 (fun _ -> Fingerprint.submit pool root path) in
      check_raises "worker read failure reaches the caller as a file error"
        (function Util.Transient s -> Util.findsubstring "missing" s <> None | _ -> false)
        (fun () -> fst (missing ()));
      let digests = Array.map (fun read -> fst (read ())) reads in
      check "workers return the serial digest after a read failure"
        (Array.for_all (Fingerprint.equal original) digests);
      let stale = Os.fullfingerprint_of_data digests.(0) root path info.typ in
      write "edited after the read";
      let _, fresh, _, _ = Fpcache.fingerprint ~newfile:true false root path info (Some stale) in
      check "post-read metadata change forces a new hash even with restored time"
        (not (Os.fullfingerprintEqual stale fresh) &&
         Os.fullfingerprintEqual fresh (Os.fingerprint root path `FILE)));
    check_raises "scan exception with outstanding reads survives pool cleanup"
      (function Exit -> true | _ -> false)
      (fun () -> Fingerprint.with_pool (fun pool ->
         let _pending = Array.init 16 (fun _ -> Fingerprint.submit pool root path) in
         raise Exit));
    Unix.unlink (Filename.concat dir "test.dat"));
  if Sys.win32 then begin
    (* Unknown storage must read as a hard disk, never as an error. *)
    let no_penalty p = System.windows_no_seek_penalty (System.extendedPath p) in
    check "seek penalty query treats a missing path as a hard disk"
      (not (no_penalty "Q:\\unison-missing\\folder") || Sys.file_exists "Q:\\");
    check "seek penalty query treats a network path as a hard disk"
      (not (no_penalty "\\\\localhost\\unison-missing-share\\folder"));
    check "seek penalty query answers for a local folder"
      (ignore (no_penalty (Sys.getcwd ())); true)
  end

let test_context_and_domains () =
  test_session_callbacks ();
  (* 9a. Single-domain isolation between two independent Context.t sessions *)
  with_temp_dir "unison_ctx_test" (fun dir ->
  let write_s p s = let oc = open_out_bin p in output_string oc s; close_out oc in
  write_s (Filename.concat dir "f1.txt") "context-1-data";
  write_s (Filename.concat dir "f2.txt") "context-2-data";
  let fsp = Fspath.canonize (Some dir) in
  let fp1 =
    let p = Path.fromString "f1.txt" in
    snd (Os.safeFingerprint fsp p (Fileinfo.get false fsp p) None)
  in
  let fp2 =
    let p = Path.fromString "f2.txt" in
    snd (Os.safeFingerprint fsp p (Fileinfo.get false fsp p) None)
  in
  let ctx1 = Context.create () in
  let ctx2 = Context.create () in
  let test_pred = Pred.create "ctx_isolation_pred" ~category:(`Internal `Other) "" in
  let temp_name () = Path.toString (Os.tempPath ~fresh:false fsp (Path.fromString "f1.txt")) in
  let default_name = Context.with_context ctx1 temp_name in
  let check_fresh label =
    check (label ^ " has no negotiated features")
      (Features.getEnabled () = [] && not (Moves.enabled ()));
    check (label ^ " has no xattrs")
      (Propsdata.Xattr.length () = 0 && Propsdata.Xattr.get `New = []);
    check (label ^ " has no ACLs")
      (Propsdata.ACL.get `All = [] && Propsdata.ACL.get `New = [] && Propsdata.ACL.get `Kept = []);
    check (label ^ " uses the default staging name") (temp_name () = default_name)
  in

  Context.with_context ctx1 (fun () ->
    Prefs.set Globals.batch true;
    Case.init false true;
    Features.setEnabled (Features.all ());
    Propsdata.Xattr.add "attr" "first";
    Propsdata.ACL.add "acl" "first";
    Propsdata.ACL.keep "acl";
    Os.includeInTempNames "first";
    Pred.intern test_pred ["Name *.ml"];
    Xferhint.insertEntry fsp (Path.fromString "a.ml") fp1;
    Abort.all ();
    check "ctx1 sees batch=true" (Prefs.read Globals.batch);
    check "ctx1 sees fp1 in xferhint" (Xferhint.lookup fp1 <> None);
    check "ctx1 sees Abort.isAll=true" (Abort.isAll ());
    check "ctx1 pred matches a.ml" (Pred.test test_pred "a.ml"));

  Context.with_context ctx2 (fun () ->
    check_fresh "ctx2";
    Features.resetEnabled ();
    Propsdata.Xattr.set ["attr", "second"];
    Propsdata.ACL.set ["acl", "second"];
    Propsdata.ACL.clear `Kept;
    Os.includeInTempNames "second";
    check "ctx2 isolated from ctx1 batch" (not (Prefs.read Globals.batch));
    check "ctx2 isolated from ctx1 xferhint" (Xferhint.lookup fp1 = None);
    check "ctx2 isolated from ctx1 abort" (not (Abort.isAll ()));
    check "ctx2 isolated from ctx1 pred" (not (Pred.test test_pred "a.ml"));
    Case.init true true;
    Pred.intern test_pred ["Name *.txt"];
    Xferhint.insertEntry fsp (Path.fromString "b.txt") fp2;
    check "ctx2 pred case-insensitive matches README.TXT" (Pred.test test_pred "README.TXT"));

  (* Outer context was restored cleanly even across exceptions *)
  check_raises "with_context propagates exception"
    (function Exit -> true | _ -> false)
    (fun () ->
       Context.with_context ctx1 (fun () -> raise Exit));
  check "outer context unaffected by ctx1 abort" (not (Abort.isAll ()));
  Context.with_context ctx1 (fun () ->
    check "ctx1 restores negotiated features"
      (Moves.enabled () && Features.changingArchiveFormat () <> [] && not (Features.enabled Features.dummy));
    check "ctx1 restores xattrs"
      (Propsdata.Xattr.find_opt "attr" = Some "first" && Propsdata.Xattr.get `New = ["attr", "first"]);
    check "ctx1 restores ACLs"
      (Propsdata.ACL.find "acl" = "first" && Propsdata.ACL.get `Kept = ["acl", "first"]);
    check "ctx1 restores its staging suffix" (Util.endswith (temp_name ()) ".first.unison.tmp"));
  Context.reset ctx1;
  Context.with_context ctx1 (fun () -> check_fresh "reset ctx1");
  Context.with_context ctx2 (fun () ->
    check "resetting ctx1 preserves ctx2"
      (Propsdata.Xattr.find_opt "attr" = Some "second" &&
       Propsdata.ACL.find "acl" = "second" && Util.endswith (temp_name ()) ".second.unison.tmp"));

  (* Resource trackers are defined once, then used by multiple pairs. *)
  let closed = ref [] in
  let close id = closed := id :: !closed in
  let tracked = Remote.resourceWithConnCleanup close close in
  let disconnect () = Remote.clientCloseRootConnection (Common.Local, fsp) in
  let region = Remote.lwtRegionWithConnCleanup 1 in
  let first = Context.with_context ctx1 region in
  Context.with_context ctx1 (fun () -> ignore (tracked.register 1));
  Context.with_context ctx2 (fun () ->
    let second = region () in
    check "each session owns a transfer region" (first != second);
    ignore (tracked.register 2);
    disconnect ();
    check "disconnect resets the active transfer region" (second != region ());
    check "disconnect closes only the active pair's resources" (!closed = [2]));
  Context.with_context ctx1 (fun () ->
    check "disconnect preserves another pair's transfer region" (first == region ());
    tracked.release 1;
    disconnect ();
    check "normal release prevents duplicate cleanup" (!closed = [1; 2]));
  Context.with_context ctx1 (fun () -> ignore (tracked.register 3));
  Context.reset ctx1;
  Context.reset ctx1;
  check "reset closes outstanding resources once" (!closed = [3; 1; 2]);

  (* 9b. True OCaml 5 multicore Domain isolation *)
  let d1 =
    Domain.spawn (fun () ->
      let ctx = Context.create () in
      Context.with_context ctx (fun () ->
        Case.init false true;
        Prefs.set Globals.batch true;
        Pred.intern test_pred ["Name *.ml"];
        Xferhint.insertEntry fsp (Path.fromString "d1.ml") fp1;
        Abort.all ();
        let ok = ref true in
        for _ = 1 to 2000 do
          if not (Prefs.read Globals.batch) then ok := false;
          if not (Pred.test test_pred "src/foo.ml") then ok := false;
          if Pred.test test_pred "src/FOO.ML" then ok := false;
          if Pred.test test_pred "src/foo.txt" then ok := false;
          if Xferhint.lookup fp1 = None || Xferhint.lookup fp2 <> None then ok := false;
          if not (Abort.isAll ()) then ok := false
        done;
        !ok))
  in
  let d2 =
    Domain.spawn (fun () ->
      let ctx = Context.create () in
      Context.with_context ctx (fun () ->
        Case.init true true;
        Prefs.set Globals.batch false;
        Pred.intern test_pred ["Name *.txt"];
        Xferhint.insertEntry fsp (Path.fromString "d2.txt") fp2;
        let ok = ref true in
        for _ = 1 to 2000 do
          if Prefs.read Globals.batch then ok := false;
          if not (Pred.test test_pred "NOTES.TXT") then ok := false;
          if Pred.test test_pred "src/foo.ml" then ok := false;
          if Xferhint.lookup fp2 = None || Xferhint.lookup fp1 <> None then ok := false;
          if Abort.isAll () then ok := false
        done;
        !ok))
  in
  check "Domain 1 isolated under concurrent multicore execution" (Domain.join d1);
  check "Domain 2 isolated under concurrent multicore execution" (Domain.join d2);

  (* 9c. Cross-Domain Atomic Abort propagation *)
  let shared_abort = Abort.State.create () in
  let started = Atomic.make false in
  let worker =
    Domain.spawn (fun () ->
      Abort.State.with_state shared_abort (fun () ->
        Atomic.set started true;
        while not (Abort.isAll ()) do Domain.cpu_relax () done;
        true))
  in
  while not (Atomic.get started) do Domain.cpu_relax () done;
  Abort.State.with_state shared_abort (fun () -> Abort.all ());
  check "Cross-Domain Abort.all observed via Atomic" (Domain.join worker))

(* ------------------------------------------------------------------------- *)
(* 10. Fs.set_times_perm: one-handle utimes + chmod + lstat                  *)
(* ------------------------------------------------------------------------- *)

let test_set_times_perm () =
  with_temp_dir "unison_setprops" (fun dir ->
    let fsp name = Fspath.canonize (Some (Filename.concat dir name)) in
    let touch name =
      let oc = open_out_bin (Filename.concat dir name) in
      output_string oc "data"; close_out oc in
    let same_stats (a : Unix.LargeFile.stats) (b : Unix.LargeFile.stats) =
      a.st_kind = b.st_kind && a.st_perm = b.st_perm && a.st_size = b.st_size
      && a.st_mtime = b.st_mtime && a.st_ino = b.st_ino in
    let t = 1600000000.75 in
    touch "fast"; touch "slow";
    let r = Fs.set_times_perm (fsp "fast") t t 0o644 in
    Unix.utimes (Filename.concat dir "slow") t t;
    Unix.chmod (Filename.concat dir "slow") 0o644;
    let slow = Fs.lstat (fsp "slow") and fast = Fs.lstat (fsp "fast") in
    check "set_times_perm sets the same mtime and perms as utimes + chmod"
      (fast.st_mtime = slow.st_mtime && fast.st_perm = slow.st_perm);
    if Sys.win32 then begin
      check "set_times_perm returns the file's lstat"
        (match r with Some st -> same_stats st fast | None -> false);
      let ro = Fs.set_times_perm (fsp "fast") Float.nan Float.nan 0o444 in
      let st = Fs.lstat (fsp "fast") in
      check "set_times_perm sets read-only, keeping mtime"
        (st.st_perm land 0o222 = 0 && st.st_mtime = fast.st_mtime
         && (match ro with Some s -> same_stats s st | None -> false));
      ignore (Fs.set_times_perm (fsp "fast") Float.nan Float.nan 0o644);
      check "set_times_perm clears read-only"
        ((Fs.lstat (fsp "fast")).st_perm land 0o200 <> 0);
      let neg = Fs.set_times_perm (fsp "fast") (-86400.) (-86400.) (-1) in
      check "set_times_perm handles pre-1970 times"
        ((Fs.lstat (fsp "fast")).st_mtime = -86400.
         && (match neg with Some s -> s.st_mtime = -86400. | None -> false));
      Unix.mkdir (Filename.concat dir "d") 0o755;
      check "set_times_perm changes directory permissions"
        (match Fs.set_times_perm (fsp "d") Float.nan Float.nan 0o755 with
         | Some st -> st.st_kind = Unix.S_DIR
         | None -> false);
      check "set_times_perm declines times on a directory"
        (Fs.set_times_perm (fsp "d") t t (-1) = None)
    end else
      check "set_times_perm falls back on this platform" (r = None))

(* ------------------------------------------------------------------------- *)
(* Directory listing: Windows reads names without 8.3 short names            *)
(* ------------------------------------------------------------------------- *)

let test_list_directory () =
  with_temp_dir "unison_listdir" (fun dir ->
    let fsp d = Fspath.canonize (Some d) in
    let listed d =
      List.sort compare (List.map Name.toString (Os.childrenOf (fsp d) Path.empty)) in
    (* OCaml's own readdir, which the Windows implementation replaced. *)
    let oracle d =
      let h = Unix.opendir d in
      let rec loop acc =
        match Unix.readdir h with
        | "." | ".." -> loop acc
        | n -> loop (n :: acc)
        | exception End_of_file -> Unix.closedir h; List.sort compare acc in
      loop [] in
    let create d n =
      let oc = Fs.open_out_gen [Open_wronly; Open_creat; Open_binary] 0o600
                 (Fspath.concat (fsp d) (Path.fromString n)) in
      close_out oc in
    let empty = Filename.concat dir "empty" in
    Unix.mkdir empty 0o700;
    check "list_directory: empty folder" (listed empty = []);
    let many = Filename.concat dir "many" in
    Unix.mkdir many 0o700;
    for i = 1 to 1000 do create many (Printf.sprintf "file-%04d-with-a-longer-name.dat" i) done;
    let names = listed many in
    check "list_directory: 1,000 names in several batches"
      (List.length names = 1000 && names = oracle many);
    let unicode = Filename.concat dir "unicode" in
    Unix.mkdir unicode 0o700;
    List.iter (create unicode)
      ["caf\xc3\xa9.txt"; "cafe\xcc\x81.txt"; "\xf0\x90\x90\x80 deseret"; ".hidden";
       "no extension"; "UPPER.TXT"; "a b.c.d"];
    Unix.mkdir (Filename.concat unicode "sub") 0o700;
    check "list_directory: Unicode names match Unix.readdir"
      (List.length (listed unicode) = 8 && listed unicode = oracle unicode);
    if Sys.win32 then begin
      (* The parent has to stay under 258 characters, also in a long TEMP.
         [canonize] makes it the current directory. *)
      let component = String.make 80 'd' in
      let long = List.fold_left Filename.concat dir [component; component; component] in
      let rec mkdirs d =
        if d <> dir then begin
          mkdirs (Filename.dirname d);
          if not (Sys.file_exists (System.extendedPath d)) then Fs.mkdir (fsp d) 0o700
        end in
      mkdirs long;
      check "list_directory: path is longer than MAX_PATH" (String.length long > 260);
      List.iter (create long) ["one"; "two"; "three"];
      check "list_directory: long path" (listed long = ["one"; "three"; "two"]);
      List.iter (fun n -> Fs.unlink (Fspath.concat (fsp long) (Path.fromString n)))
        ["one"; "two"; "three"];
      let rec rmdirs d = if d <> dir then (Fs.rmdir (fsp d); rmdirs (Filename.dirname d)) in
      rmdirs long;
      check_raises "list_directory: missing folder raises ENOENT from opendir"
        (function Unix.Unix_error (Unix.ENOENT, "opendir", _) -> true | _ -> false)
        (fun () -> System.opendir (Filename.concat dir "missing"));
      let h = System.opendir many in
      ignore (h.System.readdir ());
      h.System.closedir ();
      check_raises "list_directory: readdir after closedir ends"
        (function End_of_file -> true | _ -> false) h.System.readdir
    end)

let test_directory_stats () =
  if Sys.win32 then
  with_temp_dir "unison_dirstats" (fun dir ->
    let fsp d = Fspath.canonize (Some d) in
    let create d n contents =
      let oc = Fs.open_out_gen [Open_wronly; Open_creat; Open_binary] 0o600
                 (Fspath.concat (fsp d) (Path.fromString n)) in
      output_string oc contents;
      close_out oc in
    let listing d = Option.get (System.directory_stats d) in
    let same d =
      (* Everything Compare reads from lstat except the link count. *)
      List.for_all
        (fun (n, st) ->
           match st with
           | None -> false
           | Some (e : Unix.LargeFile.stats) ->
               let f = System.lstat (Filename.concat d n) in
               e.st_dev = f.st_dev && e.st_ino = f.st_ino && e.st_kind = f.st_kind
               && e.st_perm = f.st_perm && e.st_size = f.st_size
               && e.st_mtime = f.st_mtime && e.st_ctime = f.st_ctime
               && e.st_atime = f.st_atime)
        (listing d)
      && List.sort compare (List.map fst (listing d))
         = List.sort compare (List.map Name.toString (Os.childrenOf (fsp d) Path.empty)) in
    let empty = Filename.concat dir "empty" in
    Unix.mkdir empty 0o700;
    check "directory_stats: empty folder" (System.directory_stats empty = Some []);
    let many = Filename.concat dir "many" in
    Unix.mkdir many 0o700;
    for i = 1 to 1000 do
      create many (Printf.sprintf "file-%04d-with-a-longer-name.dat" i) (String.make i 'x')
    done;
    Unix.mkdir (Filename.concat many "sub") 0o700;
    create many "read-only" "r";
    Unix.chmod (Filename.concat many "read-only") 0o444;
    List.iter (fun n -> create many n "u")
      ["caf\xc3\xa9.txt"; "cafe\xcc\x81.txt"; "\xf0\x90\x90\x80 deseret"; ".hidden"];
    Unix.utimes (Filename.concat many "file-0001-with-a-longer-name.dat") 1e9 1e9;
    check "directory_stats: 1,006 entries match lstat"
      (same many && List.length (listing many) = 1006);
    let linked = Filename.concat dir "linked" in
    Unix.mkdir linked 0o700;
    create linked "target" "t";
    (match Unix.symlink "target" (Filename.concat linked "link") with
     | () ->
         check "directory_stats: a symbolic link needs lstat"
           (List.assoc_opt "link" (listing linked) = Some None)
     | exception Unix.Unix_error _ -> ());
    (match Unix.symlink ~to_dir:true "many" (Filename.concat dir "folder-link") with
     | () ->
         check "directory_stats: a followed directory link lists its target"
           (same (Filename.concat dir "folder-link")
            && List.length (listing (Filename.concat dir "folder-link")) = 1006)
     | exception Unix.Unix_error _ -> ());
    check "directory_stats: missing folder falls back"
      (System.directory_stats (Filename.concat dir "missing") = None);
    check "directory_stats: a file falls back"
      (System.directory_stats (Filename.concat many "read-only") = None);
    Unix.chmod (Filename.concat many "read-only") 0o666;
    let open_writer = Filename.concat dir "open" in
    Unix.mkdir open_writer 0o700;
    create open_writer "growing" "";
    let fd = Unix.openfile (Filename.concat open_writer "growing") [Unix.O_WRONLY] 0 in
    ignore (Unix.write_substring fd (String.make 4096 'w') 0 4096);
    let size () = (Option.get (List.assoc "growing" (listing open_writer))).Unix.LargeFile.st_size in
    (* The limit system_intf.ml documents: an open writer may not be visible yet. *)
    let before = size () in
    Unix.close fd;
    check "directory_stats: entry catches up when the writer closes"
      (before <= 4096L && size () = 4096L))

let test_storage_errors () =
  let convert exn () =
    Util.convertUnixErrorsToTransient "staging a file" (fun () -> raise exn)
  in
  let stops = function
    | Util.Fatal s -> Util.findsubstring "Free space" s <> None
    | _ -> false
  in
  let per_file = function Util.Transient _ -> true | _ -> false in
  check_raises "disk full stops the sync" stops
    (convert (Unix.Unix_error (Unix.ENOSPC, "write", "file")));
  check_raises "buffered channel reports disk full with a filename" stops
    (convert (Sys_error ("file: " ^ Unix.error_message Unix.ENOSPC)));
  check_raises "permission error remains local to the file" per_file
    (convert (Unix.Unix_error (Unix.EACCES, "open", "file")));
  check_raises "disk error text in a filename is harmless" per_file
    (convert (Sys_error (Unix.error_message Unix.ENOSPC ^ ": permission denied")));
  let disconnected = function
    | Util.Fatal s -> Util.findsubstring "Reconnect" s <> None
    | _ -> false
  in
  List.iter (fun err ->
    check_raises ("fatal storage error " ^ Unix.error_message err) disconnected
      (convert (Unix.Unix_error (err, "read", "file"))))
    Unix.[EIO; ENODEV; ENETDOWN; ENETUNREACH; ECONNRESET; ETIMEDOUT];
  check_raises "ordinary missing file remains local" per_file
    (convert (Unix.Unix_error (Unix.ENOENT, "open", "file")));
  check_raises "connection error in a filename is harmless" per_file
    (convert (Sys_error (Unix.error_message Unix.EIO ^ ": permission denied")));
  if Sys.win32 then begin
    List.iter (fun code ->
      let err = Unix.EUNKNOWNERR (-code) in
      check_raises ("Windows storage error " ^ string_of_int code) disconnected
        (convert (Unix.Unix_error (err, "lstat", "file")));
      check_raises ("Windows buffered error " ^ string_of_int code) disconnected
        (convert (Sys_error ("file: " ^ String.trim (Unix.error_message err)))))
      [15; 20; 21; 23; 29; 30; 53; 64; 67; 1110; 1111; 1112; 1117; 1167; 1231];
    check_raises "Windows sharing violation remains local" per_file
      (convert (Unix.Unix_error (Unix.EUNKNOWNERR (-32), "open", "file")));
    List.iter (fun n ->
      check_raises ("Windows disk full " ^ string_of_int n) stops
        (convert (Unix.Unix_error (Unix.EUNKNOWNERR n, "write", "file"))))
      [-39; -112]
  end

(* Runs in a child process, because the archive directory is fixed at
   startup and must not be the user's. *)
let archive_updates_child dir =
  let root side =
    let path = Filename.concat dir side in
    Unix.mkdir path 0o700;
    path
  in
  let left = root "left" in
  let right = root "right" in
  let write_len name len =
    Out_channel.with_open_bin (Filename.concat dir name)
      (fun oc -> output_string oc (String.make len 'x')) in
  write_len "five" 5;
  write_len "nine" 9;
  Trace.messageDisplayer := (fun _ -> ());
  Util.warnPrinter := Some (fun _ -> ());
  Uicommon.Session.open_roots ~prefs:["batch = true"; "log = false"] left right;
  let base = Fspath.canonize (Some dir) in
  (* Without unsynchronized properties, which [updateArchive] removes *)
  let desc n =
    Props.strip (Fileinfo.get true base (Path.fromString n)).Fileinfo.desc in
  let five = desc "five" and nine = desc "nine" and dir_desc = desc "left" in
  let name = Name.fromString and ress = Osx.ressDummy in
  let stamp = Fileinfo.RescanStamp in
  let fp s =
    Os.fullfingerprint_of_data (Fingerprint.of_blake3 (Blake3.string s))
      base Path.empty `FILE in
  let file d s = Common.File (d, Common.ContentsUpdated (fp s, stamp, ress)) in
  let folder d = Common.Dir (d, [], Common.PropsSame, false) in
  let link target = Common.Symlink {Os.target; directory = None} in
  let names l =
    List.fold_left (fun m (n, a) -> Update.NameMap.add (name n) a m)
      Update.NameMap.empty l in
  let old d s = Update.ArchiveFile (d, fp s, stamp, ress) in
  let seed =
    Update.ArchiveDir (dir_desc, names [
      "File", old five "1"; "gone", old five "2";
      "Folder", Update.ArchiveDir (dir_desc, names [
        "a", old five "3"; "b", old nine "4";
        "link", Update.ArchiveSymlink {Os.target = "t"; directory = None}])]) in
  Fun.protect ~finally:Uicommon.Session.close_session (fun () ->
    ignore (Uicommon.Session.scan ~displayWaitMessage:ignore ());
    let roots = List.map snd (Globals.rootsInCanonicalOrder ()) in
    let local = List.hd roots in
    let reset () =
      List.iter (fun r ->
        Update.replaceArchiveLocal r (Path.forceLocal Path.empty) seed) roots in
    let result () =
      Umarshal.to_string Update.marchive (Update.getSubArchiveLocal Path.empty) in
    let stashed = ref [] in
    Update.setStasherFun (fun fspath path ->
      if fspath = local then stashed := Path.toString path :: !stashed);
    (* One path at a time, through the functions a sync uses *)
    let reference tree =
      reset ();
      Tree.iteri tree Path.empty Path.child (fun path uc ->
        let path = Path.forceLocal path in
        Update.replaceArchiveLocal local path
          (Update.updateArchive local path (Common.Updates (uc, Common.New))));
      result () in
    let walked tree =
      reset ();
      stashed := [];
      Update.markEqual (Tree.map (fun n -> (n, n)) (fun uc -> (uc, uc)) tree);
      result () in
    let same label tree = check label (walked tree = reference tree) in
    let leaf uc = Tree.Leaf uc in
    let node ?uc l = Tree.Node (List.map (fun (n, t) -> (name n, t)) l, uc) in

    same "markEqual updates, adds and removes"
      (node ["File", leaf (file nine "5"); "gone", leaf Common.Absent;
             "Folder", node ~uc:(folder dir_desc)
               ["a", leaf (Common.File (nine, Common.ContentsSame));
                "new", leaf (link "u")];
             "new", node ["deep", node ["x", leaf (file five "6")]]]);
    same "markEqual removes the last file of a folder"
      (node ["Folder", node ["a", leaf Common.Absent; "b", leaf Common.Absent;
                             "link", leaf Common.Absent]]);
    same "markEqual does not create a folder for a missing file"
      (node ["none", node ["x", leaf Common.Absent]]);
    same "markEqual replaces a file by a folder"
      (node ["File", node ~uc:(folder dir_desc) ["x", leaf (file five "7")]]);
    same "markEqual on the root itself" (leaf (file five "8"));
    ignore (walked (node ["Folder", node ["a", leaf (file five "9")];
                          "File", leaf (file five "9")]));
    check "markEqual offers each path for backup in order"
      (List.rev !stashed = ["Folder/a"; "File"]);
    if (Case.ops ())#mode <> Case.Sensitive
       && Name.compare (name "FILE") (name "File") = 0 then begin
      let tree = node ["FOLDER", node ["A", leaf (file nine "10")]] in
      same "markEqual ignores letter case" tree;
      ignore (walked tree);
      check "markEqual keeps the archived spelling" (!stashed = ["Folder/a"])
    end;

    (* No folder lists two spellings of one name. A scan rejects those. *)
    let random = Random.State.make [|2026|] in
    let pick a = a.(Random.State.int random (Array.length a)) in
    let rec tree depth =
      let uc () = pick [|file five "11"; file nine "12"; Common.Absent;
                         link "v"; folder dir_desc|] in
      if depth = 0 || Random.State.int random 3 = 0 then leaf (uc ())
      else
        node ?uc:(if Random.State.int random 3 = 0 then Some (uc ()) else None)
          (List.init (1 + Random.State.int random 4) (fun _ ->
             (pick [|"File"; "gone"; "Folder"; "a"; "b"; "link"; "n"|],
              tree (depth - 1)))) in
    let wrong = ref 0 in
    for _ = 1 to 2000 do
      let t = tree 4 in
      if walked t <> reference t then incr wrong
    done;
    check_eq ~pp:string_of_int "markEqual matches single-path updates" 0 !wrong;

    reset ();
    let size label expected (items, bytes) =
      check_eq ~pp:(fun (i, b) -> Printf.sprintf "%d items, %d bytes" i b)
        ("size of " ^ label) expected (items, Uutil.Filesize.toInt bytes) in
    let path = Path.fromString in
    let update uc prev = Update.updateSize (path "Folder/a") (Common.Updates (uc, prev)) in
    let prev = Common.PrevFile (five, fp "3", stamp, ress) in
    size "a changed file" (1, 9) (update (file nine "x") prev);
    size "changed properties" (1, 5) (update (Common.File (five, Common.ContentsSame)) prev);
    size "a deletion" (0, 0) (update Common.Absent prev);
    size "a link" (1, 0) (update (link "w") prev);
    size "an unchanged folder" (4, 14) (Update.updateSize (path "Folder") Common.NoUpdates);
    size "a folder with one change" (4, 18)
      (Update.updateSize (path "Folder")
         (Common.Updates (Common.Dir (dir_desc,
            [name "a", Common.Updates (file nine "x", prev)], Common.PropsSame, false),
            Common.PrevDir dir_desc)));
    List.iter (fun (p, prev) ->
      check ("previous size of " ^ p)
        (Update.previousSize (path p) prev
         = Update.updateSize (path p) Common.NoUpdates))
      ["Folder/a", prev; "Folder", Common.PrevDir dir_desc;
       "Folder/link", Common.PrevSymlink; "missing", Common.New])

let discard_child dir =
  let (/) = Filename.concat in
  let write p s = let c = open_out_bin p in output_string c s; close_out c in
  let read p = let c = open_in_bin p in
    Fun.protect ~finally:(fun () -> close_in c) (fun () -> really_input_string c (in_channel_length c)) in
  let root = dir / "root" and keep = dir / "keep" in
  List.iter (fun d -> Unix.mkdir d 0o700) [root; keep; root / "d"];
  let fs p = Fspath.canonize (Some p) in
  let r = fs root in
  let away name place = Discard.away r (Path.fromString name) place (fs (root / name)) in
  Prefs.loadStrings ["recyclebin = true"; "recyclefolder = " ^ keep];
  Discard.start ();
  let kept () = match Sys.readdir keep with
    | [|day|] -> (match Sys.readdir (keep / day) with [|r|] -> keep / day / r | _ -> "") | _ -> "" in
  write (root / "d" / "f") "one"; ignore (away "d/f" `Folder);
  check "folder keeps the path" (not (Sys.file_exists (root / "d" / "f"))
    && read (kept () / "d" / "f") = "one");
  write (root / "d" / "f") "two"; ignore (away "d/f" `Folder);
  check "folder keeps both versions" (read (kept () / "d" / "f") = "one"
    && read (kept () / "d" / "f (2)") = "two");
  write (root / "d" / "g") "inner";
  Discard.bringBack (away "d" `Folder) (fs (root / "d"));
  check "folder brought back" (read (root / "d" / "g") = "inner" && Discard.counts () = (0, 2, 0));

  let records () = List.filter (String.starts_with ~prefix:"replacing.")
    (Array.to_list (Sys.readdir (dir / "home"))) in
  let source = root / ".new" and target = root / "t" in
  let seen = ref false in
  let replace place rename =
    write target "old"; write source "new";
    Discard.replace r (Path.fromString "t") place ~source:(fs source) ~target:(fs target) (fun () ->
      seen := List.length (records ()) = 1 && not (Sys.file_exists target);
      rename ()) in
  let undone place =
    let before = Discard.counts () in
    check "a failed replacement is undone"
      ((try replace place (fun () -> raise (Util.Transient "no")); false
        with Util.Transient "no" -> true)
       && !seen && read target = "old" && read source = "new" && records () = []
       && Discard.counts () = before) in
  replace `Folder (fun () -> Unix.rename source target);
  check "replaced under a record" (!seen && read target = "new" && records () = []);
  undone `Folder;
  (* This leaves nothing in the real bin *)
  if Discard.binLimit r <> None then undone `Bin;
  (* As if the process had ended there *)
  check "an interrupted replacement"
    ((try replace `Folder (fun () -> Unix.mkdir target 0o700; raise (Util.Transient "no")); false
      with Util.Transient _ -> true) && List.length (records ()) = 1);
  Unix.rmdir target;
  !Update.beforeCollecting [r];
  check "is finished by the next scan" (read target = "new" && not (Sys.file_exists source)
    && records () = [])

let in_child name label =
  Printf.printf "Testing %s...\n%!" label;
  with_temp_dir "unison_archive" (fun dir ->
    let home = Filename.concat dir "home" in
    Unix.mkdir home 0o700;
    let env =
      Array.append [|"UNISON=" ^ home|]
        (Array.of_list (List.filter
           (fun v -> not (String.starts_with ~prefix:"UNISON=" v))
           (Array.to_list (Unix.environment ())))) in
    let pid =
      Unix.create_process_env Sys.executable_name
        [|Sys.executable_name; name; dir|] env
        Unix.stdin Unix.stdout Unix.stderr in
    check label (snd (Unix.waitpid [] pid) = Unix.WEXITED 0))

let () =
  if Array.length Sys.argv = 3 && Sys.argv.(1) = "discard" then begin
    discard_child Sys.argv.(2);
    Printf.printf "  %d checks of old versions passed, %d failed\n%!" !passed !failed;
    exit (if !failed > 0 then 1 else 0)
  end;
  if Array.length Sys.argv = 3 && Sys.argv.(1) = "archive-updates" then begin
    archive_updates_child Sys.argv.(2);
    Printf.printf "  %d archive checks passed, %d failed\n%!" !passed !failed;
    exit (if !failed > 0 then 1 else 0)
  end

let () =
  test_umarshal ();
  test_unicode_and_case ();
  test_rx_pred_path ();
  test_clroot ();
  test_drive_labels ();
  test_fingerprint_rsync_quotes ();
  test_lock_fsync_fpcache ();
  test_json ();
  test_context_and_domains ();
  test_paired_reads ();
  test_parallel_hash ();
  test_observed_hash ();
  test_set_times_perm ();
  test_list_directory ();
  test_directory_stats ();
  test_storage_errors ();
  in_child "archive-updates" "archive updates";
  in_child "discard" "keeping old versions";
  Printf.printf "Unit & property tests: %d passed, %d failed\n%!" !passed !failed;
  if !failed > 0 then exit 1

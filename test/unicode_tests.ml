(* Adapt the broad sweeps in v2.54.0:unicode_utils/unicode_test.ml to the
   runtime Unicode API. Each plane has an independent Python reference
   digest, so these checks also catch an accidentally empty lookup table. *)
let check cp name ok =
  if not ok then failwith (Printf.sprintf "%s failed at U+%04X" name cp)

let plane_digest plane =
  let results = Buffer.create 2_500_000 in
  let add s =
    Buffer.add_char results (Char.chr (String.length s));
    Buffer.add_string results s
  in
  let scalar = Buffer.create 4 in
  for cp = plane lsl 16 to ((plane + 1) lsl 16) - 1 do
    if Uchar.is_valid cp then begin
      Buffer.clear scalar;
      Buffer.add_utf_8_uchar scalar (Uchar.of_int cp);
      let s = Buffer.contents scalar in
      let nfd = Unicode.decompose s and nfc = Unicode.compose s in
      let folded = Unicode.normalize s in
      let utf16 = Unicode.to_utf_16 s in
      check cp "UTF-16LE round trip" (Unicode.from_utf_16 utf16 = (if cp = 0 then "" else s));
      check cp "NFD round trip" (Unicode.decompose nfc = nfd);
      check cp "NFC round trip" (Unicode.compose nfd = nfc);
      check cp "case normalization" (Unicode.normalize folded = folded);
      check cp "canonical comparison" (Unicode.case_sensitive_compare s nfd = 0);
      check cp "folded comparison" (Unicode.case_insensitive_compare s folded = 0);
      if cp >= 0xAC00 && cp <= 0xD7A3 then
        check cp "Hangul recomposition" (nfd <> s && nfc = s);
      add nfd;
      add nfc;
      add folded;
      add (Unicode.decompose ("\u{301}" ^ s ^ "\u{327}"));
      Buffer.add_string results utf16
    end
  done;
  Digest.BLAKE256.(to_hex (string (Buffer.contents results)))

let () =
  let lines = In_channel.with_open_text Sys.argv.(1) In_channel.input_lines in
  match List.map String.trim lines with
  | version :: planes when version = Unicode.unicode_version && List.length planes = 17 ->
      List.iteri (fun plane expected ->
        let actual = plane_digest plane in
        if actual <> expected then
          failwith (Printf.sprintf "Unicode plane %d expected %s, got %s" plane expected actual)
      ) planes;
      Printf.printf "Unicode %s passed all 17 planes (1,112,064 scalars)\n" version
  | _ -> failwith "Missing or mismatched Unicode reference. See tools/unicode_reference.py."

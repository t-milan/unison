(* Unison file synchronizer: src/unicode.ml *)
(* Copyright 1999-2020, Benjamin C. Pierce

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
*)

(* Modern Unicode engine covering the full scalar space U+0000..U+10FFFF
   (Planes 0-16) using tables generated from Unicode 16.0.0:
     - Full UAX #15 NFD canonical decomposition + canonical combining class ordering
     - Full UAX #15 NFC canonical composition (with proper starter/blocking rules)
     - 1-to-1 Unicode Simple Case Folding (C + S, CCC-preserving) matching
       Windows NTFS / macOS APFS filename semantics across all planes
     - Strict UTF-8 validation and lossless UTF-16LE surrogate-pair conversion *)

open Unicode_tables

exception Invalid

let unicode_version = Unicode_tables.unicode_version

let fail () = raise Invalid

let string_get s i = Char.code (String.unsafe_get s i)
let set s i v = Bytes.unsafe_set s i (Char.unsafe_chr v)

(* ------------------------------------------------------------------------- *)
(* Lookup helpers over full U+0000..U+10FFFF tables                          *)
(* ------------------------------------------------------------------------- *)

let[@inline] has_page mask cp =
  (string_get mask (cp lsr 11)) land (1 lsl ((cp lsr 8) land 7)) <> 0

let[@inline] combining_class cp =
  if cp < 0x300 || cp > 0x10ffff then 0
  else
    let p = string_get ccc_index (cp lsr 8) in
    if p = 0 then 0
    else string_get ccc_data (((p - 1) lsl 8) lor (cp land 0xff))

let bsearch (arr : int array) lo hi target =
  let lo = ref lo in
  let hi = ref hi in
  let found = ref (-1) in
  while !lo < !hi do
    let mid = !lo + ((!hi - !lo) lsr 1) in
    let v = Array.unsafe_get arr mid in
    if v = target then begin
      found := mid;
      lo := !hi
    end else if v < target then
      lo := mid + 1
    else
      hi := mid
  done;
  !found

let[@inline] simple_casefold cp =
  if cp < 0x80 then
    if cp >= 0x41 && cp <= 0x5A then cp + 32 else cp
  else if not (has_page cf_page_mask cp) then
    cp
  else
    let idx = bsearch cf_keys 0 (Array.length cf_keys) cp in
    if idx < 0 then cp else Array.unsafe_get cf_vals idx

(* Hangul algorithmic decomposition / composition constants (UAX #15) *)
let hangul_sbase = 0xAC00
let hangul_lbase = 0x1100
let hangul_vbase = 0x1161
let hangul_tbase = 0x11A7
let hangul_scount = 11172
let hangul_lcount = 19
let hangul_vcount = 21
let hangul_tcount = 28
let hangul_ncount = hangul_vcount * hangul_tcount

let combine a b =
  if b >= hangul_vbase && b < hangul_tbase + hangul_tcount then begin
    if b < hangul_vbase + hangul_vcount
       && a >= hangul_lbase && a < hangul_lbase + hangul_lcount then
      hangul_sbase
      + ((a - hangul_lbase) * hangul_ncount)
      + ((b - hangul_vbase) * hangul_tcount)
    else if b > hangul_tbase
            && a >= hangul_sbase && a < hangul_sbase + hangul_scount then
      if (a - hangul_sbase) mod hangul_tcount <> 0 then 0
      else a + (b - hangul_tbase)
    else
      0
  end else begin
    let bi = bsearch comp_b_keys 0 (Array.length comp_b_keys) b in
    if bi < 0 then 0
    else
      let span = Array.unsafe_get comp_b_spans bi in
      let start = span lsr 10 in
      let count = span land 0x3ff in
      let ai = bsearch comp_a_keys start (start + count) a in
      if ai < 0 then 0 else Array.unsafe_get comp_res ai
  end

(* ------------------------------------------------------------------------- *)
(* UTF-8 decoding / encoding & growable scalar buffer                        *)
(* ------------------------------------------------------------------------- *)

let is_pure_ascii s =
  let l = String.length s in
  let i = ref 0 in
  while !i < l && string_get s !i < 0x80 do
    incr i
  done;
  !i = l

let encode_char s i l c =
  if c < 0x80 then begin
    if i >= l then fail ();
    set s i c;
    i + 1
  end else if c < 0x800 then begin
    if i + 1 >= l then fail ();
    set s i ((c lsr 6) lor 0xC0);
    set s (i + 1) ((c land 0x3f) lor 0x80);
    i + 2
  end else if c < 0x10000 then begin
    if i + 2 >= l then fail ();
    set s i ((c lsr 12) lor 0xE0);
    set s (i + 1) (((c lsr 6) land 0x3f) lor 0x80);
    set s (i + 2) ((c land 0x3f) lor 0x80);
    i + 3
  end else begin
    if i + 3 >= l then fail ();
    set s i ((c lsr 18) lor 0xF0);
    set s (i + 1) (((c lsr 12) land 0x3f) lor 0x80);
    set s (i + 2) (((c lsr 6) land 0x3f) lor 0x80);
    set s (i + 3) ((c land 0x3f) lor 0x80);
    i + 4
  end

let encode_scalar_array (buf : int array) len =
  let byte_len = ref 0 in
  for i = 0 to len - 1 do
    let c = Array.unsafe_get buf i in
    byte_len := !byte_len +
      (if c < 0x80 then 1
       else if c < 0x800 then 2
       else if c < 0x10000 then 3
       else 4)
  done;
  let out = Bytes.create !byte_len in
  let pos = ref 0 in
  for i = 0 to len - 1 do
    let c = Array.unsafe_get buf i in
    if c < 0x80 then begin
      set out !pos c;
      pos := !pos + 1
    end else if c < 0x800 then begin
      set out !pos ((c lsr 6) lor 0xC0);
      set out (!pos + 1) ((c land 0x3f) lor 0x80);
      pos := !pos + 2
    end else if c < 0x10000 then begin
      set out !pos ((c lsr 12) lor 0xE0);
      set out (!pos + 1) (((c lsr 6) land 0x3f) lor 0x80);
      set out (!pos + 2) ((c land 0x3f) lor 0x80);
      pos := !pos + 3
    end else begin
      set out !pos ((c lsr 18) lor 0xF0);
      set out (!pos + 1) (((c lsr 12) land 0x3f) lor 0x80);
      set out (!pos + 2) (((c lsr 6) land 0x3f) lor 0x80);
      set out (!pos + 3) ((c land 0x3f) lor 0x80);
      pos := !pos + 4
    end
  done;
  Bytes.unsafe_to_string out

(* Canonical Combining Class Ordering (UAX #15 D109):
   Stable insertion sort of non-starter runs by ascending CCC. *)
let canonical_order (buf : int array) len =
  for i = 1 to len - 1 do
    let c = Array.unsafe_get buf i in
    let cc = combining_class c in
    if cc <> 0 then begin
      let j = ref i in
      while !j > 0 && combining_class (Array.unsafe_get buf (!j - 1)) > cc do
        Array.unsafe_set buf !j (Array.unsafe_get buf (!j - 1));
        decr j
      done;
      if !j <> i then Array.unsafe_set buf !j c
    end
  done

(* Strictly decode UTF-8 [s], apply full recursive NFD canonical decomposition
   (optionally followed by 1-to-1 simple case folding), and canonically reorder
   all combining marks across BMP and non-BMP planes. *)
let decompose_to_array ~casefold s =
  let l = String.length s in
  let cap = ref (max 16 (l + (l lsr 1))) in
  let buf = ref (Array.make !cap 0) in
  let len = ref 0 in
  let push cp =
    if !len = !cap then begin
      let new_cap = !cap * 2 in
      let next = Array.make new_cap 0 in
      Array.blit !buf 0 next 0 !len;
      buf := next;
      cap := new_cap
    end;
    Array.unsafe_set !buf !len cp;
    incr len
  in
  let emit cp =
    if cp >= hangul_sbase && cp < hangul_sbase + hangul_scount then begin
      let s_idx = cp - hangul_sbase in
      push (hangul_lbase + s_idx / hangul_ncount);
      push (hangul_vbase + (s_idx mod hangul_ncount) / hangul_tcount);
      let t = s_idx mod hangul_tcount in
      if t <> 0 then push (hangul_tbase + t)
    end else if cp >= 0xC0 && has_page decomp_page_mask cp then begin
      let idx = bsearch decomp_keys 0 (Array.length decomp_keys) cp in
      if idx >= 0 then begin
        let inf = Array.unsafe_get decomp_info idx in
        let off = inf lsr 3 in
        let cnt = inf land 7 in
        for k = 0 to cnt - 1 do
          let d = Array.unsafe_get decomp_vals (off + k) in
          push (if casefold then simple_casefold d else d)
        done
      end else
        push (if casefold then simple_casefold cp else cp)
    end else
      push (if casefold then simple_casefold cp else cp)
  in
  let i = ref 0 in
  while !i < l do
    let c = string_get s !i in
    if c < 0x80 then begin
      push (if casefold && c >= 0x41 && c <= 0x5A then c + 32 else c);
      incr i
    end else if c < 0xE0 then begin
      if c < 0xC2 || !i + 1 >= l then fail ();
      let c1 = string_get s (!i + 1) in
      if c1 land 0xC0 <> 0x80 then fail ();
      let v = ((c land 0x1F) lsl 6) lor (c1 land 0x3F) in
      emit v;
      i := !i + 2
    end else if c < 0xF0 then begin
      if !i + 2 >= l then fail ();
      let c1 = string_get s (!i + 1) in
      let c2 = string_get s (!i + 2) in
      if (c1 lor c2) land 0xC0 <> 0x80 then fail ();
      let v = ((c land 0x0F) lsl 12) lor ((c1 land 0x3F) lsl 6) lor (c2 land 0x3F) in
      if v < 0x800 || (v >= 0xD800 && v <= 0xDFFF) then fail ();
      emit v;
      i := !i + 3
    end else begin
      if c > 0xF4 || !i + 3 >= l then fail ();
      let c1 = string_get s (!i + 1) in
      let c2 = string_get s (!i + 2) in
      let c3 = string_get s (!i + 3) in
      if (c1 lor c2 lor c3) land 0xC0 <> 0x80 then fail ();
      let v =
        ((c land 0x07) lsl 18)
        lor ((c1 land 0x3F) lsl 12)
        lor ((c2 land 0x3F) lsl 6)
        lor (c3 land 0x3F)
      in
      if v < 0x10000 || v > 0x10FFFF then fail ();
      emit v;
      i := !i + 4
    end
  done;
  canonical_order !buf !len;
  (!buf, !len)

(* ------------------------------------------------------------------------- *)
(* Public normalization & comparison API                                     *)
(* ------------------------------------------------------------------------- *)

let decompose s =
  if is_pure_ascii s then s
  else
    try
      let (buf, len) = decompose_to_array ~casefold:false s in
      encode_scalar_array buf len
    with Invalid ->
      s

let normalize s =
  if is_pure_ascii s then
    String.lowercase_ascii s
  else
    try
      let (buf, len) = decompose_to_array ~casefold:true s in
      encode_scalar_array buf len
    with Invalid ->
      (* Preserve transitive ordering even on non-UTF-8 byte strings,
         consistent with the ASCII fast path in [case_insensitive_compare]. *)
      String.lowercase_ascii s

(* Full UAX #15 NFC canonical composition: NFD followed by canonical
   composition respecting starter/blocking rules across all planes. *)
let compose s =
  if is_pure_ascii s then s
  else
    try
      let (buf, len) = decompose_to_array ~casefold:false s in
      if len <= 1 then
        encode_scalar_array buf len
      else begin
        let starter_pos = ref (-1) in
        let last_ccc = ref (-1) in
        let out_len = ref 0 in
        for i = 0 to len - 1 do
          let c = Array.unsafe_get buf i in
          let cc = combining_class c in
          let composed =
            if !starter_pos >= 0 && (!last_ccc = 0 || !last_ccc < cc) then
              combine (Array.unsafe_get buf !starter_pos) c
            else
              0
          in
          if composed <> 0 then
            Array.unsafe_set buf !starter_pos composed
          else begin
            if cc = 0 then begin
              starter_pos := !out_len;
              last_ccc := 0
            end else
              last_ccc := cc;
            Array.unsafe_set buf !out_len c;
            incr out_len
          end
        done;
        encode_scalar_array buf !out_len
      end
    with Invalid ->
      s

let[@inline] ascii_lower c =
  if c >= 0x41 && c <= 0x5A then c + 32 else c

let rec compare_ci_rec s s' i l =
  if i = l then begin
    if l < String.length s then 1 else
    if l < String.length s' then -1 else
    0
  end else begin
    let c = string_get s i in
    let c' = string_get s' i in
    if c < 0x80 && c' < 0x80 then begin
      let v = compare (ascii_lower c) (ascii_lower c') in
      if v <> 0 then v else compare_ci_rec s s' (i + 1) l
    end else
      compare (normalize s) (normalize s')
  end

let case_insensitive_compare s s' =
  compare_ci_rec s s' 0 (min (String.length s) (String.length s'))

let rec compare_cs_rec s s' i l =
  if i = l then begin
    if l < String.length s then 1 else
    if l < String.length s' then -1 else
    0
  end else begin
    let c = string_get s i in
    let c' = string_get s' i in
    if c < 0x80 && c' < 0x80 then begin
      let v = compare c c' in
      if v <> 0 then v else compare_cs_rec s s' (i + 1) l
    end else
      compare (decompose s) (decompose s')
  end

let case_sensitive_compare s s' =
  compare_cs_rec s s' 0 (min (String.length s) (String.length s'))

(* ------------------------------------------------------------------------- *)
(* UTF-16LE conversion (with surrogate pairs and Windows SFM filename mode)  *)
(* ------------------------------------------------------------------------- *)

let set_2 s i v =
  set s i (v land 0xff);
  set s (i + 1) (v lsr 8)

let get_2 s i = (string_get s (i + 1)) lsl 8 + string_get s i

let rec to_utf_16_scan s' j s i l =
  if i < l then begin
    let c = string_get s i in
    if c < 0x80 then
      to_utf_16_cont s' j s (i + 1) l c
    else if c < 0xE0 then begin
      if c < 0xc2 || i + 1 >= l then fail () else
      let c1 = string_get s (i + 1) in
      if c1 land 0xc0 <> 0x80 then fail () else
      let v = c lsl 6 + c1 - 0x3080 in
      to_utf_16_cont s' j s (i + 2) l v
    end else if c < 0xF0 then begin
      if i + 2 >= l then fail () else
      let c1 = string_get s (i + 1) in
      let c2 = string_get s (i + 2) in
      if (c1 lor c2) land 0xc0 <> 0x80 then fail () else
      let v = c lsl 12 + c1 lsl 6 + c2 - 0xe2080 in
      if v < 0x800 then fail () else
      to_utf_16_cont s' j s (i + 3) l v
    end else begin
      if c > 0xF4 || i + 3 >= l then fail () else
      let c1 = string_get s (i + 1) in
      let c2 = string_get s (i + 2) in
      let c3 = string_get s (i + 3) in
      if (c1 lor c2 lor c3) land 0xc0 <> 0x80 then fail () else
      let v = c lsl 18 + c1 lsl 12 + c2 lsl 6 + c3 - 0x03c82080 in
      if v < 0x10000 || v > 0x10ffff then fail () else
      let v = v - 0x10000 in
      set_2 s' j (v lsr 10 + 0xD800);
      set_2 s' (j + 2) (v land 0x3FF + 0xDC00);
      to_utf_16_scan s' (j + 4) s (i + 4) l
    end
  end else
    Bytes.sub s' 0 (j + 2)

and to_utf_16_cont s' j s i l v =
  set_2 s' j v;
  to_utf_16_scan s' (j + 2) s i l

let to_utf_16 s =
  let l = String.length s in
  let s' = Bytes.make (2 * l + 2) '\000' in
  Bytes.to_string (to_utf_16_scan s' 0 s 0 l)

let sfm_encode =
  [| 0x0000; 0xf001; 0xf002; 0xf003; 0xf004; 0xf005; 0xf006; 0xf007;
     0xf008; 0xf009; 0xf00a; 0xf00b; 0xf00c; 0xf00d; 0xf00e; 0xf00f;
     0xf010; 0xf011; 0xf012; 0xf013; 0xf014; 0xf015; 0xf016; 0xf017;
     0xf018; 0xf019; 0xf01a; 0xf01b; 0xf01c; 0xf01d; 0xf01e; 0xf01f;
     0x0020; 0x0021; 0xf020; 0x0023; 0x0024; 0x0025; 0x0026; 0x0027;
     0x0028; 0x0029; 0xf021; 0x002b; 0x002c; 0x002d; 0x002e; 0x002f;
     0x0030; 0x0031; 0x0032; 0x0033; 0x0034; 0x0035; 0x0036; 0x0037;
     0x0038; 0x0039; 0xf022; 0x003b; 0xf023; 0x003d; 0xf024; 0xf025;
     0x0040; 0x0041; 0x0042; 0x0043; 0x0044; 0x0045; 0x0046; 0x0047;
     0x0048; 0x0049; 0x004a; 0x004b; 0x004c; 0x004d; 0x004e; 0x004f;
     0x0050; 0x0051; 0x0052; 0x0053; 0x0054; 0x0055; 0x0056; 0x0057;
     0x0058; 0x0059; 0x005a; 0x005b; 0xf026; 0x005d; 0x005e; 0x005f;
     0x0060; 0x0061; 0x0062; 0x0063; 0x0064; 0x0065; 0x0066; 0x0067;
     0x0068; 0x0069; 0x006a; 0x006b; 0x006c; 0x006d; 0x006e; 0x006f;
     0x0070; 0x0071; 0x0072; 0x0073; 0x0074; 0x0075; 0x0076; 0x0077;
     0x0078; 0x0079; 0x007a; 0x007b; 0xf027; 0x007d; 0x007e; 0x007f |]

let end_of_name_utf8 s i l =
  let i' = i + 1 in
  i' = l || string_get s i' = 0x2f (* '/' *)

let rec to_utf_16_fn_scan s' j s i l =
  if i < l then begin
    let c = string_get s i in
    if c < 0x80 then
      to_utf_16_fn_cont s' j s (i + 1) l
        (if c = 0x20 && end_of_name_utf8 s i l then 0xf028
         else if c = 0x2e && end_of_name_utf8 s i l then 0xf029
         else Array.unsafe_get sfm_encode c)
    else if c < 0xE0 then begin
      if c < 0xc2 || i + 1 >= l then fail () else
      let c1 = string_get s (i + 1) in
      if c1 land 0xc0 <> 0x80 then fail () else
      let v = c lsl 6 + c1 - 0x3080 in
      to_utf_16_fn_cont s' j s (i + 2) l v
    end else if c < 0xF0 then begin
      if i + 2 >= l then fail () else
      let c1 = string_get s (i + 1) in
      let c2 = string_get s (i + 2) in
      if (c1 lor c2) land 0xc0 <> 0x80 then fail () else
      let v = c lsl 12 + c1 lsl 6 + c2 - 0xe2080 in
      if v < 0x800 then fail () else
      to_utf_16_fn_cont s' j s (i + 3) l v
    end else begin
      if c > 0xF4 || i + 3 >= l then fail () else
      let c1 = string_get s (i + 1) in
      let c2 = string_get s (i + 2) in
      let c3 = string_get s (i + 3) in
      if (c1 lor c2 lor c3) land 0xc0 <> 0x80 then fail () else
      let v = c lsl 18 + c1 lsl 12 + c2 lsl 6 + c3 - 0x03c82080 in
      if v < 0x10000 || v > 0x10ffff then fail () else
      let v = v - 0x10000 in
      set_2 s' j (v lsr 10 + 0xD800);
      set_2 s' (j + 2) (v land 0x3FF + 0xDC00);
      to_utf_16_fn_scan s' (j + 4) s (i + 4) l
    end
  end else
    Bytes.sub s' 0 (j + 2)

and to_utf_16_fn_cont s' j s i l v =
  set_2 s' j v;
  to_utf_16_fn_scan s' (j + 2) s i l

let to_utf_16_filename s =
  let l = String.length s in
  let s' = Bytes.make (2 * l + 2) '\000' in
  Bytes.to_string (to_utf_16_fn_scan s' 0 s 0 l)

let rec from_utf_16_scan s' i' l' s i l =
  if i + 2 <= l then begin
    let v = get_2 s i in
    if v = 0 then
      Bytes.sub s' 0 i'
    else if v < 0xD800 || v > 0xDFFF then
      let i' = encode_char s' i' l' v in
      from_utf_16_scan s' i' l' s (i + 2) l
    else if v >= 0xDC00 || i + 4 > l then
      (* Preserve isolated surrogate as ill-formed UTF-8 per unicode.mli *)
      let i' = encode_char s' i' l' v in
      from_utf_16_scan s' i' l' s (i + 2) l
    else begin
      let v' = get_2 s (i + 2) in
      if v' < 0xDC00 || v' > 0xDFFF then
        let i' = encode_char s' i' l' v in
        from_utf_16_scan s' i' l' s (i + 2) l
      else
        let i' =
          encode_char s' i' l' ((v - 0xD800) lsl 10 + (v' - 0xDC00) + 0x10000)
        in
        from_utf_16_scan s' i' l' s (i + 4) l
    end
  end else if i < l then
    fail ()
  else
    Bytes.sub s' 0 i'

let from_utf_16 s =
  let l = String.length s in
  let l' = 3 * l / 2 in
  let s' = Bytes.create l' in
  Bytes.to_string (from_utf_16_scan s' 0 l' s 0 l)

let end_of_name_utf16 s i l =
  i + 2 = l || (i + 4 <= l && s.[i + 2] = '/' && s.[i + 3] = '\000')

let sfm_decode =
  "\x00\x01\x02\x03\x04\x05\x06\x07\
   \x08\x09\x0a\x0b\x0c\x0d\x0e\x0f\
   \x10\x11\x12\x13\x14\x15\x16\x17\
   \x18\x19\x1a\x1b\x1c\x1d\x1e\x1f\
   \"*:<>?\\| ."

let rec from_utf_16_fn_scan s' i' l' s i l =
  if i + 2 <= l then begin
    let v = get_2 s i in
    if v = 0 then
      Bytes.sub s' 0 i'
    else if v < 0xD800 then
      let i' = encode_char s' i' l' v in
      from_utf_16_fn_scan s' i' l' s (i + 2) l
    else if v > 0xDFFF then begin
      let v =
        if v > 0xf000 && v <= 0xf029 then
          if v = 0xf028 && end_of_name_utf16 s i l then 0x20
          else if v = 0xf029 && end_of_name_utf16 s i l then 0x2e
          else string_get sfm_decode (v - 0xf000)
        else
          v
      in
      let i' = encode_char s' i' l' v in
      from_utf_16_fn_scan s' i' l' s (i + 2) l
    end else if v >= 0xDC00 || i + 4 > l then
      let i' = encode_char s' i' l' v in
      from_utf_16_fn_scan s' i' l' s (i + 2) l
    else begin
      let v' = get_2 s (i + 2) in
      if v' < 0xDC00 || v' > 0xDFFF then
        let i' = encode_char s' i' l' v in
        from_utf_16_fn_scan s' i' l' s (i + 2) l
      else
        let i' =
          encode_char s' i' l' ((v - 0xD800) lsl 10 + (v' - 0xDC00) + 0x10000)
        in
        from_utf_16_fn_scan s' i' l' s (i + 4) l
    end
  end else if i < l then
    fail ()
  else
    Bytes.sub s' 0 i'

(* Invariant: to_utf_16_filename (from_utf_16 s) = s for any valid Windows filename s *)
let from_utf_16_filename s =
  let l = String.length s in
  let l' = 3 * l / 2 in
  let s' = Bytes.create l' in
  Bytes.to_string (from_utf_16_fn_scan s' 0 l' s 0 l)

(* ------------------------------------------------------------------------- *)
(* Strict UTF-8 validation & ISO-8859-1 fallback protection                  *)
(* ------------------------------------------------------------------------- *)

let rec check_utf_8_scan s i l =
  i = l ||
  let c = string_get s i in
  if c < 0x80 then
    c <> 0 && check_utf_8_scan s (i + 1) l
  else if c < 0xE0 then begin
    c >= 0xc2 && i + 1 < l &&
    let c1 = string_get s (i + 1) in
    c1 land 0xc0 = 0x80 &&
    check_utf_8_scan s (i + 2) l
  end else if c < 0xF0 then begin
    i + 2 < l &&
    let c1 = string_get s (i + 1) in
    let c2 = string_get s (i + 2) in
    (c1 lor c2) land 0xc0 = 0x80 &&
    let v = c lsl 12 + c1 lsl 6 + c2 - 0xe2080 in
    v >= 0x800 && (v < 0xd800 || (v > 0xdfff && v <> 0xfffe && v <> 0xffff)) &&
    check_utf_8_scan s (i + 3) l
  end else begin
    c <= 0xf4 && i + 3 < l &&
    let c1 = string_get s (i + 1) in
    let c2 = string_get s (i + 2) in
    let c3 = string_get s (i + 3) in
    (c1 lor c2 lor c3) land 0xc0 = 0x80 &&
    let v = c lsl 18 + c1 lsl 12 + c2 lsl 6 + c3 - 0x03c82080 in
    v >= 0x10000 && v <= 0x10ffff &&
    check_utf_8_scan s (i + 4) l
  end

let check_utf_8 s = check_utf_8_scan s 0 (String.length s)

let wf_utf8 =
  [[('\x01', '\x7F')];
   [('\xC2', '\xDF'); ('\x80', '\xBF')];
   [('\xE0', '\xE0'); ('\xA0', '\xBF'); ('\x80', '\xBF')];
   [('\xE1', '\xEC'); ('\x80', '\xBF'); ('\x80', '\xBF')];
   [('\xED', '\xED'); ('\x80', '\x9F'); ('\x80', '\xBF')];
   [('\xEE', '\xEF'); ('\x80', '\xBF'); ('\x80', '\xBF')];
   [('\xF0', '\xF0'); ('\x90', '\xBF'); ('\x80', '\xBF'); ('\x80', '\xBF')];
   [('\xF1', '\xF3'); ('\x80', '\xBF'); ('\x80', '\xBF'); ('\x80', '\xBF')];
   [('\xF4', '\xF4'); ('\x80', '\x8F'); ('\x80', '\xBF'); ('\x80', '\xBF')]]

let rec accept_seq l s i len =
  match l with
    [] -> Some i
  | (a, b) :: r ->
      if i = len || s.[i] < a || s.[i] > b then None
      else accept_seq r s (i + 1) len

let rec accept_rec l s i len =
  match l with
    [] -> None
  | seq :: r ->
      match accept_seq seq s i len with
        None -> accept_rec r s i len
      | res -> res

let accept = accept_rec wf_utf8

let protect_char buf c =
  if c = '\x00' then
    Buffer.add_char buf ' '
  else if c < '\x80' then
    Buffer.add_char buf c
  else begin
    let c = Char.code c in
    Buffer.add_char buf (Char.chr (c lsr 6 + 0xC0));
    Buffer.add_char buf (Char.chr (c land 0x3f + 0x80))
  end

let rec protect_rec buf s i len =
  if i = len then
    Buffer.contents buf
  else
    match accept s i len with
      Some i' ->
        Buffer.add_substring buf s i (i' - i);
        protect_rec buf s i' len
    | None ->
        protect_char buf s.[i];
        protect_rec buf s (i + 1) len

let protect s =
  let buf = Buffer.create (String.length s * 2) in
  protect_rec buf s 0 (String.length s)
